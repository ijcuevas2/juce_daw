#include "MixerView.h"

static double gainToDb (float g)   { return juce::Decibels::gainToDecibels ((double) g, -60.0); }
static float  dbToGain (double db) { return db <= -59.9 ? 0.0f : (float) juce::Decibels::decibelsToGain (db); }

//==============================================================================
void LevelMeter::tick (float l, float r)
{
    shownL = juce::jmax (l, shownL * 0.86f);
    shownR = juce::jmax (r, shownR * 0.86f);
    if (shownL > holdL || shownR > holdR || ++holdCounter > 45)
    {
        holdL = shownL; holdR = shownR; holdCounter = 0;
    }
    repaint();
}

void LevelMeter::paint (juce::Graphics& g)
{
    auto r = getLocalBounds().toFloat();
    g.setColour (juce::Colour (0xff111316));
    g.fillRoundedRectangle (r, 2.0f);

    auto toY = [&r] (float level)
    {
        const double db = juce::Decibels::gainToDecibels ((double) level, -60.0);
        return r.getBottom() - (float) juce::jmap (db, -60.0, 6.0, 0.0, (double) r.getHeight());
    };

    auto drawBar = [&] (juce::Rectangle<float> bar, float level, float hold)
    {
        const float y = toY (level);
        juce::ColourGradient grad (juce::Colour (0xffe0484f), bar.getX(), toY (1.0f),
                                   juce::Colour (0xff4fd17a), bar.getX(), bar.getBottom(), false);
        grad.addColour (0.25, juce::Colour (0xffe0c94f));
        g.setGradientFill (grad);
        g.fillRect (bar.withTop (y));
        g.setColour (hold >= 1.0f ? juce::Colour (0xffe0484f) : Theme::text);
        g.fillRect (bar.getX(), toY (hold), bar.getWidth(), 1.5f);
    };

    auto inner = r.reduced (2.0f);
    const float w = (inner.getWidth() - 2.0f) * 0.5f;
    drawBar (inner.withWidth (w), shownL, holdL);
    drawBar (inner.withTrimmedLeft (w + 2.0f), shownR, holdR);

    g.setColour (Theme::textDim.withAlpha (0.4f));
    g.drawHorizontalLine ((int) toY (1.0f), r.getX(), r.getRight());
}

//==============================================================================
SpectrumAnalyser::SpectrumAnalyser (AudioEngine& e) : engine (e)
{
    setTitle ("Spectrum analyser");
    smoothed.fill (-100.0f);
}

void SpectrumAnalyser::tick()
{
    float incoming[AnalyserFifo::size];
    const int n = engine.analyser.pull (incoming, AnalyserFifo::size);
    for (int i = 0; i < n; ++i)
    {
        ring[(size_t) ringPos] = incoming[i];
        ringPos = (ringPos + 1) % size;
    }
    if (n == 0 && ! isShowing()) return;

    for (int i = 0; i < size; ++i) work[(size_t) i] = ring[(size_t) ((ringPos + i) % size)];
    std::fill (work.begin() + size, work.end(), 0.0f);
    window.multiplyWithWindowingTable (work.data(), (size_t) size);
    fft.performFrequencyOnlyForwardTransform (work.data());
    for (int i = 0; i < size / 2; ++i)
    {
        const float db = juce::Decibels::gainToDecibels (work[(size_t) i] / (float) size * 4.0f, -100.0f);
        smoothed[(size_t) i] = db > smoothed[(size_t) i] ? db : smoothed[(size_t) i] * 0.85f + db * 0.15f;
    }
    repaint();
}

