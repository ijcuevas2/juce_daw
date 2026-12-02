#include "MainComponent.h"
#include "MidiTools.h"
#include "UI/Dialogs.h"
#include "UI/CollabPanel.h"

namespace Cmd
{
    enum : juce::CommandID
    {
        newProject = 0x2000, openProject, saveProject, saveProjectAs, saveTemplate, collectFiles, relinkFiles,
        exportMix, exportMidi, importFile, loadDemo,
        undo, redo, history, cut, deleteSelection, duplicateClip, splitClip, copyClip, pasteClip, selectAll, quantizeClips,
        insertTime, deleteTime, addMarker, nextMarker, prevMarker,
        addMidiTrack, addAudioTrack, addBusTrack, deleteTrack, freezeTrack, bounceTrack, toggleAutomation,
        playStop, record, goToStart, toggleLoop, toggleMetronome, togglePunch, toggleOverdub, toggleRecQuantize, toggleLatencyComp,
        zoomIn, zoomOut, zoomTaller, zoomShorter, showMixer, showEditor, showDevices, showBrowser, showScript, floatMixer, floatEditor,
        toggleFollow,
        audioSettings, pluginManager, keyMappings, midiLearn, clearMappings, syncClock, rescanMidi
    };

    constexpr int recentBase = 0x5000, templateBase = 0x6000, themeBase = 0x7000, scaleBase = 0x7100, clockBase = 0x7200, surfaceBase = 0x7300, collabItem = 0x7400;
}

//==============================================================================
MainComponent::MainComponent()
    : transport (daw), arrangement (daw)
{
    setOpaque (true);
    surface = std::make_unique<ControlSurface> (daw);
    surface->loadSettings();
    collab = std::make_unique<Collaboration> (daw);

    addAndMakeVisible (transport);
    addAndMakeVisible (arrangement);
    addAndMakeVisible (divider);
    addAndMakeVisible (tabs);

    mixer = new MixerView (daw);
    pianoRoll = new PianoRoll (daw);
    devices = new DevicePanel (daw);
    tabs.addTab ("Mixer", Theme::panel, mixer, true);
    tabs.addTab ("Piano Roll", Theme::panel, pianoRoll, true);
    tabs.addTab ("Devices", Theme::panel, devices, true);
    tabs.addTab ("Browser", Theme::panel, new BrowserPanel (daw), true);
    tabs.addTab ("Script", Theme::panel, new ScriptConsole (daw), true);
    tabs.addTab ("Session", Theme::panel, new SessionView (daw), true);
    tabs.addTab ("Score", Theme::panel, new ScoreView (daw), true);
    tabs.addTab ("Video", Theme::panel, new VideoView (daw), true);
    tabs.setTabBarDepth (28);
    tabs.setOutline (0);
    tabs.setCurrentTabIndex (2);

    daw.openPianoRoll = [this] { tabs.setCurrentTabIndex (1); };
    daw.onFreezeRequest = [this] (juce::uint32 id, bool bounce) { freezeTrack (id, bounce); };
    daw.onStatusMessage = [this] (const juce::String& s)
    {
        if (s.startsWith ("open:"))
        {
            const juce::File f (s.fromFirstOccurrenceOf ("open:", false, false));
            confirmDiscard ([this, f] { openFile (f); });
            return;
        }
        transport.setStatus (s);
    };
    devices->openPluginEditor = [this] (juce::AudioPluginInstance& p, const juce::String& t) { openPluginEditor (p, t); };
    daw.project->onPluginWillBeDeleted = [this] (juce::AudioPluginInstance* p) { closePluginEditor (p); };

    daw.engine->onRecordingWillFinish = [this] { daw.snapshot ("Record"); };
    daw.engine->onRecordingFinished = [this] { daw.project->changed(); };

    layout.setItemLayout (0, 160, -1.0, -0.55);  // arrangement
    layout.setItemLayout (1, 6, 6, 6);           // divider
    layout.setItemLayout (2, 200, -0.75, -0.45); // tabs

    if (auto* s = daw.properties.getUserSettings())
        recentFiles.restoreFromString (s->getValue ("recentFiles"));
    recentFiles.setMaxNumberOfItems (12);

    commandManager.registerAllCommandsForTarget (this);
    commandManager.setFirstCommandTarget (this);
    if (auto* s = daw.properties.getUserSettings())
        if (auto xml = s->getXmlValue ("keyMappings"))
            commandManager.getKeyMappings()->restoreFromXml (*xml);
    commandManager.getKeyMappings()->addChangeListener (this);
    addKeyListener (commandManager.getKeyMappings());
    setApplicationCommandManagerToWatch (&commandManager);
    setWantsKeyboardFocus (true);

    createDemoSong();
    daw.markCleanExit (false);

    // developer aid for screenshots / UI tests: JUCEDAW_START_TAB=0..4
    const auto startTab = juce::SystemStats::getEnvironmentVariable ("JUCEDAW_START_TAB", {});
    if (startTab.isNotEmpty())
        tabs.setCurrentTabIndex (juce::jlimit (0, tabs.getNumTabs() - 1, startTab.getIntValue()));

    setSize (1440, 900);
    startTimer (400);
}

MainComponent::~MainComponent()
{
    commandManager.getKeyMappings()->removeChangeListener (this);
    daw.project->onPluginWillBeDeleted = nullptr;
    daw.onStatusMessage = nullptr;
    surface.reset();
    collab.reset();
    pluginWindows.clear();
    floatingWindows.clear();
    setApplicationCommandManagerToWatch (nullptr);
    daw.markCleanExit (true);
}

void MainComponent::paint (juce::Graphics& g)
{
    g.fillAll (Theme::background);
}

void MainComponent::resized()
{
    auto r = getLocalBounds();
    transport.setBounds (r.removeFromTop (54));
    juce::Component* comps[] = { &arrangement, &divider, &tabs };
    layout.layOutComponents (comps, 3, r.getX(), r.getY(), r.getWidth(), r.getHeight(), true, true);
}

void MainComponent::timerCallback()
{
    auto name = daw.project->file.existsAsFile() ? daw.project->file.getFileNameWithoutExtension() : juce::String ("Untitled");
    auto title = "JuceDAW - " + name + (daw.dirty ? " *" : "");
    if (title != lastTitle)
        if (auto* w = findParentComponentOfClass<juce::DocumentWindow>())
        {
            w->setName (title);
            lastTitle = title;
        }
}

void MainComponent::changeListenerCallback (juce::ChangeBroadcaster*)
{
    // key mappings edited: persist them
    if (auto xml = commandManager.getKeyMappings()->createXml (true))
        if (auto* s = daw.properties.getUserSettings())
            s->setValue ("keyMappings", xml.get());
}

//==============================================================================
// Commands
//==============================================================================
void MainComponent::getAllCommands (juce::Array<juce::CommandID>& c)
{
    for (juce::CommandID id = Cmd::newProject; id <= Cmd::rescanMidi; ++id)
        c.add (id);
}

