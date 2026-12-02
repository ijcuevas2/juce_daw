#include "ArrangementView.h"
#include "Dialogs.h"
#include "../MidiTools.h"

static bool isAudioFile (const juce::File& f) { return f.hasFileExtension ("wav;aif;aiff;flac;ogg;mp3"); }
static bool isMidiFile (const juce::File& f)  { return f.hasFileExtension ("mid;midi"); }

static const juce::uint32 clipPalette[] = { 0xff4fa3e0, 0xffe0844f, 0xff6fcf7f, 0xffd96bb5, 0xffe0c94f, 0xff8f7ae6,
                                            0xff4fd1c5, 0xffe05c5c, 0xff9aa5b1, 0xffb4d455 };

static void addColourMenu (juce::PopupMenu& m, int baseId)
{
    juce::PopupMenu colours;
    static const char* names[] = { "Blue", "Orange", "Green", "Pink", "Yellow", "Purple", "Teal", "Red", "Grey", "Lime" };
    for (int i = 0; i < (int) std::size (clipPalette); ++i)
        colours.addColouredItem (baseId + i, names[i], juce::Colour (clipPalette[i]));
    m.addSubMenu ("Colour", colours);
}

//==============================================================================
// TrackHeader
//==============================================================================
TrackHeader::TrackHeader (Daw& d, ArrangementView& v, juce::uint32 id) : trackId (id), daw (d), view (v)
{
    name.setEditable (false, true, false);
    name.setFont (juce::FontOptions (14.0f, juce::Font::bold));
    name.setColour (juce::Label::textColourId, Theme::text);
    name.onTextChange = [this]
    {
        if (auto* t = daw.project->findTrack (trackId))
        {
            daw.snapshot ("Rename Track");
            t->name = name.getText();
            daw.project->changed();
        }
    };
    name.setInterceptsMouseClicks (false, false);
    addAndMakeVisible (name);

    auto setupToggle = [this] (juce::TextButton& b, juce::Colour on, const juce::String& tip, std::function<void (Track&, bool)> apply)
    {
        b.setClickingTogglesState (true);
        b.setColour (juce::TextButton::buttonOnColourId, on);
        b.setWantsKeyboardFocus (false);
        b.setTooltip (tip);
        b.onClick = [this, &b, apply]
        {
            if (auto* t = daw.project->findTrack (trackId))
            {
                apply (*t, b.getToggleState());
                daw.project->changed();
            }
        };
        addAndMakeVisible (b);
    };
    setupToggle (muteButton, juce::Colour (0xffe0a84f), "Mute", [] (Track& t, bool s) { t.mute = s; });
    setupToggle (soloButton, juce::Colour (0xff4fd17a), "Solo", [] (Track& t, bool s) { t.solo = s; });
    setupToggle (armButton, Theme::record, "Arm for recording", [] (Track& t, bool s) { t.armed = s; });
    setupToggle (monitorButton, juce::Colour (0xff4fd1c5), "Input monitoring (hear the input while armed)", [] (Track& t, bool s) { t.monitor = s; });
    setupToggle (autoButton, Theme::accent, "Show automation lane", [this] (Track& t, bool s) { t.showAutomation = s; view.relayout(); });
    foldButton.setWantsKeyboardFocus (false);
    foldButton.setTooltip ("Fold / unfold the tracks routed into this bus");
    foldButton.onClick = [this]
    {
        if (auto* t = daw.project->findTrack (trackId))
        {
            t->collapsed = ! t->collapsed;
            daw.project->changed();
        }
    };
    addAndMakeVisible (foldButton);

    volume.setRange (0.0, 1.5);
    volume.setDoubleClickReturnValue (true, 0.8);
    volume.setWantsKeyboardFocus (false);
    volume.setTooltip ("Track volume");
    volume.onDragStart = [this]
    {
        daw.snapshot ("Volume");
        if (auto* t = daw.project->findTrack (trackId)) daw.paramTouched (*t, "vol", (float) volume.getValue() / 1.5f, 1);
    };
    volume.onDragEnd = [this] { if (auto* t = daw.project->findTrack (trackId)) daw.paramTouched (*t, "vol", (float) volume.getValue() / 1.5f, 2); };
    volume.onValueChange = [this]
    {
        if (auto* t = daw.project->findTrack (trackId))
        {
            t->volume = (float) volume.getValue();
            daw.paramTouched (*t, "vol", (float) volume.getValue() / 1.5f, 0);
        }
    };
    addAndMakeVisible (volume);

    modeCombo.addItemList ({ "Off", "Read", "Touch", "Latch", "Write" }, 1);
    modeCombo.setTooltip ("Automation mode");
    modeCombo.setWantsKeyboardFocus (false);
    modeCombo.onChange = [this] { if (auto* t = daw.project->findTrack (trackId)) t->autoMode = modeCombo.getSelectedItemIndex(); };
    addChildComponent (modeCombo);

    laneCombo.setTooltip ("Parameter shown in the automation lane");
    laneCombo.setWantsKeyboardFocus (false);
    laneCombo.onChange = [this]
    {
        if (auto* t = daw.project->findTrack (trackId); t != nullptr && laneCombo.getSelectedItemIndex() >= 0
                                                       && laneCombo.getSelectedItemIndex() < laneIds.size())
        {
            t->shownLane = laneIds[laneCombo.getSelectedItemIndex()];
            daw.project->changed();
        }
    };
    addChildComponent (laneCombo);

    refresh();
}

void TrackHeader::rebuildLaneCombo()
{
    auto* t = daw.project->findTrack (trackId);
    if (t == nullptr) return;
    auto ids = Project::automatableParams (*t);
    if (ids != laneIds)
    {
        laneIds = ids;
        laneCombo.clear (juce::dontSendNotification);
        for (int i = 0; i < ids.size(); ++i)
        {
            auto label = daw.project->paramName (*t, ids[i]);
            if (auto* l = t->findLane (ids[i]); l != nullptr && ! l->points.empty()) label = "* " + label;
            laneCombo.addItem (label, i + 1);
        }
    }
    laneCombo.setSelectedItemIndex (laneIds.indexOf (t->shownLane), juce::dontSendNotification);
}

void TrackHeader::refresh()
{
    auto* t = daw.project->findTrack (trackId);
    if (t == nullptr)
        return;
    if (! name.isBeingEdited())
        name.setText (t->name, juce::dontSendNotification);
    muteButton.setToggleState (t->mute.load(), juce::dontSendNotification);
    soloButton.setToggleState (t->solo.load(), juce::dontSendNotification);
    armButton.setToggleState (t->armed.load(), juce::dontSendNotification);
    monitorButton.setToggleState (t->monitor.load(), juce::dontSendNotification);
    autoButton.setToggleState (t->showAutomation, juce::dontSendNotification);
    armButton.setVisible (! t->isBus());
    monitorButton.setVisible (t->type == Track::Type::Audio);
    bool hasChildren = false;
    for (auto& o : daw.project->tracks) hasChildren |= o->output.load() == trackId;
    foldButton.setVisible (t->isBus() && hasChildren);
    foldButton.setButtonText (t->collapsed ? "+" : "-");
    if (! volume.isMouseButtonDown())
        volume.setValue (t->volume.load(), juce::dontSendNotification);
    modeCombo.setVisible (t->showAutomation);
    laneCombo.setVisible (t->showAutomation);
    modeCombo.setSelectedItemIndex (t->autoMode.load(), juce::dontSendNotification);
    if (t->showAutomation) rebuildLaneCombo();
    resized();
    repaint();
}

void TrackHeader::paint (juce::Graphics& g)
{
    auto* t = daw.project->findTrack (trackId);
    if (t == nullptr)
        return;

    const bool selected = daw.selectedTrack == trackId;
    g.fillAll (selected ? Theme::panelLight : Theme::panel);

    int indent = 0;
    for (auto out = t->output.load(); out != 0 && indent < 40; indent += 10)
        if (auto* b = daw.project->findTrack (out)) out = b->output.load(); else break;

    g.setColour (t->colour);
    g.fillRect (indent, 0, 5, t->height);

    g.setColour (Theme::textDim);
    g.setFont (juce::FontOptions (10.5f));
    juce::String typeText = t->isBus() ? "BUS" : t->type == Track::Type::Midi ? "MIDI" : "AUDIO";
    if (t->frozen) typeText = "FROZEN";
    g.drawText (typeText, getWidth() - 56, 6, 48, 14, juce::Justification::centredRight);

    juce::String info;
    if (! t->plugins.empty()) info << (int) t->plugins.size() << " fx  ";
    if (t->output.load() != 0)
        if (auto* b = daw.project->findTrack (t->output.load())) info << "> " << b->name;
    if (info.isNotEmpty() && t->height >= 60)
        g.drawText (info, 12 + indent, t->height - 18, getWidth() - 20 - indent, 14, juce::Justification::centredRight, true);

    if (t->showAutomation)
    {
        g.setColour (Theme::background.withAlpha (0.5f));
        g.fillRect (0, t->height, getWidth(), getHeight() - t->height);
    }

    g.setColour (Theme::background);
    g.drawHorizontalLine (getHeight() - 1, 0.0f, (float) getWidth());
}

void TrackHeader::resized()
{
    auto* t = daw.project->findTrack (trackId);
    if (t == nullptr) return;
    int indent = 0;
    for (auto out = t->output.load(); out != 0 && indent < 40; indent += 10)
        if (auto* b = daw.project->findTrack (out)) out = b->output.load(); else break;

    auto r = juce::Rectangle<int> (0, 0, getWidth(), t->height).reduced (10, 5).withTrimmedLeft (2 + indent);
    auto top = r.removeFromTop (22);
    if (foldButton.isVisible()) { foldButton.setBounds (top.removeFromLeft (20)); top.removeFromLeft (3); }
    name.setBounds (top.withTrimmedRight (50));
    r.removeFromTop (3);

    auto row = r.removeFromTop (20);
    const bool tall = t->height >= 66;
    for (auto* b : { &muteButton, &soloButton, &armButton, &monitorButton, &autoButton })
    {
        if (! b->isVisible()) continue;
        b->setBounds (row.removeFromLeft (24));
        row.removeFromLeft (3);
    }
    row.removeFromLeft (5);
    volume.setVisible (true);
    if (tall)
    {
        r.removeFromTop (3);
        volume.setBounds (r.removeFromTop (18).withTrimmedRight (60));
    }
    else
    {
        volume.setBounds (row);
    }

    if (t->showAutomation)
    {
        auto lane = juce::Rectangle<int> (0, t->height, getWidth(), getHeight() - t->height).reduced (10, 6).withTrimmedLeft (indent);
        laneCombo.setBounds (lane.removeFromTop (22));
        lane.removeFromTop (4);
        modeCombo.setBounds (lane.removeFromTop (22).withWidth (100));
    }
}

