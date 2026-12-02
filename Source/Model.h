#pragma once

#include "Common.h"
#include "Asset.h"
#include "DSP.h"
#include "Instruments.h"
#include "MidiFx.h"

class PluginHost;
class Track;

//==============================================================================
/** Per-note MPE expression point (time relative to the note start). */
struct NoteExpression
{
    enum Type { PitchBend = 0, Pressure, Timbre };
    double beat = 0;
    int    type = PitchBend;
    float  value = 0;   // PitchBend: semitones; Pressure/Timbre: 0..1
};

struct Note
{
    Note (int p = 60, double s = 0, double l = 1, float v = 0.8f, std::vector<NoteExpression> e = {})
        : pitch (p), start (s), length (l), velocity (v), expression (std::move (e)) {}

    int    pitch    = 60;
    double start    = 0;    // beats, relative to clip start
    double length   = 1;    // beats
    float  velocity = 0.8f; // 0..1
    std::vector<NoteExpression> expression;   // MPE
};

/** A continuous-controller event inside a MIDI clip. */
struct CCPoint
{
    enum Type { Controller = 0, PitchBend, ChannelPressure };
    double beat   = 0;      // relative to clip start
    int    type   = Controller;
    int    number = 1;      // CC number for Controller
    float  value  = 0;      // 0..1 (pitch bend: 0.5 = centre)
};

struct Clip
{
    enum class Type { Audio, Midi };

    juce::uint32 id = 0;
    Type type = Type::Midi;
    juce::String name;
    juce::Colour colour;
    double start  = 0;  // beats
    double length = 4;  // beats
    bool muted = false; // muted clips act as alternative takes

    // ---- audio ----
    juce::File file;
    std::shared_ptr<const AudioAsset> asset;      // original file
    std::shared_ptr<const AudioAsset> playAsset;  // processed (stretched / pitched / reversed) or == asset
    double sourceOffset = 0;  // seconds into playAsset (before stretching)
    float  gain = 1.0f;
    double fadeIn = 0, fadeOut = 0;   // beats
    double stretch = 1.0;             // time ratio (2 = twice as long)
    double pitch = 0.0;               // semitones
    bool   reversed = false;
    bool   followTempo = false;       // re-stretch when the tempo changes
    double originalBpm = 120.0;       // tempo the audio was recorded / authored at

    // ---- MIDI ----
    std::vector<Note> notes;
    std::vector<CCPoint> cc;

    double end() const { return start + length; }
};

/** Deep copy of a clip (new clip gets id 0, i.e. a fresh id when added). */
std::unique_ptr<Clip> cloneClip (const Clip&);

//==============================================================================
// Tempo / time signature
//==============================================================================
struct TempoPoint  { double beat = 0; double bpm = 120; };
struct SigPoint    { int bar = 0; int num = 4, den = 4; };   // bar index (0-based)
struct BarInfo     { int bar = 0; double start = 0, length = 4; int num = 4, den = 4; };

/** Value copy of the tempo map (used by the audio thread via the render snapshot). */
struct TempoData
{
    double bpm = 120;
    int sigNum = 4, sigDen = 4;
    std::vector<TempoPoint> tempoChanges;
    std::vector<SigPoint> sigChanges;

    double bpmAt (double beat) const;
    double beatToSeconds (double beat) const;
    double secondsToBeat (double seconds) const;
    double nextTempoChangeAfter (double beat) const;
    BarInfo barAt (double beat) const;
    double barStart (int bar) const;
};

//==============================================================================
// Parameters that can be automated / MIDI-mapped
//==============================================================================
struct ParamDef
{
    const char* id;
    const char* name;
    float min, max;
    bool logScale;
    std::atomic<float>& (*get) (Track&);

    float toNormalised (float v) const;
    float fromNormalised (float n) const;
};

const std::vector<ParamDef>& builtinParams();
int findBuiltinParam (const juce::String& id);

//==============================================================================
struct AutoPoint
{
    double beat = 0;
    float  value = 0;   // normalised 0..1
    float  curve = 0;   // -1..1 shape of the segment to the next point
};

