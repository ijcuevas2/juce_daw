#include "ClapHost.h"

#if JUCEDAW_HAS_CLAP

#include <clap/clap.h>

#if JUCE_LINUX || JUCE_BSD
 #include <poll.h>
#endif

namespace
{
thread_local bool isClapAudioThread = false;

//==============================================================================
/** A loaded .clap binary. Shared by every instance created from it; deinit()ed when the last one goes. */
struct ClapModule
{
    juce::DynamicLibrary library;
    const clap_plugin_entry_t* entry = nullptr;
    const clap_plugin_factory_t* factory = nullptr;
    juce::String path;

    ~ClapModule()
    {
        if (entry != nullptr) entry->deinit();
        library.close();
    }

    static juce::File binaryFor (const juce::File& f)
    {
        if (f.isDirectory())   // macOS bundle
        {
            auto macos = f.getChildFile ("Contents").getChildFile ("MacOS");
            auto files = macos.findChildFiles (juce::File::findFiles, false);
            if (! files.isEmpty()) return files.getFirst();
        }
        return f;
    }

    static std::shared_ptr<ClapModule> load (const juce::String& path, juce::String& error)
    {
        static std::map<juce::String, std::weak_ptr<ClapModule>> cache;   // message thread only
        if (auto existing = cache[path].lock()) return existing;

        auto m = std::make_shared<ClapModule>();
        m->path = path;
        if (! m->library.open (binaryFor (juce::File (path)).getFullPathName()))
        {
            error = "Could not load " + path;
            return nullptr;
        }
        m->entry = static_cast<const clap_plugin_entry_t*> (m->library.getFunction ("clap_entry"));
        if (m->entry == nullptr || ! clap_version_is_compatible (m->entry->clap_version))
        {
            m->entry = nullptr;
            error = path + " is not a compatible CLAP plugin";
            return nullptr;
        }
        if (! m->entry->init (path.toRawUTF8()))
        {
            m->entry = nullptr;
            error = path + ": plugin entry failed to initialise";
            return nullptr;
        }
        m->factory = static_cast<const clap_plugin_factory_t*> (m->entry->get_factory (CLAP_PLUGIN_FACTORY_ID));
        if (m->factory == nullptr)
        {
            error = path + " has no plugin factory";
            return nullptr;
        }
        cache[path] = m;
        return m;
    }
};

bool hasFeature (const clap_plugin_descriptor_t* d, const char* feature)
{
    if (d->features == nullptr) return false;
    for (auto f = d->features; *f != nullptr; ++f)
        if (std::strcmp (*f, feature) == 0) return true;
    return false;
}

//==============================================================================
/** Audio port layout read from a plugin (name + channel count per port). */
struct PortLayout
{
    std::vector<std::pair<juce::String, int>> inputs, outputs;
    int totalInputs() const  { int n = 0; for (auto& p : inputs) n += p.second; return n; }
    int totalOutputs() const { int n = 0; for (auto& p : outputs) n += p.second; return n; }
};

class ClapInstance;

class ClapParameter final : public juce::HostedAudioProcessorParameter
{
public:
    ClapParameter (ClapInstance& o, const clap_param_info_t& info, double initial)
        : owner (o), id (info.id), cookie (info.cookie), name (juce::String::fromUTF8 (info.name)),
          module (juce::String::fromUTF8 (info.module)), minValue (info.min_value), maxValue (info.max_value),
          defaultValue (info.default_value), flags (info.flags), value (initial) {}

    float getValue() const override             { return toNormalised (value.load()); }
    void  setValue (float newValue) override;
    float getDefaultValue() const override      { return toNormalised (defaultValue); }
    juce::String getName (int maxLength) const override { return name.substring (0, maxLength); }
    juce::String getLabel() const override      { return {}; }
    juce::String getText (float normalised, int maxLength) const override;
    float getValueForText (const juce::String& text) const override;
    bool isDiscrete() const override            { return (flags & CLAP_PARAM_IS_STEPPED) != 0; }
    int  getNumSteps() const override           { return isDiscrete() ? juce::jmax (2, (int) std::lround (maxValue - minValue) + 1) : juce::AudioProcessor::getDefaultNumParameterSteps(); }
    bool isAutomatable() const override         { return (flags & CLAP_PARAM_IS_AUTOMATABLE) != 0; }
    bool isBoolean() const override             { return isDiscrete() && std::abs (maxValue - minValue - 1.0) < 1.0e-9; }
    juce::String getParameterID() const override { return juce::String ((juce::int64) id); }
    juce::StringArray getAllValueStrings() const override { return {}; }

    float  toNormalised (double v) const  { return maxValue > minValue ? (float) ((v - minValue) / (maxValue - minValue)) : 0.0f; }
    double fromNormalised (float n) const { return minValue + (double) juce::jlimit (0.0f, 1.0f, n) * (maxValue - minValue); }

    /** The plugin reported a new value (audio or main thread). */
    void valueFromPlugin (double v)
    {
        value = v;
        sendValueChangedMessageToListeners (toNormalised (v));
    }

    ClapInstance& owner;
    const clap_id id;
    void* const cookie;
    const juce::String name, module;
    const double minValue, maxValue, defaultValue;
    const clap_param_info_flags flags;
    std::atomic<double> value;
};

//==============================================================================
/** Fixed-capacity event list handed to clap_plugin::process (no allocation on the audio thread). */
struct EventList
{
    static constexpr size_t capacity = 64 * 1024;
    std::vector<uint8_t> storage = std::vector<uint8_t> (capacity);
    std::vector<uint32_t> offsets = std::vector<uint32_t> (4096);
    size_t used = 0, count = 0;

    void clear() { used = 0; count = 0; }

    bool push (const clap_event_header_t* e)
    {
        const size_t size = (e->size + 7u) & ~size_t (7);
        if (used + size > storage.size() || count >= offsets.size()) return false;
        std::memcpy (storage.data() + used, e, e->size);
        offsets[count++] = (uint32_t) used;
        used += size;
        return true;
    }

