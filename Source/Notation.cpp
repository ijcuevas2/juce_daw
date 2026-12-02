#include "Notation.h"

namespace Notation
{
static constexpr double grid = 0.25;   // sixteenth notes

std::vector<double> splitDuration (double beats)
{
    static const double values[] = { 6.0, 4.0, 3.0, 2.0, 1.5, 1.0, 0.75, 0.5, 0.375, 0.25 };   // incl. dotted values
    std::vector<double> parts;
    double left = beats;
    while (left > 1.0e-6)
    {
        double v = 0.25;
        for (double c : values) if (c <= left + 1.0e-6) { v = c; break; }
        parts.push_back (v);
        left -= v;
    }
    return parts;
}

void spell (int pitch, int& step, int& accidental)
{
    static const int stepOf[]  = { 0, 0, 1, 1, 2, 3, 3, 4, 4, 5, 5, 6 };
    static const int accOf[]   = { 0, 1, 0, 1, 0, 0, 1, 0, 1, 0, 1, 0 };
    const int octave = pitch / 12 - 5;   // C4 = 60
    step = octave * 7 + stepOf[pitch % 12];
    accidental = accOf[pitch % 12];
}

static void buildStaff (Staff& staff, const std::vector<Note>& notes, const std::vector<Bar>& bars, double length)
{
    // group quantised notes into chords by onset
    std::map<long, std::pair<double, std::vector<int>>> onsets;   // key: onset in grid steps
    for (auto& n : notes)
    {
        const long s = std::lround (n.start / grid);
        const double dur = juce::jmax (grid, std::round (n.length / grid) * grid);
        auto& o = onsets[s];
        o.first = o.first <= 0 ? dur : juce::jmin (o.first, dur);
        o.second.push_back (n.pitch);
    }

    std::vector<Event> raw;
    double cursor = 0;
    for (auto it = onsets.begin(); it != onsets.end(); ++it)
    {
        const double start = it->first * grid;
        if (start >= length) break;
        if (start > cursor + 1.0e-6) raw.push_back ({ cursor, start - cursor, {}, false, 0 });   // rest
        auto next = std::next (it);
        double dur = it->second.first;
        if (next != onsets.end()) dur = juce::jmin (dur, next->first * grid - start);
        dur = juce::jmin (dur, length - start);
        auto pitches = it->second.second;
        std::sort (pitches.begin(), pitches.end());
        pitches.erase (std::unique (pitches.begin(), pitches.end()), pitches.end());
        raw.push_back ({ start, dur, pitches, false, 0 });
        cursor = start + dur;
    }
    if (cursor < length - 1.0e-6) raw.push_back ({ cursor, length - cursor, {}, false, 0 });

    // split at bar lines, then into standard note values (ties between the pieces of a note)
    for (auto& e : raw)
    {
        double s = e.start, remaining = e.duration;
        while (remaining > 1.0e-6)
        {
            int barIdx = 0;
            for (int b = 0; b < (int) bars.size(); ++b) if (bars[(size_t) b].start <= s + 1.0e-6) barIdx = b;
            const double barEnd = bars[(size_t) barIdx].start + bars[(size_t) barIdx].length;
            const double piece = juce::jmin (remaining, barEnd - s);
            auto parts = splitDuration (piece);
            for (size_t k = 0; k < parts.size(); ++k)
            {
                const bool last = k + 1 == parts.size() && piece >= remaining - 1.0e-6;
                staff.events.push_back ({ s, parts[k], e.pitches, ! e.pitches.empty() && ! last, barIdx });
                s += parts[k];
            }
            remaining -= piece;
        }
    }
}

Score build (const Project& p, const Clip& c)
{
    Score score;
    double pos = 0;
    while (pos < c.length - 1.0e-6)
    {
        const auto info = p.barAt (c.start + pos);
        const double len = juce::jmin (info.length, c.length - pos);
        score.bars.push_back ({ pos, len, info.num, info.den });
        pos += len;
    }
    if (score.bars.empty()) score.bars.push_back ({ 0, 4, 4, 4 });

    std::vector<Note> high, low;
    for (auto& n : c.notes)
        if (n.start >= 0 && n.start < c.length)
            (n.pitch >= 60 ? high : low).push_back (n);
    score.treble.treble = true;
    score.bass.treble = false;
    buildStaff (score.treble, high, score.bars, c.length);
    buildStaff (score.bass, low, score.bars, c.length);
    return score;
}

static juce::String noteType (double beats, bool& dotted)
{
    dotted = false;
    struct T { double v; const char* name; bool dot; };
    static const T types[] = { { 6.0, "whole", true }, { 4.0, "whole", false }, { 3.0, "half", true }, { 2.0, "half", false },
                               { 1.5, "quarter", true }, { 1.0, "quarter", false }, { 0.75, "eighth", true }, { 0.5, "eighth", false },
                               { 0.375, "16th", true }, { 0.25, "16th", false } };
    for (auto& t : types) if (std::abs (t.v - beats) < 1.0e-6) { dotted = t.dot; return t.name; }
    return "16th";
}

juce::String toMusicXml (const Score& score, const juce::String& title, double bpm)
{
    constexpr int divisions = 4;   // per quarter note
    juce::XmlElement root ("score-partwise");
    root.setAttribute ("version", "3.1");
    root.createNewChildElement ("work")->createNewChildElement ("work-title")->addTextElement (title);
    auto* partList = root.createNewChildElement ("part-list");
    auto* sp = partList->createNewChildElement ("score-part");
    sp->setAttribute ("id", "P1");
    sp->createNewChildElement ("part-name")->addTextElement (title);
    auto* part = root.createNewChildElement ("part");
    part->setAttribute ("id", "P1");

    static const char* stepNames[] = { "C", "D", "E", "F", "G", "A", "B" };
    for (int b = 0; b < (int) score.bars.size(); ++b)
    {
        auto* measure = part->createNewChildElement ("measure");
        measure->setAttribute ("number", b + 1);
        const auto& bar = score.bars[(size_t) b];
        if (b == 0 || bar.num != score.bars[(size_t) b - 1].num || bar.den != score.bars[(size_t) b - 1].den)
        {
            auto* attr = measure->createNewChildElement ("attributes");
            if (b == 0)
            {
                attr->createNewChildElement ("divisions")->addTextElement (juce::String (divisions));
                attr->createNewChildElement ("key")->createNewChildElement ("fifths")->addTextElement (juce::String (score.fifths));
            }
            auto* time = attr->createNewChildElement ("time");
            time->createNewChildElement ("beats")->addTextElement (juce::String (bar.num));
            time->createNewChildElement ("beat-type")->addTextElement (juce::String (bar.den));
            if (b == 0)
            {
                attr->createNewChildElement ("staves")->addTextElement ("2");
                auto* c1 = attr->createNewChildElement ("clef");
                c1->setAttribute ("number", 1);
                c1->createNewChildElement ("sign")->addTextElement ("G");
                c1->createNewChildElement ("line")->addTextElement ("2");
                auto* c2 = attr->createNewChildElement ("clef");
                c2->setAttribute ("number", 2);
                c2->createNewChildElement ("sign")->addTextElement ("F");
                c2->createNewChildElement ("line")->addTextElement ("4");
                auto* dir = measure->createNewChildElement ("direction");
                dir->createNewChildElement ("sound")->setAttribute ("tempo", juce::String (bpm, 1));
            }
        }

        double barDuration = 0;
        auto writeStaff = [&] (const Staff& staff, int staffNumber)
        {
            double written = 0;
            for (auto& e : staff.events)
            {
                if (e.bar != b) continue;
                bool dotted = false;
                const auto type = noteType (e.duration, dotted);
                const int dur = (int) std::lround (e.duration * divisions);
                written += e.duration;
                if (e.pitches.empty())
                {
                    auto* n = measure->createNewChildElement ("note");
                    n->createNewChildElement ("rest");
                    n->createNewChildElement ("duration")->addTextElement (juce::String (dur));
                    n->createNewChildElement ("voice")->addTextElement (juce::String (staffNumber));
                    n->createNewChildElement ("type")->addTextElement (type);
                    if (dotted) n->createNewChildElement ("dot");
                    n->createNewChildElement ("staff")->addTextElement (juce::String (staffNumber));
                    continue;
                }
                for (size_t k = 0; k < e.pitches.size(); ++k)
                {
                    auto* n = measure->createNewChildElement ("note");
                    if (k > 0) n->createNewChildElement ("chord");
                    int step = 0, acc = 0;
                    spell (e.pitches[k], step, acc);
                    auto* pitch = n->createNewChildElement ("pitch");
                    pitch->createNewChildElement ("step")->addTextElement (stepNames[((step % 7) + 7) % 7]);
                    if (acc != 0) pitch->createNewChildElement ("alter")->addTextElement (juce::String (acc));
                    pitch->createNewChildElement ("octave")->addTextElement (juce::String (e.pitches[k] / 12 - 1));
                    n->createNewChildElement ("duration")->addTextElement (juce::String (dur));
                    if (e.tiedToNext) n->createNewChildElement ("tie")->setAttribute ("type", "start");
                    n->createNewChildElement ("voice")->addTextElement (juce::String (staffNumber));
                    n->createNewChildElement ("type")->addTextElement (type);
                    if (dotted) n->createNewChildElement ("dot");
                    n->createNewChildElement ("staff")->addTextElement (juce::String (staffNumber));
                    if (e.tiedToNext) n->createNewChildElement ("notations")->createNewChildElement ("tied")->setAttribute ("type", "start");
                }
            }
            return written;
        };
        barDuration = writeStaff (score.treble, 1);
        auto* backup = measure->createNewChildElement ("backup");
        backup->createNewChildElement ("duration")->addTextElement (juce::String ((int) std::lround (barDuration * divisions)));
        writeStaff (score.bass, 2);
    }
    return "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n"
           "<!DOCTYPE score-partwise PUBLIC \"-//Recordare//DTD MusicXML 3.1 Partwise//EN\" \"http://www.musicxml.org/dtds/partwise.dtd\">\n"
         + root.toString (juce::XmlElement::TextFormat().withoutHeader());
}
}
