// Unit + render regression tests, run with:  JuceDAW --selftest
#include "Daw.h"
#include "MidiTools.h"
#include "UI/Panels.h"
#include "ControlSurface.h"
#include "ClapHost.h"
#include "Video.h"
#include "LinkSync.h"
#include "PluginSandbox.h"
#include "Collaboration.h"
#include "UI/PianoRoll.h"
#include "UI/VideoView.h"
#include <iostream>

namespace
{
    std::unique_ptr<juce::AudioBuffer<float>> renderToBuffer (Daw& daw, AudioEngine::ExportOptions o, double& sampleRate)
    {
        auto file = juce::File::createTempFile (".wav");
        o.file = file;
        juce::String error;
        if (! daw.engine->exportAudio (o, {}, error)) { DBG (error); return nullptr; }
        juce::WavAudioFormat wav;
        std::unique_ptr<juce::AudioFormatReader> r (wav.createReaderFor (file.createInputStream().release(), true));
        if (r == nullptr) return nullptr;
        auto b = std::make_unique<juce::AudioBuffer<float>> ((int) r->numChannels, (int) r->lengthInSamples);
        r->read (b.get(), 0, (int) r->lengthInSamples, 0, true, true);
        sampleRate = r->sampleRate;
        if (juce::SystemStats::getEnvironmentVariable ("JUCEDAW_TEST_DEBUG", {}).isNotEmpty())
        {
            juce::String env;
            for (int i = 0; i + 4410 <= b->getNumSamples(); i += 4410) env << juce::String (b->getMagnitude (0, i, 4410), 3) << " ";
            std::cout << "envelope/100ms: " << env << std::endl;
        }
        r.reset();
        file.deleteFile();
        return b;
    }

    double estimateFrequency (const juce::AudioBuffer<float>& b, int start, int len, double sr)
    {
        int crossings = 0;
        const float* d = b.getReadPointer (0);
        for (int i = start + 1; i < start + len; ++i)
            if (d[i - 1] <= 0.0f && d[i] > 0.0f) ++crossings;
        return crossings / (len / sr);
    }

    Track& addSineTrack (Project& p, double noteStart, double noteLen, int pitch = 69)
    {
        auto* t = p.addTrack (Track::Type::Midi, "Sine");
        t->synthParams.waveform = SynthParams::Sine;
        t->synthParams.cutoff = 18000.0f;
        t->synthParams.detune = 0.0f;
        t->synthParams.attack = 0.001f;
        t->synthParams.release = 0.01f;
        t->synthParams.sustain = 1.0f;
        auto* c = p.addMidiClip (*t, 0.0, 8.0);
        c->notes.push_back ({ pitch, noteStart, noteLen, 1.0f });
        return *t;
    }
}

class DawTests final : public juce::UnitTest
{
public:
    DawTests() : juce::UnitTest ("JuceDAW", "DAW") {}