void SpectrumAnalyser::paint (juce::Graphics& g)
{
    auto r = getLocalBounds().toFloat();
    g.setColour (juce::Colour (0xff111316));
    g.fillRoundedRectangle (r, 3.0f);
    const double sr = engine.getSampleRate() > 0 ? engine.getSampleRate() : 44100.0;

    g.setColour (Theme::textDim.withAlpha (0.25f));
    g.setFont (juce::FontOptions (9.0f));
    for (double f : { 100.0, 1000.0, 10000.0 })
    {
        const float x = r.getX() + r.getWidth() * (float) (std::log (f / 20.0) / std::log (20000.0 / 20.0));
        g.drawVerticalLine ((int) x, r.getY(), r.getBottom());
        g.drawText (f >= 1000 ? juce::String ((int) (f / 1000)) + "k" : juce::String ((int) f), (int) x + 2, (int) r.getBottom() - 11, 30, 10, juce::Justification::left);
    }

    juce::Path p;
    bool started = false;
    for (int x = 0; x < (int) r.getWidth(); ++x)
    {
        const double f = 20.0 * std::pow (1000.0, (double) x / r.getWidth());
        const int bin = juce::jlimit (1, size / 2 - 1, (int) (f / sr * size));
        const float y = juce::jmap (smoothed[(size_t) bin], -90.0f, 0.0f, r.getBottom(), r.getY());
        if (! started) { p.startNewSubPath (r.getX() + (float) x, y); started = true; }
        else p.lineTo (r.getX() + (float) x, y);
    }
    juce::Path fill (p);
    fill.lineTo (r.getRight(), r.getBottom());
    fill.lineTo (r.getX(), r.getBottom());
    fill.closeSubPath();
    g.setColour (Theme::accent.withAlpha (0.2f));
    g.fillPath (fill);
    g.setColour (Theme::accent);
    g.strokePath (p, juce::PathStrokeType (1.2f));
}

//==============================================================================
ChannelStrip::SendControl::SendControl (Daw& d, juce::uint32 t, juce::uint32 b) : daw (d), trackId (t), bus (b)
{
    level.setRange (0.0, 1.0);
    level.setWantsKeyboardFocus (false);
    level.onDragStart = [this]
    {
        daw.snapshot ("Send Level");
        if (auto* tr = daw.project->findTrack (trackId)) daw.paramTouched (*tr, "send." + juce::String (bus), (float) level.getValue(), 1);
    };
    level.onDragEnd = [this] { if (auto* tr = daw.project->findTrack (trackId)) daw.paramTouched (*tr, "send." + juce::String (bus), (float) level.getValue(), 2); };
    level.onValueChange = [this]
    {
        if (auto* tr = daw.project->findTrack (trackId))
            if (auto* s = tr->findSend (bus))
            {
                s->level = (float) level.getValue();
                daw.paramTouched (*tr, "send." + juce::String (bus), (float) level.getValue(), 0);
            }
    };
    pre.setClickingTogglesState (true);
    pre.setTooltip ("Pre-fader send");
    pre.onClick = [this]
    {
        if (auto* tr = daw.project->findTrack (trackId))
            if (auto* s = tr->findSend (bus)) s->preFader = pre.getToggleState();
    };
    remove.onClick = [this]
    {
        if (auto* tr = daw.project->findTrack (trackId))
        {
            daw.snapshot ("Remove Send");
            const auto busId = bus;
            juce::MessageManager::callAsync ([&d = daw, id = tr->id, busId] { if (auto* t2 = d.project->findTrack (id)) d.project->removeSend (*t2, busId); });
        }
    };
    for (juce::Component* c : { (juce::Component*) &level, (juce::Component*) &pre, (juce::Component*) &remove })
    {
        c->setWantsKeyboardFocus (false);
        addAndMakeVisible (c);
    }
    refresh();
}

void ChannelStrip::SendControl::refresh()
{
    if (auto* tr = daw.project->findTrack (trackId))
        if (auto* s = tr->findSend (bus))
        {
            if (! level.isMouseButtonDown()) level.setValue (s->level.load(), juce::dontSendNotification);
            pre.setToggleState (s->preFader.load(), juce::dontSendNotification);
        }
    repaint();
}

void ChannelStrip::SendControl::paint (juce::Graphics& g)
{
    auto* b = daw.project->findTrack (bus);
    g.setColour (Theme::textDim);
    g.setFont (juce::FontOptions (10.0f));
    g.drawText (b != nullptr ? b->name : juce::String ("?"), 0, 0, getWidth() - 44, 11, juce::Justification::centredLeft, true);
}