    /** Stable sort by time: events were pushed in time order per source; merge parameter events (time 0) first. */
    const clap_event_header_t* get (uint32_t i) const { return reinterpret_cast<const clap_event_header_t*> (storage.data() + offsets[i]); }

    clap_input_events_t asInput()
    {
        clap_input_events_t in {};
        in.ctx = this;
        in.size = [] (const clap_input_events_t* l) -> uint32_t { return (uint32_t) static_cast<EventList*> (l->ctx)->count; };
        in.get  = [] (const clap_input_events_t* l, uint32_t i) -> const clap_event_header_t*
        {
            auto* self = static_cast<EventList*> (l->ctx);
            return i < self->count ? self->get (i) : nullptr;
        };
        return in;
    }
};

//==============================================================================
class ClapEditor;

class ClapInstance final : public juce::AudioPluginInstance,
                           private juce::Timer
{
public:
    ClapInstance (std::shared_ptr<ClapModule> m, const clap_plugin_descriptor_t* d, const PortLayout& layout)
        : AudioPluginInstance (makeBuses (layout)), module (std::move (m)), descriptor (d)
    {
        host.clap_version = CLAP_VERSION;
        host.host_data = this;
        host.name = "JuceDAW";
        host.vendor = "JuceDAW";
        host.url = "";
        host.version = JUCE_APPLICATION_VERSION_STRING;
        host.get_extension = [] (const clap_host_t* h, const char* id) { return self (h)->getHostExtension (id); };
        host.request_restart = [] (const clap_host_t* h) { self (h)->restartRequested = true; };
        host.request_process = [] (const clap_host_t*) {};
        host.request_callback = [] (const clap_host_t* h) { self (h)->callbackRequested = true; };
        setupHostExtensions();
    }

    ~ClapInstance() override
    {
        stopTimer();
        timers.clear();
        if (plugin != nullptr)
        {
            if (active) { plugin->deactivate (plugin); active = false; }
            plugin->destroy (plugin);
        }
    }

    bool create (juce::String& error)
    {
        plugin = module->factory->create_plugin (module->factory, &host, descriptor->id);
        if (plugin == nullptr) { error = "The CLAP factory could not create " + juce::String (descriptor->name); return false; }
        if (! plugin->init (plugin))
        {
            plugin->destroy (plugin);
            plugin = nullptr;
            error = juce::String (descriptor->name) + " failed to initialise";
            return false;
        }
        params     = static_cast<const clap_plugin_params_t*>      (plugin->get_extension (plugin, CLAP_EXT_PARAMS));
        state      = static_cast<const clap_plugin_state_t*>       (plugin->get_extension (plugin, CLAP_EXT_STATE));
        latencyExt = static_cast<const clap_plugin_latency_t*>     (plugin->get_extension (plugin, CLAP_EXT_LATENCY));
        tailExt    = static_cast<const clap_plugin_tail_t*>        (plugin->get_extension (plugin, CLAP_EXT_TAIL));
        gui        = static_cast<const clap_plugin_gui_t*>         (plugin->get_extension (plugin, CLAP_EXT_GUI));
        timerExt   = static_cast<const clap_plugin_timer_support_t*> (plugin->get_extension (plugin, CLAP_EXT_TIMER_SUPPORT));
        fdExt      = static_cast<const clap_plugin_posix_fd_support_t*> (plugin->get_extension (plugin, CLAP_EXT_POSIX_FD_SUPPORT));
        notePorts  = static_cast<const clap_plugin_note_ports_t*>  (plugin->get_extension (plugin, CLAP_EXT_NOTE_PORTS));
        audioPorts = static_cast<const clap_plugin_audio_ports_t*> (plugin->get_extension (plugin, CLAP_EXT_AUDIO_PORTS));

        if (notePorts != nullptr && notePorts->count (plugin, true) > 0)
        {
            clap_note_port_info_t info {};
            if (notePorts->get (plugin, 0, true, &info))
            {
                acceptsNotes = true;
                useClapNotes = (info.supported_dialects & CLAP_NOTE_DIALECT_CLAP) != 0
                               && ! ((info.preferred_dialect & CLAP_NOTE_DIALECT_MIDI) != 0 && (info.supported_dialects & CLAP_NOTE_DIALECT_MIDI) != 0);
                midiDialect = (info.supported_dialects & CLAP_NOTE_DIALECT_MIDI) != 0;
            }
        }
        readPortLayout();
        rebuildParameters();
        startTimerHz (30);   // main-thread callbacks, restarts, fd polling
        return true;
    }

    // ---- AudioProcessor ----
    const juce::String getName() const override { return juce::String::fromUTF8 (descriptor->name); }
    void fillInPluginDescription (juce::PluginDescription& d) const override
    {
        d.name = juce::String::fromUTF8 (descriptor->name);
        d.descriptiveName = juce::String::fromUTF8 (descriptor->description != nullptr ? descriptor->description : descriptor->name);
        d.pluginFormatName = ClapPluginFormat::formatName();
        d.category = hasFeature (descriptor, CLAP_PLUGIN_FEATURE_INSTRUMENT) ? "Instrument" : "Effect";
        d.manufacturerName = juce::String::fromUTF8 (descriptor->vendor != nullptr ? descriptor->vendor : "");
        d.version = juce::String::fromUTF8 (descriptor->version != nullptr ? descriptor->version : "");
        d.fileOrIdentifier = module->path;
        d.uniqueId = d.deprecatedUid = ClapPluginFormat::idHash (descriptor->id);
        d.isInstrument = hasFeature (descriptor, CLAP_PLUGIN_FEATURE_INSTRUMENT);
        d.numInputChannels = getTotalNumInputChannels();
        d.numOutputChannels = getTotalNumOutputChannels();
        d.hasSharedContainer = false;
        d.hasARAExtension = false;
    }

    void prepareToPlay (double sampleRate, int maxBlock) override
    {
        if (active) deactivate();
        const int channels = juce::jmax (1, getTotalNumInputChannels());
        inputCopy.setSize (channels, juce::jmax (1, maxBlock), false, true, false);
        silence.setSize (1, juce::jmax (1, maxBlock), false, true, false);
        silence.clear();
        currentRate = sampleRate;
        currentBlock = maxBlock;
        active = plugin->activate (plugin, sampleRate, 1, (uint32_t) juce::jmax (1, maxBlock));
        processingStarted = false;
        if (latencyExt != nullptr && active) setLatencySamples ((int) latencyExt->get (plugin));
    }

    void releaseResources() override { if (active) deactivate(); }

    double getTailLengthSeconds() const override
    {
        if (tailExt == nullptr || plugin == nullptr || currentRate <= 0) return 0.0;
        const auto t = tailExt->get (plugin);
        return t >= INT32_MAX ? 3600.0 : (double) t / currentRate;
    }

    bool acceptsMidi() const override  { return acceptsNotes; }
    bool producesMidi() const override { return false; }
    bool hasEditor() const override    { return gui != nullptr; }
    juce::AudioProcessorEditor* createEditor() override;

    int getNumPrograms() override { return 1; }
    int getCurrentProgram() override { return 0; }
    void setCurrentProgram (int) override {}
    const juce::String getProgramName (int) override { return {}; }
    void changeProgramName (int, const juce::String&) override {}

    void getStateInformation (juce::MemoryBlock& dest) override
    {
        dest.reset();
        if (state == nullptr) return;
        juce::MemoryOutputStream out (dest, false);
        clap_ostream_t os { &out, [] (const clap_ostream_t* s, const void* buffer, uint64_t size) -> int64_t
        {
            return static_cast<juce::MemoryOutputStream*> (s->ctx)->write (buffer, (size_t) size) ? (int64_t) size : -1;
        } };
        state->save (plugin, &os);
    }

    void setStateInformation (const void* data, int size) override
    {
        if (state == nullptr) return;
        juce::MemoryInputStream in (data, (size_t) size, false);
        clap_istream_t is { &in, [] (const clap_istream_t* s, void* buffer, uint64_t n) -> int64_t
        {
            return static_cast<juce::MemoryInputStream*> (s->ctx)->read (buffer, (int) juce::jmin<uint64_t> (n, (uint64_t) INT32_MAX));
        } };
        state->load (plugin, &is);
        refreshParameterValues();
    }

    void processBlock (juce::AudioBuffer<double>&, juce::MidiBuffer&) override { jassertfalse; }

    void processBlock (juce::AudioBuffer<float>& buffer, juce::MidiBuffer& midi) override
    {
        isClapAudioThread = true;
        const int n = buffer.getNumSamples();
        if (! active || n <= 0 || n > currentBlock)
        {
            buffer.clear();
            return;
        }
        if (! processingStarted)
        {
            processingStarted = plugin->start_processing (plugin);
            if (! processingStarted) { buffer.clear(); return; }
        }

        // inputs are copied because CLAP inputs and outputs are separate buffers
        const int numIn = getTotalNumInputChannels(), numOut = getTotalNumOutputChannels();
        for (int ch = 0; ch < numIn; ++ch) inputCopy.copyFrom (ch, 0, buffer, ch, 0, n);

        int inChannel = 0;
        for (size_t p = 0; p < inPorts.size(); ++p)
        {
            auto& b = inPorts[p];
            for (uint32_t c = 0; c < b.channel_count; ++c)
            {
                const int src = inChannel + (int) c;
                inPointers[p][c] = src < numIn ? inputCopy.getWritePointer (src) : silence.getWritePointer (0);
            }
            b.data32 = inPointers[p].data();
            inChannel += (int) b.channel_count;
        }
        int outChannel = 0;
        for (size_t p = 0; p < outPorts.size(); ++p)
        {
            auto& b = outPorts[p];
            for (uint32_t c = 0; c < b.channel_count; ++c)
            {
                const int dst = outChannel + (int) c;
                outPointers[p][c] = dst < numOut ? buffer.getWritePointer (dst) : scratchOut.getWritePointer ((int) c);
            }
            b.data32 = outPointers[p].data();
            outChannel += (int) b.channel_count;
        }

        // events: queued parameter changes at time 0, then MIDI in time order
        inEvents.clear();
        {
            const juce::SpinLock::ScopedLockType sl (paramQueueLock);
            for (size_t i = 0; i < numQueuedParams; ++i)
            {
                auto& q = paramQueue[i];
                clap_event_param_value_t e {};
                e.header = { sizeof (e), 0, CLAP_CORE_EVENT_SPACE_ID, CLAP_EVENT_PARAM_VALUE, 0 };
                e.param_id = q.param->id;
                e.cookie = q.param->cookie;
                e.note_id = -1; e.port_index = -1; e.channel = -1; e.key = -1;
                e.value = q.value;
                inEvents.push (&e.header);
            }
            numQueuedParams = 0;
        }
        if (acceptsNotes)
            for (const auto meta : midi)
            {
                const auto m = meta.getMessage();
                const uint32_t time = (uint32_t) juce::jlimit (0, n - 1, meta.samplePosition);
                if (useClapNotes && (m.isNoteOn() || m.isNoteOff()))
                {
                    clap_event_note_t e {};
                    e.header = { sizeof (e), time, CLAP_CORE_EVENT_SPACE_ID, (uint16_t) (m.isNoteOn() ? CLAP_EVENT_NOTE_ON : CLAP_EVENT_NOTE_OFF), 0 };
                    e.note_id = -1;
                    e.port_index = 0;
                    e.channel = (int16_t) (m.getChannel() - 1);
                    e.key = (int16_t) m.getNoteNumber();
                    e.velocity = m.getFloatVelocity();
                    inEvents.push (&e.header);
                }
                else if ((midiDialect || ! useClapNotes) && m.getRawDataSize() <= 3)
                {
                    clap_event_midi_t e {};
                    e.header = { sizeof (e), time, CLAP_CORE_EVENT_SPACE_ID, CLAP_EVENT_MIDI, 0 };
                    e.port_index = 0;
                    for (int i = 0; i < m.getRawDataSize(); ++i) e.data[i] = m.getRawData()[i];
                    inEvents.push (&e.header);
                }
            }
        midi.clear();

        clap_event_transport_t transport {};
        fillTransport (transport);

        auto in = inEvents.asInput();
        clap_output_events_t out { this, [] (const clap_output_events_t* l, const clap_event_header_t* e)
        {
            static_cast<ClapInstance*> (l->ctx)->handleOutputEvent (e);
            return true;
        } };

        clap_process_t proc {};
        proc.steady_time = steadyTime;
        proc.frames_count = (uint32_t) n;
        proc.transport = &transport;
        proc.audio_inputs = inPorts.data();
        proc.audio_outputs = outPorts.data();
        proc.audio_inputs_count = (uint32_t) inPorts.size();
        proc.audio_outputs_count = (uint32_t) outPorts.size();
        proc.in_events = &in;
        proc.out_events = &out;
        if (plugin->process (plugin, &proc) == CLAP_PROCESS_ERROR)
            buffer.clear();
        steadyTime += n;
        for (int ch = outChannel; ch < buffer.getNumChannels(); ++ch)
            if (ch >= numIn) buffer.clear (ch, 0, n);
    }

    // ---- called by ClapParameter ----
    void queueParameter (ClapParameter& p, double value)
    {
        if (active && processingStarted)
        {
            const juce::SpinLock::ScopedLockType sl (paramQueueLock);
            for (size_t i = 0; i < numQueuedParams; ++i)
                if (paramQueue[i].param == &p) { paramQueue[i].value = value; return; }
            if (numQueuedParams < paramQueue.size()) paramQueue[numQueuedParams++] = { &p, value };
            return;
        }
        // not processing: hand it over directly through flush (main thread)
        if (params != nullptr && juce::MessageManager::existsAndIsCurrentThread())
        {
            EventList list;
            clap_event_param_value_t e {};
            e.header = { sizeof (e), 0, CLAP_CORE_EVENT_SPACE_ID, CLAP_EVENT_PARAM_VALUE, 0 };
            e.param_id = p.id; e.cookie = p.cookie; e.note_id = -1; e.port_index = -1; e.channel = -1; e.key = -1; e.value = value;
            list.push (&e.header);
            auto in = list.asInput();
            clap_output_events_t out { this, [] (const clap_output_events_t* l, const clap_event_header_t* ev)
            {
                static_cast<ClapInstance*> (l->ctx)->handleOutputEvent (ev);
                return true;
            } };
            params->flush (plugin, &in, &out);
        }
    }

    juce::String valueToText (const ClapParameter& p, double v) const
    {
        char text[256] = {};
        if (params != nullptr && params->value_to_text != nullptr && params->value_to_text (plugin, p.id, v, text, sizeof (text)))
            return juce::String::fromUTF8 (text);
        return juce::String (v, 3);
    }

    bool textToValue (const ClapParameter& p, const juce::String& t, double& v) const
    {
        return params != nullptr && params->text_to_value != nullptr && params->text_to_value (plugin, p.id, t.toRawUTF8(), &v);
    }

    // ---- GUI ----
    const clap_plugin_t* plugin = nullptr;
    const clap_plugin_gui_t* gui = nullptr;
    std::function<void (int, int)> onGuiResizeRequest;

private:
    static ClapInstance* self (const clap_host_t* h) { return static_cast<ClapInstance*> (h->host_data); }

    static BusesProperties makeBuses (const PortLayout& layout)
    {
        BusesProperties buses;
        auto setFor = [] (int n) { return n == 1 ? juce::AudioChannelSet::mono() : n == 2 ? juce::AudioChannelSet::stereo()
                                                                                         : juce::AudioChannelSet::discreteChannels (n); };
        for (auto& [name, n] : layout.inputs)  buses.addBus (true, name, setFor (n), true);
        for (auto& [name, n] : layout.outputs) buses.addBus (false, name, setFor (n), true);
        return buses;
    }

    struct Timer final : public juce::Timer
    {
        Timer (ClapInstance& o, clap_id i) : owner (o), id (i) {}
        void timerCallback() override { if (owner.timerExt != nullptr) owner.timerExt->on_timer (owner.plugin, id); }
        ClapInstance& owner;
        clap_id id;
    };

    void setupHostExtensions()
    {
        hostLog.log = [] (const clap_host_t*, clap_log_severity severity, const char* msg)
        {
            juce::ignoreUnused (severity, msg);
            if (severity >= CLAP_LOG_ERROR) { DBG ("CLAP: " << msg); }
        };
        hostThreadCheck.is_main_thread = [] (const clap_host_t*) { return juce::MessageManager::existsAndIsCurrentThread(); };
        hostThreadCheck.is_audio_thread = [] (const clap_host_t*) { return isClapAudioThread; };
        hostParams.rescan = [] (const clap_host_t* h, clap_param_rescan_flags flags)
        {
            if (flags & CLAP_PARAM_RESCAN_VALUES) self (h)->valuesDirty = true;
        };
        hostParams.clear = [] (const clap_host_t*, clap_id, clap_param_clear_flags) {};
        hostParams.request_flush = [] (const clap_host_t*) {};
        hostState.mark_dirty = [] (const clap_host_t* h) { self (h)->updateHostDisplay (ChangeDetails().withNonParameterStateChanged (true)); };
        hostLatency.changed = [] (const clap_host_t* h) { self (h)->restartRequested = true; };
        hostAudioPorts.is_rescan_flag_supported = [] (const clap_host_t*, uint32_t) { return false; };
        hostAudioPorts.rescan = [] (const clap_host_t*, uint32_t) {};
        hostNotePorts.supported_dialects = [] (const clap_host_t*) -> uint32_t { return CLAP_NOTE_DIALECT_CLAP | CLAP_NOTE_DIALECT_MIDI; };
        hostNotePorts.rescan = [] (const clap_host_t*, uint32_t) {};
        hostGui.resize_hints_changed = [] (const clap_host_t*) {};
        hostGui.request_resize = [] (const clap_host_t* h, uint32_t w, uint32_t hh)
        {
            auto* s = self (h);
            juce::MessageManager::callAsync ([safe = juce::WeakReference<ClapInstance> (s), w, hh]
            {
                if (safe != nullptr && safe->onGuiResizeRequest) safe->onGuiResizeRequest ((int) w, (int) hh);
            });
            return true;
        };
        hostGui.request_show = [] (const clap_host_t*) { return false; };
        hostGui.request_hide = [] (const clap_host_t*) { return false; };
        hostGui.closed = [] (const clap_host_t*, bool) {};
        hostTimer.register_timer = [] (const clap_host_t* h, uint32_t periodMs, clap_id* id)
        {
            auto* s = self (h);
            *id = s->nextTimerId++;
            auto t = std::make_unique<Timer> (*s, *id);
            t->startTimer ((int) juce::jmax (1u, periodMs));
            s->timers[*id] = std::move (t);
            return true;
        };
        hostTimer.unregister_timer = [] (const clap_host_t* h, clap_id id) { return self (h)->timers.erase (id) > 0; };
        hostFd.register_fd = [] (const clap_host_t* h, int fd, clap_posix_fd_flags_t flags) { self (h)->fds[fd] = flags; return true; };
        hostFd.modify_fd = [] (const clap_host_t* h, int fd, clap_posix_fd_flags_t flags) { self (h)->fds[fd] = flags; return true; };
        hostFd.unregister_fd = [] (const clap_host_t* h, int fd) { return self (h)->fds.erase (fd) > 0; };
    }

    const void* getHostExtension (const char* id)
    {
        if (std::strcmp (id, CLAP_EXT_LOG) == 0)          return &hostLog;
        if (std::strcmp (id, CLAP_EXT_THREAD_CHECK) == 0) return &hostThreadCheck;
        if (std::strcmp (id, CLAP_EXT_PARAMS) == 0)       return &hostParams;
        if (std::strcmp (id, CLAP_EXT_STATE) == 0)        return &hostState;
        if (std::strcmp (id, CLAP_EXT_LATENCY) == 0)      return &hostLatency;
        if (std::strcmp (id, CLAP_EXT_AUDIO_PORTS) == 0)  return &hostAudioPorts;
        if (std::strcmp (id, CLAP_EXT_NOTE_PORTS) == 0)   return &hostNotePorts;
        if (std::strcmp (id, CLAP_EXT_GUI) == 0)          return &hostGui;
        if (std::strcmp (id, CLAP_EXT_TIMER_SUPPORT) == 0) return &hostTimer;
       #if JUCE_LINUX || JUCE_BSD
        if (std::strcmp (id, CLAP_EXT_POSIX_FD_SUPPORT) == 0) return &hostFd;
       #endif
        return nullptr;
    }

    void readPortLayout()
    {
        auto readPorts = [this] (bool isInput, std::vector<clap_audio_buffer_t>& ports, std::vector<std::vector<float*>>& pointers)
        {
            ports.clear();
            pointers.clear();
            const uint32_t count = audioPorts != nullptr ? audioPorts->count (plugin, isInput) : 0;
            for (uint32_t i = 0; i < count; ++i)
            {
                clap_audio_port_info_t info {};
                if (! audioPorts->get (plugin, i, isInput, &info)) continue;
                clap_audio_buffer_t b {};
                b.channel_count = info.channel_count;
                ports.push_back (b);
                pointers.emplace_back ((size_t) juce::jmax (1u, info.channel_count), nullptr);
            }
        };
        readPorts (true, inPorts, inPointers);
        readPorts (false, outPorts, outPointers);
        uint32_t maxOut = 2;
        for (auto& p : outPorts) maxOut = juce::jmax (maxOut, p.channel_count);
        scratchOut.setSize ((int) maxOut, 8192);
    }

    void rebuildParameters()
    {
        juce::AudioProcessorParameterGroup root;
        if (params != nullptr)
            for (uint32_t i = 0, n = params->count (plugin); i < n; ++i)
            {
                clap_param_info_t info {};
                if (! params->get_info (plugin, i, &info) || (info.flags & CLAP_PARAM_IS_HIDDEN)) continue;
                double v = info.default_value;
                params->get_value (plugin, info.id, &v);
                auto p = std::make_unique<ClapParameter> (*this, info, v);
                paramsById[info.id] = p.get();
                root.addChild (std::move (p));
            }
        setHostedParameterTree (std::move (root));
    }

    void refreshParameterValues()
    {
        if (params == nullptr) return;
        for (auto& [id, p] : paramsById)
        {
            double v = 0;
            if (params->get_value (plugin, id, &v) && std::abs (v - p->value.load()) > 1.0e-9)
                p->valueFromPlugin (v);
        }
    }

    void handleOutputEvent (const clap_event_header_t* e)
    {
        if (e->space_id != CLAP_CORE_EVENT_SPACE_ID) return;
        if (e->type == CLAP_EVENT_PARAM_VALUE)
        {
            auto* pv = reinterpret_cast<const clap_event_param_value_t*> (e);
            auto it = paramsById.find (pv->param_id);
            if (it != paramsById.end()) it->second->valueFromPlugin (pv->value);
        }
        else if (e->type == CLAP_EVENT_PARAM_GESTURE_BEGIN || e->type == CLAP_EVENT_PARAM_GESTURE_END)
        {
            auto* g = reinterpret_cast<const clap_event_param_gesture_t*> (e);
            auto it = paramsById.find (g->param_id);
            if (it != paramsById.end())
            {
                if (e->type == CLAP_EVENT_PARAM_GESTURE_BEGIN) it->second->beginChangeGesture();
                else it->second->endChangeGesture();
            }
        }
    }

    void fillTransport (clap_event_transport_t& t)
    {
        t.header = { sizeof (t), 0, CLAP_CORE_EVENT_SPACE_ID, CLAP_EVENT_TRANSPORT, 0 };
        auto* ph = getPlayHead();
        if (ph == nullptr) return;
        const auto pos = ph->getPosition();
        if (! pos.hasValue()) return;
        if (pos->getIsPlaying())   t.flags |= CLAP_TRANSPORT_IS_PLAYING;
        if (pos->getIsRecording()) t.flags |= CLAP_TRANSPORT_IS_RECORDING;
        if (pos->getIsLooping())   t.flags |= CLAP_TRANSPORT_IS_LOOP_ACTIVE;
        if (auto bpm = pos->getBpm())
        {
            t.flags |= CLAP_TRANSPORT_HAS_TEMPO;
            t.tempo = *bpm;
        }
        if (auto ppq = pos->getPpqPosition())
        {
            t.flags |= CLAP_TRANSPORT_HAS_BEATS_TIMELINE;
            t.song_pos_beats = (clap_beattime) std::llround (*ppq * (double) CLAP_BEATTIME_FACTOR);
            if (auto bar = pos->getPpqPositionOfLastBarStart()) t.bar_start = (clap_beattime) std::llround (*bar * (double) CLAP_BEATTIME_FACTOR);
            if (auto bars = pos->getBarCount()) t.bar_number = (int32_t) *bars;
            if (auto loop = pos->getLoopPoints())
            {
                t.loop_start_beats = (clap_beattime) std::llround (loop->ppqStart * (double) CLAP_BEATTIME_FACTOR);
                t.loop_end_beats   = (clap_beattime) std::llround (loop->ppqEnd * (double) CLAP_BEATTIME_FACTOR);
            }
        }
        if (auto secs = pos->getTimeInSeconds())
        {
            t.flags |= CLAP_TRANSPORT_HAS_SECONDS_TIMELINE;
            t.song_pos_seconds = (clap_sectime) std::llround (*secs * (double) CLAP_SECTIME_FACTOR);
        }
        if (auto sig = pos->getTimeSignature())
        {
            t.flags |= CLAP_TRANSPORT_HAS_TIME_SIGNATURE;
            t.tsig_num = (uint16_t) sig->numerator;
            t.tsig_denom = (uint16_t) sig->denominator;
        }
    }

    void deactivate()
    {
        if (processingStarted) { plugin->stop_processing (plugin); processingStarted = false; }
        plugin->deactivate (plugin);
        active = false;
    }

    void timerCallback() override
    {
        if (callbackRequested.exchange (false)) plugin->on_main_thread (plugin);
        if (valuesDirty.exchange (false)) refreshParameterValues();
        if (restartRequested.exchange (false) && active)
        {
            suspendProcessing (true);
            deactivate();
            prepareToPlay (currentRate, currentBlock);
            suspendProcessing (false);
        }
       #if JUCE_LINUX || JUCE_BSD
        if (fdExt != nullptr && ! fds.empty())
        {
            std::vector<pollfd> pfds;
            for (auto& [fd, flags] : fds)
                pfds.push_back ({ fd, (short) (((flags & CLAP_POSIX_FD_READ) ? POLLIN : 0) | ((flags & CLAP_POSIX_FD_WRITE) ? POLLOUT : 0)), 0 });
            if (::poll (pfds.data(), (nfds_t) pfds.size(), 0) > 0)
                for (auto& p : pfds)
                    if (p.revents != 0)
                        fdExt->on_fd (plugin, p.fd, (clap_posix_fd_flags_t) (((p.revents & POLLIN) ? CLAP_POSIX_FD_READ : 0)
                                                                             | ((p.revents & POLLOUT) ? CLAP_POSIX_FD_WRITE : 0)
                                                                             | ((p.revents & (POLLERR | POLLHUP)) ? CLAP_POSIX_FD_ERROR : 0)));
        }
       #endif
    }

    std::shared_ptr<ClapModule> module;
    const clap_plugin_descriptor_t* descriptor;
    clap_host_t host {};
    clap_host_log_t hostLog {};
    clap_host_thread_check_t hostThreadCheck {};
    clap_host_params_t hostParams {};
    clap_host_state_t hostState {};
    clap_host_latency_t hostLatency {};
    clap_host_audio_ports_t hostAudioPorts {};
    clap_host_note_ports_t hostNotePorts {};
    clap_host_gui_t hostGui {};
    clap_host_timer_support_t hostTimer {};
    clap_host_posix_fd_support_t hostFd {};

    const clap_plugin_params_t* params = nullptr;
    const clap_plugin_state_t* state = nullptr;
    const clap_plugin_latency_t* latencyExt = nullptr;
    const clap_plugin_tail_t* tailExt = nullptr;
    const clap_plugin_timer_support_t* timerExt = nullptr;
    const clap_plugin_posix_fd_support_t* fdExt = nullptr;
    const clap_plugin_note_ports_t* notePorts = nullptr;
    const clap_plugin_audio_ports_t* audioPorts = nullptr;

    bool acceptsNotes = false, useClapNotes = true, midiDialect = false;
    bool active = false, processingStarted = false;
    double currentRate = 44100.0;
    int currentBlock = 512;
    int64_t steadyTime = 0;
    std::atomic<bool> restartRequested { false }, callbackRequested { false }, valuesDirty { false };

    std::vector<clap_audio_buffer_t> inPorts, outPorts;
    std::vector<std::vector<float*>> inPointers, outPointers;
    juce::AudioBuffer<float> inputCopy, silence, scratchOut;
    EventList inEvents;

    struct QueuedParam { ClapParameter* param = nullptr; double value = 0; };
    juce::SpinLock paramQueueLock;
    std::array<QueuedParam, 1024> paramQueue {};
    size_t numQueuedParams = 0;
    std::map<clap_id, ClapParameter*> paramsById;

    std::map<clap_id, std::unique_ptr<Timer>> timers;
    clap_id nextTimerId = 1;
    std::map<int, clap_posix_fd_flags_t> fds;

    friend class ClapEditor;
    JUCE_DECLARE_WEAK_REFERENCEABLE (ClapInstance)
};

void ClapParameter::setValue (float newValue)
{
    const double v = fromNormalised (newValue);
    value = v;
    owner.queueParameter (*this, v);
}

juce::String ClapParameter::getText (float normalised, int maxLength) const
{
    return owner.valueToText (*this, fromNormalised (normalised)).substring (0, maxLength);
}

float ClapParameter::getValueForText (const juce::String& text) const
{
    double v = 0;
    if (owner.textToValue (*this, text, v)) return toNormalised (v);
    return toNormalised (text.getDoubleValue());
}

//==============================================================================
/** Hosts the plugin's own GUI: embedded into this component, or floating next to it. */
class ClapEditor final : public juce::AudioProcessorEditor
{
public:
    explicit ClapEditor (ClapInstance& p) : juce::AudioProcessorEditor (p), instance (p)
    {
        auto* gui = instance.gui;
        auto* plugin = instance.plugin;
       #if JUCE_LINUX || JUCE_BSD
        api = CLAP_WINDOW_API_X11;
       #elif JUCE_WINDOWS
        api = CLAP_WINDOW_API_WIN32;
       #elif JUCE_MAC
        api = CLAP_WINDOW_API_COCOA;
       #endif
        if (api != nullptr && gui->is_api_supported (plugin, api, false) && gui->create (plugin, api, false))
            embedded = true;
        else if (api != nullptr && gui->is_api_supported (plugin, api, true) && gui->create (plugin, api, true))
            floating = true;

        uint32_t w = 400, h = 300;
        if (embedded || floating) gui->get_size (plugin, &w, &h);
       #if JUCE_LINUX || JUCE_BSD
        if (embedded) addAndMakeVisible (socket);
       #endif
        setSize (floating ? 320 : (int) w, floating ? 60 : (int) h);
        setResizable (embedded && gui->can_resize (plugin), false);
        instance.onGuiResizeRequest = [this] (int nw, int nh) { setSize (nw, nh); };
    }

