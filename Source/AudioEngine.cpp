#include "AudioEngine.h"
#include "LinkSync.h"

//==============================================================================
/** Background thread that pages upcoming regions of streamed audio files into memory. */
struct AudioEngine::Prefetcher final : public juce::Thread
{
    explicit Prefetcher (AudioEngine& e) : juce::Thread ("Disk Prefetch"), engine (e) { startThread (juce::Thread::Priority::normal); }
    ~Prefetcher() override { stopThread (2000); }

    void run() override
    {
        while (! threadShouldExit())
        {
            if (auto* s = engine.project.acquireSnapshot (1))
            {
                const double pos = engine.playhead.load();
                const double horizon = 4.0 * s->tempo.bpmAt (pos) / 60.0;   // ~4 seconds ahead
                auto touch = [&] (const Clip& c, double clipStart)
                {
                    const auto* a = c.playAsset.get();
                    if (a == nullptr || ! a->isStreamed() || clipStart + c.length < pos || clipStart > pos + horizon) return;
                    const double from = juce::jmax (pos, clipStart);
                    const double secs = c.sourceOffset * c.stretch + s->tempo.beatToSeconds (from) - s->tempo.beatToSeconds (clipStart);
                    const double span = s->tempo.beatToSeconds (pos + horizon) - s->tempo.beatToSeconds (from);
                    a->prefetch ((juce::int64) (secs * a->sampleRate), (juce::int64) (span * a->sampleRate));
                };
                for (auto& rt : s->tracks)
                {
                    for (auto& c : rt.clips) if (c.type == Clip::Type::Audio) touch (c, c.start);
                    if (rt.freezeAsset != nullptr && rt.freezeAsset->isStreamed())
                        rt.freezeAsset->prefetch ((juce::int64) (s->tempo.beatToSeconds (pos) * rt.freezeAsset->sampleRate),
                                                  (juce::int64) (4.0 * rt.freezeAsset->sampleRate));
                }
            }
            engine.project.releaseSnapshot (1);
            wait (40);
        }
    }

    AudioEngine& engine;
};

//==============================================================================
AudioEngine::AudioEngine (Project& p, juce::ApplicationProperties& props)
    : project (p), properties (props)
{
    writerThread.startThread();
    playHead.engine = this;
    clockBuffer.ensureSize (1024);
    keyboardMidi.ensureSize (1024);
    link = std::make_unique<LinkSync> (project.bpm.load());

    std::unique_ptr<juce::XmlElement> saved;
    if (auto* settings = properties.getUserSettings())
        saved = settings->getXmlValue ("audioDevice");

    auto error = deviceManager.initialise (2, 2, saved.get(), true);
    if (error.isNotEmpty())
        error = deviceManager.initialise (0, 2, nullptr, true);
    if (error.isNotEmpty())
    {
        DBG ("Audio device error: " << error);
    }

    int threads = -1;
    if (auto* settings = properties.getUserSettings())
        threads = settings->getIntValue ("renderThreads", -1);
    setRenderThreads (threads);

    refreshMidiInputs();
    deviceManager.addAudioCallback (this);
    prefetcher = std::make_unique<Prefetcher> (*this);

    if (auto* settings = properties.getUserSettings())
        setClockOutput (settings->getValue ("midiClockOut"));

    startTimer (25);
}

AudioEngine::~AudioEngine()
{
    shutdown();
}

void AudioEngine::shutdown()
{
    if (isShutDown)
        return;
    isShutDown = true;
    stopTimer();

    if (auto state = deviceManager.createStateXml())
        if (auto* settings = properties.getUserSettings())
        {
            settings->setValue ("audioDevice", state.get());
            settings->saveIfNeeded();
        }

    deviceManager.removeAudioCallback (this);
    prefetcher.reset();
    renderPool.setNumThreads (0);
    link.reset();
    {
        const juce::ScopedLock sl (midiInLock);
        for (auto& m : midiIns)
            deviceManager.removeMidiInputDeviceCallback (m->identifier, m->collector.get());
        midiIns.clear();
    }
    deviceManager.closeAudioDevice();
    {
        const juce::ScopedLock sl (takesLock);
        takes.clear();
    }
    for (auto& t : project.tracks) t->midiOut = nullptr;
    project.publish();
    clockOut = nullptr;
    clockOutputs.clear();
    midiOutputs.clear();
    writerThread.stopThread (2000);
}

void AudioEngine::setRenderThreads (int n)
{
    if (n < 0) n = juce::jlimit (0, 8, juce::SystemStats::getNumCpus() - 1);
    const bool running = deviceManager.getCurrentAudioDevice() != nullptr && ! isShutDown;
    if (running) deviceManager.removeAudioCallback (this);
    renderPool.setNumThreads (juce::jlimit (0, 32, n));
    if (running) deviceManager.addAudioCallback (this);
}

//==============================================================================
// Ableton Link
//==============================================================================
bool AudioEngine::isLinkAvailable() const   { return LinkSync::available(); }
bool AudioEngine::isLinkEnabled() const     { return link != nullptr && link->isEnabled(); }
int  AudioEngine::getLinkPeers() const      { return link != nullptr ? link->numPeers() : 0; }
void AudioEngine::enableLink (bool on)      { if (link != nullptr) { link->enable (on); if (on) link->setTempo (project.bpm.load()); } }
void AudioEngine::pushTempoToLink (double b){ if (link != nullptr && link->isEnabled()) link->setTempo (b); }

//==============================================================================
// MIDI devices
//==============================================================================
void AudioEngine::refreshMidiInputs()
{
    const juce::ScopedLock sl (midiInLock);
    for (auto& m : midiIns)
        deviceManager.removeMidiInputDeviceCallback (m->identifier, m->collector.get());
    midiIns.clear();

    for (auto& d : juce::MidiInput::getAvailableDevices())
    {
        auto m = std::make_unique<MidiIn>();
        m->identifier = d.identifier;
        m->name = d.name;
        m->excluded = excludedMidiInputs.contains (d.identifier);
        m->collector = std::make_unique<juce::MidiMessageCollector>();
        m->collector->reset (sampleRate);
        deviceManager.setMidiInputDeviceEnabled (d.identifier, true);
        deviceManager.addMidiInputDeviceCallback (d.identifier, m->collector.get());
        midiIns.push_back (std::move (m));
    }
    deviceMidi.resize (midiIns.size());
    for (auto& b : deviceMidi) b.ensureSize (4096);
}

juce::StringArray AudioEngine::getMidiInputNames() const
{
    juce::StringArray names;
    for (auto& m : midiIns) names.add (m->name);
    return names;
}

void AudioEngine::updateMidiOutputs()
{
    for (auto& t : project.tracks)
    {
        int idx = -1;
        for (int i = 0; i < (int) midiIns.size(); ++i)
            if (midiIns[(size_t) i]->identifier == t->midiInputId) idx = i;
        t->midiInputIndex = t->midiInputId.isEmpty() ? -1 : idx;

        if (t->midiOutputId.isNotEmpty() && midiOutputs.count (t->midiOutputId) == 0)
            if (auto out = juce::MidiOutput::openDevice (t->midiOutputId))
            {
                out->startBackgroundThread();
                midiOutputs[t->midiOutputId] = std::move (out);
            }
        auto it = midiOutputs.find (t->midiOutputId);
        t->midiOut = (t->midiOutputId.isNotEmpty() && it != midiOutputs.end()) ? it->second.get() : nullptr;
    }
    project.publish();   // outputs are never closed while running, so old snapshots stay valid
}

void AudioEngine::setClockOutput (const juce::String& id)
{
    juce::MidiOutput* newOut = nullptr;
    if (id.isNotEmpty())
        if (auto out = juce::MidiOutput::openDevice (id))
        {
            out->startBackgroundThread();
            newOut = out.get();
            clockOutputs.push_back (std::move (out));
        }
    clockOut = newOut;
    clockOutId = newOut != nullptr ? id : juce::String();
    if (auto* settings = properties.getUserSettings())
        settings->setValue ("midiClockOut", clockOutId);
}

int AudioEngine::popCCEvents (CCEvent* dest, int max)
{
    int s1, n1, s2, n2;
    ccFifo.prepareToRead (juce::jmin (max, ccFifo.getNumReady()), s1, n1, s2, n2);
    for (int i = 0; i < n1; ++i) dest[i] = ccData[(size_t) (s1 + i)];
    for (int i = 0; i < n2; ++i) dest[n1 + i] = ccData[(size_t) (s2 + i)];
    ccFifo.finishedRead (n1 + n2);
    return n1 + n2;
}