    void runTest() override
    {
        Daw daw;
        auto& p = *daw.project;
        p.clear();

        beginTest ("Tempo map");
        p.bpm = 120.0;
        expectWithinAbsoluteError (p.beatToSeconds (4.0), 2.0, 1.0e-9);
        p.setTempoChange (4.0, 60.0);
        expectWithinAbsoluteError (p.beatToSeconds (6.0), 2.0 + 2.0, 1.0e-9);
        expectWithinAbsoluteError (p.secondsToBeat (4.0), 6.0, 1.0e-9);
        expectWithinAbsoluteError (p.bpmAt (5.0), 60.0, 1.0e-9);
        expectWithinAbsoluteError (p.nextTempoChangeAfter (1.0), 4.0, 1.0e-9);
        p.removeTempoChange (4.0);
        expectWithinAbsoluteError (p.beatToSeconds (6.0), 3.0, 1.0e-9);

        beginTest ("Time signatures");
        p.setSignatureChange (2, 3, 4);   // bars 1-2 in 4/4, then 3/4
        expectWithinAbsoluteError (p.barStart (2), 8.0, 1.0e-9);
        expectWithinAbsoluteError (p.barStart (3), 11.0, 1.0e-9);
        expectEquals (p.barAt (9.5).bar, 2);
        expectEquals (p.barAt (11.5).num, 3);
        expectEquals (p.formatPosition (12.0), juce::String ("004.2.000"));
        p.setSignatureChange (4, 6, 8);   // 6/8 = 3 beats per bar
        expectWithinAbsoluteError (p.barAt (15.0).length, 3.0, 1.0e-9);
        p.removeSignatureChange (2);
        p.removeSignatureChange (4);
        expectWithinAbsoluteError (p.barStart (3), 12.0, 1.0e-9);

        beginTest ("Automation curves");
        AutomationLane lane ("vol");
        expect (lane.kind == AutomationLane::Kind::Builtin);
        lane.addPoint (0.0, 0.0f);
        lane.addPoint (4.0, 1.0f);
        expectWithinAbsoluteError (lane.valueAt (2.0), 0.5f, 1.0e-5f);
        expectWithinAbsoluteError (lane.valueAt (-1.0), 0.0f, 1.0e-6f);
        expectWithinAbsoluteError (lane.valueAt (9.0), 1.0f, 1.0e-6f);
        lane.points[0].curve = 0.8f;
        expect (lane.valueAt (2.0) < 0.5f);
        lane.removeRange (3.0, 5.0);
        expectEquals ((int) lane.points.size(), 1);
        AutomationLane plug ("plug.12.3");
        expect (plug.kind == AutomationLane::Kind::Plugin && plug.uid == 12 && plug.paramIndex == 3);

        beginTest ("Parameter normalisation");
        auto& cutoff = builtinParams()[(size_t) findBuiltinParam ("synth.cutoff")];
        expectWithinAbsoluteError (cutoff.fromNormalised (cutoff.toNormalised (1000.0f)), 1000.0f, 0.01f);

        beginTest ("Scales");
        expect (Scales::contains (64, 0, 0));
        expect (! Scales::contains (61, 0, 0));
        expectEquals (Scales::snap (61, 0, 0), 60);
        expectEquals (Scales::snap (66, 0, 0), 65);

        beginTest ("Quantize / humanize");
        std::vector<Note> notes { { 60, 0.1, 0.4, 0.8f }, { 62, 0.9, 0.3, 0.8f } };
        MidiTools::quantize (notes, nullptr, 0.5, 1.0f, false);
        expectWithinAbsoluteError (notes[0].start, 0.0, 1.0e-9);
        expectWithinAbsoluteError (notes[1].start, 1.0, 1.0e-9);
        std::vector<Note> half { { 60, 0.2, 0.4, 0.8f } };
        MidiTools::quantize (half, nullptr, 0.5, 0.5f, false);
        expectWithinAbsoluteError (half[0].start, 0.1, 1.0e-9);

        beginTest ("Arpeggiator");
        {
            MidiFxParams fxp;
            fxp.arpOn = true;
            fxp.arpRate = 0.25f;
            MidiFxChain chain;
            juce::MidiBuffer m;
            m.addEvent (juce::MidiMessage::noteOn (1, 60, (juce::uint8) 100), 0);
            m.addEvent (juce::MidiMessage::noteOn (1, 64, (juce::uint8) 100), 0);
            m.addEvent (juce::MidiMessage::noteOn (1, 67, (juce::uint8) 100), 0);
            const double bps = 2.0 / 44100.0;   // 120 bpm
            chain.process (m, 22050, 0.0, bps, true, fxp);   // one beat = 4 steps
            std::vector<int> ons;
            for (const auto meta : m) if (meta.getMessage().isNoteOn()) ons.push_back (meta.getMessage().getNoteNumber());
            expectEquals ((int) ons.size(), 4);
            if (ons.size() == 4) { expectEquals (ons[0], 60); expectEquals (ons[1], 64); expectEquals (ons[2], 67); expectEquals (ons[3], 60); }
        }

        beginTest ("Chord + scale MIDI fx");
        {
            MidiFxParams fxp;
            fxp.chordOn = true;
            fxp.chordType = MidiFxParams::Minor;
            MidiFxChain chain;
            juce::MidiBuffer m;
            m.addEvent (juce::MidiMessage::noteOn (1, 57, (juce::uint8) 100), 0);
            chain.process (m, 512, 0.0, 1.0e-4, true, fxp);
            int count = 0;
            for (const auto meta : m) if (meta.getMessage().isNoteOn()) ++count;
            expectEquals (count, 3);
        }

        beginTest ("Time-stretch length");
        {
            juce::AudioBuffer<float> b (1, 44100);
            for (int i = 0; i < b.getNumSamples(); ++i) b.setSample (0, i, std::sin (i * 0.05f));
            auto s = AudioOps::timeStretch (b, 1.5);
            expectEquals (s.getNumSamples(), (int) std::ceil (44100 * 1.5));
            auto r = AudioOps::resample (b, 2.0);
            expect (std::abs (r.getNumSamples() - 22050) < 8);
        }

        beginTest ("Delay compensation line");
        {
            CompDelay d;
            d.prepare (1024, 64);
            d.setDelay (10, 64);
            float l[64] {}, r[64] {};
            l[0] = 1.0f; r[0] = 1.0f;
            d.process (l, r, 64);
            expectEquals (l[10], 1.0f);
            expectEquals (l[0], 0.0f);
        }

        beginTest ("Routing graph");
        {
            p.clear();
            auto* a = p.addTrack (Track::Type::Audio, "A");
            auto* bus = p.addTrack (Track::Type::Bus, "Bus");
            auto* bus2 = p.addTrack (Track::Type::Bus, "Bus2");
            p.moveTrack (a->id, 2);
            expect (p.setOutput (*a, bus->id));
            expect (p.setOutput (*bus, bus2->id));
            expect (! p.setOutput (*bus2, bus->id));   // would create a cycle
            expect (p.addSend (*a, bus2->id));
            auto idx = [&] (Track* t) { return (int) (std::find (p.renderOrder.begin(), p.renderOrder.end(), t) - p.renderOrder.begin()); };
            expect (idx (a) < idx (bus));
            expect (idx (bus) < idx (bus2));
            bus->collapsed = true;
            expect (! p.isTrackVisible (*a));
        }

        beginTest ("Render: 440 Hz sine");
        {
            p.clear();
            p.bpm = 120.0;
            addSineTrack (p, 0.0, 4.0);
            AudioEngine::ExportOptions o;
            o.sampleRate = 44100.0; o.startBeat = 0; o.endBeat = 4.0; o.tailSeconds = 0.5; o.bitDepth = 24;
            double sr = 0;
            auto b = renderToBuffer (daw, o, sr);
            expect (b != nullptr);
            if (b != nullptr)
            {
                const double f = estimateFrequency (*b, 4410, 44100, sr);
                expectWithinAbsoluteError (f, 440.0, 2.0);
                expect (b->getRMSLevel (0, 4410, 44100) > 0.01f);
                expect (b->getMagnitude (0, (int) (2.3 * sr), 1000) < 1.0e-4f);   // silent after the note + tail
            }
        }

        beginTest ("Render: tempo change moves notes");
        {
            p.clear();
            p.bpm = 120.0;
            p.setTempoChange (2.0, 60.0);
            addSineTrack (p, 3.0, 1.0);   // starts at beat 3 = 1 s + 1 s = 2 s
            AudioEngine::ExportOptions o;
            o.sampleRate = 44100.0; o.endBeat = 4.0; o.tailSeconds = 0.2;
            double sr = 0;
            if (auto b = renderToBuffer (daw, o, sr))
            {
                expect (b->getMagnitude (0, (int) (1.0 * sr), (int) (0.9 * sr)) < 1.0e-4f);
                expect (b->getMagnitude (0, (int) (2.05 * sr), (int) (0.5 * sr)) > 0.01f);
            }
        }

        beginTest ("Render: bus routing, sends and solo");
        {
            p.clear();
            p.bpm = 120.0;
            auto& t = addSineTrack (p, 0.0, 2.0);
            auto* bus = p.addTrack (Track::Type::Bus, "Bus");
            p.setOutput (t, bus->id);
            bus->volume = 0.0f;
            AudioEngine::ExportOptions o;
            o.sampleRate = 44100.0; o.endBeat = 2.0; o.tailSeconds = 0.1;
            double sr = 0;
            if (auto b = renderToBuffer (daw, o, sr))
                expect (b->getMagnitude (0, 0, b->getNumSamples()) < 1.0e-4f, "bus at zero volume should silence its input");

            bus->volume = 0.8f;
            auto* other = p.addTrack (Track::Type::Midi, "Other");
            other->solo = true;   // soloing an empty track silences the routed sine
            if (auto b = renderToBuffer (daw, o, sr))
                expect (b->getMagnitude (0, 0, b->getNumSamples()) < 1.0e-4f, "solo should mute other tracks");
            other->solo = false;
            t.solo = true;         // soloing the source keeps its bus audible
            if (auto b = renderToBuffer (daw, o, sr))
                expect (b->getMagnitude (0, 0, b->getNumSamples()) > 0.01f, "solo should keep the downstream bus");
            t.solo = false;

            // send to a second bus while the main output is muted at the bus
            auto* fxBus = p.addTrack (Track::Type::Bus, "FX");
            bus->volume = 0.0f;
            p.addSend (t, fxBus->id);
            t.findSend (fxBus->id)->level = 1.0f;
            if (auto b = renderToBuffer (daw, o, sr))
                expect (b->getMagnitude (0, 0, b->getNumSamples()) > 0.01f, "send should reach the FX bus");
        }

        beginTest ("Render: automation");
        {
            p.clear();
            p.bpm = 120.0;
            auto& t = addSineTrack (p, 0.0, 8.0);
            auto& volLane = p.getOrCreateLane (t, "vol");
            volLane.addPoint (0.0, 0.0f);
            volLane.addPoint (3.99, 0.0f);
            volLane.addPoint (4.0, 0.6f);
            AudioEngine::ExportOptions o;
            o.sampleRate = 44100.0; o.endBeat = 8.0; o.tailSeconds = 0.1;
            double sr = 0;
            if (auto b = renderToBuffer (daw, o, sr))
            {
                expect (b->getMagnitude (0, (int) (0.1 * sr), (int) (1.7 * sr)) < 1.0e-3f, "volume automated to zero");
                expect (b->getMagnitude (0, (int) (2.2 * sr), (int) (1.0 * sr)) > 0.01f, "volume automated up");
            }
        }

        beginTest ("Render: drum machine + capture (freeze)");
        {
            p.clear();
            p.bpm = 120.0;
            auto* t = p.addTrack (Track::Type::Midi, "Drums");
            t->instrument = (int) Track::Instrument::Drums;
            auto* c = p.addMidiClip (*t, 0.0, 4.0);
            c->notes.push_back ({ 36, 0.0, 0.25, 1.0f });
            c->notes.push_back ({ 38, 1.0, 0.25, 1.0f });
            t->volume = 0.0f;   // capture is pre-fader, so this must not matter
            AudioEngine::ExportOptions o;
            o.sampleRate = 44100.0; o.endBeat = 4.0; o.tailSeconds = 0.0;
            o.captureTrack = t->id;
            double sr = 0;
            if (auto b = renderToBuffer (daw, o, sr))
            {
                expect (b->getMagnitude (0, 0, (int) (0.2 * sr)) > 0.1f, "kick should sound");
                expect (b->getMagnitude (0, (int) (0.5 * sr), (int) (0.3 * sr)) > 0.01f, "snare should sound");
            }
        }

        beginTest ("Save / load round trip");
        {
            p.clear();
            p.bpm = 97.0;
            p.setTempoChange (8.0, 140.0);
            p.setSignatureChange (1, 7, 8);
            p.addMarker (4.0, "Verse");
            auto& t = addSineTrack (p, 0.5, 1.0, 60);
            t.instrument = (int) Track::Instrument::Sampler;
            t.fxParams.eqOn = true;
            t.fxParams.order = (1u) | (0u << 3) | (2u << 6) | (3u << 9) | (4u << 12) | (5u << 15) | (6u << 18);
            p.getOrCreateLane (t, "pan").addPoint (2.0, 0.25f);
            t.clips.front()->cc.push_back ({ 1.0, CCPoint::Controller, 74, 0.5f });
            auto* bus = p.addTrack (Track::Type::Bus, "Verb");
            p.addSend (t, bus->id);
            auto f = juce::File::createTempFile (".jdaw");
            expect (p.saveTo (f));
            juce::String err;
            expect (p.loadFrom (f, err));
            expectWithinAbsoluteError (p.bpm.load(), 97.0, 1.0e-9);
            expectEquals ((int) p.tempoChanges.size(), 1);
            expectEquals ((int) p.sigChanges.size(), 1);
            expectEquals ((int) p.markers.size(), 1);
            expectEquals ((int) p.tracks.size(), 2);
            auto& t2 = *p.tracks.front();
            expectEquals (t2.instrument.load(), (int) Track::Instrument::Sampler);
            expect (t2.fxParams.eqOn.load());
            expectEquals (t2.fxParams.moduleAt (0), (int) FxParams::EQ);
            expect (t2.findLane ("pan") != nullptr && t2.findLane ("pan")->points.size() == 1);
            expectEquals ((int) t2.clips.front()->cc.size(), 1);
            expectEquals ((int) t2.sends.size(), 1);
            f.deleteFile();
        }

        beginTest ("Undo / redo");
        {
            p.clear();
            daw.clearHistory();
            daw.snapshot ("Add Track");
            p.addTrack (Track::Type::Midi, "One");
            daw.snapshot ("Add Track");
            p.addTrack (Track::Type::Midi, "Two");
            expectEquals ((int) p.tracks.size(), 2);
            daw.undo();
            expectEquals ((int) p.tracks.size(), 1);
            daw.undo();
            expectEquals ((int) p.tracks.size(), 0);
            daw.redo();
            expectEquals ((int) p.tracks.size(), 1);
            expectEquals (daw.getUndoNames().size(), 1);
        }

        beginTest ("Range editing");
        {
            p.clear();
            auto* t = p.addTrack (Track::Type::Midi, "M");
            p.addMidiClip (*t, 0.0, 8.0);
            p.addMidiClip (*t, 12.0, 4.0);
            p.insertTime (4.0, 2.0);
            expectEquals ((int) t->clips.size(), 3);   // the first clip was split
            double maxStart = 0;
            for (auto& c : t->clips) maxStart = juce::jmax (maxStart, c->start);
            expectWithinAbsoluteError (maxStart, 14.0, 1.0e-9);
            p.deleteTime (4.0, 6.0);
            maxStart = 0;
            for (auto& c : t->clips) maxStart = juce::jmax (maxStart, c->start);
            expectWithinAbsoluteError (maxStart, 12.0, 1.0e-9);
        }

        beginTest ("MIDI export");
        {
            p.clear();
            auto& t = addSineTrack (p, 0.0, 1.0, 64);
            auto f = juce::File::createTempFile (".mid");
            expect (MidiTools::exportProject (p, f));
            auto* t2 = p.addTrack (Track::Type::Midi, "Imported");
            juce::String err;
            auto* c = p.addMidiFileClip (*t2, f, 0.0, &err);
            expect (c != nullptr && c->notes.size() == 1 && c->notes[0].pitch == 64);
            juce::ignoreUnused (t);
            f.deleteFile();
        }

        beginTest ("Script console");
        {
            p.clear();
            ScriptConsole console (daw);
            console.run();   // runs the built-in example script
            expectEquals ((int) p.tracks.size(), 1);
            if (! p.tracks.empty() && ! p.tracks.front()->clips.empty())
                expectEquals ((int) p.tracks.front()->clips.front()->notes.size(), 32);
        }

        p.clear();
    }
};


