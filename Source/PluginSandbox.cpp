#include "PluginSandbox.h"
#include "ClapHost.h"
#include <thread>

namespace
{
constexpr const char* scanWorkerId = "jdaw-scan-worker";
constexpr const char* hostWorkerId = "jdaw-host-worker";
constexpr int pipeTimeoutMs = 8000;

void addFormats (juce::AudioPluginFormatManager& fm)
{
    fm.addDefaultFormats();
   #if JUCEDAW_HAS_CLAP
    fm.addFormat (new ClapPluginFormat());
   #endif
}

juce::MemoryBlock toBlock (const juce::XmlElement& xml)
{
    const auto s = xml.toString (juce::XmlElement::TextFormat().singleLine().withoutHeader());
    return { s.toRawUTF8(), s.getNumBytesAsUTF8() };
}

std::unique_ptr<juce::XmlElement> fromBlock (const juce::MemoryBlock& mb)
{
    return juce::parseXML (mb.toString());
}

//==============================================================================
// Shared memory between the DAW and a host worker
//==============================================================================
struct ParamChange { int32_t index; float value; };

template <uint32_t Size>
struct ParamRing
{
    static_assert ((Size & (Size - 1)) == 0);
    std::atomic<uint32_t> write;   // producer-owned; the consumer keeps its own read index
    ParamChange items[Size];

    void push (int index, float value)
    {
        const auto w = write.load (std::memory_order_relaxed);
        items[w & (Size - 1)] = { index, value };
        write.store (w + 1, std::memory_order_release);
    }

    template <typename Fn> void drain (uint32_t& read, Fn&& fn)
    {
        const auto w = write.load (std::memory_order_acquire);
        if (w - read > (uint32_t) Size) read = w - (uint32_t) Size;   // overrun: keep the newest
        for (; read != w; ++read) fn (items[read & (Size - 1)]);
    }
};

struct Shared
{
    static constexpr int maxChannels = 32, maxBlock = 4096, midiBytes = 64 * 1024;

    std::atomic<uint32_t> request, done;
    std::atomic<uint32_t> heartbeat;   // bumped continuously by the worker; stops if it dies or hangs
    int32_t numSamples, numChannels, midiSize;
    ParamRing<512> toWorker, toHost;
    uint8_t midi[midiBytes];
    float audio[maxChannels * maxBlock];
};
static_assert (std::atomic<uint32_t>::is_always_lock_free);

/** Maps a temp file both processes open (MAP_SHARED). */
struct SharedMemory
{
    bool create()
    {
        file = juce::File::createTempFile (".jdawshm");
        {
            juce::FileOutputStream out (file);
            if (! out.openedOk() || ! out.setPosition (0)) return false;
            juce::HeapBlock<char> zeros (sizeof (Shared), true);
            out.write (zeros, sizeof (Shared));
        }
        owner = true;
        return open (file);
    }

    bool open (const juce::File& f)
    {
        file = f;
        map = std::make_unique<juce::MemoryMappedFile> (f, juce::MemoryMappedFile::readWrite, false);
        return map->getData() != nullptr && map->getSize() >= sizeof (Shared);
    }

    ~SharedMemory()
    {
        map.reset();
        if (owner) file.deleteFile();
    }

    Shared* get() const { return map != nullptr ? static_cast<Shared*> (map->getData()) : nullptr; }

    juce::File file;
    std::unique_ptr<juce::MemoryMappedFile> map;
    bool owner = false;
};

//==============================================================================
// Coordinator side: request / reply over the pipe
//==============================================================================
class WorkerLink final : public juce::ChildProcessCoordinator
{
public:
    bool start (const char* workerId)
    {
        lost = false;
        const auto exe = juce::File::getSpecialLocation (juce::File::currentExecutableFile);
        return launchWorkerProcess (exe, workerId, pipeTimeoutMs, 0);
    }

    /** Sends a request and waits for its reply (nullptr on timeout or crash). */
    std::unique_ptr<juce::XmlElement> request (juce::XmlElement msg, int timeoutMs)
    {
        if (lost) return nullptr;
        const int id = ++nextId;
        msg.setAttribute ("id", id);
        {
            const juce::ScopedLock sl (replyLock);
            replies.erase (id);
        }
        if (! sendMessageToWorker (toBlock (msg))) return nullptr;
        const auto deadline = juce::Time::getMillisecondCounter() + (juce::uint32) timeoutMs;
        while (! lost)
        {
            {
                const juce::ScopedLock sl (replyLock);
                auto it = replies.find (id);
                if (it != replies.end())
                {
                    auto r = std::move (it->second);
                    replies.erase (it);
                    return r;
                }
            }
            if (juce::Time::getMillisecondCounter() > deadline) return nullptr;
            replyArrived.wait (20);
        }
        return nullptr;
    }