void TrackHeader::mouseMove (const juce::MouseEvent& e)
{
    auto* t = daw.project->findTrack (trackId);
    const bool nearEdge = t != nullptr && std::abs (e.y - t->height) < 4;
    setMouseCursor (nearEdge ? juce::MouseCursor::UpDownResizeCursor : juce::MouseCursor::NormalCursor);
}

void TrackHeader::mouseDown (const juce::MouseEvent& e)
{
    auto* t = daw.project->findTrack (trackId);
    if (t != nullptr && std::abs (e.y - t->height) < 4)
    {
        resizing = true;
        resizeStartHeight = t->height;
        return;
    }
    daw.selectTrack (trackId);
    if (e.mods.isPopupMenu())
        showMenu();
    else if (e.getNumberOfClicks() >= 2 && name.getBounds().contains (e.getPosition()))
        name.showEditor();
}

void TrackHeader::mouseDrag (const juce::MouseEvent& e)
{
    if (! resizing) return;
    if (auto* t = daw.project->findTrack (trackId))
    {
        t->height = juce::jlimit (36, 300, resizeStartHeight + e.getDistanceFromDragStartY());
        view.relayout();
    }
}

void TrackHeader::mouseUp (const juce::MouseEvent&)
{
    resizing = false;
}

void TrackHeader::showMenu()
{
    auto* t = daw.project->findTrack (trackId);
    if (t == nullptr) return;

    juce::PopupMenu m;
    m.addItem (1, "Rename");
    addColourMenu (m, 100);
    juce::PopupMenu heights;
    heights.addItem (20, "Small");
    heights.addItem (21, "Medium");
    heights.addItem (22, "Large");
    m.addSubMenu ("Height", heights);
    m.addSeparator();

    juce::PopupMenu outputs;
    outputs.addItem (300, "Master", true, t->output.load() == 0);
    juce::PopupMenu sends;
    auto buses = daw.project->getBuses();
    for (int i = 0; i < (int) buses.size(); ++i)
    {
        auto* b = buses[(size_t) i];
        if (b == t) continue;
        const bool cycle = daw.project->wouldCreateCycle (t->id, b->id);
        outputs.addItem (301 + i, b->name, ! cycle, t->output.load() == b->id);
        sends.addItem (400 + i, b->name, ! cycle && t->findSend (b->id) == nullptr, t->findSend (b->id) != nullptr);
    }
    m.addSubMenu ("Output", outputs);
    m.addSubMenu ("Add Send", sends, ! buses.empty());
    m.addSeparator();

    if (t->type == Track::Type::Midi)
    {
        juce::PopupMenu mpe;
        mpe.addItem (50, "Enabled (one channel per note)", true, t->mpe.load());
        mpe.addSeparator();
        const float ranges[] = { 2.0f, 12.0f, 24.0f, 48.0f, 96.0f };
        for (int i = 0; i < 5; ++i)
            mpe.addItem (51 + i, "Pitch-Bend Range: " + juce::String ((int) ranges[i]) + " semitones", true,
                         std::abs (t->bendRange.load() - ranges[i]) < 0.01f);
        m.addSubMenu ("MPE", mpe);
        m.addSeparator();
    }
    if (! t->isBus())
    {
        m.addItem (30, t->frozen ? "Unfreeze" : "Freeze (render to audio to save CPU)");
        m.addItem (31, "Bounce in Place");
    }
    m.addItem (32, "Duplicate Track");
    m.addItem (2, "Move Up");
    m.addItem (3, "Move Down");
    m.addSeparator();
    m.addItem (4, "Delete Track");

    m.showMenuAsync (juce::PopupMenu::Options().withTargetComponent (this), [this, safe = juce::Component::SafePointer (this), buses] (int r)
    {
        if (safe == nullptr || r == 0) return;
        auto& d = daw;
        const auto id = trackId;
        auto* tr = d.project->findTrack (id);
        if (tr == nullptr) return;
        const int index = d.project->indexOfTrack (id);
        if (r == 1)      name.showEditor();
        else if (r >= 100 && r < 120) { d.snapshot ("Track Colour"); tr->colour = juce::Colour (clipPalette[r - 100]); for (auto& c : tr->clips) c->colour = tr->colour; d.project->changed(); }
        else if (r >= 20 && r <= 22) { tr->height = r == 20 ? 44 : r == 21 ? 76 : 130; view.relayout(); }
        else if (r == 50) { d.snapshot ("MPE"); tr->mpe = ! tr->mpe.load(); if (tr->mpe.load() && tr->bendRange.load() < 12.0f) tr->bendRange = 48.0f; d.project->changed(); }
        else if (r >= 51 && r <= 55) { const float ranges[] = { 2.0f, 12.0f, 24.0f, 48.0f, 96.0f }; d.snapshot ("Pitch-Bend Range"); tr->bendRange = ranges[r - 51]; d.project->changed(); }
        else if (r == 300) { d.snapshot ("Route Track"); d.project->setOutput (*tr, 0); }
        else if (r > 300 && r < 400) { d.snapshot ("Route Track"); d.project->setOutput (*tr, buses[(size_t) (r - 301)]->id); }
        else if (r >= 400 && r < 500) { d.snapshot ("Add Send"); d.project->addSend (*tr, buses[(size_t) (r - 400)]->id); }
        else if (r == 30 || r == 31)
        {
            if (d.onFreezeRequest) d.onFreezeRequest (id, r == 31);
        }
        else if (r == 32)
        {
            d.snapshot ("Duplicate Track");
            auto xml = d.project->toXml();
            for (auto* tx : xml->getChildWithTagNameIterator ("TRACK"))
                if ((juce::uint32) tx->getIntAttribute ("id") == id)
                {
                    // rebuild the project with a copy of this track inserted after it
                    auto copy = std::make_unique<juce::XmlElement> (*tx);
                    copy->setAttribute ("id", (int) d.project->newId());
                    copy->setAttribute ("name", tr->name + " copy");
                    for (auto* cx : copy->getChildWithTagNameIterator ("CLIP")) cx->setAttribute ("id", (int) d.project->newId());
                    for (auto* px : copy->getChildWithTagNameIterator ("PLUGIN")) px->setAttribute ("uid", (int) d.project->newId());
                    int childIndex = 0;
                    for (auto* child = xml->getFirstChildElement(); child != nullptr && child != tx; child = child->getNextElement()) ++childIndex;
                    xml->insertChildElement (copy.release(), childIndex + 1);
                    xml->setAttribute ("nextId", (int) d.project->newId());
                    break;
                }
            d.project->applyState (*xml, true);
        }
        else if (r == 2) { d.snapshot ("Move Track"); d.project->moveTrack (id, index - 1); }
        else if (r == 3) { d.snapshot ("Move Track"); d.project->moveTrack (id, index + 1); }
        else if (r == 4) { d.snapshot ("Delete Track"); d.project->deleteTrack (id); d.selectTrack (0); }
    });
}

//==============================================================================
// TimelineRuler: markers, tempo / signature changes, bars, loop range
//==============================================================================
TimelineRuler::TimelineRuler (Daw& d, ArrangementView& v) : daw (d), view (v)
{
    setTooltip ("Click: move playhead.  Shift-drag: set loop range.  Double-click: toggle loop.  Right-click: markers, tempo and time signature.");
    setTitle ("Timeline ruler");
}

int TimelineRuler::markerAt (int x) const
{
    auto& ms = daw.project->markers;
    for (int i = 0; i < (int) ms.size(); ++i)
        if (std::abs (view.beatToX (ms[(size_t) i].beat) - (float) x) < 6.0f)
            return i;
    return -1;
}

int TimelineRuler::tempoAt (int x) const
{
    auto& tc = daw.project->tempoChanges;
    for (int i = 0; i < (int) tc.size(); ++i)
        if (std::abs (view.beatToX (tc[(size_t) i].beat) - (float) x) < 6.0f)
            return i;
    return -1;
}

void TimelineRuler::paint (juce::Graphics& g)
{
    g.fillAll (Theme::panel);
    auto& p = *daw.project;
    const int barsTop = markerH + tempoH;

    // marker + tempo lanes
    g.setColour (Theme::background.withAlpha (0.35f));
    g.fillRect (0, 0, getWidth(), markerH);
    g.setColour (Theme::background.withAlpha (0.2f));
    g.fillRect (0, markerH, getWidth(), tempoH);

    g.setFont (juce::FontOptions (10.5f));
    for (auto& m : p.markers)
    {
        const float x = view.beatToX (m.beat);
        juce::Path flag;
        flag.addTriangle (x, 1.0f, x + 8.0f, 1.0f, x, 9.0f);
        g.setColour (juce::Colour (0xffd96bb5));
        g.fillPath (flag);
        g.drawVerticalLine ((int) x, 0.0f, (float) markerH);
        g.setColour (Theme::text);
        g.drawText (m.name, (int) x + 10, 0, 120, markerH, juce::Justification::centredLeft);
    }

    // tempo + signature events
    g.setColour (Theme::textDim);
    g.drawText (juce::String (p.bpm.load(), 1) + " bpm  " + juce::String (p.sigNum.load()) + "/" + juce::String (p.sigDen.load()),
                (int) view.beatToX (0) + 3, markerH, 110, tempoH, juce::Justification::centredLeft);
    for (auto& tc : p.tempoChanges)
    {
        const float x = view.beatToX (tc.beat);
        g.setColour (Theme::accent);
        g.fillRect (x - 1.0f, (float) markerH + 2, 3.0f, (float) tempoH - 4);
        g.drawText (juce::String (tc.bpm, 1), (int) x + 4, markerH, 60, tempoH, juce::Justification::centredLeft);
    }
    for (auto& sc : p.sigChanges)
    {
        const float x = view.beatToX (p.barStart (sc.bar));
        g.setColour (Theme::loop);
        g.drawText (juce::String (sc.num) + "/" + juce::String (sc.den), (int) x + 4, markerH, 40, tempoH, juce::Justification::centredRight);
    }

    // loop range
    const float lx0 = view.beatToX (p.loopStart.load()), lx1 = view.beatToX (p.loopEnd.load());
    g.setColour (Theme::loop.withAlpha (p.loopEnabled.load() ? 0.55f : 0.18f));
    g.fillRect (juce::Rectangle<float> (lx0, (float) barsTop, lx1 - lx0, 6.0f));

    // bars & beats (follows time signatures)
    const double first = view.xToBeat (0.0f), last = view.xToBeat ((float) getWidth());
    const double barPixels = p.barAt (first).length * view.pixelsPerBeat;
    const int barStep = barPixels < 40 ? (barPixels < 20 ? 4 : 2) : 1;
    g.setFont (juce::FontOptions (11.0f));
    p.forEachBar (first, last, [&] (const Project::BarInfo& b)
    {
        const float x = view.beatToX (b.start);
        g.setColour (Theme::textDim);
        g.drawVerticalLine ((int) x, (float) barsTop + 4, (float) getHeight());
        if (b.bar % barStep == 0)
        {
            g.setColour (Theme::text);
            g.drawText (juce::String (b.bar + 1), (int) x + 4, barsTop + 3, 40, 16, juce::Justification::centredLeft);
        }
        if (view.pixelsPerBeat > 10)
        {
            g.setColour (Theme::barLine);
            const double step = 4.0 / b.den;
            for (int k = 1; k < b.num; ++k)
            {
                const int bx = (int) view.beatToX (b.start + k * step);
                g.drawVerticalLine (bx, (float) getHeight() - 6, (float) getHeight());
            }
        }
    });

    // playhead marker
    const float px = view.beatToX (daw.engine->getPosition());
    juce::Path tri;
    tri.addTriangle (px - 6, (float) getHeight() - 10, px + 6, (float) getHeight() - 10, px, (float) getHeight());
    g.setColour (Theme::playhead);
    g.fillPath (tri);

    g.setColour (Theme::background);
    g.drawHorizontalLine (getHeight() - 1, 0.0f, (float) getWidth());
}

