#include "Model.h"
#include "PluginHost.h"

//==============================================================================
std::unique_ptr<Clip> cloneClip (const Clip& src)
{
    auto c = std::make_unique<Clip>();
    c->type = src.type; c->name = src.name; c->colour = src.colour;
    c->start = src.start; c->length = src.length; c->muted = src.muted;
    c->file = src.file; c->asset = src.asset; c->playAsset = src.playAsset;
    c->sourceOffset = src.sourceOffset; c->gain = src.gain;
    c->fadeIn = src.fadeIn; c->fadeOut = src.fadeOut;
    c->stretch = src.stretch; c->pitch = src.pitch; c->reversed = src.reversed;
    c->followTempo = src.followTempo; c->originalBpm = src.originalBpm;
    c->notes = src.notes;
    c->cc = src.cc;
    return c;
}

//==============================================================================
// Parameter registry
//==============================================================================
float ParamDef::toNormalised (float v) const
{
    v = juce::jlimit (min, max, v);
    if (logScale) return (float) (std::log (v / min) / std::log (max / min));
    return (v - min) / (max - min);
}

float ParamDef::fromNormalised (float n) const
{
    n = juce::jlimit (0.0f, 1.0f, n);
    if (logScale) return min * std::pow (max / min, n);
    return min + n * (max - min);
}

#define P(field) [] (Track& t) -> std::atomic<float>& { return t.field; }

const std::vector<ParamDef>& builtinParams()
{
    static const std::vector<ParamDef> defs {
        { "vol", "Volume", 0.0f, 1.5f, false, P (volume) },
        { "pan", "Pan", -1.0f, 1.0f, false, P (pan) },
        { "synth.attack", "Synth Attack", 0.001f, 4.0f, true, P (synthParams.attack) },
        { "synth.decay", "Synth Decay", 0.005f, 4.0f, true, P (synthParams.decay) },
        { "synth.sustain", "Synth Sustain", 0.0f, 1.0f, false, P (synthParams.sustain) },
        { "synth.release", "Synth Release", 0.005f, 6.0f, true, P (synthParams.release) },
        { "synth.cutoff", "Synth Cutoff", 40.0f, 18000.0f, true, P (synthParams.cutoff) },
        { "synth.resonance", "Synth Resonance", 0.3f, 6.0f, false, P (synthParams.resonance) },
        { "synth.detune", "Synth Detune", 0.0f, 1.0f, false, P (synthParams.detune) },
        { "synth.level", "Synth Level", 0.0f, 1.0f, false, P (synthParams.level) },
        { "synth.fenvAmount", "Filter Env Amount", -4.0f, 4.0f, false, P (synthParams.fenvAmount) },
        { "synth.lfoRate", "LFO Rate", 0.05f, 20.0f, true, P (synthParams.lfoRate) },
        { "synth.lfoDepth", "LFO Depth", 0.0f, 1.0f, false, P (synthParams.lfoDepth) },
        { "synth.spread", "Unison Spread", 0.0f, 50.0f, false, P (synthParams.spread) },
        { "synth.glide", "Glide", 0.0f, 1.0f, false, P (synthParams.glide) },
        { "sampler.level", "Sampler Level", 0.0f, 1.0f, false, P (samplerParams.level) },
        { "sampler.tune", "Sampler Tune", -24.0f, 24.0f, false, P (samplerParams.tune) },
        { "drums.level", "Drums Level", 0.0f, 1.0f, false, P (drumParams.level) },
        { "fx.highPass", "Low Cut", 20.0f, 2000.0f, true, P (fxParams.highPass) },
        { "fx.lowPass", "High Cut", 200.0f, 20000.0f, true, P (fxParams.lowPass) },
        { "fx.eqLowGain", "EQ Low Gain", -18.0f, 18.0f, false, P (fxParams.eqLowGain) },
        { "fx.eqMid1Gain", "EQ Mid 1 Gain", -18.0f, 18.0f, false, P (fxParams.eqMid1Gain) },
        { "fx.eqMid1Freq", "EQ Mid 1 Freq", 80.0f, 8000.0f, true, P (fxParams.eqMid1Freq) },
        { "fx.eqMid2Gain", "EQ Mid 2 Gain", -18.0f, 18.0f, false, P (fxParams.eqMid2Gain) },
        { "fx.eqMid2Freq", "EQ Mid 2 Freq", 200.0f, 16000.0f, true, P (fxParams.eqMid2Freq) },
        { "fx.eqHighGain", "EQ High Gain", -18.0f, 18.0f, false, P (fxParams.eqHighGain) },
        { "fx.compThreshold", "Comp Threshold", -60.0f, 0.0f, false, P (fxParams.compThreshold) },
        { "fx.compRatio", "Comp Ratio", 1.0f, 20.0f, true, P (fxParams.compRatio) },
        { "fx.compMakeup", "Comp Makeup", 0.0f, 24.0f, false, P (fxParams.compMakeup) },
        { "fx.distDrive", "Drive", 0.0f, 40.0f, false, P (fxParams.distDrive) },
        { "fx.distTone", "Drive Tone", 500.0f, 20000.0f, true, P (fxParams.distTone) },
        { "fx.distMix", "Drive Mix", 0.0f, 1.0f, false, P (fxParams.distMix) },
        { "fx.chorusRate", "Chorus Rate", 0.05f, 10.0f, true, P (fxParams.chorusRate) },
        { "fx.chorusDepth", "Chorus Depth", 0.0f, 1.0f, false, P (fxParams.chorusDepth) },
        { "fx.chorusMix", "Chorus Mix", 0.0f, 1.0f, false, P (fxParams.chorusMix) },
        { "fx.delayMs", "Delay Time", 10.0f, 2000.0f, true, P (fxParams.delayMs) },
        { "fx.feedback", "Delay Feedback", 0.0f, 0.95f, false, P (fxParams.feedback) },
        { "fx.delayMix", "Delay Mix", 0.0f, 1.0f, false, P (fxParams.delayMix) },
        { "fx.roomSize", "Reverb Size", 0.0f, 1.0f, false, P (fxParams.roomSize) },
        { "fx.damping", "Reverb Damping", 0.0f, 1.0f, false, P (fxParams.damping) },
        { "fx.reverbMix", "Reverb Mix", 0.0f, 1.0f, false, P (fxParams.reverbMix) },
    };
    return defs;
}
#undef P

int findBuiltinParam (const juce::String& id)
{
    auto& defs = builtinParams();
    for (int i = 0; i < (int) defs.size(); ++i)
        if (id == defs[(size_t) i].id)
            return i;
    return -1;
}

//==============================================================================
// Automation
//==============================================================================
ParamTarget::ParamTarget (const juce::String& param)
{
    if (param.startsWith ("plug."))
    {
        auto parts = juce::StringArray::fromTokens (param, ".", "");
        if (parts.size() == 3)
        {
            kind = Kind::Plugin;
            uid = (juce::uint32) parts[1].getLargeIntValue();
            paramIndex = parts[2].getIntValue();
        }
    }
    else if (param.startsWith ("send."))
    {
        kind = Kind::Send;
        uid = (juce::uint32) param.fromFirstOccurrenceOf (".", false, false).getLargeIntValue();
    }
    else if ((defIndex = findBuiltinParam (param)) >= 0)
    {
        kind = Kind::Builtin;
    }
}

AutomationLane::AutomationLane (const juce::String& paramId) : ParamTarget (paramId), param (paramId) {}

float automationValueAt (const std::vector<AutoPoint>& points, double beat)
{
    if (points.empty()) return 0.0f;
    if (beat <= points.front().beat) return points.front().value;
    if (beat >= points.back().beat)  return points.back().value;

    auto it = std::upper_bound (points.begin(), points.end(), beat, [] (double b, const AutoPoint& p) { return b < p.beat; });
    const auto& p1 = *it;
    const auto& p0 = *(it - 1);
    const double span = p1.beat - p0.beat;
    double t = span > 1.0e-9 ? (beat - p0.beat) / span : 1.0;
    const float c = p0.curve;
    if (c > 0.001f)       t = std::pow (t, 1.0 + c * 3.0);
    else if (c < -0.001f) t = 1.0 - std::pow (1.0 - t, 1.0 - c * 3.0);
    return (float) (p0.value + (p1.value - p0.value) * t);
}

void AutomationLane::addPoint (double beat, float value, float curve)
{
    AutoPoint p { juce::jmax (0.0, beat), juce::jlimit (0.0f, 1.0f, value), curve };
    auto it = std::lower_bound (points.begin(), points.end(), p.beat, [] (const AutoPoint& a, double b) { return a.beat < b; });
    if (it != points.end() && std::abs (it->beat - p.beat) < 1.0e-6)
        *it = p;
    else
        points.insert (it, p);
}

void AutomationLane::removeRange (double from, double to)
{
    points.erase (std::remove_if (points.begin(), points.end(), [=] (const AutoPoint& p) { return p.beat >= from && p.beat <= to; }),
                  points.end());
}

//==============================================================================
// PluginSlot
//==============================================================================
struct PluginSlot::Listener final : public juce::AudioProcessorListener
{
    explicit Listener (PluginSlot& s) : slot (s) {}
    void audioProcessorParameterChanged (juce::AudioProcessor*, int index, float value) override { ++slot.stateVersion; slot.push ({ index, value, 0 }); }
    void audioProcessorChanged (juce::AudioProcessor*, const ChangeDetails&) override { ++slot.stateVersion; }
    void audioProcessorParameterChangeGestureBegin (juce::AudioProcessor*, int index) override { slot.push ({ index, 0.0f, 1 }); }
    void audioProcessorParameterChangeGestureEnd (juce::AudioProcessor*, int index) override   { slot.push ({ index, 0.0f, 2 }); }
    PluginSlot& slot;
};

PluginSlot::PluginSlot() = default;

PluginSlot::~PluginSlot()
{
    if (instance != nullptr && listener != nullptr)
        instance->removeListener (listener.get());
}

void PluginSlot::attachListener()
{
    if (instance == nullptr || listener != nullptr) return;
    listener = std::make_unique<Listener> (*this);
    instance->addListener (listener.get());
}

void PluginSlot::push (Change c)
{
    const juce::SpinLock::ScopedLockType sl (fifoLock);
    int s1, n1, s2, n2;
    fifo.prepareToWrite (1, s1, n1, s2, n2);
    if (n1 + n2 == 0) return;
    changes[(size_t) (n1 > 0 ? s1 : s2)] = c;
    fifo.finishedWrite (1);
}

int PluginSlot::popChanges (Change* dest, int max)
{
    int s1, n1, s2, n2;
    fifo.prepareToRead (juce::jmin (max, fifo.getNumReady()), s1, n1, s2, n2);
    for (int i = 0; i < n1; ++i) dest[i] = changes[(size_t) (s1 + i)];
    for (int i = 0; i < n2; ++i) dest[n1 + i] = changes[(size_t) (s2 + i)];
    fifo.finishedRead (n1 + n2);
    return n1 + n2;
}

const juce::MemoryBlock& PluginSlot::getState()
{
    // plugins whose editor is open may change state without telling us, so always re-read those
    if (instance != nullptr && (editorOpen || cachedVersion != stateVersion.load()))
    {
        cachedState.reset();
        instance->getStateInformation (cachedState);
        cachedVersion = stateVersion.load();
    }
    return cachedState;
}

Send::Send()
{
    delay.prepare (32768, 8192);
    out.setSize (2, 8192);
}

void PluginSlot::switchAB()
{
    if (instance == nullptr) return;
    instance->getStateInformation (abState[abIndex]);
    abIndex = 1 - abIndex;
    ++stateVersion;
    if (abState[abIndex].getSize() > 0)
        instance->setStateInformation (abState[abIndex].getData(), (int) abState[abIndex].getSize());
}

