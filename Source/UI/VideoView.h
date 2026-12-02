#pragma once

#include "../Daw.h"
#include "../Video.h"

/**
    Video tab: shows the project's video in sync with the playhead, a thumbnail strip
    for navigating, and tools to import the video's sound and export the mix as a video.
*/
class VideoView final : public juce::Component,
                        private juce::Timer,
                        private juce::ChangeListener
{
public:
    explicit VideoView (Daw&);
    ~VideoView() override;

    void paint (juce::Graphics&) override;
    void resized() override;
    void mouseDown (const juce::MouseEvent&) override;
    void mouseDrag (const juce::MouseEvent&) override;

    /** Loads `f` as the project video (message thread). */
    bool loadVideo (const juce::File& f, juce::String& error);

private:
    void timerCallback() override;
    void changeListenerCallback (juce::ChangeBroadcaster*) override;
    void syncToProject();
    void chooseVideo();
    void removeVideo();
    void importAudio();
    void exportVideo();
    void seekFromStrip (int x);
    double videoTimeAt (double beat) const;
    juce::Rectangle<int> stripBounds() const;
    juce::Rectangle<int> pictureBounds() const;
    void setBusy (const juce::String& message);

    Daw& daw;
    VideoDecoder decoder;
    juce::File loadedFile;
    std::vector<juce::Image> thumbs;
    juce::TextButton loadButton { "Load Video..." }, removeButton { "Remove" }, audioButton { "Import Video Audio" },
                     exportButton { "Export Video with Mix..." };
    juce::Label offsetLabel { {}, "Starts at (s):" }, offsetValue, status;
    std::unique_ptr<juce::FileChooser> chooser;
    std::unique_ptr<juce::Thread> worker;
    juce::ThreadPool thumbPool { 1 };
    juce::String busy;
    double shownTime = -1;

    JUCE_DECLARE_WEAK_REFERENCEABLE (VideoView)
};
