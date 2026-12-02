#pragma once

#include "../Daw.h"

class ArrangementView;

/** Vertical layout of one visible track: clip area + optional automation lane. */
struct TrackRow
{
    juce::uint32 trackId = 0;
    int y = 0, clipH = 76, laneH = 0;
    int bottom() const { return y + clipH + laneH; }
};

//==============================================================================
class TrackHeader final : public juce::Component
{
public:
    TrackHeader (Daw&, ArrangementView&, juce::uint32 trackId);
    void paint (juce::Graphics&) override;
    void resized() override;
    void mouseDown (const juce::MouseEvent&) override;
    void mouseDrag (const juce::MouseEvent&) override;
    void mouseUp (const juce::MouseEvent&) override;
    void mouseMove (const juce::MouseEvent&) override;
    void refresh();

    const juce::uint32 trackId;

private:
    void showMenu();
    void rebuildLaneCombo();

    Daw& daw;
    ArrangementView& view;
    juce::Label name;
    juce::TextButton muteButton { "M" }, soloButton { "S" }, armButton { "R" }, monitorButton { "I" },
                     autoButton { "A" }, foldButton { "-" };
    juce::Slider volume { juce::Slider::LinearHorizontal, juce::Slider::NoTextBox };
    juce::ComboBox laneCombo, modeCombo;
    juce::StringArray laneIds;
    bool resizing = false;
    int resizeStartHeight = 0;
};

//==============================================================================
class TimelineRuler final : public juce::Component,
                            public juce::SettableTooltipClient
{
public:
    TimelineRuler (Daw&, ArrangementView&);
    void paint (juce::Graphics&) override;
    void mouseDown (const juce::MouseEvent&) override;
    void mouseDrag (const juce::MouseEvent&) override;
    void mouseUp (const juce::MouseEvent&) override;
    void mouseDoubleClick (const juce::MouseEvent&) override;

    static constexpr int markerH = 15, tempoH = 15;

private:
    void showMenu (double beat);
    int markerAt (int x) const;
    int tempoAt (int x) const;

    Daw& daw;
    ArrangementView& view;
    double loopAnchor = 0;
    int dragMarker = -1;
    bool markerSnapshot = false;
};

//==============================================================================
/** Whole-song overview with a draggable visible-range window. */
class OverviewBar final : public juce::Component,
                          public juce::SettableTooltipClient
{
public:
    OverviewBar (Daw&, ArrangementView&);
    void paint (juce::Graphics&) override;
    void mouseDown (const juce::MouseEvent&) override;
    void mouseDrag (const juce::MouseEvent&) override;

private:
    double totalBeats() const;
    Daw& daw;
    ArrangementView& view;
};

//==============================================================================
class LaneArea final : public juce::Component,
                       public juce::FileDragAndDropTarget,
                       public juce::DragAndDropTarget
{
public:
    LaneArea (Daw&, ArrangementView&);
    void paint (juce::Graphics&) override;
    void mouseMove (const juce::MouseEvent&) override;
    void mouseDown (const juce::MouseEvent&) override;
    void mouseDrag (const juce::MouseEvent&) override;
    void mouseUp (const juce::MouseEvent&) override;
    void mouseDoubleClick (const juce::MouseEvent&) override;
    void mouseWheelMove (const juce::MouseEvent&, const juce::MouseWheelDetails&) override;

    bool isInterestedInFileDrag (const juce::StringArray&) override;
    void filesDropped (const juce::StringArray&, int x, int y) override;
    bool isInterestedInDragSource (const SourceDetails&) override;
    void itemDropped (const SourceDetails&) override;

    void importFiles (const juce::StringArray& files, Track* target, double beat);
    void showClipMenu (Clip&);

private:
    enum class Mode { None, Move, ResizeRight, TrimLeft, FadeIn, FadeOut, Lasso, AutoPoint, AutoDraw, AutoCurve };

    Clip*  clipAt (juce::Point<int>, Track** owner = nullptr) const;
    Track* trackAtY (int y) const;
    const TrackRow* rowAtY (int y) const;
    juce::Rectangle<float> clipBounds (const Clip&, const TrackRow&) const;
    void drawClip (juce::Graphics&, const Clip&, juce::Rectangle<float>, bool selected) const;
    void drawAutomation (juce::Graphics&, Track&, const TrackRow&) const;
    Mode modeFor (const Clip&, const TrackRow&, juce::Point<int>) const;
    void showLaneMenu (Track*, double beat);
    void showAutomationPointMenu (Track&, AutomationLane&, int pointIndex);

    // automation lane helpers
    float  laneValueForY (const TrackRow&, int y) const;
    float  laneYForValue (const TrackRow&, float v) const;
    int    automationPointAt (Track&, const TrackRow&, juce::Point<int>) const;

    Daw& daw;
    ArrangementView& view;

    Mode mode = Mode::None;
    juce::uint32 dragClip = 0, dragTrack = 0;
    double grabOffset = 0, origStart = 0, origLength = 0, origOffset = 0, origFade = 0;
    std::map<juce::uint32, double> origStarts;
    std::vector<Note> origNotes;
    std::vector<CCPoint> origCC;
    bool snapshotTaken = false;
    juce::Rectangle<int> lasso;
    std::set<juce::uint32> lassoBase;
    int dragPoint = -1;
    double lastDrawBeat = -1;
    float curveStart = 0;
};

//==============================================================================
class ArrangementView final : public juce::Component,
                              private juce::ChangeListener,
                              private juce::ScrollBar::Listener,
                              private juce::Timer
{
public:
    explicit ArrangementView (Daw&);
    ~ArrangementView() override;

    void paint (juce::Graphics&) override;
    void resized() override;

    static constexpr int headerWidth = 230;
    static constexpr int overviewHeight = 18;
    static constexpr int rulerHeight = TimelineRuler::markerH + TimelineRuler::tempoH + 22;
    static constexpr int automationHeight = 70;

    double pixelsPerBeat = 28.0;
    double scrollBeats = 0.0;

    float  beatToX (double beat) const { return (float) ((beat - scrollBeats) * pixelsPerBeat); }
    double xToBeat (float x) const     { return juce::jmax (0.0, x / pixelsPerBeat + scrollBeats); }
    void   zoom (double factor, float anchorX);
    void   zoomVertical (double factor);
    void   scrollBy (double beats);
    void   scrollTo (double beat);
    void   updateScrollBar();
    double visibleBeats() const;

    std::vector<TrackRow> rows;
    const TrackRow* findRow (juce::uint32 trackId) const;
    void relayout();

    LaneArea& getLanes() { return lanes; }

private:
    void changeListenerCallback (juce::ChangeBroadcaster*) override;
    void scrollBarMoved (juce::ScrollBar*, double newRangeStart) override;
    void timerCallback() override;
    void rebuildHeaders();
    void computeRows();

    Daw& daw;
    OverviewBar overview;
    TimelineRuler ruler;
    juce::Viewport viewport;
    juce::Component content;
    LaneArea lanes;
    juce::OwnedArray<TrackHeader> headers;
    juce::ScrollBar hScroll { false };
    double lastPlayhead = -1;
};