void MainComponent::getCommandInfo (juce::CommandID id, juce::ApplicationCommandInfo& info)
{
    using K = juce::KeyPress;
    const auto cmd = juce::ModifierKeys::commandModifier;
    const auto shift = juce::ModifierKeys::shiftModifier;
    const auto alt = juce::ModifierKeys::altModifier;
    const bool hasClip = ! daw.selectedClips.empty();
    auto* track = daw.getSelectedTrack();
    auto& e = *daw.engine;

    switch (id)
    {
        case Cmd::newProject:      info.setInfo ("New Project", "", "File", 0); info.addDefaultKeypress ('n', cmd); break;
        case Cmd::openProject:     info.setInfo ("Open Project...", "", "File", 0); info.addDefaultKeypress ('o', cmd); break;
        case Cmd::saveProject:     info.setInfo ("Save", "", "File", 0); info.addDefaultKeypress ('s', cmd); break;
        case Cmd::saveProjectAs:   info.setInfo ("Save As...", "", "File", 0); info.addDefaultKeypress ('s', cmd | shift); break;
        case Cmd::saveTemplate:    info.setInfo ("Save as Template...", "", "File", 0); break;
        case Cmd::collectFiles:    info.setInfo ("Collect All Files and Save", "Copies every referenced audio file next to the project", "File", 0); break;
        case Cmd::relinkFiles:     info.setInfo ("Relink Missing Files...", "", "File", 0); break;
        case Cmd::exportMix:       info.setInfo ("Export Audio / Stems...", "", "File", 0); info.addDefaultKeypress ('e', cmd | shift); break;
        case Cmd::exportMidi:      info.setInfo ("Export MIDI File...", "", "File", 0); break;
        case Cmd::importFile:      info.setInfo ("Import Audio / MIDI...", "", "File", 0); info.addDefaultKeypress ('i', cmd); break;
        case Cmd::loadDemo:        info.setInfo ("Load Demo Song", "", "File", 0); break;

        case Cmd::undo:            info.setInfo ("Undo", "", "Edit", 0); info.addDefaultKeypress ('z', cmd); info.setActive (daw.canUndo()); break;
        case Cmd::redo:            info.setInfo ("Redo", "", "Edit", 0); info.addDefaultKeypress ('z', cmd | shift); info.addDefaultKeypress ('y', cmd); info.setActive (daw.canRedo()); break;
        case Cmd::history:         info.setInfo ("Undo History...", "", "Edit", 0); info.addDefaultKeypress ('h', cmd | shift); break;
        case Cmd::cut:             info.setInfo ("Cut Clips", "", "Edit", 0); info.addDefaultKeypress ('x', cmd); info.setActive (hasClip); break;
        case Cmd::deleteSelection: info.setInfo ("Delete", "", "Edit", 0); info.addDefaultKeypress (K::deleteKey, 0); info.addDefaultKeypress (K::backspaceKey, 0); break;
        case Cmd::duplicateClip:   info.setInfo ("Duplicate Clips", "", "Edit", 0); info.addDefaultKeypress ('d', cmd); info.setActive (hasClip); break;
        case Cmd::splitClip:       info.setInfo ("Split Clips at Playhead", "", "Edit", 0); info.addDefaultKeypress ('e', cmd); info.setActive (hasClip); break;
        case Cmd::copyClip:        info.setInfo ("Copy Clips", "", "Edit", 0); info.addDefaultKeypress ('c', cmd); info.setActive (hasClip); break;
        case Cmd::pasteClip:       info.setInfo ("Paste at Playhead", "", "Edit", 0); info.addDefaultKeypress ('v', cmd); info.setActive (! daw.clipboard.empty()); break;
        case Cmd::selectAll:       info.setInfo ("Select All", "", "Edit", 0); info.addDefaultKeypress ('a', cmd); break;
        case Cmd::quantizeClips:   info.setInfo ("Quantize Selected MIDI Clips", "", "Edit", 0); info.addDefaultKeypress ('q', cmd); info.setActive (hasClip); break;
        case Cmd::insertTime:      info.setInfo ("Insert Silence (Loop Range)", "Shifts everything after the loop start right by the loop length", "Edit", 0); break;
        case Cmd::deleteTime:      info.setInfo ("Delete Time (Loop Range)", "Removes the loop range and closes the gap on all tracks", "Edit", 0); break;
        case Cmd::addMarker:       info.setInfo ("Add Marker at Playhead", "", "Edit", 0); info.addDefaultKeypress ('k', cmd); break;
        case Cmd::nextMarker:      info.setInfo ("Next Marker", "", "Edit", 0); info.addDefaultKeypress ('.', 0); break;
        case Cmd::prevMarker:      info.setInfo ("Previous Marker", "", "Edit", 0); info.addDefaultKeypress (',', 0); break;

        case Cmd::addMidiTrack:    info.setInfo ("Add MIDI Track", "", "Track", 0); info.addDefaultKeypress ('t', cmd); break;
        case Cmd::addAudioTrack:   info.setInfo ("Add Audio Track", "", "Track", 0); info.addDefaultKeypress ('t', cmd | shift); break;
        case Cmd::addBusTrack:     info.setInfo ("Add Bus Track", "A bus for sends, groups and folders", "Track", 0); info.addDefaultKeypress ('b', cmd | shift); break;
        case Cmd::deleteTrack:     info.setInfo ("Delete Selected Track", "", "Track", 0); info.addDefaultKeypress (K::deleteKey, cmd); info.setActive (track != nullptr); break;
        case Cmd::freezeTrack:     info.setInfo (track != nullptr && track->frozen ? "Unfreeze Track" : "Freeze Track", "", "Track", 0); info.setActive (track != nullptr && ! track->isBus()); break;
        case Cmd::bounceTrack:     info.setInfo ("Bounce Track in Place", "", "Track", 0); info.setActive (track != nullptr && ! track->isBus()); break;
        case Cmd::toggleAutomation:info.setInfo ("Show Automation Lane", "", "Track", 0); info.addDefaultKeypress ('a', 0); info.setActive (track != nullptr); info.setTicked (track != nullptr && track->showAutomation); break;

        case Cmd::playStop:        info.setInfo ("Play / Pause", "", "Transport", 0); info.addDefaultKeypress (K::spaceKey, 0); info.setTicked (e.isPlaying()); break;
        case Cmd::record:          info.setInfo ("Record", "", "Transport", 0); info.addDefaultKeypress ('r', 0); info.setTicked (e.isRecording()); break;
        case Cmd::goToStart:       info.setInfo ("Go to Start", "", "Transport", 0); info.addDefaultKeypress (K::homeKey, 0); break;
        case Cmd::toggleLoop:      info.setInfo ("Loop", "", "Transport", 0); info.addDefaultKeypress ('l', 0); info.setTicked (daw.project->loopEnabled.load()); break;
        case Cmd::toggleMetronome: info.setInfo ("Metronome", "", "Transport", 0); info.addDefaultKeypress ('m', 0); info.setTicked (e.metronomeOn.load()); break;
        case Cmd::togglePunch:     info.setInfo ("Punch In/Out (Loop Range)", "", "Transport", 0); info.addDefaultKeypress ('p', 0); info.setTicked (e.punchEnabled.load()); break;
        case Cmd::toggleOverdub:   info.setInfo ("MIDI Overdub (off = Replace)", "", "Transport", 0); info.setTicked (e.midiOverdub.load()); break;
        case Cmd::toggleRecQuantize: info.setInfo ("Quantize Recorded MIDI to Grid", "", "Transport", 0); info.setTicked (e.recordQuantize.load() > 0); break;
        case Cmd::toggleLatencyComp: info.setInfo ("Compensate Recording Latency", "", "Transport", 0); info.setTicked (e.latencyCompensation.load()); break;

        case Cmd::zoomIn:          info.setInfo ("Zoom In", "", "View", 0); info.addDefaultKeypress ('=', cmd); break;
        case Cmd::zoomOut:         info.setInfo ("Zoom Out", "", "View", 0); info.addDefaultKeypress ('-', cmd); break;
        case Cmd::zoomTaller:      info.setInfo ("Taller Tracks", "", "View", 0); info.addDefaultKeypress ('=', cmd | alt); break;
        case Cmd::zoomShorter:     info.setInfo ("Shorter Tracks", "", "View", 0); info.addDefaultKeypress ('-', cmd | alt); break;
        case Cmd::showMixer:       info.setInfo ("Mixer", "", "View", 0); info.addDefaultKeypress ('1', cmd); info.setTicked (tabs.getCurrentTabIndex() == 0); break;
        case Cmd::showEditor:      info.setInfo ("Piano Roll", "", "View", 0); info.addDefaultKeypress ('2', cmd); info.setTicked (tabs.getCurrentTabIndex() == 1); break;
        case Cmd::showDevices:     info.setInfo ("Devices", "", "View", 0); info.addDefaultKeypress ('3', cmd); info.setTicked (tabs.getCurrentTabIndex() == 2); break;
        case Cmd::showBrowser:     info.setInfo ("Browser", "", "View", 0); info.addDefaultKeypress ('4', cmd); info.setTicked (tabs.getCurrentTabIndex() == 3); break;
        case Cmd::showScript:      info.setInfo ("Script Console", "", "View", 0); info.addDefaultKeypress ('5', cmd); info.setTicked (tabs.getCurrentTabIndex() == 4); break;
        case Cmd::floatMixer:      info.setInfo ("Open Mixer in a Window", "", "View", 0); break;
        case Cmd::floatEditor:     info.setInfo ("Open Piano Roll in a Window", "", "View", 0); break;
        case Cmd::toggleFollow:    info.setInfo ("Follow Playhead", "", "View", 0); info.addDefaultKeypress ('f', 0); info.setTicked (daw.followPlayhead); break;

        case Cmd::audioSettings:   info.setInfo ("Audio / MIDI Settings...", "", "Options", 0); info.addDefaultKeypress (',', cmd); break;
        case Cmd::pluginManager:   info.setInfo ("Plugin Manager...", "", "Options", 0); info.addDefaultKeypress ('p', cmd); break;
        case Cmd::keyMappings:     info.setInfo ("Keyboard Shortcuts...", "", "Options", 0); break;
        case Cmd::midiLearn:       info.setInfo ("MIDI Learn (map next CC to the last touched control)", "", "Options", 0); info.addDefaultKeypress ('l', cmd | shift); info.setTicked (daw.midiLearnActive); break;
        case Cmd::clearMappings:   info.setInfo ("Clear MIDI Mappings", "", "Options", 0); info.setActive (! daw.project->midiMappings.empty()); break;
        case Cmd::syncClock:       info.setInfo ("Sync to External MIDI Clock", "", "Options", 0); info.setTicked (e.syncToMidiClock.load()); break;
        case Cmd::rescanMidi:      info.setInfo ("Rescan MIDI Devices", "", "Options", 0); break;
        default: break;
    }
}

