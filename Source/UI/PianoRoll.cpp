#include "PianoRoll.h"
#include "../MidiTools.h"

static bool isBlackKey (int pitch)
{
    const int n = pitch % 12;
    return n == 1 || n == 3 || n == 6 || n == 8 || n == 10;
}

//==============================================================================
// NoteGrid
//==============================================================================
NoteGrid::NoteGrid (Daw& d, PianoRoll& r) : daw (d), roll (r)
{
    setWantsKeyboardFocus (true);
    setTitle ("Piano roll note grid");
}

void NoteGrid::ensureSelectionSize()
{
    if (auto* c = roll.getClip())
        selected.resize (c->notes.size(), false);
    else
        selected.clear();
}

bool NoteGrid::hasSelection() const
{
    return std::find (selected.begin(), selected.end(), true) != selected.end();
}

juce::Rectangle<float> NoteGrid::noteBounds (const Note& n) const
{
    const float x0 = roll.beatToX (n.start), x1 = roll.beatToX (n.start + n.length);
    if (roll.drumMode)
    {
        const float s = (float) roll.rowHeight - 2.0f;
        return { x0 - s * 0.5f + 1.0f, (float) roll.pitchToY (n.pitch) + 1.0f, s, s };
    }
    return { x0, (float) roll.pitchToY (n.pitch) + 1.0f, juce::jmax (3.0f, x1 - x0), (float) roll.rowHeight - 2.0f };
}

int NoteGrid::noteAt (juce::Point<int> p) const
{
    auto* c = roll.getClip();
    if (c == nullptr) return -1;
    for (int i = (int) c->notes.size() - 1; i >= 0; --i)
        if (noteBounds (c->notes[(size_t) i]).expanded (1.0f, 0.5f).contains (p.toFloat()))
            return i;
    return -1;
}

void NoteGrid::paint (juce::Graphics& g)
{
    auto* c = roll.getClip();
    const auto vis = g.getClipBounds();
    const int rh = roll.rowHeight;

    for (int p = 0; p < 128; ++p)
    {
        const int y = roll.pitchToY (p);
        if (y + rh < vis.getY() || y > vis.getBottom()) continue;
        auto colour = roll.drumMode ? ((p % 2) ? Theme::lane : Theme::laneAlt) : (isBlackKey (p) ? Theme::lane : Theme::laneAlt);
        if (roll.scaleType >= 0)
        {
            if (! Scales::contains (p, roll.scaleRoot, roll.scaleType)) colour = colour.darker (0.35f);
            else if ((p - roll.scaleRoot) % 12 == 0) colour = colour.interpolatedWith (Theme::accent, 0.12f);
        }
        g.setColour (colour);
        g.fillRect (vis.getX(), y, vis.getWidth(), rh);
        if (p % 12 == 0 && ! roll.drumMode)
        {
            g.setColour (Theme::barLine);
            g.drawHorizontalLine (y + rh - 1, (float) vis.getX(), (float) vis.getRight());
        }
    }

    // vertical grid (bar lines follow the time signature at the clip position)
    const double clipStart = c != nullptr ? c->start : 0.0;
    const double gridStep = daw.gridBeats > 0 ? daw.gridBeats : 0.25;
    const double b0 = std::floor (roll.xToBeat ((float) vis.getX()) / gridStep) * gridStep;
    const double b1 = roll.xToBeat ((float) vis.getRight());
    for (double b = b0; b <= b1; b += gridStep)
    {
        const double abs = clipStart + b;
        const auto bar = daw.project->barAt (abs);
        const bool isBar = std::abs (bar.start - abs) < 1.0e-6;
        const bool beat = std::fmod (b, 1.0) < 1.0e-6;
        g.setColour (isBar ? Theme::textDim.withAlpha (0.5f) : beat ? Theme::barLine : Theme::gridLine);
        g.drawVerticalLine ((int) roll.beatToX (b), (float) vis.getY(), (float) vis.getBottom());
    }

    if (c == nullptr)
        return;

    const float endX = roll.beatToX (c->length);
    g.setColour (juce::Colours::black.withAlpha (0.35f));
    g.fillRect (juce::Rectangle<float> (endX, (float) vis.getY(), (float) getWidth() - endX, (float) vis.getHeight()));
    g.setColour (c->colour);
    g.drawVerticalLine ((int) endX, (float) vis.getY(), (float) vis.getBottom());

    // ghost notes: other MIDI clips on the same track
    if (roll.showGhosts)
        if (auto* t = roll.getTrack())
            for (auto& other : t->clips)
            {
                if (other.get() == c || other->type != Clip::Type::Midi) continue;
                const double off = other->start - c->start;
                g.setColour (other->colour.withAlpha (0.35f));
                for (auto& n : other->notes)
                {
                    Note shifted = n;
                    shifted.start += off;
                    auto b = noteBounds (shifted);
                    if (b.toNearestInt().intersects (vis)) g.drawRoundedRectangle (b, 2.0f, 1.0f);
                }
            }

    for (size_t i = 0; i < c->notes.size(); ++i)
    {
        const auto& n = c->notes[i];
        auto b = noteBounds (n);
        if (! b.toNearestInt().intersects (vis)) continue;
        const bool sel = i < selected.size() && selected[i];
        auto col = c->colour.interpolatedWith (juce::Colours::white, 0.15f).withMultipliedBrightness (0.55f + 0.45f * n.velocity);
        if (roll.drumMode)
        {
            juce::Path d;
            d.addPolygon (b.getCentre(), 4, b.getWidth() * 0.5f, 0.0f);
            g.setColour (sel ? col.brighter (0.5f) : col);
            g.fillPath (d);
            g.setColour (sel ? juce::Colours::white : juce::Colours::black.withAlpha (0.6f));
            g.strokePath (d, juce::PathStrokeType (sel ? 1.5f : 1.0f));
            continue;
        }
        g.setColour (sel ? col.brighter (0.5f) : col);
        g.fillRoundedRectangle (b, 2.5f);
        if (! n.expression.empty())
        {
            // MPE pitch glide drawn as a line leaving the note
            juce::Path glide;
            float semis = 0;
            glide.startNewSubPath (b.getX(), b.getCentreY());
            for (auto& e : n.expression)
                if (e.type == NoteExpression::PitchBend)
                {
                    semis = e.value;
                    glide.lineTo (roll.beatToX (n.start + e.beat), b.getCentreY() - semis * (float) rh);
                }
            glide.lineTo (b.getRight(), b.getCentreY() - semis * (float) rh);
            g.setColour (juce::Colours::white.withAlpha (0.8f));
            g.strokePath (glide, juce::PathStrokeType (1.4f));
        }
        g.setColour (sel ? juce::Colours::white : juce::Colours::black.withAlpha (0.6f));
        g.drawRoundedRectangle (b, 2.5f, sel ? 1.5f : 1.0f);
        if (b.getWidth() > 28)
        {
            g.setColour (juce::Colours::black.withAlpha (0.7f));
            g.setFont (juce::FontOptions (10.0f));
            g.drawText (juce::MidiMessage::getMidiNoteName (n.pitch, true, true, 4), b.reduced (3, 0), juce::Justification::centredLeft, false);
        }
    }

    const double rel = daw.engine->getPosition() - c->start;
    if (rel >= 0 && rel <= c->length)
    {
        g.setColour (Theme::playhead);
        g.drawVerticalLine ((int) roll.beatToX (rel), (float) vis.getY(), (float) vis.getBottom());
    }

    if (mode == Mode::Select)
    {
        g.setColour (Theme::accent.withAlpha (0.15f));
        g.fillRect (lasso);
        g.setColour (Theme::accent);
        g.drawRect (lasso);
    }
}

