#include "TransportBar.h"

TransportButton::TransportButton (Icon i, const juce::String& tip) : juce::Button (tip), icon (i)
{
    setTooltip (tip);
    setWantsKeyboardFocus (false);
}

void TransportButton::paintButton (juce::Graphics& g, bool highlighted, bool down)
{
    auto r = getLocalBounds().toFloat().reduced (1.0f);
    const bool on = getToggleState();
    g.setColour (on ? onColour.withAlpha (0.25f) : (highlighted ? Theme::panelLight.brighter (0.1f) : Theme::panelLight));
    g.fillRoundedRectangle (r, 4.0f);
    if (down) { g.setColour (juce::Colours::black.withAlpha (0.2f)); g.fillRoundedRectangle (r, 4.0f); }

    const auto c = r.getCentre();
    const float s = juce::jmin (r.getWidth(), r.getHeight()) * 0.28f;
    g.setColour (on ? onColour : Theme::text);
    juce::Path p;

    switch (icon)
    {
        case Icon::ToStart:
            g.fillRect (c.x - s, c.y - s, s * 0.3f, s * 2.0f);
            p.addTriangle (c.x + s, c.y - s, c.x + s, c.y + s, c.x - s * 0.6f, c.y);
            g.fillPath (p);
            break;
        case Icon::Play:
            if (on)
            {
                g.fillRect (c.x - s * 0.8f, c.y - s, s * 0.55f, s * 2.0f);
                g.fillRect (c.x + s * 0.25f, c.y - s, s * 0.55f, s * 2.0f);
            }
            else
            {
                p.addTriangle (c.x - s * 0.8f, c.y - s, c.x - s * 0.8f, c.y + s, c.x + s, c.y);
                g.fillPath (p);
            }
            break;
        case Icon::Stop:
            g.fillRect (c.x - s * 0.85f, c.y - s * 0.85f, s * 1.7f, s * 1.7f);
            break;
        case Icon::Record:
            g.setColour (on ? Theme::record : Theme::record.withAlpha (0.75f));
            g.fillEllipse (c.x - s, c.y - s, s * 2.0f, s * 2.0f);
            break;
        case Icon::Loop:
            p.addCentredArc (c.x, c.y, s, s * 0.75f, 0.0f, 0.5f, juce::MathConstants<float>::twoPi - 0.5f, true);
            g.strokePath (p, juce::PathStrokeType (2.0f));
            {
                juce::Path head;
                const float hx = c.x + std::sin (0.5f) * s, hy = c.y - std::cos (0.5f) * s * 0.75f;
                head.addTriangle (hx - 1, hy - 4.5f, hx - 1, hy + 4.5f, hx + 5.5f, hy);
                g.fillPath (head);
            }
            break;
        case Icon::Metronome:
            p.addTriangle (c.x - s * 0.8f, c.y + s, c.x + s * 0.8f, c.y + s, c.x, c.y - s);
            g.strokePath (p, juce::PathStrokeType (1.6f));
            g.drawLine (c.x, c.y + s * 0.6f, c.x + s * 0.7f, c.y - s * 0.8f, 1.6f);
            break;
        case Icon::Punch:
            g.drawLine (c.x - s, c.y - s, c.x - s, c.y + s, 1.8f);
            g.drawLine (c.x + s, c.y - s, c.x + s, c.y + s, 1.8f);
            g.fillEllipse (c.x - s * 0.45f, c.y - s * 0.45f, s * 0.9f, s * 0.9f);
            break;
        case Icon::Follow:
            g.drawLine (c.x - s * 0.3f, c.y - s, c.x - s * 0.3f, c.y + s, 1.6f);
            p.addTriangle (c.x + s * 0.1f, c.y - s * 0.5f, c.x + s * 0.1f, c.y + s * 0.5f, c.x + s, c.y);
            g.fillPath (p);
            break;
    }
}