//==============================================================================
// Track
//==============================================================================
Track::Track (Type t, juce::uint32 trackId) : id (trackId), type (t) {}
Track::~Track() = default;

int Track::requiredChannels() const
{
    int n = 2;
    for (auto& p : plugins)
        if (p->instance != nullptr)
            n = juce::jmax (n, p->instance->getTotalNumInputChannels(), p->instance->getTotalNumOutputChannels());
    return n;
}

void Track::prepare (double sampleRate, int maxBlock)
{
    // buffers are allocated once at their maximum size so the audio thread never sees a reallocation
    buffer.setSize (juce::jmax (maxChannels, requiredChannels()), maxBlock, false, true, false);
    tap.setSize (2, maxBlock, false, true, false);
    scratch.setSize (2, maxBlock * 5 + 16, false, true, false);
    midi.ensureSize (8192);
    outDelay.prepare (32768, maxBlock);
    synth.prepare (sampleRate);
    sampler.prepare (sampleRate);
    drums.prepare (sampleRate);
    fx.prepare (sampleRate, maxBlock);
    midiFx.reset();
    mpeConfigSent = false;
    for (auto& p : plugins)
        if (p->instance != nullptr)
        {
            p->instance->releaseResources();
            p->instance->prepareToPlay (sampleRate, maxBlock);
        }
}

Clip* Track::findClip (juce::uint32 clipId) const
{
    for (auto& c : clips)
        if (c->id == clipId)
            return c.get();
    return nullptr;
}

AutomationLane* Track::findLane (const juce::String& param) const
{
    for (auto& l : automation)
        if (l->param == param)
            return l.get();
    return nullptr;
}

Send* Track::findSend (juce::uint32 bus) const
{
    for (auto& s : sends)
        if (s->bus == bus)
            return s.get();
    return nullptr;
}

PluginSlot* Track::findPlugin (juce::uint32 uid) const
{
    for (auto& p : plugins)
        if (p->uid == uid)
            return p.get();
    return nullptr;
}

//==============================================================================
// Project
//==============================================================================
Project::Project (PluginHost& ph, AssetCache& ac) : pluginHost (ph), assets (ac) {}

Project::~Project()
{
    clear();
    retired.clear();
    delete current.exchange (nullptr);
}

juce::Colour Project::colourForIndex (int i)
{
    static const juce::uint32 palette[] = { 0xff4fa3e0, 0xffe0844f, 0xff6fcf7f, 0xffd96bb5,
                                            0xffe0c94f, 0xff8f7ae6, 0xff4fd1c5, 0xffe05c5c };
    return juce::Colour (palette[(size_t) i % std::size (palette)]);
}

//==============================================================================
// Tempo map
//==============================================================================
namespace TempoImpl
{
    static double bpmAt (double base, const std::vector<TempoPoint>& tcs, double beat)
    {
        double b = base;
        for (auto& tc : tcs) { if (tc.beat > beat) break; b = tc.bpm; }
        return b;
    }

    static double beatToSeconds (double base, const std::vector<TempoPoint>& tcs, double beat)
    {
        double secs = 0, prev = 0, cur = base;
        for (auto& tc : tcs)
        {
            if (tc.beat >= beat) break;
            secs += (tc.beat - prev) * 60.0 / cur;
            prev = tc.beat;
            cur = tc.bpm;
        }
        return secs + (beat - prev) * 60.0 / cur;
    }

    static double secondsToBeat (double base, const std::vector<TempoPoint>& tcs, double seconds)
    {
        double secs = 0, prev = 0, cur = base;
        for (auto& tc : tcs)
        {
            const double segSecs = (tc.beat - prev) * 60.0 / cur;
            if (secs + segSecs > seconds) break;
            secs += segSecs;
            prev = tc.beat;
            cur = tc.bpm;
        }
        return prev + (seconds - secs) * cur / 60.0;
    }

    static double nextChange (const std::vector<TempoPoint>& tcs, double beat)
    {
        for (auto& tc : tcs) if (tc.beat > beat + 1.0e-9) return tc.beat;
        return std::numeric_limits<double>::infinity();
    }

    static BarInfo barAt (int num, int den, const std::vector<SigPoint>& scs, double beat)
    {
        int barIdx = 0;
        double segStart = 0;
        for (auto& sc : scs)
        {
            const double barLen = num * 4.0 / den;
            const double scBeat = segStart + (sc.bar - barIdx) * barLen;
            if (scBeat > beat + 1.0e-9) break;
            segStart = scBeat;
            barIdx = sc.bar;
            num = sc.num;
            den = sc.den;
        }
        BarInfo info;
        info.num = num;
        info.den = den;
        info.length = num * 4.0 / den;
        const auto k = (int) std::floor ((beat - segStart) / info.length + 1.0e-9);
        info.bar = barIdx + k;
        info.start = segStart + k * info.length;
        return info;
    }

    static double barStart (int num, int den, const std::vector<SigPoint>& scs, int bar)
    {
        int barIdx = 0;
        double segStart = 0;
        for (auto& sc : scs)
        {
            if (sc.bar > bar) break;
            segStart += (sc.bar - barIdx) * num * 4.0 / den;
            barIdx = sc.bar;
            num = sc.num;
            den = sc.den;
        }
        return segStart + (bar - barIdx) * num * 4.0 / den;
    }
}

double  TempoData::bpmAt (double beat) const                { return TempoImpl::bpmAt (bpm, tempoChanges, beat); }
double  TempoData::beatToSeconds (double beat) const        { return TempoImpl::beatToSeconds (bpm, tempoChanges, beat); }
double  TempoData::secondsToBeat (double secs) const        { return TempoImpl::secondsToBeat (bpm, tempoChanges, secs); }
double  TempoData::nextTempoChangeAfter (double beat) const { return TempoImpl::nextChange (tempoChanges, beat); }
BarInfo TempoData::barAt (double beat) const                { return TempoImpl::barAt (sigNum, sigDen, sigChanges, beat); }
double  TempoData::barStart (int bar) const                 { return TempoImpl::barStart (sigNum, sigDen, sigChanges, bar); }

TempoData Project::getTempo() const
{
    TempoData t;
    t.bpm = bpm.load();
    t.sigNum = sigNum.load();
    t.sigDen = sigDen.load();
    t.tempoChanges = tempoChanges;
    t.sigChanges = sigChanges;
    return t;
}

double  Project::bpmAt (double beat) const                { return TempoImpl::bpmAt (bpm.load(), tempoChanges, beat); }
double  Project::beatToSeconds (double beat) const        { return TempoImpl::beatToSeconds (bpm.load(), tempoChanges, beat); }
double  Project::secondsToBeat (double secs) const        { return TempoImpl::secondsToBeat (bpm.load(), tempoChanges, secs); }
double  Project::nextTempoChangeAfter (double beat) const { return TempoImpl::nextChange (tempoChanges, beat); }
BarInfo Project::barAt (double beat) const                { return TempoImpl::barAt (sigNum.load(), sigDen.load(), sigChanges, beat); }
double  Project::barStart (int bar) const                 { return TempoImpl::barStart (sigNum.load(), sigDen.load(), sigChanges, bar); }

void Project::forEachBar (double fromBeat, double toBeat, const std::function<void (const BarInfo&)>& fn) const
{
    auto info = barAt (fromBeat);
    for (int guard = 0; info.start <= toBeat && guard < 100000; ++guard)
    {
        fn (info);
        info = barAt (barStart (info.bar + 1) + 1.0e-7);
    }
}

juce::String Project::formatPosition (double beat) const
{
    const auto info = barAt (beat);
    const double beatLen = 4.0 / info.den;
    const double rel = beat - info.start;
    const int beatInBar = juce::jlimit (0, info.num - 1, (int) std::floor (rel / beatLen + 1.0e-9));
    const int tick = juce::jlimit (0, 959, (int) ((rel - beatInBar * beatLen) / beatLen * 960.0));
    return juce::String::formatted ("%03d.%d.%03d", info.bar + 1, beatInBar + 1, tick);
}

void Project::setTempoChange (double beat, double newBpm)
{
    newBpm = juce::jlimit (20.0, 400.0, newBpm);
    const juce::ScopedLock sl (lock);
    if (beat <= 1.0e-6) { bpm = newBpm; return; }
    for (auto& tc : tempoChanges)
        if (std::abs (tc.beat - beat) < 1.0e-6) { tc.bpm = newBpm; return; }
    tempoChanges.push_back ({ beat, newBpm });
    std::sort (tempoChanges.begin(), tempoChanges.end(), [] (auto& a, auto& b) { return a.beat < b.beat; });
}

void Project::removeTempoChange (double beat)
{
    const juce::ScopedLock sl (lock);
    tempoChanges.erase (std::remove_if (tempoChanges.begin(), tempoChanges.end(),
                                        [beat] (auto& tc) { return std::abs (tc.beat - beat) < 1.0e-6; }), tempoChanges.end());
}

void Project::setSignatureChange (int bar, int num, int den)
{
    num = juce::jlimit (1, 32, num);
    den = (den == 2 || den == 4 || den == 8 || den == 16) ? den : 4;
    const juce::ScopedLock sl (lock);
    if (bar <= 0) { sigNum = num; sigDen = den; return; }
    for (auto& sc : sigChanges)
        if (sc.bar == bar) { sc.num = num; sc.den = den; return; }
    sigChanges.push_back ({ bar, num, den });
    std::sort (sigChanges.begin(), sigChanges.end(), [] (auto& a, auto& b) { return a.bar < b.bar; });
}

void Project::removeSignatureChange (int bar)
{
    const juce::ScopedLock sl (lock);
    sigChanges.erase (std::remove_if (sigChanges.begin(), sigChanges.end(), [bar] (auto& sc) { return sc.bar == bar; }), sigChanges.end());
}

void Project::tempoChanged()
{
    for (auto& t : tracks)
        for (auto& c : t->clips)
            if (c->type == Clip::Type::Audio && c->followTempo)
                updateClipAsset (*c);
    changed();
}

//==============================================================================
// Queries
//==============================================================================
Track* Project::findTrack (juce::uint32 id) const
{
    for (auto& t : tracks)
        if (t->id == id)
            return t.get();
    return nullptr;
}

Clip* Project::findClip (juce::uint32 clipId, Track** owner) const
{
    for (auto& t : tracks)
    {
        Clip* found = t->findClip (clipId);
        if (found == nullptr)
            for (auto& s : t->slots)
                if (s != nullptr && s->id == clipId) { found = s.get(); break; }
        if (found != nullptr)
        {
            if (owner != nullptr) *owner = t.get();
            return found;
        }
    }
    return nullptr;
}

int Project::indexOfTrack (juce::uint32 id) const
{
    for (size_t i = 0; i < tracks.size(); ++i)
        if (tracks[i]->id == id)
            return (int) i;
    return -1;
}

double Project::getEndBeat() const
{
    double end = 0;
    for (auto& t : tracks)
    {
        for (auto& c : t->clips)
            end = juce::jmax (end, c->end());
        if (t->frozen && t->freezeAsset != nullptr)
            end = juce::jmax (end, secondsToBeat (t->freezeAsset->getLengthSeconds()));
    }
    return end;
}

std::vector<Track*> Project::getBuses() const
{
    std::vector<Track*> result;
    for (auto& t : tracks)
        if (t->isBus())
            result.push_back (t.get());
    return result;
}

bool Project::isTrackVisible (const Track& t) const
{
    auto out = t.output.load();
    for (int guard = 0; out != 0 && guard < 64; ++guard)
    {
        auto* bus = findTrack (out);
        if (bus == nullptr) return true;
        if (bus->collapsed) return false;
        out = bus->output.load();
    }
    return true;
}

