#pragma once

#include "../Daw.h"
#include "../Notation.h"

/** Staff notation of the selected MIDI clip (grand staff), with MusicXML export. */
class ScoreView final : public juce::Component,
                        private juce::ChangeListener,
                        private juce::Timer
{
public:
    explicit ScoreView (Daw&);
    ~ScoreView() override;
    void paint (juce::Graphics&) override;
    void resized() override;

private:
    struct Canvas final : public juce::Component
    {
        explicit Canvas (ScoreView& o) : owner (o) {}
        void paint (juce::Graphics& g) override { owner.paintScore (g); }
        ScoreView& owner;
    };

    void changeListenerCallback (juce::ChangeBroadcaster*) override;
    void timerCallback() override;
    void rebuild();
    void paintScore (juce::Graphics&);
    void drawStaff (juce::Graphics&, const Notation::Staff&, float top);
    float xForBeat (double beat) const { return 70.0f + (float) (beat * pixelsPerBeat); }
    void exportMusicXml();

    Daw& daw;
    juce::Viewport viewport;
    Canvas canvas { *this };
    juce::TextButton exportButton { "Export MusicXML..." }, zoomIn { "+" }, zoomOut { "-" };
    juce::Label title;
    Notation::Score score;
    juce::uint32 clipId = 0;
    double pixelsPerBeat = 56.0, clipStart = 0;
    int lastCounter = -1;
    std::unique_ptr<juce::FileChooser> chooser;
};