bool MainComponent::perform (const InvocationInfo& info)
{
    auto& p = *daw.project;
    auto& e = *daw.engine;

    switch (info.commandID)
    {
        case Cmd::newProject:    confirmDiscard ([this] { newProject(); }); break;
        case Cmd::openProject:   confirmDiscard ([this] { openProject(); }); break;
        case Cmd::saveProject:   saveProject(); break;
        case Cmd::saveProjectAs: saveProjectAs(); break;
        case Cmd::saveTemplate:  saveAsTemplate(); break;
        case Cmd::collectFiles:  collectAndSave(); break;
        case Cmd::relinkFiles:   relinkMissing (false); break;
        case Cmd::exportMix:     showExportDialog(); break;
        case Cmd::exportMidi:    exportMidi(); break;
        case Cmd::importFile:    importFiles(); break;
        case Cmd::loadDemo:      confirmDiscard ([this] { createDemoSong(); }); break;

        case Cmd::undo:    daw.undo(); break;
        case Cmd::redo:    daw.redo(); break;
        case Cmd::history: showHistory(); break;
        case Cmd::cut:     daw.copySelection(); daw.deleteSelection(); break;

        case Cmd::deleteSelection:
            if (tabs.getCurrentTabIndex() == 1 && pianoRoll->grid.hasSelection()) pianoRoll->grid.deleteSelected();
            else daw.deleteSelection();
            break;

        case Cmd::duplicateClip: daw.duplicateSelection(); break;
        case Cmd::splitClip:
        {
            daw.snapshot ("Split");
            std::vector<juce::uint32> ids;
            for (auto* c : daw.getSelectedClips()) ids.push_back (c->id);
            for (auto id : ids) p.splitClip (id, e.getPosition());
            break;
        }
        case Cmd::copyClip:  daw.copySelection(); break;
        case Cmd::pasteClip: daw.pasteAt (daw.snapFloor (e.getPosition())); break;
        case Cmd::selectAll:
            if (tabs.getCurrentTabIndex() == 1 && pianoRoll->getClip() != nullptr) pianoRoll->grid.selectAll();
            else
            {
                std::set<juce::uint32> all;
                for (auto& t : p.tracks) for (auto& c : t->clips) all.insert (c->id);
                daw.setClipSelection (all);
            }
            break;
        case Cmd::quantizeClips:
        {
            daw.snapshot ("Quantize");
            const juce::ScopedLock sl (p.lock);
            for (auto* c : daw.getSelectedClips())
                if (c->type == Clip::Type::Midi)
                    MidiTools::quantize (c->notes, nullptr, daw.gridBeats > 0 ? daw.gridBeats : 0.25, 1.0f, false);
            p.changed();
            break;
        }
        case Cmd::insertTime: daw.snapshot ("Insert Time"); p.insertTime (p.loopStart.load(), p.loopEnd.load() - p.loopStart.load()); break;
        case Cmd::deleteTime: daw.snapshot ("Delete Time"); p.deleteTime (p.loopStart.load(), p.loopEnd.load()); break;
        case Cmd::addMarker:  daw.snapshot ("Add Marker"); p.addMarker (e.getPosition(), "Marker " + juce::String ((int) p.markers.size() + 1)); break;
        case Cmd::nextMarker: jumpToMarker (true); break;
        case Cmd::prevMarker: jumpToMarker (false); break;

        case Cmd::addMidiTrack:  daw.snapshot ("Add Track"); daw.selectTrack (p.addTrack (Track::Type::Midi)->id); break;
        case Cmd::addAudioTrack: daw.snapshot ("Add Track"); daw.selectTrack (p.addTrack (Track::Type::Audio)->id); break;
        case Cmd::addBusTrack:   daw.snapshot ("Add Bus"); daw.selectTrack (p.addTrack (Track::Type::Bus)->id); break;
        case Cmd::deleteTrack:
            if (auto* t = daw.getSelectedTrack())
            {
                daw.snapshot ("Delete Track");
                p.deleteTrack (t->id);
                daw.selectTrack (p.tracks.empty() ? 0 : p.tracks.back()->id);
            }
            break;
        case Cmd::freezeTrack: if (auto* t = daw.getSelectedTrack()) freezeTrack (t->id, false); break;
        case Cmd::bounceTrack: if (auto* t = daw.getSelectedTrack()) freezeTrack (t->id, true); break;
        case Cmd::toggleAutomation:
            if (auto* t = daw.getSelectedTrack()) { t->showAutomation = ! t->showAutomation; arrangement.relayout(); }
            break;

        case Cmd::playStop:        e.togglePlay(); break;
        case Cmd::record:          e.toggleRecord(); break;
        case Cmd::goToStart:       e.setPosition (0.0); break;
        case Cmd::toggleLoop:      p.loopEnabled = ! p.loopEnabled.load(); p.changed(); break;
        case Cmd::toggleMetronome: e.metronomeOn = ! e.metronomeOn.load(); break;
        case Cmd::togglePunch:     e.punchEnabled = ! e.punchEnabled.load(); if (e.punchEnabled.load()) p.loopEnabled = true; p.changed(); break;
        case Cmd::toggleOverdub:   e.midiOverdub = ! e.midiOverdub.load(); break;
        case Cmd::toggleRecQuantize: e.recordQuantize = e.recordQuantize.load() > 0 ? 0.0 : (daw.gridBeats > 0 ? daw.gridBeats : 0.25); break;
        case Cmd::toggleLatencyComp: e.latencyCompensation = ! e.latencyCompensation.load(); break;

        case Cmd::zoomIn:      arrangement.zoom (1.25, 0.0f); break;
        case Cmd::zoomOut:     arrangement.zoom (0.8, 0.0f); break;
        case Cmd::zoomTaller:  arrangement.zoomVertical (1.2); break;
        case Cmd::zoomShorter: arrangement.zoomVertical (1.0 / 1.2); break;
        case Cmd::showMixer:   tabs.setCurrentTabIndex (0); break;
        case Cmd::showEditor:  tabs.setCurrentTabIndex (1); break;
        case Cmd::showDevices: tabs.setCurrentTabIndex (2); break;
        case Cmd::showBrowser: tabs.setCurrentTabIndex (3); break;
        case Cmd::showScript:  tabs.setCurrentTabIndex (4); break;
        case Cmd::floatMixer:  floatWindow ("Mixer", new MixerView (daw)); break;
        case Cmd::floatEditor: floatWindow ("Piano Roll", new PianoRoll (daw)); break;
        case Cmd::toggleFollow:
            daw.followPlayhead = ! daw.followPlayhead;
            if (auto* s = daw.properties.getUserSettings()) s->setValue ("followPlayhead", daw.followPlayhead);
            break;

        case Cmd::audioSettings: showAudioSettings(); break;
        case Cmd::pluginManager: daw.plugins->showScanner(); break;
        case Cmd::keyMappings:   showKeyMappings(); break;
        case Cmd::midiLearn:
            daw.midiLearnActive = ! daw.midiLearnActive;
            if (daw.midiLearnActive)
                transport.setStatus (daw.lastTouchedParam.isEmpty() ? "MIDI Learn: first move a control in JuceDAW, then the knob on your controller"
                                                                     : "MIDI Learn: move a knob on your controller...");
            break;
        case Cmd::clearMappings: daw.snapshot ("Clear MIDI Mappings"); { const juce::ScopedLock sl (p.lock); p.midiMappings.clear(); } break;
        case Cmd::syncClock:     e.syncToMidiClock = ! e.syncToMidiClock.load(); break;
        case Cmd::rescanMidi:    e.refreshMidiInputs(); e.updateMidiOutputs(); transport.setStatus ("MIDI devices rescanned"); break;
        default: return false;
    }
    commandManager.commandStatusChanged();
    return true;
}