void ChannelStrip::SendControl::resized()
{
    auto r = getLocalBounds();
    auto top = r.removeFromTop (11);
    remove.setBounds (top.removeFromRight (16));
    pre.setBounds (top.removeFromRight (26));
    level.setBounds (r);
}

//==============================================================================
ChannelStrip::ChannelStrip (Daw& d, juce::uint32 id) : trackId (id), daw (d)
{
    addAndMakeVisible (meter);

    fader.setRange (-60.0, 6.0, 0.1);
    fader.setSkewFactorFromMidPoint (-12.0);
    fader.setDoubleClickReturnValue (true, 0.0);
    fader.setTextValueSuffix (" dB");
    fader.setTextBoxStyle (juce::Slider::TextBoxBelow, false, 70, 18);
    fader.setWantsKeyboardFocus (false);
    fader.onDragStart = [this]
    {
        daw.snapshot ("Fader");
        if (auto* t = daw.project->findTrack (trackId)) daw.paramTouched (*t, "vol", t->volume.load() / 1.5f, 1);
    };
    fader.onDragEnd = [this] { if (auto* t = daw.project->findTrack (trackId)) daw.paramTouched (*t, "vol", t->volume.load() / 1.5f, 2); };
    fader.onValueChange = [this]
    {
        const float g = dbToGain (fader.getValue());
        if (trackId == 0) daw.project->masterVolume = g;
        else if (auto* t = daw.project->findTrack (trackId))
        {
            t->volume = juce::jmin (1.5f, g);
            daw.paramTouched (*t, "vol", t->volume.load() / 1.5f, 0);
        }
    };
    addAndMakeVisible (fader);

    if (trackId != 0)
    {
        pan.setRange (-1.0, 1.0, 0.01);
        pan.setDoubleClickReturnValue (true, 0.0);
        pan.setTooltip ("Pan");
        pan.setWantsKeyboardFocus (false);
        pan.onDragStart = [this]
        {
            daw.snapshot ("Pan");
            if (auto* t = daw.project->findTrack (trackId)) daw.paramTouched (*t, "pan", (float) (pan.getValue() + 1.0) * 0.5f, 1);
        };
        pan.onDragEnd = [this] { if (auto* t = daw.project->findTrack (trackId)) daw.paramTouched (*t, "pan", (float) (pan.getValue() + 1.0) * 0.5f, 2); };
        pan.onValueChange = [this]
        {
            if (auto* t = daw.project->findTrack (trackId))
            {
                t->pan = (float) pan.getValue();
                daw.paramTouched (*t, "pan", (float) (pan.getValue() + 1.0) * 0.5f, 0);
            }
        };
        addAndMakeVisible (pan);

        for (auto* b : { &muteButton, &soloButton })
        {
            b->setClickingTogglesState (true);
            b->setWantsKeyboardFocus (false);
            addAndMakeVisible (b);
        }
        muteButton.setColour (juce::TextButton::buttonOnColourId, juce::Colour (0xffe0a84f));
        soloButton.setColour (juce::TextButton::buttonOnColourId, juce::Colour (0xff4fd17a));
        muteButton.onClick = [this] { if (auto* t = daw.project->findTrack (trackId)) { t->mute = muteButton.getToggleState(); daw.project->changed(); } };
        soloButton.onClick = [this] { if (auto* t = daw.project->findTrack (trackId)) { t->solo = soloButton.getToggleState(); daw.project->changed(); } };

        output.setTooltip ("Output routing");
        output.setWantsKeyboardFocus (false);
        output.onChange = [this]
        {
            auto* t = daw.project->findTrack (trackId);
            const int i = output.getSelectedItemIndex();
            if (t == nullptr || ! juce::isPositiveAndBelow (i, (int) outputIds.size()) || t->output.load() == outputIds[(size_t) i]) return;
            daw.snapshot ("Route Track");
            if (! daw.project->setOutput (*t, outputIds[(size_t) i]))
                rebuildOutputs();
        };
        addAndMakeVisible (output);

        addSend.setWantsKeyboardFocus (false);
        addSend.setTooltip ("Send to a bus");
        addSend.onClick = [this]
        {
            auto* t = daw.project->findTrack (trackId);
            if (t == nullptr) return;
            juce::PopupMenu m;
            auto buses = daw.project->getBuses();
            for (int i = 0; i < (int) buses.size(); ++i)
                if (buses[(size_t) i] != t)
                    m.addItem (i + 1, buses[(size_t) i]->name, t->findSend (buses[(size_t) i]->id) == nullptr && ! daw.project->wouldCreateCycle (t->id, buses[(size_t) i]->id));
            if (buses.empty()) m.addItem (-1, "(add a bus track first: Track > Add Bus Track)", false);
            m.showMenuAsync (juce::PopupMenu::Options().withTargetComponent (&addSend), [this, buses] (int r)
            {
                if (r <= 0) return;
                if (auto* tr = daw.project->findTrack (trackId))
                {
                    daw.snapshot ("Add Send");
                    daw.project->addSend (*tr, buses[(size_t) r - 1]->id);
                }
            });
        };
        addAndMakeVisible (addSend);
    }
    else
    {
        analyser = std::make_unique<SpectrumAnalyser> (*daw.engine);
        addAndMakeVisible (*analyser);
        limiterOn.setTooltip ("Brick-wall limiter on the master output");
        limiterOn.onClick = [this] { daw.project->master.limiterOn = limiterOn.getToggleState(); };
        addAndMakeVisible (limiterOn);
        ceiling.setRange (-12.0, 0.0, 0.1);
        ceiling.setTextValueSuffix (" dB");
        ceiling.setTextBoxStyle (juce::Slider::TextBoxRight, false, 58, 18);
        ceiling.setTooltip ("Limiter ceiling");
        ceiling.onValueChange = [this] { daw.project->master.ceilingDb = (float) ceiling.getValue(); };
        addAndMakeVisible (ceiling);
        resetLoudness.setTooltip ("Reset the integrated loudness measurement");
        resetLoudness.onClick = [this] { daw.engine->loudness.resetIntegrated(); };
        addAndMakeVisible (resetLoudness);
    }
    refresh();
}

