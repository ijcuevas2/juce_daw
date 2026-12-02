#include "ControlSurface.h"

namespace
{
    const juce::NormalisableRange<float> faderRange = []
    {
        juce::NormalisableRange<float> r (-60.0f, 6.0f);
        r.setSkewForCentre (-12.0f);
        return r;
    }();

    // Mackie note numbers
    namespace MCU
    {
        constexpr int rec = 0x00, solo = 0x08, mute = 0x10, select = 0x18, vpotPush = 0x20;
        constexpr int bankLeft = 0x2E, bankRight = 0x2F, channelLeft = 0x30, channelRight = 0x31;
        constexpr int cycle = 0x56, click = 0x59;
        constexpr int rewind = 0x5B, forward = 0x5C, stop = 0x5D, play = 0x5E, record = 0x5F;
        constexpr int touch = 0x68;   // 0x68..0x6F strips, 0x70 master
        constexpr int vpotCC = 0x10, ringCC = 0x30, jogCC = 0x3C, timecodeCC = 0x40;
    }

    // HUI zones / ports
    namespace HUI
    {
        constexpr int zoneSelect = 0x0F, portSelect = 0x2F, ledZone = 0x0C, ledPort = 0x2C;
        constexpr int stripTouch = 0, stripSelect = 1, stripMute = 2, stripSolo = 3, stripRec = 7;
        constexpr int bankZone = 0x0A;      // 0 channel left, 1 bank left, 2 channel right, 3 bank right
        constexpr int transportZone = 0x0E; // 1 rewind, 2 fast forward, 3 stop, 4 play, 5 record
        constexpr int transport2Zone = 0x0F;// 2 loop
    }

    int signedDelta (int value, bool huiStyle)
    {
        // MCU: bit 6 set = counter-clockwise. HUI: bit 6 set = clockwise.
        const int mag = value & 0x3F;
        const bool neg = (value & 0x40) != 0;
        return huiStyle ? (neg ? mag : -mag) : (neg ? -mag : mag);
    }
}

float ControlSurface::faderToGain (float position)
{
    const float db = faderRange.convertFrom0to1 (juce::jlimit (0.0f, 1.0f, position));
    return db <= -59.9f ? 0.0f : juce::Decibels::decibelsToGain (db);
}

float ControlSurface::gainToFader (float gain)
{
    const float db = juce::jlimit (-60.0f, 6.0f, juce::Decibels::gainToDecibels (gain, -60.0f));
    return faderRange.convertTo0to1 (db);
}

ControlSurface::ControlSurface (Daw& d) : daw (d)
{
    resetFeedback();
}

ControlSurface::~ControlSurface()
{
    stopTimer();
    if (input != nullptr) input->stop();
    if (output != nullptr && protocol == Mackie)
    {
        // blank the LCD on exit
        juce::String blank = juce::String::repeatedString (" ", 112);
        std::vector<juce::uint8> sx { 0x00, 0x00, 0x66, 0x14, 0x12, 0x00 };
        for (auto c : blank) sx.push_back ((juce::uint8) c);
        output->sendMessageNow (juce::MidiMessage::createSysExMessage (sx.data(), (int) sx.size()));
    }
}

void ControlSurface::resetFeedback()
{
    sentFader.fill (-1);
    sentRing.fill (-1);
    sentDigits.fill (-1);
    sentLed.clear();
    sentLcd.clear();
}

bool ControlSurface::configure (Protocol p, const juce::String& in, const juce::String& out, juce::String& error)
{
    stopTimer();
    if (input != nullptr) input->stop();
    input.reset();
    output.reset();
    // give the surface's input back to the tracks
    if (inputId.isNotEmpty())
    {
        daw.engine->excludedMidiInputs.removeString (inputId);
        daw.engine->refreshMidiInputs();
    }
    protocol = p;
    inputId = in;
    outputId = out;
    touched.fill (false);
    resetFeedback();
    if (p == None) return true;

    if (in.isNotEmpty())
    {
        input = juce::MidiInput::openDevice (in, this);
        if (input == nullptr) error << "Could not open the surface's MIDI input. ";
        else
        {
            input->start();
            // the surface's buttons and faders must not reach instruments
            daw.engine->excludedMidiInputs.addIfNotAlreadyThere (in);
            daw.engine->refreshMidiInputs();
        }
    }
    if (out.isNotEmpty())
    {
        output = juce::MidiOutput::openDevice (out);
        if (output == nullptr) error << "Could not open the surface's MIDI output.";
    }
    startTimerHz (30);
    return error.isEmpty();
}