void AudioEngine::previewFile (std::shared_ptr<const AudioAsset> a)
{
    std::shared_ptr<const AudioAsset> old;
    {
        const juce::SpinLock::ScopedLockType sl (previewLock);
        old = std::move (previewAsset);
        previewAsset = std::move (a);
        previewPos = 0;
    }
}

//==============================================================================
juce::Optional<juce::AudioPlayHead::PositionInfo> AudioEngine::EnginePlayHead::getPosition() const
{
    PositionInfo info;
    if (engine->snap == nullptr) return info;
    auto& tempo = engine->snap->tempo;
    auto& p = engine->project;
    const double beat = engine->blockStartBeat;
    const auto bar = tempo.barAt (beat);
    info.setBpm (tempo.bpmAt (beat));
    info.setTimeSignature (TimeSignature { bar.num, bar.den });
    info.setPpqPosition (beat);
    info.setPpqPositionOfLastBarStart (bar.start);
    info.setBarCount ((juce::int64) bar.bar);
    const double secs = tempo.beatToSeconds (beat);
    info.setTimeInSeconds (secs);
    info.setTimeInSamples ((juce::int64) (secs * engine->sampleRate));
    info.setIsPlaying (engine->playing.load());
    info.setIsRecording (engine->recording.load());
    info.setIsLooping (p.loopEnabled.load());
    info.setLoopPoints (LoopPoints { p.loopStart.load(), p.loopEnd.load() });
    return info;
}

//==============================================================================
// Transport
//==============================================================================
void AudioEngine::play()
{
    if (playing.load())
        return;
    notesOffPending = true;
    playing = true;
    if (link != nullptr && link->isEnabled()) link->startRequested = true;
}

void AudioEngine::stop()
{
    if (link != nullptr && link->isEnabled() && playing.load()) link->stopRequested = true;
    stopAllSlots();

    if (recording.load())
    {
        playing = false;
        notesOffPending = true;
        finishRecording();
        return;
    }

    if (! playing.load())
    {
        setPosition (0.0);   // second press on stop returns to the start
        return;
    }
    playing = false;
    notesOffPending = true;
}

void AudioEngine::setPosition (double beats)
{
    playhead = juce::jmax (0.0, beats);
    notesOffPending = true;
}

void AudioEngine::toggleRecord()
{
    if (recording.load())
        finishRecording();
    else
        beginRecording();
}

//==============================================================================
// Session (clip launcher)
//==============================================================================
void AudioEngine::launchSlot (Track& t, int slot)
{
    t.sessionQueued = slot;
    if (! playing.load()) play();
}

void AudioEngine::stopSlot (Track& t)
{
    if (t.sessionPlaying.load() >= 0) t.sessionQueued = -1;
}

void AudioEngine::launchScene (int scene)
{
    for (auto& t : project.tracks)
    {
        if (t->isBus()) continue;
        const bool has = juce::isPositiveAndBelow (scene, (int) t->slots.size()) && t->slots[(size_t) scene] != nullptr;
        if (has) t->sessionQueued = scene;
        else if (t->sessionPlaying.load() >= 0) t->sessionQueued = -1;
    }
    if (! playing.load()) play();
}

void AudioEngine::stopAllSlots()
{
    for (auto& t : project.tracks)
    {
        t->sessionQueued = -2;
        t->sessionPlaying = -1;
        t->sessionSwitchAt = -1.0;
    }
}

double AudioEngine::launchBoundary (double pos) const
{
    const double q = project.launchQuantize.load();
    if (juce::exactlyEqual (q, 0.0)) return pos;
    if (q < 0.0)
    {
        const auto bar = snap->tempo.barAt (pos);
        return std::abs (bar.start - pos) < 1.0e-6 ? pos : bar.start + bar.length;
    }
    return std::ceil (pos / q - 1.0e-9) * q;
}

juce::File AudioEngine::getRecordingFolder() const
{
    juce::File folder;
    if (project.file != juce::File())
        folder = project.file.getParentDirectory().getChildFile (project.file.getFileNameWithoutExtension() + " Audio");
    else
        folder = juce::File::getSpecialLocation (juce::File::userMusicDirectory).getChildFile ("JuceDAW").getChildFile ("Recordings");
    folder.createDirectory();
    return folder;
}

void AudioEngine::beginRecording()
{
    std::vector<AudioTake> newTakes;
    const auto stamp = juce::Time::getCurrentTime().formatted ("%Y%m%d_%H%M%S");

    for (auto& t : project.tracks)
    {
        if (t->type != Track::Type::Audio || ! t->armed.load())
            continue;

        auto file = getRecordingFolder().getNonexistentChildFile (juce::File::createLegalFileName (t->name) + "_" + stamp, ".wav");
        std::unique_ptr<juce::OutputStream> stream (file.createOutputStream());
        if (stream == nullptr)
            continue;

        const bool stereo = t->inputStereo.load();
        juce::WavAudioFormat wav;
        auto options = juce::AudioFormatWriterOptions{}.withSampleRate (sampleRate)
                                                       .withNumChannels (stereo ? 2 : 1)
                                                       .withBitsPerSample (24);
        auto writer = wav.createWriterFor (stream, options);
        if (writer == nullptr)
            continue;

        AudioTake take;
        take.trackId = t->id;
        take.channel = t->inputChannel.load();
        take.stereo = stereo;
        take.file = file;
        take.writer = std::make_unique<juce::AudioFormatWriter::ThreadedWriter> (writer.release(), writerThread, 65536);
        newTakes.push_back (std::move (take));
    }

    recordedMidi.clear();
    midiFifo.reset();
    {
        const juce::ScopedLock sl (takesLock);
        takes = std::move (newTakes);
    }

    recordLatencySamples = 0;
    if (auto* dev = deviceManager.getCurrentAudioDevice())
        recordLatencySamples = dev->getInputLatencyInSamples() + dev->getOutputLatencyInSamples();

    const double start = playhead.load();
    recordStartBeat = start;
    recordArmBeat = start;
    numWraps = 0;
    recSamplesWritten = 0;

    const int bars = countInBars.load();
    if (bars > 0 && ! playing.load())
    {
        const auto info = project.barAt (start);
        playhead = start - bars * info.length;
        notesOffPending = true;
    }
    recording = true;
    play();
}