//==============================================================================
TransportBar::TransportBar (Daw& d) : daw (d)
{
    for (auto* b : { &toStart, &play, &stop, &record, &loop, &metro, &punch, &follow })
        addAndMakeVisible (b);

    record.onColour = Theme::record;
    loop.onColour = Theme::loop;
    punch.onColour = Theme::record;
    punch.onClick  = [this] { daw.engine->punchEnabled = ! daw.engine->punchEnabled.load(); if (daw.engine->punchEnabled.load()) daw.project->loopEnabled = true; daw.project->changed(); };
    follow.onClick = [this]
    {
        daw.followPlayhead = ! daw.followPlayhead;
        if (auto* s2 = daw.properties.getUserSettings()) s2->setValue ("followPlayhead", daw.followPlayhead);
    };
    countIn.addItemList ({ "No count-in", "Count-in 1 bar", "Count-in 2 bars" }, 1);
    countIn.setSelectedItemIndex (0, juce::dontSendNotification);
    countIn.setWantsKeyboardFocus (false);
    countIn.setTooltip ("Metronome count-in before recording starts");
    countIn.onChange = [this] { daw.engine->countInBars = countIn.getSelectedItemIndex(); };
    addAndMakeVisible (countIn);

    linkButton.setClickingTogglesState (true);
    linkButton.setWantsKeyboardFocus (false);
    linkButton.setTooltip ("Ableton Link: share tempo, beat phase and start/stop with other apps on the network");
    linkButton.setColour (juce::TextButton::buttonOnColourId, Theme::accent.darker (0.2f));
    linkButton.onClick = [this] { daw.engine->enableLink (linkButton.getToggleState()); };
    if (daw.engine->isLinkAvailable()) addAndMakeVisible (linkButton);

    toStart.onClick = [this] { daw.engine->setPosition (0.0); };
    play.onClick    = [this] { daw.engine->togglePlay(); };
    stop.onClick    = [this] { daw.engine->stop(); };
    record.onClick  = [this] { daw.engine->toggleRecord(); };
    loop.onClick    = [this] { daw.project->loopEnabled = ! daw.project->loopEnabled.load(); daw.project->changed(); };
    metro.onClick   = [this] { daw.engine->metronomeOn = ! daw.engine->metronomeOn.load(); };

    bpm.setRange (20.0, 300.0, 0.1);
    bpm.setValue (daw.project->bpm.load(), juce::dontSendNotification);
    bpm.setTextBoxStyle (juce::Slider::TextBoxLeft, false, 64, 24);
    bpm.setIncDecButtonsMode (juce::Slider::incDecButtonsDraggable_Vertical);
    bpm.setTooltip ("Tempo - drag the arrows up/down, or click the number to type");
    bpm.setWantsKeyboardFocus (false);
    bpm.onDragStart = [this] { daw.snapshot ("Tempo"); };
    bpm.onValueChange = [this] { daw.project->bpm = bpm.getValue(); daw.project->tempoChanged(); };
    addAndMakeVisible (bpm);

    for (auto* l : { &bpmLabel, &gridLabel })
    {
        l->setColour (juce::Label::textColourId, Theme::textDim);
        l->setJustificationType (juce::Justification::centredRight);
        addAndMakeVisible (l);
    }

    grid.addItem ("Bar", 1);
    grid.addItem ("1/2", 2);
    grid.addItem ("Beat", 3);
    grid.addItem ("1/8", 4);
    grid.addItem ("1/16", 5);
    grid.addItem ("1/32", 6);
    grid.addItem ("1/8T", 8);
    grid.addItem ("1/16T", 9);
    grid.addItem ("Off", 7);
    grid.setSelectedId (3, juce::dontSendNotification);
    grid.setWantsKeyboardFocus (false);
    grid.setTooltip ("Snap grid (hold Alt while dragging to bypass)");
    grid.onChange = [this]
    {
        static const double values[] = { 4.0, 2.0, 1.0, 0.5, 0.25, 0.125, 0.0, 1.0 / 3.0, 1.0 / 6.0 };
        daw.gridBeats = values[juce::jlimit (0, 8, grid.getSelectedId() - 1)];
        daw.gridIsBar = grid.getSelectedId() == 1;
        daw.sendChangeMessage();
    };
    addAndMakeVisible (grid);

    daw.project->addChangeListener (this);
    startTimerHz (20);
}

