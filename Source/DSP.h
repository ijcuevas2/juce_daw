#pragma once

#include "Common.h"
#include <atomic>

//==============================================================================
// Parameters shared lock-free between the UI (writer) and the audio thread.
//==============================================================================
struct SynthParams
{
    enum Waveform { Saw = 0, Square, Triangle, Sine };
    enum LfoTarget { LfoPitch = 0, LfoCutoff, LfoAmp };

    std::atomic<bool>  enabled   { true };
    std::atomic<int>   waveform  { Saw };
    std::atomic<float> attack    { 0.005f };  // seconds
    std::atomic<float> decay     { 0.25f };
    std::atomic<float> sustain   { 0.6f };    // 0..1
    std::atomic<float> release   { 0.30f };
    std::atomic<float> cutoff    { 4000.0f }; // Hz
    std::atomic<float> resonance { 0.9f };
    std::atomic<float> detune    { 0.08f };   // semitones for 2nd oscillator
    std::atomic<float> level     { 0.5f };

    // filter envelope
    std::atomic<float> fenvAmount  { 0.0f };  // octaves (+/-)
    std::atomic<float> fenvAttack  { 0.01f };
    std::atomic<float> fenvDecay   { 0.3f };
    std::atomic<float> fenvSustain { 0.0f };
    std::atomic<float> fenvRelease { 0.3f };

    // LFO
    std::atomic<float> lfoRate   { 5.0f };    // Hz
    std::atomic<float> lfoDepth  { 0.0f };    // 0..1
    std::atomic<int>   lfoTarget { LfoPitch };

    // unison / glide
    std::atomic<int>   unison { 1 };          // 1..7 voices per note
    std::atomic<float> spread { 12.0f };      // cents between unison voices
    std::atomic<float> glide  { 0.0f };       // seconds
    std::atomic<float> bendRange { 2.0f };    // semitones for full pitch-wheel travel (set from the track; 48 for MPE)

    void copyFrom (const SynthParams& o)
    {
        enabled = o.enabled.load(); waveform = o.waveform.load(); attack = o.attack.load(); decay = o.decay.load();
        sustain = o.sustain.load(); release = o.release.load(); cutoff = o.cutoff.load(); resonance = o.resonance.load();
        detune = o.detune.load(); level = o.level.load(); fenvAmount = o.fenvAmount.load(); fenvAttack = o.fenvAttack.load();
        fenvDecay = o.fenvDecay.load(); fenvSustain = o.fenvSustain.load(); fenvRelease = o.fenvRelease.load();
        lfoRate = o.lfoRate.load(); lfoDepth = o.lfoDepth.load(); lfoTarget = o.lfoTarget.load();
        unison = o.unison.load(); spread = o.spread.load(); glide = o.glide.load(); bendRange = o.bendRange.load();
    }
};

struct FxParams
{
    enum Module { Filter = 0, EQ, Comp, Dist, Chorus, Delay, Reverb, NumModules };
    static constexpr juce::uint32 defaultOrder = (0u) | (1u << 3) | (2u << 6) | (3u << 9) | (4u << 12) | (5u << 15) | (6u << 18);

    std::atomic<juce::uint32> order { defaultOrder };   // 7 x 3 bits
    int moduleAt (int position) const { return (int) ((order.load() >> (3 * position)) & 7u); }

    std::atomic<bool>  filterOn   { false };
    std::atomic<float> highPass   { 20.0f };
    std::atomic<float> lowPass    { 20000.0f };

    std::atomic<bool>  eqOn       { false };
    std::atomic<float> eqLowFreq  { 120.0f },  eqLowGain  { 0.0f };
    std::atomic<float> eqMid1Freq { 500.0f },  eqMid1Gain { 0.0f }, eqMid1Q { 1.0f };
    std::atomic<float> eqMid2Freq { 2500.0f }, eqMid2Gain { 0.0f }, eqMid2Q { 1.0f };
    std::atomic<float> eqHighFreq { 8000.0f }, eqHighGain { 0.0f };

    std::atomic<bool>  compOn       { false };
    std::atomic<float> compThreshold{ -18.0f };  // dB
    std::atomic<float> compRatio    { 4.0f };
    std::atomic<float> compAttack   { 10.0f };   // ms
    std::atomic<float> compRelease  { 120.0f };  // ms
    std::atomic<float> compMakeup   { 0.0f };    // dB
    std::atomic<juce::uint32> compSidechain { 0 }; // track id (0 = self)
    std::atomic<float> compGainReduction { 0.0f }; // dB, for metering