void Project::prepare (double sr, int block)
{
    sampleRate = sr;
    maxBlockSize = block;
    {
        const juce::ScopedLock sl (lock);
        for (auto& t : tracks)
            t->prepare (sr, block);
    }
    rebuildGraph();
}

//==============================================================================
// Edits
//==============================================================================
Track* Project::addTrack (Track::Type type, juce::String name)
{
    auto t = std::make_shared<Track> (type, newId());
    const int index = (int) tracks.size();
    if (name.isEmpty())
        name = (type == Track::Type::Midi ? "MIDI " : type == Track::Type::Bus ? "Bus " : "Audio ") + juce::String (index + 1);
    t->name = name;
    t->colour = type == Track::Type::Bus ? juce::Colour (0xff8a919c) : colourForIndex (index);
    t->slots.resize ((size_t) numScenes);
    t->prepare (sampleRate, maxBlockSize);

    auto* raw = t.get();
    {
        const juce::ScopedLock sl (lock);
        tracks.push_back (std::move (t));
    }
    rebuildGraph();
    changed();
    return raw;
}

void Project::destroyTracks (std::vector<std::shared_ptr<Track>>& doomed)
{
    for (auto& t : doomed)
        for (auto& p : t->plugins)
            if (p->instance != nullptr && onPluginWillBeDeleted)
                onPluginWillBeDeleted (p->instance.get());
    doomed.clear();   // tracks still referenced by a live snapshot are freed when it retires
}

void Project::deleteTrack (juce::uint32 id)
{
    std::vector<std::shared_ptr<Track>> doomed;
    {
        const juce::ScopedLock sl (lock);
        for (auto it = tracks.begin(); it != tracks.end(); ++it)
            if ((*it)->id == id)
            {
                doomed.push_back (std::move (*it));
                tracks.erase (it);
                break;
            }
        for (auto& t : tracks)
        {
            if (t->output.load() == id) t->output = 0;
            t->sends.erase (std::remove_if (t->sends.begin(), t->sends.end(), [id] (auto& s) { return s->bus == id; }), t->sends.end());
            for (auto& p : t->plugins) if (p->sidechainTrack.load() == id) p->sidechainTrack = 0;
            if (t->fxParams.compSidechain.load() == id) t->fxParams.compSidechain = 0;
        }
        midiMappings.erase (std::remove_if (midiMappings.begin(), midiMappings.end(), [id] (auto& m) { return m.track == id; }), midiMappings.end());
    }
    rebuildGraph();
    destroyTracks (doomed);
    changed();
}

void Project::moveTrack (juce::uint32 id, int newIndex)
{
    const int old = indexOfTrack (id);
    if (old < 0) return;
    newIndex = juce::jlimit (0, (int) tracks.size() - 1, newIndex);
    if (old == newIndex) return;
    {
        const juce::ScopedLock sl (lock);
        auto t = std::move (tracks[(size_t) old]);
        tracks.erase (tracks.begin() + old);
        tracks.insert (tracks.begin() + newIndex, std::move (t));
    }
    rebuildGraph();
    changed();
}

Clip* Project::addClip (Track& t, std::unique_ptr<Clip> c)
{
    if (c->id == 0) c->id = newId();
    if (c->colour.isTransparent()) c->colour = t.colour;
    if (c->type == Clip::Type::Audio && c->playAsset == nullptr)
        updateClipAsset (*c);
    auto* raw = c.get();
    {
        const juce::ScopedLock sl (lock);
        t.clips.push_back (std::move (c));
    }
    changed();
    return raw;
}

Clip* Project::addMidiClip (Track& t, double start, double length)
{
    auto c = std::make_unique<Clip>();
    c->type = Clip::Type::Midi;
    c->name = t.name;
    c->start = start;
    c->length = length;
    return addClip (t, std::move (c));
}

Clip* Project::addAudioClip (Track& t, const juce::File& f, double start, juce::String* error)
{
    auto asset = assets.load (f, error);
    if (asset == nullptr)
        return nullptr;

    auto c = std::make_unique<Clip>();
    c->type = Clip::Type::Audio;
    c->name = f.getFileNameWithoutExtension();
    c->file = f;
    c->asset = asset;
    c->playAsset = asset;
    c->start = start;
    c->originalBpm = bpmAt (start);
    c->length = secondsToBeat (beatToSeconds (start) + asset->getLengthSeconds()) - start;
    return addClip (t, std::move (c));
}

void Project::deleteClip (juce::uint32 clipId)
{
    std::unique_ptr<Clip> doomed;
    {
        const juce::ScopedLock sl (lock);
        for (auto& t : tracks)
            for (auto it = t->clips.begin(); it != t->clips.end(); ++it)
                if ((*it)->id == clipId)
                {
                    doomed = std::move (*it);
                    t->clips.erase (it);
                    goto done;
                }
    }
done:
    changed();
}

Clip* Project::duplicateClip (juce::uint32 clipId)
{
    Track* owner = nullptr;
    auto* src = findClip (clipId, &owner);
    if (src == nullptr) return nullptr;
    auto c = cloneClip (*src);
    c->start = src->end();
    return addClip (*owner, std::move (c));
}

bool Project::splitClip (juce::uint32 clipId, double at)
{
    Track* owner = nullptr;
    auto* src = findClip (clipId, &owner);
    if (src == nullptr || at <= src->start + 1.0e-6 || at >= src->end() - 1.0e-6)
        return false;

    auto right = cloneClip (*src);
    const double cut = at - src->start;
    right->start = at;
    right->length = src->length - cut;
    right->fadeIn = 0;

    if (src->type == Clip::Type::Audio)
    {
        right->sourceOffset = src->sourceOffset + (beatToSeconds (at) - beatToSeconds (src->start)) / juce::jmax (0.01, src->stretch);
    }
    else
    {
        right->notes.clear();
        for (auto& n : src->notes)
            if (n.start >= cut)
            {
                auto m = n; m.start -= cut;
                right->notes.push_back (m);
            }
        right->cc.clear();
        for (auto& e : src->cc)
            if (e.beat >= cut)
            {
                auto m = e; m.beat -= cut;
                right->cc.push_back (m);
            }
    }

    {
        const juce::ScopedLock sl (lock);
        src->length = cut;
        src->fadeOut = 0;
        if (src->type == Clip::Type::Midi)
        {
            src->notes.erase (std::remove_if (src->notes.begin(), src->notes.end(), [cut] (const Note& n) { return n.start >= cut; }), src->notes.end());
            src->cc.erase (std::remove_if (src->cc.begin(), src->cc.end(), [cut] (const CCPoint& e) { return e.beat >= cut; }), src->cc.end());
        }
    }
    addClip (*owner, std::move (right));
    return true;
}

void Project::moveClipToTrack (juce::uint32 clipId, Track& dest)
{
    const juce::ScopedLock sl (lock);
    for (auto& t : tracks)
        for (auto it = t->clips.begin(); it != t->clips.end(); ++it)
            if ((*it)->id == clipId)
            {
                if (t.get() == &dest) return;
                auto c = std::move (*it);
                t->clips.erase (it);
                dest.clips.push_back (std::move (c));
                return;
            }
}

bool Project::addPlugin (Track& t, const juce::PluginDescription& d, juce::String& error, bool sandboxed)
{
    auto instance = pluginHost.createInstance (d, sampleRate, maxBlockSize, error, sandboxed);
    if (instance == nullptr)
        return false;

    auto slot = std::make_shared<PluginSlot>();
    slot->uid = newId();
    slot->description = d;
    slot->instance = std::move (instance);
    slot->sandboxed = sandboxed;
    slot->attachListener();
    {
        const juce::ScopedLock sl (lock);
        t.plugins.push_back (std::move (slot));
    }
    rebuildGraph();
    changed();
    return true;
}

void Project::removePlugin (Track& t, int index)
{
    if (! juce::isPositiveAndBelow (index, (int) t.plugins.size()))
        return;

    std::shared_ptr<PluginSlot> doomed;
    {
        const juce::ScopedLock sl (lock);
        doomed = std::move (t.plugins[(size_t) index]);
        t.plugins.erase (t.plugins.begin() + index);
    }
    if (doomed->instance != nullptr && onPluginWillBeDeleted)
        onPluginWillBeDeleted (doomed->instance.get());
    rebuildGraph();
    changed();
    doomed.reset();
    collectGarbage();
}

void Project::clear()
{
    std::vector<std::shared_ptr<Track>> doomed;
    {
        const juce::ScopedLock sl (lock);
        renderOrder.clear();
        doomed.swap (tracks);
        tempoChanges.clear();
        sigChanges.clear();
        markers.clear();
        midiMappings.clear();
    }
    bpm = 120.0;
    sigNum = 4;
    sigDen = 4;
    masterVolume = 0.9f;
    master.limiterOn = true;
    master.ceilingDb = -0.3f;
    loopEnabled = false;
    loopStart = 0.0;
    loopEnd = 16.0;
    numScenes = 8;
    videoFile = juce::File();
    videoOffset = 0;
    file = juce::File();
    nextId = 1;
    publish();
    destroyTracks (doomed);
    collectGarbage();
    sendChangeMessage();
}

//==============================================================================
// Session slots
//==============================================================================
void Project::setIdTag (juce::uint32 tag)
{
    idTag = tag & 0x7F;
    taggedCounter = 0;
    if (idTag == 0) return;
    auto see = [this] (juce::uint32 id) { if ((id >> 24) == idTag) taggedCounter = juce::jmax (taggedCounter, id & 0xFFFFFF); };
    for (auto& t : tracks)
    {
        see (t->id);
        for (auto& c : t->clips) see (c->id);
        for (auto& c : t->slots) if (c != nullptr) see (c->id);
        for (auto& p : t->plugins) see (p->uid);
    }
    for (auto& m : markers) see (m.id);
}

Clip* Project::setSlotClip (Track& t, int slot, std::unique_ptr<Clip> c)
{
    if (slot < 0) return nullptr;
    if (c->id == 0) c->id = newId();
    if (c->colour.isTransparent()) c->colour = t.colour;
    if (c->type == Clip::Type::Audio && c->playAsset == nullptr) updateClipAsset (*c);
    c->start = 0;
    auto* raw = c.get();
    std::unique_ptr<Clip> old;
    {
        const juce::ScopedLock sl (lock);
        if ((int) t.slots.size() <= slot) t.slots.resize ((size_t) slot + 1);
        old = std::move (t.slots[(size_t) slot]);
        t.slots[(size_t) slot] = std::move (c);
    }
    changed();
    return raw;
}

void Project::clearSlot (Track& t, int slot)
{
    if (! juce::isPositiveAndBelow (slot, (int) t.slots.size())) return;
    std::unique_ptr<Clip> old;
    {
        const juce::ScopedLock sl (lock);
        old = std::move (t.slots[(size_t) slot]);
    }
    if (t.sessionPlaying.load() == slot) t.sessionQueued = -1;
    changed();
}

void Project::setNumScenes (int n)
{
    numScenes = juce::jlimit (1, 64, n);
    {
        const juce::ScopedLock sl (lock);
        for (auto& t : tracks)
            if ((int) t->slots.size() < numScenes) t->slots.resize ((size_t) numScenes);
    }
    changed();
}

//==============================================================================
// Routing
//==============================================================================
bool Project::wouldCreateCycle (juce::uint32 from, juce::uint32 toBus) const
{
    if (from == toBus) return true;
    // is `from` reachable from `toBus`? (i.e. does toBus feed into from)
    std::vector<juce::uint32> stack { toBus };
    std::set<juce::uint32> seen;
    while (! stack.empty())
    {
        auto id = stack.back(); stack.pop_back();
        if (id == from) return true;
        if (! seen.insert (id).second) continue;
        if (auto* t = findTrack (id))
        {
            if (t->output.load() != 0) stack.push_back (t->output.load());
            for (auto& s : t->sends) stack.push_back (s->bus);
        }
    }
    return false;
}

