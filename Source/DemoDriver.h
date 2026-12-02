#pragma once

#include "MainComponent.h"

/**
    Scripted UI demo + screen recorder (JuceDAW --demo out.mp4).

    Drives the real interface the way a person would: mouse moves, clicks, drags and key
    presses are injected through the window's ComponentPeer (the same path as OS events),
    so every action goes through normal hit-testing, focus and command handling. Popup menus
    are operated by finding their items through the accessibility tree.

    Each video frame is composed from the window plus any popup windows, with a cursor,
    captions and key badges drawn on top, and piped into ffmpeg. Audio comes straight from
    the engine: the engine is detached from the sound card and pulled by the recorder,
    exactly one video frame's worth of samples per frame, so sound and picture stay in sync
    and nothing is played aloud.
*/
class DemoDriver final : private juce::Timer
{
public:
    enum class Mode
    {
        Demo,             // the fast showcase (--demo)
        Tutorial,         // slow, narrated, subtitled lesson rebuilding the same track (--tutorial)
        TutorialScript    // only writes the tutorial's narration lines to outputFile, one per line (--tutorial-script)
    };

    /** Narration clips for Tutorial mode are read from $JUCEDAW_NARRATION_DIR/000.wav, 001.wav, ... (any rate,
        mono or stereo); a missing clip is replaced by silence of a reading-speed estimate, so it still works without TTS. */
    DemoDriver (juce::Component& window, MainComponent&, const juce::File& outputFile, Mode mode = Mode::Demo);
    ~DemoDriver() override;

    std::function<void (bool ok)> onFinished;

    static constexpr int fps = 30;
    static constexpr double sampleRate = 48000.0;
    static constexpr int samplesPerFrame = (int) sampleRate / fps;   // 1600
    static constexpr int blockSize = 400;

private:
    using Target = std::function<juce::Point<float>()>;   // window coordinates, resolved lazily

    struct Step
    {
        std::function<void()> start;
        std::function<bool()> tick;   // true = finished
    };

    struct Overlay
    {
        juce::String caption;
        int captionAge = 0;
        bool captionTop = false;
        juce::String chapterTitle, chapterSub;
        int chapterFrames = 0, chapterAge = 0;
        juce::String badge, stepLabel;
        int badgeAge = 1000;
        juce::Rectangle<float> highlight;
        int highlightFrames = 0;
        float ripple = 0;   // click ripple age (0 = none)
        juce::Point<float> ripplePos;
    };

    class FrameWriter;
    class FakeDevice;

    void timerCallback() override;
    void buildScript();
    void buildTutorialScript();
    void finish (bool ok);

    // ---- narration (tutorial) ----
    void say (const juce::String& text);                    // starts the next narration clip + its subtitle (doesn't wait)
    void waitNarration (int extraFrames = 12);             // waits for the current narration to finish
    void narrate (const juce::String& text, int extraFrames = 12) { say (text); waitNarration (extraFrames); }
    void loadNarration();
    void writeSubtitles (const juce::File&) const;
    struct NarrationClip { juce::AudioBuffer<float> audio; int frames = 0; };
    std::vector<juce::String> narrationLines;              // filled while the script is built
    std::vector<NarrationClip> narrationClips;
    const juce::AudioBuffer<float>* activeNarration = nullptr;
    int narrationPos = 0;
    juce::int64 narrationEndFrame = 0;
    float duck = 1.0f;
    struct Cue { juce::int64 start, end; juce::String text; };
    std::vector<Cue> cues;
    juce::String subtitleText;
    juce::int64 subtitleEnd = 0;
    Mode mode = Mode::Demo;
    float motionScale = 1.0f;                              // > 1 slows cursor moves down

    // ---- step builders ----
    void add (std::function<void()> start, std::function<bool()> tick = {});
    void run (std::function<void()> fn)       { add (std::move (fn)); }
    void wait (int frames);
    void waitUntil (std::function<bool()> condition, int maxFrames = 90);
    void moveTo (Target, int frames = 14);
    void dragTo (Target, int frames = 18, std::function<float (float)> yShape = {});
    void press (bool right = false);
    void release();
    void click (Target, int moveFrames = 14);
    void doubleClick (Target, int moveFrames = 14);
    void key (const juce::KeyPress&, const juce::String& badge = {});
    void typeText (const juce::String& text, int charsPerFrame = 2);
    void caption (const juce::String& text, bool top = false);
    void chapter (const juce::String& title, const juce::String& sub, int frames);
    void highlight (std::function<juce::Rectangle<float>()>, int frames);
    void pickFromMenu (const juce::String& item, int moveFrames = 12);
    void smoothScroll (std::function<juce::Viewport*()>, juce::Point<int> target, int frames);

    // ---- event injection ----
    void sendMouse (juce::Point<float> windowPos, bool down, bool forceMove = false);
    void sendKey (const juce::KeyPress&);
    juce::ComponentPeer* peerAt (juce::Point<float> windowPos, juce::Point<float>& posInPeer) const;

    // ---- finders ----
    template <class T> T* find (std::function<bool (T&)> pred) const;
    juce::Component* findMenuItem (const juce::String& text) const;
    juce::Button* findButton (const juce::String& text) const;
    juce::Button* findTab (const juce::String& name) const;
    juce::ComboBox* findComboWithItem (const juce::String& itemText) const;
    juce::Slider* findKnob (const juce::String& label) const;
    juce::Component* findTrackHeader (const juce::String& trackName) const;
    Track* trackNamed (const juce::String&) const;

    Target centreOf (std::function<juce::Component*()>, juce::Point<float> relative = { 0.5f, 0.5f }) const;
    Target lanePoint (const juce::String& track, double beat, float yFrac = 0.55f) const;
    Target notePoint (double beat, int pitch) const;
    Target rulerPoint (double beat) const;
    juce::Point<float> toWindow (juce::Component&, juce::Point<float>) const;

    // ---- frames ----
    juce::Image composeFrame();
    void drawOverlay (juce::Graphics&);
    void renderAudioFrame();

    juce::Component& window;
    MainComponent& main;
    Daw& daw;
    juce::File output, videoFile, audioFile;

    std::deque<Step> steps;
    bool stepStarted = false;
    juce::Point<float> cursor { 960.0f, 540.0f };
    bool buttonDown = false, rightButton = false;
    juce::ModifierKeys heldMods;
    juce::ComponentPeer* pressedPeer = nullptr;
    juce::Point<float> pressedPeerOrigin;
    Overlay overlay;

    std::unique_ptr<FakeDevice> device;
    std::unique_ptr<FrameWriter> writer;
    std::unique_ptr<juce::AudioFormatWriter> wav;
    juce::AudioBuffer<float> audioFrame { 2, samplesPerFrame };
    juce::int64 frameCount = 0;
    int width = 1920, height = 1080;
    bool finished = false;
};