    std::atomic<bool>  distOn    { false };
    std::atomic<float> distDrive { 12.0f };    // dB
    std::atomic<float> distTone  { 6000.0f };  // Hz
    std::atomic<float> distMix   { 1.0f };

    std::atomic<bool>  chorusOn    { false };
    std::atomic<float> chorusRate  { 0.8f };
    std::atomic<float> chorusDepth { 0.3f };
    std::atomic<float> chorusMix   { 0.5f };

    std::atomic<bool>  delayOn    { false };
    std::atomic<float> delayMs    { 375.0f };
    std::atomic<float> feedback   { 0.35f };
    std::atomic<float> delayMix   { 0.3f };

    std::atomic<bool>  reverbOn   { false };
    std::atomic<float> roomSize   { 0.6f };
    std::atomic<float> damping    { 0.4f };
    std::atomic<float> reverbMix  { 0.25f };

    static const char* moduleName (int m)
    {
        static const char* names[] = { "Filter", "EQ", "Compressor", "Distortion", "Chorus", "Delay", "Reverb" };
        return juce::isPositiveAndBelow (m, (int) NumModules) ? names[m] : "?";
    }
};

//==============================================================================
// Built-in polyphonic subtractive synth
//==============================================================================
struct SynthSound final : public juce::SynthesiserSound
{
    bool appliesToNote (int) override    { return true; }
    bool appliesToChannel (int) override { return true; }
};

struct SynthShared
{
    double lastFreq = 0.0;     // for glide
    float  modWheel = 0.0f;    // 0..1
};

class SynthVoice final : public juce::SynthesiserVoice
{
public:
    SynthVoice (SynthParams& p, SynthShared& s) : params (p), shared (s) {}

    bool canPlaySound (juce::SynthesiserSound* s) override { return dynamic_cast<SynthSound*> (s) != nullptr; }

    void setCurrentPlaybackSampleRate (double newRate) override
    {
        juce::SynthesiserVoice::setCurrentPlaybackSampleRate (newRate);
        if (newRate > 0)
        {
            juce::dsp::ProcessSpec spec { newRate, 4096, 2 };
            filter.prepare (spec);
            filter.setType (juce::dsp::StateVariableTPTFilterType::lowpass);
            adsr.setSampleRate (newRate);
            fenv.setSampleRate (newRate);
        }
    }

    void startNote (int midiNote, float velocity, juce::SynthesiserSound*, int pitchWheel) override
    {
        bend = wheelToSemitones (pitchWheel);
        pressure = 0.0f;
        timbre = 0.5f;
        targetFreq = juce::MidiMessage::getMidiNoteInHertz (midiNote);
        const double glideSecs = params.glide.load();
        currentFreq = (glideSecs > 0.0005 && shared.lastFreq > 0) ? shared.lastFreq : targetFreq;
        glideCoeff = glideSecs > 0.0005 ? std::exp (-1.0 / (glideSecs * getSampleRate() * 0.25)) : 0.0;
        shared.lastFreq = targetFreq;

        numUnison = juce::jlimit (1, 7, params.unison.load());
        for (int u = 0; u < 7; ++u)
        {
            phase1[u] = juce::Random::getSystemRandom().nextDouble();
            phase2[u] = juce::Random::getSystemRandom().nextDouble();
        }
        if (numUnison == 1) { phase1[0] = 0.0; phase2[0] = 0.37; }
        lfoPhase = 0.0;
        gain = velocity;
        filter.reset();

        adsr.setParameters ({ params.attack.load(), params.decay.load(), params.sustain.load(), params.release.load() });
        fenv.setParameters ({ params.fenvAttack.load(), params.fenvDecay.load(), params.fenvSustain.load(), params.fenvRelease.load() });
        adsr.noteOn();
        fenv.noteOn();
    }

    void stopNote (float, bool allowTailOff) override
    {
        if (allowTailOff)
        {
            adsr.noteOff();
            fenv.noteOff();
        }
        else
        {
            adsr.reset();
            fenv.reset();
            clearCurrentNote();
        }
    }