void TimelineRuler::mouseDown (const juce::MouseEvent& e)
{
    const double beat = view.xToBeat ((float) e.x);
    dragMarker = -1;
    markerSnapshot = false;

    if (e.mods.isPopupMenu())
    {
        showMenu (beat);
        return;
    }
    if (e.y < markerH)
    {
        dragMarker = markerAt (e.x);
        if (dragMarker >= 0)
        {
            daw.engine->setPosition (daw.project->markers[(size_t) dragMarker].beat);
            return;
        }
    }
    if (e.mods.isShiftDown())
    {
        loopAnchor = daw.snap (beat);
        return;
    }
    daw.engine->setPosition (e.mods.isAltDown() ? beat : daw.snapFloor (beat));
    repaint();
}

void TimelineRuler::mouseDrag (const juce::MouseEvent& e)
{
    const double beat = view.xToBeat ((float) e.x);
    if (dragMarker >= 0)
    {
        if (! markerSnapshot) { daw.snapshot ("Move Marker"); markerSnapshot = true; }
        {
            const juce::ScopedLock sl (daw.project->lock);
            if (dragMarker < (int) daw.project->markers.size())
                daw.project->markers[(size_t) dragMarker].beat = e.mods.isAltDown() ? beat : daw.snap (beat);
        }
        daw.project->changed();
        return;
    }
    if (e.mods.isShiftDown())
    {
        const double b = daw.snap (beat);
        if (std::abs (b - loopAnchor) > 1.0e-6)
        {
            daw.project->loopStart = juce::jmin (loopAnchor, b);
            daw.project->loopEnd   = juce::jmax (loopAnchor, b);
            daw.project->loopEnabled = true;
            daw.project->changed();
        }
    }
    else
    {
        daw.engine->setPosition (e.mods.isAltDown() ? beat : daw.snapFloor (beat));
    }
    repaint();
}

void TimelineRuler::mouseUp (const juce::MouseEvent&)
{
    if (dragMarker >= 0 && markerSnapshot)
    {
        const juce::ScopedLock sl (daw.project->lock);
        std::sort (daw.project->markers.begin(), daw.project->markers.end(), [] (auto& a, auto& b) { return a.beat < b.beat; });
    }
    dragMarker = -1;
}

void TimelineRuler::mouseDoubleClick (const juce::MouseEvent& e)
{
    if (e.y < markerH)
    {
        const int i = markerAt (e.x);
        if (i >= 0)
        {
            const auto id = daw.project->markers[(size_t) i].id;
            Dialogs::askText ("Rename Marker", {}, daw.project->markers[(size_t) i].name, [this, id] (const juce::String& s)
            {
                daw.snapshot ("Rename Marker");
                for (auto& m : daw.project->markers) if (m.id == id) m.name = s;
                daw.project->changed();
            });
        }
        else
        {
            daw.snapshot ("Add Marker");
            daw.project->addMarker (daw.snap (view.xToBeat ((float) e.x)), "Marker " + juce::String ((int) daw.project->markers.size() + 1));
        }
        return;
    }
    if (e.y < markerH + tempoH)
    {
        const int i = tempoAt (e.x);
        const double beat = i >= 0 ? daw.project->tempoChanges[(size_t) i].beat : daw.snapFloor (view.xToBeat ((float) e.x));
        Dialogs::askNumber ("Tempo Change", "BPM from this point on:", daw.project->bpmAt (beat), [this, beat] (double v)
        {
            daw.snapshot ("Tempo Change");
            daw.project->setTempoChange (beat, v);
            daw.project->tempoChanged();
        });
        return;
    }
    daw.project->loopEnabled = ! daw.project->loopEnabled.load();
    daw.project->changed();
}

void TimelineRuler::showMenu (double beat)
{
    auto& p = *daw.project;
    const auto bar = p.barAt (beat);
    const int mi = markerAt ((int) view.beatToX (beat));
    const int ti = tempoAt ((int) view.beatToX (beat));
    bool sigHere = false;
    for (auto& sc : p.sigChanges) sigHere |= sc.bar == bar.bar && std::abs (p.barStart (sc.bar) - beat) < 1.0;

    juce::PopupMenu m;
    m.addItem (1, "Add Marker Here");
    if (mi >= 0) { m.addItem (2, "Rename Marker..."); m.addItem (3, "Delete Marker"); }
    m.addSeparator();
    m.addItem (4, "Add Tempo Change Here...");
    if (ti >= 0) m.addItem (5, "Delete Tempo Change");
    m.addItem (6, "Set Time Signature from Bar " + juce::String (bar.bar + 1) + "...");
    if (sigHere) m.addItem (7, "Remove Time Signature Change");
    m.addSeparator();
    m.addItem (8, "Set Loop to This Bar");

    const double snapped = daw.snapFloor (beat);
    m.showMenuAsync (juce::PopupMenu::Options(), [this, beat, snapped, bar, mi, ti] (int r)
    {
        auto& pr = *daw.project;
        switch (r)
        {
            case 1: daw.snapshot ("Add Marker"); pr.addMarker (daw.snap (beat), "Marker " + juce::String ((int) pr.markers.size() + 1)); break;
            case 2:
            {
                const auto id = pr.markers[(size_t) mi].id;
                Dialogs::askText ("Rename Marker", {}, pr.markers[(size_t) mi].name, [this, id] (const juce::String& s)
                {
                    daw.snapshot ("Rename Marker");
                    for (auto& mk : daw.project->markers) if (mk.id == id) mk.name = s;
                    daw.project->changed();
                });
                break;
            }
            case 3: daw.snapshot ("Delete Marker"); pr.removeMarker (pr.markers[(size_t) mi].id); break;
            case 4:
                Dialogs::askNumber ("Tempo Change", "BPM from this point on:", pr.bpmAt (snapped), [this, snapped] (double v)
                {
                    daw.snapshot ("Tempo Change");
                    daw.project->setTempoChange (snapped, v);
                    daw.project->tempoChanged();
                });
                break;
            case 5: daw.snapshot ("Delete Tempo Change"); pr.removeTempoChange (pr.tempoChanges[(size_t) ti].beat); pr.tempoChanged(); break;
            case 6:
                Dialogs::askText ("Time Signature", "From bar " + juce::String (bar.bar + 1) + " (e.g. 3/4, 6/8):",
                                  juce::String (bar.num) + "/" + juce::String (bar.den), [this, bar] (const juce::String& s)
                {
                    const int num = s.upToFirstOccurrenceOf ("/", false, false).getIntValue();
                    const int den = s.fromFirstOccurrenceOf ("/", false, false).getIntValue();
                    if (num <= 0 || den <= 0) return;
                    daw.snapshot ("Time Signature");
                    daw.project->setSignatureChange (bar.bar, num, den);
                    daw.project->changed();
                });
                break;
            case 7: daw.snapshot ("Remove Time Signature"); pr.removeSignatureChange (bar.bar); pr.changed(); break;
            case 8: pr.loopStart = bar.start; pr.loopEnd = bar.start + bar.length; pr.loopEnabled = true; pr.changed(); break;
            default: break;
        }
    });
}

//==============================================================================
// OverviewBar
//==============================================================================
OverviewBar::OverviewBar (Daw& d, ArrangementView& v) : daw (d), view (v)
{
    setTitle ("Song overview");
    setTooltip ("Song overview - click or drag to scroll");
}

double OverviewBar::totalBeats() const
{
    return juce::jmax (daw.project->getEndBeat() + 8.0, view.scrollBeats + view.visibleBeats(), 32.0);
}

void OverviewBar::paint (juce::Graphics& g)
{
    g.fillAll (Theme::background.darker (0.2f));
    const double total = totalBeats();
    const float scale = (float) getWidth() / (float) total;
    auto& tracks = daw.project->tracks;
    const float rowH = juce::jmax (1.0f, (float) (getHeight() - 2) / (float) juce::jmax (1, (int) tracks.size()));
    for (int i = 0; i < (int) tracks.size(); ++i)
        for (auto& c : tracks[(size_t) i]->clips)
        {
            g.setColour (c->colour.withAlpha (c->muted ? 0.3f : 0.8f));
            g.fillRect ((float) c->start * scale, 1.0f + i * rowH, juce::jmax (1.0f, (float) c->length * scale), juce::jmax (1.0f, rowH - 0.5f));
        }
    for (auto& m : daw.project->markers)
    {
        g.setColour (juce::Colour (0xffd96bb5));
        g.drawVerticalLine ((int) (m.beat * scale), 0.0f, (float) getHeight());
    }
    const float x0 = (float) view.scrollBeats * scale, w = (float) view.visibleBeats() * scale;
    g.setColour (Theme::text.withAlpha (0.12f));
    g.fillRect (x0, 0.0f, w, (float) getHeight());
    g.setColour (Theme::text.withAlpha (0.6f));
    g.drawRect (x0, 0.0f, w, (float) getHeight(), 1.0f);
    g.setColour (Theme::playhead);
    g.drawVerticalLine ((int) (daw.engine->getPosition() * scale), 0.0f, (float) getHeight());
}

void OverviewBar::mouseDown (const juce::MouseEvent& e) { mouseDrag (e); }