void AudioEngine::finishRecording()
{
    if (! recording.load())
        return;

    const double stopBeat = playhead.load();
    const bool wasLooping = project.loopEnabled.load() && ! punchEnabled.load();
    recording = false;

    std::vector<AudioTake> finished;
    {
        const juce::ScopedLock sl (takesLock);
        finished.swap (takes);
    }
    for (auto& t : finished)
        t.writer.reset(); // flushes and closes the file

    timerCallback(); // drain remaining MIDI events
    const double armBeat = recordArmBeat.load();
    const int passes = numWraps.load() + 1;
    const double loopStart = project.loopStart.load(), loopEnd = project.loopEnd.load();
    const bool punch = punchEnabled.load();
    const double latencySecs = latencyCompensation.load() ? recordLatencySamples / sampleRate : 0.0;

    if (onRecordingWillFinish)
        onRecordingWillFinish();

    // ---- audio takes ----
    for (auto& take : finished)
    {
        if (take.file.getSize() <= 128)
        {
            take.file.deleteFile();
            continue;
        }
        auto* track = project.findTrack (take.trackId);
        if (track == nullptr) continue;

        auto addSegment = [&] (double clipStart, double clipEnd, double fileOffsetSecs, bool muted)
        {
            if (clipEnd <= clipStart + 1.0e-6) return;
            if (auto* c = project.addAudioClip (*track, take.file, clipStart))
            {
                const juce::ScopedLock sl (project.lock);
                c->sourceOffset = juce::jmax (0.0, fileOffsetSecs + latencySecs);
                c->length = juce::jmin (clipEnd - clipStart, project.clipMaxLength (*c));
                c->muted = muted;
                c->name = track->name + (passes > 1 ? " take" : "");
            }
        };

        if (wasLooping && passes > 1 && armBeat < loopEnd)
        {
            const double firstLen = project.beatToSeconds (loopEnd) - project.beatToSeconds (armBeat);
            const double loopLen  = project.beatToSeconds (loopEnd) - project.beatToSeconds (loopStart);
            addSegment (armBeat, loopEnd, 0.0, true);
            for (int k = 1; k < passes; ++k)
            {
                const bool last = k == passes - 1;
                addSegment (loopStart, last ? stopBeat : loopEnd, firstLen + (k - 1) * loopLen, ! last);
            }
        }
        else if (punch)
        {
            const double s = juce::jmax (loopStart, armBeat), e = juce::jmin (loopEnd, stopBeat);
            addSegment (s, e, project.beatToSeconds (s) - project.beatToSeconds (armBeat), false);
        }
        else
        {
            addSegment (armBeat, stopBeat, 0.0, false);
        }
    }

    // ---- MIDI (with MPE per-note expression) ----
    if (! recordedMidi.empty())
    {
        struct RecNote { Note n; int pass; };
        std::vector<RecNote> notes;
        std::map<int, size_t> openByKey;            // (channel << 8 | pitch) -> index in notes
        std::array<int, 17> channelNote;             // channel -> index of the latest open note on it
        channelNote.fill (-1);
        float bendRange = 48.0f;
        for (auto& t : project.tracks)
            if (t->type == Track::Type::Midi && t->armed.load() && t->mpe.load()) bendRange = t->bendRange.load();

        for (auto& e : recordedMidi)
        {
            auto msg = juce::MidiMessage (e.data[0], e.data[1], e.data[2]);
            const int ch = msg.getChannel();
            if (msg.isNoteOn())
            {
                RecNote rn { { msg.getNoteNumber(), e.beat, 0.0, msg.getFloatVelocity(), {} }, e.pass };
                notes.push_back (rn);
                openByKey[(ch << 8) | msg.getNoteNumber()] = notes.size() - 1;
                channelNote[(size_t) ch] = (int) notes.size() - 1;
            }
            else if (msg.isNoteOff())
            {
                if (auto it = openByKey.find ((ch << 8) | msg.getNoteNumber()); it != openByKey.end())
                {
                    auto& n = notes[it->second].n;
                    double len = e.beat - n.start;
                    if (len <= 0 && wasLooping) len += loopEnd - loopStart;
                    n.length = juce::jmax (0.01, len);
                    if (channelNote[(size_t) ch] == (int) it->second) channelNote[(size_t) ch] = -1;
                    openByKey.erase (it);
                }
            }
            else if (channelNote[(size_t) ch] >= 0 && ch > 1)
            {
                // expression on a member channel belongs to the note playing on it (MPE)
                auto& n = notes[(size_t) channelNote[(size_t) ch]].n;
                const double rel = juce::jmax (0.0, e.beat - n.start);
                if (msg.isPitchWheel())
                    n.expression.push_back ({ rel, NoteExpression::PitchBend, (float) (msg.getPitchWheelValue() - 8192) / 8192.0f * bendRange });
                else if (msg.isChannelPressure())
                    n.expression.push_back ({ rel, NoteExpression::Pressure, (float) msg.getChannelPressureValue() / 127.0f });
                else if (msg.isController() && msg.getControllerNumber() == 74)
                    n.expression.push_back ({ rel, NoteExpression::Timbre, (float) msg.getControllerValue() / 127.0f });
            }
        }
        for (auto& [key, idx] : openByKey)
            notes[idx].n.length = juce::jmax (0.01, stopBeat - notes[idx].n.start);

        const bool overdub = midiOverdub.load();
        const int lastPass = passes - 1;
        const double q = recordQuantize.load();
        std::vector<Note> absolute;
        for (auto& rn : notes)
        {
            if (rn.n.length <= 0) continue;
            if (! overdub && wasLooping && rn.pass != lastPass && passes > 1) continue;
            if (punch && (rn.n.start < loopStart || rn.n.start >= loopEnd)) continue;
            auto n = rn.n;
            if (q > 0) n.start = std::round (n.start / q) * q;
            absolute.push_back (n);
        }

        if (! absolute.empty())
        {
            double lo = absolute.front().start, hi = 0;
            for (auto& n : absolute) { lo = juce::jmin (lo, n.start); hi = juce::jmax (hi, n.start + n.length); }

            for (auto& t : project.tracks)
            {
                if (t->type != Track::Type::Midi || ! t->armed.load()) continue;
                std::vector<Note> forTrack = absolute;
                if (! t->mpe.load()) for (auto& n : forTrack) n.expression.clear();

                Clip* target = nullptr;
                for (auto& c : t->clips)
                    if (! c->muted && c->start <= lo + 1.0e-6 && c->end() > lo) { target = c.get(); break; }

                if (target != nullptr)
                {
                    const juce::ScopedLock sl (project.lock);
                    if (! overdub)
                        target->notes.erase (std::remove_if (target->notes.begin(), target->notes.end(), [&] (const Note& n)
                        {
                            const double s = target->start + n.start;
                            return s >= lo && s < hi;
                        }), target->notes.end());
                    for (auto n : forTrack) { n.start -= target->start; target->notes.push_back (n); }
                    target->length = juce::jmax (target->length, std::ceil ((hi - target->start) / 4.0) * 4.0);
                }
                else
                {
                    const auto bar = project.barAt (lo);
                    const double clipStart = bar.start;
                    const double clipLen = juce::jmax (bar.length, std::ceil ((hi - clipStart) / bar.length) * bar.length);
                    if (auto* c = project.addMidiClip (*t, clipStart, clipLen))
                    {
                        const juce::ScopedLock sl (project.lock);
                        for (auto n : forTrack) { n.start -= clipStart; c->notes.push_back (n); }
                    }
                }
            }
        }
    }
    recordedMidi.clear();

    if (onRecordingFinished)
        onRecordingFinished();
}


void AudioEngine::timerCallback()
{
    if (stopRequested.exchange (false))
        stop();

    const int ready = midiFifo.getNumReady();
    if (ready <= 0)
        return;
    int s1, n1, s2, n2;
    midiFifo.prepareToRead (ready, s1, n1, s2, n2);
    for (int i = 0; i < n1; ++i) recordedMidi.push_back (midiFifoData[(size_t) (s1 + i)]);
    for (int i = 0; i < n2; ++i) recordedMidi.push_back (midiFifoData[(size_t) (s2 + i)]);
    midiFifo.finishedRead (n1 + n2);
}

//==============================================================================
// Device callback
//==============================================================================
void AudioEngine::audioDeviceAboutToStart (juce::AudioIODevice* device)
{
    sampleRate = device->getCurrentSampleRate();
    if (sampleRate <= 0) sampleRate = 44100.0;
    maxBlock = juce::jlimit (64, 4096, device->getCurrentBufferSizeSamples());
    mixBuffer.setSize (2, maxBlock);
    captureBuffer.setSize (2, maxBlock);
    previewScratch.setSize (2, maxBlock * 5 + 16);
    {
        const juce::ScopedLock sl (midiInLock);
        for (auto& m : midiIns) m->collector->reset (sampleRate);
    }
    juce::dsp::ProcessSpec spec { sampleRate, (juce::uint32) maxBlock, 2 };
    limiter.prepare (spec);
    limiterPrepared = true;
    loudness.prepare (sampleRate);
    project.prepare (sampleRate, maxBlock);
}

void AudioEngine::audioDeviceStopped() {}

void AudioEngine::handleClockMessage (const juce::MidiMessage& m, juce::int64 sampleTime)
{
    if (! syncToMidiClock.load()) return;
    if (m.isMidiClock())
    {
        if (lastTickSample >= 0)
        {
            const double interval = (double) (sampleTime - lastTickSample) / sampleRate;
            if (interval > 0.0005 && interval < 0.2)
                tickIntervalAvg = tickIntervalAvg <= 0 ? interval : tickIntervalAvg * 0.9 + interval * 0.1;
            if (tickIntervalAvg > 0)
                externalBpm = 60.0 / (24.0 * tickIntervalAvg);
        }
        lastTickSample = sampleTime;
    }
    else if (m.isMidiStart())    { playhead = 0.0; notesOffPending = true; playing = true; }
    else if (m.isMidiContinue()) { notesOffPending = true; playing = true; }
    else if (m.isMidiStop())     { if (recording.load()) stopRequested = true; else { playing = false; notesOffPending = true; } }
    else if (m.isSongPositionPointer()) { playhead = m.getSongPositionPointerMidiBeat() / 4.0; notesOffPending = true; }
}

static bool isRealtimeMessage (const juce::MidiMessage& m)
{
    return m.isMidiClock() || m.isMidiStart() || m.isMidiStop() || m.isMidiContinue() || m.isSongPositionPointer();
}