/** Which parameter an automation lane (or MIDI mapping) drives. */
struct ParamTarget
{
    enum class Kind { Builtin, Plugin, Send, Invalid };
    explicit ParamTarget (const juce::String& paramId = {});
    Kind kind = Kind::Invalid;
    int defIndex = -1;
    juce::uint32 uid = 0;     // plugin slot uid or bus id
    int paramIndex = 0;
};

float automationValueAt (const std::vector<AutoPoint>& points, double beat);

struct AutomationLane : public ParamTarget
{
    using Kind = ParamTarget::Kind;
    explicit AutomationLane (const juce::String& paramId);

    juce::String param;       // "vol", "synth.cutoff", "plug.<uid>.<index>", "send.<busId>"
    std::vector<AutoPoint> points;    // sorted by beat
    std::atomic<bool> touched { false };

    float valueAt (double beat) const { return automationValueAt (points, beat); }
    void  addPoint (double beat, float value, float curve = 0.0f);
    void  removeRange (double from, double to);
};

//==============================================================================
struct PluginSlot
{
    PluginSlot();
    ~PluginSlot();

    juce::uint32 uid = 0;
    juce::PluginDescription description;
    std::unique_ptr<juce::AudioPluginInstance> instance;
    std::atomic<bool> bypassed { false };
    std::atomic<juce::uint32> sidechainTrack { 0 };
    bool sandboxed = false;           // runs in a separate process

    // A/B comparison
    juce::MemoryBlock abState[2];
    int abIndex = 0;
    void switchAB();

    // cached state for cheap undo snapshots
    juce::MemoryBlock cachedState;
    int cachedVersion = -1;
    std::atomic<int> stateVersion { 0 };
    bool editorOpen = false;
    const juce::MemoryBlock& getState();

    // Parameter-change feed (for automation recording + MIDI learn), drained on the message thread
    struct Change { int index; float value; int gesture; };   // gesture: 0 = value, 1 = begin, 2 = end
    void attachListener();
    int  popChanges (Change* dest, int max);

private:
    struct Listener;
    std::unique_ptr<Listener> listener;
    juce::SpinLock fifoLock;
    juce::AbstractFifo fifo { 512 };
    std::array<Change, 512> changes {};
    friend struct Listener;
    void push (Change);
};

struct Send
{
    Send();
    juce::uint32 bus = 0;
    std::atomic<float> level { 0.5f };
    std::atomic<bool>  preFader { false };
    CompDelay delay;
    juce::AudioBuffer<float> out;   // per-block send signal (audio thread)
    float lastGain = 0;
};

//==============================================================================
class Track
{
public:
    enum class Type { Audio, Midi, Bus };
    enum class Instrument { Synth = 0, Sampler, Drums };
    enum AutoMode { AutoOff = 0, AutoRead, AutoTouch, AutoLatch, AutoWrite };
    static constexpr int maxChannels = 16;

    Track (Type t, juce::uint32 trackId);
    ~Track();

    void prepare (double sampleRate, int maxBlock);
    int  requiredChannels() const;

    juce::uint32 id;
    Type type;
    juce::String name;
    juce::Colour colour;

    std::vector<std::unique_ptr<Clip>> clips;
    std::vector<std::unique_ptr<Clip>> slots;          // session (clip launcher) slots; may contain nullptrs
    std::vector<std::shared_ptr<PluginSlot>> plugins;
    std::vector<std::shared_ptr<Send>> sends;
    std::vector<std::shared_ptr<AutomationLane>> automation;

    std::atomic<float> volume { 0.8f };   // linear gain
    std::atomic<float> pan    { 0.0f };   // -1..1
    std::atomic<bool>  mute   { false };
    std::atomic<bool>  solo   { false };
    std::atomic<bool>  armed  { false };
    std::atomic<bool>  monitor { false }; // input monitoring when armed
    std::atomic<int>   autoMode { AutoRead };
    std::atomic<int>   instrument { (int) Instrument::Synth };
    std::atomic<juce::uint32> output { 0 };  // 0 = master, otherwise a bus track id

    // MPE
    std::atomic<bool>  mpe { false };
    std::atomic<float> bendRange { 2.0f };   // semitones (48 is common for MPE)