void ControlSurface::loadSettings()
{
    if (auto* s = daw.properties.getUserSettings())
    {
        juce::String error;
        configure ((Protocol) s->getIntValue ("surfaceProtocol", None), s->getValue ("surfaceIn"), s->getValue ("surfaceOut"), error);
    }
}

void ControlSurface::saveSettings() const
{
    if (auto* s = daw.properties.getUserSettings())
    {
        s->setValue ("surfaceProtocol", (int) protocol);
        s->setValue ("surfaceIn", inputId);
        s->setValue ("surfaceOut", outputId);
    }
}

void ControlSurface::handleIncomingMidiMessage (juce::MidiInput*, const juce::MidiMessage& m)
{
    const juce::ScopedLock sl (inLock);
    if (incoming.size() < 4096) incoming.push_back (m);
}

void ControlSurface::timerCallback()
{
    std::vector<juce::MidiMessage> batch;
    {
        const juce::ScopedLock sl (inLock);
        batch.swap (incoming);
    }
    for (auto& m : batch) handleMessage (m);
    updateFeedback();
}

void ControlSurface::send (const juce::MidiMessage& m)
{
    if (onSend) onSend (m);
    if (output != nullptr) output->sendMessageNow (m);
}

std::vector<Track*> ControlSurface::bankTracks() const
{
    std::vector<Track*> result ((size_t) numStrips, nullptr);
    auto& tracks = daw.project->tracks;
    for (int i = 0; i < numStrips; ++i)
        if (bankOffset + i < (int) tracks.size())
            result[(size_t) i] = tracks[(size_t) (bankOffset + i)].get();
    return result;
}

void ControlSurface::moveBank (int delta)
{
    const int maxOffset = juce::jmax (0, (int) daw.project->tracks.size() - 1);
    bankOffset = juce::jlimit (0, maxOffset, bankOffset + delta);
    touched.fill (false);
    resetFeedback();
}

//==============================================================================
void ControlSurface::handleMessage (const juce::MidiMessage& m)
{
    if (protocol == Mackie) handleMackie (m);
    else if (protocol == Hui) handleHui (m);
}

void ControlSurface::handleMackie (const juce::MidiMessage& m)
{
    if (m.isPitchWheel())
    {
        const int strip = m.getChannel() - 1;   // channel 9 = master
        if (strip >= 0 && strip <= numStrips) setFader (strip, (float) m.getPitchWheelValue() / 16383.0f);
        return;
    }
    if (m.isController())
    {
        const int cc = m.getControllerNumber(), v = m.getControllerValue();
        if (cc >= MCU::vpotCC && cc < MCU::vpotCC + numStrips) turnVPot (cc - MCU::vpotCC, signedDelta (v, false));
        else if (cc == MCU::jogCC) jog (signedDelta (v, false));
        return;
    }
    if (! (m.isNoteOn (true) || m.isNoteOff()))
        return;

    const int n = m.getNoteNumber();
    const bool pressed = m.isNoteOn() && m.getVelocity() > 0;
    if (n >= MCU::touch && n <= MCU::touch + numStrips) { stripButton (n - MCU::touch, 5, pressed); return; }
    if (n >= MCU::rec && n < MCU::rec + numStrips)            stripButton (n - MCU::rec, 0, pressed);
    else if (n >= MCU::solo && n < MCU::solo + numStrips)     stripButton (n - MCU::solo, 1, pressed);
    else if (n >= MCU::mute && n < MCU::mute + numStrips)     stripButton (n - MCU::mute, 2, pressed);
    else if (n >= MCU::select && n < MCU::select + numStrips) stripButton (n - MCU::select, 3, pressed);
    else if (n >= MCU::vpotPush && n < MCU::vpotPush + numStrips) stripButton (n - MCU::vpotPush, 4, pressed);
    else if (pressed && n == MCU::bankLeft)     moveBank (-numStrips);
    else if (pressed && n == MCU::bankRight)    moveBank (numStrips);
    else if (pressed && n == MCU::channelLeft)  moveBank (-1);
    else if (pressed && n == MCU::channelRight) moveBank (1);
    else if (n == MCU::rewind)  transportButton (0, pressed);
    else if (n == MCU::forward) transportButton (1, pressed);
    else if (n == MCU::stop)    transportButton (2, pressed);
    else if (n == MCU::play)    transportButton (3, pressed);
    else if (n == MCU::record)  transportButton (4, pressed);
    else if (n == MCU::cycle)   transportButton (5, pressed);
    else if (n == MCU::click)   transportButton (6, pressed);
}

