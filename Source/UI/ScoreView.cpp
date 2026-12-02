#include "ScoreView.h"
#include "Dialogs.h"

static constexpr float lineGap = 8.0f;

ScoreView::ScoreView (Daw& d) : daw (d)
{
    setTitle ("Score view");
    title.setFont (juce::FontOptions (13.0f, juce::Font::bold));
    addAndMakeVisible (title);
    exportButton.onClick = [this] { exportMusicXml(); };
    zoomIn.onClick = [this] { pixelsPerBeat = juce::jmin (200.0, pixelsPerBeat * 1.25); rebuild(); };
    zoomOut.onClick = [this] { pixelsPerBeat = juce::jmax (20.0, pixelsPerBeat / 1.25); rebuild(); };
    for (auto* b : { &exportButton, &zoomIn, &zoomOut }) { b->setWantsKeyboardFocus (false); addAndMakeVisible (b); }
    addAndMakeVisible (viewport);
    viewport.setViewedComponent (&canvas, false);
    viewport.setScrollBarThickness (10);
    daw.addChangeListener (this);
    daw.project->addChangeListener (this);
    rebuild();
    startTimerHz (15);
}

ScoreView::~ScoreView()
{
    daw.removeChangeListener (this);
    daw.project->removeChangeListener (this);
}

void ScoreView::changeListenerCallback (juce::ChangeBroadcaster*) { rebuild(); }

void ScoreView::timerCallback()
{
    if (isShowing() && daw.engine->isPlaying()) canvas.repaint();
}

void ScoreView::rebuild()
{
    auto* c = daw.getSelectedClip();
    if (c == nullptr || c->type != Clip::Type::Midi)
    {
        clipId = 0;
        score = {};
        title.setText ("Select a MIDI clip to see it as notation", juce::dontSendNotification);
        canvas.setSize (viewport.getWidth(), viewport.getHeight());
        repaint();
        canvas.repaint();
        return;
    }
    clipId = c->id;
    clipStart = c->start;
    score = Notation::build (*daw.project, *c);
    title.setText ("Score - " + c->name, juce::dontSendNotification);
    canvas.setSize (juce::jmax (viewport.getWidth(), (int) xForBeat (c->length) + 60), juce::jmax (260, viewport.getHeight() - 12));
    canvas.repaint();
}

void ScoreView::resized()
{
    auto r = getLocalBounds();
    auto bar = r.removeFromTop (32).reduced (6, 4);
    title.setBounds (bar.removeFromLeft (360));
    zoomIn.setBounds (bar.removeFromRight (28));
    bar.removeFromRight (4);
    zoomOut.setBounds (bar.removeFromRight (28));
    bar.removeFromRight (10);
    exportButton.setBounds (bar.removeFromRight (150));
    viewport.setBounds (r);
    rebuild();
}

void ScoreView::paint (juce::Graphics& g)
{
    g.fillAll (Theme::background);
    g.setColour (Theme::panel);
    g.fillRect (0, 0, getWidth(), 32);
}

void ScoreView::paintScore (juce::Graphics& g)
{
    g.fillAll (juce::Colour (0xfff7f5ef));   // paper
    if (clipId == 0) return;

    const float trebleTop = 50.0f, bassTop = trebleTop + 4 * lineGap + 70.0f;
    const float lastX = xForBeat (score.bars.empty() ? 4.0 : score.bars.back().start + score.bars.back().length);
    g.setColour (juce::Colours::black);
    for (float top : { trebleTop, bassTop })
        for (int i = 0; i < 5; ++i)
            g.drawHorizontalLine ((int) (top + (float) i * lineGap), 20.0f, lastX);
    g.drawLine (20.0f, trebleTop, 20.0f, bassTop + 4 * lineGap, 2.0f);   // brace line

    g.setFont (juce::FontOptions (30.0f, juce::Font::bold));
    g.drawText ("G", 26, (int) trebleTop - 2, 24, (int) (4 * lineGap) + 6, juce::Justification::centred);
    g.drawText ("F", 26, (int) bassTop - 6, 24, (int) (3 * lineGap), juce::Justification::centred);

    for (size_t b = 0; b < score.bars.size(); ++b)
    {
        const auto& bar = score.bars[b];
        const float x = xForBeat (bar.start + bar.length);
        g.drawLine (x, trebleTop, x, bassTop + 4 * lineGap, b + 1 == score.bars.size() ? 2.5f : 1.0f);
        if (b == 0 || bar.num != score.bars[b - 1].num || bar.den != score.bars[b - 1].den)
        {
            const float tx = xForBeat (bar.start) - (b == 0 ? 20.0f : -4.0f);
            g.setFont (juce::FontOptions (15.0f, juce::Font::bold));
            for (float top : { trebleTop, bassTop })
            {
                g.drawText (juce::String (bar.num), (int) tx, (int) top - 1, 16, (int) (2 * lineGap) + 2, juce::Justification::centred);
                g.drawText (juce::String (bar.den), (int) tx, (int) (top + 2 * lineGap) - 1, 16, (int) (2 * lineGap) + 2, juce::Justification::centred);
            }
        }
        g.setFont (juce::FontOptions (10.0f));
        g.drawText (juce::String ((int) b + 1), (int) xForBeat (bar.start) + 2, (int) trebleTop - 18, 30, 12, juce::Justification::left);
    }

    drawStaff (g, score.treble, trebleTop);
    drawStaff (g, score.bass, bassTop);

    const double rel = daw.engine->getPosition() - clipStart;
    if (rel >= 0 && ! score.bars.empty() && rel <= score.bars.back().start + score.bars.back().length)
    {
        g.setColour (Theme::accent.withAlpha (0.6f));
        g.drawVerticalLine ((int) xForBeat (rel), trebleTop - 20, bassTop + 4 * lineGap + 20);
    }
}