void NoteGrid::beginEdit()
{
    if (! snapshotTaken)
    {
        daw.snapshot ("Edit Notes");
        snapshotTaken = true;
    }
}

void NoteGrid::extendClipToFitNotes()
{
    auto* c = roll.getClip();
    if (c == nullptr) return;
    double end = 0;
    for (auto& n : c->notes) end = juce::jmax (end, n.start + n.length);
    if (end > c->length)
    {
        const juce::ScopedLock sl (daw.project->lock);
        c->length = std::ceil (end / 4.0) * 4.0;
    }
}

void NoteGrid::mouseMove (const juce::MouseEvent& e)
{
    const int i = noteAt (e.getPosition());
    if (i >= 0 && ! roll.drumMode)
    {
        auto b = noteBounds (roll.getClip()->notes[(size_t) i]);
        setMouseCursor (e.x > b.getRight() - juce::jmin (8.0f, b.getWidth() / 3.0f) ? juce::MouseCursor::LeftRightResizeCursor
                                                                                : juce::MouseCursor::DraggingHandCursor);
    }
    else
    {
        setMouseCursor (i >= 0 ? juce::MouseCursor::PointingHandCursor : juce::MouseCursor::CrosshairCursor);
    }
}

void NoteGrid::mouseDown (const juce::MouseEvent& e)
{
    grabKeyboardFocus();
    auto* c = roll.getClip();
    if (c == nullptr) return;
    ensureSelectionSize();
    snapshotTaken = false;
    mode = Mode::None;

    downBeat = roll.xToBeat ((float) e.x);
    downPitch = roll.yToPitch (e.y);
    int i = noteAt (e.getPosition());

    if (e.mods.isPopupMenu())
    {
        if (i >= 0)
        {
            beginEdit();
            const juce::ScopedLock sl (daw.project->lock);
            c->notes.erase (c->notes.begin() + i);
            selected.erase (selected.begin() + i);
            daw.project->changed();
        }
        return;
    }

    if (i < 0)
    {
        if (e.mods.isShiftDown() || e.mods.isCommandDown())
        {
            mode = Mode::Select;
            lasso = { e.x, e.y, 0, 0 };
            return;
        }

        beginEdit();
        std::fill (selected.begin(), selected.end(), false);
        const double len = daw.gridBeats > 0 ? daw.gridBeats : 0.25;
        const double start = roll.drumMode ? juce::jmax (0.0, std::round (downBeat / len) * len) : juce::jmax (0.0, daw.snapFloor (downBeat));
        Note n { juce::jlimit (0, 127, downPitch), start, len, 0.8f };
        if (auto* last = c->notes.empty() ? nullptr : &c->notes.back()) n.velocity = last->velocity;
        {
            const juce::ScopedLock sl (daw.project->lock);
            c->notes.push_back (n);
        }
        selected.push_back (true);
        i = (int) c->notes.size() - 1;
        mode = roll.drumMode ? Mode::Move : Mode::Resize;
        extendClipToFitNotes();
        daw.project->changed();
    }
    else
    {
        if (e.mods.isShiftDown())
            selected[(size_t) i] = ! selected[(size_t) i];
        else if (! selected[(size_t) i])
        {
            std::fill (selected.begin(), selected.end(), false);
            selected[(size_t) i] = true;
        }
        auto b = noteBounds (c->notes[(size_t) i]);
        mode = (! roll.drumMode && e.x > b.getRight() - juce::jmin (8.0f, b.getWidth() / 3.0f)) ? Mode::Resize : Mode::Move;
    }

    anchorNote = i;
    original = c->notes;
    previewPitch = c->notes[(size_t) i].pitch;
    roll.previewNoteOn (previewPitch, c->notes[(size_t) i].velocity);
    roll.updateVelocitySlider();
    roll.lane.repaint();
    repaint();
}