    // inputs / outputs
    std::atomic<int>  inputChannel { 0 };   // first input channel (audio tracks)
    std::atomic<bool> inputStereo { true };
    juce::String midiInputId;               // empty = all devices
    std::atomic<int>  midiInputIndex { -1 };
    juce::String midiOutputId;              // external MIDI output (MIDI tracks)
    juce::MidiOutput* midiOut = nullptr;    // owned by the engine

    // freeze
    bool frozen = false;
    std::shared_ptr<const AudioAsset> freezeAsset;
    juce::File freezeFile;

    // session (clip launcher) playback state
    std::atomic<int> sessionPlaying { -1 };   // slot index or -1
    std::atomic<int> sessionQueued { -2 };    // slot index, -1 = stop, -2 = nothing queued
    double sessionLaunchBeat = 0;             // audio thread
    double sessionSwitchAt = -1.0;            // audio thread: beat at which the queued slot starts

    // view state (message thread)
    int  height = 76;
    bool collapsed = false;          // buses: hide the tracks routed into them
    bool showAutomation = false;
    juce::String shownLane { "vol" };

    SynthParams   synthParams;
    FxParams      fxParams;
    MidiFxParams  midiFxParams;
    SamplerParams samplerParams;
    DrumParams    drumParams;

    // ---- audio-thread state ----
    BuiltinSynth synth { synthParams };
    Sampler      sampler { samplerParams };
    DrumMachine  drums { drumParams };
    BuiltinFx    fx;
    MidiFxChain  midiFx;
    juce::AudioBuffer<float> buffer, tap, scratch;
    juce::MidiBuffer midi;
    float lastGainL = 0, lastGainR = 0;
    std::atomic<float> meterL { 0 }, meterR { 0 };
    CompDelay outDelay;
    int ownLatency = 0;
    bool needsTap = false;
    bool soloPath = false, upstreamSolo = false, audible = true;   // per-block solo propagation
    std::array<int, 128> mpeChannelForPitch {};                    // MPE playback channel allocation
    bool mpeConfigSent = false;

    Clip* findClip (juce::uint32 clipId) const;
    AutomationLane* findLane (const juce::String& param) const;
    Send* findSend (juce::uint32 bus) const;
    PluginSlot* findPlugin (juce::uint32 uid) const;
    bool isBus() const { return type == Type::Bus; }
};

//==============================================================================
/**
    Immutable copy of everything the audio thread needs, published by the message
    thread after every edit. The audio thread never takes a lock: it reads the
    current snapshot through a hazard pointer (see Project::acquireSnapshot).
*/
struct RenderTrack
{
    std::shared_ptr<Track> track;               // DSP state + atomics (kept alive by the snapshot)
    std::vector<Clip> clips;                    // value copies (unmuted only)
    std::vector<std::shared_ptr<const Clip>> slots;
    struct Lane { ParamTarget target; std::vector<AutoPoint> points; std::shared_ptr<AutomationLane> live; };
    std::vector<Lane> lanes;
    std::vector<std::shared_ptr<Send>> sends;
    std::vector<int> sendDest;                  // snapshot index of each send's bus (-1 = none)
    std::vector<std::shared_ptr<PluginSlot>> plugins;
    std::vector<int> pluginSidechain;           // snapshot index of each plugin's sidechain source (-1 = none)
    int compSidechain = -1;
    int outputIndex = -1;                       // -1 = master
    std::shared_ptr<const AudioAsset> samplerSample, freezeAsset;
    std::array<const AudioAsset*, DrumParams::numPads> drumSamples {};
    std::vector<std::shared_ptr<const AudioAsset>> keepAlive;
    juce::MidiOutput* midiOut = nullptr;
    int midiInputIndex = -1;
    int level = 0;                              // dependency depth (tracks on one level render in parallel)
    bool frozen = false, needsTap = false, isBus = false, isMidi = false, mpe = false;
};

struct RenderSnapshot
{
    std::vector<RenderTrack> tracks;            // in dependency (processing) order
    int numLevels = 1;
    std::vector<std::vector<int>> levels;       // track indices per dependency level
    int masterLatency = 0;
    TempoData tempo;
};

struct Marker      { juce::uint32 id = 0; double beat = 0; juce::String name; };
struct MidiMapping { int channel = 0; int cc = 0; juce::uint32 track = 0; juce::String param; };