bool Project::setOutput (Track& t, juce::uint32 bus)
{
    if (bus != 0)
    {
        auto* b = findTrack (bus);
        if (b == nullptr || ! b->isBus() || wouldCreateCycle (t.id, bus))
            return false;
    }
    t.output = bus;
    rebuildGraph();
    changed();
    return true;
}

bool Project::addSend (Track& t, juce::uint32 bus)
{
    auto* b = findTrack (bus);
    if (b == nullptr || ! b->isBus() || t.findSend (bus) != nullptr || wouldCreateCycle (t.id, bus))
        return false;
    auto s = std::make_shared<Send>();
    s->bus = bus;
    {
        const juce::ScopedLock sl (lock);
        t.sends.push_back (std::move (s));
    }
    rebuildGraph();
    changed();
    return true;
}

void Project::removeSend (Track& t, juce::uint32 bus)
{
    std::vector<std::shared_ptr<Send>> doomed;
    {
        const juce::ScopedLock sl (lock);
        for (auto it = t.sends.begin(); it != t.sends.end();)
        {
            if ((*it)->bus == bus) { doomed.push_back (std::move (*it)); it = t.sends.erase (it); }
            else ++it;
        }
    }
    rebuildGraph();
    changed();
}

static int pluginLatency (const Track& t)
{
    if (t.frozen) return 0;
    int l = 0;
    for (auto& p : t.plugins)
        if (p->instance != nullptr && ! p->bypassed.load())
            l += p->instance->getLatencySamples();
    return l;
}

bool Project::latenciesChanged() const
{
    for (auto& t : tracks)
        if (pluginLatency (*t) != t->ownLatency)
            return true;
    return false;
}

void Project::rebuildGraph()
{
    const juce::ScopedLock sl (lock);

    // ---- topological order (Kahn) ----
    std::map<juce::uint32, Track*> byId;
    for (auto& t : tracks) byId[t->id] = t.get();

    std::map<juce::uint32, std::vector<juce::uint32>> edges;   // src -> dsts
    std::map<juce::uint32, int> indegree;
    for (auto& t : tracks) indegree[t->id] = 0;
    auto addEdge = [&] (juce::uint32 src, juce::uint32 dst)
    {
        if (src == dst || byId.count (src) == 0 || byId.count (dst) == 0) return;
        edges[src].push_back (dst);
        ++indegree[dst];
    };

    for (auto& t : tracks)
    {
        t->needsTap = false;
        if (t->output.load() != 0) addEdge (t->id, t->output.load());
        for (auto& s : t->sends) addEdge (t->id, s->bus);
    }
    for (auto& t : tracks)
    {
        for (auto& p : t->plugins)
            if (auto sc = p->sidechainTrack.load(); sc != 0 && byId.count (sc))
            {
                addEdge (sc, t->id);
                byId[sc]->needsTap = true;
            }
        if (auto sc = t->fxParams.compSidechain.load(); sc != 0 && byId.count (sc))
        {
            addEdge (sc, t->id);
            byId[sc]->needsTap = true;
        }
    }

    std::vector<Track*> order;
    std::vector<juce::uint32> ready;
    for (auto& t : tracks) if (indegree[t->id] == 0) ready.push_back (t->id);
    std::set<juce::uint32> placed;
    while (! ready.empty())
    {
        const auto id = ready.front();
        ready.erase (ready.begin());
        order.push_back (byId[id]);
        placed.insert (id);
        for (auto dst : edges[id])
            if (--indegree[dst] == 0) ready.push_back (dst);
    }
    for (auto& t : tracks) if (placed.count (t->id) == 0) order.push_back (t.get());   // cycles (shouldn't happen)
    renderOrder = order;

    // ---- latency compensation ----
    std::map<juce::uint32, int> inLatency, outLatency;
    for (auto* t : order)
    {
        t->ownLatency = pluginLatency (*t);
        int in = 0;
        if (t->isBus())
            for (auto& src : tracks)
            {
                const bool feeds = src->output.load() == t->id || src->findSend (t->id) != nullptr;
                if (feeds && outLatency.count (src->id)) in = juce::jmax (in, outLatency[src->id]);
            }
        inLatency[t->id] = in;
        outLatency[t->id] = in + t->ownLatency;
    }

    int masterIn = 0;
    for (auto& t : tracks)
        if (t->output.load() == 0 || byId.count (t->output.load()) == 0)
            masterIn = juce::jmax (masterIn, outLatency[t->id]);
    masterLatency = masterIn;

    for (auto& t : tracks)
    {
        const auto dst = t->output.load();
        const int target = (dst == 0 || byId.count (dst) == 0) ? masterIn : inLatency[dst];
        t->outDelay.setDelay (target - outLatency[t->id], maxBlockSize);
        for (auto& s : t->sends)
            s->delay.setDelay (byId.count (s->bus) ? inLatency[s->bus] - outLatency[t->id] : 0, maxBlockSize);
    }
    publish();
}

//==============================================================================
// Automation / parameter access
//==============================================================================
AutomationLane& Project::getOrCreateLane (Track& t, const juce::String& param)
{
    if (auto* l = t.findLane (param))
        return *l;
    auto lane = std::make_shared<AutomationLane> (param);
    auto* raw = lane.get();
    {
        const juce::ScopedLock sl (lock);
        t.automation.push_back (std::move (lane));
    }
    publish();
    return *raw;
}

void Project::removeLane (Track& t, const juce::String& param)
{
    {
        const juce::ScopedLock sl (lock);
        for (auto it = t.automation.begin(); it != t.automation.end(); ++it)
            if ((*it)->param == param) { t.automation.erase (it); break; }
    }
    changed();
}

bool Project::getParam (Track& t, const juce::String& param, float& normalised)
{
    ParamTarget target (param);
    switch (target.kind)
    {
        case ParamTarget::Kind::Builtin:
        {
            auto& def = builtinParams()[(size_t) target.defIndex];
            normalised = def.toNormalised (def.get (t).load());
            return true;
        }
        case ParamTarget::Kind::Send:
            if (auto* s = t.findSend (target.uid)) { normalised = s->level.load(); return true; }
            return false;
        case ParamTarget::Kind::Plugin:
            if (auto* p = t.findPlugin (target.uid); p != nullptr && p->instance != nullptr)
            {
                auto& params = p->instance->getParameters();
                if (juce::isPositiveAndBelow (target.paramIndex, params.size()))
                {
                    normalised = params[target.paramIndex]->getValue();
                    return true;
                }
            }
            return false;
        case ParamTarget::Kind::Invalid:
        default: return false;
    }
}

void Project::setParam (const RenderTrack& rt, const ParamTarget& target, float n)
{
    auto& t = *rt.track;
    switch (target.kind)
    {
        case ParamTarget::Kind::Builtin:
        {
            auto& def = builtinParams()[(size_t) target.defIndex];
            def.get (t) = def.fromNormalised (n);
            break;
        }
        case ParamTarget::Kind::Send:
            for (auto& s : rt.sends) if (s->bus == target.uid) s->level = juce::jlimit (0.0f, 1.0f, n);
            break;
        case ParamTarget::Kind::Plugin:
            for (auto& p : rt.plugins)
                if (p->uid == target.uid && p->instance != nullptr)
                {
                    auto& params = p->instance->getParameters();
                    if (juce::isPositiveAndBelow (target.paramIndex, params.size()))
                        params[target.paramIndex]->setValue (juce::jlimit (0.0f, 1.0f, n));
                }
            break;
        case ParamTarget::Kind::Invalid:
        default: break;
    }
}

void Project::setParam (Track& t, const juce::String& param, float n)
{
    ParamTarget target (param);
    switch (target.kind)
    {
        case ParamTarget::Kind::Builtin:
        {
            auto& def = builtinParams()[(size_t) target.defIndex];
            def.get (t) = def.fromNormalised (n);
            break;
        }
        case ParamTarget::Kind::Send:
            if (auto* s = t.findSend (target.uid)) s->level = juce::jlimit (0.0f, 1.0f, n);
            break;
        case ParamTarget::Kind::Plugin:
            if (auto* p = t.findPlugin (target.uid); p != nullptr && p->instance != nullptr)
            {
                auto& params = p->instance->getParameters();
                if (juce::isPositiveAndBelow (target.paramIndex, params.size()))
                    params[target.paramIndex]->setValueNotifyingHost (juce::jlimit (0.0f, 1.0f, n));
            }
            break;
        case ParamTarget::Kind::Invalid:
        default: break;
    }
}

juce::String Project::paramName (const Track& t, const juce::String& param) const
{
    ParamTarget target (param);
    switch (target.kind)
    {
        case ParamTarget::Kind::Builtin: return builtinParams()[(size_t) target.defIndex].name;
        case ParamTarget::Kind::Send:
            if (auto* b = findTrack (target.uid)) return "Send > " + b->name;
            return "Send";
        case ParamTarget::Kind::Plugin:
            if (auto* p = t.findPlugin (target.uid); p != nullptr && p->instance != nullptr)
            {
                auto& params = p->instance->getParameters();
                if (juce::isPositiveAndBelow (target.paramIndex, params.size()))
                    return p->instance->getName() + ": " + params[target.paramIndex]->getName (40);
            }
            return "Plugin parameter";
        case ParamTarget::Kind::Invalid:
        default: return param;
    }
}

juce::StringArray Project::automatableParams (const Track& t)
{
    juce::StringArray ids;
    for (auto& d : builtinParams())
    {
        const juce::String id (d.id);
        if (t.isBus() && (id.startsWith ("synth.") || id.startsWith ("sampler.") || id.startsWith ("drums."))) continue;
        if (t.type == Track::Type::Audio && (id.startsWith ("synth.") || id.startsWith ("sampler.") || id.startsWith ("drums."))) continue;
        ids.add (id);
    }
    for (auto& s : t.sends) ids.add ("send." + juce::String (s->bus));
    for (auto& p : t.plugins)
        if (p->instance != nullptr)
        {
            const int n = juce::jmin (p->instance->getParameters().size(), 256);
            for (int i = 0; i < n; ++i)
                ids.add ("plug." + juce::String (p->uid) + "." + juce::String (i));
        }
    return ids;
}

//==============================================================================
// Clip helpers
//==============================================================================
void Project::updateClipAsset (Clip& c)
{
    if (c.type != Clip::Type::Audio) return;
    if (c.followTempo)
        c.stretch = juce::jlimit (0.25, 4.0, c.originalBpm / bpmAt (c.start));
    auto derived = assets.derive (c.asset, c.stretch, c.pitch, c.reversed);
    const juce::ScopedLock sl (lock);
    c.playAsset = derived;
}

double Project::clipSourceSecondsAt (const Clip& c, double beat) const
{
    return c.sourceOffset * c.stretch + (beatToSeconds (beat) - beatToSeconds (c.start));
}

double Project::clipMaxLength (const Clip& c) const
{
    if (c.type != Clip::Type::Audio || c.playAsset == nullptr) return 1.0e9;
    const double remaining = c.playAsset->getLengthSeconds() - c.sourceOffset * c.stretch;
    return juce::jmax (0.01, secondsToBeat (beatToSeconds (c.start) + remaining) - c.start);
}

std::vector<Clip*> Project::clipsInRange (double from, double to) const
{
    std::vector<Clip*> result;
    for (auto& t : tracks)
        for (auto& c : t->clips)
            if (c->end() > from && c->start < to)
                result.push_back (c.get());
    return result;
}