void NoteGrid::mouseDrag (const juce::MouseEvent& e)
{
    auto* c = roll.getClip();
    if (c == nullptr) return;

    if (mode == Mode::Select)
    {
        lasso = juce::Rectangle<int> (e.getMouseDownPosition(), e.getPosition());
        for (size_t i = 0; i < c->notes.size() && i < selected.size(); ++i)
            selected[i] = noteBounds (c->notes[i]).intersects (lasso.toFloat()) || (e.mods.isShiftDown() && selected[i]);
        repaint();
        roll.lane.repaint();
        return;
    }
    if (mode == Mode::None || anchorNote < 0 || original.size() != c->notes.size())
        return;

    const double beat = roll.xToBeat ((float) e.x);
    const bool noSnap = e.mods.isAltDown();
    const double step = (daw.gridBeats > 0 && ! noSnap) ? daw.gridBeats : 0.0;
    auto q = [step] (double v) { return step > 0 ? std::round (v / step) * step : v; };

    beginEdit();
    const juce::ScopedLock sl (daw.project->lock);

    if (mode == Mode::Move)
    {
        double dBeat = q (beat - downBeat);
        int dPitch = roll.yToPitch (e.y) - downPitch;
        for (size_t i = 0; i < original.size(); ++i)
            if (selected[i])
            {
                dBeat  = juce::jmax (dBeat, -original[i].start);
                dPitch = juce::jlimit (-original[i].pitch, 127 - original[i].pitch, dPitch);
            }
        for (size_t i = 0; i < original.size(); ++i)
            if (selected[i])
            {
                c->notes[i].start = original[i].start + dBeat;
                c->notes[i].pitch = original[i].pitch + dPitch;
            }

        const int newPitch = c->notes[(size_t) anchorNote].pitch;
        if (newPitch != previewPitch)
        {
            roll.previewNoteOff (previewPitch);
            previewPitch = newPitch;
            roll.previewNoteOn (previewPitch, c->notes[(size_t) anchorNote].velocity);
        }
    }
    else if (mode == Mode::Resize)
    {
        const auto& a = original[(size_t) anchorNote];
        const double minLen = step > 0 ? step : 0.03125;
        const double newEnd = step > 0 ? std::round ((beat) / step) * step : beat;
        const double dLen = juce::jmax (minLen, newEnd - a.start) - a.length;
        for (size_t i = 0; i < original.size(); ++i)
            if (selected[i])
                c->notes[i].length = juce::jmax (minLen, original[i].length + dLen);
    }

    double end = 0;
    for (auto& n : c->notes) end = juce::jmax (end, n.start + n.length);
    if (end > c->length)
        c->length = std::ceil (end / 4.0) * 4.0;

    daw.project->changed();
    roll.layoutGrid();
    repaint();
}

void NoteGrid::mouseUp (const juce::MouseEvent&)
{
    if (previewPitch >= 0)
        roll.previewNoteOff (previewPitch);
    previewPitch = -1;
    mode = Mode::None;
    lasso = {};
    roll.updateVelocitySlider();
    repaint();
}

void NoteGrid::mouseDoubleClick (const juce::MouseEvent& e)
{
    auto* c = roll.getClip();
    const int i = noteAt (e.getPosition());
    if (c == nullptr || i < 0) return;
    if (! snapshotTaken) daw.snapshot ("Delete Note");
    snapshotTaken = true;
    const juce::ScopedLock sl (daw.project->lock);
    c->notes.erase (c->notes.begin() + i);
    if (i < (int) selected.size()) selected.erase (selected.begin() + i);
    daw.project->changed();
    repaint();
}

void NoteGrid::mouseWheelMove (const juce::MouseEvent& e, const juce::MouseWheelDetails& w)
{
    if (e.mods.isCommandDown() || e.mods.isCtrlDown())
    {
        roll.zoom (w.deltaY > 0 ? 1.15 : 1.0 / 1.15);
        return;
    }
    juce::Component::mouseWheelMove (e, w);
}

void NoteGrid::deleteSelected()
{
    auto* c = roll.getClip();
    if (c == nullptr || ! hasSelection()) return;
    daw.snapshot ("Delete Notes");
    {
        const juce::ScopedLock sl (daw.project->lock);
        std::vector<Note> kept;
        for (size_t i = 0; i < c->notes.size(); ++i)
            if (i >= selected.size() || ! selected[i])
                kept.push_back (c->notes[i]);
        c->notes = std::move (kept);
    }
    selected.assign (c->notes.size(), false);
    daw.project->changed();
    repaint();
}

void NoteGrid::selectAll()
{
    ensureSelectionSize();
    std::fill (selected.begin(), selected.end(), true);
    roll.updateVelocitySlider();
    repaint();
    roll.lane.repaint();
}