void OverviewBar::mouseDrag (const juce::MouseEvent& e)
{
    const double beat = (double) e.x / juce::jmax (1, getWidth()) * totalBeats();
    view.scrollTo (beat - view.visibleBeats() * 0.5);
}

//==============================================================================
// LaneArea
//==============================================================================
LaneArea::LaneArea (Daw& d, ArrangementView& v) : daw (d), view (v)
{
    setWantsKeyboardFocus (true);
    setTitle ("Arrangement");
}

const TrackRow* LaneArea::rowAtY (int y) const
{
    for (auto& r : view.rows)
        if (y >= r.y && y < r.bottom())
            return &r;
    return nullptr;
}

Track* LaneArea::trackAtY (int y) const
{
    if (auto* r = rowAtY (y))
        return daw.project->findTrack (r->trackId);
    return nullptr;
}

juce::Rectangle<float> LaneArea::clipBounds (const Clip& c, const TrackRow& r) const
{
    const float x0 = view.beatToX (c.start), x1 = view.beatToX (c.end());
    return { x0, (float) (r.y + 3), juce::jmax (4.0f, x1 - x0), (float) (r.clipH - 7) };
}

Clip* LaneArea::clipAt (juce::Point<int> pos, Track** owner) const
{
    auto* r = rowAtY (pos.y);
    if (r == nullptr || pos.y >= r->y + r->clipH) return nullptr;
    auto* t = daw.project->findTrack (r->trackId);
    if (t == nullptr) return nullptr;
    for (auto it = t->clips.rbegin(); it != t->clips.rend(); ++it)
        if (clipBounds (**it, *r).contains (pos.toFloat()))
        {
            if (owner != nullptr) *owner = t;
            return it->get();
        }
    return nullptr;
}

LaneArea::Mode LaneArea::modeFor (const Clip& c, const TrackRow& r, juce::Point<int> pos) const
{
    auto b = clipBounds (c, r);
    if (c.type == Clip::Type::Audio && pos.y < b.getY() + 10)
    {
        const float fi = view.beatToX (c.start + c.fadeIn), fo = view.beatToX (c.end() - c.fadeOut);
        if (std::abs ((float) pos.x - fi) < 6.0f) return Mode::FadeIn;
        if (std::abs ((float) pos.x - fo) < 6.0f) return Mode::FadeOut;
    }
    const float edge = juce::jmin (8.0f, b.getWidth() / 4.0f);
    if (pos.x >= b.getRight() - edge) return Mode::ResizeRight;
    if (pos.x <= b.getX() + edge)     return Mode::TrimLeft;
    return Mode::Move;
}

float LaneArea::laneValueForY (const TrackRow& r, int y) const
{
    const float top = (float) (r.y + r.clipH + 5), h = (float) juce::jmax (8, r.laneH - 10);
    return juce::jlimit (0.0f, 1.0f, 1.0f - ((float) y - top) / h);
}

float LaneArea::laneYForValue (const TrackRow& r, float v) const
{
    const float top = (float) (r.y + r.clipH + 5), h = (float) juce::jmax (8, r.laneH - 10);
    return top + (1.0f - v) * h;
}

int LaneArea::automationPointAt (Track& t, const TrackRow& r, juce::Point<int> p) const
{
    auto* lane = t.findLane (t.shownLane);
    if (lane == nullptr) return -1;
    for (int i = 0; i < (int) lane->points.size(); ++i)
    {
        const auto& pt = lane->points[(size_t) i];
        if (juce::Point<float> (view.beatToX (pt.beat), laneYForValue (r, pt.value)).getDistanceFrom (p.toFloat()) < 6.0f)
            return i;
    }
    return -1;
}

void LaneArea::paint (juce::Graphics& g)
{
    auto& p = *daw.project;
    const auto vis = g.getClipBounds();
    const float gridBottom = (float) getHeight();

    g.fillAll (Theme::background);
    int i = 0;
    for (auto& r : view.rows)
    {
        const bool sel = r.trackId == daw.selectedTrack;
        g.setColour (sel ? Theme::laneAlt.brighter (0.06f) : ((i++ % 2) ? Theme::laneAlt : Theme::lane));
        g.fillRect (0, r.y, getWidth(), r.clipH - 1);
        if (r.laneH > 0)
        {
            g.setColour (Theme::background.withAlpha (0.6f));
            g.fillRect (0, r.y + r.clipH, getWidth(), r.laneH - 1);
        }
    }

    // grid (bars follow time signatures)
    const double first = view.xToBeat ((float) vis.getX()), last = view.xToBeat ((float) vis.getRight());
    p.forEachBar (first, last, [&] (const Project::BarInfo& b)
    {
        g.setColour (Theme::barLine);
        g.drawVerticalLine ((int) view.beatToX (b.start), 0.0f, gridBottom);
        if (view.pixelsPerBeat >= 10)
        {
            g.setColour (Theme::gridLine);
            const double step = 4.0 / b.den;
            for (int k = 1; k < b.num; ++k)
                g.drawVerticalLine ((int) view.beatToX (b.start + k * step), 0.0f, gridBottom);
        }
    });

    for (auto& m : p.markers)
    {
        g.setColour (juce::Colour (0xffd96bb5).withAlpha (0.35f));
        g.drawVerticalLine ((int) view.beatToX (m.beat), 0.0f, gridBottom);
    }

    if (p.loopEnabled.load())
    {
        const float lx0 = view.beatToX (p.loopStart.load()), lx1 = view.beatToX (p.loopEnd.load());
        g.setColour (Theme::loop.withAlpha (daw.engine->punchEnabled.load() ? 0.12f : 0.06f));
        g.fillRect (juce::Rectangle<float> (lx0, 0.0f, lx1 - lx0, gridBottom));
    }

    for (auto& r : view.rows)
    {
        auto* t = p.findTrack (r.trackId);
        if (t == nullptr) continue;
        if (t->frozen)
        {
            g.setColour (Theme::accent.withAlpha (0.08f));
            g.fillRect (0, r.y, getWidth(), r.clipH - 1);
        }
        for (auto& c : t->clips)
        {
            auto b = clipBounds (*c, r);
            if (b.getRight() < (float) vis.getX() || b.getX() > (float) vis.getRight())
                continue;
            drawClip (g, *c, b, daw.isClipSelected (c->id));
        }
        if (t->frozen)
        {
            g.setColour (Theme::text.withAlpha (0.5f));
            g.setFont (juce::FontOptions (12.0f, juce::Font::bold));
            g.drawText ("FROZEN", 8, r.y + 4, 80, 16, juce::Justification::centredLeft);
        }
        if (r.laneH > 0)
            drawAutomation (g, *t, r);
    }

    if (view.rows.empty())
    {
        g.setColour (Theme::textDim);
        g.setFont (juce::FontOptions (15.0f));
        g.drawFittedText ("No tracks yet.\nUse Track > Add MIDI Track / Add Audio Track, or drop audio / MIDI files here.",
                          getLocalBounds().reduced (40), juce::Justification::centred, 3);
    }

    if (mode == Mode::Lasso)
    {
        g.setColour (Theme::accent.withAlpha (0.15f));
        g.fillRect (lasso);
        g.setColour (Theme::accent);
        g.drawRect (lasso);
    }

    const float px = view.beatToX (daw.engine->getPosition());
    g.setColour (daw.engine->isRecording() ? Theme::record : Theme::playhead);
    g.drawLine (px, 0.0f, px, gridBottom, 1.2f);
}

void LaneArea::drawAutomation (juce::Graphics& g, Track& t, const TrackRow& r) const
{
    auto* lane = t.findLane (t.shownLane);
    const float top = (float) (r.y + r.clipH), h = (float) r.laneH;
    g.setColour (Theme::textDim.withAlpha (0.25f));
    g.drawHorizontalLine ((int) laneYForValue (r, 0.5f), 0.0f, (float) getWidth());

    g.setColour (Theme::textDim);
    g.setFont (juce::FontOptions (10.5f));
    g.drawText (daw.project->paramName (t, t.shownLane), 6, (int) top + 2, 300, 12, juce::Justification::centredLeft);

    const auto col = t.colour.brighter (0.3f);
    if (lane == nullptr || lane->points.empty())
    {
        float v = 0;
        if (Project::getParam (t, t.shownLane, v))
        {
            g.setColour (col.withAlpha (0.4f));
            g.drawHorizontalLine ((int) laneYForValue (r, v), 0.0f, (float) getWidth());
        }
        g.setColour (Theme::textDim.withAlpha (0.7f));
        g.drawText ("click to add automation points", 6, (int) (top + h) - 16, 300, 12, juce::Justification::centredLeft);
        return;
    }

    juce::Path path;
    const double b0 = view.xToBeat (0.0f), b1 = view.xToBeat ((float) getWidth());
    bool started = false;
    for (int x = 0; x <= getWidth(); x += 2)
    {
        const double beat = b0 + (b1 - b0) * x / juce::jmax (1, getWidth());
        const float y = laneYForValue (r, lane->valueAt (beat));
        if (! started) { path.startNewSubPath ((float) x, y); started = true; }
        else path.lineTo ((float) x, y);
    }
    g.setColour (col);
    g.strokePath (path, juce::PathStrokeType (1.6f));
    for (auto& pt : lane->points)
    {
        const float x = view.beatToX (pt.beat), y = laneYForValue (r, pt.value);
        if (x < -6 || x > (float) getWidth() + 6) continue;
        g.setColour (Theme::background);
        g.fillEllipse (x - 4, y - 4, 8, 8);
        g.setColour (col);
        g.drawEllipse (x - 4, y - 4, 8, 8, 1.5f);
    }
}

