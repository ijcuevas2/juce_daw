#pragma once

#include "Daw.h"
#include "UI/TransportBar.h"
#include "UI/ArrangementView.h"
#include "UI/PianoRoll.h"
#include "UI/MixerView.h"
#include "UI/DevicePanel.h"
#include "UI/Panels.h"
#include "UI/SessionView.h"
#include "UI/ScoreView.h"
#include "UI/VideoView.h"
#include "ControlSurface.h"
#include "Collaboration.h"

class MainComponent final : public juce::Component,
                            public juce::ApplicationCommandTarget,
                            public juce::MenuBarModel,
                            public juce::DragAndDropContainer,
                            private juce::Timer,
                            private juce::ChangeListener
{
public:
    MainComponent();
    ~MainComponent() override;

    void paint (juce::Graphics&) override;
    void resized() override;

    /** Asks to save if there are unsaved changes, then runs `then`. */
    void confirmDiscard (std::function<void()> then);
    void openFile (const juce::File&);
    void checkForCrashRecovery();

    /** Renders the current project to a WAV file synchronously (used by --export). */
    bool renderTo (const juce::File& wav, juce::String& error);

    juce::ApplicationCommandManager& getCommandManager() { return commandManager; }
    std::function<void()> onThemeChanged;
    Daw& getDaw() { return daw; }

    // ApplicationCommandTarget
    juce::ApplicationCommandTarget* getNextCommandTarget() override { return nullptr; }
    void getAllCommands (juce::Array<juce::CommandID>&) override;
    void getCommandInfo (juce::CommandID, juce::ApplicationCommandInfo&) override;
    bool perform (const InvocationInfo&) override;

    // MenuBarModel
    juce::StringArray getMenuBarNames() override;
    juce::PopupMenu getMenuForIndex (int, const juce::String&) override;
    void menuItemSelected (int, int) override;

private:
    void timerCallback() override;
    void changeListenerCallback (juce::ChangeBroadcaster*) override;

    void newProject();
    void newFromTemplate (const juce::File&);
    void openProject();
    void saveProject (std::function<void()> onSaved = {});
    void saveProjectAs (std::function<void()> onSaved = {});
    void saveAsTemplate();
    void collectAndSave();
    void relinkMissing (bool onlyIfMissing);
    void showExportDialog();
    void exportMidi();
    void runRenderJobs (std::vector<AudioEngine::ExportOptions>, const juce::String& title, std::function<void (bool, const juce::String&)> done);
    void freezeTrack (juce::uint32 trackId, bool bounce);
    void importFiles();
    void showAudioSettings();
    void showKeyMappings();
    void showHistory();
    void floatWindow (const juce::String& title, juce::Component* content);
    void createDemoSong();
    void openPluginEditor (juce::AudioPluginInstance&, const juce::String& title);
    void closePluginEditor (juce::AudioPluginInstance*);
    void jumpToMarker (bool next);
    void addRecentFile (const juce::File&);
    juce::File templatesFolder() const;

    Daw daw;
    juce::ApplicationCommandManager commandManager;
    juce::TooltipWindow tooltips { nullptr, 600 };

    TransportBar transport;
    ArrangementView arrangement;
    juce::TabbedComponent tabs { juce::TabbedButtonBar::TabsAtTop };
    MixerView* mixer = nullptr;
    PianoRoll* pianoRoll = nullptr;
    DevicePanel* devices = nullptr;

    juce::StretchableLayoutManager layout;
    juce::StretchableLayoutResizerBar divider { &layout, 1, false };

    juce::OwnedArray<PluginWindow> pluginWindows;
    juce::OwnedArray<juce::DocumentWindow> floatingWindows;
    std::unique_ptr<juce::FileChooser> chooser;
    juce::RecentlyOpenedFilesList recentFiles;
    juce::Array<juce::File> templateFiles;
    juce::StringArray clockOutputIds, surfaceInputIds, surfaceOutputIds;
    std::unique_ptr<ControlSurface> surface;
    std::unique_ptr<Collaboration> collab;
    juce::String lastTitle;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (MainComponent)
};
