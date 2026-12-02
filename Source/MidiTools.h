#pragma once

#include "Model.h"

/** Offline MIDI editing helpers (quantize, humanize, MIDI file export). */
namespace MidiTools
{
    inline void quantize (std::vector<Note>& notes, const std::vector<bool>* selection, double grid, float strength, bool ends)
    {
        if (grid <= 0) return;
        for (size_t i = 0; i < notes.size(); ++i)
        {
            if (selection != nullptr && (i >= selection->size() || ! (*selection)[i])) continue;
            auto& n = notes[i];
            const double target = std::round (n.start / grid) * grid;
            const double newStart = n.start + (target - n.start) * strength;
            if (ends)
            {
                const double end = n.start + n.length;
                const double qEnd = juce::jmax (target + grid, std::round (end / grid) * grid);
                n.length = juce::jmax (grid * 0.25, (end + (qEnd - end) * strength) - newStart);
            }
            n.start = juce::jmax (0.0, newStart);
        }
    }

    inline void humanize (std::vector<Note>& notes, const std::vector<bool>* selection, double timingBeats, float velocityAmount)
    {
        juce::Random rng;
        for (size_t i = 0; i < notes.size(); ++i)
        {
            if (selection != nullptr && (i >= selection->size() || ! (*selection)[i])) continue;
            auto& n = notes[i];
            n.start = juce::jmax (0.0, n.start + (rng.nextDouble() * 2.0 - 1.0) * timingBeats);
            n.velocity = juce::jlimit (0.05f, 1.0f, n.velocity + (rng.nextFloat() * 2.0f - 1.0f) * velocityAmount);
        }
    }

    /** With mpe = true every note goes on its own member channel (2..16) together with its expression. */
    inline void addClipToSequence (juce::MidiMessageSequence& seq, const Clip& c, double offsetBeats, int ticksPerBeat, int channel,
                                   bool mpe = false, float bendRange = 48.0f)
    {
        for (size_t k = 0; k < c.notes.size(); ++k)
        {
            auto& n = c.notes[k];
            if (n.start < 0 || n.start >= c.length) continue;
            const double s = (offsetBeats + n.start) * ticksPerBeat;
            const double e = (offsetBeats + juce::jmin (c.length, n.start + n.length)) * ticksPerBeat;
            const int ch = mpe ? 2 + (int) (k % 15) : channel;
            if (mpe)
            {
                seq.addEvent (juce::MidiMessage::pitchWheel (ch, 8192), s - 1);
                for (auto& x : n.expression)
                {
                    const double t = s + x.beat * ticksPerBeat;
                    if (t >= e) break;
                    if (x.type == NoteExpression::PitchBend)
                        seq.addEvent (juce::MidiMessage::pitchWheel (ch, juce::jlimit (0, 16383, 8192 + (int) (x.value / bendRange * 8192.0f))), juce::jmax (s - 1, t));
                    else if (x.type == NoteExpression::Pressure)
                        seq.addEvent (juce::MidiMessage::channelPressureChange (ch, juce::jlimit (0, 127, (int) (x.value * 127))), t);
                    else
                        seq.addEvent (juce::MidiMessage::controllerEvent (ch, 74, juce::jlimit (0, 127, (int) (x.value * 127))), t);
                }
            }
            seq.addEvent (juce::MidiMessage::noteOn (ch, n.pitch, juce::jlimit (0.01f, 1.0f, n.velocity)), s);
            seq.addEvent (juce::MidiMessage::noteOff (ch, n.pitch), e);
        }
        for (auto& e : c.cc)
        {
            const double t = (offsetBeats + e.beat) * ticksPerBeat;
            if (e.type == CCPoint::PitchBend)            seq.addEvent (juce::MidiMessage::pitchWheel (channel, (int) (e.value * 16383)), t);
            else if (e.type == CCPoint::ChannelPressure) seq.addEvent (juce::MidiMessage::channelPressureChange (channel, (int) (e.value * 127)), t);
            else                                         seq.addEvent (juce::MidiMessage::controllerEvent (channel, e.number, (int) (e.value * 127)), t);
        }
    }

    inline void addTempoTrack (juce::MidiFile& mf, const Project& p, int ticksPerBeat)
    {
        juce::MidiMessageSequence tempo;
        tempo.addEvent (juce::MidiMessage::tempoMetaEvent ((int) (60000000.0 / p.bpm.load())), 0);
        tempo.addEvent (juce::MidiMessage::timeSignatureMetaEvent (p.sigNum.load(), p.sigDen.load()), 0);
        for (auto& tc : p.tempoChanges)
            tempo.addEvent (juce::MidiMessage::tempoMetaEvent ((int) (60000000.0 / tc.bpm)), tc.beat * ticksPerBeat);
        for (auto& sc : p.sigChanges)
            tempo.addEvent (juce::MidiMessage::timeSignatureMetaEvent (sc.num, sc.den), p.barStart (sc.bar) * ticksPerBeat);
        tempo.updateMatchedPairs();
        mf.addTrack (tempo);
    }

    inline bool exportClip (const Project& p, const Clip& c, const juce::File& file)
    {
        constexpr int tpb = 960;
        juce::MidiFile mf;
        mf.setTicksPerQuarterNote (tpb);
        addTempoTrack (mf, p, tpb);
        juce::MidiMessageSequence seq;
        addClipToSequence (seq, c, 0.0, tpb, 1);
        seq.updateMatchedPairs();
        mf.addTrack (seq);
        file.deleteFile();
        juce::FileOutputStream out (file);
        return out.openedOk() && mf.writeTo (out);
    }

    inline bool exportProject (const Project& p, const juce::File& file)
    {
        constexpr int tpb = 960;
        juce::MidiFile mf;
        mf.setTicksPerQuarterNote (tpb);
        addTempoTrack (mf, p, tpb);
        int channel = 1;
        for (auto& t : p.tracks)
        {
            if (t->type != Track::Type::Midi) continue;
            juce::MidiMessageSequence seq;
            seq.addEvent (juce::MidiMessage::textMetaEvent (3, t->name), 0);
            const int ch = t->instrument.load() == (int) Track::Instrument::Drums ? 10 : channel;
            const bool mpe = t->mpe.load();
            for (auto& c : t->clips)
                if (c->type == Clip::Type::Midi && ! c->muted)
                    addClipToSequence (seq, *c, c->start, tpb, ch, mpe, t->bendRange.load());
            seq.updateMatchedPairs();
            mf.addTrack (seq);
            if (++channel == 10) ++channel;
            if (channel > 16) channel = 1;
        }
        file.deleteFile();
        juce::FileOutputStream out (file);
        return out.openedOk() && mf.writeTo (out);
    }
}
