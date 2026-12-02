#pragma once

#include "../Daw.h"

//==============================================================================
/** File / sample browser with preview; drag files onto the arrangement. */
class BrowserPanel final : public juce::Component,
                           private juce::FileBrowserListener
{
public:
    explicit BrowserPanel (Daw&);
    ~BrowserPanel() override;
    void paint (juce::Graphics&) override;
    void resized() override;

private:
    void selectionChanged() override;
    void fileClicked (const juce::File&, const juce::MouseEvent&) override {}
    void fileDoubleClicked (const juce::File&) override;
    void browserRootChanged (const juce::File&) override {}
    void setRoot (const juce::File&);

    struct Tree final : public juce::FileTreeComponent
    {
        using juce::FileTreeComponent::FileTreeComponent;
    };

    Daw& daw;
    juce::TimeSliceThread thread { "Browser" };
    juce::WildcardFileFilter filter { "*.wav;*.aif;*.aiff;*.flac;*.ogg;*.mp3;*.mid;*.midi;*.jdaw", "*", "Audio, MIDI and projects" };
    juce::DirectoryContentsList list { &filter, thread };
    std::unique_ptr<Tree> tree;
    juce::ComboBox places;
    juce::ToggleButton autoPreview { "Preview on select" };
    juce::TextButton stopPreview { "Stop" };
    juce::Array<juce::File> placeFiles;
    std::unique_ptr<juce::FileChooser> chooser;
};

//==============================================================================
/** Undo history: double-click an entry to jump there. */
class HistoryPanel final : public juce::Component,
                           private juce::ListBoxModel,
                           private juce::ChangeListener
{
public:
    explicit HistoryPanel (Daw&);
    ~HistoryPanel() override;
    void resized() override;
    void paint (juce::Graphics&) override;

private:
    int getNumRows() override;
    void paintListBoxItem (int row, juce::Graphics&, int w, int h, bool selected) override;
    void listBoxItemDoubleClicked (int row, const juce::MouseEvent&) override;
    void changeListenerCallback (juce::ChangeBroadcaster*) override;

    Daw& daw;
    juce::ListBox listBox { "History", this };
    juce::StringArray undoNames, redoNames;
};

//==============================================================================
/** Export dialog: format, bit depth, sample rate, range, stems, normalise. */
class ExportDialog final : public juce::Component
{
public:
    ExportDialog (Daw&, std::function<void (std::vector<AudioEngine::ExportOptions>)> onExport);
    void resized() override;
    void paint (juce::Graphics&) override;

private:
    void chooseAndExport();
    Daw& daw;
    std::function<void (std::vector<AudioEngine::ExportOptions>)> onExport;
    juce::ComboBox format, bits, rate, range;
    juce::ToggleButton stems { "Export stems (one file per track)" }, normalise { "Normalise to -0.3 dBFS" },
                       dither { "Dither (16-bit)" };
    juce::Slider tail { juce::Slider::LinearHorizontal, juce::Slider::TextBoxRight };
    juce::TextButton exportButton { "Export..." };
    std::unique_ptr<juce::FileChooser> chooser;
};

//==============================================================================
/** JavaScript console for scripting the project. */
class ScriptConsole final : public juce::Component
{
public:
    explicit ScriptConsole (Daw&);
    void resized() override;
    void paint (juce::Graphics&) override;
    void run();

private:
    void print (const juce::String&);
    Daw& daw;
    juce::TextEditor editor, output;
    juce::TextButton runButton { "Run Script" }, helpButton { "API Help" };
};