bool NoteGrid::keyPressed (const juce::KeyPress& k)
{
    auto* c = roll.getClip();
    if (c == nullptr) return false;

    if (k == juce::KeyPress::deleteKey || k == juce::KeyPress::backspaceKey)
    {
        if (! hasSelection()) return false;
        deleteSelected();
        return true;
    }
    if (k == juce::KeyPress ('a', juce::ModifierKeys::commandModifier, 0))
    {
        selectAll();
        return true;
    }
    if (k == juce::KeyPress ('q', 0, 0))
    {
        roll.quantizeSelection (false);
        return true;
    }

    int dPitch = 0; double dBeat = 0;
    const double step = daw.gridBeats > 0 ? daw.gridBeats : 0.25;
    if (k.getKeyCode() == juce::KeyPress::upKey)    dPitch = k.getModifiers().isShiftDown() ? 12 : 1;
    if (k.getKeyCode() == juce::KeyPress::downKey)  dPitch = k.getModifiers().isShiftDown() ? -12 : -1;
    if (k.getKeyCode() == juce::KeyPress::rightKey) dBeat = step;
    if (k.getKeyCode() == juce::KeyPress::leftKey)  dBeat = -step;

    if ((dPitch != 0 || ! juce::exactlyEqual (dBeat, 0.0)) && hasSelection())
    {
        daw.snapshot ("Move Notes");
        const juce::ScopedLock sl (daw.project->lock);
        for (size_t i = 0; i < c->notes.size() && i < selected.size(); ++i)
            if (selected[i])
            {
                c->notes[i].pitch = juce::jlimit (0, 127, c->notes[i].pitch + dPitch);
                c->notes[i].start = juce::jmax (0.0, c->notes[i].start + dBeat);
            }
        daw.project->changed();
        repaint();
        return true;
    }
    return false;
}

//==============================================================================
// PianoKeys
//==============================================================================
PianoKeys::PianoKeys (Daw& d, PianoRoll& r) : daw (d), roll (r) {}

void PianoKeys::paint (juce::Graphics& g)
{
    g.fillAll (Theme::panel);
    const int rh = roll.rowHeight;
    for (int p = 0; p < 128; ++p)
    {
        const int y = roll.pitchToY (p);
        if (roll.drumMode)
        {
            g.setColour (p == held ? Theme::accent : ((p % 2) ? Theme::panel : Theme::panelLight));
            g.fillRect (0, y, getWidth(), rh - 1);
            g.setColour (Theme::text);
            g.setFont (juce::FontOptions (10.0f));
            g.drawText (roll.rowName (p), 4, y, getWidth() - 6, rh, juce::Justification::centredLeft, true);
            continue;
        }
        const bool black = isBlackKey (p);
        g.setColour (p == held ? Theme::accent : black ? juce::Colour (0xff2a2d33) : juce::Colour (0xffd8dbe0));
        g.fillRect (0, y, black ? getWidth() * 2 / 3 : getWidth(), rh - 1);
        if (p % 12 == 0)
        {
            g.setColour (juce::Colours::black);
            g.setFont (juce::FontOptions (10.0f));
            g.drawText (juce::MidiMessage::getMidiNoteName (p, true, true, 4), 0, y, getWidth() - 4, rh, juce::Justification::centredRight);
        }
    }
}

void PianoKeys::mouseDown (const juce::MouseEvent& e)
{
    held = roll.yToPitch (e.y);
    roll.previewNoteOn (held, 0.8f);
    repaint();
}

void PianoKeys::mouseUp (const juce::MouseEvent&)
{
    if (held >= 0) roll.previewNoteOff (held);
    held = -1;
    repaint();
}

//==============================================================================
// ControllerLane
//==============================================================================
ControllerLane::ControllerLane (Daw& d, PianoRoll& r) : daw (d), roll (r)
{
    setTitle ("Velocity and controller lane");
}

const std::vector<std::pair<juce::String, int>>& ControllerLane::targets()
{
    static const std::vector<std::pair<juce::String, int>> t {
        { "Velocity", -1 }, { "Pitch Bend", -2 }, { "Channel Pressure", -3 }, { "Mod Wheel (CC1)", 1 }, { "Breath (CC2)", 2 },
        { "Volume (CC7)", 7 }, { "Pan (CC10)", 10 }, { "Expression (CC11)", 11 }, { "Sustain (CC64)", 64 }, { "Filter (CC74)", 74 },
        { "MPE: Note Pitch Bend", -4 }, { "MPE: Note Pressure", -5 }, { "MPE: Note Timbre (Slide)", -6 } };
    return t;
}