    // per-voice expression: with MPE every note has its own channel, so these become per-note
    void pitchWheelMoved (int v) override         { bend = wheelToSemitones (v); }
    void channelPressureChanged (int v) override  { pressure = (float) v / 127.0f; }
    void aftertouchChanged (int v) override       { pressure = (float) v / 127.0f; }
    void controllerMoved (int cc, int v) override
    {
        if (cc == 1)  shared.modWheel = (float) v / 127.0f;
        if (cc == 74) timbre = (float) v / 127.0f;
    }
    float wheelToSemitones (int v) const { return (float) (v - 8192) / 8192.0f * params.bendRange.load(); }

    using juce::SynthesiserVoice::renderNextBlock;

    void renderNextBlock (juce::AudioBuffer<float>& out, int start, int num) override
    {
        if (! isVoiceActive())
            return;

        const double sr = getSampleRate();
        const float baseCutoff = params.cutoff.load();
        filter.setResonance (juce::jmax (0.3f, params.resonance.load()));
        const int   wave   = params.waveform.load();
        const float level  = params.level.load() * 0.35f * gain / std::sqrt ((float) numUnison);
        const float detune = params.detune.load();
        const float spread = params.spread.load();
        const float fenvAmt = params.fenvAmount.load();
        const float lfoDepth = juce::jlimit (0.0f, 1.0f, params.lfoDepth.load() + shared.modWheel * 0.5f);
        const int   lfoTarget = params.lfoTarget.load();
        const double lfoInc = params.lfoRate.load() / sr;

        auto* left  = out.getWritePointer (0);
        auto* right = out.getNumChannels() > 1 ? out.getWritePointer (1) : nullptr;

        double incs1[7], incs2[7];
        float pans[7];
        auto computeIncs = [&] (double pitchMul)
        {
            const double f = currentFreq * pitchMul * std::pow (2.0, bend / 12.0);
            for (int u = 0; u < numUnison; ++u)
            {
                const double off = numUnison > 1 ? ((double) u / (numUnison - 1) - 0.5) * spread : 0.0;
                incs1[u] = f * std::pow (2.0, off / 1200.0) / sr;
                incs2[u] = f * std::pow (2.0, (off / 100.0 + detune) / 12.0) / sr;
                pans[u] = numUnison > 1 ? (float) u / (float) (numUnison - 1) : 0.5f;
            }
        };

        for (int i = start; i < start + num; ++i)
        {
            if (((i - start) & 15) == 0)
            {
                // control-rate updates
                const float lfo = (float) std::sin (lfoPhase * juce::MathConstants<double>::twoPi) * lfoDepth;
                if (glideCoeff > 0.0)
                    currentFreq = targetFreq + (currentFreq - targetFreq) * std::pow (glideCoeff, 16.0);
                const double pitchMul = lfoTarget == SynthParams::LfoPitch ? std::pow (2.0, lfo * 2.0 / 12.0) : 1.0;
                computeIncs (pitchMul);
                const float oct = fenvAmt * fenvLevel + (lfoTarget == SynthParams::LfoCutoff ? lfo * 3.0f : 0.0f)
                                    + (timbre - 0.5f) * 4.0f + pressure * 1.5f;
                filter.setCutoffFrequency (juce::jlimit (20.0f, (float) sr * 0.45f, baseCutoff * std::pow (2.0f, oct)));
                ampMod = lfoTarget == SynthParams::LfoAmp ? 1.0f - 0.5f * (lfo + lfoDepth) : 1.0f;
            }
            lfoPhase += lfoInc;
            if (lfoPhase >= 1.0) lfoPhase -= 1.0;
            fenvLevel = fenv.getNextSample();

            float l = 0, r = 0;
            for (int u = 0; u < numUnison; ++u)
            {
                const float osc = 0.5f * (oscillate (wave, phase1[u], incs1[u]) + oscillate (wave, phase2[u], incs2[u]));
                phase1[u] += incs1[u]; if (phase1[u] >= 1.0) phase1[u] -= 1.0;
                phase2[u] += incs2[u]; if (phase2[u] >= 1.0) phase2[u] -= 1.0;
                l += osc * (1.0f - pans[u] * 0.8f);
                r += osc * (0.2f + pans[u] * 0.8f);
            }
            if (numUnison == 1) r = l;

            const float env = adsr.getNextSample() * level * ampMod * (1.0f + 0.5f * pressure);
            left[i] += filter.processSample (0, l) * env;
            if (right != nullptr)
                right[i] += filter.processSample (1, r) * env;

            if (! adsr.isActive())
            {
                clearCurrentNote();
                break;
            }
        }
    }

private:
    static float polyBlep (double t, double dt)
    {
        if (t < dt)         { t /= dt;               return (float) (t + t - t * t - 1.0); }
        if (t > 1.0 - dt)   { t = (t - 1.0) / dt;    return (float) (t * t + t + t + 1.0); }
        return 0.0f;
    }

public:
    static float oscillate (int wave, double t, double dt)
    {
        switch (wave)
        {
            case SynthParams::Saw:      return (float) (2.0 * t - 1.0) - polyBlep (t, dt);
            case SynthParams::Square:
            {
                float v = t < 0.5 ? 1.0f : -1.0f;
                v += polyBlep (t, dt);
                v -= polyBlep (std::fmod (t + 0.5, 1.0), dt);
                return v;
            }
            case SynthParams::Triangle: return (float) (t < 0.5 ? 4.0 * t - 1.0 : 3.0 - 4.0 * t);
            default:                    return (float) std::sin (t * juce::MathConstants<double>::twoPi);
        }
    }

private:
    SynthParams& params;
    SynthShared& shared;
    double phase1[7] {}, phase2[7] {};
    int numUnison = 1;
    double currentFreq = 440, targetFreq = 440, glideCoeff = 0;
    double lfoPhase = 0;
    float gain = 0, fenvLevel = 0, ampMod = 1;
    float bend = 0, pressure = 0, timbre = 0.5f;
    juce::ADSR adsr, fenv;
    juce::dsp::StateVariableTPTFilter<float> filter;
};

