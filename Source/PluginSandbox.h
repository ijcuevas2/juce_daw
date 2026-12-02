#pragma once

#include "Common.h"

/**
    Crash protection for third-party plugins, using worker copies of this executable.

    - Out-of-process scanning: every plugin file is opened by a scan worker, so a plugin
      that crashes or hangs while being scanned only takes the worker down. It is then
      reported as failed (and listed as such by the plugin manager) and the scan carries on.

    - Sandboxed plugins: a plugin added "in a separate process" runs inside a host worker.
      The DAW sees a proxy AudioPluginInstance; audio and MIDI go through a shared-memory
      block each processing call, parameters through lock-free rings in the same block,
      and control (load, state, editor) through JUCE's child-process pipe. If the plugin
      crashes, the proxy outputs silence, keeps the last state it saw, and can restart it.
      The plugin's own window opens from the worker process.
*/
namespace PluginSandbox
{
    /** Call first in JUCEApplication::initialise(). Returns true if this process was
        launched as a worker (it then runs headless until the DAW disconnects). */
    bool runWorkerIfRequested (const juce::String& commandLine);

    /** A KnownPluginList scanner that runs each scan in a worker process. */
    std::unique_ptr<juce::KnownPluginList::CustomScanner> createOutOfProcessScanner();

    /** Creates a proxy running the plugin in its own process (prepared and ready to use). */
    std::unique_ptr<juce::AudioPluginInstance> createSandboxedInstance (const juce::PluginDescription&, double sampleRate,
                                                                        int blockSize, juce::String& error);

    /** True if `instance` is a sandbox proxy; `crashed` tells whether its worker died. */
    bool isSandboxed (juce::AudioPluginInstance& instance, bool* crashed = nullptr);

    /** Relaunches a sandboxed plugin's worker and restores its last known state. */
    bool restartSandboxed (juce::AudioPluginInstance& instance);

    /** Call from JUCEApplication::shutdown() (destroys a worker's hosted plugin while JUCE is alive). */
    void shutdownWorker();
}