void Project::insertTime (double at, double len)
{
    if (len <= 0) return;
    for (auto* c : clipsInRange (at, at))
        splitClip (c->id, at);
    {
        const juce::ScopedLock sl (lock);
        for (auto& t : tracks)
        {
            for (auto& c : t->clips) if (c->start >= at - 1.0e-9) c->start += len;
            for (auto& l : t->automation) for (auto& p : l->points) if (p.beat >= at) p.beat += len;
        }
        for (auto& m : markers) if (m.beat >= at) m.beat += len;
        for (auto& tc : tempoChanges) if (tc.beat >= at) tc.beat += len;
    }
    changed();
}

void Project::deleteTime (double from, double to)
{
    if (to <= from) return;
    const double len = to - from;
    for (auto* c : clipsInRange (from, from)) splitClip (c->id, from);
    for (auto* c : clipsInRange (to, to))     splitClip (c->id, to);

    std::vector<std::unique_ptr<Clip>> doomed;
    {
        const juce::ScopedLock sl (lock);
        for (auto& t : tracks)
        {
            for (auto it = t->clips.begin(); it != t->clips.end();)
            {
                auto& c = *it;
                if (c->start >= from - 1.0e-9 && c->end() <= to + 1.0e-9) { doomed.push_back (std::move (c)); it = t->clips.erase (it); continue; }
                if (c->start >= to - 1.0e-9) c->start -= len;
                ++it;
            }
            for (auto& l : t->automation)
            {
                l->removeRange (from, to);
                for (auto& p : l->points) if (p.beat > to) p.beat -= len;
            }
        }
        markers.erase (std::remove_if (markers.begin(), markers.end(), [=] (auto& m) { return m.beat >= from && m.beat < to; }), markers.end());
        for (auto& m : markers) if (m.beat >= to) m.beat -= len;
        tempoChanges.erase (std::remove_if (tempoChanges.begin(), tempoChanges.end(), [=] (auto& tc) { return tc.beat >= from && tc.beat < to; }), tempoChanges.end());
        for (auto& tc : tempoChanges) if (tc.beat >= to) tc.beat -= len;
    }
    changed();
}

void Project::addMarker (double beat, const juce::String& name)
{
    {
        const juce::ScopedLock sl (lock);
        markers.push_back ({ newId(), beat, name });
        std::sort (markers.begin(), markers.end(), [] (auto& a, auto& b) { return a.beat < b.beat; });
    }
    changed();
}

void Project::removeMarker (juce::uint32 id)
{
    {
        const juce::ScopedLock sl (lock);
        markers.erase (std::remove_if (markers.begin(), markers.end(), [id] (auto& m) { return m.id == id; }), markers.end());
    }
    changed();
}

//==============================================================================
// Serialisation helpers: every atomic parameter struct is visited by name
//==============================================================================
template <typename F> static void visit (SynthParams& s, F&& f)
{
    f ("enabled", s.enabled); f ("waveform", s.waveform); f ("attack", s.attack); f ("decay", s.decay);
    f ("sustain", s.sustain); f ("release", s.release); f ("cutoff", s.cutoff); f ("resonance", s.resonance);
    f ("detune", s.detune); f ("level", s.level); f ("fenvAmount", s.fenvAmount); f ("fenvAttack", s.fenvAttack);
    f ("fenvDecay", s.fenvDecay); f ("fenvSustain", s.fenvSustain); f ("fenvRelease", s.fenvRelease);
    f ("lfoRate", s.lfoRate); f ("lfoDepth", s.lfoDepth); f ("lfoTarget", s.lfoTarget);
    f ("unison", s.unison); f ("spread", s.spread); f ("glide", s.glide);
}

template <typename F> static void visit (FxParams& p, F&& f)
{
    f ("order", p.order);
    f ("filterOn", p.filterOn); f ("highPass", p.highPass); f ("lowPass", p.lowPass);
    f ("eqOn", p.eqOn); f ("eqLowFreq", p.eqLowFreq); f ("eqLowGain", p.eqLowGain);
    f ("eqMid1Freq", p.eqMid1Freq); f ("eqMid1Gain", p.eqMid1Gain); f ("eqMid1Q", p.eqMid1Q);
    f ("eqMid2Freq", p.eqMid2Freq); f ("eqMid2Gain", p.eqMid2Gain); f ("eqMid2Q", p.eqMid2Q);
    f ("eqHighFreq", p.eqHighFreq); f ("eqHighGain", p.eqHighGain);
    f ("compOn", p.compOn); f ("compThreshold", p.compThreshold); f ("compRatio", p.compRatio);
    f ("compAttack", p.compAttack); f ("compRelease", p.compRelease); f ("compMakeup", p.compMakeup);
    f ("compSidechain", p.compSidechain);
    f ("distOn", p.distOn); f ("distDrive", p.distDrive); f ("distTone", p.distTone); f ("distMix", p.distMix);
    f ("chorusOn", p.chorusOn); f ("chorusRate", p.chorusRate); f ("chorusDepth", p.chorusDepth); f ("chorusMix", p.chorusMix);
    f ("delayOn", p.delayOn); f ("delayMs", p.delayMs); f ("feedback", p.feedback); f ("delayMix", p.delayMix);
    f ("reverbOn", p.reverbOn); f ("roomSize", p.roomSize); f ("damping", p.damping); f ("reverbMix", p.reverbMix);
}

template <typename F> static void visit (MidiFxParams& p, F&& f)
{
    f ("arpOn", p.arpOn); f ("arpMode", p.arpMode); f ("arpRate", p.arpRate); f ("arpOctaves", p.arpOctaves); f ("arpGate", p.arpGate);
    f ("chordOn", p.chordOn); f ("chordType", p.chordType);
    f ("scaleOn", p.scaleOn); f ("scaleRoot", p.scaleRoot); f ("scaleType", p.scaleType);
}

template <typename F> static void visit (SamplerParams& p, F&& f)
{
    f ("rootNote", p.rootNote); f ("tune", p.tune); f ("attack", p.attack); f ("decay", p.decay);
    f ("sustain", p.sustain); f ("release", p.release); f ("level", p.level); f ("loop", p.loop);
}

template <typename F> static void visit (MasterParams& p, F&& f)
{
    f ("limiterOn", p.limiterOn); f ("ceilingDb", p.ceilingDb); f ("releaseMs", p.releaseMs);
}

struct AttrWriter
{
    juce::XmlElement& x;
    template <typename T> void operator() (const char* n, std::atomic<T>& a) const
    {
        if constexpr (std::is_same_v<T, bool>)                x.setAttribute (n, a.load());
        else if constexpr (std::is_same_v<T, float>)          x.setAttribute (n, (double) a.load());
        else if constexpr (std::is_same_v<T, double>)         x.setAttribute (n, a.load());
        else if constexpr (std::is_same_v<T, juce::uint32>)   x.setAttribute (n, juce::String ((juce::int64) a.load()));
        else                                                  x.setAttribute (n, (int) a.load());
    }
};

struct AttrReader
{
    const juce::XmlElement& x;
    template <typename T> void operator() (const char* n, std::atomic<T>& a) const
    {
        if (! x.hasAttribute (n)) return;
        if constexpr (std::is_same_v<T, bool>)                a = x.getBoolAttribute (n);
        else if constexpr (std::is_same_v<T, float>)          a = (float) x.getDoubleAttribute (n);
        else if constexpr (std::is_same_v<T, double>)         a = x.getDoubleAttribute (n);
        else if constexpr (std::is_same_v<T, juce::uint32>)   a = (juce::uint32) x.getStringAttribute (n).getLargeIntValue();
        else                                                  a = x.getIntAttribute (n);
    }
};

/** Copies all parameters of a synth into an XML element (used for presets too). */
std::unique_ptr<juce::XmlElement> synthParamsToXml (const SynthParams& s)
{
    auto x = std::make_unique<juce::XmlElement> ("SYNTH");
    visit (const_cast<SynthParams&> (s), AttrWriter { *x });
    return x;
}

void synthParamsFromXml (SynthParams& s, const juce::XmlElement& x)
{
    visit (s, AttrReader { x });
}

//==============================================================================
static void writeClip (juce::XmlElement& cx, const Clip& c)
{
    cx.setAttribute ("id", (int) c.id);
    cx.setAttribute ("type", c.type == Clip::Type::Midi ? "midi" : "audio");
    cx.setAttribute ("name", c.name);
    cx.setAttribute ("colour", c.colour.toString());
    cx.setAttribute ("start", c.start);
    cx.setAttribute ("length", c.length);
    cx.setAttribute ("muted", c.muted);
    if (c.type == Clip::Type::Audio)
    {
        cx.setAttribute ("file", c.file.getFullPathName());
        cx.setAttribute ("sourceOffset", c.sourceOffset);
        cx.setAttribute ("gain", (double) c.gain);
        cx.setAttribute ("fadeIn", c.fadeIn);
        cx.setAttribute ("fadeOut", c.fadeOut);
        cx.setAttribute ("stretch", c.stretch);
        cx.setAttribute ("pitch", c.pitch);
        cx.setAttribute ("reversed", c.reversed);
        cx.setAttribute ("followTempo", c.followTempo);
        cx.setAttribute ("originalBpm", c.originalBpm);
    }
    for (auto& n : c.notes)
    {
        auto* nx = cx.createNewChildElement ("NOTE");
        nx->setAttribute ("p", n.pitch);
        nx->setAttribute ("s", n.start);
        nx->setAttribute ("l", n.length);
        nx->setAttribute ("v", (double) n.velocity);
        if (! n.expression.empty())
        {
            juce::StringArray pts;
            for (auto& e : n.expression)
                pts.add (juce::String (e.beat, 5) + ":" + juce::String (e.type) + ":" + juce::String (e.value, 4));
            nx->setAttribute ("x", pts.joinIntoString (" "));
        }
    }
    for (auto& e : c.cc)
    {
        auto* ex = cx.createNewChildElement ("CC");
        ex->setAttribute ("b", e.beat);
        ex->setAttribute ("t", e.type);
        ex->setAttribute ("n", e.number);
        ex->setAttribute ("v", (double) e.value);
    }
}