    ~ClapEditor() override
    {
        instance.onGuiResizeRequest = nullptr;
        if (embedded || floating) instance.gui->destroy (instance.plugin);
        instance.editorBeingDeleted (this);
    }

    void paint (juce::Graphics& g) override
    {
        g.fillAll (juce::Colour (0xff23262b));
        if (! embedded)
        {
            g.setColour (juce::Colours::white);
            g.drawText (floating ? "The plugin's window is open separately." : "This plugin's GUI type is not supported here.",
                        getLocalBounds(), juce::Justification::centred);
        }
    }

    void resized() override
    {
       #if JUCE_LINUX || JUCE_BSD
        socket.setBounds (getLocalBounds());
       #endif
        if (embedded && attached)
        {
            uint32_t w = (uint32_t) getWidth(), h = (uint32_t) getHeight();
            if (instance.gui->can_resize (instance.plugin) && instance.gui->adjust_size (instance.plugin, &w, &h))
                instance.gui->set_size (instance.plugin, w, h);
        }
    }

    void parentHierarchyChanged() override { attachIfPossible(); }
    void visibilityChanged() override      { attachIfPossible(); }

private:
    void attachIfPossible()
    {
        if (attached || ! isShowing() || getPeer() == nullptr) return;
        clap_window_t window {};
        window.api = api;
        if (embedded)
        {
           #if JUCE_LINUX || JUCE_BSD
            window.x11 = (clap_xwnd) socket.getHostWindowID();
           #else
            window.ptr = getPeer()->getNativeHandle();
           #endif
            if (! instance.gui->set_parent (instance.plugin, &window)) return;
        }
        else if (floating)
        {
           #if JUCE_LINUX || JUCE_BSD
            window.x11 = (clap_xwnd) (juce::pointer_sized_uint) getPeer()->getNativeHandle();
           #else
            window.ptr = getPeer()->getNativeHandle();
           #endif
            instance.gui->set_transient (instance.plugin, &window);
            instance.gui->suggest_title (instance.plugin, instance.getName().toRawUTF8());
        }
        else return;
        attached = true;
        instance.gui->show (instance.plugin);
    }