class BuiltinSynth
{
public:
    explicit BuiltinSynth (SynthParams& p)
    {
        for (int i = 0; i < 16; ++i)
            synth.addVoice (new SynthVoice (p, shared));
        synth.addSound (new SynthSound());
    }

    void prepare (double sampleRate) { synth.setCurrentPlaybackSampleRate (sampleRate); }
    void allNotesOff()               { synth.allNotesOff (0, false); }

    void render (juce::AudioBuffer<float>& buffer, const juce::MidiBuffer& midi, int numSamples)
    {
        synth.renderNextBlock (buffer, midi, 0, numSamples);
    }

private:
    SynthShared shared;
    juce::Synthesiser synth;
};

//==============================================================================
// Effect building blocks
//==============================================================================
class Compressor
{
public:
    void prepare (double sr) { sampleRate = sr; envDb = -120.0f; }
    void reset()             { envDb = -120.0f; }

    /** Processes `buffer` in place. `detector` (2 channels) may be the buffer itself or a sidechain. */
    float process (juce::AudioBuffer<float>& buffer, int n, const float* const* detector,
                   float thresholdDb, float ratio, float attackMs, float releaseMs, float makeupDb)
    {
        const float att = std::exp (-1.0f / (juce::jmax (0.05f, attackMs) * 0.001f * (float) sampleRate));
        const float rel = std::exp (-1.0f / (juce::jmax (1.0f, releaseMs) * 0.001f * (float) sampleRate));
        const float makeup = juce::Decibels::decibelsToGain (makeupDb);
        const float slope = 1.0f - 1.0f / juce::jmax (1.0f, ratio);
        float maxGr = 0.0f;
        auto* l = buffer.getWritePointer (0);
        auto* r = buffer.getWritePointer (1);

        for (int i = 0; i < n; ++i)
        {
            const float peak = juce::jmax (std::abs (detector[0][i]), std::abs (detector[1][i]));
            const float inDb = juce::Decibels::gainToDecibels (peak, -120.0f);
            envDb = inDb > envDb ? att * envDb + (1.0f - att) * inDb : rel * envDb + (1.0f - rel) * inDb;
            const float over = envDb - thresholdDb;
            const float gr = over > 0.0f ? over * slope : 0.0f;
            maxGr = juce::jmax (maxGr, gr);
            const float g = juce::Decibels::decibelsToGain (-gr) * makeup;
            l[i] *= g;
            r[i] *= g;
        }
        return maxGr;
    }

private:
    double sampleRate = 44100.0;
    float envDb = -120.0f;
};

class ParametricEq
{
public:
    void prepare (double sr, int maxBlock)
    {
        sampleRate = sr;
        juce::dsp::ProcessSpec spec { sr, (juce::uint32) maxBlock, 1 };
        for (auto& ch : bands)
            for (auto& f : ch)
            {
                f.prepare (spec);
                f.reset();
            }
        std::fill (std::begin (cache), std::end (cache), -1.0e9f);
    }

