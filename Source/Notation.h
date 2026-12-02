#pragma once

#include "Model.h"

/**
    Converts a MIDI clip into a simple notated score: a treble and a bass staff,
    notes quantised to sixteenths, chords grouped, durations split at bar lines
    (tied) and into standard note values, gaps filled with rests. Also writes MusicXML.
*/
namespace Notation
{
    struct Event
    {
        double start = 0, duration = 0;   // beats, relative to the clip
        std::vector<int> pitches;         // empty = rest
        bool tiedToNext = false;
        int bar = 0;
    };

    struct Staff { bool treble = true; std::vector<Event> events; };
    struct Bar   { double start = 0, length = 4; int num = 4, den = 4; };

    struct Score
    {
        std::vector<Bar> bars;
        Staff treble, bass;
        int fifths = 0;   // key signature (0 = C major)
    };

    Score build (const Project&, const Clip&);

    /** Standard note values (in quarter-note beats) a duration is split into, longest first. */
    std::vector<double> splitDuration (double beats);

    /** Diatonic staff step (C4 = 0, D4 = 1, ...) and accidental (-1, 0, +1) for a MIDI pitch. */
    void spell (int pitch, int& step, int& accidental);

    juce::String toMusicXml (const Score&, const juce::String& title, double bpm);
}
