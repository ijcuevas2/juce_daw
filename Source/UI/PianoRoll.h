#pragma once

#include "../Daw.h"

class PianoRoll;

class NoteGrid final : public juce::Component
{
public:
    NoteGrid (Daw&, PianoRoll&);
    void paint (juce::Graphics&) override;
    void mouseDown (const juce::MouseEvent&) override;
    void mouseDrag (const juce::MouseEvent&) override;
    void mouseUp (const juce::MouseEvent&) override;
    void mouseMove (const juce::MouseEvent&) override;
    void mouseDoubleClick (const juce::MouseEvent&) override;
    void mouseWheelMove (const juce::MouseEvent&, const juce::MouseWheelDetails&) override;
    bool keyPressed (const juce::KeyPress&) override;

    std::vector<bool> selected;
    void deleteSelected();
    void selectAll();
    bool hasSelection() const;
    void ensureSelectionSize();

private:
    enum class Mode { None, Move, Resize, Select };
    int  noteAt (juce::Point<int>) const;
    juce::Rectangle<float> noteBounds (const Note&) const;
    void beginEdit();
    void extendClipToFitNotes();

    Daw& daw;
    PianoRoll& roll;
    Mode mode = Mode::None;
    int anchorNote = -1;
    double downBeat = 0;
    int downPitch = 0;
    std::vector<Note> original;
    bool snapshotTaken = false;
    juce::Rectangle<int> lasso;
    int previewPitch = -1;
};

class PianoKeys final : public juce::Component
{
public:
    PianoKeys (Daw&, PianoRoll&);
    void paint (juce::Graphics&) override;
    void mouseDown (const juce::MouseEvent&) override;
    void mouseUp (const juce::MouseEvent&) override;

private:
    Daw& daw;
    PianoRoll& roll;
    int held = -1;
};

/** Velocity / CC / pitch-bend editor under the note grid. */
class ControllerLane final : public juce::Component
{
public:
    ControllerLane (Daw&, PianoRoll&);
    void paint (juce::Graphics&) override;
    void mouseDown (const juce::MouseEvent&) override;
    void mouseDrag (const juce::MouseEvent&) override;
    void mouseUp (const juce::MouseEvent&) override;

    int target = 0;   // 0 = velocity, 1 = pitch bend, 2 = channel pressure, 3+ = CC (target - 3 + 1 => CC numbers via table)
    static const std::vector<std::pair<juce::String, int>>& targets();   // name, CC number (-1 vel, -2 bend, -3 pressure)

private:
    void editAt (juce::Point<int>, bool erase);
    Daw& daw;
    PianoRoll& roll;
    bool snapshotTaken = false;
    juce::Point<int> lastPos;
};

class PianoRoll final : public juce::Component,
                        private juce::ChangeListener,
                        private juce::Timer
{
public:
    explicit PianoRoll (Daw&);
    ~PianoRoll() override;

    void paint (juce::Graphics&) override;
    void resized() override;

    int rowHeight = 14;
    static constexpr int keyWidth  = 90;
    static constexpr int toolbarHeight = 64;
    static constexpr int laneHeight = 90;

    double pixelsPerBeat = 80.0;
    bool drumMode = false, showGhosts = true;
    int scaleRoot = 0, scaleType = -1;   // -1 = no scale highlighting

    Clip* getClip() const;
    Track* getTrack() const;
    float  beatToX (double beat) const  { return (float) (beat * pixelsPerBeat); }
    double xToBeat (float x) const      { return x / pixelsPerBeat; }
    int    yToPitch (int y) const       { return 127 - y / rowHeight; }
    int    pitchToY (int pitch) const   { return (127 - pitch) * rowHeight; }
    juce::String rowName (int pitch) const;
    int    viewX() const;

    void layoutGrid();
    void zoom (double factor);
    void updateVelocitySlider();
    void previewNoteOn (int pitch, float velocity);
    void previewNoteOff (int pitch);
    void quantizeSelection (bool ends);
    void humanizeSelection();
    void snapSelectionToScale();

    NoteGrid grid;
    PianoKeys keys;
    ControllerLane lane;

private:
    void changeListenerCallback (juce::ChangeBroadcaster*) override;
    void timerCallback() override;

    struct GridViewport final : public juce::Viewport
    {
        std::function<void()> onScroll;
        void visibleAreaChanged (const juce::Rectangle<int>&) override { if (onScroll) onScroll(); }
    };

    Daw& daw;
    GridViewport viewport;
    juce::Component keysHolder, laneHolder;
    juce::Label title;
    juce::Slider velocity { juce::Slider::LinearHorizontal, juce::Slider::TextBoxRight };
    juce::Label velocityLabel { {}, "Velocity" };
    juce::TextButton zoomIn { "+" }, zoomOut { "-" }, quantizeButton { "Quantize" }, humanizeButton { "Humanize" },
                     drumButton { "Drum Mode" }, ghostButton { "Ghosts" }, scaleSnapButton { "Snap to Scale" };
    juce::ComboBox quantizeStrength, scaleRootBox, scaleTypeBox, laneBox;
    juce::uint32 shownClip = 0;
    size_t shownNoteCount = 0;
    double lastPlayhead = -1;
};