    void reset() { for (auto& ch : bands) for (auto& f : ch) f.reset(); }

    void process (juce::AudioBuffer<float>& buffer, int n, const FxParams& p)
    {
        const float values[10] = { p.eqLowFreq.load(), p.eqLowGain.load(), p.eqMid1Freq.load(), p.eqMid1Gain.load(), p.eqMid1Q.load(),
                                   p.eqMid2Freq.load(), p.eqMid2Gain.load(), p.eqMid2Q.load(), p.eqHighFreq.load(), p.eqHighGain.load() };
        bool changed = false;
        for (int i = 0; i < 10; ++i)
            if (! juce::approximatelyEqual (values[i], cache[i])) { changed = true; cache[i] = values[i]; }

        if (changed)
        {
            const auto nyq = (float) sampleRate * 0.45f;
            auto lo  = juce::dsp::IIR::Coefficients<float>::makeLowShelf (sampleRate, juce::jlimit (20.0f, nyq, values[0]), 0.707f, juce::Decibels::decibelsToGain (values[1]));
            auto m1  = juce::dsp::IIR::Coefficients<float>::makePeakFilter (sampleRate, juce::jlimit (20.0f, nyq, values[2]), juce::jmax (0.1f, values[4]), juce::Decibels::decibelsToGain (values[3]));
            auto m2  = juce::dsp::IIR::Coefficients<float>::makePeakFilter (sampleRate, juce::jlimit (20.0f, nyq, values[5]), juce::jmax (0.1f, values[7]), juce::Decibels::decibelsToGain (values[6]));
            auto hi  = juce::dsp::IIR::Coefficients<float>::makeHighShelf (sampleRate, juce::jlimit (20.0f, nyq, values[8]), 0.707f, juce::Decibels::decibelsToGain (values[9]));
            for (auto& ch : bands)
            {
                *ch[0].coefficients = *lo;
                *ch[1].coefficients = *m1;
                *ch[2].coefficients = *m2;
                *ch[3].coefficients = *hi;
            }
        }

        for (int c = 0; c < 2; ++c)
        {
            auto* d = buffer.getWritePointer (c);
            for (int b = 0; b < 4; ++b)
            {
                if (std::abs (values[b == 0 ? 1 : b == 1 ? 3 : b == 2 ? 6 : 9]) < 0.01f)
                    continue;
                for (int i = 0; i < n; ++i)
                    d[i] = bands[(size_t) c][(size_t) b].processSample (d[i]);
            }
        }
    }

private:
    double sampleRate = 44100.0;
    std::array<std::array<juce::dsp::IIR::Filter<float>, 4>, 2> bands;
    float cache[10] {};
};

//==============================================================================
// Built-in per-track effect chain (order is user-configurable)
//==============================================================================
class BuiltinFx
{
public:
    void prepare (double sr, int maxBlock)
    {
        sampleRate = sr;
        juce::dsp::ProcessSpec spec { sr, (juce::uint32) maxBlock, 2 };
        hp.prepare (spec); hp.setType (juce::dsp::StateVariableTPTFilterType::highpass);
        lp.prepare (spec); lp.setType (juce::dsp::StateVariableTPTFilterType::lowpass);
        delayBuffer.setSize (2, (int) (sr * 2.1) + 1);
        delayBuffer.clear();
        writePos = 0;
        reverb.setSampleRate (sr);
        reverb.reset();
        eq.prepare (sr, maxBlock);
        comp.prepare (sr);
        chorus.prepare (spec);
        chorus.reset();
        distState[0] = distState[1] = 0.0f;
    }

    void reset()
    {
        hp.reset(); lp.reset();
        delayBuffer.clear();
        reverb.reset();
        eq.reset();
        comp.reset();
        chorus.reset();
        distState[0] = distState[1] = 0.0f;
    }

