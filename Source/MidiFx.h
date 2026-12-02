#pragma once

#include "Common.h"

//==============================================================================
namespace Scales
{
    inline const juce::StringArray& names()
    {
        static const juce::StringArray n { "Major", "Minor", "Dorian", "Phrygian", "Lydian", "Mixolydian", "Locrian",
                                           "Harmonic Minor", "Major Pentatonic", "Minor Pentatonic", "Blues", "Chromatic" };
        return n;
    }

    inline const std::vector<int>& intervals (int type)
    {
        static const std::vector<std::vector<int>> s {
            { 0, 2, 4, 5, 7, 9, 11 }, { 0, 2, 3, 5, 7, 8, 10 }, { 0, 2, 3, 5, 7, 9, 10 }, { 0, 1, 3, 5, 7, 8, 10 },
            { 0, 2, 4, 6, 7, 9, 11 }, { 0, 2, 4, 5, 7, 9, 10 }, { 0, 1, 3, 5, 6, 8, 10 }, { 0, 2, 3, 5, 7, 8, 11 },
            { 0, 2, 4, 7, 9 }, { 0, 3, 5, 7, 10 }, { 0, 3, 5, 6, 7, 10 }, { 0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11 } };
        return s[(size_t) juce::jlimit (0, (int) s.size() - 1, type)];
    }

    inline bool contains (int pitch, int root, int type)
    {
        const int pc = ((pitch - root) % 12 + 12) % 12;
        for (int i : intervals (type)) if (i == pc) return true;
        return false;
    }

    /** Moves a pitch to the nearest note in the scale (ties go down). */
    inline int snap (int pitch, int root, int type)
    {
        for (int d = 0; d < 12; ++d)
        {
            if (contains (pitch - d, root, type)) return juce::jlimit (0, 127, pitch - d);
            if (contains (pitch + d, root, type)) return juce::jlimit (0, 127, pitch + d);
        }
        return pitch;
    }

    inline const juce::StringArray& rootNames()
    {
        static const juce::StringArray n { "C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B" };
        return n;
    }
}

//==============================================================================
struct MidiFxParams
{
    enum ArpMode { Up = 0, Down, UpDown, Random, AsPlayed };
    enum ChordType { Major = 0, Minor, Maj7, Min7, Dom7, Sus2, Sus4, Power, Octave };

    std::atomic<bool>  arpOn      { false };
    std::atomic<int>   arpMode    { Up };
    std::atomic<float> arpRate    { 0.25f };   // beats per step
    std::atomic<int>   arpOctaves { 1 };
    std::atomic<float> arpGate    { 0.8f };

    std::atomic<bool>  chordOn    { false };
    std::atomic<int>   chordType  { Major };

    std::atomic<bool>  scaleOn    { false };
    std::atomic<int>   scaleRoot  { 0 };
    std::atomic<int>   scaleType  { 0 };

    bool anyOn() const { return arpOn.load() || chordOn.load() || scaleOn.load(); }

    static const juce::StringArray& chordNames()
    {
        static const juce::StringArray n { "Major", "Minor", "Maj7", "Min7", "Dom7", "Sus2", "Sus4", "Power (5th)", "Octave" };
        return n;
    }
    static std::vector<int> chordIntervals (int t)
    {
        switch (t)
        {
            case Major: return { 0, 4, 7 };      case Minor: return { 0, 3, 7 };
            case Maj7:  return { 0, 4, 7, 11 };  case Min7:  return { 0, 3, 7, 10 };
            case Dom7:  return { 0, 4, 7, 10 };  case Sus2:  return { 0, 2, 7 };
            case Sus4:  return { 0, 5, 7 };      case Power: return { 0, 7, 12 };
            default:    return { 0, 12 };
        }
    }
};

/** Real-time MIDI effect chain: scale lock -> chord -> arpeggiator. */
class MidiFxChain
{
public:
    MidiFxChain() { out.ensureSize (2048); temp.ensureSize (2048); reset(); }

    void reset()
    {
        numHeld = 0;
        sounding = -1;
        stepIndex = 0;
        freeBeat = 0;
        for (auto& m : scaleMap) m = -1;
        for (auto& c : chordCount) c = 0;
    }