void ChannelStrip::rebuildOutputs()
{
    auto* t = daw.project->findTrack (trackId);
    if (t == nullptr) return;
    output.clear (juce::dontSendNotification);
    outputIds = { 0 };
    output.addItem ("> Master", 1);
    for (auto* b : daw.project->getBuses())
    {
        if (b == t) continue;
        outputIds.push_back (b->id);
        output.addItem ("> " + b->name, (int) outputIds.size());
        output.setItemEnabled ((int) outputIds.size(), ! daw.project->wouldCreateCycle (t->id, b->id));
    }
    const auto it = std::find (outputIds.begin(), outputIds.end(), t->output.load());
    output.setSelectedItemIndex (it != outputIds.end() ? (int) (it - outputIds.begin()) : 0, juce::dontSendNotification);
}

void ChannelStrip::rebuildSends()
{
    auto* t = daw.project->findTrack (trackId);
    if (t == nullptr) return;
    bool same = sends.size() == (int) t->sends.size();
    for (int i = 0; same && i < sends.size(); ++i) same = sends[i]->bus == t->sends[(size_t) i]->bus;
    if (! same)
    {
        sends.clear();
        for (auto& s : t->sends)
            addAndMakeVisible (sends.add (new SendControl (daw, trackId, s->bus)));
        resized();
    }
    for (auto* s : sends) s->refresh();
}