/**
    The whole song. All mutation happens on the message thread (holding `lock`
    so offline renders see a consistent model); every change ends with publish(),
    which hands an immutable RenderSnapshot to the audio thread.
*/
class Project : public juce::ChangeBroadcaster
{
public:
    Project (PluginHost&, AssetCache&);
    ~Project() override;

    juce::CriticalSection lock;

    std::vector<std::shared_ptr<Track>> tracks;
    std::vector<Track*> renderOrder;        // topological processing order (rebuilt by rebuildGraph)
    int masterLatency = 0;

    std::atomic<double> bpm          { 120.0 };   // tempo at beat 0
    std::atomic<int>    sigNum       { 4 }, sigDen { 4 };   // time signature at bar 1
    std::vector<TempoPoint> tempoChanges;          // later tempo changes, sorted
    std::vector<SigPoint>   sigChanges;            // later signature changes, sorted by bar
    std::vector<Marker>     markers;
    std::vector<MidiMapping> midiMappings;

    std::atomic<float>  masterVolume { 0.9f };
    std::atomic<bool>   loopEnabled  { false };
    std::atomic<double> loopStart    { 0.0 };
    std::atomic<double> loopEnd      { 16.0 };
    std::atomic<float>  masterMeterL { 0 }, masterMeterR { 0 };
    MasterParams master;

    // session view
    int numScenes = 8;
    std::atomic<double> launchQuantize { -1.0 };   // beats; -1 = one bar, 0 = immediate

    // video
    juce::File videoFile;
    double videoOffset = 0;   // seconds the video starts after beat 0

    juce::File file;

    // ---- tempo / time signature ----
    TempoData getTempo() const;
    double bpmAt (double beat) const;
    double beatToSeconds (double beat) const;
    double secondsToBeat (double seconds) const;
    double nextTempoChangeAfter (double beat) const;
    using BarInfo = ::BarInfo;
    BarInfo barAt (double beat) const;
    double barStart (int bar) const;
    void forEachBar (double fromBeat, double toBeat, const std::function<void (const BarInfo&)>& fn) const;
    juce::String formatPosition (double beat) const;  // bar.beat.tick
    void setTempoChange (double beat, double newBpm);
    void removeTempoChange (double beat);
    void setSignatureChange (int bar, int num, int den);
    void removeSignatureChange (int bar);
    void tempoChanged();          // refreshes tempo-following clips + broadcasts

    // ---- queries ----
    Track* findTrack (juce::uint32 id) const;
    Clip*  findClip (juce::uint32 clipId, Track** owner = nullptr) const;   // arrangement and session clips
    int    indexOfTrack (juce::uint32 id) const;
    double getEndBeat() const;
    std::vector<Track*> getBuses() const;
    bool   isTrackVisible (const Track&) const;

    // ---- edits (message thread) ----
    Track* addTrack (Track::Type type, juce::String name = {});
    void   deleteTrack (juce::uint32 id);
    void   moveTrack (juce::uint32 id, int newIndex);
    Clip*  addMidiClip (Track& t, double start, double length);
    Clip*  addAudioClip (Track& t, const juce::File& f, double start, juce::String* error = nullptr);
    Clip*  addClip (Track& t, std::unique_ptr<Clip> c);
    Clip*  addMidiFileClip (Track& t, const juce::File& f, double start, juce::String* error = nullptr);
    void   deleteClip (juce::uint32 clipId);
    Clip*  duplicateClip (juce::uint32 clipId);
    bool   splitClip (juce::uint32 clipId, double atBeat);
    void   moveClipToTrack (juce::uint32 clipId, Track& dest);
    bool   addPlugin (Track& t, const juce::PluginDescription& d, juce::String& error, bool sandboxed = false);
    void   removePlugin (Track& t, int index);
    void   clear();

    // session slots
    Clip*  setSlotClip (Track& t, int slot, std::unique_ptr<Clip> c);
    void   clearSlot (Track& t, int slot);
    void   setNumScenes (int n);

    // routing
    bool   wouldCreateCycle (juce::uint32 from, juce::uint32 toBus) const;
    bool   setOutput (Track&, juce::uint32 bus);
    bool   addSend (Track&, juce::uint32 bus);
    void   removeSend (Track&, juce::uint32 bus);
    void   rebuildGraph();
    bool   latenciesChanged() const;