juce::StringArray MainComponent::getMenuBarNames()
{
    return { "File", "Edit", "Track", "Transport", "View", "Options" };
}

juce::File MainComponent::templatesFolder() const
{
    auto f = juce::File::getSpecialLocation (juce::File::userApplicationDataDirectory).getChildFile ("JuceDAW").getChildFile ("Templates");
    f.createDirectory();
    return f;
}

juce::PopupMenu MainComponent::getMenuForIndex (int index, const juce::String&)
{
    juce::PopupMenu m;
    auto add = [&] (juce::CommandID id) { m.addCommandItem (&commandManager, id); };

    switch (index)
    {
        case 0:
        {
            add (Cmd::newProject);
            juce::PopupMenu templates;
            templateFiles = templatesFolder().findChildFiles (juce::File::findFiles, false, "*.jdaw");
            templateFiles.sort();
            for (int i = 0; i < templateFiles.size(); ++i) templates.addItem (Cmd::templateBase + i, templateFiles[i].getFileNameWithoutExtension());
            if (templateFiles.isEmpty()) templates.addItem (-1, "(no templates yet - use Save as Template)", false);
            m.addSubMenu ("New from Template", templates);
            add (Cmd::openProject);
            juce::PopupMenu recent;
            recentFiles.createPopupMenuItems (recent, Cmd::recentBase, true, true);
            m.addSubMenu ("Open Recent", recent, recentFiles.getNumFiles() > 0);
            add (Cmd::saveProject); add (Cmd::saveProjectAs); add (Cmd::saveTemplate);
            m.addSeparator(); add (Cmd::collectFiles); add (Cmd::relinkFiles);
            m.addSeparator(); add (Cmd::importFile); add (Cmd::exportMix); add (Cmd::exportMidi);
            m.addSeparator(); m.addItem (Cmd::collabItem, collab->isActive() ? "Collaboration (connected)..." : "Collaborate on the Network...");
            m.addSeparator(); add (Cmd::loadDemo);
            m.addSeparator(); m.addCommandItem (&commandManager, juce::StandardApplicationCommandIDs::quit);
            break;
        }
        case 1:
            add (Cmd::undo); add (Cmd::redo); add (Cmd::history); m.addSeparator();
            add (Cmd::cut); add (Cmd::copyClip); add (Cmd::pasteClip); add (Cmd::duplicateClip); add (Cmd::splitClip); add (Cmd::deleteSelection);
            add (Cmd::selectAll); add (Cmd::quantizeClips);
            m.addSeparator(); add (Cmd::insertTime); add (Cmd::deleteTime);
            m.addSeparator(); add (Cmd::addMarker); add (Cmd::prevMarker); add (Cmd::nextMarker);
            break;
        case 2:
            add (Cmd::addMidiTrack); add (Cmd::addAudioTrack); add (Cmd::addBusTrack); m.addSeparator();
            add (Cmd::toggleAutomation); add (Cmd::freezeTrack); add (Cmd::bounceTrack); m.addSeparator(); add (Cmd::deleteTrack);
            break;
        case 3:
            add (Cmd::playStop); add (Cmd::record); add (Cmd::goToStart); m.addSeparator();
            add (Cmd::toggleLoop); add (Cmd::toggleMetronome); add (Cmd::togglePunch); m.addSeparator();
            add (Cmd::toggleOverdub); add (Cmd::toggleRecQuantize); add (Cmd::toggleLatencyComp);
            break;
        case 4:
        {
            add (Cmd::zoomIn); add (Cmd::zoomOut); add (Cmd::zoomTaller); add (Cmd::zoomShorter); add (Cmd::toggleFollow); m.addSeparator();
            add (Cmd::showMixer); add (Cmd::showEditor); add (Cmd::showDevices); add (Cmd::showBrowser); add (Cmd::showScript);
            m.addSeparator(); add (Cmd::floatMixer); add (Cmd::floatEditor);
            m.addSeparator();
            juce::PopupMenu themes, scales;
            for (int i = 0; i < Theme::names().size(); ++i) themes.addItem (Cmd::themeBase + i, Theme::names()[i], true, daw.themeIndex == i);
            m.addSubMenu ("Theme", themes);
            const float current = juce::Desktop::getInstance().getGlobalScaleFactor();
            static const int pct[] = { 75, 90, 100, 125, 150, 175, 200 };
            for (int i = 0; i < (int) std::size (pct); ++i)
                scales.addItem (Cmd::scaleBase + i, juce::String (pct[i]) + "%", true, std::abs (current * 100.0f - (float) pct[i]) < 1.0f);
            m.addSubMenu ("Interface Scale", scales);
            break;
        }
        case 5:
        {
            add (Cmd::audioSettings); add (Cmd::pluginManager); add (Cmd::keyMappings); m.addSeparator();
            add (Cmd::midiLearn); add (Cmd::clearMappings); m.addSeparator();
            add (Cmd::syncClock);
            juce::PopupMenu clock;
            clockOutputIds.clear();
            clock.addItem (Cmd::clockBase, "None", true, daw.engine->getClockOutput().isEmpty());
            for (auto& d : juce::MidiOutput::getAvailableDevices())
            {
                clockOutputIds.add (d.identifier);
                clock.addItem (Cmd::clockBase + clockOutputIds.size(), d.name, true, daw.engine->getClockOutput() == d.identifier);
            }
            m.addSubMenu ("Send MIDI Clock To", clock);
            juce::PopupMenu surf, surfIn, surfOut;
            const auto proto = surface->getProtocol();
            surf.addItem (Cmd::surfaceBase + 0, "None", true, proto == ControlSurface::None);
            surf.addItem (Cmd::surfaceBase + 1, "Mackie Control (MCU)", true, proto == ControlSurface::Mackie);
            surf.addItem (Cmd::surfaceBase + 2, "HUI", true, proto == ControlSurface::Hui);
            surf.addSeparator();
            surfaceInputIds.clear();
            surfaceOutputIds.clear();
            for (auto& d : juce::MidiInput::getAvailableDevices())
            {
                surfaceInputIds.add (d.identifier);
                surfIn.addItem (Cmd::surfaceBase + 10 + surfaceInputIds.size() - 1, d.name, true, surface->getInputId() == d.identifier);
            }
            for (auto& d : juce::MidiOutput::getAvailableDevices())
            {
                surfaceOutputIds.add (d.identifier);
                surfOut.addItem (Cmd::surfaceBase + 200 + surfaceOutputIds.size() - 1, d.name, true, surface->getOutputId() == d.identifier);
            }
            if (surfaceInputIds.isEmpty()) surfIn.addItem (-1, "(no MIDI inputs)", false);
            if (surfaceOutputIds.isEmpty()) surfOut.addItem (-1, "(no MIDI outputs)", false);
            surf.addSubMenu ("Surface MIDI Input", surfIn);
            surf.addSubMenu ("Surface MIDI Output", surfOut);
            m.addSubMenu ("Control Surface", surf);
            add (Cmd::rescanMidi);
            break;
        }
        default: break;
    }
    return m;
}