    void handleMessageFromWorker (const juce::MemoryBlock& mb) override
    {
        auto xml = fromBlock (mb);
        if (xml == nullptr) return;
        if (xml->hasTagName ("EVENT"))
        {
            if (onEvent) onEvent (*xml);
            return;
        }
        const juce::ScopedLock sl (replyLock);
        replies[xml->getIntAttribute ("id")] = std::move (xml);
        replyArrived.signal();
    }

    void handleConnectionLost() override
    {
        lost = true;
        replyArrived.signal();
        if (onLost) onLost();
    }

    std::atomic<bool> lost { false };
    std::function<void()> onLost;
    std::function<void (const juce::XmlElement&)> onEvent;

private:
    std::atomic<int> nextId { 0 };
    juce::CriticalSection replyLock;
    std::map<int, std::unique_ptr<juce::XmlElement>> replies;
    juce::WaitableEvent replyArrived;
};

//==============================================================================
// Worker side
//==============================================================================
class WorkerBase : public juce::ChildProcessWorker
{
public:
    void handleMessageFromCoordinator (const juce::MemoryBlock& mb) override
    {
        auto xml = std::shared_ptr<juce::XmlElement> (fromBlock (mb).release());
        if (xml == nullptr) return;
        // plugins must be loaded and driven from the message thread
        juce::MessageManager::callAsync ([this, xml]
        {
            auto reply = handle (*xml);
            reply.setAttribute ("id", xml->getIntAttribute ("id"));
            sendMessageToCoordinator (toBlock (reply));
        });
    }

    void handleConnectionLost() override
    {
        juce::MessageManager::callAsync ([] { juce::JUCEApplicationBase::quit(); });
    }

    virtual juce::XmlElement handle (const juce::XmlElement&) = 0;
};

class ScanWorker final : public WorkerBase
{
public:
    juce::XmlElement handle (const juce::XmlElement& msg) override
    {
        juce::XmlElement reply ("REPLY");
        if (formats.getNumFormats() == 0) addFormats (formats);
        for (auto* f : formats.getFormats())
            if (f->getName() == msg.getStringAttribute ("format"))
            {
                juce::OwnedArray<juce::PluginDescription> found;
                f->findAllTypesForFile (found, msg.getStringAttribute ("file"));
                for (auto* d : found) reply.addChildElement (d->createXml().release());
            }
        return reply;
    }

