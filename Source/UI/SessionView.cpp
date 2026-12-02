#include "SessionView.h"
#include "Dialogs.h"

SessionView::SessionView (Daw& d) : daw (d)
{
    setTitle ("Session view (clip launcher)");
    stopAll.onClick = [this] { daw.engine->stopAllSlots(); repaint(); };
    stopAll.setTooltip ("Stop every session clip and return to the arrangement");
    addScene.onClick = [this] { daw.snapshot ("Add Scene"); daw.project->setNumScenes (daw.project->numScenes + 1); };
    quantize.addItemList ({ "Launch: immediately", "Launch: next beat", "Launch: next bar", "Launch: every 2 bars" }, 1);
    quantize.onChange = [this]
    {
        static const double q[] = { 0.0, 1.0, -1.0, 8.0 };
        daw.project->launchQuantize = q[juce::jlimit (0, 3, quantize.getSelectedItemIndex())];
    };
    for (juce::Component* c : { (juce::Component*) &stopAll, (juce::Component*) &addScene, (juce::Component*) &quantize })
    {
        c->setWantsKeyboardFocus (false);
        addAndMakeVisible (c);
    }
    daw.project->addChangeListener (this);
    daw.addChangeListener (this);
    changeListenerCallback (nullptr);
    startTimerHz (12);
}

SessionView::~SessionView()
{
    daw.project->removeChangeListener (this);
    daw.removeChangeListener (this);
}

void SessionView::changeListenerCallback (juce::ChangeBroadcaster*)
{
    const double q = daw.project->launchQuantize.load();
    quantize.setSelectedItemIndex (juce::exactlyEqual (q, 0.0) ? 0 : juce::exactlyEqual (q, 1.0) ? 1 : q < 0 ? 2 : 3, juce::dontSendNotification);
    repaint();
}

void SessionView::timerCallback()
{
    if (! isShowing()) return;
    blink = ! blink;
    repaint();
}

std::vector<Track*> SessionView::columns() const
{
    std::vector<Track*> cols;
    for (auto& t : daw.project->tracks)
        if (! t->isBus()) cols.push_back (t.get());
    return cols;
}

juce::Rectangle<int> SessionView::cellBounds (int column, int scene) const
{
    return { column * columnWidth + 4, toolbarHeight + headerHeight + scene * rowHeight + 2, columnWidth - 8, rowHeight - 4 };
}

bool SessionView::cellAt (juce::Point<int> p, int& column, int& scene) const
{
    if (p.y < toolbarHeight + headerHeight || p.x >= getWidth() - sceneWidth) return false;
    column = p.x / columnWidth;
    scene = (p.y - toolbarHeight - headerHeight) / rowHeight;
    return column < (int) columns().size() && scene < daw.project->numScenes;
}

void SessionView::resized()
{
    auto bar = getLocalBounds().removeFromTop (toolbarHeight).reduced (6, 4);
    stopAll.setBounds (bar.removeFromRight (120));
    bar.removeFromRight (6);
    addScene.setBounds (bar.removeFromRight (70));
    bar.removeFromRight (6);
    quantize.setBounds (bar.removeFromRight (180));
}