void AudioEngine::audioDeviceIOCallbackWithContext (const float* const* inputs, int numInputs,
                                                    float* const* outputs, int numOutputs, int numSamples,
                                                    const juce::AudioIODeviceCallbackContext&)
{
    juce::ScopedNoDenormals noDenormals;

    // ---- gather live MIDI ----
    for (auto& b : deviceMidi) b.clear();
    {
        const juce::ScopedTryLock sl (midiInLock);
        if (sl.isLocked())
            for (size_t i = 0; i < midiIns.size() && i < deviceMidi.size(); ++i)
            {
                midiIns[i]->collector->removeNextBlockOfMessages (deviceMidi[i], numSamples);
                if (midiIns[i]->excluded) deviceMidi[i].clear();   // control surfaces don't play notes
            }
    }
    keyboardMidi.clear();
    keyboardState.processNextMidiBuffer (keyboardMidi, 0, numSamples, true);

    // clock sync + CC feed (realtime messages are removed from the note stream)
    for (auto& buf : deviceMidi)
    {
        bool hasRealtime = false;
        for (const auto meta : buf)
        {
            const auto m = meta.getMessage();
            if (isRealtimeMessage (m))
            {
                handleClockMessage (m, totalSamples + meta.samplePosition);
                hasRealtime = true;
            }
            else if (m.isController())
            {
                int s1, n1, s2, n2;
                ccFifo.prepareToWrite (1, s1, n1, s2, n2);
                if (n1 + n2 > 0)
                {
                    ccData[(size_t) (n1 > 0 ? s1 : s2)] = { m.getChannel(), m.getControllerNumber(), m.getControllerValue() };
                    ccFifo.finishedWrite (1);
                }
            }
        }
        if (hasRealtime)
        {
            juce::MidiBuffer filtered;
            for (const auto meta : buf)
                if (! isRealtimeMessage (meta.getMessage()))
                    filtered.addEvent (meta.getMessage(), meta.samplePosition);
            buf.swapWith (filtered);
        }
    }

    // ---- Ableton Link: follow the session's tempo, phase and start/stop ----
    if (link != nullptr)
    {
        double outLatency = 0;
        if (auto* dev = deviceManager.getCurrentAudioDevice())
            outLatency = dev->getOutputLatencyInSamples() / sampleRate;
        const double quantum = project.barAt (playhead.load()).length;
        link->audioBlock (playhead, playing, notesOffPending, quantum, outLatency, linkBpm);
    }

    // ---- recording ----
    if (recording.load() && playing.load())
    {
        const double startBeat = playhead.load();
        const double bps = project.bpm.load() / 60.0 / sampleRate;   // close enough for event stamps within one block
        const double arm = recordArmBeat.load();
        const int first = startBeat >= arm ? 0 : (int) std::ceil ((arm - startBeat) / bps);

        if (numInputs > 0 && first < numSamples)
        {
            const juce::ScopedTryLock sl (takesLock);
            if (sl.isLocked())
                for (auto& t : takes)
                {
                    const int c0 = juce::jlimit (0, numInputs - 1, t.channel);
                    const int c1 = juce::jlimit (0, numInputs - 1, t.channel + 1);
                    const float* chans[2] = { inputs[c0] + first, inputs[t.stereo ? c1 : c0] + first };
                    if (inputs[c0] != nullptr && inputs[t.stereo ? c1 : c0] != nullptr)
                        t.writer->write (chans, numSamples - first);
                }
            recSamplesWritten += numSamples - first;
        }

        const bool looping = project.loopEnabled.load() && ! punchEnabled.load();
        const double ls = project.loopStart.load(), le = project.loopEnd.load();
        auto recordBuffer = [&] (const juce::MidiBuffer& buf)
        {
            for (const auto meta : buf)
            {
                auto msg = meta.getMessage();
                const bool wanted = msg.isNoteOn() || msg.isNoteOff() || msg.isPitchWheel() || msg.isChannelPressure()
                                    || (msg.isController() && msg.getControllerNumber() == 74);
                if (! wanted || meta.samplePosition < first)
                    continue;
                double beat = startBeat + meta.samplePosition * bps;
                int pass = numWraps.load();
                if (looping && le > ls && beat >= le) { beat = ls + (beat - le); ++pass; }
                int s1, n1, s2, n2;
                midiFifo.prepareToWrite (1, s1, n1, s2, n2);
                if (n1 + n2 == 0)
                    break;
                auto& e = midiFifoData[(size_t) (n1 > 0 ? s1 : s2)];
                e.beat = beat;
                e.pass = pass;
                auto* raw = msg.getRawData();
                e.data[0] = raw[0];
                e.data[1] = msg.getRawDataSize() > 1 ? raw[1] : 0;
                e.data[2] = msg.getRawDataSize() > 2 ? raw[2] : 0;
                midiFifo.finishedWrite (1);
            }
        };
        for (auto& b : deviceMidi) recordBuffer (b);
        recordBuffer (keyboardMidi);
    }

    // ---- render in chunks of at most maxBlock ----
    const bool wasPlayingBefore = wasPlaying;
    const double clockStartBeat = playhead.load();
    int done = 0;
    while (done < numSamples)
    {
        const int len = juce::jmin (maxBlock, numSamples - done);
        float* mix[2] = { mixBuffer.getWritePointer (0), mixBuffer.getWritePointer (1) };
        render (mix, len, { inputs, numInputs, done }, false);

        for (int ch = 0; ch < numOutputs; ++ch)
            if (outputs[ch] != nullptr)
                juce::FloatVectorOperations::copy (outputs[ch] + done, mix[juce::jmin (ch, 1)], len);
        done += len;
    }

    sendClock (numSamples, clockStartBeat, project.bpm.load() / 60.0 / sampleRate, wasPlayingBefore, playing.load());
    wasPlaying = playing.load();
    totalSamples += numSamples;
}

void AudioEngine::sendClock (int numSamples, double startBeat, double bps, bool before, bool now)
{
    auto* out = clockOut.load();
    if (out == nullptr) return;
    clockBuffer.clear();
    if (now && ! before)
    {
        if (startBeat <= 1.0e-6) clockBuffer.addEvent (juce::MidiMessage::midiStart(), 0);
        else
        {
            clockBuffer.addEvent (juce::MidiMessage::songPositionPointer ((int) (startBeat * 4.0)), 0);
            clockBuffer.addEvent (juce::MidiMessage::midiContinue(), 0);
        }
    }
    else if (! now && before)
    {
        clockBuffer.addEvent (juce::MidiMessage::midiStop(), 0);
    }
    if (now)
    {
        const double tick = 1.0 / 24.0;
        for (double b = std::ceil (startBeat / tick - 1.0e-9) * tick; b < startBeat + numSamples * bps; b += tick)
            clockBuffer.addEvent (juce::MidiMessage::midiClock(), juce::jlimit (0, numSamples - 1, (int) ((b - startBeat) / bps)));
    }
    if (! clockBuffer.isEmpty())
        out->sendBlockOfMessages (clockBuffer, juce::Time::getMillisecondCounterHiRes(), sampleRate);
}

//==============================================================================
// Rendering
//==============================================================================
void AudioEngine::allNotesOffEverywhere()
{
    for (auto& rt : snap->tracks)
    {
        auto& t = *rt.track;
        t.synth.allNotesOff();
        t.sampler.allNotesOff();
        t.drums.allNotesOff();
        t.midiFx.reset();
        for (int ch = 1; ch <= 16; ++ch)
        {
            t.midi.addEvent (juce::MidiMessage::allNotesOff (ch), 0);
            t.midi.addEvent (juce::MidiMessage::allSoundOff (ch), 0);
        }
    }
}

static inline float hermite (const float* s, int idx, float frac)
{
    const float y0 = s[idx - 1], y1 = s[idx], y2 = s[idx + 1], y3 = s[idx + 2];
    const float c0 = y1;
    const float c1 = 0.5f * (y2 - y0);
    const float c2 = y0 - 2.5f * y1 + 2.0f * y2 - 0.5f * y3;
    const float c3 = 0.5f * (y3 - y0) + 1.5f * (y1 - y2);
    return ((c3 * frac + c2) * frac + c1) * frac + c0;
}

/** Reads `len` output samples of `asset` starting at source position `srcPos` (with step) into
    two output channels via `scratch`, using cubic interpolation. Works for in-memory and streamed audio. */
template <typename GainFn>
static void playAsset (const AudioAsset& asset, juce::AudioBuffer<float>& scratch, double srcPos, double step,
                       float* outL, float* outR, int len, GainFn&& gainAt)
{
    const int capacity = scratch.getNumSamples();
    int i = 0;
    while (i < len)
    {
        int chunk = len - i;
        const int maxChunk = juce::jmax (1, (int) ((capacity - 8) / juce::jmax (step, 1.0e-6)));
        chunk = juce::jmin (chunk, maxChunk);
        const auto first = (juce::int64) std::floor (srcPos) - 1;
        const int span = juce::jmin (capacity, (int) (srcPos + (chunk - 1) * step - (double) first) + 4);
        asset.read (scratch.getArrayOfWritePointers(), 2, first, span);
        const float* l = scratch.getReadPointer (0);
        const float* r = scratch.getReadPointer (1);
        for (int k = 0; k < chunk; ++k, ++i, srcPos += step)
        {
            const double rel = srcPos - (double) first;
            const int idx = (int) rel;
            if (idx < 1 || idx + 2 >= span) continue;
            const float frac = (float) (rel - idx);
            const float g = gainAt (i);
            if (juce::exactlyEqual (g, 0.0f)) continue;
            outL[i] += g * hermite (l, idx, frac);
            outR[i] += g * hermite (r, idx, frac);
        }
    }
}

