#pragma once

#include "Common.h"

/** Owns plugin formats, the known-plugin list and the scanner window. */
class PluginHost : private juce::ChangeListener
{
public:
    explicit PluginHost (juce::ApplicationProperties& props);
    ~PluginHost() override;

    std::unique_ptr<juce::AudioPluginInstance> createInstance (const juce::PluginDescription& d,
                                                               double sampleRate, int blockSize,
                                                               juce::String& error, bool sandboxed = false);
    void showScanner();
    bool hasPlugins() const { return knownPlugins.getNumTypes() > 0; }

    /** Fills a menu with known plugins; the returned array maps (itemId - 1) to descriptions. */
    juce::Array<juce::PluginDescription> addPluginsToMenu (juce::PopupMenu& menu) const;

    juce::AudioPluginFormatManager formatManager;
    juce::KnownPluginList knownPlugins;

private:
    void changeListenerCallback (juce::ChangeBroadcaster*) override;

    juce::ApplicationProperties& properties;
    juce::Component::SafePointer<juce::DialogWindow> scannerWindow;
};

//==============================================================================
/** A top-level window showing a hosted plugin's editor. */
class PluginWindow final : public juce::DocumentWindow
{
public:
    PluginWindow (juce::AudioPluginInstance& p, const juce::String& title);
    ~PluginWindow() override;

    void closeButtonPressed() override { setVisible (false); if (onClose) onClose(); }

    juce::AudioPluginInstance& plugin;
    std::function<void()> onClose;
};