    juce::AudioPluginFormatManager formats;
};

class HostWorker final : public WorkerBase,
                         private juce::Thread,
                         private juce::AudioProcessorParameter::Listener
{
public:
    HostWorker() : juce::Thread ("Sandboxed plugin") {}
    ~HostWorker() override
    {
        stopThread (2000);
        window.reset();
        plugin.reset();
    }

    juce::XmlElement handle (const juce::XmlElement& msg) override
    {
        juce::XmlElement reply ("REPLY");
        const auto type = msg.getStringAttribute ("type");
        if (type == "load")
        {
            addFormats (formats);
            juce::PluginDescription desc;
            if (auto* dx = msg.getChildByName ("PLUGIN")) desc.loadFromXml (*dx);
            juce::String error;
            plugin = formats.createPluginInstance (desc, msg.getDoubleAttribute ("rate"), msg.getIntAttribute ("block"), error);
            if (plugin == nullptr || ! memory.open (juce::File (msg.getStringAttribute ("shm"))))
            {
                reply.setAttribute ("error", plugin == nullptr ? error : "Could not map the shared memory");
                plugin.reset();
                return reply;
            }
            plugin->enableAllBuses();
            prepare (msg.getDoubleAttribute ("rate"), msg.getIntAttribute ("block"));
            reply.setAttribute ("ok", true);
            reply.setAttribute ("name", plugin->getName());
            reply.setAttribute ("ins", plugin->getTotalNumInputChannels());
            reply.setAttribute ("outs", plugin->getTotalNumOutputChannels());
            reply.setAttribute ("latency", plugin->getLatencySamples());
            reply.setAttribute ("tail", plugin->getTailLengthSeconds());
            reply.setAttribute ("midi", plugin->acceptsMidi());
            auto params = plugin->getParameters();
            for (int i = 0; i < params.size(); ++i)
            {
                auto* p = params[i];
                auto* px = reply.createNewChildElement ("PARAM");
                px->setAttribute ("name", p->getName (128));
                px->setAttribute ("label", p->getLabel());
                px->setAttribute ("value", (double) p->getValue());
                px->setAttribute ("default", (double) p->getDefaultValue());
                px->setAttribute ("steps", p->getNumSteps());
                px->setAttribute ("discrete", p->isDiscrete());
                px->setAttribute ("automatable", p->isAutomatable());
                p->addListener (this);
            }
            startThread (juce::Thread::Priority::highest);
        }
        else if (plugin == nullptr)
            reply.setAttribute ("error", "no plugin");
        else if (type == "prepare")
        {
            prepare (msg.getDoubleAttribute ("rate"), msg.getIntAttribute ("block"));
            reply.setAttribute ("latency", plugin->getLatencySamples());
        }
        else if (type == "getState")
        {
            juce::MemoryBlock mb;
            const juce::ScopedLock sl (processLock);
            plugin->getStateInformation (mb);
            reply.setAttribute ("state", mb.toBase64Encoding());
        }
        else if (type == "setState")
        {
            juce::MemoryBlock mb;
            mb.fromBase64Encoding (msg.getStringAttribute ("state"));
            {
                const juce::ScopedLock sl (processLock);
                plugin->setStateInformation (mb.getData(), (int) mb.getSize());
            }
            auto params = plugin->getParameters();
            for (int i = 0; i < params.size(); ++i)
                reply.createNewChildElement ("PARAM")->setAttribute ("value", (double) params[i]->getValue());
        }
        else if (type == "getText")
        {
            auto params = plugin->getParameters();
            const int i = msg.getIntAttribute ("index");
            if (juce::isPositiveAndBelow (i, params.size()))
                reply.setAttribute ("text", params[i]->getText ((float) msg.getDoubleAttribute ("value"), 64));
        }
        else if (type == "showEditor")
        {
            if (window == nullptr)
            {
                auto* editor = plugin->hasEditor() ? plugin->createEditorIfNeeded() : nullptr;
                if (editor == nullptr) editor = new juce::GenericAudioProcessorEditor (*plugin);
                window = std::make_unique<EditorWindow> (msg.getStringAttribute ("title"), editor);
            }
            window->setVisible (true);
            window->toFront (true);
        }
        return reply;
    }

private:
    struct EditorWindow final : public juce::DocumentWindow
    {
        EditorWindow (const juce::String& title, juce::AudioProcessorEditor* editor)
            : juce::DocumentWindow (title + "  [separate process]", juce::Colour (0xff23262b), juce::DocumentWindow::closeButton)
        {
            setUsingNativeTitleBar (true);
            setContentOwned (editor, true);
            setResizable (editor->isResizable(), false);
            setAlwaysOnTop (true);
            centreWithSize (getWidth(), getHeight());
        }
        void closeButtonPressed() override { setVisible (false); }
    };

    void prepare (double rate, int block)
    {
        const juce::ScopedLock sl (processLock);
        plugin->releaseResources();
        plugin->setRateAndBufferSizeDetails (rate, juce::jmin (block, Shared::maxBlock));
        plugin->prepareToPlay (rate, juce::jmin (block, Shared::maxBlock));
    }

    // plugin -> DAW parameter feed (any thread in this process)
    void parameterValueChanged (int index, float value) override
    {
        if (applyingFromHost) return;
        const juce::SpinLock::ScopedLockType sl (outLock);
        if (auto* s = memory.get()) s->toHost.push (index, value);
    }
    void parameterGestureChanged (int index, bool starting) override
    {
        const juce::SpinLock::ScopedLockType sl (outLock);
        if (auto* s = memory.get()) s->toHost.push (-1 - index, starting ? 1.0f : 0.0f);   // negative index = gesture
    }

    void run() override
    {
        auto* s = memory.get();
        uint32_t last = s->request.load (std::memory_order_acquire);
        uint32_t paramRead = s->toWorker.write.load();
        auto idleSince = juce::Time::getMillisecondCounterHiRes();
        juce::AudioBuffer<float> buffer;
        juce::MidiBuffer midi;
        std::array<float*, Shared::maxChannels> channels {};

        while (! threadShouldExit())
        {
            s->heartbeat.fetch_add (1, std::memory_order_relaxed);
            const auto r = s->request.load (std::memory_order_acquire);
            if (r == last)
            {
                // spin briefly after activity, then poll gently
                if (juce::Time::getMillisecondCounterHiRes() - idleSince < 2.0) std::this_thread::yield();
                else juce::Thread::sleep (1);
                continue;
            }
            last = r;

            auto params = plugin->getParameters();
            applyingFromHost = true;
            s->toWorker.drain (paramRead, [&] (const ParamChange& c)
            {
                if (juce::isPositiveAndBelow (c.index, params.size())) params[c.index]->setValue (c.value);
            });
            applyingFromHost = false;

            midi.clear();
            for (int pos = 0; pos + 6 <= s->midiSize;)
            {
                int32_t offset; uint16_t size;
                std::memcpy (&offset, s->midi + pos, 4);
                std::memcpy (&size, s->midi + pos + 4, 2);
                if (pos + 6 + size > s->midiSize) break;
                midi.addEvent (s->midi + pos + 6, size, offset);
                pos += 6 + size;
            }
            const int n = juce::jlimit (0, Shared::maxBlock, (int) s->numSamples);
            const int numCh = juce::jlimit (0, Shared::maxChannels, (int) s->numChannels);
            for (int ch = 0; ch < numCh; ++ch) channels[(size_t) ch] = s->audio + ch * Shared::maxBlock;
            buffer.setDataToReferTo (channels.data(), numCh, n);
            {
                const juce::ScopedLock sl (processLock);
                if (n > 0 && buffer.getNumChannels() >= juce::jmax (plugin->getTotalNumInputChannels(), plugin->getTotalNumOutputChannels()))
                    plugin->processBlock (buffer, midi);
            }
            s->done.store (r, std::memory_order_release);
            idleSince = juce::Time::getMillisecondCounterHiRes();
        }
    }

    juce::AudioPluginFormatManager formats;
    std::unique_ptr<juce::AudioPluginInstance> plugin;
    SharedMemory memory;
    juce::CriticalSection processLock;
    juce::SpinLock outLock;
    std::atomic<bool> applyingFromHost { false };
    std::unique_ptr<EditorWindow> window;
};

std::unique_ptr<WorkerBase> theWorker;

//==============================================================================
// Out-of-process scanner
//==============================================================================
class OutOfProcessScanner final : public juce::KnownPluginList::CustomScanner
{
public:
    bool findPluginTypesFor (juce::AudioPluginFormat& format, juce::OwnedArray<juce::PluginDescription>& result,
                             const juce::String& fileOrIdentifier) override
    {
        for (int attempt = 0; attempt < 2; ++attempt)
        {
            if (link == nullptr || link->lost)
            {
                link = std::make_unique<WorkerLink>();
                if (! link->start (scanWorkerId))
                {
                    // can't launch workers (e.g. sandboxed environment): scan in-process
                    link.reset();
                    format.findAllTypesForFile (result, fileOrIdentifier);
                    return true;
                }
            }
            juce::XmlElement msg ("REQUEST");
            msg.setAttribute ("type", "scan");
            msg.setAttribute ("format", format.getName());
            msg.setAttribute ("file", fileOrIdentifier);
            auto reply = link->request (msg, 60000);
            if (reply != nullptr)
            {
                for (auto* px : reply->getChildIterator())
                {
                    auto d = std::make_unique<juce::PluginDescription>();
                    if (d->loadFromXml (*px)) result.add (d.release());
                }
                return true;
            }
            if (shouldExit()) return true;
            // the worker crashed or hung on this plugin: restart it once to be sure, then give up
            link.reset();
        }
        return false;
    }