void AudioEngine::renderClip (const RenderTrack& rt, const Clip& c, double clipStart, double pos, int len, int offset, double bps, int noteChannelBase)
{
    auto& t = *rt.track;
    const auto& tempo = snap->tempo;
    const double segEnd = pos + len * bps;
    const double clipEnd = clipStart + c.length;
    if (clipEnd <= pos || clipStart >= segEnd)
        return;

    if (c.type == Clip::Type::Audio)
    {
        const auto* asset = c.playAsset.get();
        if (asset == nullptr)
            return;

        const int i0 = juce::jmax (0, (int) std::ceil ((clipStart - pos) / bps));
        const int i1 = juce::jmin (len, (int) std::ceil ((clipEnd - pos) / bps));
        if (i1 <= i0) return;
        const double step = asset->sampleRate / sampleRate;
        const double startSecs = c.sourceOffset * c.stretch + tempo.beatToSeconds (pos + i0 * bps) - tempo.beatToSeconds (clipStart);
        const double edge = 64.0 * bps;   // minimum click-free fade, in beats
        const double fi = juce::jmax (edge, c.fadeIn), fo = juce::jmax (edge, c.fadeOut);

        playAsset (*asset, t.scratch, startSecs * asset->sampleRate, step,
                   t.buffer.getWritePointer (0) + offset + i0, t.buffer.getWritePointer (1) + offset + i0, i1 - i0,
                   [&] (int k)
                   {
                       const double b = pos + (i0 + k) * bps;
                       const double fromStart = b - clipStart, toEnd = clipEnd - b;
                       float g = c.gain;
                       if (fromStart < fi) g *= (float) std::sin (juce::MathConstants<double>::halfPi * juce::jlimit (0.0, 1.0, fromStart / fi));
                       if (toEnd < fo)     g *= (float) std::sin (juce::MathConstants<double>::halfPi * juce::jlimit (0.0, 1.0, toEnd / fo));
                       return g;
                   });
        return;
    }

    auto toSample = [&] (double beat) { return offset + juce::jlimit (0, len - 1, (int) ((beat - pos) / bps)); };

    for (auto& e : c.cc)
    {
        if (e.beat < 0 || e.beat >= c.length) continue;
        const double b = clipStart + e.beat;
        if (b < pos || b >= segEnd) continue;
        juce::MidiMessage m;
        if (e.type == CCPoint::PitchBend)            m = juce::MidiMessage::pitchWheel (1, juce::jlimit (0, 16383, (int) (e.value * 16383.0f)));
        else if (e.type == CCPoint::ChannelPressure) m = juce::MidiMessage::channelPressureChange (1, juce::jlimit (0, 127, (int) (e.value * 127.0f)));
        else                                         m = juce::MidiMessage::controllerEvent (1, e.number, juce::jlimit (0, 127, (int) (e.value * 127.0f)));
        t.midi.addEvent (m, toSample (b));
    }

    // MPE: every note gets its own member channel (2..16) carrying its expression
    const bool mpe = rt.mpe;
    const float range = juce::jmax (1.0f, t.bendRange.load());
    auto channelFor = [&] (size_t noteIndex) { return mpe ? 2 + (int) ((noteIndex + (size_t) noteChannelBase) % 15) : 1; };
    auto bendMessage = [&] (int ch, float semis)
    {
        return juce::MidiMessage::pitchWheel (ch, juce::jlimit (0, 16383, 8192 + (int) (semis / range * 8192.0f)));
    };

    // note-offs first so a re-triggered pitch isn't cut by its predecessor
    for (size_t k = 0; k < c.notes.size(); ++k)
    {
        auto& n = c.notes[k];
        if (n.start >= c.length || n.start < 0) continue;
        const double e = clipStart + juce::jmin (n.start + n.length, c.length);
        if (e >= pos && e < segEnd)
            t.midi.addEvent (juce::MidiMessage::noteOff (channelFor (k), n.pitch), toSample (e));
    }
    for (size_t k = 0; k < c.notes.size(); ++k)
    {
        auto& n = c.notes[k];
        if (n.start >= c.length || n.start < 0) continue;
        const double s = clipStart + n.start;
        const double e = clipStart + juce::jmin (n.start + n.length, c.length);
        const int ch = channelFor (k);
        if (s >= pos && s < segEnd)
        {
            if (mpe)
            {
                // initial expression state before the note starts
                float bend = 0, pressure = 0, timbre = 0.5f;
                for (auto& x : n.expression)
                {
                    if (x.beat > 1.0e-6) break;
                    if (x.type == NoteExpression::PitchBend) bend = x.value;
                    else if (x.type == NoteExpression::Pressure) pressure = x.value;
                    else timbre = x.value;
                }
                t.midi.addEvent (bendMessage (ch, bend), toSample (s));
                t.midi.addEvent (juce::MidiMessage::channelPressureChange (ch, (int) (pressure * 127.0f)), toSample (s));
                t.midi.addEvent (juce::MidiMessage::controllerEvent (ch, 74, (int) (timbre * 127.0f)), toSample (s));
            }
            t.midi.addEvent (juce::MidiMessage::noteOn (ch, n.pitch, juce::jlimit (0.01f, 1.0f, n.velocity)), toSample (s));
        }
        if (mpe && ! n.expression.empty() && s < segEnd && e > pos)
            for (auto& x : n.expression)
            {
                const double b = s + x.beat;
                if (x.beat <= 1.0e-6 || b < pos || b >= segEnd || b >= e) continue;
                juce::MidiMessage m;
                if (x.type == NoteExpression::PitchBend)     m = bendMessage (ch, x.value);
                else if (x.type == NoteExpression::Pressure) m = juce::MidiMessage::channelPressureChange (ch, juce::jlimit (0, 127, (int) (x.value * 127.0f)));
                else                                         m = juce::MidiMessage::controllerEvent (ch, 74, juce::jlimit (0, 127, (int) (x.value * 127.0f)));
                t.midi.addEvent (m, toSample (b));
            }
    }
}

void AudioEngine::renderFrozen (const RenderTrack& rt, double pos, int len, int offset)
{
    const auto* a = rt.freezeAsset.get();
    if (a == nullptr) return;
    auto& t = *rt.track;
    playAsset (*a, t.scratch, snap->tempo.beatToSeconds (pos) * a->sampleRate, a->sampleRate / sampleRate,
               t.buffer.getWritePointer (0) + offset, t.buffer.getWritePointer (1) + offset, len, [] (int) { return 1.0f; });
}

void AudioEngine::applyAutomation (const RenderTrack& rt, double beat)
{
    const int mode = rt.track->autoMode.load();
    if (mode == Track::AutoOff || mode == Track::AutoWrite) return;   // write mode: the UI owns the values
    for (auto& lane : rt.lanes)
    {
        if ((mode == Track::AutoTouch || mode == Track::AutoLatch) && lane.live->touched.load()) continue;
        Project::setParam (rt, lane.target, automationValueAt (lane.points, beat));
    }
}