//==============================================================================
/** Tests for MPE, session slots, control surfaces, CLAP hosting, video and Link. */
class ExtensionTests final : public juce::UnitTest
{
public:
    ExtensionTests() : juce::UnitTest ("JuceDAW extensions", "DAW") {}

    void runTest() override
    {
        Daw daw;
        auto& p = *daw.project;
        p.clear();

        beginTest ("MPE: per-note pitch bend");
        {
            p.bpm = 120.0;
            auto& t = addSineTrack (p, 0.0, 4.0);
            t.mpe = true;
            t.bendRange = 48.0f;
            t.clips.front()->notes.front().expression.push_back ({ 0.0, NoteExpression::PitchBend, 12.0f });   // up an octave
            p.changed();
            AudioEngine::ExportOptions o;
            o.sampleRate = 44100.0; o.endBeat = 4.0; o.tailSeconds = 0.2;
            double sr = 0;
            auto b = renderToBuffer (daw, o, sr);
            expect (b != nullptr);
            if (b != nullptr) expectWithinAbsoluteError (estimateFrequency (*b, 8820, 44100, sr), 880.0, 4.0);
        }

        beginTest ("Piano roll draws MPE expression");
        {
            auto& t = *p.tracks.back();
            auto* c = t.clips.front().get();
            c->notes.front().expression.push_back ({ 2.0, NoteExpression::PitchBend, -7.0f });
            daw.selectClip (c->id);
            PianoRoll roll (daw);
            roll.setSize (1100, 600);
            roll.lane.target = (int) ControllerLane::targets().size() - 3;   // "MPE: Note Pitch Bend"
            auto img = roll.createComponentSnapshot (roll.getLocalBounds());
            // the lane shows a bent curve: pixels in the lower half of the lane carry the clip colour
            const int laneTop = roll.getHeight() - PianoRoll::laneHeight;
            int coloured = 0;
            for (int y = laneTop + PianoRoll::laneHeight / 2 + 4; y < roll.getHeight() - 2; ++y)
                for (int x = PianoRoll::keyWidth; x < roll.getWidth() - 20; ++x)
                    if (img.getPixelAt (x, y).getSaturation() > 0.3f) ++coloured;
            expect (coloured > 20);
            const auto out = juce::SystemStats::getEnvironmentVariable ("JUCEDAW_TEST_SNAPSHOTS", {});
            if (out.isNotEmpty())
            {
                juce::FileOutputStream os (juce::File (out).getChildFile ("mpe-lane.png"));
                os.setPosition (0); os.truncate();
                juce::PNGImageFormat().writeImageToStream (img, os);
            }
            daw.selectClip (0);
        }

        beginTest ("Session slot from an arrangement clip");
        {
            p.clear();
            auto* t = p.addTrack (Track::Type::Midi, "T");
            auto* c = p.addMidiClip (*t, 8.0, 4.0);
            c->notes.push_back ({ 60, 1.0, 1.0, 0.8f });
            auto copy = cloneClip (*c);
            auto* slot = p.setSlotClip (*t, 2, std::move (copy));
            expect (slot != nullptr && std::abs (slot->start) < 1.0e-9 && slot->notes.size() == 1 && slot->id != c->id);
            expect (t->slots.size() >= 3 && t->slots[2].get() == slot);
            expect (p.findClip (slot->id) == slot);
        }

        beginTest ("Control surface: Mackie protocol");
        {
            p.clear();
            for (int i = 0; i < 10; ++i) p.addTrack (Track::Type::Midi, "Track " + juce::String (i + 1));
            ControlSurface cs (daw);
            juce::String error;
            expect (cs.configure (ControlSurface::Mackie, {}, {}, error));
            std::vector<juce::MidiMessage> sent;
            cs.onSend = [&] (const juce::MidiMessage& m) { sent.push_back (m); };

            // fader 1 to 0 dB, fader 2 to the bottom
            const int zeroDb = juce::roundToInt (ControlSurface::gainToFader (1.0f) * 16383.0f);
            cs.handleMessage (juce::MidiMessage::pitchWheel (1, zeroDb));
            cs.handleMessage (juce::MidiMessage::pitchWheel (2, 0));
            expectWithinAbsoluteError (p.tracks[0]->volume.load(), 1.0f, 0.01f);
            expectWithinAbsoluteError (p.tracks[1]->volume.load(), 0.0f, 1.0e-6f);
            // master fader (channel 9)
            cs.handleMessage (juce::MidiMessage::pitchWheel (9, zeroDb));
            expectWithinAbsoluteError (p.masterVolume.load(), 1.0f, 0.01f);
            // mute strip 3, solo strip 4, select strip 2
            cs.handleMessage (juce::MidiMessage::noteOn (1, 0x10 + 2, (juce::uint8) 127));
            cs.handleMessage (juce::MidiMessage::noteOn (1, 0x08 + 3, (juce::uint8) 127));
            cs.handleMessage (juce::MidiMessage::noteOn (1, 0x18 + 1, (juce::uint8) 127));
            expect (p.tracks[2]->mute.load() && p.tracks[3]->solo.load());
            expect (daw.selectedTrack == p.tracks[1]->id);
            // V-pot 1: two clicks counter-clockwise
            cs.handleMessage (juce::MidiMessage::controllerEvent (1, 0x10, 0x42));
            expectWithinAbsoluteError (p.tracks[0]->pan.load(), -0.04f, 1.0e-4f);

            cs.updateFeedback();
            bool lcdHasName = false, muteLed = false, faderSent = false;
            for (auto& m : sent)
            {
                if (m.isSysEx() && juce::String ((const char*) m.getSysExData() + 6, 56).contains ("Track ")) lcdHasName = true;
                if (m.isNoteOn() && m.getNoteNumber() == 0x12 && m.getVelocity() == 127) muteLed = true;
                if (m.isPitchWheel() && m.getChannel() == 3) faderSent = true;   // strip 3 wasn't moved by hand, so its motor fader is set
            }
            expect (lcdHasName);
            expect (muteLed);
            expect (faderSent);
            // the strip under the user's hand is not echoed back
            for (auto& m : sent) expect (! (m.isPitchWheel() && m.getChannel() == 1));

            // bank right moves the strips to tracks 9 and 10
            cs.handleMessage (juce::MidiMessage::noteOn (1, 0x2F, (juce::uint8) 127));
            expectEquals (cs.getBankOffset(), 8);
            cs.handleMessage (juce::MidiMessage::noteOn (1, 0x10, (juce::uint8) 127));
            expect (p.tracks[8]->mute.load());

            // transport: play / stop
            cs.handleMessage (juce::MidiMessage::noteOn (1, 0x5E, (juce::uint8) 127));
            expect (daw.engine->isPlaying());
            cs.handleMessage (juce::MidiMessage::noteOn (1, 0x5D, (juce::uint8) 127));
            expect (! daw.engine->isPlaying());
        }

        beginTest ("Control surface: HUI protocol");
        {
            p.clear();
            for (int i = 0; i < 3; ++i) p.addTrack (Track::Type::Midi);
            ControlSurface cs (daw);
            juce::String error;
            expect (cs.configure (ControlSurface::Hui, {}, {}, error));
            const int zeroDb = juce::roundToInt (ControlSurface::gainToFader (1.0f) * 16383.0f);
            cs.handleMessage (juce::MidiMessage::controllerEvent (1, 0x01, (zeroDb >> 7) & 0x7F));
            cs.handleMessage (juce::MidiMessage::controllerEvent (1, 0x21, zeroDb & 0x7F));
            expectWithinAbsoluteError (p.tracks[1]->volume.load(), 1.0f, 0.01f);
            cs.handleMessage (juce::MidiMessage::controllerEvent (1, 0x0F, 2));          // zone: strip 3
            cs.handleMessage (juce::MidiMessage::controllerEvent (1, 0x2F, 0x40 | 2));   // port: mute, pressed
            expect (p.tracks[2]->mute.load());
        }

       #if JUCEDAW_HAS_CLAP
        beginTest ("CLAP hosting");
        {
            p.clear();
            const auto clapFile = juce::File::getSpecialLocation (juce::File::currentExecutableFile).getSiblingFile ("JuceDAWTest.clap");
            expect (clapFile.existsAsFile(), "test plugin missing: " + clapFile.getFullPathName());
            ClapPluginFormat format;
            juce::OwnedArray<juce::PluginDescription> found;
            format.findAllTypesForFile (found, clapFile.getFullPathName());
            expectEquals (found.size(), 1);
            if (found.size() == 1)
            {
                auto& desc = *found[0];
                expectEquals (desc.name, juce::String ("JuceDAW Test Gain"));
                expectEquals (desc.numInputChannels, 2);
                expectEquals (desc.pluginFormatName, juce::String ("CLAP"));

                juce::String error;
                auto inst = daw.plugins->createInstance (desc, 44100.0, 512, error);
                expect (inst != nullptr, error);
                if (inst != nullptr)
                {
                    juce::AudioBuffer<float> buf (2, 512);
                    juce::MidiBuffer midi;
                    auto fill = [&] { for (int ch = 0; ch < 2; ++ch) juce::FloatVectorOperations::fill (buf.getWritePointer (ch), 0.5f, 512); };
                    fill();
                    inst->processBlock (buf, midi);
                    expectWithinAbsoluteError (buf.getSample (1, 100), 0.5f, 1.0e-6f);

                    auto params = inst->getParameters();
                    expectEquals (params.size(), 1);
                    if (params.size() == 1)
                    {
                        expectEquals (params[0]->getName (32), juce::String ("Gain"));
                        params[0]->setValueNotifyingHost (0.25f);   // 0.5x
                        expectEquals (params[0]->getText (0.25f, 16), juce::String ("0.50x"));
                        fill();
                        inst->processBlock (buf, midi);
                        expectWithinAbsoluteError (buf.getSample (0, 100), 0.25f, 1.0e-6f);

                        // state round trip
                        juce::MemoryBlock state;
                        inst->getStateInformation (state);
                        params[0]->setValueNotifyingHost (1.0f);
                        inst->setStateInformation (state.getData(), (int) state.getSize());
                        expectWithinAbsoluteError (params[0]->getValue(), 0.25f, 1.0e-6f);
                        params[0]->setValueNotifyingHost (0.5f);   // back to 1x
                    }

                    // notes reach the plugin as CLAP note events
                    buf.clear();
                    midi.addEvent (juce::MidiMessage::noteOn (1, 69, (juce::uint8) 100), 0);
                    inst->processBlock (buf, midi);
                    buf.clear();
                    juce::AudioBuffer<float> longBuf (2, 44100);
                    for (int pos = 0; pos < 44100; pos += 441)
                    {
                        juce::AudioBuffer<float> chunk (2, 441);
                        chunk.clear();
                        juce::MidiBuffer none;
                        inst->processBlock (chunk, none);
                        longBuf.copyFrom (0, pos, chunk, 0, 0, 441);
                    }
                    expectWithinAbsoluteError (estimateFrequency (longBuf, 0, 44100, 44100.0), 440.0, 2.0);
                }

                beginTest ("Out-of-process plugin scan");
                {
                    auto scanner = PluginSandbox::createOutOfProcessScanner();
                    juce::OwnedArray<juce::PluginDescription> viaWorker;
                    expect (scanner->findPluginTypesFor (format, viaWorker, clapFile.getFullPathName()));
                    expect (viaWorker.size() == 1 && viaWorker[0]->name == desc.name && viaWorker[0]->uniqueId == desc.uniqueId);
                    scanner->scanFinished();
                }

                beginTest ("Sandboxed plugin (separate process)");
                {
                    juce::String err;
                    auto sb = daw.plugins->createInstance (desc, 44100.0, 512, err, true);
                    expect (sb != nullptr, err);
                    if (sb != nullptr)
                    {
                        expect (PluginSandbox::isSandboxed (*sb));
                        expectEquals (sb->getTotalNumInputChannels(), 2);
                        juce::AudioBuffer<float> buf (2, 512);
                        juce::MidiBuffer midi;
                        auto run = [&] (float in)
                        {
                            for (int ch = 0; ch < 2; ++ch) juce::FloatVectorOperations::fill (buf.getWritePointer (ch), in, 512);
                            sb->processBlock (buf, midi);
                        };
                        run (0.5f);
                        expectWithinAbsoluteError (buf.getSample (0, 10), 0.5f, 1.0e-6f);
                        auto params = sb->getParameters();
                        expectEquals (params.size(), 1);
                        if (params.size() == 1)
                        {
                            expectEquals (params[0]->getText (0.25f, 16), juce::String ("0.50x"));   // text comes from the worker
                            params[0]->setValueNotifyingHost (0.25f);
                            run (0.5f);
                            expectWithinAbsoluteError (buf.getSample (1, 10), 0.25f, 1.0e-6f);
                        }
                        juce::MemoryBlock st;
                        sb->getStateInformation (st);
                        expect (st.getSize() == sizeof (double));

                        // crash the plugin: the DAW keeps running, the proxy goes silent
                        midi.addEvent (juce::MidiMessage::noteOn (1, 0, (juce::uint8) 100), 0);
                        run (0.5f);
                        midi.clear();
                        bool crashed = false;
                        const auto t0 = juce::Time::getMillisecondCounter();
                        for (int i = 0; i < 1000 && ! crashed; ++i) { juce::Thread::sleep (20); PluginSandbox::isSandboxed (*sb, &crashed); }
                        logMessage ("crash detected after " + juce::String ((int) (juce::Time::getMillisecondCounter() - t0)) + " ms");
                        expect (crashed);
                        run (0.5f);
                        expectWithinAbsoluteError (buf.getMagnitude (0, 512), 0.0f, 1.0e-9f);

                        // restart: same gain as before the crash
                        expect (PluginSandbox::restartSandboxed (*sb));
                        PluginSandbox::isSandboxed (*sb, &crashed);
                        expect (! crashed);
                        run (0.5f);
                        expectWithinAbsoluteError (buf.getSample (0, 10), 0.25f, 1.0e-6f);
                    }
                }

                // as an insert on a track, through the engine
                auto* t = p.addTrack (Track::Type::Midi, "CLAP");
                auto* c = p.addMidiClip (*t, 0.0, 4.0);
                c->notes.push_back ({ 69, 0.0, 2.0, 1.0f });
                t->synthParams.sustain = 0.0f;   // silence the built-in synth: only the plugin's sine remains
                t->synthParams.decay = 0.001f;
                expect (p.addPlugin (*t, desc, error), error);
                AudioEngine::ExportOptions o;
                o.sampleRate = 44100.0; o.endBeat = 4.0; o.tailSeconds = 0.1;
                double sr = 0;
                auto b = renderToBuffer (daw, o, sr);
                expect (b != nullptr && b->getRMSLevel (0, 22050, 22050) > 0.05f);
            }
        }
       #endif

        if (Video::toolsAvailable())
        {
            beginTest ("Video: probe, decode, thumbnails, audio, mux");
            auto dir = juce::File::createTempFile ("jdaw-video");
            dir.createDirectory();
            auto video = dir.getChildFile ("clip.mp4");
            int code = -1;
            Video::run ({ "ffmpeg", "-v", "error", "-y", "-f", "lavfi", "-i", "testsrc2=size=320x240:rate=25:duration=3",
                          "-f", "lavfi", "-i", "sine=frequency=500:duration=3", "-c:v", "libx264", "-pix_fmt", "yuv420p",
                          "-c:a", "aac", video.getFullPathName() }, 60000, &code);
            expect (code == 0 && video.existsAsFile());

            Video::Info info;
            juce::String error;
            expect (Video::probe (video, info, error), error);
            expectEquals (info.width, 320);
            expectEquals (info.height, 240);
            expectWithinAbsoluteError (info.fps, 25.0, 0.01);
            expectWithinAbsoluteError (info.duration, 3.0, 0.1);
            expect (info.hasAudio);

            VideoDecoder decoder;
            expect (decoder.open (video, 160, error), error);
            decoder.requestTime (1.0);
            double t = -1;
            for (int i = 0; i < 300 && std::abs (t - 1.0) > 0.021; ++i)
            {
                juce::Thread::sleep (10);
                decoder.getFrame (&t);
            }
            expectWithinAbsoluteError (t, 1.0, 0.021);
            expectEquals (decoder.getFrame().getWidth(), 160);
            decoder.requestTime (0.2);   // backwards: forces a seek
            for (int i = 0; i < 300 && std::abs (t - 0.2) > 0.021; ++i)
            {
                juce::Thread::sleep (10);
                decoder.getFrame (&t);
            }
            expectWithinAbsoluteError (t, 0.2, 0.021);
            decoder.close();

            expectEquals ((int) Video::thumbnails (video, info, 6, 40).size(), 6);
            auto wav = dir.getChildFile ("a.wav");
            expect (Video::extractAudio (video, wav, error), error);
            auto out = dir.getChildFile ("mixed.mp4");
            expect (Video::muxWithAudio (video, wav, 0.5, out, error), error);
            Video::Info outInfo;
            expect (Video::probe (out, outInfo, error) && outInfo.hasAudio);
            dir.deleteRecursively();
        }
        else
            logMessage ("ffmpeg not found: video tests skipped");

        beginTest ("Collaboration over TCP");
        {
            Daw other;
            auto& p2 = *other.project;
            p.clear();
            p2.clear();
            auto* drums = p.addTrack (Track::Type::Midi, "Drums");
            p.addMidiClip (*drums, 0.0, 4.0)->notes.push_back ({ 36, 0.0, 0.5, 1.0f });
            p.changed();

            Collaboration host (daw), guest (other);
            const int port = 39000 + juce::Random::getSystemRandom().nextInt (2000);
            juce::String error;
            expect (host.host (port, "Ana", error), error);
            expect (guest.join ("127.0.0.1", port, "Ben", error), error);
            auto pumpUntil = [&] (std::function<bool()> done)
            {
                for (int i = 0; i < 300 && ! done(); ++i) { host.pump(); guest.pump(); juce::Thread::sleep (10); }
                return done();
            };
            expect (pumpUntil ([&] { return guest.isJoined(); }), "guest never joined");
            expect (p2.tracks.size() == 1 && p2.tracks[0]->name == "Drums" && p2.tracks[0]->clips.size() == 1
                    && p2.tracks[0]->clips[0]->notes.size() == 1);

            // guest adds a track: it reaches the host with an id from the guest's range
            auto* bass = p2.addTrack (Track::Type::Midi, "Bass");
            expectEquals ((int) (bass->id >> 24), 2);
            p2.addMidiClip (*bass, 4.0, 4.0)->notes.push_back ({ 41, 0.0, 1.0, 0.8f });
            p2.changed();
            expect (pumpUntil ([&] { return p.tracks.size() == 2; }), "guest's track never arrived");
            if (p.tracks.size() == 2) expect (p.tracks[1]->name == "Bass" && p.tracks[1]->clips.size() == 1);

            // host changes tempo and edits a note at the same time as the guest renames a track
            p.bpm = 128.0;
            p.tracks[0]->clips[0]->notes[0].pitch = 38;
            p.changed();
            p2.tracks[1]->name = "Sub Bass";
            p2.changed();
            expect (pumpUntil ([&] { return std::abs (p2.bpm.load() - 128.0) < 1.0e-6 && p.tracks.size() == 2 && p.tracks[1]->name == "Sub Bass"
                                            && p2.tracks[0]->clips[0]->notes[0].pitch == 38; }), "edits didn't converge");

            // deleting a track propagates
            p2.deleteTrack (p2.tracks[0]->id);
            p2.changed();
            expect (pumpUntil ([&] { return p.tracks.size() == 1; }), "deletion didn't arrive");

            // presence
            expect (pumpUntil ([&] { return ! host.getPeers().empty() && ! guest.getPeers().empty(); }));
            if (! guest.getPeers().empty()) expectEquals (guest.getPeers().front().name, juce::String ("Ana"));

            guest.leave();
            host.leave();
            other.project->clear();
        }

        if (LinkSync::available())
        {
            beginTest ("Ableton Link session");
            LinkSync a (120.0), b (120.0);
            a.enable (true);
            b.enable (true);
            expect (a.isEnabled() && b.isEnabled());
            int peers = 0;
            for (int i = 0; i < 50 && peers == 0; ++i) { juce::Thread::sleep (100); peers = a.numPeers(); }
            if (peers == 0) logMessage ("Link: no peer discovered (multicast blocked?) - only enabling was checked");
            else expectEquals (peers, 1);
            a.enable (false);
            b.enable (false);
        }

        p.clear();
    }
};

int runSelfTests()
{
    DawTests tests;
    ExtensionTests extensionTests;
    juce::UnitTestRunner runner;
    runner.setAssertOnFailure (false);
    runner.runTests ({ &tests, &extensionTests });
    int failures = 0;
    for (int i = 0; i < runner.getNumResults(); ++i)
        failures += runner.getResult (i)->failures;
    std::cout << (failures == 0 ? "ALL TESTS PASSED" : juce::String (failures) + " TEST FAILURE(S)") << std::endl;
    return failures == 0 ? 0 : 1;
}