TransportBar::~TransportBar()
{
    daw.project->removeChangeListener (this);
}

void TransportBar::paint (juce::Graphics& g)
{
    g.fillAll (Theme::panel);
    g.setColour (Theme::background);
    g.drawHorizontalLine (getHeight() - 1, 0.0f, (float) getWidth());

    // position display
    const double beats = daw.engine->getPosition();
    const double secs = daw.project->beatToSeconds (beats);

    g.setColour (juce::Colour (0xff15171a));
    g.fillRoundedRectangle (timeArea.toFloat(), 4.0f);
    g.setColour (daw.engine->isRecording() ? Theme::record : Theme::text);
    g.setFont (juce::FontOptions (juce::Font::getDefaultMonospacedFontName(), 19.0f, juce::Font::bold));
    auto ta = timeArea.reduced (10, 0);
    juce::String posText = daw.engine->isCountingIn() ? juce::String ("COUNT-IN") : daw.project->formatPosition (beats);
    g.drawText (posText, ta.removeFromLeft (ta.getWidth() / 2 + 10), juce::Justification::centredLeft);
    g.setColour (Theme::textDim);
    g.setFont (juce::FontOptions (juce::Font::getDefaultMonospacedFontName(), 15.0f, juce::Font::plain));
    const double absSecs = std::abs (secs);
    g.drawText ((secs < 0 ? "-" : "") + juce::String::formatted ("%02d:%06.3f", (int) absSecs / 60, std::fmod (absSecs, 60.0)), ta, juce::Justification::centredRight);

    // time signature + current tempo
    const auto barInfo = daw.project->barAt (beats);
    g.setColour (juce::Colour (0xff15171a));
    g.fillRoundedRectangle (sigArea.toFloat(), 4.0f);
    g.setColour (Theme::text);
    g.setFont (juce::FontOptions (15.0f, juce::Font::bold));
    g.drawText (juce::String (barInfo.num) + "/" + juce::String (barInfo.den), sigArea.withHeight (sigArea.getHeight() / 2 + 6), juce::Justification::centred);
    g.setColour (Theme::textDim);
    g.setFont (juce::FontOptions (10.5f));
    g.drawText (juce::String (daw.project->bpmAt (beats), 1) + (daw.engine->syncToMidiClock.load() ? " ext" : " bpm"),
                sigArea.withTrimmedTop (sigArea.getHeight() / 2 + 2), juce::Justification::centred);

    // cpu + device status
    g.setFont (juce::FontOptions (11.5f));
    auto* dev = daw.engine->deviceManager.getCurrentAudioDevice();
    juce::String info = dev != nullptr
        ? juce::String (dev->getName()) + "  " + juce::String (dev->getCurrentSampleRate() / 1000.0, 1) + " kHz  /  "
              + juce::String (dev->getCurrentBufferSizeSamples()) + " smp  |  CPU " + juce::String (juce::roundToInt (daw.engine->deviceManager.getCpuUsage() * 100.0)) + "%"
        : juce::String ("No audio device - see Options > Audio Settings");
    if (status.isNotEmpty() && juce::Time::getMillisecondCounter() - statusTime < 6000)
    {
        g.setColour (Theme::accent);
        g.drawFittedText (status, cpuArea, juce::Justification::centredRight, 2);
        return;
    }
    if (daw.midiLearnActive) info = "MIDI LEARN: move a control on your MIDI device...  |  " + info;
    g.setColour (dev != nullptr ? Theme::textDim : Theme::record);
    g.drawFittedText (info, cpuArea, juce::Justification::centredRight, 2);
}

