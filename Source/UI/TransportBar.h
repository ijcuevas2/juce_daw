#pragma once

#include "../Daw.h"

class TransportButton final : public juce::Button
{
public:
    enum class Icon { ToStart, Play, Stop, Record, Loop, Metronome, Punch, Follow };
    TransportButton (Icon i, const juce::String& tip);
    void paintButton (juce::Graphics&, bool highlighted, bool down) override;
    juce::Colour onColour = Theme::accent;

private:
    Icon icon;
};

class TransportBar final : public juce::Component,
                           private juce::Timer,
                           private juce::ChangeListener
{
public:
    explicit TransportBar (Daw&);
    ~TransportBar() override;
    void paint (juce::Graphics&) override;
    void resized() override;
    void mouseDown (const juce::MouseEvent&) override;

    void setStatus (const juce::String& s) { status = s; statusTime = juce::Time::getMillisecondCounter(); repaint(); }

private:
    void timerCallback() override;
    void changeListenerCallback (juce::ChangeBroadcaster*) override;

    Daw& daw;
    TransportButton toStart { TransportButton::Icon::ToStart, "Return to start (Home)" },
                    play    { TransportButton::Icon::Play, "Play / Pause (Space)" },
                    stop    { TransportButton::Icon::Stop, "Stop (press twice to return to start)" },
                    record  { TransportButton::Icon::Record, "Record (R) - records onto armed tracks" },
                    loop    { TransportButton::Icon::Loop, "Loop (L)" },
                    metro   { TransportButton::Icon::Metronome, "Metronome (M)" },
                    punch   { TransportButton::Icon::Punch, "Punch in/out: record only inside the loop range" },
                    follow  { TransportButton::Icon::Follow, "Follow playhead (scroll while playing)" };
    juce::Slider bpm { juce::Slider::IncDecButtons, juce::Slider::TextBoxLeft };
    juce::Label bpmLabel { {}, "BPM" }, gridLabel { {}, "Grid" };
    juce::ComboBox grid, countIn;
    juce::TextButton linkButton { "Link" };   // Ableton Link (only when built with the SDK)
    juce::Rectangle<int> timeArea, sigArea, cpuArea;
    juce::String status;
    juce::uint32 statusTime = 0;
};