    ClapInstance& instance;
    const char* api = nullptr;
    bool embedded = false, floating = false, attached = false;
   #if JUCE_LINUX || JUCE_BSD
    juce::XEmbedComponent socket { true, false };
   #endif
};

juce::AudioProcessorEditor* ClapInstance::createEditor()
{
    return gui != nullptr ? new ClapEditor (*this) : nullptr;
}

//==============================================================================
PortLayout layoutFor (const clap_plugin_t* plugin)
{
    PortLayout layout;
    auto* ports = static_cast<const clap_plugin_audio_ports_t*> (plugin->get_extension (plugin, CLAP_EXT_AUDIO_PORTS));
    if (ports == nullptr) return layout;
    for (bool isInput : { true, false })
        for (uint32_t i = 0, n = ports->count (plugin, isInput); i < n; ++i)
        {
            clap_audio_port_info_t info {};
            if (! ports->get (plugin, i, isInput, &info) || info.channel_count == 0) continue;
            auto name = juce::String::fromUTF8 (info.name);
            if (name.isEmpty()) name = isInput ? (i == 0 ? "Input" : "Sidechain") : "Output";
            (isInput ? layout.inputs : layout.outputs).push_back ({ name, (int) info.channel_count });
        }
    return layout;
}

/** Creates (init) a plugin just to read its layout, then destroys it. */
PortLayout probeLayout (ClapModule& m, const clap_plugin_descriptor_t* d)
{
    clap_host_t host {};
    host.clap_version = CLAP_VERSION;
    host.name = "JuceDAW";
    host.vendor = "JuceDAW";
    host.url = "";
    host.version = "1";
    host.get_extension = [] (const clap_host_t*, const char*) -> const void* { return nullptr; };
    host.request_restart = [] (const clap_host_t*) {};
    host.request_process = [] (const clap_host_t*) {};
    host.request_callback = [] (const clap_host_t*) {};
    PortLayout layout;
    if (auto* p = m.factory->create_plugin (m.factory, &host, d->id))
    {
        if (p->init (p)) layout = layoutFor (p);
        p->destroy (p);
    }
    return layout;
}
}

