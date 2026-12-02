#include "Daw.h"

static juce::PropertiesFile::Options makePropertiesOptions()
{
    juce::PropertiesFile::Options o;
    o.applicationName     = "JuceDAW";
    o.filenameSuffix      = "settings";
    o.folderName          = "JuceDAW";
    o.osxLibrarySubFolder = "Application Support";
    return o;
}

Daw::Daw()
{
    properties.setStorageParameters (makePropertiesOptions());
    plugins = std::make_unique<PluginHost> (properties);
    project = std::make_unique<Project> (*plugins, assets);
    engine  = std::make_unique<AudioEngine> (*project, properties);
    if (auto* s = properties.getUserSettings())
    {
        followPlayhead = s->getBoolValue ("followPlayhead", true);
        applyTheme (s->getIntValue ("theme", 0));
    }
    lastAutosaveMs = juce::Time::getMillisecondCounter();
    lastExitWasCleanAtStartup = lastExitWasClean();
    startTimerHz (30);
}

Daw::~Daw()
{
    stopTimer();
    engine->shutdown();
    project->clear();
    engine.reset();
    project.reset();
    plugins.reset();
    properties.closeFiles();
}

//==============================================================================
// Undo
//==============================================================================
Daw::UndoState Daw::captureState (const UndoState* previous) const
{
    UndoState st;
    st.header = project->headerToXml();
    for (auto& t : project->tracks)
    {
        std::shared_ptr<const juce::XmlElement> xml (project->trackToXml (*t, true).release());
        const auto hash = hashTrackXml (*xml);
        if (previous != nullptr)
            for (size_t i = 0; i < previous->tracks.size(); ++i)
                if (previous->tracks[i].first == t->id && previous->hashes[i] == hash)
                {
                    xml = previous->tracks[i].second;   // unchanged: share the element
                    break;
                }
        st.tracks.push_back ({ t->id, xml });
        st.hashes.push_back (hash);
    }
    return st;
}

juce::int64 Daw::hashTrackXml (const juce::XmlElement& x)
{
    return x.toString (juce::XmlElement::TextFormat().singleLine().withoutHeader()).hashCode64();
}

void Daw::applyExternalState (const UndoState& target)
{
    restore (target);
    engine->updateMidiOutputs();
    sendChangeMessage();
}

size_t Daw::getUndoMemoryElements() const
{
    std::set<const juce::XmlElement*> distinct;
    for (auto* stack : { &undoStack, &redoStack })
        for (auto& e : *stack)
            for (auto& [id, x] : e.state.tracks) distinct.insert (x.get());
    return distinct.size();
}

void Daw::restore (const UndoState& target)
{
    const auto now = captureState (nullptr);
    std::set<juce::uint32> changedTracks;
    for (size_t i = 0; i < target.tracks.size(); ++i)
    {
        bool same = false;
        for (size_t j = 0; j < now.tracks.size(); ++j)
            if (now.tracks[j].first == target.tracks[i].first) { same = now.hashes[j] == target.hashes[i]; break; }
        if (! same) changedTracks.insert (target.tracks[i].first);
    }
    lastUndoRebuiltTracks = (int) changedTracks.size();

    auto xml = std::make_unique<juce::XmlElement> (*target.header);
    for (auto& [id, tx] : target.tracks)
        xml->addChildElement (new juce::XmlElement (*tx));
    project->applyState (*xml, true, &changedTracks);
}

void Daw::snapshot (const juce::String& name)
{
    undoStack.push_back ({ captureState (undoStack.empty() ? nullptr : &undoStack.back().state), name });
    if (undoStack.size() > 1000)
        undoStack.erase (undoStack.begin());
    redoStack.clear();
    dirty = true;
    historyChanged.sendChangeMessage();
}

bool Daw::undo()
{
    if (undoStack.empty())
        return false;
    auto entry = std::move (undoStack.back());
    undoStack.pop_back();
    redoStack.push_back ({ captureState (&entry.state), entry.name });
    restore (entry.state);
    engine->updateMidiOutputs();
    dirty = true;
    sendChangeMessage();
    historyChanged.sendChangeMessage();
    return true;
}

bool Daw::redo()
{
    if (redoStack.empty())
        return false;
    auto entry = std::move (redoStack.back());
    redoStack.pop_back();
    undoStack.push_back ({ captureState (&entry.state), entry.name });
    restore (entry.state);
    engine->updateMidiOutputs();
    dirty = true;
    sendChangeMessage();
    historyChanged.sendChangeMessage();
    return true;
}

void Daw::clearHistory()
{
    undoStack.clear();
    redoStack.clear();
    dirty = false;
    historyChanged.sendChangeMessage();
}