    void process (juce::AudioBuffer<float>& buffer, int numSamples, FxParams& p, const float* const* sidechain = nullptr)
    {
        for (int pos = 0; pos < FxParams::NumModules; ++pos)
        {
            switch (p.moduleAt (pos))
            {
                case FxParams::Filter: if (p.filterOn.load()) processFilter (buffer, numSamples, p); break;
                case FxParams::EQ:     if (p.eqOn.load()) eq.process (buffer, numSamples, p); break;
                case FxParams::Comp:
                    if (p.compOn.load())
                    {
                        const float* self[2] = { buffer.getReadPointer (0), buffer.getReadPointer (1) };
                        p.compGainReduction = comp.process (buffer, numSamples, sidechain != nullptr ? sidechain : self,
                                                            p.compThreshold.load(), p.compRatio.load(), p.compAttack.load(),
                                                            p.compRelease.load(), p.compMakeup.load());
                    }
                    else p.compGainReduction = 0.0f;
                    break;
                case FxParams::Dist:   if (p.distOn.load()) processDistortion (buffer, numSamples, p); break;
                case FxParams::Chorus: if (p.chorusOn.load()) processChorus (buffer, numSamples, p); break;
                case FxParams::Delay:  if (p.delayOn.load()) processDelay (buffer, numSamples, p); break;
                case FxParams::Reverb: if (p.reverbOn.load()) processReverb (buffer, numSamples, p); break;
                default: break;
            }
        }
    }

private:
    void processFilter (juce::AudioBuffer<float>& buffer, int n, const FxParams& p)
    {
        const auto nyq = (float) sampleRate * 0.45f;
        hp.setCutoffFrequency (juce::jlimit (20.0f, nyq, p.highPass.load()));
        lp.setCutoffFrequency (juce::jlimit (20.0f, nyq, p.lowPass.load()));
        juce::dsp::AudioBlock<float> block (buffer.getArrayOfWritePointers(), 2, (size_t) n);
        juce::dsp::ProcessContextReplacing<float> ctx (block);
        hp.process (ctx);
        lp.process (ctx);
    }

    void processDistortion (juce::AudioBuffer<float>& buffer, int n, const FxParams& p)
    {
        const float drive = juce::Decibels::decibelsToGain (p.distDrive.load());
        const float mix = p.distMix.load();
        const float a = std::exp (-juce::MathConstants<float>::twoPi * juce::jlimit (200.0f, 20000.0f, p.distTone.load()) / (float) sampleRate);
        const float norm = 1.0f / std::tanh (juce::jmax (1.0f, drive));
        for (int c = 0; c < 2; ++c)
        {
            auto* d = buffer.getWritePointer (c);
            float s = distState[c];
            for (int i = 0; i < n; ++i)
            {
                const float wet = std::tanh (d[i] * drive) * norm;
                s = wet + a * (s - wet);
                d[i] = d[i] + mix * (s - d[i]);
            }
            distState[c] = s;
        }
    }

    void processChorus (juce::AudioBuffer<float>& buffer, int n, const FxParams& p)
    {
        chorus.setRate (juce::jlimit (0.01f, 20.0f, p.chorusRate.load()));
        chorus.setDepth (juce::jlimit (0.0f, 1.0f, p.chorusDepth.load()));
        chorus.setCentreDelay (7.0f);
        chorus.setFeedback (0.0f);
        chorus.setMix (juce::jlimit (0.0f, 1.0f, p.chorusMix.load()));
        juce::dsp::AudioBlock<float> block (buffer.getArrayOfWritePointers(), 2, (size_t) n);
        juce::dsp::ProcessContextReplacing<float> ctx (block);
        chorus.process (ctx);
    }

    void processDelay (juce::AudioBuffer<float>& buffer, int numSamples, const FxParams& p)
    {
        const int size     = delayBuffer.getNumSamples();
        const int delaySmp = juce::jlimit (1, size - 1, (int) (p.delayMs.load() * 0.001 * sampleRate));
        const float fb     = juce::jlimit (0.0f, 0.95f, p.feedback.load());
        const float mix    = p.delayMix.load();

        for (int ch = 0; ch < 2; ++ch)
        {
            auto* data = buffer.getWritePointer (ch);
            auto* dl   = delayBuffer.getWritePointer (ch);
            int w = writePos;
            for (int i = 0; i < numSamples; ++i)
            {
                int r = w - delaySmp; if (r < 0) r += size;
                const float delayed = dl[r];
                const float in = data[i];
                dl[w] = in + delayed * fb;
                data[i] = in + delayed * mix;
                if (++w >= size) w = 0;
            }
        }
        writePos = (writePos + numSamples) % size;
    }