//==============================================================================
int ClapPluginFormat::idHash (const juce::String& clapId)
{
    return (int) (juce::uint32) (juce::DefaultHashFunctions::generateHash (clapId, std::numeric_limits<int>::max()) & 0x7fffffff);
}

void ClapPluginFormat::findAllTypesForFile (juce::OwnedArray<juce::PluginDescription>& results, const juce::String& fileOrIdentifier)
{
    if (! fileMightContainThisPluginType (fileOrIdentifier)) return;
    juce::String error;
    auto m = ClapModule::load (fileOrIdentifier, error);
    if (m == nullptr) return;
    for (uint32_t i = 0, n = m->factory->get_plugin_count (m->factory); i < n; ++i)
    {
        auto* d = m->factory->get_plugin_descriptor (m->factory, i);
        if (d == nullptr || d->id == nullptr) continue;
        auto desc = std::make_unique<juce::PluginDescription>();
        desc->name = juce::String::fromUTF8 (d->name);
        desc->descriptiveName = juce::String::fromUTF8 (d->description != nullptr && *d->description != 0 ? d->description : d->name);
        desc->pluginFormatName = formatName();
        desc->isInstrument = hasFeature (d, CLAP_PLUGIN_FEATURE_INSTRUMENT);
        desc->category = desc->isInstrument ? "Instrument" : "Effect";
        desc->manufacturerName = juce::String::fromUTF8 (d->vendor != nullptr ? d->vendor : "");
        desc->version = juce::String::fromUTF8 (d->version != nullptr ? d->version : "");
        desc->fileOrIdentifier = fileOrIdentifier;
        desc->uniqueId = desc->deprecatedUid = idHash (d->id);
        desc->lastFileModTime = juce::File (fileOrIdentifier).getLastModificationTime();
        desc->lastInfoUpdateTime = juce::Time::getCurrentTime();
        const auto layout = probeLayout (*m, d);
        desc->numInputChannels = layout.totalInputs();
        desc->numOutputChannels = layout.totalOutputs();
        results.add (desc.release());
    }
}