void ChannelStrip::refresh()
{
    float vol = daw.project->masterVolume.load();
    if (trackId != 0)
    {
        auto* t = daw.project->findTrack (trackId);
        if (t == nullptr) return;
        vol = t->volume.load();
        if (! pan.isMouseButtonDown()) pan.setValue (t->pan.load(), juce::dontSendNotification);
        muteButton.setToggleState (t->mute.load(), juce::dontSendNotification);
        soloButton.setToggleState (t->solo.load(), juce::dontSendNotification);
        rebuildOutputs();
        rebuildSends();
    }
    else
    {
        limiterOn.setToggleState (daw.project->master.limiterOn.load(), juce::dontSendNotification);
        if (! ceiling.isMouseButtonDown()) ceiling.setValue (daw.project->master.ceilingDb.load(), juce::dontSendNotification);
    }
    if (! fader.isMouseButtonDown())
        fader.setValue (gainToDb (vol), juce::dontSendNotification);
    repaint();
}

void ChannelStrip::paint (juce::Graphics& g)
{
    const bool isMaster = trackId == 0;
    auto* t = isMaster ? nullptr : daw.project->findTrack (trackId);
    const bool selected = t != nullptr && daw.selectedTrack == trackId;

    g.setColour (selected ? Theme::panelLight : (t != nullptr && t->isBus() ? Theme::panel.brighter (0.04f) : Theme::panel));
    g.fillRoundedRectangle (getLocalBounds().toFloat().reduced (2.0f), 4.0f);

    const auto colour = isMaster ? Theme::accent : (t != nullptr ? t->colour : Theme::textDim);
    g.setColour (colour);
    g.fillRect (getLocalBounds().reduced (2).removeFromTop (4));

    g.setColour (Theme::text);
    g.setFont (juce::FontOptions (12.0f, juce::Font::bold));
    juce::String title = isMaster ? juce::String ("MASTER") : (t != nullptr ? t->name : juce::String());
    if (t != nullptr && t->isBus()) title = "[" + title + "]";
    g.drawFittedText (title, getLocalBounds().reduced (6, 0).removeFromTop (26).withTrimmedTop (6), juce::Justification::centred, 1);

    if (isMaster)
    {
        auto& e = *daw.engine;
        g.setFont (juce::FontOptions (11.0f));
        g.setColour (Theme::textDim);
        auto la = loudnessArea;
        auto line = [&] (const juce::String& k, float v)
        {
            auto row = la.removeFromTop (15);
            g.setColour (Theme::textDim);
            g.drawText (k, row.removeFromLeft (70), juce::Justification::centredLeft);
            g.setColour (Theme::text);
            g.drawText (v <= -69.9f ? juce::String ("-inf") : juce::String (v, 1) + " LUFS", row, juce::Justification::centredLeft);
        };
        line ("Momentary", e.loudness.momentary.load());
        line ("Short-term", e.loudness.shortTerm.load());
        line ("Integrated", e.loudness.integrated.load());
        auto row = la.removeFromTop (15);
        g.setColour (Theme::textDim);
        g.drawText ("Limiter GR", row.removeFromLeft (70), juce::Justification::centredLeft);
        g.setColour (Theme::text);
        g.drawText (juce::String (e.limiterReduction.load(), 1) + " dB", row, juce::Justification::centredLeft);
        row = la.removeFromTop (15);
        g.setColour (Theme::textDim);
        g.drawText ("PDC", row.removeFromLeft (70), juce::Justification::centredLeft);
        g.setColour (Theme::text);
        g.drawText (juce::String (e.getTotalLatencySamples()) + " smp", row, juce::Justification::centredLeft);
    }
    else if (t != nullptr && t->fxParams.compOn.load())
    {
        g.setColour (Theme::loop);
        g.setFont (juce::FontOptions (10.0f));
        g.drawText ("GR " + juce::String (t->fxParams.compGainReduction.load(), 1), getWidth() - 46, getHeight() - 20, 42, 14, juce::Justification::centredRight);
    }
}