void ControllerLane::paint (juce::Graphics& g)
{
    g.fillAll (Theme::background.darker (0.15f));
    auto* c = roll.getClip();
    if (c == nullptr) return;
    const float h = (float) getHeight() - 4.0f;
    const int cc = targets()[(size_t) target].second;

    g.setColour (Theme::gridLine);
    g.drawHorizontalLine (getHeight() / 2, 0.0f, (float) getWidth());

    if (cc == -1)
    {
        for (size_t i = 0; i < c->notes.size(); ++i)
        {
            const auto& n = c->notes[i];
            const float x = roll.beatToX (n.start);
            const bool sel = i < roll.grid.selected.size() && roll.grid.selected[i];
            g.setColour (sel ? Theme::accent : c->colour);
            const float top = 2.0f + h * (1.0f - n.velocity);
            g.drawLine (x + 1.0f, (float) getHeight(), x + 1.0f, top, 2.0f);
            g.fillEllipse (x - 2.0f, top - 3.0f, 6.0f, 6.0f);
        }
        return;
    }

    if (cc <= -4)
    {
        // per-note (MPE) expression: one curve per note, drawn over the note's span
        const int type = -4 - cc;
        const float range = juce::jmax (1.0f, roll.getTrack() != nullptr ? roll.getTrack()->bendRange.load() : 48.0f);
        auto toY = [&] (float value) { return 2.0f + h * (1.0f - (type == NoteExpression::PitchBend ? 0.5f + 0.5f * value / range : value)); };
        for (size_t i = 0; i < c->notes.size(); ++i)
        {
            const auto& n = c->notes[i];
            const bool sel = i < roll.grid.selected.size() && roll.grid.selected[i];
            const float x0 = roll.beatToX (n.start), x1 = roll.beatToX (n.start + n.length);
            g.setColour ((sel ? Theme::accent : c->colour).withAlpha (0.12f));
            g.fillRect (x0, 0.0f, x1 - x0, (float) getHeight());
            juce::Path p;
            bool any = false;
            float lastY = toY (type == NoteExpression::Pressure ? n.velocity : type == NoteExpression::Timbre ? 0.5f : 0.0f);
            p.startNewSubPath (x0, lastY);
            for (auto& e : n.expression)
            {
                if (e.type != type) continue;
                const float x = roll.beatToX (n.start + e.beat), y = toY (e.value);
                if (! any) p.lineTo (x, lastY);
                p.lineTo (x, y);
                lastY = y;
                any = true;
                g.setColour (c->colour.brighter (0.4f));
                g.fillRect (x - 1.5f, y - 1.5f, 3.0f, 3.0f);
            }
            p.lineTo (x1, lastY);
            g.setColour ((sel ? Theme::accent : c->colour).withAlpha (any ? 1.0f : 0.35f));
            g.strokePath (p, juce::PathStrokeType (any ? 1.6f : 1.0f));
        }
        g.setColour (Theme::textDim);
        g.setFont (juce::FontOptions (10.0f));
        if (type == NoteExpression::PitchBend)
            g.drawText ("+/-" + juce::String ((int) range) + " st", juce::Rectangle<int> (roll.viewX() + 4, 2, 80, 12), juce::Justification::topLeft);
        return;
    }

    const int type = cc == -2 ? CCPoint::PitchBend : cc == -3 ? CCPoint::ChannelPressure : CCPoint::Controller;
    juce::Path p;
    bool started = false;
    for (auto& e : c->cc)
    {
        if (e.type != type || (type == CCPoint::Controller && e.number != cc)) continue;
        const float x = roll.beatToX (e.beat), y = 2.0f + h * (1.0f - e.value);
        if (! started) { p.startNewSubPath (x, y); started = true; }
        else p.lineTo (x, y);
        g.setColour (c->colour.brighter (0.3f));
        g.fillRect (x - 1.5f, y - 1.5f, 3.0f, 3.0f);
    }
    if (started)
    {
        g.setColour (c->colour);
        g.strokePath (p, juce::PathStrokeType (1.2f));
    }
}

void ControllerLane::editAt (juce::Point<int> pos, bool erase)
{
    auto* c = roll.getClip();
    if (c == nullptr) return;
    if (! snapshotTaken) { daw.snapshot ("Edit Controllers"); snapshotTaken = true; }
    const float v = juce::jlimit (0.0f, 1.0f, 1.0f - ((float) pos.y - 2.0f) / ((float) getHeight() - 4.0f));
    const int cc = targets()[(size_t) target].second;
    const juce::ScopedLock sl (daw.project->lock);

    if (cc == -1)
    {
        const bool anySel = roll.grid.hasSelection();
        const float x0 = (float) juce::jmin (lastPos.x, pos.x) - 3.0f, x1 = (float) juce::jmax (lastPos.x, pos.x) + 3.0f;
        for (size_t i = 0; i < c->notes.size(); ++i)
        {
            const float x = roll.beatToX (c->notes[i].start);
            if (x >= x0 && x <= x1 && (! anySel || (i < roll.grid.selected.size() && roll.grid.selected[i])))
                c->notes[i].velocity = juce::jmax (0.02f, v);
        }
    }
    else if (cc <= -4)
    {
        const int type = -4 - cc;
        if (auto* t = roll.getTrack(); t != nullptr && ! t->mpe.load())
        {
            // drawing per-note expression switches the track to MPE playback
            t->mpe = true;
            if (t->bendRange.load() < 12.0f) t->bendRange = 48.0f;
        }
        const float range = juce::jmax (1.0f, roll.getTrack() != nullptr ? roll.getTrack()->bendRange.load() : 48.0f);
        const double beat = roll.xToBeat ((float) pos.x);
        const double b0 = roll.xToBeat ((float) juce::jmin (lastPos.x, pos.x)), b1 = roll.xToBeat ((float) juce::jmax (lastPos.x, pos.x));
        const bool anySel = roll.grid.hasSelection();
        const double step = 1.0 / 32.0;
        for (size_t i = 0; i < c->notes.size(); ++i)
        {
            auto& n = c->notes[i];
            const bool sel = i < roll.grid.selected.size() && roll.grid.selected[i];
            if (anySel ? ! sel : (beat < n.start || beat > n.start + n.length)) continue;
            if (beat < n.start - step || beat > n.start + n.length + step) continue;
            const double r0 = b0 - n.start - step * 0.5, r1 = b1 - n.start + step * 0.5;
            n.expression.erase (std::remove_if (n.expression.begin(), n.expression.end(), [&] (const NoteExpression& e)
            {
                return e.type == type && e.beat >= r0 && e.beat <= r1;
            }), n.expression.end());
            if (! erase)
            {
                const double rel = juce::jlimit (0.0, n.length, std::round ((beat - n.start) / step) * step);
                const float value = type == NoteExpression::PitchBend ? (v * 2.0f - 1.0f) * range : v;
                n.expression.push_back ({ rel, type, value });
                std::sort (n.expression.begin(), n.expression.end(), [] (auto& a, auto& b) { return a.beat < b.beat; });
            }
        }
    }
    else
    {
        const int type = cc == -2 ? CCPoint::PitchBend : cc == -3 ? CCPoint::ChannelPressure : CCPoint::Controller;
        const double b0 = roll.xToBeat ((float) juce::jmin (lastPos.x, pos.x)), b1 = roll.xToBeat ((float) juce::jmax (lastPos.x, pos.x));
        const double step = 1.0 / 32.0;
        c->cc.erase (std::remove_if (c->cc.begin(), c->cc.end(), [&] (const CCPoint& e)
        {
            return e.type == type && (type != CCPoint::Controller || e.number == cc) && e.beat >= b0 - step * 0.5 && e.beat <= b1 + step * 0.5;
        }), c->cc.end());
        if (! erase)
        {
            const double qb = std::round (roll.xToBeat ((float) pos.x) / step) * step;
            c->cc.push_back ({ juce::jmax (0.0, qb), type, juce::jmax (0, cc), v });
            std::sort (c->cc.begin(), c->cc.end(), [] (auto& a, auto& b) { return a.beat < b.beat; });
        }
    }
    daw.project->changed();
    lastPos = pos;
    repaint();
    roll.grid.repaint();
}