std::unique_ptr<juce::XmlElement> Project::trackToXml (const Track& t, bool forUndo) const
{
    auto tx = std::make_unique<juce::XmlElement> ("TRACK");
    tx->setAttribute ("id", (int) t.id);
    tx->setAttribute ("type", t.type == Track::Type::Midi ? "midi" : t.type == Track::Type::Bus ? "bus" : "audio");
    tx->setAttribute ("name", t.name);
    tx->setAttribute ("colour", t.colour.toString());
    tx->setAttribute ("volume", (double) t.volume.load());
    tx->setAttribute ("pan", (double) t.pan.load());
    tx->setAttribute ("mute", t.mute.load());
    tx->setAttribute ("solo", t.solo.load());
    tx->setAttribute ("armed", t.armed.load());
    tx->setAttribute ("monitor", t.monitor.load());
    tx->setAttribute ("autoMode", t.autoMode.load());
    tx->setAttribute ("instrument", t.instrument.load());
    tx->setAttribute ("output", (int) t.output.load());
    tx->setAttribute ("inputChannel", t.inputChannel.load());
    tx->setAttribute ("inputStereo", t.inputStereo.load());
    tx->setAttribute ("midiInput", t.midiInputId);
    tx->setAttribute ("midiOutput", t.midiOutputId);
    tx->setAttribute ("mpe", t.mpe.load());
    tx->setAttribute ("bendRange", (double) t.bendRange.load());
    tx->setAttribute ("height", t.height);
    tx->setAttribute ("collapsed", t.collapsed);
    tx->setAttribute ("showAutomation", t.showAutomation);
    tx->setAttribute ("shownLane", t.shownLane);
    tx->setAttribute ("frozen", t.frozen);
    if (t.freezeFile != juce::File()) tx->setAttribute ("freezeFile", t.freezeFile.getFullPathName());

    visit (const_cast<SynthParams&> (t.synthParams), AttrWriter { *tx->createNewChildElement ("SYNTH") });
    visit (const_cast<FxParams&> (t.fxParams), AttrWriter { *tx->createNewChildElement ("FX") });
    visit (const_cast<MidiFxParams&> (t.midiFxParams), AttrWriter { *tx->createNewChildElement ("MIDIFX") });
    {
        auto* sx = tx->createNewChildElement ("SAMPLER");
        visit (const_cast<SamplerParams&> (t.samplerParams), AttrWriter { *sx });
        sx->setAttribute ("file", t.samplerParams.file.getFullPathName());
    }
    {
        auto* dx = tx->createNewChildElement ("DRUMS");
        dx->setAttribute ("level", (double) t.drumParams.level.load());
        for (int i = 0; i < DrumParams::numPads; ++i)
        {
            auto& pad = t.drumParams.pads[(size_t) i];
            auto* px = dx->createNewChildElement ("PAD");
            px->setAttribute ("index", i);
            px->setAttribute ("file", pad.file.getFullPathName());
            px->setAttribute ("level", (double) pad.level.load());
            px->setAttribute ("pan", (double) pad.pan.load());
            px->setAttribute ("tune", (double) pad.tune.load());
        }
    }

    for (auto& snd : t.sends)
    {
        auto* sx = tx->createNewChildElement ("SEND");
        sx->setAttribute ("bus", (int) snd->bus);
        sx->setAttribute ("level", (double) snd->level.load());
        sx->setAttribute ("pre", snd->preFader.load());
    }

    for (auto& l : t.automation)
    {
        auto* lx = tx->createNewChildElement ("LANE");
        lx->setAttribute ("param", l->param);
        juce::StringArray pts;
        for (auto& pt : l->points)
            pts.add (juce::String (pt.beat, 6) + ":" + juce::String (pt.value, 5) + ":" + juce::String (pt.curve, 3));
        lx->setAttribute ("points", pts.joinIntoString (" "));
    }

    for (auto& p : t.plugins)
    {
        auto* px = tx->createNewChildElement ("PLUGIN");
        px->setAttribute ("uid", (int) p->uid);
        px->setAttribute ("bypassed", p->bypassed.load());
        px->setAttribute ("sidechain", (int) p->sidechainTrack.load());
        px->setAttribute ("sandboxed", p->sandboxed);
        px->addChildElement (p->description.createXml().release());
        if (p->instance != nullptr)
        {
            juce::MemoryBlock fresh;
            const juce::MemoryBlock* state = &fresh;
            if (forUndo) state = &p->getState();               // cached unless the plugin changed
            else p->instance->getStateInformation (fresh);
            px->createNewChildElement ("STATE")->addTextElement (state->toBase64Encoding());
        }
    }

    for (auto& c : t.clips)
        writeClip (*tx->createNewChildElement ("CLIP"), *c);
    for (size_t i = 0; i < t.slots.size(); ++i)
        if (t.slots[i] != nullptr)
        {
            auto* sx = tx->createNewChildElement ("SLOT");
            sx->setAttribute ("index", (int) i);
            writeClip (*sx, *t.slots[i]);
        }
    return tx;
}

std::unique_ptr<juce::XmlElement> Project::toXml (bool forUndo) const
{
    auto root = headerToXml();
    for (auto& t : tracks)
        root->addChildElement (trackToXml (*t, forUndo).release());
    return root;
}

std::unique_ptr<juce::XmlElement> Project::headerToXml() const
{
    auto root = std::make_unique<juce::XmlElement> ("JUCEDAW_PROJECT");
    root->setAttribute ("version", 3);
    root->setAttribute ("bpm", bpm.load());
    root->setAttribute ("sigNum", sigNum.load());
    root->setAttribute ("sigDen", sigDen.load());
    root->setAttribute ("masterVolume", (double) masterVolume.load());
    root->setAttribute ("loopEnabled", loopEnabled.load());
    root->setAttribute ("loopStart", loopStart.load());
    root->setAttribute ("loopEnd", loopEnd.load());
    root->setAttribute ("nextId", (int) nextId);
    root->setAttribute ("numScenes", numScenes);
    root->setAttribute ("launchQuantize", launchQuantize.load());
    if (videoFile != juce::File())
    {
        root->setAttribute ("video", videoFile.getFullPathName());
        root->setAttribute ("videoOffset", videoOffset);
    }
    visit (const_cast<MasterParams&> (master), AttrWriter { *root->createNewChildElement ("MASTER") });

    for (auto& tc : tempoChanges)
    {
        auto* x = root->createNewChildElement ("TEMPO");
        x->setAttribute ("beat", tc.beat);
        x->setAttribute ("bpm", tc.bpm);
    }
    for (auto& sc : sigChanges)
    {
        auto* x = root->createNewChildElement ("SIG");
        x->setAttribute ("bar", sc.bar);
        x->setAttribute ("num", sc.num);
        x->setAttribute ("den", sc.den);
    }
    for (auto& m : markers)
    {
        auto* x = root->createNewChildElement ("MARKER");
        x->setAttribute ("id", (int) m.id);
        x->setAttribute ("beat", m.beat);
        x->setAttribute ("name", m.name);
    }
    for (auto& m : midiMappings)
    {
        auto* x = root->createNewChildElement ("MIDIMAP");
        x->setAttribute ("channel", m.channel);
        x->setAttribute ("cc", m.cc);
        x->setAttribute ("track", (int) m.track);
        x->setAttribute ("param", m.param);
    }
    return root;
}

std::unique_ptr<Clip> Project::clipFromXml (const juce::XmlElement& cx)
{
    auto c = std::make_unique<Clip>();
    c->id = (juce::uint32) cx.getIntAttribute ("id");
    c->type = cx.getStringAttribute ("type") == "audio" ? Clip::Type::Audio : Clip::Type::Midi;
    c->name = cx.getStringAttribute ("name");
    c->colour = juce::Colour::fromString (cx.getStringAttribute ("colour", "ff4fa3e0"));
    c->start = cx.getDoubleAttribute ("start");
    c->length = juce::jmax (0.01, cx.getDoubleAttribute ("length", 4.0));
    c->muted = cx.getBoolAttribute ("muted");

    if (c->type == Clip::Type::Audio)
    {
        c->file = juce::File (cx.getStringAttribute ("file"));
        c->sourceOffset = cx.getDoubleAttribute ("sourceOffset");
        c->gain = (float) cx.getDoubleAttribute ("gain", 1.0);
        c->fadeIn = cx.getDoubleAttribute ("fadeIn");
        c->fadeOut = cx.getDoubleAttribute ("fadeOut");
        c->stretch = cx.getDoubleAttribute ("stretch", 1.0);
        c->pitch = cx.getDoubleAttribute ("pitch", 0.0);
        c->reversed = cx.getBoolAttribute ("reversed");
        c->followTempo = cx.getBoolAttribute ("followTempo");
        c->originalBpm = cx.getDoubleAttribute ("originalBpm", 120.0);
        c->asset = assets.load (c->file);
        c->playAsset = assets.derive (c->asset, c->stretch, c->pitch, c->reversed);
    }

    for (auto* nx : cx.getChildWithTagNameIterator ("NOTE"))
    {
        Note n { nx->getIntAttribute ("p", 60), nx->getDoubleAttribute ("s"), nx->getDoubleAttribute ("l", 1.0), (float) nx->getDoubleAttribute ("v", 0.8), {} };
        for (auto& tok : juce::StringArray::fromTokens (nx->getStringAttribute ("x"), " ", ""))
        {
            auto parts = juce::StringArray::fromTokens (tok, ":", "");
            if (parts.size() == 3)
                n.expression.push_back ({ parts[0].getDoubleValue(), parts[1].getIntValue(), parts[2].getFloatValue() });
        }
        c->notes.push_back (std::move (n));
    }
    for (auto* ex : cx.getChildWithTagNameIterator ("CC"))
        c->cc.push_back ({ ex->getDoubleAttribute ("b"), ex->getIntAttribute ("t"), ex->getIntAttribute ("n", 1), (float) ex->getDoubleAttribute ("v") });
    return c;
}

void Project::loadSamplerAssets (Track& t)
{
    std::shared_ptr<const AudioAsset> sample;
    if (t.samplerParams.file.existsAsFile())
        sample = assets.load (t.samplerParams.file, nullptr, false);
    std::array<std::shared_ptr<const AudioAsset>, DrumParams::numPads> pads;
    for (int i = 0; i < DrumParams::numPads; ++i)
        if (t.drumParams.pads[(size_t) i].file.existsAsFile())
            pads[(size_t) i] = assets.load (t.drumParams.pads[(size_t) i].file, nullptr, false);
    std::shared_ptr<const AudioAsset> freeze;
    if (t.frozen && t.freezeFile.existsAsFile())
        freeze = assets.load (t.freezeFile);

    const juce::ScopedLock sl (lock);
    t.samplerParams.sample = sample;
    for (int i = 0; i < DrumParams::numPads; ++i)
        t.drumParams.pads[(size_t) i].sample = pads[(size_t) i];
    t.freezeAsset = freeze;
    if (t.frozen && freeze == nullptr) t.frozen = false;
}

