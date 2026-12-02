#include "Panels.h"
#include "Dialogs.h"
#include <juce_javascript/juce_javascript.h>

//==============================================================================
// BrowserPanel
//==============================================================================
BrowserPanel::BrowserPanel (Daw& d) : daw (d)
{
    thread.startThread (juce::Thread::Priority::low);
    tree = std::make_unique<Tree> (list);
    tree->addListener (this);
    tree->setTitle ("File browser");
    tree->setColour (juce::FileTreeComponent::backgroundColourId, Theme::background);
    tree->setColour (juce::DirectoryContentsDisplayComponent::textColourId, Theme::text);
    tree->setOpaque (false);
    addAndMakeVisible (*tree);

    auto home = juce::File::getSpecialLocation (juce::File::userHomeDirectory);
    placeFiles = { juce::File::getSpecialLocation (juce::File::userMusicDirectory), home,
                   juce::File::getSpecialLocation (juce::File::userDesktopDirectory),
                   juce::File::getSpecialLocation (juce::File::userDocumentsDirectory) };
    places.addItemList ({ "Music", "Home", "Desktop", "Documents", "Choose Folder..." }, 1);
    places.setWantsKeyboardFocus (false);
    places.onChange = [this]
    {
        const int i = places.getSelectedItemIndex();
        if (i >= 0 && i < placeFiles.size()) { setRoot (placeFiles[i]); return; }
        chooser = std::make_unique<juce::FileChooser> ("Browse Folder", list.getDirectory());
        chooser->launchAsync (juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectDirectories, [this] (const juce::FileChooser& fc)
        {
            if (fc.getResult().isDirectory()) setRoot (fc.getResult());
        });
    };
    addAndMakeVisible (places);
    autoPreview.setToggleState (true, juce::dontSendNotification);
    autoPreview.setWantsKeyboardFocus (false);
    addAndMakeVisible (autoPreview);
    stopPreview.onClick = [this] { daw.engine->stopPreview(); };
    addAndMakeVisible (stopPreview);

    juce::String saved;
    if (auto* s = daw.properties.getUserSettings()) saved = s->getValue ("browserRoot");
    setRoot (saved.isNotEmpty() && juce::File (saved).isDirectory() ? juce::File (saved) : placeFiles[0].isDirectory() ? placeFiles[0] : home);
    places.setText (list.getDirectory().getFileName(), juce::dontSendNotification);
}

BrowserPanel::~BrowserPanel()
{
    daw.engine->stopPreview();
    tree->removeListener (this);
    tree.reset();
    thread.stopThread (1000);
}

void BrowserPanel::setRoot (const juce::File& f)
{
    list.setDirectory (f, true, true);
    if (auto* s = daw.properties.getUserSettings()) s->setValue ("browserRoot", f.getFullPathName());
    repaint();
}

void BrowserPanel::paint (juce::Graphics& g)
{
    g.fillAll (Theme::background);
    g.setColour (Theme::textDim);
    g.setFont (juce::FontOptions (11.0f));
    if (list.getNumFiles() == 0 && ! list.isStillLoading())
        g.drawText ("No audio, MIDI or project files in this folder - pick another location above.", tree->getBounds(), juce::Justification::centred);
    g.drawText ("Drag files onto a track.  Double-click a .jdaw project to open it.  " + list.getDirectory().getFullPathName(),
                getLocalBounds().removeFromBottom (18).reduced (6, 0), juce::Justification::centredLeft, true);
}

void BrowserPanel::resized()
{
    auto r = getLocalBounds().reduced (6);
    auto top = r.removeFromTop (24);
    places.setBounds (top.removeFromLeft (180));
    top.removeFromLeft (8);
    autoPreview.setBounds (top.removeFromLeft (150));
    stopPreview.setBounds (top.removeFromLeft (60));
    r.removeFromTop (4);
    r.removeFromBottom (18);
    tree->setBounds (r);
}