void SessionView::paint (juce::Graphics& g)
{
    g.fillAll (Theme::background);
    g.setColour (Theme::panel);
    g.fillRect (0, 0, getWidth(), toolbarHeight);
    g.setColour (Theme::textDim);
    g.setFont (juce::FontOptions (12.0f));
    g.drawText ("SESSION - click a clip to launch it, click an empty slot to stop the track, double-click to create / edit",
                8, 0, getWidth() - 420, toolbarHeight, juce::Justification::centredLeft, true);

    auto cols = columns();
    const int scenes = daw.project->numScenes;
    const double pos = daw.engine->getPosition();

    for (int c = 0; c < (int) cols.size(); ++c)
    {
        auto& t = *cols[(size_t) c];
        auto header = juce::Rectangle<int> (c * columnWidth + 2, toolbarHeight + 2, columnWidth - 4, headerHeight - 4);
        g.setColour (t.colour.withAlpha (0.7f));
        g.fillRoundedRectangle (header.toFloat(), 3.0f);
        g.setColour (juce::Colours::black.withAlpha (0.85f));
        g.setFont (juce::FontOptions (12.0f, juce::Font::bold));
        g.drawText (t.name, header.reduced (6, 0), juce::Justification::centredLeft, true);

        const int playingSlot = t.sessionPlaying.load();
        const int queued = t.sessionQueued.load();
        for (int s = 0; s < scenes; ++s)
        {
            auto r = cellBounds (c, s).toFloat();
            const Clip* clip = s < (int) t.slots.size() ? t.slots[(size_t) s].get() : nullptr;
            if (clip == nullptr)
            {
                g.setColour (Theme::panel);
                g.fillRoundedRectangle (r, 3.0f);
                g.setColour (Theme::textDim.withAlpha (0.4f));
                g.drawRect (r.withSizeKeepingCentre (8, 8), 1.0f);   // stop square
                continue;
            }
            const bool isPlaying = playingSlot == s, isQueued = queued == s && blink;
            g.setColour (clip->colour.withAlpha (isPlaying ? 0.95f : 0.55f));
            g.fillRoundedRectangle (r, 3.0f);
            if (isPlaying && clip->length > 0)
            {
                const double progress = std::fmod (juce::jmax (0.0, pos - t.sessionLaunchBeat), clip->length) / clip->length;
                g.setColour (juce::Colours::white.withAlpha (0.35f));
                g.fillRect (r.withWidth ((float) (r.getWidth() * progress)).withTrimmedTop (r.getHeight() - 4.0f));
            }
            if (daw.selectedClip == clip->id)
            {
                g.setColour (juce::Colours::white);
                g.drawRoundedRectangle (r, 3.0f, 1.5f);
            }
            juce::Path tri;
            const float cx = r.getX() + 10, cy = r.getCentreY();
            tri.addTriangle (cx - 4, cy - 5, cx - 4, cy + 5, cx + 5, cy);
            g.setColour (isPlaying || isQueued ? juce::Colours::white : juce::Colours::black.withAlpha (0.6f));
            g.fillPath (tri);
            g.setColour (juce::Colours::black.withAlpha (0.85f));
            g.setFont (juce::FontOptions (11.5f));
            g.drawText (clip->name, r.withTrimmedLeft (20).reduced (2, 0), juce::Justification::centredLeft, true);
        }
        // stop button row
        auto stopR = cellBounds (c, scenes).toFloat();
        g.setColour (playingSlot >= 0 ? Theme::panelLight : Theme::panel);
        g.fillRoundedRectangle (stopR, 3.0f);
        g.setColour (Theme::text);
        g.fillRect (stopR.withSizeKeepingCentre (9, 9));
    }

    // scene launchers
    const int sx = getWidth() - sceneWidth;
    for (int s = 0; s < scenes; ++s)
    {
        auto r = juce::Rectangle<int> (sx + 4, toolbarHeight + headerHeight + s * rowHeight + 2, sceneWidth - 8, rowHeight - 4).toFloat();
        g.setColour (Theme::panelLight);
        g.fillRoundedRectangle (r, 3.0f);
        juce::Path tri;
        tri.addTriangle (r.getX() + 8, r.getCentreY() - 5, r.getX() + 8, r.getCentreY() + 5, r.getX() + 17, r.getCentreY());
        g.setColour (Theme::text);
        g.fillPath (tri);
        g.setFont (juce::FontOptions (12.0f));
        g.drawText ("Scene " + juce::String (s + 1), r.withTrimmedLeft (24), juce::Justification::centredLeft);
    }
    if (cols.empty())
    {
        g.setColour (Theme::textDim);
        g.drawText ("Add MIDI or audio tracks to use the clip launcher.", getLocalBounds().withTrimmedTop (toolbarHeight), juce::Justification::centred);
    }
}

void SessionView::mouseDown (const juce::MouseEvent& e)
{
    const int scenes = daw.project->numScenes;
    if (e.x >= getWidth() - sceneWidth)
    {
        const int s = (e.y - toolbarHeight - headerHeight) / rowHeight;
        if (e.y > toolbarHeight + headerHeight && s < scenes) daw.engine->launchScene (s);
        return;
    }
    auto cols = columns();
    const int c = e.x / columnWidth;
    const int s = (e.y - toolbarHeight - headerHeight) / rowHeight;
    if (e.y < toolbarHeight + headerHeight || c >= (int) cols.size()) return;
    auto& t = *cols[(size_t) c];
    daw.selectTrack (t.id);
    if (s == scenes) { daw.engine->stopSlot (t); return; }
    if (s > scenes) return;

    const Clip* clip = s < (int) t.slots.size() ? t.slots[(size_t) s].get() : nullptr;
    if (e.mods.isPopupMenu())
    {
        if (clip != nullptr) showClipMenu (t, s); else showEmptyMenu (t, s);
        return;
    }
    if (clip != nullptr)
    {
        daw.selectClip (clip->id);
        daw.engine->launchSlot (t, s);
    }
    else
    {
        daw.engine->stopSlot (t);
    }
    repaint();
}