    // automation
    AutomationLane& getOrCreateLane (Track&, const juce::String& param);
    void removeLane (Track&, const juce::String& param);
    static bool  getParam (Track&, const juce::String& param, float& normalised);
    static void  setParam (Track&, const juce::String& param, float normalised);   // message thread
    static void  setParam (const RenderTrack&, const ParamTarget&, float normalised); // audio thread
    juce::String paramName (const Track&, const juce::String& param) const;
    static juce::StringArray automatableParams (const Track&);

    // clip helpers
    void   updateClipAsset (Clip&);
    double clipMaxLength (const Clip&) const;            // in beats, for audio clips
    double clipSourceSecondsAt (const Clip&, double beat) const;  // seconds into playAsset
    std::vector<Clip*> clipsInRange (double from, double to) const;

    // time-range editing (ripple)
    void insertTime (double at, double length);
    void deleteTime (double from, double to);

    // markers
    void addMarker (double beat, const juce::String& name);
    void removeMarker (juce::uint32 id);

    juce::uint32 newId()
    {
        if (idTag != 0) return (idTag << 24) | (++taggedCounter & 0xFFFFFF);   // collaboration: per-peer id range
        return nextId++;
    }
    /** Collaboration: ids created from now on are (tag << 24) | counter (tag 1..127, 0 = normal). */
    void setIdTag (juce::uint32 tag);
    juce::uint32 getIdTag() const { return idTag; }
    /** Publishes a new render snapshot and broadcasts a change message. */
    void changed() { publish(); sendChangeMessage(); }

    // ---- lock-free hand-over to the audio / render threads ----
    void publish();
    const RenderSnapshot* acquireSnapshot (int reader);   // reader 0 = audio/render, 1 = disk prefetch
    void releaseSnapshot (int reader);
    void collectGarbage();
    std::atomic<int> changeCounter { 0 };

    // ---- persistence & undo snapshots ----
    std::unique_ptr<juce::XmlElement> toXml (bool forUndo = false) const;
    /** Rebuilds the project from xml. If reuseTracks, tracks with matching ids keep their live
        plugin instances; if onlyTracks is given, other tracks are left untouched. */
    void applyState (const juce::XmlElement& xml, bool reuseTracks, const std::set<juce::uint32>* onlyTracks = nullptr);
    std::unique_ptr<juce::XmlElement> trackToXml (const Track&, bool forUndo) const;
    std::unique_ptr<juce::XmlElement> headerToXml() const;
    bool saveTo (const juce::File& f);
    bool loadFrom (const juce::File& f, juce::String& error);
    juce::StringArray getMissingFiles() const;
    int  relinkMissingFiles (const juce::File& searchFolder);
    bool collectFiles (const juce::File& folder, juce::String& error);

    // ---- audio config ----
    void prepare (double sampleRate, int maxBlock);
    double getSampleRate() const { return sampleRate; }
    int    getMaxBlock() const   { return maxBlockSize; }

    /** Called (message thread) right before a plugin instance is destroyed. */
    std::function<void (juce::AudioPluginInstance*)> onPluginWillBeDeleted;

    PluginHost& pluginHost;
    AssetCache& assets;

    static juce::Colour colourForIndex (int i);

private:
    std::unique_ptr<Clip>  clipFromXml (const juce::XmlElement&);
    std::unique_ptr<Track> trackFromXml (const juce::XmlElement&);
    void applyTrackState (Track&, const juce::XmlElement&, bool includeClips);
    void loadSamplerAssets (Track&);
    void destroyTracks (std::vector<std::shared_ptr<Track>>&);
    std::unique_ptr<RenderSnapshot> buildSnapshot() const;

    juce::uint32 nextId = 1;
    juce::uint32 idTag = 0, taggedCounter = 0;
    double sampleRate = 44100.0;
    int maxBlockSize = 512;

    std::atomic<RenderSnapshot*> current { nullptr };
    std::array<std::atomic<const RenderSnapshot*>, 2> inUse {};
    std::vector<std::unique_ptr<RenderSnapshot>> retired;
    juce::CriticalSection publishLock;
};

std::unique_ptr<juce::XmlElement> synthParamsToXml (const SynthParams&);
void synthParamsFromXml (SynthParams&, const juce::XmlElement&);