    void process (juce::MidiBuffer& midi, int numSamples, double startBeat, double beatsPerSample, bool playing, const MidiFxParams& p)
    {
        if (! p.anyOn() && sounding < 0)
            return;

        // ---- scale + chord (event transforms) ----
        temp.clear();
        const bool scale = p.scaleOn.load(), chord = p.chordOn.load();
        const auto chordIv = MidiFxParams::chordIntervals (p.chordType.load());
        for (const auto meta : midi)
        {
            auto m = meta.getMessage();
            const int pos = meta.samplePosition;
            if (m.isNoteOn() || m.isNoteOff())
            {
                int pitch = m.getNoteNumber();
                if (m.isNoteOn())
                {
                    int mapped = scale ? Scales::snap (pitch, p.scaleRoot.load(), p.scaleType.load()) : pitch;
                    scaleMap[(size_t) pitch] = mapped;
                    pitch = mapped;
                }
                else
                {
                    if (scaleMap[(size_t) pitch] >= 0) pitch = scaleMap[(size_t) pitch];
                    scaleMap[(size_t) m.getNoteNumber()] = -1;
                }

                if (chord)
                {
                    for (int iv : chordIv)
                    {
                        int q = pitch + iv;
                        if (scale && iv != 0 && iv != 12) q = Scales::snap (q, p.scaleRoot.load(), p.scaleType.load());
                        if (q < 0 || q > 127) continue;
                        temp.addEvent (m.isNoteOn() ? juce::MidiMessage::noteOn (m.getChannel(), q, m.getVelocity())
                                                    : juce::MidiMessage::noteOff (m.getChannel(), q), pos);
                    }
                }
                else
                {
                    temp.addEvent (m.isNoteOn() ? juce::MidiMessage::noteOn (m.getChannel(), pitch, m.getVelocity())
                                                : juce::MidiMessage::noteOff (m.getChannel(), pitch), pos);
                }
            }
            else
            {
                temp.addEvent (m, pos);
            }
        }

        if (! p.arpOn.load())
        {
            if (sounding >= 0) // arp was just switched off
            {
                temp.addEvent (juce::MidiMessage::noteOff (1, sounding), 0);
                sounding = -1;
            }
            midi.swapWith (temp);
            return;
        }

        // ---- arpeggiator ----
        out.clear();
        const double rate = juce::jlimit (1.0 / 32.0, 4.0, (double) p.arpRate.load());
        const double gate = juce::jlimit (0.05, 1.0, (double) p.arpGate.load());
        const double base = playing ? startBeat : freeBeat;
        const double endBeat = base + numSamples * beatsPerSample;

        auto toSample = [&] (double beat) { return juce::jlimit (0, numSamples - 1, (int) ((beat - base) / beatsPerSample)); };

        // pending note-off from the previous block
        if (sounding >= 0 && offBeat < endBeat)
        {
            out.addEvent (juce::MidiMessage::noteOff (1, sounding), toSample (juce::jmax (base, offBeat)));
            sounding = -1;
        }

        auto it = temp.begin();
        double step = std::ceil (base / rate - 1.0e-9) * rate;
        for (;;)
        {
            const int stepSample = step < endBeat ? toSample (step) : numSamples;
            // consume held-note changes up to (and including) the step position
            while (it != temp.end() && (*it).samplePosition <= stepSample)
            {
                const auto meta = *it;
                const auto m = meta.getMessage();
                if (m.isNoteOn()) addHeld (m.getNoteNumber(), m.getVelocity());
                else if (m.isNoteOff()) removeHeld (m.getNoteNumber());
                else out.addEvent (m, meta.samplePosition);
                ++it;
            }
            if (step >= endBeat) break;

            if (numHeld > 0)
            {
                if (sounding >= 0) out.addEvent (juce::MidiMessage::noteOff (1, sounding), stepSample);
                const int pitch = nextArpNote (p);
                out.addEvent (juce::MidiMessage::noteOn (1, pitch, (juce::uint8) heldVel[0]), stepSample);
                sounding = pitch;
                offBeat = step + rate * gate;
                if (offBeat < endBeat)
                {
                    out.addEvent (juce::MidiMessage::noteOff (1, sounding), toSample (offBeat));
                    sounding = -1;
                }
            }
            else if (sounding >= 0)
            {
                out.addEvent (juce::MidiMessage::noteOff (1, sounding), stepSample);
                sounding = -1;
                stepIndex = 0;
            }
            step += rate;
        }

        freeBeat = playing ? 0.0 : endBeat;
        midi.swapWith (out);
    }

private:
    void addHeld (int pitch, int vel)
    {
        for (int i = 0; i < numHeld; ++i) if (held[i] == pitch) return;
        if (numHeld >= 32) return;
        held[numHeld] = pitch;
        heldVel[numHeld] = vel;
        order[numHeld] = orderCounter++;
        ++numHeld;
    }

    void removeHeld (int pitch)
    {
        for (int i = 0; i < numHeld; ++i)
            if (held[i] == pitch)
            {
                for (int j = i; j < numHeld - 1; ++j) { held[j] = held[j + 1]; heldVel[j] = heldVel[j + 1]; order[j] = order[j + 1]; }
                --numHeld;
                return;
            }
    }

    int nextArpNote (const MidiFxParams& p)
    {
        // build the sequence: sorted (or as played) across octaves
        int seq[128]; int n = 0;
        int sorted[32];
        for (int i = 0; i < numHeld; ++i) sorted[i] = i;
        const int mode = p.arpMode.load();
        if (mode == MidiFxParams::AsPlayed)
            std::sort (sorted, sorted + numHeld, [this] (int a, int b) { return order[a] < order[b]; });
        else
            std::sort (sorted, sorted + numHeld, [this] (int a, int b) { return held[a] < held[b]; });

        const int octaves = juce::jlimit (1, 4, p.arpOctaves.load());
        for (int o = 0; o < octaves; ++o)
            for (int i = 0; i < numHeld && n < 128; ++i)
                seq[n++] = juce::jlimit (0, 127, held[sorted[i]] + 12 * o);
        if (n == 0) return 60;

        int idx = 0;
        switch (mode)
        {
            case MidiFxParams::Down: idx = n - 1 - (stepIndex % n); break;
            case MidiFxParams::UpDown:
            {
                const int cycle = juce::jmax (1, 2 * n - 2);
                const int k = stepIndex % cycle;
                idx = k < n ? k : cycle - k;
                break;
            }
            case MidiFxParams::Random: idx = rng.nextInt (n); break;
            default: idx = stepIndex % n; break;
        }
        ++stepIndex;
        return seq[idx];
    }

    juce::MidiBuffer out, temp;
    int held[32] {}, heldVel[32] {}, order[32] {};
    int numHeld = 0, orderCounter = 0;
    int sounding = -1, stepIndex = 0;
    double offBeat = 0, freeBeat = 0;
    std::array<int, 128> scaleMap {};
    std::array<int, 128> chordCount {};
    juce::Random rng;
};