    void processReverb (juce::AudioBuffer<float>& buffer, int numSamples, const FxParams& p)
    {
        juce::Reverb::Parameters rp;
        rp.roomSize = p.roomSize.load();
        rp.damping  = p.damping.load();
        rp.wetLevel = p.reverbMix.load();
        rp.dryLevel = 1.0f - 0.5f * p.reverbMix.load();
        rp.width    = 1.0f;
        if (! juce::exactlyEqual (rp.roomSize, lastParams.roomSize) || ! juce::exactlyEqual (rp.damping, lastParams.damping)
            || ! juce::exactlyEqual (rp.wetLevel, lastParams.wetLevel) || ! juce::exactlyEqual (rp.dryLevel, lastParams.dryLevel))
        {
            reverb.setParameters (rp);
            lastParams = rp;
        }
        reverb.processStereo (buffer.getWritePointer (0), buffer.getWritePointer (1), numSamples);
    }

    double sampleRate = 44100.0;
    juce::dsp::StateVariableTPTFilter<float> hp, lp;
    juce::AudioBuffer<float> delayBuffer;
    int writePos = 0;
    juce::Reverb reverb;
    juce::Reverb::Parameters lastParams;
    ParametricEq eq;
    Compressor comp;
    juce::dsp::Chorus<float> chorus;
    float distState[2] {};
};

//==============================================================================
// Master bus processing: limiter + loudness metering + spectrum FIFO
//==============================================================================
struct MasterParams
{
    std::atomic<bool>  limiterOn  { true };
    std::atomic<float> ceilingDb  { -0.3f };
    std::atomic<float> releaseMs  { 80.0f };
};

/** EBU R128 / ITU-R BS.1770 loudness meter (momentary, short-term, integrated). */
class LoudnessMeter
{
public:
    void prepare (double sr)
    {
        sampleRate = sr;
        // K-weighting: high shelf (+4 dB @ ~1.68 kHz) followed by a high-pass (~38 Hz)
        const double f0 = 1681.974450955533, G = 3.999843853973347, Q = 0.7071752369554196;
        const double K = std::tan (juce::MathConstants<double>::pi * f0 / sr);
        const double Vh = std::pow (10.0, G / 20.0), Vb = std::pow (Vh, 0.4996667741545416);
        const double a0 = 1.0 + K / Q + K * K;
        shelf = { (Vh + Vb * K / Q + K * K) / a0, 2.0 * (K * K - Vh) / a0, (Vh - Vb * K / Q + K * K) / a0,
                  2.0 * (K * K - 1.0) / a0, (1.0 - K / Q + K * K) / a0 };
        const double f1 = 38.13547087602444, Q1 = 0.5003270373238773;
        const double K1 = std::tan (juce::MathConstants<double>::pi * f1 / sr);
        const double a01 = 1.0 + K1 / Q1 + K1 * K1;
        hpf = { 1.0, -2.0, 1.0, 2.0 * (K1 * K1 - 1.0) / a01, (1.0 - K1 / Q1 + K1 * K1) / a01 };
        blockSize = (int) (sr * 0.1);   // 100 ms sub-blocks
        resetIntegrated();
    }

    void resetIntegrated()
    {
        for (auto& s : state) s = {};
        blockSum = 0.0; blockCount = 0;
        history.clear();
        gatedBlocks.clear();
        momentary = shortTerm = integrated = -70.0f;
    }

    void process (const float* l, const float* r, int n)
    {
        for (int i = 0; i < n; ++i)
        {
            const double x[2] = { filter (0, l[i]), filter (1, r[i]) };
            blockSum += x[0] * x[0] + x[1] * x[1];
            if (++blockCount >= blockSize)
            {
                history.push_back (blockSum / blockCount);
                if (history.size() > 30) history.erase (history.begin());
                blockSum = 0.0; blockCount = 0;
                updateValues();
            }
        }
    }

    std::atomic<float> momentary { -70.0f }, shortTerm { -70.0f }, integrated { -70.0f };

private:
    struct Biquad { double b0, b1, b2, a1, a2; };
    struct State  { double z1a = 0, z2a = 0, z1b = 0, z2b = 0; };

    double filter (int ch, double x)
    {
        auto& s = state[(size_t) ch];
        const double y1 = shelf.b0 * x + s.z1a;
        s.z1a = shelf.b1 * x - shelf.a1 * y1 + s.z2a;
        s.z2a = shelf.b2 * x - shelf.a2 * y1;
        const double y2 = hpf.b0 * y1 + s.z1b;
        s.z1b = hpf.b1 * y1 - hpf.a1 * y2 + s.z2b;
        s.z2b = hpf.b2 * y1 - hpf.a2 * y2;
        return y2;
    }

