#pragma once

#include "Daw.h"

/**
    Hardware control surfaces over MIDI: Mackie Control Universal (and compatibles such as
    X-Touch, Faderport in MCU mode, iCON) and a basic HUI mode.

    Eight channel strips follow a movable bank of tracks: motor faders, V-pots (pan), rec /
    solo / mute / select buttons with LEDs, level meters, the 2x56 LCD (track names and
    volumes) and the timecode display (bars / beats). The master fader drives the master
    volume, and the transport buttons, cycle, click and jog wheel work the transport.

    Fader moves go through Daw::paramTouched, so touching a motor fader writes automation in
    Touch / Latch / Write mode exactly like dragging the on-screen fader.

    MIDI arrives on the device thread and is handled on the message thread; feedback is sent
    from a 30 Hz timer and only for values that changed.
*/
class ControlSurface final : private juce::MidiInputCallback,
                             private juce::Timer
{
public:
    enum Protocol { None = 0, Mackie, Hui };

    explicit ControlSurface (Daw&);
    ~ControlSurface() override;

    /** Opens the devices (identifiers from MidiInput/MidiOutput::getAvailableDevices). */
    bool configure (Protocol, const juce::String& inputId, const juce::String& outputId, juce::String& error);
    void loadSettings();
    void saveSettings() const;

    Protocol getProtocol() const          { return protocol; }
    juce::String getInputId() const       { return inputId; }
    juce::String getOutputId() const      { return outputId; }
    int getBankOffset() const             { return bankOffset; }

    /** Handles one message from the surface (message thread). Public for tests. */
    void handleMessage (const juce::MidiMessage&);
    /** Sends the feedback that changed since last time (message thread). Public for tests. */
    void updateFeedback();
    /** For tests / monitoring: receives every outgoing message (in addition to the device). */
    std::function<void (const juce::MidiMessage&)> onSend;

    /** Fader position (0..1) <-> linear gain, same taper as the on-screen faders (-60..+6 dB). */
    static float faderToGain (float position);
    static float gainToFader (float gain);

    static constexpr int numStrips = 8;

private:
    void handleIncomingMidiMessage (juce::MidiInput*, const juce::MidiMessage&) override;
    void timerCallback() override;
    void send (const juce::MidiMessage&);
    std::vector<Track*> bankTracks() const;   // numStrips entries, nullptr = empty strip
    void moveBank (int delta);
    void resetFeedback();

    void handleMackie (const juce::MidiMessage&);
    void handleHui (const juce::MidiMessage&);
    void stripButton (int strip, int function, bool pressed);   // function: 0 rec, 1 solo, 2 mute, 3 select, 4 vpot push, 5 touch
    void transportButton (int function, bool pressed);          // 0 rew, 1 ffwd, 2 stop, 3 play, 4 rec, 5 cycle, 6 click
    void setFader (int strip, float position);                  // strip 8 = master
    void turnVPot (int strip, int delta);
    void jog (int delta);

    void feedbackMackie();
    void feedbackHui();
    void led (int note, bool on);                               // Mackie: note LEDs
    void huiLed (int zone, int port, bool on);

    Daw& daw;
    Protocol protocol = None;
    juce::String inputId, outputId;
    std::unique_ptr<juce::MidiInput> input;
    std::unique_ptr<juce::MidiOutput> output;

    juce::CriticalSection inLock;
    std::vector<juce::MidiMessage> incoming;

    int bankOffset = 0;
    std::array<bool, numStrips + 1> touched {};
    std::array<int, numStrips + 1> faderHiLo {};      // HUI: pending high byte
    int huiZone = -1;

    // feedback caches (-1 = unknown, forces a send)
    std::array<int, numStrips + 1> sentFader {};
    std::array<int, numStrips> sentRing {};
    std::map<int, bool> sentLed;
    juce::String sentLcd;
    std::array<int, 10> sentDigits {};
    juce::uint32 lastPing = 0;
};