bool ClapPluginFormat::fileMightContainThisPluginType (const juce::String& f)
{
    return juce::File::isAbsolutePath (f) && f.endsWithIgnoreCase (".clap") && juce::File (f).exists();
}

juce::String ClapPluginFormat::getNameOfPluginFromIdentifier (const juce::String& f)
{
    return juce::File (f).getFileNameWithoutExtension();
}

bool ClapPluginFormat::doesPluginStillExist (const juce::PluginDescription& d)
{
    return juce::File (d.fileOrIdentifier).exists();
}

juce::StringArray ClapPluginFormat::searchPathsForPlugins (const juce::FileSearchPath& paths, bool recursive, bool)
{
    juce::StringArray result;
    for (int i = 0; i < paths.getNumPaths(); ++i)
    {
        const auto dir = paths.getRawString (i);
        for (const auto& entry : juce::RangedDirectoryIterator (juce::File (dir), recursive, "*.clap",
                                                                juce::File::findFilesAndDirectories))
            result.addIfNotAlreadyThere (entry.getFile().getFullPathName());
    }
    return result;
}

juce::FileSearchPath ClapPluginFormat::getDefaultLocationsToSearch()
{
    juce::FileSearchPath p;
    for (auto& s : juce::StringArray::fromTokens (juce::SystemStats::getEnvironmentVariable ("CLAP_PATH", {}),
                                                 juce::File::getSeparatorChar() == '\\' ? ";" : ":", {}))
        if (s.isNotEmpty()) p.add (juce::File (s));
   #if JUCE_WINDOWS
    p.add (juce::File (juce::SystemStats::getEnvironmentVariable ("COMMONPROGRAMFILES", "C:\\Program Files\\Common Files")).getChildFile ("CLAP"));
    p.add (juce::File (juce::SystemStats::getEnvironmentVariable ("LOCALAPPDATA", {})).getChildFile ("Programs").getChildFile ("Common").getChildFile ("CLAP"));
   #elif JUCE_MAC
    p.add (juce::File ("/Library/Audio/Plug-Ins/CLAP"));
    p.add (juce::File ("~/Library/Audio/Plug-Ins/CLAP"));
   #else
    p.add (juce::File ("~/.clap"));
    p.add (juce::File ("/usr/lib/clap"));
    p.add (juce::File ("/usr/local/lib/clap"));
   #endif
    p.removeRedundantPaths();
    return p;
}

void ClapPluginFormat::createPluginInstance (const juce::PluginDescription& d, double sampleRate, int blockSize, PluginCreationCallback callback)
{
    juce::String error;
    auto m = ClapModule::load (d.fileOrIdentifier, error);
    if (m == nullptr) { callback (nullptr, error); return; }

    const clap_plugin_descriptor_t* descriptor = nullptr;
    for (uint32_t i = 0, n = m->factory->get_plugin_count (m->factory); i < n && descriptor == nullptr; ++i)
        if (auto* dd = m->factory->get_plugin_descriptor (m->factory, i))
            if (dd->id != nullptr && (idHash (dd->id) == d.uniqueId || (d.uniqueId == 0 && juce::String::fromUTF8 (dd->name) == d.name)))
                descriptor = dd;
    if (descriptor == nullptr) { callback (nullptr, "Plugin " + d.name + " not found in " + d.fileOrIdentifier); return; }

    auto instance = std::make_unique<ClapInstance> (m, descriptor, probeLayout (*m, descriptor));
    if (! instance->create (error)) { callback (nullptr, error); return; }
    instance->setRateAndBufferSizeDetails (sampleRate, blockSize);
    callback (std::move (instance), {});
}

#endif