void MainComponent::menuItemSelected (int id, int)
{
    if (id >= Cmd::recentBase && id < Cmd::recentBase + 100)
    {
        const auto f = recentFiles.getFile (id - Cmd::recentBase);
        confirmDiscard ([this, f] { openFile (f); });
    }
    else if (id >= Cmd::templateBase && id < Cmd::templateBase + 1000 && id - Cmd::templateBase < templateFiles.size())
    {
        const auto f = templateFiles[id - Cmd::templateBase];
        confirmDiscard ([this, f] { newFromTemplate (f); });
    }
    else if (id >= Cmd::themeBase && id < Cmd::themeBase + 10)
    {
        daw.applyTheme (id - Cmd::themeBase);
        if (onThemeChanged) onThemeChanged();
        for (int i = 0; i < tabs.getNumTabs(); ++i) tabs.setTabBackgroundColour (i, Theme::panel);
        sendLookAndFeelChange();
        repaint();
        daw.project->changed();
    }
    else if (id >= Cmd::scaleBase && id < Cmd::scaleBase + 10)
    {
        static const int pct[] = { 75, 90, 100, 125, 150, 175, 200 };
        const float scale = (float) pct[juce::jlimit (0, 6, id - Cmd::scaleBase)] / 100.0f;
        juce::Desktop::getInstance().setGlobalScaleFactor (scale);
        if (auto* s = daw.properties.getUserSettings()) s->setValue ("uiScale", (double) scale);
    }
    else if (id >= Cmd::clockBase && id < Cmd::clockBase + 100)
    {
        const int i = id - Cmd::clockBase;
        daw.engine->setClockOutput (i == 0 ? juce::String() : clockOutputIds[i - 1]);
    }
    else if (id == Cmd::collabItem)
    {
        Dialogs::showWindow ("Collaboration", new CollabPanel (daw, *collab), Theme::panel);
    }
    else if (id >= Cmd::surfaceBase && id < Cmd::surfaceBase + 400)
    {
        const int i = id - Cmd::surfaceBase;
        auto proto = surface->getProtocol();
        auto in = surface->getInputId(), out = surface->getOutputId();
        if (i < 3) proto = (ControlSurface::Protocol) i;
        else if (i >= 10 && i < 200) in = surfaceInputIds[i - 10];
        else if (i >= 200) out = surfaceOutputIds[i - 200];
        if (proto != ControlSurface::None && in.isEmpty() && out.isEmpty())
        {
            // pick the first device whose name looks like a surface, so one click is enough
            for (auto& d : juce::MidiInput::getAvailableDevices())
                if (d.name.containsIgnoreCase ("mackie") || d.name.containsIgnoreCase ("x-touch") || d.name.containsIgnoreCase ("mcu")
                    || d.name.containsIgnoreCase ("hui") || d.name.containsIgnoreCase ("faderport")) { in = d.identifier; break; }
            for (auto& d : juce::MidiOutput::getAvailableDevices())
                if (d.name.containsIgnoreCase ("mackie") || d.name.containsIgnoreCase ("x-touch") || d.name.containsIgnoreCase ("mcu")
                    || d.name.containsIgnoreCase ("hui") || d.name.containsIgnoreCase ("faderport")) { out = d.identifier; break; }
        }
        juce::String error;
        if (! surface->configure (proto, in, out, error)) Dialogs::warn ("Control Surface", error);
        surface->saveSettings();
        transport.setStatus (proto == ControlSurface::None ? "Control surface off"
                             : juce::String (proto == ControlSurface::Mackie ? "Mackie Control" : "HUI") + (in.isEmpty() || out.isEmpty() ? ": choose the surface's MIDI input and output" : " connected"));
    }
}

//==============================================================================
// File handling
//==============================================================================
void MainComponent::confirmDiscard (std::function<void()> then)
{
    if (! daw.dirty)
    {
        then();
        return;
    }

    auto options = juce::MessageBoxOptions::makeOptionsYesNoCancel (juce::MessageBoxIconType::QuestionIcon,
                                                                    "Unsaved changes",
                                                                    "Do you want to save the changes to this project?",
                                                                    "Save", "Don't Save", "Cancel", this);
    juce::AlertWindow::showAsync (options, [this, then] (int result)
    {
        if (result == 1)      saveProject (then);
        else if (result == 2) then();
    });
}

void MainComponent::newProject()
{
    pluginWindows.clear();
    daw.project->clear();
    daw.selectClip (0);
    daw.selectTrack (daw.project->addTrack (Track::Type::Midi)->id);
    daw.engine->setPosition (0.0);
    daw.clearHistory();
}

void MainComponent::newFromTemplate (const juce::File& f)
{
    openFile (f);
    daw.project->file = juce::File();
    recentFiles.removeFile (f);
    daw.dirty = false;
}

void MainComponent::addRecentFile (const juce::File& f)
{
    recentFiles.addFile (f);
    if (auto* s = daw.properties.getUserSettings())
        s->setValue ("recentFiles", recentFiles.toString());
}