    static float toLufs (double meanSquare) { return meanSquare > 1.0e-12 ? (float) (-0.691 + 10.0 * std::log10 (meanSquare)) : -70.0f; }

    void updateValues()
    {
        auto avg = [this] (size_t count)
        {
            count = juce::jmin (count, history.size());
            double s = 0;
            for (size_t i = history.size() - count; i < history.size(); ++i) s += history[i];
            return count > 0 ? s / (double) count : 0.0;
        };
        const double m = avg (4);
        momentary = toLufs (m);
        shortTerm = toLufs (avg (30));

        if (toLufs (m) > -70.0f)
        {
            gatedBlocks.push_back (m);
            double sum = 0; for (auto v : gatedBlocks) sum += v;
            const float ungated = toLufs (sum / (double) gatedBlocks.size());
            double s2 = 0; size_t c2 = 0;
            for (auto v : gatedBlocks) if (toLufs (v) > ungated - 10.0f) { s2 += v; ++c2; }
            integrated = c2 > 0 ? toLufs (s2 / (double) c2) : -70.0f;
        }
    }

    double sampleRate = 44100.0;
    Biquad shelf {}, hpf {};
    std::array<State, 2> state;
    int blockSize = 4410, blockCount = 0;
    double blockSum = 0;
    std::vector<double> history, gatedBlocks;
};

/** Single-producer (audio) / single-consumer (UI) sample FIFO for the spectrum analyser. */
class AnalyserFifo
{
public:
    static constexpr int size = 8192;
    void push (const float* l, const float* r, int n)
    {
        int s1, n1, s2, n2;
        fifo.prepareToWrite (n, s1, n1, s2, n2);
        for (int i = 0; i < n1; ++i) data[(size_t) (s1 + i)] = 0.5f * (l[i] + r[i]);
        for (int i = 0; i < n2; ++i) data[(size_t) (s2 + i)] = 0.5f * (l[n1 + i] + r[n1 + i]);
        fifo.finishedWrite (n1 + n2);
    }
    int pull (float* dest, int maxNum)
    {
        int s1, n1, s2, n2;
        fifo.prepareToRead (juce::jmin (maxNum, fifo.getNumReady()), s1, n1, s2, n2);
        for (int i = 0; i < n1; ++i) dest[i] = data[(size_t) (s1 + i)];
        for (int i = 0; i < n2; ++i) dest[n1 + i] = data[(size_t) (s2 + i)];
        fifo.finishedRead (n1 + n2);
        return n1 + n2;
    }

private:
    juce::AbstractFifo fifo { size };
    std::array<float, size> data {};
};

//==============================================================================
/** Stereo delay line used for plugin-delay compensation. Allocated once; changing
    the delay amount never allocates, so it is safe while the audio thread runs. */
class CompDelay
{
public:
    void prepare (int capacity, int maxBlock)
    {
        blockSize = juce::jmax (blockSize, maxBlock);
        const int needed = juce::nextPowerOfTwo (capacity + maxBlock + 1);
        if (buffer.getNumSamples() < needed)
        {
            buffer.setSize (2, needed);
            buffer.clear();
            writePos = 0;
        }
    }
    void setDelay (int samples, int /*maxBlock*/)
    {
        delay = juce::jlimit (0, juce::jmax (0, buffer.getNumSamples() - blockSize - 1), samples);
    }
    int getDelay() const { return delay.load(); }
    void clear() { buffer.clear(); }

    /** Delays two channels in place. */
    void process (float* l, float* r, int n)
    {
        const int d = delay.load();
        if (d <= 0 || buffer.getNumSamples() == 0) return;
        const int mask = buffer.getNumSamples() - 1;
        auto* bl = buffer.getWritePointer (0);
        auto* br = buffer.getWritePointer (1);
        for (int i = 0; i < n; ++i)
        {
            bl[writePos] = l[i];
            br[writePos] = r[i];
            const int rp = (writePos - d) & mask;
            l[i] = bl[rp];
            r[i] = br[rp];
            writePos = (writePos + 1) & mask;
        }
    }

private:
    juce::AudioBuffer<float> buffer;
    std::atomic<int> delay { 0 };
    int writePos = 0, blockSize = 0;
};