juce::StringArray Daw::getUndoNames() const
{
    juce::StringArray s;
    for (auto& e : undoStack) s.add (e.name);
    return s;
}

juce::StringArray Daw::getRedoNames() const
{
    juce::StringArray s;
    for (auto it = redoStack.rbegin(); it != redoStack.rend(); ++it) s.add (it->name);
    return s;
}

//==============================================================================
// Selection
//==============================================================================
void Daw::selectTrack (juce::uint32 trackId)
{
    if (selectedTrack == trackId)
        return;
    selectedTrack = trackId;
    if (auto* c = getSelectedClip())
    {
        Track* owner = nullptr;
        project->findClip (c->id, &owner);
        if (owner == nullptr || owner->id != trackId)
        {
            selectedClip = 0;
            selectedClips.clear();
        }
    }
    engine->liveMidiTrackId = trackId;
    sendChangeMessage();
}

void Daw::selectClip (juce::uint32 clipId)
{
    Track* owner = nullptr;
    if (clipId != 0 && project->findClip (clipId, &owner) != nullptr)
    {
        selectedTrack = owner->id;
        engine->liveMidiTrackId = owner->id;
    }
    selectedClip = clipId;
    selectedClips.clear();
    if (clipId != 0) selectedClips.insert (clipId);
    sendChangeMessage();
}

void Daw::toggleClipSelection (juce::uint32 clipId)
{
    if (selectedClips.count (clipId)) selectedClips.erase (clipId);
    else selectedClips.insert (clipId);
    selectedClip = selectedClips.empty() ? 0 : (selectedClips.count (clipId) ? clipId : *selectedClips.begin());
    sendChangeMessage();
}

void Daw::setClipSelection (const std::set<juce::uint32>& ids)
{
    selectedClips = ids;
    if (! ids.count (selectedClip))
        selectedClip = ids.empty() ? 0 : *ids.begin();
    sendChangeMessage();
}

Track* Daw::getSelectedTrack() const { return project->findTrack (selectedTrack); }
Clip*  Daw::getSelectedClip() const  { return selectedClip != 0 ? project->findClip (selectedClip) : nullptr; }

std::vector<Clip*> Daw::getSelectedClips() const
{
    std::vector<Clip*> result;
    for (auto id : selectedClips)
        if (auto* c = project->findClip (id))
            result.push_back (c);
    return result;
}

void Daw::copySelection()
{
    auto clips = getSelectedClips();
    if (clips.empty()) return;
    clipboard.clear();
    clipboardOrigin = clips.front()->start;
    for (auto* c : clips) clipboardOrigin = juce::jmin (clipboardOrigin, c->start);
    for (auto* c : clips)
    {
        Track* owner = nullptr;
        project->findClip (c->id, &owner);
        clipboard.push_back ({ owner != nullptr ? owner->id : 0u, cloneClip (*c) });
    }
}

void Daw::pasteAt (double beat)
{
    if (clipboard.empty()) return;
    snapshot ("Paste");
    std::set<juce::uint32> pasted;
    for (auto& item : clipboard)
    {
        const bool midi = item.clip->type == Clip::Type::Midi;
        auto* t = project->findTrack (item.trackId);
        if (clipboard.size() == 1 || t == nullptr)
            if (auto* sel = getSelectedTrack(); sel != nullptr && (sel->type == Track::Type::Midi) == midi && ! sel->isBus())
                t = sel;
        if (t == nullptr || (t->type == Track::Type::Midi) != midi || t->isBus())
        {
            t = nullptr;
            for (auto& tr : project->tracks)
                if ((tr->type == Track::Type::Midi) == midi && ! tr->isBus()) { t = tr.get(); break; }
        }
        if (t == nullptr) continue;
        auto c = cloneClip (*item.clip);
        c->start = beat + (item.clip->start - clipboardOrigin);
        if (auto* added = project->addClip (*t, std::move (c))) pasted.insert (added->id);
    }
    setClipSelection (pasted);
}

void Daw::deleteSelection()
{
    auto clips = getSelectedClips();
    if (clips.empty()) return;
    snapshot (clips.size() > 1 ? "Delete Clips" : "Delete Clip");
    std::vector<juce::uint32> ids;
    for (auto* c : clips) ids.push_back (c->id);
    for (auto id : ids) project->deleteClip (id);
    selectClip (0);
}

