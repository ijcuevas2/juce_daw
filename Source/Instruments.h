#pragma once

#include "Asset.h"

//==============================================================================
// Sampler: plays one sample chromatically around a root note.
//==============================================================================
struct SamplerParams
{
    std::atomic<int>   rootNote { 60 };
    std::atomic<float> tune     { 0.0f };    // semitones
    std::atomic<float> attack   { 0.002f };
    std::atomic<float> decay    { 0.2f };
    std::atomic<float> sustain  { 1.0f };
    std::atomic<float> release  { 0.25f };
    std::atomic<float> level    { 0.8f };
    std::atomic<bool>  loop     { false };

    juce::File file;                              // message thread
    std::shared_ptr<const AudioAsset> sample;     // swapped under the project lock
};

class Sampler
{
public:
    explicit Sampler (SamplerParams& p) : params (p)
    {
        for (int i = 0; i < 16; ++i) voices.push_back ({});
    }

    void prepare (double sr) { sampleRate = sr; for (auto& v : voices) { v.adsr.setSampleRate (sr); v.active = false; } }
    void allNotesOff()       { for (auto& v : voices) v.active = false; }

    void render (juce::AudioBuffer<float>& out, const juce::MidiBuffer& midi, int n, const AudioAsset* s)
    {
        int pos = 0;
        for (const auto meta : midi)
        {
            renderVoices (out, s, pos, meta.samplePosition - pos);
            pos = juce::jmax (pos, meta.samplePosition);
            handle (meta.getMessage(), s);
        }
        renderVoices (out, s, pos, n - pos);
    }

private:
    struct Voice
    {
        bool active = false;
        int note = 0;
        double pos = 0, rate = 1;
        float gain = 0;
        juce::ADSR adsr;
    };

    void handle (const juce::MidiMessage& m, const AudioAsset* s)
    {
        if (m.isNoteOn() && s != nullptr)
        {
            Voice* v = nullptr;
            for (auto& cand : voices) if (! cand.active) { v = &cand; break; }
            if (v == nullptr) v = &voices[(size_t) (rr++ % voices.size())];
            v->active = true;
            v->note = m.getNoteNumber();
            v->pos = 0;
            v->rate = std::pow (2.0, (m.getNoteNumber() - params.rootNote.load() + params.tune.load()) / 12.0) * s->sampleRate / sampleRate;
            v->gain = m.getFloatVelocity() * params.level.load();
            v->adsr.setParameters ({ params.attack.load(), params.decay.load(), params.sustain.load(), params.release.load() });
            v->adsr.reset();
            v->adsr.noteOn();
        }
        else if (m.isNoteOff())
        {
            for (auto& v : voices) if (v.active && v.note == m.getNoteNumber()) v.adsr.noteOff();
        }
        else if (m.isAllNotesOff() || m.isAllSoundOff())
        {
            allNotesOff();
        }
    }

    void renderVoices (juce::AudioBuffer<float>& out, const AudioAsset* s, int start, int num)
    {
        if (num <= 0 || s == nullptr) return;
        const auto& src = s->buffer;
        const int len = src.getNumSamples();
        const int srcCh = src.getNumChannels();
        const bool loop = params.loop.load();
        for (auto& v : voices)
        {
            if (! v.active) continue;
            for (int i = start; i < start + num; ++i)
            {
                int idx = (int) v.pos;
                if (idx + 1 >= len)
                {
                    if (loop && len > 2) { v.pos = 0; idx = 0; }
                    else { v.active = false; break; }
                }
                const float frac = (float) (v.pos - idx);
                const float env = v.adsr.getNextSample() * v.gain;
                for (int ch = 0; ch < 2; ++ch)
                {
                    const float* d = src.getReadPointer (juce::jmin (ch, srcCh - 1));
                    out.getWritePointer (ch)[i] += env * (d[idx] + frac * (d[idx + 1] - d[idx]));
                }
                v.pos += v.rate;
                if (! v.adsr.isActive()) { v.active = false; break; }
            }
        }
    }

    SamplerParams& params;
    std::vector<Voice> voices;
    double sampleRate = 44100.0;
    unsigned rr = 0;
};

//==============================================================================
// Drum machine: 16 pads on notes 36..51, with a synthesised default kit.
//==============================================================================
struct DrumPad
{
    juce::File file;                              // empty = built-in sound
    std::shared_ptr<const AudioAsset> sample;     // swapped under the project lock
    std::atomic<float> level { 0.8f }, pan { 0.0f }, tune { 0.0f };
};

struct DrumParams
{
    static constexpr int numPads = 16;
    static constexpr int firstNote = 36;
    std::array<DrumPad, numPads> pads;
    std::atomic<float> level { 0.9f };