void MainComponent::openFile (const juce::File& f)
{
    juce::String error;
    pluginWindows.clear();
    daw.engine->stop();
    if (! daw.project->loadFrom (f, error))
    {
        Dialogs::warn ("Open Project", error);
        return;
    }
    daw.selectClip (0);
    daw.selectTrack (daw.project->tracks.empty() ? 0 : daw.project->tracks.front()->id);
    daw.engine->setPosition (0.0);
    daw.engine->updateMidiOutputs();
    daw.clearHistory();
    if (! f.isAChildOf (templatesFolder())) addRecentFile (f);
    relinkMissing (true);
}

void MainComponent::checkForCrashRecovery()
{
    auto autosave = daw.getAutosaveFile();
    if (! autosave.existsAsFile())
        return;
    auto options = juce::MessageBoxOptions::makeOptionsYesNo (juce::MessageBoxIconType::QuestionIcon, "Recover Project",
                                                              "JuceDAW did not shut down cleanly last time.\nRecover the automatically saved project?",
                                                              "Recover", "Discard", this);
    juce::AlertWindow::showAsync (options, [this, autosave] (int result)
    {
        if (result == 1)
        {
            auto xml = juce::XmlDocument::parse (autosave);
            juce::String error;
            if (xml != nullptr && daw.project->loadFrom (autosave, error))
            {
                daw.project->file = juce::File (xml->getStringAttribute ("autosaveOf"));
                daw.selectTrack (daw.project->tracks.empty() ? 0 : daw.project->tracks.front()->id);
                daw.clearHistory();
                daw.dirty = true;
                transport.setStatus ("Recovered the autosaved project - remember to save it");
            }
        }
        autosave.deleteFile();
    });
}

void MainComponent::openProject()
{
    chooser = std::make_unique<juce::FileChooser> ("Open Project", juce::File::getSpecialLocation (juce::File::userDocumentsDirectory), "*.jdaw");
    chooser->launchAsync (juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles, [this] (const juce::FileChooser& fc)
    {
        if (fc.getResult() != juce::File())
            openFile (fc.getResult());
    });
}

void MainComponent::saveProject (std::function<void()> onSaved)
{
    if (! daw.project->file.existsAsFile())
    {
        saveProjectAs (onSaved);
        return;
    }
    if (daw.project->saveTo (daw.project->file))
    {
        daw.dirty = false;
        daw.getAutosaveFile().deleteFile();
        addRecentFile (daw.project->file);
        transport.setStatus ("Saved " + daw.project->file.getFileName());
        if (onSaved) onSaved();
    }
    else
    {
        Dialogs::warn ("Save", "Could not write " + daw.project->file.getFullPathName());
    }
}

void MainComponent::saveProjectAs (std::function<void()> onSaved)
{
    auto start = daw.project->file != juce::File() ? daw.project->file
                                                   : juce::File::getSpecialLocation (juce::File::userDocumentsDirectory).getChildFile ("Untitled.jdaw");
    chooser = std::make_unique<juce::FileChooser> ("Save Project As", start, "*.jdaw");
    chooser->launchAsync (juce::FileBrowserComponent::saveMode | juce::FileBrowserComponent::warnAboutOverwriting,
                          [this, onSaved] (const juce::FileChooser& fc)
    {
        auto f = fc.getResult();
        if (f == juce::File()) return;
        f = f.withFileExtension ("jdaw");
        if (daw.project->saveTo (f))
        {
            daw.dirty = false;
            addRecentFile (f);
            if (onSaved) onSaved();
        }
        else
        {
            Dialogs::warn ("Save", "Could not write " + f.getFullPathName());
        }
    });
}

void MainComponent::saveAsTemplate()
{
    Dialogs::askText ("Save as Template", "Template name:", "My Template", [this] (const juce::String& name)
    {
        if (name.isEmpty()) return;
        auto f = templatesFolder().getChildFile (juce::File::createLegalFileName (name) + ".jdaw");
        if (auto xml = daw.project->toXml(); xml != nullptr && xml->writeTo (f))
            transport.setStatus ("Template saved: " + name);
        else
            Dialogs::warn ("Template", "Could not write " + f.getFullPathName());
    });
}

void MainComponent::collectAndSave()
{
    auto doCollect = [this]
    {
        auto& p = *daw.project;
        auto folder = p.file.getParentDirectory().getChildFile (p.file.getFileNameWithoutExtension() + " Audio");
        daw.snapshot ("Collect Files");
        juce::String error;
        p.collectFiles (folder, error);
        saveProject();
        if (error.isNotEmpty()) Dialogs::warn ("Collect Files", error);
        else transport.setStatus ("All files collected into " + folder.getFileName());
    };
    if (! daw.project->file.existsAsFile())
        saveProjectAs (doCollect);
    else
        doCollect();
}

void MainComponent::relinkMissing (bool onlyIfMissing)
{
    auto missing = daw.project->getMissingFiles();
    if (missing.isEmpty())
    {
        if (! onlyIfMissing) Dialogs::info ("Relink Files", "No files are missing.");
        return;
    }
    auto ask = juce::MessageBoxOptions::makeOptionsOkCancel (juce::MessageBoxIconType::WarningIcon, "Missing Files",
                                                             juce::String (missing.size()) + " audio file(s) could not be found, e.g.\n" + missing[0]
                                                               + "\n\nChoose a folder to search for them?", "Search...", "Ignore", this);
    juce::AlertWindow::showAsync (ask, [this] (int r)
    {
        if (r != 1) return;
        chooser = std::make_unique<juce::FileChooser> ("Folder containing the missing files", juce::File::getSpecialLocation (juce::File::userMusicDirectory));
        chooser->launchAsync (juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectDirectories, [this] (const juce::FileChooser& fc)
        {
            if (! fc.getResult().isDirectory()) return;
            daw.snapshot ("Relink Files");
            const int n = daw.project->relinkMissingFiles (fc.getResult());
            const auto still = daw.project->getMissingFiles().size();
            Dialogs::info ("Relink Files", "Relinked " + juce::String (n) + " file(s)." + (still > 0 ? "\n" + juce::String (still) + " still missing." : juce::String()));
        });
    });
}

//==============================================================================
// Offline renders (export, stems, freeze, bounce)
//==============================================================================
namespace
{
    class RenderJob final : public juce::ThreadWithProgressWindow
    {
    public:
        RenderJob (Daw& d, std::vector<AudioEngine::ExportOptions> j, const juce::String& title, std::function<void (bool, const juce::String&)> cb)
            : juce::ThreadWithProgressWindow (title, true, true), daw (d), jobs (std::move (j)), done (std::move (cb)) {}

        void run() override
        {
            for (size_t i = 0; i < jobs.size() && ok; ++i)
            {
                if (jobs.size() > 1) setStatusMessage (jobs[i].file.getFileName());
                ok = daw.engine->exportAudio (jobs[i], [this, i] (double p)
                {
                    setProgress (((double) i + p) / (double) jobs.size());
                    return ! threadShouldExit();
                }, error);
            }
        }

        void threadComplete (bool) override
        {
            if (done) done (ok, error);
            delete this;
        }

    private:
        Daw& daw;
        std::vector<AudioEngine::ExportOptions> jobs;
        std::function<void (bool, const juce::String&)> done;
        bool ok = true;
        juce::String error;
    };
}

void MainComponent::runRenderJobs (std::vector<AudioEngine::ExportOptions> jobs, const juce::String& title, std::function<void (bool, const juce::String&)> done)
{
    daw.engine->stop();
    (new RenderJob (daw, std::move (jobs), title, std::move (done)))->launchThread();
}