void Daw::duplicateSelection()
{
    auto clips = getSelectedClips();
    if (clips.empty()) return;
    snapshot ("Duplicate");
    double lo = clips.front()->start, hi = clips.front()->end();
    for (auto* c : clips) { lo = juce::jmin (lo, c->start); hi = juce::jmax (hi, c->end()); }
    std::set<juce::uint32> added;
    std::vector<std::pair<Track*, std::unique_ptr<Clip>>> copies;
    for (auto* c : clips)
    {
        Track* owner = nullptr;
        project->findClip (c->id, &owner);
        auto copy = cloneClip (*c);
        copy->start += hi - lo;
        copies.push_back ({ owner, std::move (copy) });
    }
    for (auto& [owner, copy] : copies)
        if (owner != nullptr)
            if (auto* a = project->addClip (*owner, std::move (copy))) added.insert (a->id);
    setClipSelection (added);
}

//==============================================================================
double Daw::snap (double beat) const
{
    if (gridIsBar)
    {
        const auto info = project->barAt (beat);
        return (beat - info.start) < info.length * 0.5 ? info.start : info.start + info.length;
    }
    return gridBeats > 0 ? std::round (beat / gridBeats) * gridBeats : beat;
}

double Daw::snapFloor (double beat) const
{
    if (gridIsBar) return project->barAt (beat).start;
    return gridBeats > 0 ? std::floor (beat / gridBeats + 1.0e-9) * gridBeats : beat;
}

//==============================================================================
// Automation recording
//==============================================================================
void Daw::recordPoint (Track& t, AutomationLane& lane, float value)
{
    const double now = engine->getPosition();
    auto& ws = writeStates[juce::String (t.id) + "/" + lane.param];
    {
        const juce::ScopedLock sl (project->lock);
        if (ws.lastBeat >= 0 && now > ws.lastBeat)
            lane.removeRange (ws.lastBeat + 1.0e-6, now);
        lane.addPoint (now, value);
    }
    ws.lastBeat = now;
}

void Daw::paramTouched (Track& t, const juce::String& param, float normalised, int gesture)
{
    lastTouchedTrack = t.id;
    lastTouchedParam = param;

    const int mode = t.autoMode.load();
    if (! engine->isPlaying() || ! (mode == Track::AutoTouch || mode == Track::AutoLatch || mode == Track::AutoWrite))
        return;

    auto& lane = project->getOrCreateLane (t, param);
    if (gesture == 2)
    {
        if (mode == Track::AutoTouch)
        {
            lane.touched = false;
            writeStates.erase (juce::String (t.id) + "/" + param);
        }
        return;
    }
    if (! lane.touched.load())
    {
        lane.touched = true;
        writeStates[juce::String (t.id) + "/" + param].lastBeat = -1;
    }
    recordPoint (t, lane, normalised);
    dirty = true;
}

//==============================================================================
void Daw::timerCallback()
{
    const bool playing = engine->isPlaying();

    // continuous writing for latched / write-mode lanes
    if (playing)
    {
        for (auto& t : project->tracks)
        {
            const int mode = t->autoMode.load();
            if (mode != Track::AutoLatch && mode != Track::AutoWrite) continue;
            for (auto& lane : t->automation)
                if (lane->touched.load())
                {
                    float v = 0;
                    if (Project::getParam (*t, lane->param, v))
                        recordPoint (*t, *lane, v);
                }
        }
    }
    else if (wasPlaying)
    {
        // transport stopped: release all touched lanes
        for (auto& t : project->tracks)
            for (auto& lane : t->automation)
                lane->touched = false;
        writeStates.clear();
        project->changed();
    }
    wasPlaying = playing;

    // plugin parameter changes (from plugin editors) -> automation recording
    for (auto& t : project->tracks)
        for (auto& p : t->plugins)
        {
            PluginSlot::Change changes[64];
            const int n = p->popChanges (changes, 64);
            for (int i = 0; i < n; ++i)
            {
                const auto id = "plug." + juce::String (p->uid) + "." + juce::String (changes[i].index);
                float value = changes[i].value;
                if (changes[i].gesture != 0)
                    if (p->instance != nullptr && juce::isPositiveAndBelow (changes[i].index, p->instance->getParameters().size()))
                        value = p->instance->getParameters()[changes[i].index]->getValue();
                paramTouched (*t, id, value, changes[i].gesture);
            }
        }

    // incoming MIDI CCs -> MIDI learn / mappings
    AudioEngine::CCEvent events[128];
    const int numCC = engine->popCCEvents (events, 128);
    for (int i = 0; i < numCC; ++i)
    {
        const auto& e = events[i];
        if (midiLearnActive && lastTouchedTrack != 0 && lastTouchedParam.isNotEmpty())
        {
            snapshot ("MIDI Learn");
            {
                const juce::ScopedLock sl (project->lock);
                auto& maps = project->midiMappings;
                maps.erase (std::remove_if (maps.begin(), maps.end(), [&] (auto& m) { return m.cc == e.cc && m.channel == e.channel; }), maps.end());
                maps.push_back ({ e.channel, e.cc, lastTouchedTrack, lastTouchedParam });
            }
            midiLearnActive = false;
            if (auto* t = project->findTrack (lastTouchedTrack); t != nullptr && onStatusMessage)
                onStatusMessage ("Mapped CC " + juce::String (e.cc) + " (ch " + juce::String (e.channel) + ") to " + t->name + " / " + project->paramName (*t, lastTouchedParam));
            continue;
        }
        for (auto& m : project->midiMappings)
            if (m.cc == e.cc && (m.channel == 0 || m.channel == e.channel))
                if (auto* t = project->findTrack (m.track))
                {
                    const float v = (float) e.value / 127.0f;
                    Project::setParam (*t, m.param, v);
                    paramTouched (*t, m.param, v, 0);
                    project->changed();
                }
    }

    // external MIDI clock tempo
    if (engine->syncToMidiClock.load())
    {
        const double ext = engine->externalBpm.load();
        if (ext > 20.0 && std::abs (ext - project->bpm.load()) > 0.3)
        {
            project->bpm = std::round (ext * 10.0) / 10.0;
            project->tempoChanged();
        }
    }

    // plugin latency changes -> recompute delay compensation
    static int latencyCounter = 0;
    if (++latencyCounter >= 15)
    {
        latencyCounter = 0;
        if (project->latenciesChanged())
            project->rebuildGraph();
    }

    // autosave every 2 minutes when there are unsaved changes
    const auto nowMs = juce::Time::getMillisecondCounter();
    if (dirty && nowMs - lastAutosaveMs > 120000)
    {
        lastAutosaveMs = nowMs;
        if (auto xml = project->toXml())
        {
            xml->setAttribute ("autosaveOf", project->file.getFullPathName());
            xml->writeTo (getAutosaveFile());
        }
    }
}