void AudioEngine::processTrack (const RenderTrack& rt, int n, double startBeat, double bps, bool offline)
{
    auto& t = *rt.track;
    if (rt.frozen)
        return;

    if (rt.isMidi)
    {
        if (rt.mpe && ! t.mpeConfigSent)
        {
            // MPE configuration: lower zone with 15 member channels and the track's pitch-bend range
            auto rpn = [&] (int ch, int param, int value)
            {
                t.midi.addEvent (juce::MidiMessage::controllerEvent (ch, 101, 0), 0);
                t.midi.addEvent (juce::MidiMessage::controllerEvent (ch, 100, param), 0);
                t.midi.addEvent (juce::MidiMessage::controllerEvent (ch, 6, value), 0);
                t.midi.addEvent (juce::MidiMessage::controllerEvent (ch, 38, 0), 0);
            };
            rpn (1, 6, 15);
            for (int ch = 2; ch <= 16; ++ch) rpn (ch, 0, (int) t.bendRange.load());
            t.mpeConfigSent = true;
        }
        t.synthParams.bendRange = t.bendRange.load();
        t.midiFx.process (t.midi, n, startBeat, bps, playing.load(), t.midiFxParams);

        if (rt.midiOut != nullptr && ! offline && ! t.midi.isEmpty())
            rt.midiOut->sendBlockOfMessages (t.midi, juce::Time::getMillisecondCounterHiRes(), sampleRate);

        switch ((Track::Instrument) t.instrument.load())
        {
            case Track::Instrument::Sampler: t.sampler.render (t.buffer, t.midi, n, rt.samplerSample.get()); break;
            case Track::Instrument::Drums:   t.drums.render (t.buffer, t.midi, n, rt.drumSamples); break;
            case Track::Instrument::Synth:
            default: if (t.synthParams.enabled.load()) t.synth.render (t.buffer, t.midi, n); break;
        }
    }

    for (size_t pi = 0; pi < rt.plugins.size(); ++pi)
    {
        auto& slot = rt.plugins[pi];
        auto* p = slot->instance.get();
        if (p == nullptr || slot->bypassed.load())
            continue;

        const int k = juce::jmax (2, p->getTotalNumInputChannels(), p->getTotalNumOutputChannels());
        juce::AudioBuffer<float> view (t.buffer.getArrayOfWritePointers(), juce::jmin (k, t.buffer.getNumChannels()), n);
        for (int ch = 2; ch < view.getNumChannels(); ++ch)
            view.clear (ch, 0, n);

        // sidechain: feed the source track's tap into the plugin's second input bus
        if (const int sc = rt.pluginSidechain[pi]; sc >= 0 && p->getBusCount (true) > 1)
        {
            auto& src = *snap->tracks[(size_t) sc].track;
            const int first = p->getChannelIndexInProcessBlockBuffer (true, 1, 0);
            const int count = p->getChannelCountOfBus (true, 1);
            for (int ch = 0; ch < count && first + ch < view.getNumChannels(); ++ch)
                view.copyFrom (first + ch, 0, src.tap, juce::jmin (ch, 1), 0, n);
        }

        p->setPlayHead (&playHead);
        p->setNonRealtime (offline);
        p->processBlock (view, t.midi);
    }

    const float* side[2] = { nullptr, nullptr };
    if (rt.compSidechain >= 0)
    {
        auto& src = *snap->tracks[(size_t) rt.compSidechain].track;
        side[0] = src.tap.getReadPointer (0);
        side[1] = src.tap.getReadPointer (1);
    }
    t.fx.process (t.buffer, n, t.fxParams, side[0] != nullptr ? side : nullptr);
}

/** Everything after the device chain that only touches this track's own buffers (safe in parallel). */
void AudioEngine::finishTrack (const RenderTrack& rt, int n)
{
    auto& t = *rt.track;
    if (t.id == captureTrackId)
    {
        captureBuffer.copyFrom (0, 0, t.buffer, 0, 0, n);
        captureBuffer.copyFrom (1, 0, t.buffer, 1, 0, n);
    }
    if (rt.needsTap)
    {
        t.tap.copyFrom (0, 0, t.buffer, 0, 0, n);
        t.tap.copyFrom (1, 0, t.buffer, 1, 0, n);
    }

    auto doSend = [&] (Send& s)
    {
        const float g = t.audible ? s.level.load() : 0.0f;
        s.out.copyFrom (0, 0, t.buffer, 0, 0, n);
        s.out.copyFrom (1, 0, t.buffer, 1, 0, n);
        s.out.applyGainRamp (0, n, s.lastGain, g);
        s.lastGain = g;
        s.delay.process (s.out.getWritePointer (0), s.out.getWritePointer (1), n);
    };
    for (auto& s : rt.sends) if (s->preFader.load()) doSend (*s);

    const float vol = t.audible ? t.volume.load() : 0.0f;
    const float angle = (t.pan.load() + 1.0f) * juce::MathConstants<float>::pi * 0.25f;
    const float gl = vol * std::cos (angle) * juce::MathConstants<float>::sqrt2;
    const float gr = vol * std::sin (angle) * juce::MathConstants<float>::sqrt2;

    t.buffer.applyGainRamp (0, 0, n, t.lastGainL, gl);
    t.buffer.applyGainRamp (1, 0, n, t.lastGainR, gr);
    t.lastGainL = gl;
    t.lastGainR = gr;

    const float pl = t.buffer.getMagnitude (0, 0, n), pr = t.buffer.getMagnitude (1, 0, n);
    if (pl > t.meterL.load()) t.meterL = pl;
    if (pr > t.meterR.load()) t.meterR = pr;

    for (auto& s : rt.sends) if (! s->preFader.load()) doSend (*s);

    t.outDelay.process (t.buffer.getWritePointer (0), t.buffer.getWritePointer (1), n);
}