    void scanFinished() override { link.reset(); }

private:
    std::unique_ptr<WorkerLink> link;
};

//==============================================================================
// Sandboxed plugin proxy
//==============================================================================
/** A running host worker with the plugin loaded in it. */
struct WorkerSession
{
    std::unique_ptr<SharedMemory> memory;
    std::unique_ptr<WorkerLink> link;
    std::unique_ptr<juce::XmlElement> reply;   // the "load" reply: layout, latency, parameters

    bool start (const juce::PluginDescription& d, double rate, int block, juce::String& error)
    {
        memory = std::make_unique<SharedMemory>();
        if (! memory->create()) { error = "Could not create shared memory for the sandbox"; return false; }
        link = std::make_unique<WorkerLink>();
        if (! link->start (hostWorkerId)) { error = "Could not start the plugin process"; return false; }
        juce::XmlElement msg ("REQUEST");
        msg.setAttribute ("type", "load");
        msg.setAttribute ("rate", rate);
        msg.setAttribute ("block", block);
        msg.setAttribute ("shm", memory->file.getFullPathName());
        msg.addChildElement (d.createXml().release());
        reply = link->request (msg, 30000);
        if (reply == nullptr || ! reply->getBoolAttribute ("ok"))
        {
            error = reply != nullptr ? reply->getStringAttribute ("error") : "The plugin process did not respond (crashed while loading?)";
            return false;
        }
        return true;
    }
};

class SandboxedInstance;

class ProxyParameter final : public juce::HostedAudioProcessorParameter
{
public:
    ProxyParameter (SandboxedInstance& o, int i, const juce::XmlElement& x)
        : owner (o), index (i), name (x.getStringAttribute ("name")), label (x.getStringAttribute ("label")),
          defaultValue ((float) x.getDoubleAttribute ("default")), steps (x.getIntAttribute ("steps", 0x7fffffff)),
          discrete (x.getBoolAttribute ("discrete")), automatable (x.getBoolAttribute ("automatable", true)),
          value ((float) x.getDoubleAttribute ("value")) {}