    static const char* defaultPadName (int i)
    {
        static const char* names[] = { "Kick", "Snare", "Closed Hat", "Open Hat", "Clap", "Low Tom", "High Tom", "Rim",
                                       "Kick 2", "Snare 2", "Shaker", "Cowbell", "Crash", "Ride", "Perc 1", "Perc 2" };
        return names[juce::jlimit (0, numPads - 1, i)];
    }
};

namespace DrumKit
{
    /** Synthesises the built-in kit once (44.1 kHz). */
    inline const std::array<std::shared_ptr<const AudioAsset>, DrumParams::numPads>& defaultKit()
    {
        static const auto kit = []
        {
            std::array<std::shared_ptr<const AudioAsset>, DrumParams::numPads> k;
            constexpr double sr = 44100.0;
            juce::Random rng (1234);
            auto make = [&] (double seconds, std::function<float (double t, int i)> fn)
            {
                const int n = (int) (seconds * sr);
                juce::AudioBuffer<float> b (1, n);
                for (int i = 0; i < n; ++i) b.setSample (0, i, fn (i / sr, i));
                return AssetCache::fromBuffer (std::move (b), sr);
            };
            auto sq = [] (double ph) { return std::fmod (ph, 1.0) < 0.5 ? 1.0 : -1.0; };
            auto noise = [&rng] { return rng.nextFloat() * 2.0f - 1.0f; };
            auto kick = [&] (double f0, double f1, double decay)
            {
                return make (0.6, [=] (double t, int)
                {
                    const double f = f1 + (f0 - f1) * std::exp (-t * 30.0);
                    const double phase = juce::MathConstants<double>::twoPi * (f1 * t + (f0 - f1) * (1.0 - std::exp (-t * 30.0)) / 30.0);
                    juce::ignoreUnused (f);
                    return (float) (std::sin (phase) * std::exp (-t * decay) * 0.95);
                });
            };
            float hpState = 0, lastN = 0;
            auto hatNoise = [&] () { const float x = noise(); hpState = 0.6f * (hpState + x - lastN); lastN = x; return hpState; };

            k[0] = kick (160.0, 48.0, 7.0);
            k[1] = make (0.35, [&] (double t, int) { return (float) ((0.5 * std::sin (juce::MathConstants<double>::twoPi * 190.0 * t) * std::exp (-t * 25.0)
                                                                    + 0.6 * noise() * std::exp (-t * 14.0)) * 0.8); });
            k[2] = make (0.09, [&] (double t, int) { return (float) (hatNoise() * std::exp (-t * 60.0) * 0.9); });
            k[3] = make (0.5,  [&] (double t, int) { return (float) (hatNoise() * std::exp (-t * 7.0) * 0.7); });
            k[4] = make (0.3,  [&] (double t, int)
            {
                const double env = (t < 0.03 ? std::exp (-std::fmod (t, 0.01) * 300.0) : std::exp (-(t - 0.03) * 18.0));
                return (float) (noise() * env * 0.8);
            });
            k[5] = kick (220.0, 90.0, 9.0);
            k[6] = kick (330.0, 150.0, 10.0);
            k[7] = make (0.06, [&] (double t, int) { return (float) ((std::sin (juce::MathConstants<double>::twoPi * 1700.0 * t) * 0.6 + noise() * 0.4) * std::exp (-t * 80.0)); });
            k[8] = kick (120.0, 40.0, 4.5);
            k[9] = make (0.25, [&] (double t, int) { return (float) ((0.4 * std::sin (juce::MathConstants<double>::twoPi * 240.0 * t) * std::exp (-t * 35.0)
                                                                    + 0.7 * hatNoise() * std::exp (-t * 20.0))); });
            k[10] = make (0.12, [&] (double t, int) { return (float) (hatNoise() * std::sin (juce::MathConstants<double>::pi * juce::jmin (1.0, t / 0.12)) * 0.6); });
            k[11] = make (0.3, [&] (double t, int) { return (float) ((sq (540.0 * t) + sq (800.0 * t)) * 0.25 * std::exp (-t * 12.0)); });
            k[12] = make (1.6, [&] (double t, int) { return (float) (hatNoise() * std::exp (-t * 2.2) * 0.6); });
            k[13] = make (1.2, [&] (double t, int) { return (float) ((hatNoise() * 0.3 + 0.25 * std::sin (juce::MathConstants<double>::twoPi * 3200.0 * t)) * std::exp (-t * 3.0)); });
            k[14] = make (0.2, [&] (double t, int) { return (float) (std::sin (juce::MathConstants<double>::twoPi * 600.0 * t) * std::exp (-t * 25.0) * 0.7); });
            k[15] = make (0.2, [&] (double t, int) { return (float) (std::sin (juce::MathConstants<double>::twoPi * 900.0 * t * (1.0 + 0.5 * std::exp (-t * 40.0))) * std::exp (-t * 22.0) * 0.6); });
            return k;
        }();
        return kit;
    }
}

class DrumMachine
{
public:
    explicit DrumMachine (DrumParams& p) : params (p) { voices.resize (24); }