void MainComponent::showExportDialog()
{
    daw.engine->stop();
    auto* dlg = new ExportDialog (daw, [this] (std::vector<AudioEngine::ExportOptions> jobs)
    {
        const auto first = jobs.empty() ? juce::File() : jobs.front().file;
        const auto count = jobs.size();
        runRenderJobs (std::move (jobs), count > 1 ? "Exporting stems..." : "Exporting...", [first, count] (bool ok, const juce::String& error)
        {
            if (ok) Dialogs::info ("Export", count > 1 ? "Exported " + juce::String ((int) count) + " stems to:\n" + first.getParentDirectory().getFullPathName()
                                                       : "Exported to:\n" + first.getFullPathName());
            else Dialogs::warn ("Export", error);
        });
    });
    Dialogs::showWindow ("Export Audio", dlg, Theme::panel);
}

void MainComponent::exportMidi()
{
    auto name = daw.project->file != juce::File() ? daw.project->file.getFileNameWithoutExtension() : juce::String ("Song");
    chooser = std::make_unique<juce::FileChooser> ("Export MIDI File", juce::File::getSpecialLocation (juce::File::userMusicDirectory).getChildFile (name + ".mid"), "*.mid");
    chooser->launchAsync (juce::FileBrowserComponent::saveMode | juce::FileBrowserComponent::warnAboutOverwriting, [this] (const juce::FileChooser& fc)
    {
        if (fc.getResult() == juce::File()) return;
        auto f = fc.getResult().withFileExtension ("mid");
        if (MidiTools::exportProject (*daw.project, f)) transport.setStatus ("MIDI exported: " + f.getFileName());
        else Dialogs::warn ("Export MIDI", "Could not write " + f.getFullPathName());
    });
}

void MainComponent::freezeTrack (juce::uint32 trackId, bool bounce)
{
    auto* t = daw.project->findTrack (trackId);
    if (t == nullptr || t->isBus()) return;

    if (! bounce && t->frozen)
    {
        daw.snapshot ("Unfreeze");
        {
            const juce::ScopedLock sl (daw.project->lock);
            t->frozen = false;
            t->freezeAsset.reset();
        }
        daw.project->rebuildGraph();
        daw.project->changed();
        return;
    }

    auto folder = daw.project->file != juce::File()
                    ? daw.project->file.getParentDirectory().getChildFile (daw.project->file.getFileNameWithoutExtension() + " Audio")
                    : juce::File::getSpecialLocation (juce::File::userMusicDirectory).getChildFile ("JuceDAW").getChildFile ("Renders");
    folder.createDirectory();

    AudioEngine::ExportOptions o;
    o.file = folder.getNonexistentChildFile (juce::File::createLegalFileName (t->name) + (bounce ? "_bounce" : "_freeze"), ".wav");
    o.sampleRate = daw.engine->getSampleRate() > 0 ? daw.engine->getSampleRate() : 44100.0;
    o.bitDepth = 32;
    o.startBeat = 0.0;
    o.endBeat = juce::jmax (1.0, daw.project->getEndBeat());
    o.tailSeconds = 3.0;
    o.captureTrack = trackId;
    o.dither = false;

    runRenderJobs ({ o }, bounce ? "Bouncing track..." : "Freezing track...", [this, trackId, bounce, file = o.file] (bool ok, const juce::String& error)
    {
        auto* tr = daw.project->findTrack (trackId);
        if (! ok || tr == nullptr) { Dialogs::warn (bounce ? "Bounce" : "Freeze", error); return; }
        juce::String err;
        auto asset = daw.assets.load (file, &err);
        if (asset == nullptr) { Dialogs::warn ("Freeze", err); return; }

        if (bounce)
        {
            daw.snapshot ("Bounce in Place");
            auto* nt = daw.project->addTrack (Track::Type::Audio, tr->name + " (bounced)");
            nt->volume = tr->volume.load();
            nt->pan = tr->pan.load();
            nt->output = tr->output.load();
            daw.project->moveTrack (nt->id, daw.project->indexOfTrack (trackId) + 1);
            if (auto* c = daw.project->addAudioClip (*nt, file, 0.0)) c->name = tr->name + " bounce";
            tr->mute = true;
            daw.selectTrack (nt->id);
            daw.project->rebuildGraph();
        }
        else
        {
            daw.snapshot ("Freeze");
            {
                const juce::ScopedLock sl (daw.project->lock);
                tr->frozen = true;
                tr->freezeFile = file;
                tr->freezeAsset = asset;
            }
            daw.project->rebuildGraph();
        }
        daw.project->changed();
        transport.setStatus (bounce ? "Track bounced to audio" : "Track frozen - its instrument and effects are now pre-rendered");
    });
}

bool MainComponent::renderTo (const juce::File& wav, juce::String& error)
{
    AudioEngine::ExportOptions o;
    o.file = wav;
    o.sampleRate = daw.engine->getSampleRate() > 0 ? daw.engine->getSampleRate() : 44100.0;
    o.endBeat = daw.project->getEndBeat();
    return daw.engine->exportAudio (o, {}, error);
}

void MainComponent::importFiles()
{
    chooser = std::make_unique<juce::FileChooser> ("Import Audio or MIDI", juce::File::getSpecialLocation (juce::File::userMusicDirectory),
                                                   "*.wav;*.aif;*.aiff;*.flac;*.ogg;*.mp3;*.mid;*.midi");
    chooser->launchAsync (juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles
                            | juce::FileBrowserComponent::canSelectMultipleItems, [this] (const juce::FileChooser& fc)
    {
        juce::StringArray paths;
        for (auto& f : fc.getResults()) paths.add (f.getFullPathName());
        if (! paths.isEmpty())
            arrangement.getLanes().importFiles (paths, daw.getSelectedTrack(), daw.snapFloor (daw.engine->getPosition()));
    });
}

void MainComponent::showAudioSettings()
{
    auto* selector = new juce::AudioDeviceSelectorComponent (daw.engine->deviceManager, 0, 8, 0, 2, true, false, true, false);
    selector->setSize (560, 480);
    Dialogs::showWindow ("Audio / MIDI Settings", selector, Theme::panel);
}

void MainComponent::showKeyMappings()
{
    auto* editor = new juce::KeyMappingEditorComponent (*commandManager.getKeyMappings(), true);
    editor->setSize (520, 600);
    Dialogs::showWindow ("Keyboard Shortcuts", editor, Theme::panel);
}

void MainComponent::showHistory()
{
    Dialogs::showWindow ("Undo History", new HistoryPanel (daw), Theme::panel);
}

void MainComponent::floatWindow (const juce::String& title, juce::Component* content)
{
    struct FloatingWindow final : public juce::DocumentWindow
    {
        FloatingWindow (const juce::String& t, juce::OwnedArray<juce::DocumentWindow>& o)
            : juce::DocumentWindow (t, Theme::background, juce::DocumentWindow::allButtons), owner (o) {}
        void closeButtonPressed() override
        {
            juce::MessageManager::callAsync ([&o = owner, safe = juce::Component::SafePointer<juce::DocumentWindow> (this)]
            {
                if (safe != nullptr) o.removeObject (safe.getComponent());
            });
        }
        juce::OwnedArray<juce::DocumentWindow>& owner;
    };
    auto* w = floatingWindows.add (new FloatingWindow (title, floatingWindows));
    w->setUsingNativeTitleBar (true);
    content->setSize (1000, 420);
    w->setContentOwned (content, true);
    w->setResizable (true, true);
    w->centreWithSize (w->getWidth(), w->getHeight());
    w->setVisible (true);
}