    float getValue() const override { return value.load(); }
    void setValue (float v) override;
    float getDefaultValue() const override { return defaultValue; }
    juce::String getName (int maxLength) const override { return name.substring (0, maxLength); }
    juce::String getLabel() const override { return label; }
    juce::String getText (float v, int maxLength) const override;
    float getValueForText (const juce::String& t) const override { return juce::jlimit (0.0f, 1.0f, t.getFloatValue()); }
    int getNumSteps() const override { return steps; }
    bool isDiscrete() const override { return discrete; }
    bool isAutomatable() const override { return automatable; }
    juce::String getParameterID() const override { return juce::String (index); }

    void fromWorker (float v) { value = v; sendValueChangedMessageToListeners (v); }

    SandboxedInstance& owner;
    const int index;
    const juce::String name, label;
    const float defaultValue;
    const int steps;
    const bool discrete, automatable;
    std::atomic<float> value;
};

class SandboxedInstance final : public juce::AudioPluginInstance
{
public:
    SandboxedInstance (const juce::PluginDescription& d, WorkerSession&& session)
        : AudioPluginInstance (makeBuses (session.reply->getIntAttribute ("ins"), session.reply->getIntAttribute ("outs"))),
          description (d)
    {
        adopt (std::move (session));
        createParameters (*lastLoadReply);
    }

    ~SandboxedInstance() override
    {
        if (link != nullptr) link->onLost = nullptr;
        link.reset();   // kills the worker
    }

    /** Takes over a freshly started worker. */
    void adopt (WorkerSession&& session)
    {
        crashed = false;
        memory = std::move (session.memory);
        link = std::move (session.link);
        lastLoadReply = std::move (session.reply);
        link->onLost = [this] { crashed = true; };
        if (link->lost) crashed = true;
        auto* s = memory->get();
        paramRead = s->toHost.write.load();
        requestSeq = s->request.load();
        lastHeartbeat = s->heartbeat.load();
        lastHeartbeatTime = juce::Time::getMillisecondCounterHiRes();
        setLatencySamples (lastLoadReply->getIntAttribute ("latency"));
        tail = lastLoadReply->getDoubleAttribute ("tail");
        midiIn = lastLoadReply->getBoolAttribute ("midi");
    }

    void createParameters (const juce::XmlElement& reply)
    {
        juce::AudioProcessorParameterGroup root;
        int i = 0;
        for (auto* px : reply.getChildWithTagNameIterator ("PARAM"))
        {
            auto p = std::make_unique<ProxyParameter> (*this, i++, *px);
            proxies.push_back (p.get());
            root.addChild (std::move (p));
        }
        setHostedParameterTree (std::move (root));
    }

    bool restart()
    {
        juce::String error;
        WorkerSession session;
        if (! session.start (description, rate, juce::jmin (block, Shared::maxBlock), error)) return false;
        suspendProcessing (true);
        if (link != nullptr) link->onLost = nullptr;
        link.reset();
        adopt (std::move (session));
        suspendProcessing (false);
        if (cachedState.getSize() > 0) sendState (cachedState);
        for (auto* p : proxies) pushParameter (p->index, p->getValue());
        return true;
    }

