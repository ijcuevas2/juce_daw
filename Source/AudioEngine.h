#pragma once

#include "Model.h"
#include "RenderPool.h"

class LinkSync;

/**
    Real-time engine. Each block it reads the project's current immutable RenderSnapshot
    (no locks), renders clips / session clips into tracks, processes tracks level by level
    (independent tracks in parallel on a RenderPool), routes buses and sends with plugin-delay
    compensation, and handles the master bus, metronome, recording, MIDI clock, Ableton Link,
    streaming prefetch and offline rendering.
*/
class AudioEngine : public juce::AudioIODeviceCallback,
                    private juce::Timer
{
public:
    AudioEngine (Project&, juce::ApplicationProperties&);
    ~AudioEngine() override;

    void shutdown();

    // ---- transport (message thread) ----
    void play();
    void stop();
    void togglePlay()                 { if (isPlaying()) stop(); else play(); }
    void toggleRecord();
    bool isPlaying() const            { return playing.load(); }
    bool isRecording() const          { return recording.load(); }
    bool isCountingIn() const         { return recording.load() && playhead.load() < recordArmBeat.load(); }
    double getPosition() const        { return playhead.load(); }
    void setPosition (double beats);

    std::atomic<bool> metronomeOn { false };
    std::atomic<int>  countInBars { 0 };
    std::atomic<bool> punchEnabled { false };      // punch range = loop range
    std::atomic<bool> midiOverdub { true };        // false = replace
    std::atomic<double> recordQuantize { 0.0 };    // beats; 0 = off
    std::atomic<bool> latencyCompensation { true };
    std::atomic<juce::uint32> liveMidiTrackId { 0 };   // track that receives live MIDI

    // ---- session view ----
    void launchSlot (Track&, int slot);   // queues the slot (starts the transport if needed)
    void stopSlot (Track&);
    void launchScene (int scene);
    void stopAllSlots();

    // ---- multi-core rendering ----
    void setRenderThreads (int n);        // -1 = automatic
    int  getRenderThreads() const { return renderPool.getNumThreads(); }

    // ---- MIDI sync ----
    std::atomic<bool> syncToMidiClock { false };
    std::atomic<double> externalBpm { 0.0 };       // measured from incoming clock
    void setClockOutput (const juce::String& deviceId);
    juce::String getClockOutput() const { return clockOutId; }
    void updateMidiOutputs();                      // opens devices referenced by tracks
    void refreshMidiInputs();
    /** MIDI input devices whose messages must not reach tracks (used by control surfaces). */
    juce::StringArray excludedMidiInputs;

    // ---- Ableton Link ----
    bool isLinkAvailable() const;
    void enableLink (bool);
    bool isLinkEnabled() const;
    int  getLinkPeers() const;
    std::atomic<double> linkBpm { 0.0 };           // tempo reported by the Link session
    void pushTempoToLink (double bpm);

    // ---- live CC feed (for MIDI learn / mappings), drained on the message thread ----
    struct CCEvent { int channel, cc, value; };
    int popCCEvents (CCEvent* dest, int max);

    // ---- preview player (file browser) ----
    void previewFile (std::shared_ptr<const AudioAsset>);
    void stopPreview() { previewFile (nullptr); }

    // ---- offline render ----
    struct ExportOptions
    {
        enum Format { Wav = 0, Aiff, Flac, Ogg, Mp3 };
        juce::File file;
        int format = Wav;
        int bitDepth = 24;            // 16, 24, 32 (float)
        double sampleRate = 44100.0;
        double startBeat = 0, endBeat = 0;
        double tailSeconds = 2.0;
        bool normalize = false;
        bool dither = true;           // applied for 16-bit
        juce::uint32 soloTrack = 0;   // stems: only this track (through its buses) is audible
        juce::uint32 captureTrack = 0;// freeze/bounce: this track's pre-fader output only
    };
    bool exportAudio (const ExportOptions&, std::function<bool (double progress)> progressCallback, juce::String& error);
    /** Offline render straight into memory (used by tests and analysis). */
    bool renderToBuffer (const ExportOptions&, juce::AudioBuffer<float>& result);
    static juce::File findLameEncoder();

    /** Called on the message thread after a recording pass finished. */
    std::function<void()> onRecordingWillFinish, onRecordingFinished;

    juce::AudioDeviceManager deviceManager;
    juce::MidiKeyboardState keyboardState;   // on-screen keyboard / note preview

    // master metering
    LoudnessMeter loudness;
    AnalyserFifo analyser;
    std::atomic<float> limiterReduction { 0.0f };

    double getSampleRate() const { return sampleRate; }
    juce::StringArray getMidiInputNames() const;
    int getTotalLatencySamples() const { return project.masterLatency; }

    // ---- AudioIODeviceCallback ----
    void audioDeviceIOCallbackWithContext (const float* const* inputs, int numInputs,
                                           float* const* outputs, int numOutputs, int numSamples,
                                           const juce::AudioIODeviceCallbackContext&) override;
    void audioDeviceAboutToStart (juce::AudioIODevice*) override;
    void audioDeviceStopped() override;

private:
    struct RecEvent { double beat; int pass; juce::uint8 data[3]; };
    struct AudioTake
    {
        juce::uint32 trackId;
        int channel = 0;
        bool stereo = true;
        juce::File file;
        std::unique_ptr<juce::AudioFormatWriter::ThreadedWriter> writer;
    };

    struct LiveInput
    {
        const float* const* inputs = nullptr;
        int numInputs = 0;
        int offset = 0;
    };

    void render (float* const* out, int numSamples, const LiveInput& in, bool offline);
    void renderClip (const RenderTrack&, const Clip&, double clipStart, double pos, int len, int offset, double bps, int noteChannelBase);
    void renderFrozen (const RenderTrack&, double pos, int len, int offset);
    void applyAutomation (const RenderTrack&, double beat);
    void processTrack (const RenderTrack&, int numSamples, double startBeat, double bps, bool offline);
    void finishTrack (const RenderTrack&, int numSamples);
    void allNotesOffEverywhere();
    void beginRecording();
    void finishRecording();
    void timerCallback() override;
    juce::File getRecordingFolder() const;
    void handleClockMessage (const juce::MidiMessage&, juce::int64 sampleTime);
    void sendClock (int numSamples, double startBeat, double bps, bool wasPlaying, bool isPlayingNow);
    double launchBoundary (double pos) const;

    struct EnginePlayHead final : public juce::AudioPlayHead
    {
        juce::Optional<PositionInfo> getPosition() const override;
        AudioEngine* engine = nullptr;
    };

    struct Prefetcher;

    Project& project;
    juce::ApplicationProperties& properties;
    EnginePlayHead playHead;
    double blockStartBeat = 0;
    const RenderSnapshot* snap = nullptr;   // valid during render()
    bool isShutDown = false;
    RenderPool renderPool;
    std::unique_ptr<Prefetcher> prefetcher;
    std::unique_ptr<LinkSync> link;

    // MIDI inputs: one collector per device so tracks can filter by device
    struct MidiIn { juce::String identifier, name; std::unique_ptr<juce::MidiMessageCollector> collector; bool excluded = false; };
    std::vector<std::unique_ptr<MidiIn>> midiIns;
    juce::CriticalSection midiInLock;
    std::vector<juce::MidiBuffer> deviceMidi;   // per device, per callback
    juce::MidiBuffer keyboardMidi;              // on-screen keyboard

    std::atomic<bool>   playing { false }, recording { false }, notesOffPending { false };
    std::atomic<double> playhead { 0.0 };
    bool wasPlaying = false;
    double sampleRate = 44100.0;
    int maxBlock = 512;
    juce::int64 totalSamples = 0;

    juce::AudioBuffer<float> mixBuffer, captureBuffer, previewScratch;
    float lastMasterGain = 0;
    juce::dsp::Limiter<float> limiter;
    bool limiterPrepared = false;
    bool anySolo = false;

    // metronome
    struct Click { int offset; bool accent; };
    std::array<Click, 32> pendingClicks {};
    int numPendingClicks = 0;
    int clickSamplesLeft = 0;
    double clickPhase = 0, clickFreq = 1000;

    // recording
    juce::TimeSliceThread writerThread { "Audio Recorder" };
    juce::CriticalSection takesLock;
    std::vector<AudioTake> takes;
    std::atomic<double> recordStartBeat { 0.0 }, recordArmBeat { 0.0 };
    std::atomic<juce::int64> recSamplesWritten { 0 };
    std::atomic<int> numWraps { 0 };
    juce::AbstractFifo midiFifo { 16384 };
    std::vector<RecEvent> midiFifoData = std::vector<RecEvent> (16384);
    std::vector<RecEvent> recordedMidi;
    std::atomic<bool> stopRequested { false };
    int recordLatencySamples = 0;

    // CC feed
    juce::AbstractFifo ccFifo { 1024 };
    std::array<CCEvent, 1024> ccData {};

    // MIDI clock
    juce::String clockOutId;
    std::atomic<juce::MidiOutput*> clockOut { nullptr };
    std::vector<std::unique_ptr<juce::MidiOutput>> clockOutputs;   // kept alive until shutdown
    juce::int64 lastTickSample = -1;
    double tickIntervalAvg = 0;
    juce::MidiBuffer clockBuffer;
    std::map<juce::String, std::unique_ptr<juce::MidiOutput>> midiOutputs;

    // preview
    juce::SpinLock previewLock;
    std::shared_ptr<const AudioAsset> previewAsset;
    double previewPos = 0;

    // offline capture / solo override
    juce::uint32 captureTrackId = 0, soloOverrideId = 0;
    bool offlineRender = false;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (AudioEngine)
};