void LaneArea::drawClip (juce::Graphics& g, const Clip& c, juce::Rectangle<float> b, bool selected) const
{
    const auto base = c.colour;
    const float alpha = c.muted ? 0.35f : 1.0f;
    g.setColour (base.withAlpha (0.28f * alpha));
    g.fillRoundedRectangle (b, 4.0f);

    auto header = b.withHeight (16.0f);
    g.setColour (base.withAlpha (0.85f * alpha));
    g.fillRoundedRectangle (header, 4.0f);
    g.fillRect (header.withTrimmedTop (8.0f));

    juce::String label = c.name;
    if (c.muted) label = "[muted] " + label;
    if (c.type == Clip::Type::Audio)
    {
        if (std::abs (c.stretch - 1.0) > 1.0e-3) label << "  x" << juce::String (c.stretch, 2);
        if (std::abs (c.pitch) > 1.0e-3) label << "  " << (c.pitch > 0 ? "+" : "") << juce::String (c.pitch, 1) << "st";
        if (c.reversed) label << "  rev";
        if (c.followTempo) label << "  (tempo)";
        if (std::abs (c.gain - 1.0f) > 1.0e-3f) label << "  " << juce::String (juce::Decibels::gainToDecibels (c.gain), 1) << "dB";
    }
    g.setColour (juce::Colours::black.withAlpha (0.85f));
    g.setFont (juce::FontOptions (11.5f, juce::Font::bold));
    g.drawText (label, header.reduced (5.0f, 0.0f), juce::Justification::centredLeft, true);

    auto body = b.withTrimmedTop (17.0f).reduced (1.0f, 2.0f);
    const auto clipRegion = g.getClipBounds().toFloat().getIntersection (body);
    auto& p = *daw.project;

    if (c.type == Clip::Type::Audio)
    {
        const auto* asset = c.playAsset.get();
        if (asset == nullptr)
        {
            g.setColour (Theme::record);
            g.drawText ("missing: " + c.file.getFileName(), body, juce::Justification::centred, true);
        }
        else
        {
            const auto& peaks = asset->peaks;
            const double peaksPerSecond = asset->sampleRate / AudioAsset::samplesPerPeak;
            const float midY = body.getCentreY(), halfH = body.getHeight() * 0.5f;
            g.setColour (base.brighter (0.4f).withAlpha (alpha));
            const double clipStartSecs = p.beatToSeconds (c.start);
            const double offset = c.sourceOffset * c.stretch;

            const int xStart = (int) juce::jmax (body.getX(), clipRegion.getX());
            const int xEnd   = (int) juce::jmin (body.getRight(), clipRegion.getRight());
            for (int x = xStart; x < xEnd; ++x)
            {
                const double t0 = offset + p.beatToSeconds (view.xToBeat ((float) x)) - clipStartSecs;
                const double t1 = offset + p.beatToSeconds (view.xToBeat ((float) x + 1)) - clipStartSecs;
                int p0 = (int) (t0 * peaksPerSecond), p1 = juce::jmax (p0 + 1, (int) (t1 * peaksPerSecond));
                if (p0 < 0 || p0 >= (int) peaks.size()) continue;
                p1 = juce::jmin (p1, (int) peaks.size());
                float lo = 0, hi = 0;
                for (int k = p0; k < p1; ++k) { lo = juce::jmin (lo, peaks[(size_t) k].first); hi = juce::jmax (hi, peaks[(size_t) k].second); }
                lo *= c.gain; hi *= c.gain;
                g.drawVerticalLine (x, midY - juce::jmin (1.0f, hi) * halfH, midY - juce::jmax (-1.0f, lo) * halfH + 1.0f);
            }

            // fades
            const float fi = view.beatToX (c.start + c.fadeIn), fo = view.beatToX (c.end() - c.fadeOut);
            g.setColour (juce::Colours::black.withAlpha (0.35f));
            if (c.fadeIn > 0)
            {
                juce::Path pth; pth.addTriangle (b.getX(), b.getY(), fi, b.getY(), b.getX(), b.getBottom());
                g.fillPath (pth);
            }
            if (c.fadeOut > 0)
            {
                juce::Path pth; pth.addTriangle (fo, b.getY(), b.getRight(), b.getY(), b.getRight(), b.getBottom());
                g.fillPath (pth);
            }
            g.setColour (juce::Colours::white.withAlpha (0.8f));
            g.fillRect (fi - 3.0f, b.getY(), 6.0f, 6.0f);
            g.fillRect (fo - 3.0f, b.getY(), 6.0f, 6.0f);
        }
    }
    else if (! c.notes.empty())
    {
        int lo = 127, hi = 0;
        for (auto& n : c.notes) { lo = juce::jmin (lo, n.pitch); hi = juce::jmax (hi, n.pitch); }
        lo = juce::jmax (0, lo - 2); hi = juce::jmin (127, hi + 2);
        const float rowH = body.getHeight() / (float) (hi - lo + 1);
        g.setColour (base.brighter (0.5f).withAlpha (alpha));
        for (auto& n : c.notes)
        {
            if (n.start >= c.length || n.start + n.length <= 0) continue;
            const float x0 = view.beatToX (c.start + juce::jmax (0.0, n.start));
            const float x1 = view.beatToX (c.start + juce::jmin (c.length, n.start + n.length));
            const float y  = body.getBottom() - (float) (n.pitch - lo + 1) * rowH;
            g.fillRect (x0, y, juce::jmax (1.5f, x1 - x0 - 1.0f), juce::jmax (1.5f, rowH - 0.5f));
        }
    }

    g.setColour (selected ? juce::Colours::white : base.darker (0.3f));
    g.drawRoundedRectangle (b.reduced (0.5f), 4.0f, selected ? 1.8f : 1.0f);
}

void LaneArea::mouseMove (const juce::MouseEvent& e)
{
    Track* owner = nullptr;
    if (auto* c = clipAt (e.getPosition(), &owner))
    {
        auto m = modeFor (*c, *view.findRow (owner->id), e.getPosition());
        setMouseCursor (m == Mode::Move ? juce::MouseCursor::DraggingHandCursor : juce::MouseCursor::LeftRightResizeCursor);
        return;
    }
    if (auto* r = rowAtY (e.y); r != nullptr && e.y >= r->y + r->clipH)
    {
        setMouseCursor (juce::MouseCursor::CrosshairCursor);
        return;
    }
    setMouseCursor (juce::MouseCursor::NormalCursor);
}

void LaneArea::mouseDown (const juce::MouseEvent& e)
{
    grabKeyboardFocus();
    mode = Mode::None;
    snapshotTaken = false;
    const double beat = view.xToBeat ((float) e.x);

    // ---- automation lane ----
    if (auto* r = rowAtY (e.y); r != nullptr && e.y >= r->y + r->clipH)
    {
        auto* t = daw.project->findTrack (r->trackId);
        if (t == nullptr) return;
        daw.selectTrack (t->id);
        dragTrack = t->id;
        const int pi = automationPointAt (*t, *r, e.getPosition());
        auto* lane = t->findLane (t->shownLane);

        if (e.mods.isPopupMenu())
        {
            if (pi >= 0 && lane != nullptr) showAutomationPointMenu (*t, *lane, pi);
            return;
        }
        daw.snapshot ("Automation");
        snapshotTaken = true;
        auto& l = daw.project->getOrCreateLane (*t, t->shownLane);

        if (e.mods.isCommandDown())
        {
            mode = Mode::AutoDraw;
            lastDrawBeat = -1;
            mouseDrag (e);
            return;
        }
        if (pi >= 0)
        {
            mode = Mode::AutoPoint;
            dragPoint = pi;
            return;
        }
        if (e.mods.isShiftDown() && l.points.size() >= 2)
        {
            // shape the segment under the mouse
            mode = Mode::AutoCurve;
            dragPoint = -1;
            for (int k = 0; k + 1 < (int) l.points.size(); ++k)
                if (l.points[(size_t) k].beat <= beat && l.points[(size_t) k + 1].beat > beat) dragPoint = k;
            curveStart = dragPoint >= 0 ? l.points[(size_t) dragPoint].curve : 0.0f;
            return;
        }
        // add a point; if the lane was empty, also anchor the current value at the start
        {
            const juce::ScopedLock sl (daw.project->lock);
            if (l.points.empty())
            {
                float cur = 0;
                if (Project::getParam (*t, t->shownLane, cur)) l.addPoint (0.0, cur);
            }
            l.addPoint (e.mods.isAltDown() ? beat : daw.snap (beat), laneValueForY (*r, e.y));
        }
        mode = Mode::AutoPoint;
        dragPoint = automationPointAt (*t, *r, e.getPosition());
        daw.project->changed();
        repaint();
        return;
    }

    Track* owner = nullptr;
    auto* c = clipAt (e.getPosition(), &owner);

    if (c == nullptr)
    {
        auto* t = trackAtY (e.y);
        daw.selectTrack (t != nullptr ? t->id : 0);
        if (e.mods.isPopupMenu())
        {
            showLaneMenu (t, beat);
            return;
        }
        if (! (e.mods.isShiftDown() || e.mods.isCommandDown()))
            daw.selectClip (0);
        mode = Mode::Lasso;
        lasso = { e.x, e.y, 0, 0 };
        lassoBase = daw.selectedClips;
        repaint();
        return;
    }

    if (e.mods.isShiftDown() || e.mods.isCommandDown())
    {
        daw.toggleClipSelection (c->id);
        repaint();
        return;
    }
    if (! daw.isClipSelected (c->id))
        daw.selectClip (c->id);
    else
    {
        daw.selectedClip = c->id;
        daw.selectedTrack = owner->id;
        daw.sendChangeMessage();
    }
    repaint();

    if (e.mods.isPopupMenu())
    {
        showClipMenu (*c);
        return;
    }

    mode = modeFor (*c, *view.findRow (owner->id), e.getPosition());
    dragClip = c->id;
    grabOffset = beat - c->start;
    origStart = c->start;
    origLength = c->length;
    origOffset = c->sourceOffset;
    origFade = mode == Mode::FadeIn ? c->fadeIn : c->fadeOut;
    origNotes = c->notes;
    origCC = c->cc;
    origStarts.clear();
    for (auto* sc : daw.getSelectedClips()) origStarts[sc->id] = sc->start;
}