void BrowserPanel::selectionChanged()
{
    auto f = tree->getSelectedFile();
    tree->setDragAndDropDescription (f.existsAsFile() ? "file:" + f.getFullPathName() : juce::String());
    if (f.existsAsFile() && autoPreview.getToggleState() && f.hasFileExtension ("wav;aif;aiff;flac;ogg;mp3"))
        if (auto a = daw.assets.load (f))
            daw.engine->previewFile (a);
}

void BrowserPanel::fileDoubleClicked (const juce::File& f)
{
    if (f.hasFileExtension ("jdaw") && daw.onStatusMessage)
        daw.onStatusMessage ("open:" + f.getFullPathName());
}

//==============================================================================
// HistoryPanel
//==============================================================================
HistoryPanel::HistoryPanel (Daw& d) : daw (d)
{
    listBox.setRowHeight (22);
    listBox.setColour (juce::ListBox::backgroundColourId, Theme::background);
    addAndMakeVisible (listBox);
    daw.historyChanged.addChangeListener (this);
    changeListenerCallback (nullptr);
    setSize (300, 420);
}

HistoryPanel::~HistoryPanel()
{
    daw.historyChanged.removeChangeListener (this);
}

void HistoryPanel::paint (juce::Graphics& g) { g.fillAll (Theme::background); }
void HistoryPanel::resized() { listBox.setBounds (getLocalBounds().reduced (4)); }

int HistoryPanel::getNumRows() { return 1 + undoNames.size() + redoNames.size(); }

void HistoryPanel::paintListBoxItem (int row, juce::Graphics& g, int w, int h, bool selected)
{
    const int current = undoNames.size();   // row index of the current state
    juce::String text = row == 0 ? juce::String ("(Initial state)") : row <= undoNames.size() ? undoNames[row - 1] : redoNames[row - undoNames.size() - 1];
    if (selected) g.fillAll (Theme::accent.withAlpha (0.3f));
    g.setColour (row == current ? Theme::accent : row > current ? Theme::textDim.withAlpha (0.6f) : Theme::text);
    g.setFont (juce::FontOptions (13.0f, row == current ? juce::Font::bold : juce::Font::plain));
    g.drawText ((row == current ? "> " : "   ") + text, 6, 0, w - 12, h, juce::Justification::centredLeft);
}

void HistoryPanel::listBoxItemDoubleClicked (int row, const juce::MouseEvent&)
{
    const int current = undoNames.size();
    if (row < current) for (int i = row; i < current; ++i) daw.undo();
    else for (int i = current; i < row; ++i) daw.redo();
}

void HistoryPanel::changeListenerCallback (juce::ChangeBroadcaster*)
{
    undoNames = daw.getUndoNames();
    redoNames = daw.getRedoNames();
    listBox.updateContent();
    listBox.repaint();
    listBox.scrollToEnsureRowIsOnscreen (undoNames.size());
}

//==============================================================================
// ExportDialog
//==============================================================================
ExportDialog::ExportDialog (Daw& d, std::function<void (std::vector<AudioEngine::ExportOptions>)> cb)
    : daw (d), onExport (std::move (cb))
{
    format.addItemList ({ "WAV", "AIFF", "FLAC", "Ogg Vorbis", AudioEngine::findLameEncoder().existsAsFile() ? "MP3 (lame)" : "MP3 (needs 'lame' installed)" }, 1);
    format.setSelectedItemIndex (0);
    bits.addItemList ({ "16-bit", "24-bit", "32-bit float" }, 1);
    bits.setSelectedItemIndex (1);
    rate.addItemList ({ "Current device rate", "44100 Hz", "48000 Hz", "88200 Hz", "96000 Hz" }, 1);
    rate.setSelectedItemIndex (0);
    range.addItemList ({ "Whole song", "Loop range" }, 1);
    range.setSelectedItemIndex (0);
    dither.setToggleState (true, juce::dontSendNotification);
    tail.setRange (0.0, 20.0, 0.5);
    tail.setValue (2.0);
    tail.setTextValueSuffix (" s tail");
    exportButton.onClick = [this] { chooseAndExport(); };
    for (juce::Component* c : { (juce::Component*) &format, (juce::Component*) &bits, (juce::Component*) &rate, (juce::Component*) &range,
                                (juce::Component*) &stems, (juce::Component*) &normalise, (juce::Component*) &dither, (juce::Component*) &tail,
                                (juce::Component*) &exportButton })
        addAndMakeVisible (c);
    setSize (420, 330);
}