void MainComponent::jumpToMarker (bool next)
{
    const double pos = daw.engine->getPosition();
    auto& ms = daw.project->markers;
    double target = next ? -1.0 : 0.0;
    for (auto& m : ms)
    {
        if (next && m.beat > pos + 1.0e-6) { target = m.beat; break; }
        if (! next && m.beat < pos - 1.0e-3) target = m.beat;
    }
    if (target >= 0) daw.engine->setPosition (target);
}

//==============================================================================
// Plugin editor windows
//==============================================================================
void MainComponent::openPluginEditor (juce::AudioPluginInstance& p, const juce::String& title)
{
    for (auto* w : pluginWindows)
        if (&w->plugin == &p)
        {
            w->setVisible (true);
            w->toFront (true);
            return;
        }

    auto* w = pluginWindows.add (new PluginWindow (p, title));
    w->onClose = [this, safe = juce::Component::SafePointer<PluginWindow> (w)]
    {
        juce::MessageManager::callAsync ([this, safe]
        {
            if (safe != nullptr)
                pluginWindows.removeObject (safe.getComponent());
        });
    };
}

void MainComponent::closePluginEditor (juce::AudioPluginInstance* p)
{
    for (int i = pluginWindows.size(); --i >= 0;)
        if (&pluginWindows[i]->plugin == p)
            pluginWindows.remove (i);
}

//==============================================================================
// Demo song - so there's something to hear on first launch
//==============================================================================
void MainComponent::createDemoSong()
{
    pluginWindows.clear();
    auto& p = *daw.project;
    p.clear();
    p.bpm = 112.0;
    p.loopStart = 0.0;
    p.loopEnd = 32.0;

    struct Chord { int notes[3]; int bass; };
    const Chord prog[] = { { { 57, 60, 64 }, 45 },   // Am
                           { { 53, 57, 60 }, 41 },   // F
                           { { 55, 60, 64 }, 48 },   // C
                           { { 55, 59, 62 }, 43 } }; // G

    auto fillClip = [&p] (Clip* c, std::vector<Note> notes)
    {
        const juce::ScopedLock sl (p.lock);
        c->notes = std::move (notes);
    };

    // Reverb return bus
    auto* verb = p.addTrack (Track::Type::Bus, "Reverb");
    verb->fxParams.reverbOn = true;
    verb->fxParams.reverbMix = 1.0f;
    verb->fxParams.roomSize = 0.75f;
    verb->volume = 0.7f;

    // Chords
    auto* chords = p.addTrack (Track::Type::Midi, "Chords");
    chords->synthParams.waveform = SynthParams::Saw;
    chords->synthParams.attack = 0.04f;
    chords->synthParams.release = 0.8f;
    chords->synthParams.cutoff = 1800.0f;
    chords->synthParams.level = 0.32f;
    chords->synthParams.unison = 3;
    chords->synthParams.spread = 14.0f;
    chords->volume = 0.7f;
    chords->pan = -0.15f;
    {
        std::vector<Note> n;
        for (int bar = 0; bar < 8; ++bar)
            for (int k : prog[bar % 4].notes)
                n.push_back ({ k, bar * 4.0, 3.8, 0.7f });
        fillClip (p.addMidiClip (*chords, 0.0, 32.0), n);
    }
    // filter sweep automation on the chords
    {
        auto& lane = p.getOrCreateLane (*chords, "synth.cutoff");
        auto& def = builtinParams()[(size_t) findBuiltinParam ("synth.cutoff")];
        lane.addPoint (0.0, def.toNormalised (700.0f), 0.4f);
        lane.addPoint (16.0, def.toNormalised (4000.0f));
        lane.addPoint (32.0, def.toNormalised (1500.0f));
        chords->shownLane = "synth.cutoff";
        chords->showAutomation = true;
    }

    // Bass
    auto* bass = p.addTrack (Track::Type::Midi, "Bass");
    bass->synthParams.waveform = SynthParams::Square;
    bass->synthParams.cutoff = 700.0f;
    bass->synthParams.resonance = 1.6f;
    bass->synthParams.decay = 0.18f;
    bass->synthParams.sustain = 0.4f;
    bass->synthParams.release = 0.08f;
    bass->synthParams.detune = 0.0f;
    bass->synthParams.level = 0.6f;
    bass->synthParams.fenvAmount = 1.5f;
    bass->synthParams.fenvDecay = 0.15f;
    bass->volume = 0.8f;
    {
        std::vector<Note> n;
        for (int bar = 0; bar < 8; ++bar)
            for (int e = 0; e < 8; ++e)
                n.push_back ({ prog[bar % 4].bass + (e == 3 || e == 7 ? 12 : 0), bar * 4.0 + e * 0.5, 0.42, e % 2 == 0 ? 0.95f : 0.65f });
        fillClip (p.addMidiClip (*bass, 0.0, 32.0), n);
    }

    // Drums (built-in drum machine)
    auto* drums = p.addTrack (Track::Type::Midi, "Drums");
    drums->instrument = (int) Track::Instrument::Drums;
    drums->volume = 0.42f;
    {
        std::vector<Note> n;
        for (int bar = 4; bar < 8; ++bar)
            for (int s = 0; s < 16; ++s)
            {
                const double b = bar * 4.0 + s * 0.25;
                if (s % 8 == 0 || s == 10) n.push_back ({ 36, b, 0.25, 1.0f });
                if (s == 4 || s == 12)     n.push_back ({ 37, b, 0.25, 0.9f });
                if (s % 2 == 0)            n.push_back ({ 38, b, 0.25, s % 4 == 0 ? 0.7f : 0.45f });
            }
        auto* c = p.addMidiClip (*drums, 16.0, 16.0);
        for (auto& note : n) note.start -= 16.0;
        fillClip (c, n);
    }

    // Arp lead (enters at bar 5)
    auto* lead = p.addTrack (Track::Type::Midi, "Arp");
    lead->synthParams.waveform = SynthParams::Triangle;
    lead->synthParams.attack = 0.002f;
    lead->synthParams.decay = 0.15f;
    lead->synthParams.sustain = 0.3f;
    lead->synthParams.release = 0.2f;
    lead->synthParams.cutoff = 6000.0f;
    lead->synthParams.level = 0.4f;
    lead->fxParams.delayOn = true;
    lead->fxParams.delayMs = (float) (0.75 * 60000.0 / 112.0);   // dotted eighth
    lead->fxParams.delayMix = 0.35f;
    lead->volume = 0.55f;
    lead->pan = 0.2f;
    {
        std::vector<Note> n;
        const int pattern[] = { 0, 1, 2, 1, 0, 2, 1, 2 };
        for (int bar = 0; bar < 4; ++bar)
            for (int s = 0; s < 16; ++s)
                n.push_back ({ prog[bar % 4].notes[pattern[s % 8]] + 12 + (s >= 8 && s % 4 == 2 ? 12 : 0),
                               bar * 4.0 + s * 0.25, 0.2, s % 4 == 0 ? 0.9f : 0.6f });
        fillClip (p.addMidiClip (*lead, 16.0, 16.0), n);
    }

    p.addSend (*chords, verb->id);
    chords->findSend (verb->id)->level = 0.45f;
    p.addSend (*lead, verb->id);
    lead->findSend (verb->id)->level = 0.35f;
    p.moveTrack (verb->id, (int) p.tracks.size() - 1);

    p.addTrack (Track::Type::Audio, "Audio 1");
    p.addMarker (0.0, "Intro");
    p.addMarker (16.0, "Drop");

    daw.selectTrack (chords->id);
    daw.selectClip (chords->clips.front()->id);
    daw.engine->setPosition (0.0);
    daw.clearHistory();
    p.changed();
}
