#pragma once

#include "../Daw.h"

class LevelMeter final : public juce::Component
{
public:
    void paint (juce::Graphics&) override;
    void tick (float newPeakL, float newPeakR);

private:
    float shownL = 0, shownR = 0, holdL = 0, holdR = 0;
    int holdCounter = 0;
};

/** FFT spectrum of the master output. */
class SpectrumAnalyser final : public juce::Component
{
public:
    explicit SpectrumAnalyser (AudioEngine&);
    void paint (juce::Graphics&) override;
    void tick();

private:
    static constexpr int order = 11, size = 1 << order;
    AudioEngine& engine;
    juce::dsp::FFT fft { order };
    juce::dsp::WindowingFunction<float> window { (size_t) size, juce::dsp::WindowingFunction<float>::hann };
    std::array<float, size> ring {};
    int ringPos = 0;
    std::array<float, size * 2> work {};
    std::array<float, size / 2> smoothed {};
};

class ChannelStrip final : public juce::Component
{
public:
    /** trackId == 0 builds the master strip. */
    ChannelStrip (Daw&, juce::uint32 trackId);
    void paint (juce::Graphics&) override;
    void resized() override;
    void mouseDown (const juce::MouseEvent&) override;
    void refresh();
    void tick();

    const juce::uint32 trackId;

private:
    void rebuildSends();
    void rebuildOutputs();

    struct SendControl final : public juce::Component
    {
        SendControl (Daw&, juce::uint32 trackId, juce::uint32 bus);
        void resized() override;
        void paint (juce::Graphics&) override;
        void refresh();
        Daw& daw;
        juce::uint32 trackId, bus;
        juce::Slider level { juce::Slider::LinearHorizontal, juce::Slider::NoTextBox };
        juce::TextButton pre { "pre" }, remove { "x" };
    };

    Daw& daw;
    juce::Slider pan { juce::Slider::RotaryHorizontalVerticalDrag, juce::Slider::NoTextBox };
    juce::Slider fader { juce::Slider::LinearVertical, juce::Slider::TextBoxBelow };
    juce::TextButton muteButton { "M" }, soloButton { "S" }, addSend { "+ Send" };
    juce::ComboBox output;
    std::vector<juce::uint32> outputIds;
    juce::OwnedArray<SendControl> sends;
    LevelMeter meter;

    // master-only
    std::unique_ptr<SpectrumAnalyser> analyser;
    juce::ToggleButton limiterOn { "Limiter" };
    juce::Slider ceiling { juce::Slider::LinearHorizontal, juce::Slider::TextBoxRight };
    juce::TextButton resetLoudness { "Reset" };
    juce::Rectangle<int> loudnessArea;
};

class MixerView final : public juce::Component,
                        private juce::ChangeListener,
                        private juce::Timer
{
public:
    explicit MixerView (Daw&);
    ~MixerView() override;
    void paint (juce::Graphics&) override;
    void resized() override;

private:
    void changeListenerCallback (juce::ChangeBroadcaster*) override;
    void timerCallback() override;
    void rebuild();

    Daw& daw;
    juce::Viewport viewport;
    juce::Component stripHolder;
    juce::OwnedArray<ChannelStrip> strips;
    ChannelStrip master;
    static constexpr int stripWidth = 104;
    static constexpr int masterWidth = 250;
};