void SessionView::mouseDoubleClick (const juce::MouseEvent& e)
{
    int c = 0, s = 0;
    if (! cellAt (e.getPosition(), c, s)) return;
    auto& t = *columns()[(size_t) c];
    const Clip* clip = s < (int) t.slots.size() ? t.slots[(size_t) s].get() : nullptr;
    if (clip == nullptr && t.type == Track::Type::Midi)
    {
        daw.snapshot ("Create Session Clip");
        auto nc = std::make_unique<Clip>();
        nc->type = Clip::Type::Midi;
        nc->name = t.name + " " + juce::String (s + 1);
        nc->length = daw.project->barAt (0).length;
        if (auto* added = daw.project->setSlotClip (t, s, std::move (nc))) daw.selectClip (added->id);
    }
    if (daw.openPianoRoll && (clip == nullptr ? t.type == Track::Type::Midi : clip->type == Clip::Type::Midi))
        daw.openPianoRoll();
}

void SessionView::showClipMenu (Track& t, int scene)
{
    juce::PopupMenu m;
    m.addItem (1, "Launch");
    m.addItem (2, "Edit in Piano Roll");
    m.addItem (3, "Rename...");
    m.addItem (4, "Duplicate to Next Empty Slot");
    m.addItem (5, "Copy to Arrangement at Playhead");
    m.addItem (7, "Set Length...");
    m.addSeparator();
    m.addItem (6, "Delete");
    const auto trackId = t.id;
    m.showMenuAsync (juce::PopupMenu::Options(), [this, trackId, scene] (int r)
    {
        auto* tr = daw.project->findTrack (trackId);
        if (tr == nullptr || r == 0 || scene >= (int) tr->slots.size() || tr->slots[(size_t) scene] == nullptr) return;
        auto& clip = *tr->slots[(size_t) scene];
        switch (r)
        {
            case 1: daw.engine->launchSlot (*tr, scene); break;
            case 2: daw.selectClip (clip.id); if (daw.openPianoRoll) daw.openPianoRoll(); break;
            case 3:
                Dialogs::askText ("Rename Clip", {}, clip.name, [this, id = clip.id] (const juce::String& s)
                {
                    if (auto* c = daw.project->findClip (id)) { daw.snapshot ("Rename Clip"); c->name = s; daw.project->changed(); }
                });
                break;
            case 4:
            {
                for (int k = scene + 1; k < daw.project->numScenes; ++k)
                    if (k >= (int) tr->slots.size() || tr->slots[(size_t) k] == nullptr)
                    {
                        daw.snapshot ("Duplicate Session Clip");
                        auto copy = cloneClip (clip);
                        daw.project->setSlotClip (*tr, k, std::move (copy));
                        break;
                    }
                break;
            }
            case 5:
            {
                daw.snapshot ("Copy to Arrangement");
                auto copy = cloneClip (clip);
                copy->start = daw.snapFloor (daw.engine->getPosition());
                daw.project->addClip (*tr, std::move (copy));
                break;
            }
            case 7:
                Dialogs::askNumber ("Clip Length", "Length in beats:", clip.length, [this, id = clip.id] (double v)
                {
                    if (auto* c = daw.project->findClip (id); c != nullptr && v > 0.01)
                    {
                        daw.snapshot ("Clip Length");
                        { const juce::ScopedLock sl (daw.project->lock); c->length = v; }
                        daw.project->changed();
                    }
                });
                break;
            case 6: daw.snapshot ("Delete Session Clip"); daw.project->clearSlot (*tr, scene); break;
            default: break;
        }
    });
}

void SessionView::showEmptyMenu (Track& t, int scene)
{
    juce::PopupMenu m;
    if (t.type == Track::Type::Midi) m.addItem (1, "Create MIDI Clip");
    m.addItem (2, "Paste Clip", ! daw.clipboard.empty());
    m.addItem (3, "Insert Selected Arrangement Clip", daw.getSelectedClip() != nullptr);
    const auto trackId = t.id;
    m.showMenuAsync (juce::PopupMenu::Options(), [this, trackId, scene] (int r)
    {
        auto* tr = daw.project->findTrack (trackId);
        if (tr == nullptr || r == 0) return;
        std::unique_ptr<Clip> c;
        if (r == 1)
        {
            c = std::make_unique<Clip>();
            c->type = Clip::Type::Midi;
            c->name = tr->name + " " + juce::String (scene + 1);
            c->length = daw.project->barAt (0).length;
        }
        else if (r == 2 && ! daw.clipboard.empty()) c = cloneClip (*daw.clipboard.front().clip);
        else if (r == 3) if (auto* sel = daw.getSelectedClip()) c = cloneClip (*sel);
        if (c == nullptr || (c->type == Clip::Type::Midi) != (tr->type == Track::Type::Midi)) return;
        daw.snapshot ("Add Session Clip");
        if (auto* added = daw.project->setSlotClip (*tr, scene, std::move (c))) daw.selectClip (added->id);
    });
}