void ExportDialog::paint (juce::Graphics& g)
{
    g.fillAll (Theme::panel);
    g.setColour (Theme::textDim);
    g.setFont (juce::FontOptions (12.0f));
    int y = 12;
    for (auto* l : { "Format", "Bit depth", "Sample rate", "Range", "Release tail" })
    {
        g.drawText (l, 12, y, 100, 24, juce::Justification::centredLeft);
        y += 32;
    }
}

void ExportDialog::resized()
{
    auto r = getLocalBounds().reduced (12);
    for (juce::Component* c : { (juce::Component*) &format, (juce::Component*) &bits, (juce::Component*) &rate, (juce::Component*) &range, (juce::Component*) &tail })
    {
        c->setBounds (r.removeFromTop (24).withTrimmedLeft (110));
        r.removeFromTop (8);
    }
    for (auto* t : { &stems, &normalise, &dither })
        t->setBounds (r.removeFromTop (24));
    exportButton.setBounds (r.removeFromBottom (28).removeFromRight (120));
}

void ExportDialog::chooseAndExport()
{
    static const char* exts[] = { "wav", "aiff", "flac", "ogg", "mp3" };
    const int fmt = format.getSelectedItemIndex();
    const auto ext = juce::String (exts[juce::jlimit (0, 4, fmt)]);
    auto& p = *daw.project;
    auto name = p.file != juce::File() ? p.file.getFileNameWithoutExtension() : juce::String ("Mixdown");
    const bool stemMode = stems.getToggleState();

    auto start = juce::File::getSpecialLocation (juce::File::userMusicDirectory).getChildFile (name + (stemMode ? "" : "." + ext));
    chooser = std::make_unique<juce::FileChooser> (stemMode ? "Choose a folder for the stems" : "Export Audio", start, stemMode ? "" : "*." + ext);
    const int chooserFlags = stemMode ? (juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectDirectories)
                               : (juce::FileBrowserComponent::saveMode | juce::FileBrowserComponent::warnAboutOverwriting);
    chooser->launchAsync (chooserFlags, [this, fmt, ext, stemMode] (const juce::FileChooser& fc)
    {
        auto f = fc.getResult();
        if (f == juce::File()) return;
        auto& pr = *daw.project;

        AudioEngine::ExportOptions base;
        base.format = fmt;
        base.bitDepth = bits.getSelectedItemIndex() == 0 ? 16 : bits.getSelectedItemIndex() == 1 ? 24 : 32;
        static const double rates[] = { 0.0, 44100.0, 48000.0, 88200.0, 96000.0 };
        base.sampleRate = rate.getSelectedItemIndex() == 0 ? (daw.engine->getSampleRate() > 0 ? daw.engine->getSampleRate() : 44100.0)
                                                           : rates[rate.getSelectedItemIndex()];
        if (range.getSelectedItemIndex() == 1) { base.startBeat = pr.loopStart.load(); base.endBeat = pr.loopEnd.load(); }
        else { base.startBeat = 0.0; base.endBeat = pr.getEndBeat(); }
        base.tailSeconds = tail.getValue();
        base.normalize = normalise.getToggleState();
        base.dither = dither.getToggleState();

        std::vector<AudioEngine::ExportOptions> jobs;
        if (stemMode)
        {
            f.createDirectory();
            for (auto& t : pr.tracks)
            {
                if (t->isBus()) continue;
                auto o = base;
                o.soloTrack = t->id;
                o.file = f.getChildFile (juce::File::createLegalFileName (t->name) + "." + ext);
                jobs.push_back (o);
            }
        }
        else
        {
            base.file = f.withFileExtension (ext);
            jobs.push_back (base);
        }
        if (auto* dw = findParentComponentOfClass<juce::DialogWindow>()) dw->exitModalState (0);
        if (onExport) onExport (jobs);
    });
}