    /** Checks the worker's heartbeat (any thread); a worker that died or hangs is marked crashed. */
    bool isCrashed()
    {
        if (! crashed.load() && memory != nullptr)
            if (auto* s = memory->get())
            {
                const auto hb = s->heartbeat.load (std::memory_order_relaxed);
                const double now = juce::Time::getMillisecondCounterHiRes();
                if (hb != lastHeartbeat.load()) { lastHeartbeat = hb; lastHeartbeatTime = now; }
                else if (now - lastHeartbeatTime.load() > 250.0) crashed = true;
            }
        return crashed.load();
    }

    // ---- AudioProcessor ----
    const juce::String getName() const override { return description.name; }
    void fillInPluginDescription (juce::PluginDescription& d) const override { d = description; }

    void prepareToPlay (double sampleRate, int maxBlock) override
    {
        rate = sampleRate;
        block = maxBlock;
        if (link == nullptr || crashed) return;
        juce::XmlElement msg ("REQUEST");
        msg.setAttribute ("type", "prepare");
        msg.setAttribute ("rate", sampleRate);
        msg.setAttribute ("block", juce::jmin (maxBlock, Shared::maxBlock));
        if (auto r = link->request (msg, 10000)) setLatencySamples (r->getIntAttribute ("latency"));
    }
    void releaseResources() override {}
    double getTailLengthSeconds() const override { return tail; }
    bool acceptsMidi() const override  { return midiIn; }
    bool producesMidi() const override { return false; }
    bool hasEditor() const override    { return true; }
    juce::AudioProcessorEditor* createEditor() override;
    int getNumPrograms() override { return 1; }
    int getCurrentProgram() override { return 0; }
    void setCurrentProgram (int) override {}
    const juce::String getProgramName (int) override { return {}; }
    void changeProgramName (int, const juce::String&) override {}

    void getStateInformation (juce::MemoryBlock& dest) override
    {
        if (link != nullptr && ! crashed)
        {
            juce::XmlElement msg ("REQUEST");
            msg.setAttribute ("type", "getState");
            if (auto r = link->request (msg, 5000))
            {
                juce::MemoryBlock mb;
                mb.fromBase64Encoding (r->getStringAttribute ("state"));
                cachedState = mb;
            }
        }
        dest = cachedState;   // after a crash: the last state seen
    }

    void setStateInformation (const void* data, int size) override
    {
        cachedState = juce::MemoryBlock (data, (size_t) size);
        sendState (cachedState);
    }

    void processBlock (juce::AudioBuffer<double>&, juce::MidiBuffer&) override { jassertfalse; }

    void processBlock (juce::AudioBuffer<float>& buffer, juce::MidiBuffer& midi) override
    {
        auto* s = memory != nullptr ? memory->get() : nullptr;
        if (s == nullptr || crashed)
        {
            buffer.clear();
            midi.clear();
            return;
        }
        const int total = buffer.getNumSamples();
        for (int start = 0; start < total; start += Shared::maxBlock)
            processChunk (*s, buffer, midi, start, juce::jmin (Shared::maxBlock, total - start));
        midi.clear();

        // parameter changes made inside the plugin (its own editor) flow back here
        s->toHost.drain (paramRead, [this] (const ParamChange& c)
        {
            if (c.index >= 0 && c.index < (int) proxies.size()) proxies[(size_t) c.index]->fromWorker (c.value);
            else if (c.index < 0 && -1 - c.index < (int) proxies.size())
            {
                auto* p = proxies[(size_t) (-1 - c.index)];
                if (c.value > 0.5f) p->beginChangeGesture(); else p->endChangeGesture();
            }
        });
    }

    void pushParameter (int index, float value)
    {
        if (auto* s = memory != nullptr ? memory->get() : nullptr)
        {
            const juce::SpinLock::ScopedLockType sl (paramLock);
            s->toWorker.push (index, value);
        }
    }

    juce::String textFor (int index, float value) const
    {
        if (link != nullptr && ! crashed && juce::MessageManager::existsAndIsCurrentThread())
        {
            juce::XmlElement msg ("REQUEST");
            msg.setAttribute ("type", "getText");
            msg.setAttribute ("index", index);
            msg.setAttribute ("value", (double) value);
            if (auto r = link->request (msg, 300)) return r->getStringAttribute ("text");
        }
        return juce::String (value, 3);
    }