/** Applies scalar state + sends + lanes (+ optionally clips). Structural vectors are swapped under the lock. */
void Project::applyTrackState (Track& t, const juce::XmlElement& tx, bool includeClips)
{
    t.name = tx.getStringAttribute ("name", t.name);
    t.colour = juce::Colour::fromString (tx.getStringAttribute ("colour", t.colour.toString()));
    t.volume = (float) tx.getDoubleAttribute ("volume", 0.8);
    t.pan = (float) tx.getDoubleAttribute ("pan", 0.0);
    t.mute = tx.getBoolAttribute ("mute");
    t.solo = tx.getBoolAttribute ("solo");
    t.armed = tx.getBoolAttribute ("armed");
    t.monitor = tx.getBoolAttribute ("monitor");
    t.autoMode = tx.getIntAttribute ("autoMode", Track::AutoRead);
    t.instrument = tx.getIntAttribute ("instrument", 0);
    t.output = (juce::uint32) tx.getIntAttribute ("output", 0);
    t.inputChannel = tx.getIntAttribute ("inputChannel", 0);
    t.inputStereo = tx.getBoolAttribute ("inputStereo", true);
    t.midiInputId = tx.getStringAttribute ("midiInput");
    t.midiOutputId = tx.getStringAttribute ("midiOutput");
    t.height = juce::jlimit (36, 300, tx.getIntAttribute ("height", 76));
    t.collapsed = tx.getBoolAttribute ("collapsed");
    t.showAutomation = tx.getBoolAttribute ("showAutomation");
    t.shownLane = tx.getStringAttribute ("shownLane", "vol");
    t.frozen = tx.getBoolAttribute ("frozen");
    t.freezeFile = juce::File (tx.getStringAttribute ("freezeFile"));

    if (auto* x = tx.getChildByName ("SYNTH"))  visit (t.synthParams, AttrReader { *x });
    if (auto* x = tx.getChildByName ("FX"))     visit (t.fxParams, AttrReader { *x });
    if (auto* x = tx.getChildByName ("MIDIFX")) visit (t.midiFxParams, AttrReader { *x });
    if (auto* x = tx.getChildByName ("SAMPLER"))
    {
        visit (t.samplerParams, AttrReader { *x });
        t.samplerParams.file = juce::File (x->getStringAttribute ("file"));
    }
    if (auto* x = tx.getChildByName ("DRUMS"))
    {
        t.drumParams.level = (float) x->getDoubleAttribute ("level", 0.9);
        for (auto* px : x->getChildWithTagNameIterator ("PAD"))
        {
            const int i = px->getIntAttribute ("index", -1);
            if (! juce::isPositiveAndBelow (i, DrumParams::numPads)) continue;
            auto& pad = t.drumParams.pads[(size_t) i];
            pad.file = juce::File (px->getStringAttribute ("file"));
            pad.level = (float) px->getDoubleAttribute ("level", 0.8);
            pad.pan = (float) px->getDoubleAttribute ("pan", 0.0);
            pad.tune = (float) px->getDoubleAttribute ("tune", 0.0);
        }
    }
    loadSamplerAssets (t);

    t.mpe = tx.getBoolAttribute ("mpe");
    t.bendRange = (float) tx.getDoubleAttribute ("bendRange", 2.0);

    std::vector<std::shared_ptr<Send>> sends;
    for (auto* sx : tx.getChildWithTagNameIterator ("SEND"))
    {
        auto s = std::make_shared<Send>();
        s->bus = (juce::uint32) sx->getIntAttribute ("bus");
        s->level = (float) sx->getDoubleAttribute ("level", 0.5);
        s->preFader = sx->getBoolAttribute ("pre");
        sends.push_back (std::move (s));
    }

    std::vector<std::shared_ptr<AutomationLane>> lanes;
    for (auto* lx : tx.getChildWithTagNameIterator ("LANE"))
    {
        auto lane = std::make_shared<AutomationLane> (lx->getStringAttribute ("param"));
        for (auto& tok : juce::StringArray::fromTokens (lx->getStringAttribute ("points"), " ", ""))
        {
            auto parts = juce::StringArray::fromTokens (tok, ":", "");
            if (parts.size() >= 2)
                lane->points.push_back ({ parts[0].getDoubleValue(), parts[1].getFloatValue(), parts.size() > 2 ? parts[2].getFloatValue() : 0.0f });
        }
        lanes.push_back (std::move (lane));
    }

    std::vector<std::unique_ptr<Clip>> clips, slots ((size_t) numScenes);
    if (includeClips)
    {
        for (auto* cx : tx.getChildWithTagNameIterator ("CLIP"))
            clips.push_back (clipFromXml (*cx));
        for (auto* sx : tx.getChildWithTagNameIterator ("SLOT"))
        {
            const int idx = sx->getIntAttribute ("index", -1);
            if (idx < 0 || idx >= 64) continue;
            if ((int) slots.size() <= idx) slots.resize ((size_t) idx + 1);
            slots[(size_t) idx] = clipFromXml (*sx);
        }
    }

    std::vector<std::shared_ptr<Send>> oldSends;
    std::vector<std::shared_ptr<AutomationLane>> oldLanes;
    std::vector<std::unique_ptr<Clip>> oldClips, oldSlots;
    {
        const juce::ScopedLock sl (lock);
        oldSends.swap (t.sends);     t.sends = std::move (sends);
        oldLanes.swap (t.automation); t.automation = std::move (lanes);
        if (includeClips)
        {
            oldClips.swap (t.clips); t.clips = std::move (clips);
            oldSlots.swap (t.slots); t.slots = std::move (slots);
        }
    }
}

static std::shared_ptr<PluginSlot> pluginFromXml (const juce::XmlElement& px, PluginHost& host, double sr, int block)
{
    juce::PluginDescription d;
    if (auto* dx = px.getChildByName ("PLUGIN"); dx == nullptr || ! d.loadFromXml (*dx))
        return nullptr;

    juce::String error;
    const bool sandboxed = px.getBoolAttribute ("sandboxed");
    auto instance = host.createInstance (d, sr, block, error, sandboxed);
    if (instance == nullptr)
    {
        DBG ("Failed to load plugin " << d.name << ": " << error);
        return nullptr;
    }
    if (auto* st = px.getChildByName ("STATE"))
    {
        juce::MemoryBlock mb;
        if (mb.fromBase64Encoding (st->getAllSubText()) && mb.getSize() > 0)
            instance->setStateInformation (mb.getData(), (int) mb.getSize());
    }
    auto slot = std::make_shared<PluginSlot>();
    slot->uid = (juce::uint32) px.getIntAttribute ("uid");
    slot->description = d;
    slot->instance = std::move (instance);
    slot->bypassed = px.getBoolAttribute ("bypassed");
    slot->sidechainTrack = (juce::uint32) px.getIntAttribute ("sidechain");
    slot->sandboxed = sandboxed;
    slot->attachListener();
    return slot;
}

std::unique_ptr<Track> Project::trackFromXml (const juce::XmlElement& tx)
{
    const auto ts = tx.getStringAttribute ("type");
    auto type = ts == "midi" ? Track::Type::Midi : ts == "bus" ? Track::Type::Bus : Track::Type::Audio;
    auto t = std::make_unique<Track> (type, (juce::uint32) tx.getIntAttribute ("id"));
    applyTrackState (*t, tx, true);

    for (auto* px : tx.getChildWithTagNameIterator ("PLUGIN"))
        if (auto slot = pluginFromXml (*px, pluginHost, sampleRate, maxBlockSize))
        {
            if (slot->uid == 0) slot->uid = newId();
            t->plugins.push_back (std::move (slot));
        }

    t->prepare (sampleRate, maxBlockSize);
    return t;
}

void Project::applyState (const juce::XmlElement& xml, bool reuseTracks, const std::set<juce::uint32>* onlyTracks)
{
    struct Pending
    {
        juce::uint32 id;
        std::unique_ptr<Track> fresh;
        const juce::XmlElement* xml = nullptr;
    };
    std::vector<Pending> pending;

    nextId = juce::jmax (nextId, (juce::uint32) xml.getIntAttribute ("nextId", 1));
    numScenes = juce::jlimit (1, 64, xml.getIntAttribute ("numScenes", 8));

    for (auto* tx : xml.getChildWithTagNameIterator ("TRACK"))
    {
        Pending p;
        p.id = (juce::uint32) tx->getIntAttribute ("id");
        p.xml = tx;
        const bool exists = findTrack (p.id) != nullptr;
        if (! (reuseTracks && exists))
            p.fresh = trackFromXml (*tx);
        else if (onlyTracks != nullptr && onlyTracks->count (p.id) == 0)
            p.xml = nullptr;   // unchanged: keep the live track exactly as it is
        pending.push_back (std::move (p));
    }

    // reused tracks: update state and reconcile their plugin chains by uid
    std::vector<std::shared_ptr<PluginSlot>> doomedPlugins;
    for (auto& p : pending)
    {
        if (p.fresh != nullptr || p.xml == nullptr) continue;
        auto& t = *findTrack (p.id);
        applyTrackState (t, *p.xml, true);

        std::vector<std::shared_ptr<PluginSlot>> chain, existing = t.plugins;
        for (auto* px : p.xml->getChildWithTagNameIterator ("PLUGIN"))
        {
            const auto uid = (juce::uint32) px->getIntAttribute ("uid");
            auto it = std::find_if (existing.begin(), existing.end(), [uid] (auto& sl) { return sl != nullptr && sl->uid == uid; });
            if (it != existing.end())
            {
                (*it)->bypassed = px->getBoolAttribute ("bypassed");
                (*it)->sidechainTrack = (juce::uint32) px->getIntAttribute ("sidechain");
                if (auto* st = px->getChildByName ("STATE"); st != nullptr && (*it)->instance != nullptr)
                {
                    juce::MemoryBlock mb;
                    if (mb.fromBase64Encoding (st->getAllSubText()) && mb.getSize() > 0 && ! (mb == (*it)->getState()))
                    {
                        (*it)->instance->setStateInformation (mb.getData(), (int) mb.getSize());
                        ++(*it)->stateVersion;
                    }
                }
                chain.push_back (std::move (*it));
            }
            else if (auto slot = pluginFromXml (*px, pluginHost, sampleRate, maxBlockSize))
            {
                chain.push_back (std::move (slot));
            }
        }
        for (auto& e : existing) if (e != nullptr) doomedPlugins.push_back (std::move (e));
        {
            const juce::ScopedLock sl (lock);
            t.plugins = std::move (chain);
        }
    }

    std::vector<std::shared_ptr<Track>> doomed;
    {
        const juce::ScopedLock sl (lock);
        std::vector<std::shared_ptr<Track>> result;
        for (auto& p : pending)
        {
            if (p.fresh != nullptr) { result.push_back (std::move (p.fresh)); continue; }
            for (auto& t : tracks)
                if (t != nullptr && t->id == p.id) { result.push_back (std::move (t)); break; }
        }
        for (auto& t : tracks)
            if (t != nullptr)
                doomed.push_back (std::move (t));
        tracks = std::move (result);
        for (auto& t : tracks)
            if ((int) t->slots.size() < numScenes) t->slots.resize ((size_t) numScenes);

        bpm = xml.getDoubleAttribute ("bpm", 120.0);
        sigNum = xml.getIntAttribute ("sigNum", 4);
        sigDen = xml.getIntAttribute ("sigDen", 4);
        masterVolume = (float) xml.getDoubleAttribute ("masterVolume", 0.9);
        loopEnabled = xml.getBoolAttribute ("loopEnabled");
        loopStart = xml.getDoubleAttribute ("loopStart", 0.0);
        loopEnd = xml.getDoubleAttribute ("loopEnd", 16.0);
        launchQuantize = xml.getDoubleAttribute ("launchQuantize", -1.0);
        videoFile = juce::File (xml.getStringAttribute ("video"));
        videoOffset = xml.getDoubleAttribute ("videoOffset");
        if (auto* mx = xml.getChildByName ("MASTER")) visit (master, AttrReader { *mx });

        tempoChanges.clear();
        for (auto* x : xml.getChildWithTagNameIterator ("TEMPO"))
            tempoChanges.push_back ({ x->getDoubleAttribute ("beat"), x->getDoubleAttribute ("bpm", 120.0) });
        sigChanges.clear();
        for (auto* x : xml.getChildWithTagNameIterator ("SIG"))
            sigChanges.push_back ({ x->getIntAttribute ("bar"), x->getIntAttribute ("num", 4), x->getIntAttribute ("den", 4) });
        markers.clear();
        for (auto* x : xml.getChildWithTagNameIterator ("MARKER"))
            markers.push_back ({ (juce::uint32) x->getIntAttribute ("id"), x->getDoubleAttribute ("beat"), x->getStringAttribute ("name") });
        midiMappings.clear();
        for (auto* x : xml.getChildWithTagNameIterator ("MIDIMAP"))
            midiMappings.push_back ({ x->getIntAttribute ("channel"), x->getIntAttribute ("cc"), (juce::uint32) x->getIntAttribute ("track"), x->getStringAttribute ("param") });
    }

    juce::uint32 maxId = nextId;
    for (auto& t : tracks)
    {
        maxId = juce::jmax (maxId, t->id + 1);
        for (auto& c : t->clips) maxId = juce::jmax (maxId, c->id + 1);
        for (auto& c : t->slots) if (c != nullptr) maxId = juce::jmax (maxId, c->id + 1);
        for (auto& p : t->plugins) maxId = juce::jmax (maxId, p->uid + 1);
    }
    for (auto& m : markers) maxId = juce::jmax (maxId, m.id + 1);
    nextId = maxId;

    for (auto& d : doomedPlugins)
        if (d->instance != nullptr && onPluginWillBeDeleted && d.use_count() == 1)
            onPluginWillBeDeleted (d->instance.get());
    rebuildGraph();
    doomedPlugins.clear();
    destroyTracks (doomed);
    collectGarbage();
    sendChangeMessage();
}