    void prepare (double sr) { sampleRate = sr; allNotesOff(); }
    void allNotesOff()       { for (auto& v : voices) v.active = false; }

    void render (juce::AudioBuffer<float>& out, const juce::MidiBuffer& midi, int n,
                 const std::array<const AudioAsset*, DrumParams::numPads>& kit)
    {
        int pos = 0;
        for (const auto meta : midi)
        {
            renderVoices (out, pos, meta.samplePosition - pos);
            pos = juce::jmax (pos, meta.samplePosition);
            const auto m = meta.getMessage();
            if (m.isNoteOn())
                trigger (m.getNoteNumber() - DrumParams::firstNote, m.getFloatVelocity(), kit);
            else if (m.isAllNotesOff() || m.isAllSoundOff())
                allNotesOff();
        }
        renderVoices (out, pos, n - pos);
    }

private:
    struct Voice { bool active = false; int pad = 0; double pos = 0, rate = 1; float gl = 0, gr = 0; const AudioAsset* asset = nullptr; int fadeOut = -1; };

    void trigger (int pad, float velocity, const std::array<const AudioAsset*, DrumParams::numPads>& kit)
    {
        if (! juce::isPositiveAndBelow (pad, DrumParams::numPads)) return;
        if (pad == 2) // closed hat chokes open hat
            for (auto& v : voices) if (v.active && v.pad == 3 && v.fadeOut < 0) v.fadeOut = 64;

        auto* a = kit[(size_t) pad];
        if (a == nullptr) return;
        Voice* v = nullptr;
        for (auto& c : voices) if (! c.active) { v = &c; break; }
        if (v == nullptr) v = &voices[(size_t) (rr++ % voices.size())];
        auto& p = params.pads[(size_t) pad];
        const float g = velocity * p.level.load() * params.level.load();
        const float angle = (p.pan.load() + 1.0f) * juce::MathConstants<float>::pi * 0.25f;
        *v = { true, pad, 0.0, std::pow (2.0, p.tune.load() / 12.0) * a->sampleRate / sampleRate,
               g * std::cos (angle) * juce::MathConstants<float>::sqrt2, g * std::sin (angle) * juce::MathConstants<float>::sqrt2, a, -1 };
    }

    void renderVoices (juce::AudioBuffer<float>& out, int start, int num)
    {
        if (num <= 0) return;
        for (auto& v : voices)
        {
            if (! v.active) continue;
            const auto& src = v.asset->buffer;
            const int len = src.getNumSamples();
            const int srcCh = src.getNumChannels();
            for (int i = start; i < start + num; ++i)
            {
                const int idx = (int) v.pos;
                if (idx + 1 >= len || v.fadeOut == 0) { v.active = false; break; }
                float fade = 1.0f;
                if (v.fadeOut > 0) fade = (float) v.fadeOut-- / 64.0f;
                const float frac = (float) (v.pos - idx);
                const float* l = src.getReadPointer (0);
                const float* r = src.getReadPointer (juce::jmin (1, srcCh - 1));
                out.getWritePointer (0)[i] += fade * v.gl * (l[idx] + frac * (l[idx + 1] - l[idx]));
                out.getWritePointer (1)[i] += fade * v.gr * (r[idx] + frac * (r[idx + 1] - r[idx]));
                v.pos += v.rate;
            }
        }
    }

    DrumParams& params;
    std::vector<Voice> voices;
    double sampleRate = 44100.0;
    unsigned rr = 0;
};

/** General MIDI percussion names for the drum editor. */
inline juce::String gmDrumName (int note)
{
    static const char* names[] = { "Acoustic Bass Drum", "Bass Drum", "Side Stick", "Acoustic Snare", "Hand Clap", "Electric Snare",
                                   "Low Floor Tom", "Closed Hi-Hat", "High Floor Tom", "Pedal Hi-Hat", "Low Tom", "Open Hi-Hat",
                                   "Low-Mid Tom", "Hi-Mid Tom", "Crash Cymbal 1", "High Tom", "Ride Cymbal 1", "Chinese Cymbal",
                                   "Ride Bell", "Tambourine", "Splash Cymbal", "Cowbell", "Crash Cymbal 2", "Vibraslap",
                                   "Ride Cymbal 2", "Hi Bongo", "Low Bongo", "Mute Hi Conga", "Open Hi Conga", "Low Conga",
                                   "High Timbale", "Low Timbale", "High Agogo", "Low Agogo", "Cabasa", "Maracas", "Short Whistle",
                                   "Long Whistle", "Short Guiro", "Long Guiro", "Claves", "Hi Wood Block", "Low Wood Block",
                                   "Mute Cuica", "Open Cuica", "Mute Triangle", "Open Triangle" };
    if (note >= 35 && note <= 81) return names[note - 35];
    return juce::MidiMessage::getMidiNoteName (note, true, true, 4);
}