void AudioEngine::render (float* const* out, int n, const LiveInput& in, bool offline)
{
    juce::FloatVectorOperations::clear (out[0], n);
    juce::FloatVectorOperations::clear (out[1], n);

    snap = project.acquireSnapshot (0);   // lock-free: the UI never blocks the audio thread
    if (snap == nullptr)
    {
        project.releaseSnapshot (0);
        return;
    }
    const auto& tempo = snap->tempo;
    auto& tracks = snap->tracks;

    blockStartBeat = playhead.load();
    const double blockBps = tempo.bpmAt (blockStartBeat) / 60.0 / sampleRate;

    for (auto& rt : tracks)
    {
        rt.track->buffer.clear (0, n);
        rt.track->midi.clear();
    }
    if (notesOffPending.exchange (false))
    {
        allNotesOffEverywhere();
        for (auto& rt : tracks)
            rt.track->fx.reset();
    }

    // ---- timeline playback, split at loop, tempo-change and clip-launch boundaries ----
    numPendingClicks = 0;
    if (playing.load())
    {
        const bool looping = project.loopEnabled.load() && ! (recording.load() && punchEnabled.load())
                               && project.loopEnd.load() > project.loopStart.load();

        // schedule queued clip launches
        for (auto& rt : tracks)
        {
            auto& t = *rt.track;
            if (t.sessionQueued.load() != -2 && t.sessionSwitchAt < 0)
                t.sessionSwitchAt = launchBoundary (playhead.load());
        }

        int done = 0;
        while (done < n)
        {
            const double pos = playhead.load();
            const double bps = tempo.bpmAt (pos) / 60.0 / sampleRate;
            int len = n - done;
            bool wrap = false;

            if (looping && pos < project.loopEnd.load())
            {
                const double toEnd = (project.loopEnd.load() - pos) / bps;
                if (toEnd < len)
                {
                    len = juce::jmax (1, (int) std::ceil (toEnd));
                    wrap = true;
                }
            }
            double boundary = tempo.nextTempoChangeAfter (pos);
            for (auto& rt : tracks)
            {
                auto& t = *rt.track;
                if (t.sessionSwitchAt >= 0)
                {
                    if (t.sessionSwitchAt <= pos + 1.0e-9)
                    {
                        // launch / stop now
                        const int q = t.sessionQueued.exchange (-2);
                        t.sessionPlaying = q >= 0 ? q : -1;
                        t.sessionLaunchBeat = t.sessionSwitchAt;
                        t.sessionSwitchAt = -1.0;
                        t.midi.addEvent (juce::MidiMessage::allNotesOff (1), done);
                        if (rt.mpe) for (int ch = 2; ch <= 16; ++ch) t.midi.addEvent (juce::MidiMessage::allNotesOff (ch), done);
                    }
                    else boundary = juce::jmin (boundary, t.sessionSwitchAt);
                }
            }
            if (! wrap && std::isfinite (boundary))
            {
                const double toChange = (boundary - pos) / bps;
                if (toChange < len) len = juce::jmax (1, (int) std::ceil (toChange));
            }

            for (auto& rt : tracks)
            {
                applyAutomation (rt, pos);
                if (rt.frozen) { renderFrozen (rt, pos, len, done); continue; }
                if (rt.isBus) continue;

                const int slot = rt.track->sessionPlaying.load();
                if (slot >= 0 && slot < (int) rt.slots.size() && rt.slots[(size_t) slot] != nullptr)
                {
                    // session clip: loops from its launch point, replacing the arrangement on this track
                    const auto& c = *rt.slots[(size_t) slot];
                    const double launch = rt.track->sessionLaunchBeat;
                    if (c.length > 1.0e-6 && pos >= launch - 1.0e-9)
                    {
                        const double k = std::floor ((pos - launch) / c.length + 1.0e-9);
                        const double iterStart = launch + k * c.length;
                        renderClip (rt, c, iterStart, pos, len, done, bps, (int) k);
                        renderClip (rt, c, iterStart + c.length, pos, len, done, bps, (int) k + 1);
                    }
                    continue;
                }
                for (auto& c : rt.clips)
                    renderClip (rt, c, c.start, pos, len, done, bps, 0);
            }

            const bool countIn = recording.load() && pos < recordArmBeat.load();
            if ((metronomeOn.load() || countIn) && ! offline)
            {
                const auto bar = tempo.barAt (pos);
                const double stepBeats = 4.0 / bar.den;
                for (double b = bar.start + std::ceil ((pos - bar.start) / stepBeats - 1.0e-9) * stepBeats;
                     b < pos + len * bps && numPendingClicks < (int) pendingClicks.size(); b += stepBeats)
                {
                    const auto bi = tempo.barAt (b + 1.0e-9);
                    pendingClicks[(size_t) numPendingClicks++] = { done + (int) ((b - pos) / bps), std::abs (bi.start - b) < 1.0e-6 };
                }
            }

            double newPos = pos + len * bps;
            if (wrap)
            {
                newPos = project.loopStart.load();
                if (recording.load()) ++numWraps;
                const int at = juce::jmin (done + len, n - 1);
                for (auto& rt : tracks)
                {
                    rt.track->midi.addEvent (juce::MidiMessage::allNotesOff (1), at);
                    rt.track->synth.allNotesOff();
                }
            }
            playhead = newPos;
            done += len;
        }
    }

    // ---- live MIDI goes to armed MIDI tracks, or the selected one ----
    if (! offline)
    {
        bool anyArmed = false;
        for (auto& rt : tracks)
            anyArmed |= (rt.isMidi && rt.track->armed.load());

        for (auto& rt : tracks)
        {
            auto& t = *rt.track;
            if (! rt.isMidi || ! (anyArmed ? t.armed.load() : t.id == liveMidiTrackId.load()))
                continue;
            const int dev = rt.midiInputIndex;
            for (int i = 0; i < (int) deviceMidi.size(); ++i)
                if (dev < 0 || dev == i)
                    t.midi.addEvents (deviceMidi[(size_t) i], in.offset, n, -in.offset);
            t.midi.addEvents (keyboardMidi, in.offset, n, -in.offset);
        }

        if (in.inputs != nullptr && in.numInputs > 0)
            for (auto& rt : tracks)
            {
                auto& t = *rt.track;
                if (rt.isMidi || rt.isBus || ! t.armed.load() || ! t.monitor.load()) continue;
                const int c0 = juce::jlimit (0, in.numInputs - 1, t.inputChannel.load());
                const int c1 = t.inputStereo.load() ? juce::jlimit (0, in.numInputs - 1, c0 + 1) : c0;
                if (in.inputs[c0] != nullptr && in.inputs[c1] != nullptr)
                {
                    t.buffer.addFrom (0, 0, in.inputs[c0] + in.offset, n);
                    t.buffer.addFrom (1, 0, in.inputs[c1] + in.offset, n);
                }
            }
    }

    // ---- solo propagation (soloing a track keeps its buses audible and vice versa) ----
    anySolo = false;
    for (auto& rt : tracks)
    {
        auto& t = *rt.track;
        t.soloPath = t.solo.load() || (soloOverrideId != 0 && t.id == soloOverrideId);
        t.upstreamSolo = false;
        anySolo |= t.soloPath;
    }
    for (auto& rt : tracks)
        if (rt.track->soloPath)
        {
            if (rt.outputIndex >= 0) tracks[(size_t) rt.outputIndex].track->soloPath = true;
            for (auto d : rt.sendDest) if (d >= 0) tracks[(size_t) d].track->soloPath = true;
        }
    for (auto it = tracks.rbegin(); it != tracks.rend(); ++it)
    {
        auto check = [&tracks] (int idx)
        {
            if (idx < 0) return false;
            auto& b = tracks[(size_t) idx];
            return b.isBus && (b.track->solo.load() || b.track->upstreamSolo);
        };
        if (check (it->outputIndex)) it->track->upstreamSolo = true;
        for (auto d : it->sendDest) if (check (d)) it->track->upstreamSolo = true;
    }
    for (auto& rt : tracks)
    {
        auto& t = *rt.track;
        t.audible = ! t.mute.load() && (! anySolo || t.soloPath || t.upstreamSolo);
    }

    // ---- process tracks level by level: tracks within a level are independent and run in parallel ----
    if (captureTrackId != 0)
        captureBuffer.clear (0, n);

    for (auto& level : snap->levels)
    {
        auto job = [&] (int k)
        {
            juce::ScopedNoDenormals noDenormals;
            auto& rt = tracks[(size_t) level[(size_t) k]];
            processTrack (rt, n, blockStartBeat, blockBps, offline);
            finishTrack (rt, n);
        };
        renderPool.run ((int) level.size(), job);

        // mix down in a fixed order (deterministic regardless of thread count)
        for (auto idx : level)
        {
            auto& rt = tracks[(size_t) idx];
            auto& t = *rt.track;
            for (size_t s = 0; s < rt.sends.size(); ++s)
                if (const int d = rt.sendDest[s]; d >= 0)
                {
                    auto& bus = *tracks[(size_t) d].track;
                    bus.buffer.addFrom (0, 0, rt.sends[s]->out, 0, 0, n);
                    bus.buffer.addFrom (1, 0, rt.sends[s]->out, 1, 0, n);
                }
            if (rt.outputIndex >= 0)
            {
                auto& bus = *tracks[(size_t) rt.outputIndex].track;
                bus.buffer.addFrom (0, 0, t.buffer, 0, 0, n);
                bus.buffer.addFrom (1, 0, t.buffer, 1, 0, n);
            }
            else
            {
                juce::FloatVectorOperations::add (out[0], t.buffer.getReadPointer (0), n);
                juce::FloatVectorOperations::add (out[1], t.buffer.getReadPointer (1), n);
            }
        }
    }

    snap = nullptr;
    project.releaseSnapshot (0);

    if (captureTrackId != 0)
    {
        juce::FloatVectorOperations::copy (out[0], captureBuffer.getReadPointer (0), n);
        juce::FloatVectorOperations::copy (out[1], captureBuffer.getReadPointer (1), n);
        return;
    }

    // ---- master ----
    const float mg = project.masterVolume.load();
    for (int ch = 0; ch < 2; ++ch)
    {
        float g = lastMasterGain;
        const float inc = (mg - lastMasterGain) / (float) n;
        for (int i = 0; i < n; ++i, g += inc)
            out[ch][i] *= g;
    }
    lastMasterGain = mg;

    if (project.master.limiterOn.load() && limiterPrepared)
    {
        auto peakOf = [&] { return juce::jmax (juce::FloatVectorOperations::findMaximum (out[0], n), -juce::FloatVectorOperations::findMinimum (out[0], n),
                                               juce::FloatVectorOperations::findMaximum (out[1], n), -juce::FloatVectorOperations::findMinimum (out[1], n)); };
        const float before = peakOf();
        limiter.setThreshold (project.master.ceilingDb.load());
        limiter.setRelease (juce::jmax (1.0f, project.master.releaseMs.load()));
        juce::dsp::AudioBlock<float> block (out, 2, (size_t) n);
        limiter.process (juce::dsp::ProcessContextReplacing<float> (block));
        const float after = peakOf();
        const float red = before > 1.0e-6f && after > 1.0e-6f ? juce::jmax (0.0f, juce::Decibels::gainToDecibels (before / after)) : 0.0f;
        if (red > limiterReduction.load()) limiterReduction = red;
    }

    if (numPendingClicks > 0 || clickSamplesLeft > 0)
    {
        const int clickLen = (int) (0.04 * sampleRate);
        int ci = 0;
        for (int i = 0; i < n; ++i)
        {
            if (ci < numPendingClicks && pendingClicks[(size_t) ci].offset <= i)
            {
                clickSamplesLeft = clickLen;
                clickFreq = pendingClicks[(size_t) ci].accent ? 1760.0 : 1100.0;
                clickPhase = 0;
                ++ci;
            }
            if (clickSamplesLeft > 0)
            {
                const float env = (float) clickSamplesLeft / (float) clickLen;
                const float s = 0.35f * env * env * (float) std::sin (clickPhase);
                clickPhase += juce::MathConstants<double>::twoPi * clickFreq / sampleRate;
                out[0][i] += s;
                out[1][i] += s;
                --clickSamplesLeft;
            }
        }
    }

    if (! offline)
    {
        const juce::SpinLock::ScopedTryLockType sl (previewLock);
        if (sl.isLocked() && previewAsset != nullptr)
        {
            const double step = previewAsset->sampleRate / sampleRate;
            if (previewPos < (double) previewAsset->numSamples)
            {
                playAsset (*previewAsset, previewScratch, previewPos, step, out[0], out[1], n, [] (int) { return 0.8f; });
                previewPos += n * step;
            }
        }

        analyser.push (out[0], out[1], n);
        loudness.process (out[0], out[1], n);
    }

    const float mlAbs = juce::jmax (juce::FloatVectorOperations::findMaximum (out[0], n), -juce::FloatVectorOperations::findMinimum (out[0], n));
    const float mrAbs = juce::jmax (juce::FloatVectorOperations::findMaximum (out[1], n), -juce::FloatVectorOperations::findMinimum (out[1], n));
    if (mlAbs > project.masterMeterL.load()) project.masterMeterL = mlAbs;
    if (mrAbs > project.masterMeterR.load()) project.masterMeterR = mrAbs;
}