void ChannelStrip::resized()
{
    auto r = getLocalBounds().reduced (6, 4);
    r.removeFromTop (24);
    if (trackId != 0)
    {
        output.setBounds (r.removeFromTop (20));
        r.removeFromTop (4);
        for (auto* s : sends) { s->setBounds (r.removeFromTop (28)); }
        addSend.setBounds (r.removeFromTop (18));
        r.removeFromTop (4);
        pan.setBounds (r.removeFromTop (34).withSizeKeepingCentre (34, 34));
        auto row = r.removeFromTop (22);
        muteButton.setBounds (row.removeFromLeft (row.getWidth() / 2).reduced (2, 0));
        soloButton.setBounds (row.reduced (2, 0));
        r.removeFromTop (4);
        auto meterArea = r.removeFromRight (16);
        meter.setBounds (meterArea.withTrimmedBottom (22));
        fader.setBounds (r);
    }
    else
    {
        auto left = r.removeFromLeft (r.getWidth() - 80);
        analyser->setBounds (left.removeFromTop (juce::jmin (110, left.getHeight() / 3)));
        left.removeFromTop (6);
        limiterOn.setBounds (left.removeFromTop (22));
        ceiling.setBounds (left.removeFromTop (22));
        left.removeFromTop (6);
        loudnessArea = left.removeFromTop (78);
        resetLoudness.setBounds (left.removeFromTop (20).withWidth (60));
        r.removeFromLeft (6);
        auto meterArea = r.removeFromRight (16);
        meter.setBounds (meterArea.withTrimmedBottom (22));
        fader.setBounds (r);
    }
}

void ChannelStrip::tick()
{
    if (trackId == 0)
    {
        meter.tick (daw.project->masterMeterL.exchange (0.0f), daw.project->masterMeterR.exchange (0.0f));
        if (analyser) analyser->tick();
        daw.engine->limiterReduction = daw.engine->limiterReduction.load() * 0.9f;
        repaint (loudnessArea);
    }
    else if (auto* t = daw.project->findTrack (trackId))
        meter.tick (t->meterL.exchange (0.0f), t->meterR.exchange (0.0f));
}

void ChannelStrip::mouseDown (const juce::MouseEvent&)
{
    if (trackId != 0)
        daw.selectTrack (trackId);
}

//==============================================================================
MixerView::MixerView (Daw& d) : daw (d), master (d, 0)
{
    addAndMakeVisible (viewport);
    viewport.setViewedComponent (&stripHolder, false);
    viewport.setScrollBarsShown (false, true);
    viewport.setScrollBarThickness (10);
    addAndMakeVisible (master);

    daw.addChangeListener (this);
    daw.project->addChangeListener (this);
    rebuild();
    startTimerHz (30);
}

MixerView::~MixerView()
{
    daw.removeChangeListener (this);
    daw.project->removeChangeListener (this);
}

void MixerView::paint (juce::Graphics& g)
{
    g.fillAll (Theme::background);
    if (strips.isEmpty())
    {
        g.setColour (Theme::textDim);
        g.setFont (juce::FontOptions (14.0f));
        g.drawText ("Add tracks to see their channel strips", viewport.getBounds(), juce::Justification::centred);
    }
}

void MixerView::resized()
{
    auto r = getLocalBounds();
    master.setBounds (r.removeFromRight (masterWidth + 10).withTrimmedLeft (10));
    viewport.setBounds (r);
    stripHolder.setSize (juce::jmax (r.getWidth(), strips.size() * stripWidth), r.getHeight() - (strips.size() * stripWidth > r.getWidth() ? 10 : 0));
    for (int i = 0; i < strips.size(); ++i)
        strips[i]->setBounds (i * stripWidth, 0, stripWidth, stripHolder.getHeight());
}

void MixerView::rebuild()
{
    auto& tracks = daw.project->tracks;
    bool same = strips.size() == (int) tracks.size();
    for (int i = 0; same && i < strips.size(); ++i)
        same = strips[i]->trackId == tracks[(size_t) i]->id;

    if (! same)
    {
        strips.clear();
        for (auto& t : tracks)
            stripHolder.addAndMakeVisible (strips.add (new ChannelStrip (daw, t->id)));
        resized();
        repaint();
    }
    for (auto* s : strips) s->refresh();
    master.refresh();
}

void MixerView::changeListenerCallback (juce::ChangeBroadcaster*)
{
    rebuild();
}

void MixerView::timerCallback()
{
    if (! isShowing()) return;
    for (auto* s : strips) s->tick();
    master.tick();
}