void ScoreView::drawStaff (juce::Graphics& g, const Notation::Staff& staff, float top)
{
    // treble: bottom line E4 = step 2; bass: bottom line G2 = step -10
    const int bottomStep = staff.treble ? 2 : -10;
    const float bottomY = top + 4 * lineGap;
    auto yForStep = [&] (int step) { return bottomY - (float) (step - bottomStep) * lineGap * 0.5f; };
    const int middleStep = bottomStep + 4;

    for (size_t i = 0; i < staff.events.size(); ++i)
    {
        const auto& e = staff.events[i];
        const float x = xForBeat (e.start) + 10.0f;
        const bool dotted = std::abs (e.duration - 0.375) < 1e-6 || std::abs (e.duration - 0.75) < 1e-6
                            || std::abs (e.duration - 1.5) < 1e-6 || std::abs (e.duration - 3.0) < 1e-6 || std::abs (e.duration - 6.0) < 1e-6;
        const double base = dotted ? e.duration / 1.5 : e.duration;

        if (e.pitches.empty())
        {
            const float cy = top + 2 * lineGap;
            g.setColour (juce::Colours::black);
            if (base >= 4.0)      g.fillRect (x - 5, top + lineGap, 10.0f, lineGap * 0.5f);
            else if (base >= 2.0) g.fillRect (x - 5, cy - lineGap * 0.5f, 10.0f, lineGap * 0.5f);
            else if (base >= 1.0)
            {
                juce::Path z;
                z.startNewSubPath (x - 2, cy - 10); z.lineTo (x + 3, cy - 4); z.lineTo (x - 3, cy + 1); z.lineTo (x + 3, cy + 8);
                g.strokePath (z, juce::PathStrokeType (2.2f));
            }
            else
            {
                g.drawLine (x + 3, cy - 6, x - 2, cy + 8, 1.6f);
                g.fillEllipse (x - 4, cy - 7, 4, 4);
                if (base < 0.5) g.fillEllipse (x - 5, cy - 1, 4, 4);
            }
            if (dotted) g.fillEllipse (x + 7, cy - 2, 3, 3);
            continue;
        }

        int lo = 1000, hi = -1000;
        for (int p : e.pitches)
        {
            int step = 0, acc = 0;
            Notation::spell (p, step, acc);
            lo = juce::jmin (lo, step);
            hi = juce::jmax (hi, step);
            const float y = yForStep (step);
            g.setColour (juce::Colours::black);
            // ledger lines
            for (int s = bottomStep - 2; s >= step; s -= 2) g.drawHorizontalLine ((int) yForStep (s), x - 8, x + 8);
            for (int s = bottomStep + 10; s <= step; s += 2) g.drawHorizontalLine ((int) yForStep (s), x - 8, x + 8);
            auto head = juce::Rectangle<float> (x - 5.0f, y - 3.6f, 10.0f, 7.2f);
            if (base >= 2.0) g.drawEllipse (head, 1.6f); else g.fillEllipse (head);
            if (acc != 0)
            {
                g.setFont (juce::FontOptions (13.0f, juce::Font::bold));
                g.drawText (acc > 0 ? "#" : "b", (int) x - 18, (int) y - 8, 10, 16, juce::Justification::centred);
            }
            if (dotted) g.fillEllipse (x + 8, y - 2, 3, 3);
        }

        if (base < 4.0)
        {
            const bool up = (lo + hi) / 2 < middleStep;
            const float sx = up ? x + 4.5f : x - 4.5f;
            const float y0 = yForStep (up ? lo : hi), y1 = yForStep (up ? hi : lo) + (up ? -26.0f : 26.0f);
            g.drawLine (sx, y0, sx, y1, 1.2f);
            const int numFlags = base < 0.5 - 1e-6 ? 2 : base < 1.0 - 1e-6 ? 1 : 0;
            for (int f = 0; f < numFlags; ++f)
            {
                const float fy = y1 + (up ? 1.0f : -1.0f) * (float) f * 6.0f;
                g.drawLine (sx, fy, sx + 7, fy + (up ? 8.0f : -8.0f), 1.6f);
            }
        }

        if (e.tiedToNext && i + 1 < staff.events.size())
        {
            const float x2 = xForBeat (staff.events[i + 1].start) + 10.0f;
            int step = 0, acc = 0;
            Notation::spell (e.pitches.front(), step, acc);
            const float y = yForStep (step) + 6.0f;
            juce::Path tie;
            tie.startNewSubPath (x + 4, y);
            tie.quadraticTo ((x + x2) * 0.5f, y + 7, x2 - 4, y);
            g.strokePath (tie, juce::PathStrokeType (1.2f));
        }
    }
}

void ScoreView::exportMusicXml()
{
    auto* c = daw.project->findClip (clipId);
    if (c == nullptr) return;
    chooser = std::make_unique<juce::FileChooser> ("Export MusicXML",
        juce::File::getSpecialLocation (juce::File::userDocumentsDirectory).getChildFile (c->name + ".musicxml"), "*.musicxml;*.xml");
    chooser->launchAsync (juce::FileBrowserComponent::saveMode | juce::FileBrowserComponent::warnAboutOverwriting, [this] (const juce::FileChooser& fc)
    {
        auto f = fc.getResult();
        auto* cl = daw.project->findClip (clipId);
        if (f == juce::File() || cl == nullptr) return;
        if (! f.replaceWithText (Notation::toMusicXml (Notation::build (*daw.project, *cl), cl->name, daw.project->bpmAt (cl->start))))
            Dialogs::warn ("MusicXML", "Could not write " + f.getFullPathName());
    });
}
