#pragma once

#include "Common.h"

/**
    CLAP plugin hosting as a juce::AudioPluginFormat, so CLAP plugins go through the same
    scanner, plugin list, effect chain, automation, state saving and editor windows as
    VST3 / LV2 / AU plugins.

    Supported: audio ports (main + extra buses such as sidechains), note ports (CLAP note
    and MIDI dialects), parameters (with automation, gestures and output events), state,
    latency, tail, transport info, the embedded GUI (X11 on Linux; parent window handle on
    Windows / macOS) or a floating GUI, plus the host timer and POSIX fd extensions that
    Linux plugin GUIs rely on.

    Compiled to an empty format list when built without the CLAP headers.
*/
#if JUCEDAW_HAS_CLAP

class ClapPluginFormat final : public juce::AudioPluginFormat
{
public:
    static juce::String formatName() { return "CLAP"; }

    juce::String getName() const override { return formatName(); }
    void findAllTypesForFile (juce::OwnedArray<juce::PluginDescription>&, const juce::String& fileOrIdentifier) override;
    bool fileMightContainThisPluginType (const juce::String& fileOrIdentifier) override;
    juce::String getNameOfPluginFromIdentifier (const juce::String& fileOrIdentifier) override;
    bool pluginNeedsRescanning (const juce::PluginDescription&) override { return false; }
    bool doesPluginStillExist (const juce::PluginDescription&) override;
    bool canScanForPlugins() const override { return true; }
    bool isTrivialToScan() const override { return false; }
    juce::StringArray searchPathsForPlugins (const juce::FileSearchPath&, bool recursive, bool allowPluginsWhichRequireAsynchronousInstantiation = false) override;
    juce::FileSearchPath getDefaultLocationsToSearch() override;
    bool requiresUnblockedMessageThreadDuringCreation (const juce::PluginDescription&) const override { return false; }

    /** Stable 32-bit id for a CLAP plugin id string (stored in PluginDescription::uniqueId). */
    static int idHash (const juce::String& clapId);

private:
    void createPluginInstance (const juce::PluginDescription&, double initialSampleRate, int initialBufferSize,
                               PluginCreationCallback) override;
};

#endif