void LaneArea::mouseDrag (const juce::MouseEvent& e)
{
    const double beat = view.xToBeat ((float) e.x);
    const bool noSnap = e.mods.isAltDown();
    auto snap = [&] (double b) { return noSnap ? b : daw.snap (b); };

    if (mode == Mode::Lasso)
    {
        lasso = juce::Rectangle<int> (e.getMouseDownPosition(), e.getPosition());
        std::set<juce::uint32> sel = lassoBase;
        for (auto& r : view.rows)
            if (auto* t = daw.project->findTrack (r.trackId))
                for (auto& c : t->clips)
                    if (clipBounds (*c, r).intersects (lasso.toFloat()))
                        sel.insert (c->id);
        daw.setClipSelection (sel);
        repaint();
        return;
    }

    if (mode == Mode::AutoPoint || mode == Mode::AutoDraw || mode == Mode::AutoCurve)
    {
        auto* t = daw.project->findTrack (dragTrack);
        auto* r = view.findRow (dragTrack);
        if (t == nullptr || r == nullptr) return;
        auto& l = daw.project->getOrCreateLane (*t, t->shownLane);
        const juce::ScopedLock sl (daw.project->lock);
        if (mode == Mode::AutoPoint && juce::isPositiveAndBelow (dragPoint, (int) l.points.size()))
        {
            auto& pt = l.points[(size_t) dragPoint];
            const double lo = dragPoint > 0 ? l.points[(size_t) dragPoint - 1].beat + 1.0e-4 : 0.0;
            const double hi = dragPoint + 1 < (int) l.points.size() ? l.points[(size_t) dragPoint + 1].beat - 1.0e-4 : 1.0e9;
            pt.beat = juce::jlimit (lo, hi, snap (beat));
            pt.value = laneValueForY (*r, e.y);
        }
        else if (mode == Mode::AutoDraw)
        {
            const double b = juce::jmax (0.0, beat);
            if (lastDrawBeat >= 0)
                l.removeRange (juce::jmin (lastDrawBeat, b) + 1.0e-6, juce::jmax (lastDrawBeat, b) - 1.0e-6);
            l.addPoint (b, laneValueForY (*r, e.y));
            lastDrawBeat = b;
        }
        else if (mode == Mode::AutoCurve && juce::isPositiveAndBelow (dragPoint, (int) l.points.size()))
        {
            l.points[(size_t) dragPoint].curve = juce::jlimit (-1.0f, 1.0f, curveStart + (float) e.getDistanceFromDragStartY() / 80.0f);
        }
        daw.project->changed();
        repaint();
        return;
    }

    if (mode == Mode::None || e.mouseWasClicked())
        return;

    Track* owner = nullptr;
    auto* c = daw.project->findClip (dragClip, &owner);
    if (c == nullptr)
        return;

    if (! snapshotTaken)
    {
        daw.snapshot (mode == Mode::Move ? "Move Clip" : mode == Mode::FadeIn || mode == Mode::FadeOut ? "Clip Fade" : "Resize Clip");
        snapshotTaken = true;
    }

    auto& p = *daw.project;
    const double minLen = daw.gridBeats > 0 && ! noSnap ? daw.gridBeats : 0.0625;

    if (mode == Mode::Move)
    {
        const double newStart = juce::jmax (0.0, snap (beat - grabOffset));
        double delta = newStart - origStart;
        for (auto& [id, s] : origStarts) delta = juce::jmax (delta, -s);

        if (origStarts.size() <= 1)
            if (auto* target = trackAtY (e.y); target != nullptr && target != owner && ! target->isBus()
                  && ((target->type == Track::Type::Midi) == (c->type == Clip::Type::Midi)))
            {
                p.moveClipToTrack (c->id, *target);
                daw.selectClip (c->id);
            }
        const juce::ScopedLock sl (p.lock);
        for (auto& [id, s] : origStarts)
            if (auto* sc = p.findClip (id)) sc->start = s + delta;
        if (origStarts.empty()) c->start = origStart + delta;
    }
    else if (mode == Mode::ResizeRight)
    {
        double len = juce::jmax (minLen, snap (beat) - c->start);
        if (c->type == Clip::Type::Audio) len = juce::jmin (len, p.clipMaxLength (*c));
        const juce::ScopedLock sl (p.lock);
        c->length = len;
    }
    else if (mode == Mode::TrimLeft)
    {
        const double origEnd = origStart + origLength;
        double newStart = juce::jlimit (0.0, origEnd - minLen, snap (beat));
        if (c->type == Clip::Type::Audio)
        {
            // can't extend before the start of the audio
            const double earliestSecs = p.beatToSeconds (origStart) - origOffset * c->stretch;
            newStart = juce::jmax (newStart, p.secondsToBeat (juce::jmax (0.0, earliestSecs)));
        }
        const double delta = newStart - origStart;
        const juce::ScopedLock sl (p.lock);
        c->start = newStart;
        c->length = origEnd - newStart;
        if (c->type == Clip::Type::Audio)
        {
            c->sourceOffset = juce::jmax (0.0, origOffset + (p.beatToSeconds (newStart) - p.beatToSeconds (origStart)) / c->stretch);
        }
        else
        {
            c->notes = origNotes;
            for (auto& n : c->notes) n.start -= delta;
            c->cc = origCC;
            for (auto& ev : c->cc) ev.beat -= delta;
        }
    }
    else if (mode == Mode::FadeIn || mode == Mode::FadeOut)
    {
        const double d = mode == Mode::FadeIn ? beat - c->start : c->end() - beat;
        const juce::ScopedLock sl (p.lock);
        const double v = juce::jlimit (0.0, c->length * 0.95, noSnap ? d : juce::jmax (0.0, d));
        (mode == Mode::FadeIn ? c->fadeIn : c->fadeOut) = v;
    }

    p.changed();
    repaint();
}

void LaneArea::mouseUp (const juce::MouseEvent&)
{
    if (mode == Mode::TrimLeft && snapshotTaken)
        if (auto* c = daw.project->findClip (dragClip); c != nullptr && c->type == Clip::Type::Midi)
        {
            const juce::ScopedLock sl (daw.project->lock);
            c->notes.erase (std::remove_if (c->notes.begin(), c->notes.end(), [] (const Note& n) { return n.start < 0; }), c->notes.end());
            c->cc.erase (std::remove_if (c->cc.begin(), c->cc.end(), [] (const CCPoint& ev) { return ev.beat < 0; }), c->cc.end());
        }
    if (mode == Mode::Move && snapshotTaken)
        for (auto& [id, s] : origStarts)
            if (auto* c = daw.project->findClip (id); c != nullptr && c->followTempo)
                daw.project->updateClipAsset (*c);
    mode = Mode::None;
    lasso = {};
    origNotes.clear();
    repaint();
}

void LaneArea::mouseDoubleClick (const juce::MouseEvent& e)
{
    if (auto* r = rowAtY (e.y); r != nullptr && e.y >= r->y + r->clipH)
    {
        auto* t = daw.project->findTrack (r->trackId);
        auto* lane = t != nullptr ? t->findLane (t->shownLane) : nullptr;
        const int pi = t != nullptr ? automationPointAt (*t, *r, e.getPosition()) : -1;
        if (lane != nullptr && pi >= 0)
        {
            daw.snapshot ("Delete Automation Point");
            const juce::ScopedLock sl (daw.project->lock);
            lane->points.erase (lane->points.begin() + pi);
            daw.project->changed();
        }
        return;
    }

    if (auto* c = clipAt (e.getPosition()))
    {
        if (c->type == Clip::Type::Midi && daw.openPianoRoll)
            daw.openPianoRoll();
        return;
    }

    if (auto* t = trackAtY (e.y); t != nullptr && t->type == Track::Type::Midi)
    {
        daw.snapshot ("Create MIDI Clip");
        const auto bar = daw.project->barAt (view.xToBeat ((float) e.x));
        if (auto* c = daw.project->addMidiClip (*t, bar.start, bar.length))
            daw.selectClip (c->id);
    }
}

void LaneArea::mouseWheelMove (const juce::MouseEvent& e, const juce::MouseWheelDetails& w)
{
    if ((e.mods.isCommandDown() || e.mods.isCtrlDown()) && e.mods.isShiftDown())
    {
        view.zoomVertical (w.deltaY > 0 ? 1.1 : 1.0 / 1.1);
        return;
    }
    if (e.mods.isCommandDown() || e.mods.isCtrlDown())
    {
        view.zoom (w.deltaY > 0 ? 1.15 : 1.0 / 1.15, (float) e.x);
        return;
    }
    if (e.mods.isAltDown())
        if (auto* c = clipAt (e.getPosition()); c != nullptr && c->type == Clip::Type::Audio)
        {
            daw.snapshot ("Clip Gain");
            const float db = juce::Decibels::gainToDecibels (c->gain) + (w.deltaY > 0 ? 0.5f : -0.5f);
            c->gain = juce::Decibels::decibelsToGain (juce::jlimit (-48.0f, 18.0f, db));
            daw.project->changed();
            return;
        }
    if (e.mods.isShiftDown() || std::abs (w.deltaX) > std::abs (w.deltaY))
    {
        const float d = std::abs (w.deltaX) > std::abs (w.deltaY) ? w.deltaX : w.deltaY;
        view.scrollBy (-d * 300.0 / view.pixelsPerBeat);
        return;
    }
    juce::Component::mouseWheelMove (e, w);
}

void LaneArea::showAutomationPointMenu (Track& t, AutomationLane& lane, int pi)
{
    juce::PopupMenu m;
    m.addItem (1, "Delete Point");
    m.addItem (2, "Linear Segment");
    m.addItem (3, "Ease-In Curve");
    m.addItem (4, "Ease-Out Curve");
    m.addItem (5, "Set Value...");
    m.addSeparator();
    m.addItem (6, "Clear Lane");
    const auto trackId = t.id;
    const auto param = lane.param;
    m.showMenuAsync (juce::PopupMenu::Options(), [this, trackId, param, pi] (int r)
    {
        auto* tr = daw.project->findTrack (trackId);
        auto* l = tr != nullptr ? tr->findLane (param) : nullptr;
        if (l == nullptr || r == 0 || ! juce::isPositiveAndBelow (pi, (int) l->points.size())) return;
        if (r == 5)
        {
            Dialogs::askNumber ("Automation Value", "Value (0 - 100 %):", l->points[(size_t) pi].value * 100.0, [this, trackId, param, pi] (double v)
            {
                if (auto* t2 = daw.project->findTrack (trackId))
                    if (auto* l2 = t2->findLane (param); l2 != nullptr && pi < (int) l2->points.size())
                    {
                        daw.snapshot ("Automation");
                        l2->points[(size_t) pi].value = juce::jlimit (0.0f, 1.0f, (float) v / 100.0f);
                        daw.project->changed();
                    }
            });
            return;
        }
        daw.snapshot ("Automation");
        {
            const juce::ScopedLock sl (daw.project->lock);
            if (r == 1) l->points.erase (l->points.begin() + pi);
            else if (r == 2) l->points[(size_t) pi].curve = 0.0f;
            else if (r == 3) l->points[(size_t) pi].curve = 0.7f;
            else if (r == 4) l->points[(size_t) pi].curve = -0.7f;
            else if (r == 6) l->points.clear();
        }
        daw.project->changed();
    });
}