void ControllerLane::mouseDown (const juce::MouseEvent& e)
{
    snapshotTaken = false;
    lastPos = e.getPosition();
    editAt (e.getPosition(), e.mods.isPopupMenu());
}

void ControllerLane::mouseDrag (const juce::MouseEvent& e) { editAt (e.getPosition(), e.mods.isPopupMenu()); }
void ControllerLane::mouseUp (const juce::MouseEvent&)     { snapshotTaken = false; }

//==============================================================================
// PianoRoll
//==============================================================================
PianoRoll::PianoRoll (Daw& d) : grid (d, *this), keys (d, *this), lane (d, *this), daw (d)
{
    addAndMakeVisible (title);
    title.setFont (juce::FontOptions (13.0f, juce::Font::bold));
    title.setColour (juce::Label::textColourId, Theme::text);

    addAndMakeVisible (velocityLabel);
    velocityLabel.setColour (juce::Label::textColourId, Theme::textDim);
    addAndMakeVisible (velocity);
    velocity.setRange (1, 127, 1);
    velocity.setValue (100, juce::dontSendNotification);
    velocity.setTooltip ("Velocity of the selected notes");
    velocity.onDragStart = [this] { daw.snapshot ("Velocity"); };
    velocity.onValueChange = [this]
    {
        auto* c = getClip();
        if (c == nullptr) return;
        const juce::ScopedLock sl (daw.project->lock);
        for (size_t i = 0; i < c->notes.size() && i < grid.selected.size(); ++i)
            if (grid.selected[i])
                c->notes[i].velocity = (float) velocity.getValue() / 127.0f;
        grid.repaint();
        lane.repaint();
    };

    for (auto* b : { &zoomIn, &zoomOut, &quantizeButton, &humanizeButton, &drumButton, &ghostButton, &scaleSnapButton })
    {
        addAndMakeVisible (b);
        b->setWantsKeyboardFocus (false);
    }
    zoomIn.onClick  = [this] { zoom (1.25); };
    zoomOut.onClick = [this] { zoom (0.8); };
    quantizeButton.setTooltip ("Quantize selected notes (or all) to the grid (Q)");
    quantizeButton.onClick = [this] { quantizeSelection (juce::ModifierKeys::currentModifiers.isShiftDown()); };
    humanizeButton.setTooltip ("Randomise timing and velocity slightly");
    humanizeButton.onClick = [this] { humanizeSelection(); };
    drumButton.setClickingTogglesState (true);
    drumButton.setTooltip ("Drum editor: named rows, fixed-length hits");
    drumButton.onClick = [this]
    {
        drumMode = drumButton.getToggleState();
        rowHeight = drumMode ? 18 : 14;
        resized();
        repaint();
        grid.repaint();
        keys.repaint();
    };
    ghostButton.setClickingTogglesState (true);
    ghostButton.setToggleState (true, juce::dontSendNotification);
    ghostButton.setTooltip ("Show notes of the other clips on this track");
    ghostButton.onClick = [this] { showGhosts = ghostButton.getToggleState(); grid.repaint(); };
    scaleSnapButton.setTooltip ("Move the selected notes into the chosen scale");
    scaleSnapButton.onClick = [this] { snapSelectionToScale(); };

    quantizeStrength.addItemList ({ "100%", "75%", "50%", "25%" }, 1);
    quantizeStrength.setSelectedItemIndex (0, juce::dontSendNotification);
    quantizeStrength.setTooltip ("Quantize strength");
    scaleRootBox.addItemList (Scales::rootNames(), 1);
    scaleRootBox.setSelectedItemIndex (0, juce::dontSendNotification);
    scaleRootBox.onChange = [this] { scaleRoot = scaleRootBox.getSelectedItemIndex(); grid.repaint(); };
    scaleTypeBox.addItem ("No Scale", 1);
    for (int i = 0; i < Scales::names().size(); ++i) scaleTypeBox.addItem (Scales::names()[i], i + 2);
    scaleTypeBox.setSelectedId (1, juce::dontSendNotification);
    scaleTypeBox.setTooltip ("Highlight a scale in the grid");
    scaleTypeBox.onChange = [this] { scaleType = scaleTypeBox.getSelectedId() - 2; grid.repaint(); };
    for (int i = 0; i < (int) ControllerLane::targets().size(); ++i)
        laneBox.addItem (ControllerLane::targets()[(size_t) i].first, i + 1);
    laneBox.setSelectedItemIndex (0, juce::dontSendNotification);
    laneBox.setTooltip ("Lane below the notes: velocity, pitch bend or a MIDI CC. Right-drag erases.");
    laneBox.onChange = [this] { lane.target = juce::jmax (0, laneBox.getSelectedItemIndex()); lane.repaint(); };
    for (auto* cb : { &quantizeStrength, &scaleRootBox, &scaleTypeBox, &laneBox })
    {
        cb->setWantsKeyboardFocus (false);
        addAndMakeVisible (cb);
    }

    addAndMakeVisible (viewport);
    viewport.setViewedComponent (&grid, false);
    viewport.setScrollBarThickness (10);
    viewport.onScroll = [this]
    {
        keys.setTopLeftPosition (0, -viewport.getViewPositionY());
        lane.setTopLeftPosition (-viewport.getViewPositionX(), 0);
    };
    addAndMakeVisible (keysHolder);
    keysHolder.addAndMakeVisible (keys);
    addAndMakeVisible (laneHolder);
    laneHolder.addAndMakeVisible (lane);

    daw.addChangeListener (this);
    daw.project->addChangeListener (this);
    startTimerHz (30);
}