//==============================================================================
// ScriptConsole
//==============================================================================
namespace
{
    struct DawScriptObject final : public juce::DynamicObject
    {
        DawScriptObject (Daw& d, std::function<void (const juce::String&)> printFn) : daw (d), print (std::move (printFn))
        {
            using A = const juce::var::NativeFunctionArgs&;
            auto arg = [] (A a, int i) { return i < a.numArguments ? a.arguments[i] : juce::var(); };

            setMethod ("print", [this, arg] (A a) { print (arg (a, 0).toString()); return juce::var(); });
            setMethod ("play",  [this] (A) { daw.engine->play(); return juce::var(); });
            setMethod ("stop",  [this] (A) { daw.engine->stop(); return juce::var(); });
            setMethod ("setPosition", [this, arg] (A a) { daw.engine->setPosition ((double) arg (a, 0)); return juce::var(); });
            setMethod ("getTempo", [this] (A) { return juce::var (daw.project->bpm.load()); });
            setMethod ("setTempo", [this, arg] (A a) { daw.project->bpm = juce::jlimit (20.0, 400.0, (double) arg (a, 0)); daw.project->tempoChanged(); return juce::var(); });
            setMethod ("trackCount", [this] (A) { return juce::var ((int) daw.project->tracks.size()); });
            setMethod ("trackName", [this, arg] (A a)
            {
                const int i = arg (a, 0);
                return juce::isPositiveAndBelow (i, (int) daw.project->tracks.size()) ? juce::var (daw.project->tracks[(size_t) i]->name) : juce::var();
            });
            setMethod ("addTrack", [this, arg] (A a)
            {
                const auto type = arg (a, 0).toString();
                auto* t = daw.project->addTrack (type == "audio" ? Track::Type::Audio : type == "bus" ? Track::Type::Bus : Track::Type::Midi, arg (a, 1).toString());
                return juce::var (daw.project->indexOfTrack (t->id));
            });
            setMethod ("setVolume", [this, arg] (A a)
            {
                const int i = arg (a, 0);
                if (juce::isPositiveAndBelow (i, (int) daw.project->tracks.size())) daw.project->tracks[(size_t) i]->volume = (float) (double) arg (a, 1);
                daw.project->changed();
                return juce::var();
            });
            setMethod ("addClip", [this, arg] (A a)
            {
                const int i = arg (a, 0);
                if (! juce::isPositiveAndBelow (i, (int) daw.project->tracks.size())) return juce::var (-1);
                auto& t = *daw.project->tracks[(size_t) i];
                if (t.type != Track::Type::Midi) return juce::var (-1);
                auto* c = daw.project->addMidiClip (t, (double) arg (a, 1), juce::jmax (0.25, (double) arg (a, 2)));
                return juce::var ((int) c->id);
            });
            setMethod ("addNote", [this, arg] (A a)
            {
                auto* c = daw.project->findClip ((juce::uint32) (int) arg (a, 0));
                if (c == nullptr || c->type != Clip::Type::Midi) return juce::var (false);
                const juce::ScopedLock sl (daw.project->lock);
                c->notes.push_back ({ juce::jlimit (0, 127, (int) arg (a, 1)), (double) arg (a, 2), juce::jmax (0.01, (double) arg (a, 3)),
                                      a.numArguments > 4 ? juce::jlimit (0.0f, 1.0f, (float) (double) arg (a, 4)) : 0.8f });
                return juce::var (true);
            });
            setMethod ("addMarker", [this, arg] (A a) { daw.project->addMarker ((double) arg (a, 0), arg (a, 1).toString()); return juce::var(); });
            setMethod ("quantizeAll", [this, arg] (A a)
            {
                const double grid = a.numArguments > 0 ? (double) arg (a, 0) : 0.25;
                const juce::ScopedLock sl (daw.project->lock);
                for (auto& t : daw.project->tracks)
                    for (auto& c : t->clips)
                        for (auto& n : c->notes) n.start = std::round (n.start / grid) * grid;
                return juce::var();
            });
        }
        Daw& daw;
        std::function<void (const juce::String&)> print;
    };
}

