#pragma once

#include "Model.h"
#include "AudioEngine.h"
#include "PluginHost.h"

/**
    Application context shared by every UI component: owns the model, engine
    and plugin host, plus the editor state (selection, grid, undo history,
    automation recording, MIDI learn, autosave). Broadcasts a change message
    whenever the selection changes.
*/
class Daw : public juce::ChangeBroadcaster,
            private juce::Timer
{
public:
    Daw();
    ~Daw() override;

    juce::ApplicationProperties properties;
    std::unique_ptr<PluginHost>  plugins;
    AssetCache                   assets;
    std::unique_ptr<Project>     project;
    std::unique_ptr<AudioEngine> engine;

    // ---- undo (whole-project snapshots) ----
    void snapshot (const juce::String& actionName = "Edit");   // call BEFORE mutating the project
    bool undo();
    bool redo();
    bool canUndo() const { return ! undoStack.empty(); }
    bool canRedo() const { return ! redoStack.empty(); }
    void clearHistory();
    juce::StringArray getUndoNames() const;   // oldest first
    juce::StringArray getRedoNames() const;   // next redo first
    bool dirty = false;
    juce::ChangeBroadcaster historyChanged;

    // ---- selection ----
    juce::uint32 selectedTrack = 0, selectedClip = 0;
    std::set<juce::uint32> selectedClips;   // includes selectedClip
    void selectTrack (juce::uint32 trackId);
    void selectClip (juce::uint32 clipId);                 // replaces the selection
    void toggleClipSelection (juce::uint32 clipId);
    void setClipSelection (const std::set<juce::uint32>&);
    bool isClipSelected (juce::uint32 id) const { return selectedClips.count (id) > 0; }
    Track* getSelectedTrack() const;
    Clip*  getSelectedClip() const;
    std::vector<Clip*> getSelectedClips() const;

    // ---- clipboard (multiple clips, relative positions kept) ----
    struct ClipboardItem { juce::uint32 trackId; std::unique_ptr<Clip> clip; };
    std::vector<ClipboardItem> clipboard;
    double clipboardOrigin = 0;
    void copySelection();
    void pasteAt (double beat);
    void deleteSelection();
    void duplicateSelection();

    // ---- grid ----
    double gridBeats = 1.0;     // <= 0 means no snapping
    bool gridIsBar = false;     // snap to bar lines (follows time signatures)
    double snap (double beat) const;
    double snapFloor (double beat) const;

    // ---- automation recording / MIDI learn ----
    /** Call from UI controls when the user changes a parameter. gesture: 0 = value, 1 = begin, 2 = end. */
    void paramTouched (Track&, const juce::String& param, float normalised, int gesture);
    juce::uint32 lastTouchedTrack = 0;
    juce::String lastTouchedParam;
    bool midiLearnActive = false;
    std::function<void (const juce::String&)> onStatusMessage;

    // ---- options ----
    bool followPlayhead = true;
    int  themeIndex = 0;
    void applyTheme (int index);

    // ---- autosave ----
    juce::File getAutosaveFile() const;
    void markCleanExit (bool clean);
    bool lastExitWasClean() const;
    bool lastExitWasCleanAtStartup = true;

    std::function<void()> openPianoRoll;
    std::function<void (juce::uint32 trackId, bool bounce)> onFreezeRequest;   // freeze/unfreeze or bounce-in-place

private:
    void timerCallback() override;
    void recordPoint (Track&, AutomationLane&, float value);

public:
    /** Delta undo: each step stores the project header plus per-track XML. Tracks whose XML
        didn't change share the previous step's element, and undo only rebuilds changed tracks. */
    struct UndoState
    {
        std::shared_ptr<const juce::XmlElement> header;
        std::vector<std::pair<juce::uint32, std::shared_ptr<const juce::XmlElement>>> tracks;
        std::vector<juce::int64> hashes;
    };
    UndoState captureState (const UndoState* previous) const;
    /** Makes the project match `target`, rebuilding only tracks whose content differs (used by collaboration). */
    void applyExternalState (const UndoState& target);
    static juce::int64 hashTrackXml (const juce::XmlElement&);
    size_t getUndoMemoryElements() const;   // distinct track elements held by the history (for tests)
    int lastUndoRebuiltTracks = 0;

private:
    void restore (const UndoState& target);
    struct UndoEntry { UndoState state; juce::String name; };
    std::vector<UndoEntry> undoStack, redoStack;

    struct WriteState { double lastBeat = -1; };
    std::map<juce::String, WriteState> writeStates;   // key: trackId/param
    bool wasPlaying = false;
    juce::uint32 lastAutosaveMs = 0;
};

/** Shared visual constants (mutable so the theme can change at runtime). */
namespace Theme
{
    inline juce::Colour background   { 0xff1b1d21 };
    inline juce::Colour panel        { 0xff23262b };
    inline juce::Colour panelLight   { 0xff2d3137 };
    inline juce::Colour lane         { 0xff202328 };
    inline juce::Colour laneAlt      { 0xff24272d };
    inline juce::Colour gridLine     { 0xff2f333a };
    inline juce::Colour barLine      { 0xff3d424b };
    inline juce::Colour text         { 0xffd9dde3 };
    inline juce::Colour textDim      { 0xff8a919c };
    inline juce::Colour accent       { 0xff4fa3e0 };
    inline juce::Colour playhead     { 0xfff2f2f2 };
    inline juce::Colour record       { 0xffe0484f };
    inline juce::Colour loop         { 0xffe0a84f };

    inline const juce::StringArray& names() { static const juce::StringArray n { "Dark", "Midnight", "Light" }; return n; }
}