//==============================================================================
// Clip menu
//==============================================================================
void LaneArea::showClipMenu (Clip& c)
{
    juce::PopupMenu m;
    const bool audio = c.type == Clip::Type::Audio;
    if (! audio) m.addItem (1, "Open in Piano Roll");
    m.addItem (2, "Rename...");
    m.addItem (3, "Duplicate");
    m.addItem (4, "Split at Playhead");
    m.addItem (6, "Copy");
    m.addItem (7, c.muted ? "Unmute (activate take)" : "Mute (deactivate take)");
    {
        juce::PopupMenu slots;
        Track* owner = nullptr;
        daw.project->findClip (c.id, &owner);
        for (int s = 0; s < daw.project->numScenes; ++s)
        {
            const bool used = owner != nullptr && s < (int) owner->slots.size() && owner->slots[(size_t) s] != nullptr;
            slots.addItem (600 + s, "Scene " + juce::String (s + 1) + (used ? "  (replace " + owner->slots[(size_t) s]->name + ")" : juce::String()));
        }
        m.addSubMenu ("Send to Session Slot", slots, owner != nullptr);
    }
    addColourMenu (m, 200);
    m.addSeparator();

    if (audio)
    {
        juce::PopupMenu gain, time, pitch, fades;
        gain.addItem (23, "+3 dB");
        gain.addItem (24, "-3 dB");
        gain.addItem (21, "Normalize");
        gain.addItem (22, "Reset Gain");
        m.addSubMenu ("Gain", gain);
        time.addItem (25, "Stretch x2 (half speed)");
        time.addItem (26, "Stretch x0.5 (double speed)");
        time.addItem (27, "Set Stretch Ratio...");
        time.addItem (28, "Follow Project Tempo", true, c.followTempo);
        time.addItem (29, "Set Original Tempo (BPM)...");
        m.addSubMenu ("Time-Stretch", time);
        pitch.addItem (30, "+1 Semitone");
        pitch.addItem (31, "-1 Semitone");
        pitch.addItem (32, "Set Pitch (semitones)...");
        m.addSubMenu ("Pitch", pitch);
        fades.addItem (35, "Crossfade with Overlapping Clips");
        fades.addItem (36, "Remove Fades");
        m.addSubMenu ("Fades", fades);
        m.addItem (20, c.reversed ? "Un-reverse" : "Reverse");
        m.addItem (33, "Split at Transients");
        m.addItem (34, "Convert Transients to MIDI (drum replace)");
    }
    else
    {
        m.addItem (40, "Quantize to Grid");
        m.addItem (41, "Humanize");
        m.addItem (42, "Export as MIDI File...");
    }
    m.addSeparator();
    m.addItem (5, daw.selectedClips.size() > 1 ? "Delete Selected Clips" : "Delete");

    const auto id = c.id;
    m.showMenuAsync (juce::PopupMenu::Options(), [this, id] (int r)
    {
        auto& p = *daw.project;
        Track* owner = nullptr;
        auto* clip = p.findClip (id, &owner);
        if (clip == nullptr || r == 0) return;

        auto reprocess = [&p, id] (std::function<void (Clip&)> fn)
        {
            if (auto* cl = p.findClip (id))
            {
                const double oldStretch = cl->stretch;
                fn (*cl);
                if (std::abs (cl->stretch - oldStretch) > 1.0e-6 && ! cl->followTempo)
                    cl->length *= cl->stretch / oldStretch;
                p.updateClipAsset (*cl);
                p.changed();
            }
        };

        if (r >= 600 && r < 600 + p.numScenes && owner != nullptr)
        {
            daw.snapshot ("Send to Session Slot");
            auto copy = cloneClip (*clip);
            copy->start = 0;
            p.setSlotClip (*owner, r - 600, std::move (copy));
            return;
        }

        switch (r)
        {
            case 1: if (daw.openPianoRoll) daw.openPianoRoll(); break;
            case 2:
                Dialogs::askText ("Rename Clip", {}, clip->name, [this, id] (const juce::String& s)
                {
                    if (auto* cl = daw.project->findClip (id)) { daw.snapshot ("Rename Clip"); cl->name = s; daw.project->changed(); }
                });
                break;
            case 3: daw.duplicateSelection(); break;
            case 4: daw.snapshot ("Split"); for (auto* sc : daw.getSelectedClips()) p.splitClip (sc->id, daw.engine->getPosition()); break;
            case 5: daw.deleteSelection(); break;
            case 6: daw.copySelection(); break;
            case 7: daw.snapshot ("Mute Clip"); { const juce::ScopedLock sl (p.lock); clip->muted = ! clip->muted; } p.changed(); break;
            case 20: daw.snapshot ("Reverse"); reprocess ([] (Clip& cl) { cl.reversed = ! cl.reversed; }); break;
            case 21:
                if (clip->playAsset != nullptr && clip->playAsset->getPeakLevel() > 1.0e-6f)
                {
                    daw.snapshot ("Normalize");
                    clip->gain = juce::Decibels::decibelsToGain (-0.3f) / clip->playAsset->getPeakLevel();
                    p.changed();
                }
                break;
            case 22: daw.snapshot ("Reset Gain"); clip->gain = 1.0f; p.changed(); break;
            case 23: daw.snapshot ("Clip Gain"); clip->gain *= juce::Decibels::decibelsToGain (3.0f); p.changed(); break;
            case 24: daw.snapshot ("Clip Gain"); clip->gain *= juce::Decibels::decibelsToGain (-3.0f); p.changed(); break;
            case 25: daw.snapshot ("Stretch"); reprocess ([] (Clip& cl) { cl.followTempo = false; cl.stretch = juce::jmin (4.0, cl.stretch * 2.0); }); break;
            case 26: daw.snapshot ("Stretch"); reprocess ([] (Clip& cl) { cl.followTempo = false; cl.stretch = juce::jmax (0.25, cl.stretch * 0.5); }); break;
            case 27:
                Dialogs::askNumber ("Time-Stretch", "Stretch ratio (0.25 - 4, 2 = twice as long):", clip->stretch, [this, reprocess] (double v)
                {
                    daw.snapshot ("Stretch");
                    reprocess ([v] (Clip& cl) { cl.followTempo = false; cl.stretch = juce::jlimit (0.25, 4.0, v); });
                });
                break;
            case 28: daw.snapshot ("Follow Tempo"); reprocess ([] (Clip& cl) { cl.followTempo = ! cl.followTempo; }); break;
            case 29:
                Dialogs::askNumber ("Original Tempo", "Tempo the audio was recorded at (BPM):", clip->originalBpm, [this, reprocess] (double v)
                {
                    if (v < 20 || v > 400) return;
                    daw.snapshot ("Original Tempo");
                    reprocess ([v] (Clip& cl) { cl.originalBpm = v; });
                });
                break;
            case 30: daw.snapshot ("Pitch"); reprocess ([] (Clip& cl) { cl.pitch = juce::jmin (24.0, cl.pitch + 1.0); }); break;
            case 31: daw.snapshot ("Pitch"); reprocess ([] (Clip& cl) { cl.pitch = juce::jmax (-24.0, cl.pitch - 1.0); }); break;
            case 32:
                Dialogs::askNumber ("Pitch Shift", "Semitones (-24 - +24):", clip->pitch, [this, reprocess] (double v)
                {
                    daw.snapshot ("Pitch");
                    reprocess ([v] (Clip& cl) { cl.pitch = juce::jlimit (-24.0, 24.0, v); });
                });
                break;
            case 33:
            case 34:
            {
                if (clip->playAsset == nullptr) break;
                const auto source = clip->playAsset->loadAll();
                auto onsets = AudioOps::detectTransients (source, clip->playAsset->sampleRate, 0.6f);
                const double sr = clip->playAsset->sampleRate;
                const double clipStartSecs = p.beatToSeconds (clip->start), offset = clip->sourceOffset * clip->stretch;
                std::vector<std::pair<double, float>> beats;
                for (int s : onsets)
                {
                    const double beat = p.secondsToBeat (clipStartSecs + s / sr - offset);
                    if (beat > clip->start + 0.01 && beat < clip->end() - 0.01)
                    {
                        float level = 0;
                        for (int ch = 0; ch < source.getNumChannels(); ++ch)
                            level = juce::jmax (level, source.getMagnitude (ch, s, juce::jmin (2048, source.getNumSamples() - s)));
                        beats.push_back ({ beat, level });
                    }
                }
                if (beats.empty()) { Dialogs::info ("Transients", "No transients were detected in this clip."); break; }
                if (r == 33)
                {
                    daw.snapshot ("Split at Transients");
                    juce::uint32 current = id;
                    for (auto& [b, lvl] : beats)
                    {
                        Track* own = nullptr;
                        if (p.findClip (current, &own) == nullptr) break;
                        p.splitClip (current, b);
                        // the right-hand part is the newest clip on the track
                        current = own->clips.back()->id;
                    }
                }
                else
                {
                    daw.snapshot ("Transients to MIDI");
                    auto* t = p.addTrack (Track::Type::Midi, clip->name + " (drums)");
                    t->instrument = (int) Track::Instrument::Drums;
                    const double start = clip->start;
                    if (auto* mc = p.addMidiClip (*t, start, clip->length))
                    {
                        const juce::ScopedLock sl (p.lock);
                        for (auto& [b, lvl] : beats)
                            mc->notes.push_back ({ 36, b - start, 0.25, juce::jlimit (0.2f, 1.0f, lvl * 1.5f) });
                    }
                }
                break;
            }
            case 35:
            {
                daw.snapshot ("Crossfade");
                if (owner != nullptr)
                    for (auto& other : owner->clips)
                    {
                        if (other->id == id || other->type != Clip::Type::Audio) continue;
                        if (other->start < clip->start && other->end() > clip->start)
                        {
                            const double ov = other->end() - clip->start;
                            clip->fadeIn = ov; other->fadeOut = ov;
                        }
                        else if (other->start > clip->start && other->start < clip->end())
                        {
                            const double ov = clip->end() - other->start;
                            clip->fadeOut = ov; other->fadeIn = ov;
                        }
                    }
                p.changed();
                break;
            }
            case 36: daw.snapshot ("Remove Fades"); clip->fadeIn = clip->fadeOut = 0; p.changed(); break;
            case 40:
            {
                daw.snapshot ("Quantize");
                const juce::ScopedLock sl (p.lock);
                MidiTools::quantize (clip->notes, nullptr, daw.gridBeats > 0 ? daw.gridBeats : 0.25, 1.0f, false);
                p.changed();
                break;
            }
            case 41:
            {
                daw.snapshot ("Humanize");
                const juce::ScopedLock sl (p.lock);
                MidiTools::humanize (clip->notes, nullptr, 0.02, 0.1f);
                p.changed();
                break;
            }
            case 42:
            {
                auto chooser = std::make_shared<juce::FileChooser> ("Export MIDI Clip",
                    juce::File::getSpecialLocation (juce::File::userMusicDirectory).getChildFile (clip->name + ".mid"), "*.mid");
                chooser->launchAsync (juce::FileBrowserComponent::saveMode | juce::FileBrowserComponent::warnAboutOverwriting,
                                      [this, chooser, id] (const juce::FileChooser& fc)
                {
                    if (fc.getResult() == juce::File()) return;
                    if (auto* cl = daw.project->findClip (id))
                        if (! MidiTools::exportClip (*daw.project, *cl, fc.getResult().withFileExtension ("mid")))
                            Dialogs::warn ("Export MIDI", "Could not write the MIDI file.");
                });
                break;
            }
            default:
                if (r >= 200 && r < 220)
                {
                    daw.snapshot ("Clip Colour");
                    for (auto* sc : daw.getSelectedClips()) sc->colour = juce::Colour (clipPalette[r - 200]);
                    p.changed();
                }
                break;
        }
        repaint();
    });
}