    void showEditorWindow()
    {
        if (link == nullptr || crashed) return;
        juce::XmlElement msg ("REQUEST");
        msg.setAttribute ("type", "showEditor");
        msg.setAttribute ("title", description.name);
        link->request (msg, 10000);
    }

    juce::PluginDescription description;

private:
    static BusesProperties makeBuses (int ins, int outs)
    {
        BusesProperties b;
        auto setFor = [] (int n) { return n == 1 ? juce::AudioChannelSet::mono() : n == 2 ? juce::AudioChannelSet::stereo()
                                                                                         : juce::AudioChannelSet::discreteChannels (n); };
        if (ins > 0)  b.addBus (true, "Input", setFor (ins), true);
        if (outs > 0) b.addBus (false, "Output", setFor (outs), true);
        return b;
    }

    void sendState (const juce::MemoryBlock& mb)
    {
        if (link == nullptr || crashed) return;
        juce::XmlElement msg ("REQUEST");
        msg.setAttribute ("type", "setState");
        msg.setAttribute ("state", mb.toBase64Encoding());
        if (auto r = link->request (msg, 10000))
        {
            int i = 0;
            for (auto* px : r->getChildWithTagNameIterator ("PARAM"))
            {
                if (i < (int) proxies.size()) proxies[(size_t) i]->fromWorker ((float) px->getDoubleAttribute ("value"));
                ++i;
            }
        }
    }

    void processChunk (Shared& s, juce::AudioBuffer<float>& buffer, const juce::MidiBuffer& midi, int start, int n)
    {
        // the worker missed a deadline earlier and is still busy: skip rather than race it
        if (s.done.load (std::memory_order_acquire) != requestSeq)
        {
            buffer.clear (start, n);
            return;
        }
        const int numCh = juce::jmin (buffer.getNumChannels(), (int) Shared::maxChannels);
        for (int ch = 0; ch < numCh; ++ch)
            std::memcpy (s.audio + ch * Shared::maxBlock, buffer.getReadPointer (ch, start), sizeof (float) * (size_t) n);
        int pos = 0;
        for (const auto meta : midi)
        {
            if (meta.samplePosition < start || meta.samplePosition >= start + n) continue;
            const int size = meta.numBytes;
            if (pos + 6 + size > Shared::midiBytes) break;
            const int32_t offset = meta.samplePosition - start;
            const uint16_t sz = (uint16_t) size;
            std::memcpy (s.midi + pos, &offset, 4);
            std::memcpy (s.midi + pos + 4, &sz, 2);
            std::memcpy (s.midi + pos + 6, meta.data, (size_t) size);
            pos += 6 + size;
        }
        s.midiSize = pos;
        s.numSamples = n;
        s.numChannels = numCh;
        s.request.store (++requestSeq, std::memory_order_release);

        // wait for the worker: generous deadline, but never forever
        const double blockMs = 1000.0 * n / juce::jmax (1.0, rate);
        const double deadline = juce::Time::getMillisecondCounterHiRes() + juce::jmax (20.0, blockMs * 4.0);
        int spins = 0;
        while (s.done.load (std::memory_order_acquire) != requestSeq)
        {
            if (crashed || juce::Time::getMillisecondCounterHiRes() > deadline)
            {
                buffer.clear (start, n);
                ++missedDeadlines;
                isCrashed();   // dead or hung workers are noticed here, not only by the pipe ping
                return;
            }
            if (++spins > 64) std::this_thread::yield();
        }
        for (int ch = 0; ch < numCh; ++ch)
            std::memcpy (buffer.getWritePointer (ch, start), s.audio + ch * Shared::maxBlock, sizeof (float) * (size_t) n);
    }