PianoRoll::~PianoRoll()
{
    daw.removeChangeListener (this);
    daw.project->removeChangeListener (this);
}

Clip* PianoRoll::getClip() const
{
    auto* c = daw.getSelectedClip();
    return (c != nullptr && c->type == Clip::Type::Midi) ? c : nullptr;
}

Track* PianoRoll::getTrack() const
{
    Track* owner = nullptr;
    if (auto* c = getClip()) daw.project->findClip (c->id, &owner);
    return owner;
}

juce::String PianoRoll::rowName (int pitch) const
{
    if (auto* t = getTrack(); t != nullptr && t->instrument.load() == (int) Track::Instrument::Drums)
    {
        const int pad = pitch - DrumParams::firstNote;
        if (juce::isPositiveAndBelow (pad, DrumParams::numPads))
        {
            auto& f = t->drumParams.pads[(size_t) pad].file;
            return f != juce::File() ? f.getFileNameWithoutExtension() : juce::String (DrumParams::defaultPadName (pad));
        }
    }
    return gmDrumName (pitch);
}

int PianoRoll::viewX() const { return viewport.getViewPositionX(); }

void PianoRoll::paint (juce::Graphics& g)
{
    g.fillAll (Theme::background);
    g.setColour (Theme::panel);
    g.fillRect (0, 0, getWidth(), toolbarHeight);

    if (getClip() == nullptr)
    {
        g.setColour (Theme::textDim);
        g.setFont (juce::FontOptions (15.0f));
        g.drawFittedText ("Select a MIDI clip to edit it here.\n(Double-click an empty spot on a MIDI track to create one.)",
                          getLocalBounds().withTrimmedTop (toolbarHeight), juce::Justification::centred, 2);
    }
    else
    {
        g.setColour (Theme::panel);
        g.fillRect (0, getHeight() - laneHeight, keyWidth, laneHeight);
    }
}

void PianoRoll::resized()
{
    auto r = getLocalBounds();
    auto bar = r.removeFromTop (toolbarHeight).reduced (6, 4);
    auto row1 = bar.removeFromTop (26);
    bar.removeFromTop (2);
    auto row2 = bar;

    title.setBounds (row1.removeFromLeft (240));
    zoomIn.setBounds (row1.removeFromRight (28));
    row1.removeFromRight (4);
    zoomOut.setBounds (row1.removeFromRight (28));
    row1.removeFromRight (16);
    velocity.setBounds (row1.removeFromRight (200));
    velocityLabel.setBounds (row1.removeFromRight (60));

    quantizeButton.setBounds (row2.removeFromLeft (80)); row2.removeFromLeft (3);
    quantizeStrength.setBounds (row2.removeFromLeft (70)); row2.removeFromLeft (8);
    humanizeButton.setBounds (row2.removeFromLeft (80)); row2.removeFromLeft (12);
    scaleRootBox.setBounds (row2.removeFromLeft (56)); row2.removeFromLeft (3);
    scaleTypeBox.setBounds (row2.removeFromLeft (140)); row2.removeFromLeft (3);
    scaleSnapButton.setBounds (row2.removeFromLeft (100)); row2.removeFromLeft (12);
    drumButton.setBounds (row2.removeFromLeft (90)); row2.removeFromLeft (3);
    ghostButton.setBounds (row2.removeFromLeft (64)); row2.removeFromLeft (12);
    laneBox.setBounds (row2.removeFromLeft (160));

    auto laneArea = r.removeFromBottom (laneHeight);
    laneHolder.setBounds (laneArea.withTrimmedLeft (keyWidth).withTrimmedRight (10));
    keysHolder.setBounds (r.withWidth (keyWidth));
    keys.setBounds (0, -viewport.getViewPositionY(), keyWidth, 128 * rowHeight);
    viewport.setBounds (r.withTrimmedLeft (keyWidth));
    layoutGrid();
}

