#pragma once

#include "../Daw.h"

/** Rotary knob bound to an automatable float parameter of the selected track. */
class ParamKnob final : public juce::Component
{
public:
    using Getter = std::function<std::atomic<float>& (Track&)>;

    ParamKnob (Daw&, const juce::String& name, double min, double max, double mid,
               const juce::String& suffix, Getter, int decimals = 2, const juce::String& paramId = {});
    void resized() override;
    void refresh (Track*);

private:
    float normalised (float v) const;
    Daw& daw;
    Getter getter;
    juce::String paramId;
    juce::Label label;
    juce::Slider slider { juce::Slider::RotaryHorizontalVerticalDrag, juce::Slider::TextBoxBelow };
};

/** Toggle bound to an atomic bool parameter of the selected track. */
class ParamToggle final : public juce::ToggleButton
{
public:
    using Getter = std::function<std::atomic<bool>& (Track&)>;
    ParamToggle (Daw&, const juce::String& name, Getter);
    void refresh (Track*);

private:
    Daw& daw;
    Getter getter;
};

/** Combo box bound to an atomic int parameter of the selected track. */
class ParamChoice final : public juce::ComboBox
{
public:
    using Getter = std::function<std::atomic<int>& (Track&)>;
    ParamChoice (Daw&, const juce::StringArray& items, Getter, int offset = 0);
    void refresh (Track*);

private:
    Daw& daw;
    Getter getter;
    int offset;
};

class PluginRow final : public juce::Component
{
public:
    PluginRow (Daw&, juce::uint32 trackId, int index, std::function<void (juce::AudioPluginInstance&, const juce::String&)> openEditor);
    void paint (juce::Graphics&) override;
    void resized() override;

private:
    PluginSlot* slot() const;
    Daw& daw;
    juce::uint32 trackId;
    int index;
    juce::ToggleButton enabled;
    juce::TextButton edit { "Edit" }, remove { "X" }, up { "^" }, ab { "A/B" }, presets { "Preset" }, side { "SC" };
};

/** One section ("card") of the device panel. */
class DeviceSection : public juce::Component
{
public:
    explicit DeviceSection (const juce::String& t) : title (t) {}
    void paint (juce::Graphics&) override;
    juce::String title;
    std::function<void()> onLayout;
    void resized() override { if (onLayout) onLayout(); }
    juce::Rectangle<int> content() const { return getLocalBounds().reduced (10, 6).withTrimmedTop (18); }
};

class DevicePanel final : public juce::Component,
                          private juce::ChangeListener,
                          private juce::Timer
{
public:
    explicit DevicePanel (Daw&);
    ~DevicePanel() override;

    void paint (juce::Graphics&) override;
    void resized() override;

    std::function<void (juce::AudioPluginInstance&, const juce::String&)> openPluginEditor;

private:
    void changeListenerCallback (juce::ChangeBroadcaster*) override;
    void timerCallback() override;
    void refresh();
    void rebuildPluginRows();
    void showAddPluginMenu();
    void layoutSections();
    void showSynthPresetMenu();
    void loadSamplerFile();
    void loadDrumPad (int pad);
    void moveFxModule (int module, int delta);
    void rebuildIoChoices();

    ParamKnob* knob (juce::OwnedArray<ParamKnob>&, DeviceSection&, const char* n, double lo, double hi, double mid, const char* suf,
                     ParamKnob::Getter g, int dec = 2, const char* paramId = "");

    Daw& daw;
    juce::Viewport viewport;
    juce::Component content;

    DeviceSection instrumentSection { "INSTRUMENT" }, midiFxSection { "MIDI EFFECTS" }, fxSection { "EFFECTS (reorder with the arrows)" },
                  pluginSection { "PLUGIN INSERTS (VST3 / LV2)" }, ioSection { "INPUT / OUTPUT" };

    // instrument
    juce::ComboBox instrumentChoice;
    juce::OwnedArray<ParamKnob> synthKnobs, samplerKnobs, fxKnobs, midiFxKnobs;
    juce::OwnedArray<ParamToggle> toggles;
    juce::OwnedArray<ParamChoice> choices;
    ParamToggle* synthEnabled = nullptr;
    ParamChoice *waveform = nullptr, *lfoTarget = nullptr, *unison = nullptr;
    juce::TextButton synthPresets { "Presets..." }, loadSample { "Load Sample..." };
    ParamToggle* samplerLoop = nullptr;
    ParamChoice* samplerRoot = nullptr;
    juce::OwnedArray<juce::TextButton> drumPads;
    juce::Slider padLevel { juce::Slider::LinearHorizontal, juce::Slider::TextBoxRight }, padTune { juce::Slider::LinearHorizontal, juce::Slider::TextBoxRight };
    int selectedPad = 0;

    // midi fx
    ParamToggle *arpOn = nullptr, *chordOn = nullptr, *scaleOn = nullptr;
    ParamChoice *arpMode = nullptr, *arpOctaves = nullptr, *chordType = nullptr, *scaleRoot = nullptr, *scaleType = nullptr;
    juce::ComboBox arpRate;

    // fx
    struct FxGroup { int module; ParamToggle* toggle; std::vector<ParamKnob*> knobs; juce::Button* left; juce::Button* right; };
    std::vector<FxGroup> fxGroups;
    juce::OwnedArray<juce::Button> orderButtons;
    juce::ComboBox compSidechain;
    std::vector<juce::uint32> sidechainIds;

    // plugins
    juce::OwnedArray<PluginRow> pluginRows;
    juce::TextButton addPlugin { "+ Add Plugin..." }, scanPlugins { "Plugin Manager..." };

    // io
    juce::ComboBox audioInput, midiInput, midiOutput;
    juce::StringArray midiInIds, midiOutIds;

    juce::MidiKeyboardComponent keyboard;

    juce::uint32 shownTrack = 0;
    int shownInstrument = -1;
};