void ControlSurface::handleHui (const juce::MidiMessage& m)
{
    if (m.isNoteOn (true) && m.getNoteNumber() == 0) return;   // ping reply
    if (! m.isController()) return;
    const int cc = m.getControllerNumber(), v = m.getControllerValue();

    if (cc < numStrips)                                  // fader high byte
    {
        faderHiLo[(size_t) cc] = v;
        return;
    }
    if (cc >= 0x20 && cc < 0x20 + numStrips)             // fader low byte completes the value
    {
        const int strip = cc - 0x20;
        setFader (strip, (float) ((faderHiLo[(size_t) strip] << 7) | v) / 16383.0f);
        return;
    }
    if (cc >= 0x40 && cc < 0x40 + numStrips) { turnVPot (cc - 0x40, signedDelta (v, true)); return; }
    if (cc == 0x0D) { jog (signedDelta (v, true)); return; }
    if (cc == HUI::zoneSelect) { huiZone = v; return; }
    if (cc != HUI::portSelect || huiZone < 0) return;

    const int port = v & 0x0F;
    const bool pressed = (v & 0x40) != 0;
    if (huiZone < numStrips)
    {
        if (port == HUI::stripTouch)       stripButton (huiZone, 5, pressed);
        else if (port == HUI::stripSelect) stripButton (huiZone, 3, pressed);
        else if (port == HUI::stripMute)   stripButton (huiZone, 2, pressed);
        else if (port == HUI::stripSolo)   stripButton (huiZone, 1, pressed);
        else if (port == HUI::stripRec)    stripButton (huiZone, 0, pressed);
    }
    else if (huiZone == HUI::bankZone && pressed)
    {
        static const int moves[] = { -1, -numStrips, 1, numStrips };
        if (port < 4) moveBank (moves[port]);
    }
    else if (huiZone == HUI::transportZone && port >= 1 && port <= 5) transportButton (port - 1, pressed);
    else if (huiZone == HUI::transport2Zone && port == 2) transportButton (5, pressed);
}

//==============================================================================
void ControlSurface::setFader (int strip, float position)
{
    const float gain = faderToGain (position);
    if (strip == numStrips)
    {
        daw.project->masterVolume = gain;
        sentFader[(size_t) strip] = juce::roundToInt (position * 16383.0f);
        return;
    }
    if (auto* t = bankTracks()[(size_t) strip])
    {
        t->volume = juce::jmin (1.5f, gain);
        daw.paramTouched (*t, "vol", t->volume.load() / 1.5f, 0);
        sentFader[(size_t) strip] = juce::roundToInt (position * 16383.0f);   // don't fight the hand
    }
}

void ControlSurface::turnVPot (int strip, int delta)
{
    if (auto* t = bankTracks()[(size_t) strip])
    {
        t->pan = juce::jlimit (-1.0f, 1.0f, t->pan.load() + (float) delta * 0.02f);
        daw.paramTouched (*t, "pan", (t->pan.load() + 1.0f) * 0.5f, 0);
    }
}

void ControlSurface::jog (int delta)
{
    auto& e = *daw.engine;
    const double step = daw.gridBeats > 0 ? daw.gridBeats : 0.25;
    e.setPosition (juce::jmax (0.0, e.getPosition() + delta * step));
}

void ControlSurface::stripButton (int strip, int function, bool pressed)
{
    if (strip == numStrips)
    {
        if (function == 5) touched[(size_t) strip] = pressed;   // master touch
        return;
    }
    auto* t = bankTracks()[(size_t) strip];
    if (t == nullptr) return;

    if (function == 5)
    {
        touched[(size_t) strip] = pressed;
        if (pressed) daw.snapshot ("Surface Fader");
        daw.paramTouched (*t, "vol", t->volume.load() / 1.5f, pressed ? 1 : 2);
        return;
    }
    if (! pressed) return;
    switch (function)
    {
        case 0: if (! t->isBus()) t->armed = ! t->armed.load(); break;
        case 1: daw.snapshot ("Solo"); t->solo = ! t->solo.load(); break;
        case 2: daw.snapshot ("Mute"); t->mute = ! t->mute.load(); break;
        case 3: daw.selectTrack (t->id); break;
        case 4: daw.snapshot ("Pan"); t->pan = 0.0f; break;
        default: break;
    }
    daw.project->changed();
}