//==============================================================================
// Offline export
//==============================================================================
bool AudioEngine::exportAudio (const ExportOptions& o, std::function<bool (double)> progress, juce::String& error)
{
    if (o.endBeat <= o.startBeat)
    {
        error = "The export range is empty - there is nothing to export.";
        return false;
    }

    std::unique_ptr<juce::AudioFormat> format;
    switch (o.format)
    {
        case ExportOptions::Aiff: format = std::make_unique<juce::AiffAudioFormat>(); break;
        case ExportOptions::Flac: format = std::make_unique<juce::FlacAudioFormat>(); break;
        case ExportOptions::Ogg:  format = std::make_unique<juce::OggVorbisAudioFormat>(); break;
        case ExportOptions::Mp3:
        {
            auto lame = findLameEncoder();
            if (! lame.existsAsFile()) { error = "MP3 export needs the 'lame' encoder installed (e.g. sudo apt install lame)."; return false; }
            format = std::make_unique<juce::LAMEEncoderAudioFormat> (lame);
            break;
        }
        default: format = std::make_unique<juce::WavAudioFormat>(); break;
    }

    int bits = o.bitDepth;
    if (o.format == ExportOptions::Flac) bits = juce::jmin (bits, 24);
    if (o.format == ExportOptions::Ogg || o.format == ExportOptions::Mp3) bits = 16;

    deviceManager.removeAudioCallback (this);

    const double oldRate = sampleRate;
    const int oldBlock = maxBlock;
    const double oldPos = playhead.load();
    const bool oldLoop = project.loopEnabled.load();
    const bool oldPlaying = playing.load();

    constexpr int block = 512;
    sampleRate = o.sampleRate;
    maxBlock = block;
    previewScratch.setSize (2, block * 5 + 16);
    captureBuffer.setSize (2, block);
    project.prepare (o.sampleRate, block);
    juce::dsp::ProcessSpec spec { o.sampleRate, (juce::uint32) block, 2 };
    limiter.prepare (spec);
    juce::AudioBuffer<float> buffer (2, block);

    captureTrackId = o.captureTrack;
    soloOverrideId = o.soloTrack;
    int skip = 0;
    if (auto* ct = project.findTrack (o.captureTrack)) skip = ct->ownLatency;   // freeze audio is latency-aligned
    else skip = project.masterLatency;
    offlineRender = true;

    const auto renderSecs = project.beatToSeconds (o.endBeat) - project.beatToSeconds (o.startBeat) + o.tailSeconds;
    const auto total = (juce::int64) (renderSecs * o.sampleRate);
    const juce::MidiBuffer noMidi;
    bool cancelled = false, ok = true;

    auto runPass = [&] (juce::AudioFormatWriter* writer, float gain, float& peakOut, double progressBase, double progressScale)
    {
        project.loopEnabled = false;
        playhead = o.startBeat;
        notesOffPending = true;
        playing = true;
        lastMasterGain = project.masterVolume.load();
        limiter.reset();
        juce::Random rng (42);
        juce::int64 done = 0, skipped = 0;
        while (done < total)
        {
            const int n = (int) std::min<juce::int64> ((juce::int64) block, total + skip - skipped - done);
            if (n <= 0) break;
            float* chans[2] = { buffer.getWritePointer (0), buffer.getWritePointer (1) };
            render (chans, n, {}, true);

            int start = 0;
            if (skipped < skip) { start = (int) std::min<juce::int64> (n, skip - skipped); skipped += start; }
            const int count = juce::jmin (n - start, (int) (total - done));
            if (count <= 0) continue;

            for (int ch = 0; ch < 2; ++ch)
            {
                auto* d = chans[ch] + start;
                if (! juce::exactlyEqual (gain, 1.0f)) juce::FloatVectorOperations::multiply (d, gain, count);
                peakOut = juce::jmax (peakOut, juce::FloatVectorOperations::findMaximum (d, count), -juce::FloatVectorOperations::findMinimum (d, count));
                if (writer != nullptr && bits == 16 && o.dither)
                    for (int i = 0; i < count; ++i)
                        d[i] += (rng.nextFloat() - rng.nextFloat()) / 32768.0f;
            }
            if (writer != nullptr)
            {
                const float* w[2] = { chans[0] + start, chans[1] + start };
                writer->writeFromFloatArrays (w, 2, count);
            }
            done += count;
            if (progress && ! progress (progressBase + progressScale * (double) done / (double) total))
            {
                cancelled = true;
                return;
            }
        }
    };

    float gain = 1.0f;
    if (o.normalize)
    {
        float peak = 0.0f;
        runPass (nullptr, 1.0f, peak, 0.0, 0.5);
        if (peak > 1.0e-6f) gain = juce::Decibels::decibelsToGain (-0.3f) / peak;
    }

    if (! cancelled)
    {
        o.file.deleteFile();
        std::unique_ptr<juce::OutputStream> stream (o.file.createOutputStream());
        if (stream == nullptr)
        {
            error = "Cannot write to " + o.file.getFullPathName();
            ok = false;
        }
        else
        {
            auto opts = juce::AudioFormatWriterOptions{}.withSampleRate (o.sampleRate).withNumChannels (2).withBitsPerSample (bits);
            if (bits == 32) opts = opts.withSampleFormat (juce::AudioFormatWriterOptions::SampleFormat::floatingPoint);
            if (o.format == ExportOptions::Ogg) opts = opts.withQualityOptionIndex (juce::jmin (6, format->getQualityOptions().size() - 1));
            if (o.format == ExportOptions::Mp3) opts = opts.withQualityOptionIndex (juce::jmin (12, format->getQualityOptions().size() - 1));
            auto writer = format->createWriterFor (stream, opts);
            if (writer == nullptr)
            {
                error = "Could not create a " + format->getFormatName() + " writer for these settings.";
                ok = false;
            }
            else
            {
                float peak = 0;
                runPass (writer.get(), gain, peak, o.normalize ? 0.5 : 0.0, o.normalize ? 0.5 : 1.0);
            }
        }
    }

    captureTrackId = 0;
    soloOverrideId = 0;
    offlineRender = false;
    playing = oldPlaying && false;
    playhead = oldPos;
    project.loopEnabled = oldLoop;
    notesOffPending = true;
    sampleRate = oldRate;
    maxBlock = oldBlock;
    previewScratch.setSize (2, oldBlock * 5 + 16);
    captureBuffer.setSize (2, oldBlock);
    project.prepare (oldRate, oldBlock);
    juce::dsp::ProcessSpec spec2 { oldRate, (juce::uint32) oldBlock, 2 };
    limiter.prepare (spec2);
    {
        const juce::ScopedLock sl (project.lock);
        for (auto& t : project.tracks)
            for (auto& p : t->plugins)
                if (p->instance != nullptr)
                    p->instance->setNonRealtime (false);
    }
    deviceManager.addAudioCallback (this);

    if (cancelled)
    {
        o.file.deleteFile();
        error = "Export cancelled.";
        return false;
    }
    if (! ok) o.file.deleteFile();
    return ok;
}

bool AudioEngine::renderToBuffer (const ExportOptions& options, juce::AudioBuffer<float>& result)
{
    auto o = options;
    o.file = juce::File::createTempFile (".wav");
    o.format = ExportOptions::Wav;
    o.bitDepth = 32;
    o.dither = false;
    juce::String error;
    if (! exportAudio (o, {}, error)) return false;
    juce::WavAudioFormat wav;
    std::unique_ptr<juce::AudioFormatReader> r (wav.createReaderFor (o.file.createInputStream().release(), true));
    bool ok = false;
    if (r != nullptr)
    {
        result.setSize ((int) r->numChannels, (int) r->lengthInSamples);
        ok = r->read (&result, 0, (int) r->lengthInSamples, 0, true, true);
    }
    r.reset();
    o.file.deleteFile();
    return ok;
}

juce::File AudioEngine::findLameEncoder()
{
    for (auto path : { "/usr/bin/lame", "/usr/local/bin/lame", "/opt/homebrew/bin/lame", "C:\\Program Files\\LAME\\lame.exe" })
        if (juce::File (path).existsAsFile())
            return juce::File (path);
    return {};
}