void TransportBar::resized()
{
    auto r = getLocalBounds().reduced (8, 7);
    for (auto* b : { &toStart, &play, &stop, &record })
    {
        b->setBounds (r.removeFromLeft (40));
        r.removeFromLeft (4);
    }
    r.removeFromLeft (10);
    for (auto* b : { &loop, &metro, &punch, &follow })
    {
        b->setBounds (r.removeFromLeft (36));
        r.removeFromLeft (4);
    }
    r.removeFromLeft (8);
    timeArea = r.removeFromLeft (240);
    r.removeFromLeft (6);
    sigArea = r.removeFromLeft (70);
    r.removeFromLeft (8);
    bpmLabel.setBounds (r.removeFromLeft (38));
    bpm.setBounds (r.removeFromLeft (120).reduced (0, 3));
    r.removeFromLeft (8);
    gridLabel.setBounds (r.removeFromLeft (40));
    grid.setBounds (r.removeFromLeft (80).reduced (0, 3));
    r.removeFromLeft (8);
    countIn.setBounds (r.removeFromLeft (130).reduced (0, 3));
    r.removeFromLeft (8);
    if (linkButton.isVisible())
    {
        linkButton.setBounds (r.removeFromLeft (70).reduced (0, 3));
        r.removeFromLeft (8);
    }
    r.removeFromLeft (4);
    cpuArea = r;
}

void TransportBar::timerCallback()
{
    play.setToggleState (daw.engine->isPlaying(), juce::dontSendNotification);
    record.setToggleState (daw.engine->isRecording(), juce::dontSendNotification);
    loop.setToggleState (daw.project->loopEnabled.load(), juce::dontSendNotification);
    metro.setToggleState (daw.engine->metronomeOn.load(), juce::dontSendNotification);
    punch.setToggleState (daw.engine->punchEnabled.load(), juce::dontSendNotification);
    follow.setToggleState (daw.followPlayhead, juce::dontSendNotification);
    if (linkButton.isVisible())
    {
        linkButton.setToggleState (daw.engine->isLinkEnabled(), juce::dontSendNotification);
        const int peers = daw.engine->getLinkPeers();
        linkButton.setButtonText (daw.engine->isLinkEnabled() && peers > 0 ? "Link " + juce::String (peers) : "Link");
    }
    if (countIn.getSelectedItemIndex() != daw.engine->countInBars.load())
        countIn.setSelectedItemIndex (daw.engine->countInBars.load(), juce::dontSendNotification);
    repaint (sigArea);
    repaint (timeArea);
    repaint (cpuArea);
}

void TransportBar::changeListenerCallback (juce::ChangeBroadcaster*)
{
    if (! bpm.isMouseButtonDown())
        bpm.setValue (daw.project->bpm.load(), juce::dontSendNotification);
}

void TransportBar::mouseDown (const juce::MouseEvent& e)
{
    if (! sigArea.contains (e.getPosition())) return;
    auto* w = new juce::AlertWindow ("Time Signature", "Time signature at bar 1 (later changes: right-click the ruler):", juce::MessageBoxIconType::NoIcon);
    w->addTextEditor ("sig", juce::String (daw.project->sigNum.load()) + "/" + juce::String (daw.project->sigDen.load()));
    w->addButton ("OK", 1, juce::KeyPress (juce::KeyPress::returnKey));
    w->addButton ("Cancel", 0, juce::KeyPress (juce::KeyPress::escapeKey));
    w->enterModalState (true, juce::ModalCallbackFunction::create ([this, w] (int result)
    {
        if (result != 1) return;
        const auto s = w->getTextEditorContents ("sig");
        const int num = s.upToFirstOccurrenceOf ("/", false, false).getIntValue();
        const int den = s.fromFirstOccurrenceOf ("/", false, false).getIntValue();
        if (num <= 0 || den <= 0) return;
        daw.snapshot ("Time Signature");
        daw.project->setSignatureChange (0, num, den);
        daw.project->changed();
    }), true);
}