void PianoRoll::layoutGrid()
{
    auto* c = getClip();
    const bool visible = c != nullptr;
    viewport.setVisible (visible);
    keysHolder.setVisible (visible);
    laneHolder.setVisible (visible);
    velocity.setEnabled (visible);
    if (! visible) { title.setText ({}, juce::dontSendNotification); return; }

    title.setText ("Piano Roll - " + c->name, juce::dontSendNotification);
    const int w = juce::jmax (viewport.getMaximumVisibleWidth(), (int) beatToX (c->length + 8.0));
    grid.setSize (w, 128 * rowHeight);
    keys.setSize (keyWidth, 128 * rowHeight);
    lane.setBounds (-viewport.getViewPositionX(), 0, w, laneHolder.getHeight());
}

void PianoRoll::zoom (double factor)
{
    const double centreBeat = xToBeat ((float) (viewport.getViewPositionX() + viewport.getMaximumVisibleWidth() / 2));
    pixelsPerBeat = juce::jlimit (10.0, 600.0, pixelsPerBeat * factor);
    layoutGrid();
    viewport.setViewPosition ((int) (beatToX (centreBeat) - viewport.getMaximumVisibleWidth() / 2), viewport.getViewPositionY());
    grid.repaint();
    lane.repaint();
}

void PianoRoll::quantizeSelection (bool ends)
{
    auto* c = getClip();
    if (c == nullptr) return;
    daw.snapshot ("Quantize");
    const float strength = 1.0f - 0.25f * (float) juce::jmax (0, quantizeStrength.getSelectedItemIndex());
    {
        const juce::ScopedLock sl (daw.project->lock);
        MidiTools::quantize (c->notes, grid.hasSelection() ? &grid.selected : nullptr, daw.gridBeats > 0 ? daw.gridBeats : 0.25, strength, ends);
    }
    daw.project->changed();
}

void PianoRoll::humanizeSelection()
{
    auto* c = getClip();
    if (c == nullptr) return;
    daw.snapshot ("Humanize");
    {
        const juce::ScopedLock sl (daw.project->lock);
        MidiTools::humanize (c->notes, grid.hasSelection() ? &grid.selected : nullptr, 0.02, 0.1f);
    }
    daw.project->changed();
}

void PianoRoll::snapSelectionToScale()
{
    auto* c = getClip();
    if (c == nullptr || scaleType < 0) return;
    daw.snapshot ("Snap to Scale");
    {
        const juce::ScopedLock sl (daw.project->lock);
        const bool anySel = grid.hasSelection();
        for (size_t i = 0; i < c->notes.size(); ++i)
            if (! anySel || (i < grid.selected.size() && grid.selected[i]))
                c->notes[i].pitch = Scales::snap (c->notes[i].pitch, scaleRoot, scaleType);
    }
    daw.project->changed();
}

void PianoRoll::updateVelocitySlider()
{
    auto* c = getClip();
    if (c == nullptr) return;
    for (size_t i = 0; i < c->notes.size() && i < grid.selected.size(); ++i)
        if (grid.selected[i])
        {
            velocity.setValue (juce::roundToInt (c->notes[i].velocity * 127.0f), juce::dontSendNotification);
            return;
        }
}

void PianoRoll::previewNoteOn (int pitch, float vel)
{
    if (! daw.engine->isPlaying())
        daw.engine->keyboardState.noteOn (1, pitch, vel);
}

void PianoRoll::previewNoteOff (int pitch)
{
    daw.engine->keyboardState.noteOff (1, pitch, 0.0f);
}

void PianoRoll::changeListenerCallback (juce::ChangeBroadcaster*)
{
    auto* c = getClip();
    const auto id = c != nullptr ? c->id : 0u;
    const auto count = c != nullptr ? c->notes.size() : 0u;

    if (id != shownClip)
    {
        grid.selected.assign (count, false);
        // drum tracks open in drum mode
        if (auto* t = getTrack())
        {
            const bool drums = t->instrument.load() == (int) Track::Instrument::Drums;
            if (drums != drumMode) { drumButton.setToggleState (drums, juce::sendNotificationSync); }
        }
        layoutGrid();
        int topPitch = 72;
        if (c != nullptr && ! c->notes.empty())
        {
            topPitch = 0;
            for (auto& n : c->notes) topPitch = juce::jmax (topPitch, n.pitch);
            topPitch += 4;
        }
        viewport.setViewPosition (0, juce::jmax (0, pitchToY (juce::jmin (127, topPitch))));
        shownClip = id;
    }
    else if (count != shownNoteCount && count != grid.selected.size())
    {
        grid.selected.assign (count, false);
        layoutGrid();
    }
    shownNoteCount = count;
    repaint();
    grid.repaint();
    lane.repaint();
    keys.repaint();
}

void PianoRoll::timerCallback()
{
    const double pos = daw.engine->getPosition();
    if (! juce::exactlyEqual (pos, lastPlayhead) && getClip() != nullptr)
    {
        grid.repaint();
        lastPlayhead = pos;
    }
}