void ControlSurface::transportButton (int function, bool pressed)
{
    if (! pressed) return;
    auto& e = *daw.engine;
    auto& p = *daw.project;
    switch (function)
    {
        case 0: e.setPosition (juce::jmax (0.0, p.barStart (juce::jmax (0, p.barAt (e.getPosition() - 0.01).bar - (e.isPlaying() ? 1 : 0))))); break;
        case 1: e.setPosition (p.barStart (p.barAt (e.getPosition()).bar + 1)); break;
        case 2: e.stop(); break;
        case 3: if (! e.isPlaying()) e.play(); break;
        case 4: e.toggleRecord(); break;
        case 5: p.loopEnabled = ! p.loopEnabled.load(); p.changed(); break;
        case 6: e.metronomeOn = ! e.metronomeOn.load(); break;
        default: break;
    }
}

//==============================================================================
void ControlSurface::updateFeedback()
{
    if (protocol == Mackie) feedbackMackie();
    else if (protocol == Hui) feedbackHui();
}

void ControlSurface::led (int note, bool on)
{
    auto it = sentLed.find (note);
    if (it != sentLed.end() && it->second == on) return;
    sentLed[note] = on;
    send (juce::MidiMessage::noteOn (1, note, (juce::uint8) (on ? 0x7F : 0x00)));
}

void ControlSurface::huiLed (int zone, int port, bool on)
{
    const int key = 0x1000 + zone * 16 + port;
    auto it = sentLed.find (key);
    if (it != sentLed.end() && it->second == on) return;
    sentLed[key] = on;
    send (juce::MidiMessage::controllerEvent (1, HUI::ledZone, zone));
    send (juce::MidiMessage::controllerEvent (1, HUI::ledPort, port | (on ? 0x40 : 0)));
}