void LaneArea::showLaneMenu (Track* t, double beat)
{
    juce::PopupMenu m;
    const auto bar = daw.project->barAt (beat);
    if (t != nullptr && t->type == Track::Type::Midi)
        m.addItem (1, "Create MIDI Clip Here");
    if (t != nullptr && ! daw.clipboard.empty())
        m.addItem (2, "Paste Here");
    m.addItem (3, "Add MIDI Track");
    m.addItem (4, "Add Audio Track");
    m.addItem (5, "Add Bus Track");

    const auto trackId = t != nullptr ? t->id : 0u;
    m.showMenuAsync (juce::PopupMenu::Options(), [this, trackId, bar, beat] (int r)
    {
        auto* track = daw.project->findTrack (trackId);
        if (r == 0) return;
        if (r == 2) { daw.pasteAt (daw.snapFloor (beat)); return; }
        daw.snapshot (r == 1 ? "Create MIDI Clip" : "Add Track");
        if (r == 1 && track != nullptr)
        {
            if (auto* c = daw.project->addMidiClip (*track, bar.start, bar.length)) daw.selectClip (c->id);
        }
        else if (r == 3) daw.selectTrack (daw.project->addTrack (Track::Type::Midi)->id);
        else if (r == 4) daw.selectTrack (daw.project->addTrack (Track::Type::Audio)->id);
        else if (r == 5) daw.selectTrack (daw.project->addTrack (Track::Type::Bus)->id);
    });
}

bool LaneArea::isInterestedInFileDrag (const juce::StringArray& files)
{
    for (auto& f : files)
        if (isAudioFile (juce::File (f)) || isMidiFile (juce::File (f)))
            return true;
    return false;
}

void LaneArea::filesDropped (const juce::StringArray& files, int x, int y)
{
    importFiles (files, trackAtY (y), daw.snapFloor (view.xToBeat ((float) x)));
}

bool LaneArea::isInterestedInDragSource (const SourceDetails& d)
{
    return d.description.toString().startsWith ("file:");
}

void LaneArea::itemDropped (const SourceDetails& d)
{
    const auto path = d.description.toString().fromFirstOccurrenceOf ("file:", false, false);
    importFiles (juce::StringArray (path), trackAtY (d.localPosition.y), daw.snapFloor (view.xToBeat ((float) d.localPosition.x)));
}

void LaneArea::importFiles (const juce::StringArray& files, Track* target, double beat)
{
    daw.snapshot ("Import");
    juce::StringArray errors;
    Track* audioTarget = (target != nullptr && target->type == Track::Type::Audio) ? target : nullptr;
    Track* midiTarget  = (target != nullptr && target->type == Track::Type::Midi)  ? target : nullptr;
    double audioPos = beat, midiPos = beat;

    for (auto& path : files)
    {
        juce::File f (path);
        juce::String err;
        if (isMidiFile (f))
        {
            if (midiTarget == nullptr) midiTarget = daw.project->addTrack (Track::Type::Midi, f.getFileNameWithoutExtension());
            if (auto* c = daw.project->addMidiFileClip (*midiTarget, f, midiPos, &err)) { midiPos = c->end(); daw.selectClip (c->id); }
        }
        else if (isAudioFile (f))
        {
            if (audioTarget == nullptr) audioTarget = daw.project->addTrack (Track::Type::Audio, f.getFileNameWithoutExtension());
            if (auto* c = daw.project->addAudioClip (*audioTarget, f, audioPos, &err)) { audioPos = c->end(); daw.selectClip (c->id); }
        }
        if (err.isNotEmpty())
            errors.add (err);
    }

    if (! errors.isEmpty())
        Dialogs::warn ("Import", errors.joinIntoString ("\n"));
    repaint();
}

//==============================================================================
// ArrangementView
//==============================================================================
ArrangementView::ArrangementView (Daw& d) : daw (d), overview (d, *this), ruler (d, *this), lanes (d, *this)
{
    addAndMakeVisible (overview);
    addAndMakeVisible (ruler);
    addAndMakeVisible (viewport);
    viewport.setViewedComponent (&content, false);
    viewport.setScrollBarsShown (true, false);
    viewport.setScrollBarThickness (10);
    content.addAndMakeVisible (lanes);

    addAndMakeVisible (hScroll);
    hScroll.addListener (this);
    hScroll.setAutoHide (false);

    daw.addChangeListener (this);
    daw.project->addChangeListener (this);
    computeRows();
    rebuildHeaders();
    startTimerHz (30);
}

ArrangementView::~ArrangementView()
{
    daw.removeChangeListener (this);
    daw.project->removeChangeListener (this);
}

void ArrangementView::paint (juce::Graphics& g)
{
    g.fillAll (Theme::background);
    g.setColour (Theme::panel);
    g.fillRect (0, 0, headerWidth, overviewHeight + rulerHeight);
    g.setColour (Theme::textDim);
    g.setFont (juce::FontOptions (12.0f));
    g.drawText ("TRACKS", 12, overviewHeight, headerWidth - 20, rulerHeight, juce::Justification::centredLeft);
    g.setFont (juce::FontOptions (10.0f));
    g.drawText ("markers", headerWidth - 70, overviewHeight, 64, TimelineRuler::markerH, juce::Justification::centredRight);
    g.drawText ("tempo / sig", headerWidth - 90, overviewHeight + TimelineRuler::markerH, 84, TimelineRuler::tempoH, juce::Justification::centredRight);
}

void ArrangementView::resized()
{
    auto r = getLocalBounds();
    overview.setBounds (r.removeFromTop (overviewHeight).withTrimmedLeft (headerWidth));
    ruler.setBounds (r.removeFromTop (rulerHeight).withTrimmedLeft (headerWidth));
    hScroll.setBounds (r.removeFromBottom (12).withTrimmedLeft (headerWidth));
    viewport.setBounds (r);
    relayout();
}

const TrackRow* ArrangementView::findRow (juce::uint32 trackId) const
{
    for (auto& r : rows)
        if (r.trackId == trackId)
            return &r;
    return nullptr;
}

void ArrangementView::computeRows()
{
    rows.clear();
    int y = 0;
    for (auto& t : daw.project->tracks)
    {
        if (! daw.project->isTrackVisible (*t)) continue;
        TrackRow r;
        r.trackId = t->id;
        r.y = y;
        r.clipH = t->height;
        r.laneH = t->showAutomation ? automationHeight : 0;
        y += r.clipH + r.laneH;
        rows.push_back (r);
    }
}

void ArrangementView::relayout()
{
    computeRows();
    rebuildHeaders();
    const int w = viewport.getMaximumVisibleWidth();
    const int total = rows.empty() ? 0 : rows.back().bottom();
    const int h = juce::jmax (viewport.getMaximumVisibleHeight(), total + 76);
    content.setSize (w, h);
    for (auto* hdr : headers)
        if (auto* r = findRow (hdr->trackId))
            hdr->setBounds (0, r->y, headerWidth, r->clipH + r->laneH);
    lanes.setBounds (headerWidth, 0, juce::jmax (0, w - headerWidth), h);
    updateScrollBar();
    lanes.repaint();
}

void ArrangementView::rebuildHeaders()
{
    bool same = headers.size() == (int) rows.size();
    for (int i = 0; same && i < headers.size(); ++i)
        same = headers[i]->trackId == rows[(size_t) i].trackId;

    if (! same)
    {
        headers.clear();
        for (auto& r : rows)
            content.addAndMakeVisible (headers.add (new TrackHeader (daw, *this, r.trackId)));
    }
    for (auto* h : headers)
        h->refresh();
}

void ArrangementView::changeListenerCallback (juce::ChangeBroadcaster*)
{
    relayout();
    overview.repaint();
    ruler.repaint();
}

double ArrangementView::visibleBeats() const
{
    return lanes.getWidth() / pixelsPerBeat;
}

void ArrangementView::zoom (double factor, float anchorX)
{
    const double anchorBeat = xToBeat (anchorX);
    pixelsPerBeat = juce::jlimit (2.0, 400.0, pixelsPerBeat * factor);
    scrollBeats = juce::jmax (0.0, anchorBeat - anchorX / pixelsPerBeat);
    updateScrollBar();
    lanes.repaint();
    ruler.repaint();
    overview.repaint();
}

void ArrangementView::zoomVertical (double factor)
{
    for (auto& t : daw.project->tracks)
        t->height = juce::jlimit (36, 300, juce::roundToInt (t->height * factor));
    relayout();
}

void ArrangementView::scrollBy (double beats)
{
    scrollTo (scrollBeats + beats);
}

void ArrangementView::scrollTo (double beat)
{
    scrollBeats = juce::jmax (0.0, beat);
    updateScrollBar();
    lanes.repaint();
    ruler.repaint();
    overview.repaint();
}

void ArrangementView::updateScrollBar()
{
    const double visible = visibleBeats();
    const double total = juce::jmax (daw.project->getEndBeat() + 32.0, scrollBeats + visible, 128.0);
    hScroll.setRangeLimits (0.0, total, juce::dontSendNotification);
    hScroll.setCurrentRange (scrollBeats, visible, juce::dontSendNotification);
}

void ArrangementView::scrollBarMoved (juce::ScrollBar*, double start)
{
    scrollBeats = juce::jmax (0.0, start);
    lanes.repaint();
    ruler.repaint();
    overview.repaint();
}

void ArrangementView::timerCallback()
{
    const double pos = daw.engine->getPosition();
    if (juce::exactlyEqual (pos, lastPlayhead))
        return;

    if (daw.engine->isPlaying() && daw.followPlayhead)
    {
        const double visible = visibleBeats();
        if (pos > scrollBeats + visible * 0.92 || pos < scrollBeats)
        {
            scrollTo (pos - visible * 0.05);
            lastPlayhead = pos;
            return;
        }
    }

    const int vh = juce::jmax (lanes.getHeight(), 1);
    const float x0 = beatToX (lastPlayhead), x1 = beatToX (pos);
    lanes.repaint ((int) x0 - 2, 0, 5, vh);
    lanes.repaint ((int) x1 - 2, 0, 5, vh);
    ruler.repaint();
    overview.repaint();
    lastPlayhead = pos;
}