ScriptConsole::ScriptConsole (Daw& d) : daw (d)
{
    editor.setMultiLine (true, false);
    editor.setReturnKeyStartsNewLine (true);
    editor.setTabKeyUsedAsCharacter (true);
    editor.setFont (juce::FontOptions (juce::Font::getDefaultMonospacedFontName(), 13.0f, juce::Font::plain));
    editor.setText ("// JavaScript. Example: an arpeggio on a new MIDI track\n"
                    "var t = daw.addTrack(\"midi\", \"Scripted\");\n"
                    "var c = daw.addClip(t, 0, 8);\n"
                    "var notes = [60, 64, 67, 72];\n"
                    "for (var i = 0; i < 32; ++i)\n"
                    "    daw.addNote(c, notes[i % 4], i * 0.25, 0.2, 0.8);\n"
                    "daw.print(\"Tracks: \" + daw.trackCount());\n");
    addAndMakeVisible (editor);
    output.setMultiLine (true);
    output.setReadOnly (true);
    output.setFont (juce::FontOptions (juce::Font::getDefaultMonospacedFontName(), 12.0f, juce::Font::plain));
    addAndMakeVisible (output);
    runButton.onClick = [this] { run(); };
    addAndMakeVisible (runButton);
    helpButton.onClick = [this]
    {
        print ("daw.print(x)  daw.play()  daw.stop()  daw.setPosition(beat)\n"
               "daw.getTempo()  daw.setTempo(bpm)  daw.trackCount()  daw.trackName(i)\n"
               "daw.addTrack(\"midi\"|\"audio\"|\"bus\", name) -> index   daw.setVolume(i, gain)\n"
               "daw.addClip(trackIndex, startBeat, lengthBeats) -> clipId\n"
               "daw.addNote(clipId, pitch, startBeat, lengthBeats, velocity0to1)\n"
               "daw.addMarker(beat, name)  daw.quantizeAll(gridBeats)");
    };
    addAndMakeVisible (helpButton);
}

void ScriptConsole::paint (juce::Graphics& g) { g.fillAll (Theme::background); }

void ScriptConsole::resized()
{
    auto r = getLocalBounds().reduced (6);
    auto bar = r.removeFromTop (26);
    runButton.setBounds (bar.removeFromLeft (140));
    bar.removeFromLeft (6);
    helpButton.setBounds (bar.removeFromLeft (90));
    r.removeFromTop (6);
    output.setBounds (r.removeFromRight (r.getWidth() / 3));
    r.removeFromRight (6);
    editor.setBounds (r);
}

void ScriptConsole::print (const juce::String& s)
{
    output.moveCaretToEnd();
    output.insertTextAtCaret (s + "\n");
}

void ScriptConsole::run()
{
    daw.snapshot ("Run Script");
    juce::JavascriptEngine engine;
    engine.maximumExecutionTime = juce::RelativeTime::seconds (5);
    engine.registerNativeObject ("daw", new DawScriptObject (daw, [this] (const juce::String& s) { print (s); }));
    const auto result = engine.execute (editor.getText());
    print (result.wasOk() ? juce::String ("-- ok") : "-- error: " + result.getErrorMessage());
    daw.project->changed();
}
