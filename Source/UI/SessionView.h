#pragma once

#include "../Daw.h"

/** Clip launcher: tracks as columns, scenes as rows. Clips loop and launch quantized to the bar. */
class SessionView final : public juce::Component,
                          private juce::Timer,
                          private juce::ChangeListener
{
public:
    explicit SessionView (Daw&);
    ~SessionView() override;
    void paint (juce::Graphics&) override;
    void resized() override;
    void mouseDown (const juce::MouseEvent&) override;
    void mouseDoubleClick (const juce::MouseEvent&) override;

    static constexpr int columnWidth = 124, rowHeight = 30, headerHeight = 28, sceneWidth = 110, toolbarHeight = 32;

private:
    void timerCallback() override;
    void changeListenerCallback (juce::ChangeBroadcaster*) override;
    std::vector<Track*> columns() const;
    bool cellAt (juce::Point<int>, int& column, int& scene) const;
    juce::Rectangle<int> cellBounds (int column, int scene) const;
    void showClipMenu (Track&, int scene);
    void showEmptyMenu (Track&, int scene);

    Daw& daw;
    juce::TextButton stopAll { "Stop All Clips" }, addScene { "+ Scene" };
    juce::ComboBox quantize;
    int scrollX = 0;
    bool blink = false;
};
