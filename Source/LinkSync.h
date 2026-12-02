#pragma once

#include "Common.h"

#if JUCEDAW_HAS_LINK
 JUCE_BEGIN_IGNORE_WARNINGS_GCC_LIKE ("-Wshadow", "-Wshadow-field-in-constructor", "-Wsign-conversion", "-Wconversion", "-Wunused-parameter",
                                      "-Wzero-as-null-pointer-constant", "-Wold-style-cast", "-Wswitch-enum", "-Wimplicit-int-conversion",
                                      "-Wfloat-equal", "-Wcast-align", "-Wextra-semi", "-Wnon-virtual-dtor", "-Wredundant-decls")
 #include <ableton/Link.hpp>
 JUCE_END_IGNORE_WARNINGS_GCC_LIKE
#endif

/**
    Ableton Link session: shares tempo, beat phase and start/stop with other Link
    apps on the network. Compiled to a no-op when the Link SDK isn't available.
*/
class LinkSync
{
public:
    explicit LinkSync (double bpm)
       #if JUCEDAW_HAS_LINK
        : link (bpm)
       #endif
    {
       #if JUCEDAW_HAS_LINK
        link.enableStartStopSync (true);
       #else
        juce::ignoreUnused (bpm);
       #endif
    }

    static constexpr bool available()
    {
       #if JUCEDAW_HAS_LINK
        return true;
       #else
        return false;
       #endif
    }

    void enable (bool on)
    {
       #if JUCEDAW_HAS_LINK
        link.enable (on);
       #else
        juce::ignoreUnused (on);
       #endif
    }

    bool isEnabled() const
    {
       #if JUCEDAW_HAS_LINK
        return link.isEnabled();
       #else
        return false;
       #endif
    }

    int numPeers() const
    {
       #if JUCEDAW_HAS_LINK
        return (int) link.numPeers();
       #else
        return 0;
       #endif
    }

    /** Message thread: our tempo changed. */
    void setTempo (double bpm)
    {
       #if JUCEDAW_HAS_LINK
        auto state = link.captureAppSessionState();
        state.setTempo (bpm, link.clock().micros());
        link.commitAppSessionState (state);
       #else
        juce::ignoreUnused (bpm);
       #endif
    }

    std::atomic<bool> startRequested { false }, stopRequested { false };

    /** Audio thread, once per callback, before rendering. Adjusts the transport to follow the session. */
    void audioBlock (std::atomic<double>& playhead, std::atomic<bool>& playing, std::atomic<bool>& notesOff,
                     double quantum, double outputLatencySeconds, std::atomic<double>& tempoOut)
    {
       #if JUCEDAW_HAS_LINK
        if (! link.isEnabled()) return;
        const auto hostTime = link.clock().micros() + std::chrono::microseconds ((long long) (outputLatencySeconds * 1.0e6));
        auto state = link.captureAudioSessionState();
        tempoOut = state.tempo();

        if (startRequested.exchange (false))
        {
            state.setIsPlayingAndRequestBeatAtTime (true, hostTime, playhead.load(), quantum);
            link.commitAudioSessionState (state);
        }
        else if (stopRequested.exchange (false))
        {
            state.setIsPlaying (false, hostTime);
            link.commitAudioSessionState (state);
        }
        else if (state.isPlaying() != playing.load())
        {
            playing = state.isPlaying();
            notesOff = true;
        }

        if (playing.load() && state.isPlaying())
        {
            // keep our bar phase locked to the session's
            const double linkPhase = state.phaseAtTime (hostTime, quantum);
            const double pos = playhead.load();
            double ourPhase = std::fmod (pos, quantum);
            if (ourPhase < 0) ourPhase += quantum;
            double diff = linkPhase - ourPhase;
            if (diff > quantum * 0.5) diff -= quantum;
            if (diff < -quantum * 0.5) diff += quantum;
            if (std::abs (diff) > 0.01)
                playhead = juce::jmax (0.0, pos + diff);
        }
       #else
        juce::ignoreUnused (playhead, playing, notesOff, quantum, outputLatencySeconds, tempoOut);
       #endif
    }

private:
   #if JUCEDAW_HAS_LINK
    ableton::Link link;
   #endif
};