juce::File Daw::getAutosaveFile() const
{
    return const_cast<juce::ApplicationProperties&> (properties).getUserSettings()->getFile().getSiblingFile ("autosave.jdaw");
}

void Daw::markCleanExit (bool clean)
{
    if (auto* s = properties.getUserSettings())
    {
        s->setValue ("cleanExit", clean);
        s->saveIfNeeded();
    }
    if (clean) getAutosaveFile().deleteFile();
}

bool Daw::lastExitWasClean() const
{
    if (auto* s = const_cast<juce::ApplicationProperties&> (properties).getUserSettings())
        return s->getBoolValue ("cleanExit", true);
    return true;
}

//==============================================================================
void Daw::applyTheme (int index)
{
    themeIndex = juce::jlimit (0, 2, index);
    using C = juce::Colour;
    switch (themeIndex)
    {
        case 1: // Midnight
            Theme::background = C (0xff0f1218); Theme::panel = C (0xff161a22); Theme::panelLight = C (0xff1f2530);
            Theme::lane = C (0xff12161d); Theme::laneAlt = C (0xff151a22); Theme::gridLine = C (0xff1f2530);
            Theme::barLine = C (0xff2c3442); Theme::text = C (0xffd5dbe6); Theme::textDim = C (0xff7d8899);
            Theme::accent = C (0xff6f8cff); Theme::playhead = C (0xfff2f2f2);
            break;
        case 2: // Light
            Theme::background = C (0xffe9ebef); Theme::panel = C (0xfff4f5f7); Theme::panelLight = C (0xffffffff);
            Theme::lane = C (0xffe2e5ea); Theme::laneAlt = C (0xffdcdfe5); Theme::gridLine = C (0xffcfd3da);
            Theme::barLine = C (0xffb5bbc5); Theme::text = C (0xff1f2329); Theme::textDim = C (0xff5d6470);
            Theme::accent = C (0xff2f7fc4); Theme::playhead = C (0xff20242a);
            break;
        default:
            Theme::background = C (0xff1b1d21); Theme::panel = C (0xff23262b); Theme::panelLight = C (0xff2d3137);
            Theme::lane = C (0xff202328); Theme::laneAlt = C (0xff24272d); Theme::gridLine = C (0xff2f333a);
            Theme::barLine = C (0xff3d424b); Theme::text = C (0xffd9dde3); Theme::textDim = C (0xff8a919c);
            Theme::accent = C (0xff4fa3e0); Theme::playhead = C (0xfff2f2f2);
            break;
    }
    if (auto* s = properties.getUserSettings())
        s->setValue ("theme", themeIndex);
}