//==============================================================================
// Lock-free snapshot publishing
//==============================================================================
std::unique_ptr<RenderSnapshot> Project::buildSnapshot() const
{
    auto snap = std::make_unique<RenderSnapshot>();
    snap->tempo = getTempo();
    snap->masterLatency = masterLatency;

    std::map<juce::uint32, int> indexOf;
    std::vector<Track*> order = renderOrder;
    if (order.size() != tracks.size())
    {
        order.clear();
        for (auto& t : tracks) order.push_back (t.get());
    }
    for (size_t i = 0; i < order.size(); ++i) indexOf[order[i]->id] = (int) i;
    auto idx = [&indexOf] (juce::uint32 id) { auto it = indexOf.find (id); return it != indexOf.end() ? it->second : -1; };

    snap->tracks.resize (order.size());
    for (size_t i = 0; i < order.size(); ++i)
    {
        auto* t = order[i];
        auto& rt = snap->tracks[i];
        for (auto& sp : tracks) if (sp.get() == t) { rt.track = sp; break; }
        for (auto& c : t->clips) if (! c->muted) rt.clips.push_back (*c);
        for (auto& c : t->slots) rt.slots.push_back (c != nullptr ? std::make_shared<const Clip> (*c) : nullptr);
        for (auto& l : t->automation)
            if (! l->points.empty() && l->kind != ParamTarget::Kind::Invalid)
                rt.lanes.push_back ({ *l, l->points, l });
        rt.sends = t->sends;
        for (auto& s : t->sends) rt.sendDest.push_back (idx (s->bus));
        rt.plugins = t->plugins;
        for (auto& p : t->plugins) rt.pluginSidechain.push_back (p->sidechainTrack.load() != 0 ? idx (p->sidechainTrack.load()) : -1);
        rt.compSidechain = t->fxParams.compSidechain.load() != 0 ? idx (t->fxParams.compSidechain.load()) : -1;
        rt.outputIndex = t->output.load() != 0 ? idx (t->output.load()) : -1;
        rt.samplerSample = t->samplerParams.sample;
        for (int p = 0; p < DrumParams::numPads; ++p)
        {
            auto& pad = t->drumParams.pads[(size_t) p];
            rt.drumSamples[(size_t) p] = pad.sample != nullptr ? pad.sample.get() : DrumKit::defaultKit()[(size_t) p].get();
            if (pad.sample != nullptr) rt.keepAlive.push_back (pad.sample);
        }
        rt.freezeAsset = t->freezeAsset;
        rt.frozen = t->frozen && t->freezeAsset != nullptr;
        rt.needsTap = t->needsTap;
        rt.isBus = t->isBus();
        rt.isMidi = t->type == Track::Type::Midi;
        rt.mpe = t->mpe.load();
        rt.midiOut = t->midiOut;
        rt.midiInputIndex = t->midiInputIndex.load();
    }

    // dependency depth: a track renders after everything that feeds it
    for (size_t i = 0; i < snap->tracks.size(); ++i)
    {
        auto& rt = snap->tracks[i];
        int lvl = 0;
        for (size_t j = 0; j < i; ++j)
        {
            auto& src = snap->tracks[j];
            bool feeds = src.outputIndex == (int) i || rt.compSidechain == (int) j;
            for (auto d : src.sendDest) feeds |= d == (int) i;
            for (auto sc : rt.pluginSidechain) feeds |= sc == (int) j;
            if (feeds) lvl = juce::jmax (lvl, src.level + 1);
        }
        rt.level = lvl;
        snap->numLevels = juce::jmax (snap->numLevels, lvl + 1);
    }
    snap->levels.resize ((size_t) snap->numLevels);
    for (size_t i = 0; i < snap->tracks.size(); ++i)
        snap->levels[(size_t) snap->tracks[i].level].push_back ((int) i);
    return snap;
}

void Project::publish()
{
    const juce::ScopedLock sl (lock);
    auto fresh = buildSnapshot();
    {
        const juce::ScopedLock pl (publishLock);
        auto* old = current.exchange (fresh.release());
        if (old != nullptr) retired.emplace_back (old);
    }
    ++changeCounter;
    collectGarbage();
}

const RenderSnapshot* Project::acquireSnapshot (int reader)
{
    auto& hazard = inUse[(size_t) reader];
    auto* s = current.load();
    for (;;)
    {
        hazard.store (s);
        auto* again = current.load();
        if (again == s) return s;
        s = again;
    }
}

void Project::releaseSnapshot (int reader)
{
    inUse[(size_t) reader].store (nullptr);
}

void Project::collectGarbage()
{
    const juce::ScopedLock pl (publishLock);
    retired.erase (std::remove_if (retired.begin(), retired.end(), [this] (const std::unique_ptr<RenderSnapshot>& r)
    {
        return r.get() != inUse[0].load() && r.get() != inUse[1].load();
    }), retired.end());
}

bool Project::saveTo (const juce::File& f)
{
    auto xml = toXml();
    if (! xml->writeTo (f))
        return false;
    file = f;
    return true;
}

bool Project::loadFrom (const juce::File& f, juce::String& error)
{
    auto xml = juce::XmlDocument::parse (f);
    if (xml == nullptr || ! xml->hasTagName ("JUCEDAW_PROJECT"))
    {
        error = "Not a JuceDAW project: " + f.getFullPathName();
        return false;
    }
    clear();
    applyState (*xml, false);
    file = f;
    return true;
}

//==============================================================================
// Missing files / collect
//==============================================================================
juce::StringArray Project::getMissingFiles() const
{
    juce::StringArray missing;
    auto check = [&missing] (const juce::File& f) { if (f != juce::File() && ! f.existsAsFile()) missing.addIfNotAlreadyThere (f.getFullPathName()); };
    for (auto& t : tracks)
    {
        for (auto& c : t->clips) if (c->type == Clip::Type::Audio) check (c->file);
        if (t->samplerParams.file != juce::File()) check (t->samplerParams.file);
        for (auto& pad : t->drumParams.pads) if (pad.file != juce::File()) check (pad.file);
    }
    return missing;
}

int Project::relinkMissingFiles (const juce::File& folder)
{
    std::map<juce::String, juce::File> byName;
    for (auto& f : folder.findChildFiles (juce::File::findFiles, true))
        byName.emplace (f.getFileName(), f);

    int fixed = 0;
    auto relink = [&] (juce::File& f) -> bool
    {
        if (f == juce::File() || f.existsAsFile()) return false;
        if (auto it = byName.find (f.getFileName()); it != byName.end()) { f = it->second; ++fixed; return true; }
        return false;
    };

    for (auto& t : tracks)
    {
        for (auto& c : t->clips)
            if (c->type == Clip::Type::Audio && relink (c->file))
            {
                auto a = assets.load (c->file);
                {
                    const juce::ScopedLock sl (lock);
                    c->asset = a;
                }
                updateClipAsset (*c);
            }
        bool samplesChanged = relink (t->samplerParams.file);
        for (auto& pad : t->drumParams.pads) samplesChanged |= relink (pad.file);
        if (samplesChanged) loadSamplerAssets (*t);
    }
    changed();
    return fixed;
}

bool Project::collectFiles (const juce::File& folder, juce::String& error)
{
    if (! folder.createDirectory())
    {
        error = "Cannot create " + folder.getFullPathName();
        return false;
    }
    std::map<juce::String, juce::File> copied;
    auto collect = [&] (juce::File& f) -> bool
    {
        if (f == juce::File() || ! f.existsAsFile() || f.isAChildOf (folder)) return false;
        auto key = f.getFullPathName();
        if (auto it = copied.find (key); it != copied.end()) { f = it->second; return true; }
        auto dest = folder.getNonexistentChildFile (f.getFileNameWithoutExtension(), f.getFileExtension(), false);
        if (! f.copyFileTo (dest)) { error << "Could not copy " << key << "\n"; return false; }
        copied[key] = dest;
        f = dest;
        return true;
    };

    for (auto& t : tracks)
    {
        for (auto& c : t->clips)
            if (c->type == Clip::Type::Audio && collect (c->file))
            {
                auto a = assets.load (c->file);
                { const juce::ScopedLock sl (lock); c->asset = a; }
                updateClipAsset (*c);
            }
        bool changedSamples = collect (t->samplerParams.file);
        for (auto& pad : t->drumParams.pads) changedSamples |= collect (pad.file);
        changedSamples |= collect (t->freezeFile);
        if (changedSamples) loadSamplerAssets (*t);
    }
    changed();
    return error.isEmpty();
}

//==============================================================================
Clip* Project::addMidiFileClip (Track& t, const juce::File& f, double start, juce::String* error)
{
    juce::FileInputStream in (f);
    juce::MidiFile mf;
    if (! in.openedOk() || ! mf.readFrom (in) || mf.getTimeFormat() <= 0)
    {
        if (error != nullptr) *error = "Could not read MIDI file (or it uses SMPTE timing): " + f.getFullPathName();
        return nullptr;
    }

    const double ticksPerBeat = mf.getTimeFormat();
    juce::MidiMessageSequence merged;
    for (int i = 0; i < mf.getNumTracks(); ++i)
        merged.addSequence (*mf.getTrack (i), 0.0);
    merged.updateMatchedPairs();

    auto c = std::make_unique<Clip>();
    c->type = Clip::Type::Midi;
    c->name = f.getFileNameWithoutExtension();
    c->start = start;

    double end = 0;
    std::array<int, 17> channelNote;   // MPE: member channel -> note index currently sounding on it
    channelNote.fill (-1);
    const float bendRange = t.bendRange.load() > 2.0f ? t.bendRange.load() : 48.0f;
    bool sawMemberExpression = false;
    for (auto* ev : merged)
    {
        const auto& m = ev->message;
        const double s = m.getTimeStamp() / ticksPerBeat;
        const int ch = m.getChannel();
        if (ch > 1 && channelNote[(size_t) ch] >= 0 && (m.isPitchWheel() || m.isChannelPressure() || (m.isController() && m.getControllerNumber() == 74)))
        {
            auto& n = c->notes[(size_t) channelNote[(size_t) ch]];
            const double rel = juce::jmax (0.0, s - n.start);
            if (m.isPitchWheel())             n.expression.push_back ({ rel, NoteExpression::PitchBend, (float) (m.getPitchWheelValue() - 8192) / 8192.0f * bendRange });
            else if (m.isChannelPressure())   n.expression.push_back ({ rel, NoteExpression::Pressure, m.getChannelPressureValue() / 127.0f });
            else                              n.expression.push_back ({ rel, NoteExpression::Timbre, m.getControllerValue() / 127.0f });
            sawMemberExpression = true;
            continue;
        }
        if (m.isController() && ch <= 1)
            c->cc.push_back ({ s, CCPoint::Controller, m.getControllerNumber(), m.getControllerValue() / 127.0f });
        else if (m.isPitchWheel() && ch <= 1)
            c->cc.push_back ({ s, CCPoint::PitchBend, 0, m.getPitchWheelValue() / 16383.0f });
        else if (m.isChannelPressure() && ch <= 1)
            c->cc.push_back ({ s, CCPoint::ChannelPressure, 0, m.getChannelPressureValue() / 127.0f });
        if (m.isNoteOff() && channelNote[(size_t) ch] >= 0 && c->notes[(size_t) channelNote[(size_t) ch]].pitch == m.getNoteNumber())
            channelNote[(size_t) ch] = -1;
        if (! m.isNoteOn())
            continue;
        const double e = ev->noteOffObject != nullptr ? ev->noteOffObject->message.getTimeStamp() / ticksPerBeat : s + 0.25;
        c->notes.push_back ({ m.getNoteNumber(), s, juce::jmax (0.01, e - s), m.getFloatVelocity() });
        channelNote[(size_t) ch] = (int) c->notes.size() - 1;
        end = juce::jmax (end, e);
    }
    if (sawMemberExpression && ! t.mpe.load())
    {
        t.mpe = true;            // the file uses MPE: switch the track into MPE mode
        t.bendRange = bendRange;
    }
    if (c->notes.empty())
    {
        if (error != nullptr) *error = "MIDI file contains no notes: " + f.getFullPathName();
        return nullptr;
    }
    c->length = juce::jmax (4.0, std::ceil (end / 4.0) * 4.0);
    return addClip (t, std::move (c));
}