void ControlSurface::feedbackMackie()
{
    auto tracks = bankTracks();
    auto& e = *daw.engine;

    for (int i = 0; i <= numStrips; ++i)
    {
        Track* t = i < numStrips ? tracks[(size_t) i] : nullptr;
        if (i < numStrips && t == nullptr && sentFader[(size_t) i] == 0) continue;
        const float gain = i == numStrips ? daw.project->masterVolume.load() : (t != nullptr ? t->volume.load() : 0.0f);
        const int value = juce::roundToInt (gainToFader (gain) * 16383.0f);
        if (! touched[(size_t) i] && value != sentFader[(size_t) i])
        {
            sentFader[(size_t) i] = value;
            send (juce::MidiMessage::pitchWheel (i + 1, value));
        }
    }

    for (int i = 0; i < numStrips; ++i)
    {
        auto* t = tracks[(size_t) i];
        led (MCU::rec + i, t != nullptr && t->armed.load());
        led (MCU::solo + i, t != nullptr && t->solo.load());
        led (MCU::mute + i, t != nullptr && t->mute.load());
        led (MCU::select + i, t != nullptr && t->id == daw.selectedTrack);

        // V-pot ring, "single dot" mode: 1..11 with 6 = centre
        const int ring = t == nullptr ? 0 : 1 + juce::roundToInt ((t->pan.load() + 1.0f) * 5.0f);
        if (ring != sentRing[(size_t) i])
        {
            sentRing[(size_t) i] = ring;
            send (juce::MidiMessage::controllerEvent (1, MCU::ringCC + i, ring));
        }

        // meters: channel pressure, high nibble = strip, low nibble = level 0..12
        if (t != nullptr && e.isPlaying())
        {
            const float db = juce::Decibels::gainToDecibels (juce::jmax (t->meterL.load(), t->meterR.load()), -60.0f);
            const int level = juce::jlimit (0, 12, (int) ((db + 60.0f) / 5.0f));
            send (juce::MidiMessage::channelPressureChange (1, (i << 4) | level));
        }
    }

    led (MCU::play, e.isPlaying());
    led (MCU::stop, ! e.isPlaying());
    led (MCU::record, e.isRecording());
    led (MCU::cycle, daw.project->loopEnabled.load());
    led (MCU::click, e.metronomeOn.load());

    // LCD: names on the top line, volume in dB on the bottom line (7 characters per strip)
    juce::String top, bottom;
    for (int i = 0; i < numStrips; ++i)
    {
        auto* t = tracks[(size_t) i];
        auto name = t != nullptr ? t->name.substring (0, 6) : juce::String();
        top << name.paddedRight (' ', 7);
        juce::String vol;
        if (t != nullptr)
        {
            const float db = juce::Decibels::gainToDecibels (t->volume.load(), -60.0f);
            vol = db <= -59.9f ? "-inf" : juce::String (db, 1);
        }
        bottom << vol.paddedLeft (' ', 6) << " ";
    }
    const auto lcd = top + bottom;
    if (lcd != sentLcd)
    {
        sentLcd = lcd;
        std::vector<juce::uint8> sx { 0x00, 0x00, 0x66, 0x14, 0x12, 0x00 };
        for (auto c : lcd) sx.push_back ((juce::uint8) (c >= 0x20 && c < 0x7F ? c : '?'));
        send (juce::MidiMessage::createSysExMessage (sx.data(), (int) sx.size()));
    }

    // timecode display (10 digits, index 0 = rightmost): bars, beats, sixteenths, ticks
    const double pos = e.getPosition();
    const auto bar = daw.project->barAt (pos);
    const double inBar = pos - bar.start;
    const int beat = (int) inBar + 1;
    const int sixteenth = (int) ((inBar - std::floor (inBar)) * 4.0) + 1;
    const int ticks = (int) (std::fmod (inBar * 4.0, 1.0) * 240.0);
    const auto text = juce::String::formatted ("%3d%2d%2d%3d", (bar.bar + 1) % 1000, beat % 100, sixteenth, ticks % 1000);
    for (int d = 0; d < 10; ++d)
    {
        const auto c = (int) text[9 - d];
        const int value = (c >= 0x20 && c <= 0x3F) ? c : (c & 0x3F);
        if (value != sentDigits[(size_t) d])
        {
            sentDigits[(size_t) d] = value;
            send (juce::MidiMessage::controllerEvent (1, MCU::timecodeCC + d, value));
        }
    }
}

void ControlSurface::feedbackHui()
{
    auto tracks = bankTracks();
    auto& e = *daw.engine;

    // HUI devices drop off-line without a ping about once a second
    const auto now = juce::Time::getMillisecondCounter();
    if (now - lastPing > 1000)
    {
        lastPing = now;
        send (juce::MidiMessage::noteOn (1, 0, (juce::uint8) 0));
    }

    for (int i = 0; i < numStrips; ++i)
    {
        auto* t = tracks[(size_t) i];
        const int value = t != nullptr ? juce::roundToInt (gainToFader (t->volume.load()) * 16383.0f) : 0;
        if (! touched[(size_t) i] && value != sentFader[(size_t) i])
        {
            sentFader[(size_t) i] = value;
            send (juce::MidiMessage::controllerEvent (1, i, (value >> 7) & 0x7F));
            send (juce::MidiMessage::controllerEvent (1, 0x20 + i, value & 0x7F));
        }
        huiLed (i, HUI::stripSelect, t != nullptr && t->id == daw.selectedTrack);
        huiLed (i, HUI::stripMute, t != nullptr && t->mute.load());
        huiLed (i, HUI::stripSolo, t != nullptr && t->solo.load());
        huiLed (i, HUI::stripRec, t != nullptr && t->armed.load());

        if (t != nullptr && e.isPlaying())
        {
            auto level = [] (float g) { return juce::jlimit (0, 12, (int) ((juce::Decibels::gainToDecibels (g, -60.0f) + 60.0f) / 5.0f)); };
            send (juce::MidiMessage::aftertouchChange (1, i, level (t->meterL.load())));
            send (juce::MidiMessage::aftertouchChange (1, i, 0x10 | level (t->meterR.load())));
        }
    }
    huiLed (HUI::transportZone, 3, ! e.isPlaying());
    huiLed (HUI::transportZone, 4, e.isPlaying());
    huiLed (HUI::transportZone, 5, e.isRecording());
}