    std::unique_ptr<SharedMemory> memory;
    std::unique_ptr<WorkerLink> link;
    std::unique_ptr<juce::XmlElement> lastLoadReply;
    std::vector<ProxyParameter*> proxies;
    juce::SpinLock paramLock;
    juce::MemoryBlock cachedState;
    std::atomic<bool> crashed { false };
    std::atomic<uint32_t> lastHeartbeat { 0 };
    std::atomic<double> lastHeartbeatTime { 0.0 };
    uint32_t requestSeq = 0, paramRead = 0;
    double rate = 44100.0, tail = 0;
    int block = 512;
    bool midiIn = false;

public:
    std::atomic<int> missedDeadlines { 0 };
};

void ProxyParameter::setValue (float v)
{
    value = v;
    owner.pushParameter (index, v);
}

juce::String ProxyParameter::getText (float v, int maxLength) const
{
    return owner.textFor (index, v).substring (0, maxLength);
}

/** Shown in the DAW: the plugin's own window lives in the worker process. */
class SandboxEditor final : public juce::AudioProcessorEditor,
                            private juce::Timer
{
public:
    explicit SandboxEditor (SandboxedInstance& p) : juce::AudioProcessorEditor (p), instance (p)
    {
        show.onClick = [this] { instance.showEditorWindow(); };
        restart.onClick = [this] { instance.restart(); refresh(); };
        addAndMakeVisible (show);
        addAndMakeVisible (restart);
        addAndMakeVisible (status);
        status.setJustificationType (juce::Justification::centred);
        setSize (380, 120);
        refresh();
        startTimerHz (4);
        juce::MessageManager::callAsync ([safe = juce::Component::SafePointer<SandboxEditor> (this)]
        {
            if (safe != nullptr) safe->instance.showEditorWindow();
        });
    }

    ~SandboxEditor() override { instance.editorBeingDeleted (this); }

    void paint (juce::Graphics& g) override { g.fillAll (juce::Colour (0xff23262b)); }
    void resized() override
    {
        auto r = getLocalBounds().reduced (12);
        status.setBounds (r.removeFromTop (48));
        r.removeFromTop (8);
        show.setBounds (r.removeFromLeft (r.getWidth() / 2).reduced (4, 0));
        restart.setBounds (r.reduced (4, 0));
    }

private:
    void timerCallback() override { refresh(); }
    void refresh()
    {
        const bool crashed = instance.isCrashed();
        status.setText (crashed ? instance.getName() + " crashed. The DAW is fine; its last state is kept."
                                : instance.getName() + " runs in a separate process.",
                        juce::dontSendNotification);
        status.setColour (juce::Label::textColourId, crashed ? juce::Colour (0xffe0484f) : juce::Colours::white);
        show.setEnabled (! crashed);
        restart.setVisible (crashed);
    }

    SandboxedInstance& instance;
    juce::TextButton show { "Show Plugin Window" }, restart { "Restart Plugin" };
    juce::Label status;
};

juce::AudioProcessorEditor* SandboxedInstance::createEditor() { return new SandboxEditor (*this); }
}

//==============================================================================
namespace PluginSandbox
{
bool runWorkerIfRequested (const juce::String& commandLine)
{
    std::unique_ptr<WorkerBase> w;
    if (commandLine.contains (scanWorkerId)) w = std::make_unique<ScanWorker>();
    else if (commandLine.contains (hostWorkerId)) w = std::make_unique<HostWorker>();
    else return false;

    if (! w->initialiseFromCommandLine (commandLine, commandLine.contains (scanWorkerId) ? scanWorkerId : hostWorkerId, pipeTimeoutMs))
    {
        juce::JUCEApplicationBase::quit();
        return true;
    }
    theWorker = std::move (w);
    return true;
}

std::unique_ptr<juce::KnownPluginList::CustomScanner> createOutOfProcessScanner()
{
    return std::make_unique<OutOfProcessScanner>();
}

std::unique_ptr<juce::AudioPluginInstance> createSandboxedInstance (const juce::PluginDescription& d, double sampleRate,
                                                                    int blockSize, juce::String& error)
{
    WorkerSession session;
    if (! session.start (d, sampleRate, juce::jmin (blockSize, Shared::maxBlock), error)) return nullptr;
    auto inst = std::make_unique<SandboxedInstance> (d, std::move (session));
    inst->setRateAndBufferSizeDetails (sampleRate, blockSize);
    return inst;
}

bool restartSandboxed (juce::AudioPluginInstance& instance)
{
    auto* s = dynamic_cast<SandboxedInstance*> (&instance);
    return s != nullptr && s->restart();
}

void shutdownWorker() { theWorker.reset(); }

bool isSandboxed (juce::AudioPluginInstance& instance, bool* crashed)
{
    auto* s = dynamic_cast<SandboxedInstance*> (&instance);
    if (crashed != nullptr) *crashed = s != nullptr && s->isCrashed();
    return s != nullptr;
}
}
