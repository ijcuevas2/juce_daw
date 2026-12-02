#include "DevicePanel.h"
#include "../PluginSandbox.h"
#include "Dialogs.h"

//==============================================================================
ParamKnob::ParamKnob (Daw& d, const juce::String& name, double min, double max, double mid,
                      const juce::String& suffix, Getter g, int decimals, const juce::String& pid)
    : daw (d), getter (std::move (g)), paramId (pid)
{
    label.setText (name, juce::dontSendNotification);
    label.setJustificationType (juce::Justification::centred);
    label.setFont (juce::FontOptions (11.0f));
    label.setColour (juce::Label::textColourId, Theme::textDim);
    addAndMakeVisible (label);

    slider.setRange (min, max, 0.0);
    if (mid > min && mid < max) slider.setSkewFactorFromMidPoint (mid);
    slider.setNumDecimalPlacesToDisplay (decimals);
    slider.setTextValueSuffix (suffix);
    slider.setTextBoxStyle (juce::Slider::TextBoxBelow, false, 60, 15);
    slider.setWantsKeyboardFocus (false);
    slider.setTitle (name);
    slider.onDragStart = [this]
    {
        daw.snapshot (label.getText());
        if (auto* t = daw.getSelectedTrack(); t != nullptr && paramId.isNotEmpty())
            daw.paramTouched (*t, paramId, normalised ((float) slider.getValue()), 1);
    };
    slider.onDragEnd = [this]
    {
        if (auto* t = daw.getSelectedTrack(); t != nullptr && paramId.isNotEmpty())
            daw.paramTouched (*t, paramId, normalised ((float) slider.getValue()), 2);
    };
    slider.onValueChange = [this]
    {
        if (auto* t = daw.getSelectedTrack())
        {
            getter (*t) = (float) slider.getValue();
            if (paramId.isNotEmpty())
                daw.paramTouched (*t, paramId, normalised ((float) slider.getValue()), 0);
        }
    };
    addAndMakeVisible (slider);
}

float ParamKnob::normalised (float v) const
{
    const int i = findBuiltinParam (paramId);
    return i >= 0 ? builtinParams()[(size_t) i].toNormalised (v) : 0.0f;
}

void ParamKnob::resized()
{
    auto r = getLocalBounds();
    label.setBounds (r.removeFromTop (14));
    slider.setBounds (r);
}

void ParamKnob::refresh (Track* t)
{
    setEnabled (t != nullptr);
    if (t != nullptr && ! slider.isMouseButtonDown())
        slider.setValue (getter (*t).load(), juce::dontSendNotification);
}

//==============================================================================
ParamToggle::ParamToggle (Daw& d, const juce::String& name, Getter g)
    : juce::ToggleButton (name), daw (d), getter (std::move (g))
{
    setWantsKeyboardFocus (false);
    onClick = [this]
    {
        if (auto* t = daw.getSelectedTrack())
        {
            daw.snapshot (getButtonText());
            getter (*t) = getToggleState();
            daw.project->changed();
        }
    };
}

void ParamToggle::refresh (Track* t)
{
    setEnabled (t != nullptr);
    if (t != nullptr)
        setToggleState (getter (*t).load(), juce::dontSendNotification);
}

//==============================================================================
ParamChoice::ParamChoice (Daw& d, const juce::StringArray& items, Getter g, int off)
    : daw (d), getter (std::move (g)), offset (off)
{
    addItemList (items, 1);
    setWantsKeyboardFocus (false);
    onChange = [this]
    {
        if (auto* t = daw.getSelectedTrack())
            if (getter (*t).load() != getSelectedItemIndex() + offset)
            {
                daw.snapshot ("Change Setting");
                getter (*t) = getSelectedItemIndex() + offset;
            }
    };
}

void ParamChoice::refresh (Track* t)
{
    setEnabled (t != nullptr);
    if (t != nullptr)
        setSelectedItemIndex (getter (*t).load() - offset, juce::dontSendNotification);
}

//==============================================================================
void DeviceSection::paint (juce::Graphics& g)
{
    g.setColour (Theme::panel);
    g.fillRoundedRectangle (getLocalBounds().toFloat(), 5.0f);
    g.setColour (Theme::textDim);
    g.setFont (juce::FontOptions (11.0f, juce::Font::bold));
    g.drawText (title, getLocalBounds().reduced (10, 4).removeFromTop (16), juce::Justification::centredLeft);
}

//==============================================================================
PluginRow::PluginRow (Daw& d, juce::uint32 id, int i,
                      std::function<void (juce::AudioPluginInstance&, const juce::String&)> openEditor)
    : daw (d), trackId (id), index (i)
{
    auto* s = slot();
    enabled.setToggleState (s != nullptr && ! s->bypassed.load(), juce::dontSendNotification);
    enabled.setTooltip ("Enable / bypass");
    enabled.onClick = [this]
    {
        if (auto* sl = slot())
        {
            sl->bypassed = ! enabled.getToggleState();
            daw.project->rebuildGraph();
        }
    };

    edit.onClick = [this, openEditor]
    {
        if (auto* sl = slot(); sl != nullptr && sl->instance != nullptr)
            if (auto* tr = daw.project->findTrack (trackId))
                openEditor (*sl->instance, tr->name + " - " + sl->instance->getName());
    };

    remove.setTooltip ("Remove plugin");
    remove.onClick = [this]
    {
        if (auto* tr = daw.project->findTrack (trackId))
        {
            daw.snapshot ("Remove Plugin");
            daw.project->removePlugin (*tr, index);
        }
    };

    up.setTooltip ("Move earlier in the chain");
    up.setEnabled (index > 0);
    up.onClick = [this]
    {
        if (auto* tr = daw.project->findTrack (trackId); tr != nullptr && index > 0 && index < (int) tr->plugins.size())
        {
            daw.snapshot ("Reorder Plugins");
            {
                const juce::ScopedLock sl (daw.project->lock);
                std::swap (tr->plugins[(size_t) index], tr->plugins[(size_t) index - 1]);
            }
            daw.project->changed();
        }
    };

    ab.setTooltip ("A/B compare: switch between two plugin settings");
    ab.onClick = [this]
    {
        if (auto* sl = slot())
        {
            sl->switchAB();
            repaint();
        }
    };

    presets.setTooltip ("Save / load plugin presets");
    presets.onClick = [this]
    {
        auto* sl = slot();
        if (sl == nullptr || sl->instance == nullptr) return;
        auto folder = juce::File::getSpecialLocation (juce::File::userApplicationDataDirectory)
                          .getChildFile ("JuceDAW").getChildFile ("Presets").getChildFile (juce::File::createLegalFileName (sl->description.name));
        folder.createDirectory();
        juce::PopupMenu m;
        m.addItem (1, "Save Preset...");
        auto files = folder.findChildFiles (juce::File::findFiles, false, "*.jpreset");
        files.sort();
        for (int k = 0; k < files.size(); ++k) m.addItem (100 + k, files[k].getFileNameWithoutExtension());
        m.showMenuAsync (juce::PopupMenu::Options().withTargetComponent (&presets), [this, folder, files] (int r)
        {
            auto* s2 = slot();
            if (s2 == nullptr || s2->instance == nullptr || r == 0) return;
            if (r == 1)
            {
                Dialogs::askText ("Save Preset", "Preset name:", "My Preset", [this, folder] (const juce::String& name)
                {
                    if (auto* s3 = slot(); s3 != nullptr && s3->instance != nullptr && name.isNotEmpty())
                    {
                        juce::MemoryBlock mb;
                        s3->instance->getStateInformation (mb);
                        folder.getChildFile (juce::File::createLegalFileName (name) + ".jpreset").replaceWithData (mb.getData(), mb.getSize());
                    }
                });
            }
            else if (r >= 100 && r - 100 < files.size())
            {
                juce::MemoryBlock mb;
                if (files[r - 100].loadFileAsData (mb))
                {
                    daw.snapshot ("Load Preset");
                    s2->instance->setStateInformation (mb.getData(), (int) mb.getSize());
                }
            }
        });
    };

    side.setTooltip ("Sidechain input (for plugins with a sidechain bus)");
    side.onClick = [this]
    {
        auto* sl = slot();
        if (sl == nullptr || sl->instance == nullptr) return;
        juce::PopupMenu m;
        const bool supported = sl->instance->getBusCount (true) > 1;
        m.addItem (1, "None", supported, sl->sidechainTrack.load() == 0);
        std::vector<juce::uint32> ids;
        for (auto& t : daw.project->tracks)
            if (t->id != trackId)
            {
                ids.push_back (t->id);
                m.addItem ((int) ids.size() + 1, t->name, supported, sl->sidechainTrack.load() == t->id);
            }
        if (! supported) m.addItem (-1, "(this plugin has no sidechain input)", false);
        m.showMenuAsync (juce::PopupMenu::Options().withTargetComponent (&side), [this, ids] (int r)
        {
            if (auto* s2 = slot(); s2 != nullptr && r > 0)
            {
                daw.snapshot ("Sidechain");
                s2->sidechainTrack = r == 1 ? 0u : ids[(size_t) r - 2];
                daw.project->rebuildGraph();
                daw.project->changed();
            }
        });
    };

    for (juce::Component* c : { (juce::Component*) &enabled, (juce::Component*) &edit, (juce::Component*) &remove, (juce::Component*) &up,
                                (juce::Component*) &ab, (juce::Component*) &presets, (juce::Component*) &side })
    {
        c->setWantsKeyboardFocus (false);
        addAndMakeVisible (c);
    }
}

PluginSlot* PluginRow::slot() const
{
    if (auto* tr = daw.project->findTrack (trackId); tr != nullptr && index < (int) tr->plugins.size())
        return tr->plugins[(size_t) index].get();
    return nullptr;
}

void PluginRow::paint (juce::Graphics& g)
{
    g.setColour (Theme::panelLight);
    g.fillRoundedRectangle (getLocalBounds().toFloat().reduced (1.0f), 3.0f);
    auto* s = slot();
    if (s == nullptr) return;
    g.setColour (s->bypassed.load() ? Theme::textDim : Theme::text);
    g.setFont (juce::FontOptions (12.0f));
    juce::String text = juce::String (index + 1) + ". " + s->description.name;
    if (s->instance != nullptr && s->instance->getLatencySamples() > 0) text << "  (" << s->instance->getLatencySamples() << " smp)";
    if (s->abIndex == 1) text << "  [B]";
    if (s->instance != nullptr)
    {
        bool crashed = false;
        if (PluginSandbox::isSandboxed (*s->instance, &crashed)) text << (crashed ? "  [CRASHED - open to restart]" : "  [separate process]");
    }
    if (s->sidechainTrack.load() != 0)
        if (auto* src = daw.project->findTrack (s->sidechainTrack.load())) text << "  SC: " << src->name;
    g.drawText (text, getLocalBounds().withTrimmedLeft (28).withTrimmedRight (240), juce::Justification::centredLeft, true);
}

void PluginRow::resized()
{
    auto r = getLocalBounds().reduced (4, 3);
    enabled.setBounds (r.removeFromLeft (24));
    remove.setBounds (r.removeFromRight (24)); r.removeFromRight (3);
    edit.setBounds (r.removeFromRight (40));   r.removeFromRight (3);
    presets.setBounds (r.removeFromRight (52)); r.removeFromRight (3);
    ab.setBounds (r.removeFromRight (38));     r.removeFromRight (3);
    side.setBounds (r.removeFromRight (30));   r.removeFromRight (3);
    up.setBounds (r.removeFromRight (24));
}

//==============================================================================
// DevicePanel
//==============================================================================
#define AF(field) [] (Track& t) -> std::atomic<float>& { return t.field; }
#define AB(field) [] (Track& t) -> std::atomic<bool>& { return t.field; }
#define AI(field) [] (Track& t) -> std::atomic<int>& { return t.field; }

ParamKnob* DevicePanel::knob (juce::OwnedArray<ParamKnob>& list, DeviceSection& sec, const char* n, double lo, double hi, double mid,
                              const char* suf, ParamKnob::Getter g, int dec, const char* paramId)
{
    auto* k = list.add (new ParamKnob (daw, n, lo, hi, mid, suf, std::move (g), dec, paramId));
    sec.addAndMakeVisible (k);
    return k;
}

DevicePanel::DevicePanel (Daw& d)
    : daw (d), keyboard (d.engine->keyboardState, juce::MidiKeyboardComponent::horizontalKeyboard)
{
    addAndMakeVisible (viewport);
    viewport.setViewedComponent (&content, false);
    viewport.setScrollBarsShown (false, true);
    viewport.setScrollBarThickness (10);
    for (auto* s : { &instrumentSection, &midiFxSection, &fxSection, &pluginSection, &ioSection })
    {
        content.addAndMakeVisible (s);
        s->onLayout = [this] { layoutSections(); };
    }

    // ---- instrument ----
    instrumentChoice.addItemList ({ "Synth", "Sampler", "Drum Machine" }, 1);
    instrumentChoice.setWantsKeyboardFocus (false);
    instrumentChoice.onChange = [this]
    {
        if (auto* t = daw.getSelectedTrack(); t != nullptr && t->instrument.load() != instrumentChoice.getSelectedItemIndex())
        {
            daw.snapshot ("Change Instrument");
            t->instrument = instrumentChoice.getSelectedItemIndex();
            daw.project->changed();
        }
    };
    instrumentSection.addAndMakeVisible (instrumentChoice);

    synthEnabled = toggles.add (new ParamToggle (daw, "On", AB (synthParams.enabled)));
    instrumentSection.addAndMakeVisible (synthEnabled);
    waveform = choices.add (new ParamChoice (daw, { "Saw", "Square", "Triangle", "Sine" }, AI (synthParams.waveform)));
    lfoTarget = choices.add (new ParamChoice (daw, { "LFO > Pitch", "LFO > Cutoff", "LFO > Amp" }, AI (synthParams.lfoTarget)));
    unison = choices.add (new ParamChoice (daw, { "1 voice", "2 voices", "3 voices", "4 voices", "5 voices", "6 voices", "7 voices" }, AI (synthParams.unison), 1));
    for (auto* c : { waveform, lfoTarget, unison }) instrumentSection.addAndMakeVisible (c);
    synthPresets.onClick = [this] { showSynthPresetMenu(); };
    instrumentSection.addAndMakeVisible (synthPresets);

    knob (synthKnobs, instrumentSection, "Attack",  0.001, 4.0, 0.2, " s", AF (synthParams.attack), 3, "synth.attack");
    knob (synthKnobs, instrumentSection, "Decay",   0.005, 4.0, 0.4, " s", AF (synthParams.decay), 2, "synth.decay");
    knob (synthKnobs, instrumentSection, "Sustain", 0.0, 1.0, 0.5, "", AF (synthParams.sustain), 2, "synth.sustain");
    knob (synthKnobs, instrumentSection, "Release", 0.005, 6.0, 0.5, " s", AF (synthParams.release), 2, "synth.release");
    knob (synthKnobs, instrumentSection, "Cutoff",  40.0, 18000.0, 1500.0, " Hz", AF (synthParams.cutoff), 0, "synth.cutoff");
    knob (synthKnobs, instrumentSection, "Reso",    0.3, 6.0, 1.2, "", AF (synthParams.resonance), 2, "synth.resonance");
    knob (synthKnobs, instrumentSection, "Level",   0.0, 1.0, 0.5, "", AF (synthParams.level), 2, "synth.level");
    knob (synthKnobs, instrumentSection, "Env Amt", -4.0, 4.0, 0.0, " oct", AF (synthParams.fenvAmount), 2, "synth.fenvAmount");
    knob (synthKnobs, instrumentSection, "F.Att",   0.001, 4.0, 0.2, " s", AF (synthParams.fenvAttack), 3);
    knob (synthKnobs, instrumentSection, "F.Dec",   0.005, 4.0, 0.4, " s", AF (synthParams.fenvDecay), 2);
    knob (synthKnobs, instrumentSection, "F.Sus",   0.0, 1.0, 0.5, "", AF (synthParams.fenvSustain), 2);
    knob (synthKnobs, instrumentSection, "F.Rel",   0.005, 6.0, 0.5, " s", AF (synthParams.fenvRelease), 2);
    knob (synthKnobs, instrumentSection, "Detune",  0.0, 1.0, 0.2, " st", AF (synthParams.detune), 2, "synth.detune");
    knob (synthKnobs, instrumentSection, "Glide",   0.0, 1.0, 0.15, " s", AF (synthParams.glide), 2, "synth.glide");
    knob (synthKnobs, instrumentSection, "LFO Rate", 0.05, 20.0, 3.0, " Hz", AF (synthParams.lfoRate), 2, "synth.lfoRate");
    knob (synthKnobs, instrumentSection, "LFO Depth", 0.0, 1.0, 0.3, "", AF (synthParams.lfoDepth), 2, "synth.lfoDepth");
    knob (synthKnobs, instrumentSection, "Spread",  0.0, 50.0, 15.0, " ct", AF (synthParams.spread), 1, "synth.spread");

    // sampler
    loadSample.onClick = [this] { loadSamplerFile(); };
    instrumentSection.addAndMakeVisible (loadSample);
    {
        juce::StringArray notes;
        for (int n = 0; n < 128; ++n) notes.add ("Root " + juce::MidiMessage::getMidiNoteName (n, true, true, 4));
        samplerRoot = choices.add (new ParamChoice (daw, notes, AI (samplerParams.rootNote)));
        instrumentSection.addAndMakeVisible (samplerRoot);
    }
    samplerLoop = toggles.add (new ParamToggle (daw, "Loop", AB (samplerParams.loop)));
    instrumentSection.addAndMakeVisible (samplerLoop);
    knob (samplerKnobs, instrumentSection, "Tune",    -24.0, 24.0, 0.0, " st", AF (samplerParams.tune), 2, "sampler.tune");
    knob (samplerKnobs, instrumentSection, "Attack",  0.001, 4.0, 0.2, " s", AF (samplerParams.attack), 3);
    knob (samplerKnobs, instrumentSection, "Decay",   0.005, 4.0, 0.4, " s", AF (samplerParams.decay), 2);
    knob (samplerKnobs, instrumentSection, "Sustain", 0.0, 1.0, 0.5, "", AF (samplerParams.sustain), 2);
    knob (samplerKnobs, instrumentSection, "Release", 0.005, 6.0, 0.5, " s", AF (samplerParams.release), 2);
    knob (samplerKnobs, instrumentSection, "Level",   0.0, 1.0, 0.5, "", AF (samplerParams.level), 2, "sampler.level");

    // drums
    for (int i = 0; i < DrumParams::numPads; ++i)
    {
        auto* b = drumPads.add (new juce::TextButton (DrumParams::defaultPadName (i)));
        b->setWantsKeyboardFocus (false);
        b->setClickingTogglesState (false);
        b->onClick = [this, i]
        {
            if (juce::ModifierKeys::currentModifiers.isPopupMenu() || juce::ModifierKeys::currentModifiers.isShiftDown())
            {
                loadDrumPad (i);
                return;
            }
            selectedPad = i;
            daw.engine->keyboardState.noteOn (1, DrumParams::firstNote + i, 0.9f);
            juce::Timer::callAfterDelay (120, [this, i] { daw.engine->keyboardState.noteOff (1, DrumParams::firstNote + i, 0.0f); });
            refresh();
        };
        instrumentSection.addAndMakeVisible (b);
    }
    for (auto* s : { &padLevel, &padTune })
    {
        s->setWantsKeyboardFocus (false);
        s->setTextBoxStyle (juce::Slider::TextBoxRight, false, 48, 16);
        instrumentSection.addAndMakeVisible (s);
    }
    padLevel.setRange (0.0, 1.0);
    padLevel.setTooltip ("Pad level");
    padLevel.onValueChange = [this] { if (auto* t = daw.getSelectedTrack()) t->drumParams.pads[(size_t) selectedPad].level = (float) padLevel.getValue(); };
    padTune.setRange (-24.0, 24.0, 0.1);
    padTune.setTooltip ("Pad tuning (semitones)");
    padTune.onValueChange = [this] { if (auto* t = daw.getSelectedTrack()) t->drumParams.pads[(size_t) selectedPad].tune = (float) padTune.getValue(); };

    // ---- MIDI effects ----
    arpOn = toggles.add (new ParamToggle (daw, "Arpeggiator", AB (midiFxParams.arpOn)));
    chordOn = toggles.add (new ParamToggle (daw, "Chord", AB (midiFxParams.chordOn)));
    scaleOn = toggles.add (new ParamToggle (daw, "Scale Lock", AB (midiFxParams.scaleOn)));
    arpMode = choices.add (new ParamChoice (daw, { "Up", "Down", "Up/Down", "Random", "As Played" }, AI (midiFxParams.arpMode)));
    arpOctaves = choices.add (new ParamChoice (daw, { "1 oct", "2 oct", "3 oct", "4 oct" }, AI (midiFxParams.arpOctaves), 1));
    chordType = choices.add (new ParamChoice (daw, MidiFxParams::chordNames(), AI (midiFxParams.chordType)));
    scaleRoot = choices.add (new ParamChoice (daw, Scales::rootNames(), AI (midiFxParams.scaleRoot)));
    scaleType = choices.add (new ParamChoice (daw, Scales::names(), AI (midiFxParams.scaleType)));
    for (juce::Component* c : { (juce::Component*) arpOn, (juce::Component*) chordOn, (juce::Component*) scaleOn, (juce::Component*) arpMode,
                                (juce::Component*) arpOctaves, (juce::Component*) chordType, (juce::Component*) scaleRoot, (juce::Component*) scaleType })
        midiFxSection.addAndMakeVisible (c);
    arpRate.addItemList ({ "1/4", "1/8", "1/8T", "1/16", "1/16T", "1/32" }, 1);
    arpRate.setWantsKeyboardFocus (false);
    arpRate.onChange = [this]
    {
        static const float rates[] = { 1.0f, 0.5f, 1.0f / 3.0f, 0.25f, 1.0f / 6.0f, 0.125f };
        if (auto* t = daw.getSelectedTrack()) t->midiFxParams.arpRate = rates[juce::jlimit (0, 5, arpRate.getSelectedItemIndex())];
    };
    midiFxSection.addAndMakeVisible (arpRate);
    knob (midiFxKnobs, midiFxSection, "Gate", 0.05, 1.0, 0.5, "", AF (midiFxParams.arpGate), 2);

    // ---- effects (one group per module) ----
    auto group = [this] (int module, const char* name, ParamToggle::Getter tg, std::vector<ParamKnob*> knobs)
    {
        auto* t = toggles.add (new ParamToggle (daw, name, std::move (tg)));
        fxSection.addAndMakeVisible (t);
        auto* l = orderButtons.add (new juce::ArrowButton ("earlier", 0.5f, Theme::textDim));
        auto* r = orderButtons.add (new juce::ArrowButton ("later", 0.0f, Theme::textDim));
        l->setTooltip ("Move earlier in the effect chain");
        r->setTooltip ("Move later in the effect chain");
        l->onClick = [this, module] { moveFxModule (module, -1); };
        r->onClick = [this, module] { moveFxModule (module, 1); };
        for (auto* b : { l, r }) { b->setWantsKeyboardFocus (false); fxSection.addAndMakeVisible (b); }
        fxGroups.push_back ({ module, t, std::move (knobs), l, r });
    };
    auto fk = [this] (const char* n, double lo, double hi, double mid, const char* suf, ParamKnob::Getter g, int dec, const char* pid)
    {
        return knob (fxKnobs, fxSection, n, lo, hi, mid, suf, std::move (g), dec, pid);
    };
    group (FxParams::Filter, "Filter", AB (fxParams.filterOn),
           { fk ("Low Cut", 20.0, 2000.0, 200.0, " Hz", AF (fxParams.highPass), 0, "fx.highPass"),
             fk ("High Cut", 200.0, 20000.0, 3000.0, " Hz", AF (fxParams.lowPass), 0, "fx.lowPass") });
    group (FxParams::EQ, "EQ", AB (fxParams.eqOn),
           { fk ("Low", -18.0, 18.0, 0.0, " dB", AF (fxParams.eqLowGain), 1, "fx.eqLowGain"),
             fk ("High", -18.0, 18.0, 0.0, " dB", AF (fxParams.eqHighGain), 1, "fx.eqHighGain"),
             fk ("Mid1 Hz", 80.0, 8000.0, 600.0, "", AF (fxParams.eqMid1Freq), 0, "fx.eqMid1Freq"),
             fk ("Mid1", -18.0, 18.0, 0.0, " dB", AF (fxParams.eqMid1Gain), 1, "fx.eqMid1Gain"),
             fk ("Mid2 Hz", 200.0, 16000.0, 2500.0, "", AF (fxParams.eqMid2Freq), 0, "fx.eqMid2Freq"),
             fk ("Mid2", -18.0, 18.0, 0.0, " dB", AF (fxParams.eqMid2Gain), 1, "fx.eqMid2Gain") });
    group (FxParams::Comp, "Comp", AB (fxParams.compOn),
           { fk ("Thresh", -60.0, 0.0, -20.0, " dB", AF (fxParams.compThreshold), 1, "fx.compThreshold"),
             fk ("Ratio", 1.0, 20.0, 4.0, ":1", AF (fxParams.compRatio), 1, "fx.compRatio"),
             fk ("Attack", 0.1, 200.0, 15.0, " ms", AF (fxParams.compAttack), 1, ""),
             fk ("Release", 5.0, 1000.0, 120.0, " ms", AF (fxParams.compRelease), 0, ""),
             fk ("Makeup", 0.0, 24.0, 6.0, " dB", AF (fxParams.compMakeup), 1, "fx.compMakeup") });
    group (FxParams::Dist, "Drive", AB (fxParams.distOn),
           { fk ("Drive", 0.0, 40.0, 12.0, " dB", AF (fxParams.distDrive), 1, "fx.distDrive"),
             fk ("Tone", 500.0, 20000.0, 4000.0, " Hz", AF (fxParams.distTone), 0, "fx.distTone"),
             fk ("Mix", 0.0, 1.0, 0.5, "", AF (fxParams.distMix), 2, "fx.distMix") });
    group (FxParams::Chorus, "Chorus", AB (fxParams.chorusOn),
           { fk ("Rate", 0.05, 10.0, 1.0, " Hz", AF (fxParams.chorusRate), 2, "fx.chorusRate"),
             fk ("Depth", 0.0, 1.0, 0.5, "", AF (fxParams.chorusDepth), 2, "fx.chorusDepth"),
             fk ("Mix", 0.0, 1.0, 0.5, "", AF (fxParams.chorusMix), 2, "fx.chorusMix") });
    group (FxParams::Delay, "Delay", AB (fxParams.delayOn),
           { fk ("Time", 10.0, 2000.0, 400.0, " ms", AF (fxParams.delayMs), 0, "fx.delayMs"),
             fk ("Feedback", 0.0, 0.95, 0.4, "", AF (fxParams.feedback), 2, "fx.feedback"),
             fk ("Mix", 0.0, 1.0, 0.5, "", AF (fxParams.delayMix), 2, "fx.delayMix") });
    group (FxParams::Reverb, "Reverb", AB (fxParams.reverbOn),
           { fk ("Size", 0.0, 1.0, 0.5, "", AF (fxParams.roomSize), 2, "fx.roomSize"),
             fk ("Damping", 0.0, 1.0, 0.5, "", AF (fxParams.damping), 2, "fx.damping"),
             fk ("Mix", 0.0, 1.0, 0.5, "", AF (fxParams.reverbMix), 2, "fx.reverbMix") });

    compSidechain.setTooltip ("Compressor sidechain source");
    compSidechain.setWantsKeyboardFocus (false);
    compSidechain.onChange = [this]
    {
        auto* t = daw.getSelectedTrack();
        const int i = compSidechain.getSelectedItemIndex();
        if (t == nullptr || ! juce::isPositiveAndBelow (i, (int) sidechainIds.size())) return;
        if (t->fxParams.compSidechain.load() == sidechainIds[(size_t) i]) return;
        daw.snapshot ("Sidechain");
        t->fxParams.compSidechain = sidechainIds[(size_t) i];
        daw.project->rebuildGraph();
    };
    fxSection.addAndMakeVisible (compSidechain);

    // ---- plugins ----
    addPlugin.onClick = [this] { showAddPluginMenu(); };
    scanPlugins.onClick = [this] { daw.plugins->showScanner(); };
    for (auto* b : { &addPlugin, &scanPlugins })
    {
        b->setWantsKeyboardFocus (false);
        pluginSection.addAndMakeVisible (b);
    }

    // ---- io ----
    audioInput.setTooltip ("Audio input used when recording / monitoring this track");
    audioInput.onChange = [this]
    {
        auto* t = daw.getSelectedTrack();
        const int id = audioInput.getSelectedId();
        if (t == nullptr || id <= 0) return;
        t->inputChannel = (id - 1) / 2;
        t->inputStereo = ((id - 1) % 2) == 0;
    };
    midiInput.setTooltip ("MIDI input device for this track");
    midiInput.onChange = [this]
    {
        auto* t = daw.getSelectedTrack();
        const int i = midiInput.getSelectedItemIndex();
        if (t == nullptr || i < 0) return;
        t->midiInputId = i == 0 ? juce::String() : midiInIds[i - 1];
        daw.engine->updateMidiOutputs();
    };
    midiOutput.setTooltip ("Send this track's MIDI to an external device");
    midiOutput.onChange = [this]
    {
        auto* t = daw.getSelectedTrack();
        const int i = midiOutput.getSelectedItemIndex();
        if (t == nullptr || i < 0) return;
        t->midiOutputId = i == 0 ? juce::String() : midiOutIds[i - 1];
        daw.engine->updateMidiOutputs();
    };
    for (auto* c : { &audioInput, &midiInput, &midiOutput })
    {
        c->setWantsKeyboardFocus (false);
        ioSection.addAndMakeVisible (c);
    }

    keyboard.setAvailableRange (24, 108);
    keyboard.setLowestVisibleKey (48);
    keyboard.setKeyWidth (22.0f);
    keyboard.setOctaveForMiddleC (4);
    keyboard.setColour (juce::MidiKeyboardComponent::keyDownOverlayColourId, Theme::accent);
    addAndMakeVisible (keyboard);

    daw.addChangeListener (this);
    daw.project->addChangeListener (this);
    refresh();
    startTimerHz (4);
}

#undef AF
#undef AB
#undef AI

DevicePanel::~DevicePanel()
{
    daw.removeChangeListener (this);
    daw.project->removeChangeListener (this);
}

void DevicePanel::paint (juce::Graphics& g)
{
    g.fillAll (Theme::background);
    if (daw.getSelectedTrack() == nullptr)
    {
        g.setColour (Theme::textDim);
        g.setFont (juce::FontOptions (15.0f));
        g.drawText ("Select a track to see its devices", getLocalBounds().withTrimmedBottom (keyboard.getHeight()), juce::Justification::centred);
    }
}

void DevicePanel::resized()
{
    auto r = getLocalBounds().reduced (6);
    keyboard.setBounds (r.removeFromBottom (56));
    r.removeFromBottom (6);
    viewport.setBounds (r);
    layoutSections();
}

void DevicePanel::layoutSections()
{
    auto* t = daw.getSelectedTrack();
    const bool midi = t != nullptr && t->type == Track::Type::Midi;
    const int h = juce::jmax (200, viewport.getHeight() - 12);
    const int instrument = t != nullptr ? t->instrument.load() : 0;

    struct Item { DeviceSection* s; int w; bool visible; };
    int fxWidth = 20;
    for (auto& gr : fxGroups) fxWidth += juce::jmax (2, ((int) gr.knobs.size() + 1) / 2) * 62 + 8;
    Item items[] = { { &instrumentSection, 720, midi }, { &midiFxSection, 290, midi }, { &fxSection, fxWidth, t != nullptr },
                     { &pluginSection, 470, t != nullptr }, { &ioSection, 210, t != nullptr && ! t->isBus() } };
    int x = 0;
    for (auto& it : items)
    {
        it.s->setVisible (it.visible);
        if (! it.visible) continue;
        it.s->setBounds (x, 0, it.w, h);
        x += it.w + 6;
    }
    content.setSize (juce::jmax (x, viewport.getWidth()), h + 2);

    // ---- instrument ----
    if (midi)
    {
        instrumentSection.title = "INSTRUMENT  -  " + t->name;
        auto a = instrumentSection.content();
        auto row = a.removeFromTop (22);
        instrumentChoice.setBounds (row.removeFromLeft (120));
        row.removeFromLeft (6);
        const bool synth = instrument == 0, sampler = instrument == 1, drums = instrument == 2;
        synthEnabled->setVisible (synth); waveform->setVisible (synth); lfoTarget->setVisible (synth);
        unison->setVisible (synth); synthPresets.setVisible (synth);
        for (auto* k : synthKnobs) k->setVisible (synth);
        loadSample.setVisible (sampler); samplerRoot->setVisible (sampler); samplerLoop->setVisible (sampler);
        for (auto* k : samplerKnobs) k->setVisible (sampler);
        for (auto* b : drumPads) b->setVisible (drums);
        padLevel.setVisible (drums); padTune.setVisible (drums);

        if (synth)
        {
            synthEnabled->setBounds (row.removeFromLeft (46));
            waveform->setBounds (row.removeFromLeft (84)); row.removeFromLeft (4);
            synthPresets.setBounds (row.removeFromLeft (80));
            a.removeFromTop (4);
            auto row2 = a.removeFromTop (22);
            lfoTarget->setBounds (row2.removeFromLeft (120)); row2.removeFromLeft (4);
            unison->setBounds (row2.removeFromLeft (90));
            a.removeFromTop (4);
            const int cols = 9, kw = a.getWidth() / cols, kh = juce::jmin (90, a.getHeight() / 2);
            for (int i = 0; i < synthKnobs.size(); ++i)
                synthKnobs[i]->setBounds (a.getX() + (i % cols) * kw, a.getY() + (i / cols) * kh, kw, kh);
        }
        else if (sampler)
        {
            loadSample.setBounds (row.removeFromLeft (110)); row.removeFromLeft (4);
            samplerRoot->setBounds (row.removeFromLeft (110)); row.removeFromLeft (4);
            samplerLoop->setBounds (row.removeFromLeft (60));
            a.removeFromTop (30);
            const int kw = a.getWidth() / 6, kh = juce::jmin (76, a.getHeight());
            for (int i = 0; i < samplerKnobs.size(); ++i)
                samplerKnobs[i]->setBounds (a.getX() + i * kw, a.getY(), kw, kh);
        }
        else if (drums)
        {
            a.removeFromTop (4);
            auto sliders = a.removeFromBottom (44);
            padLevel.setBounds (sliders.removeFromTop (20));
            sliders.removeFromTop (4);
            padTune.setBounds (sliders.removeFromTop (20));
            const int pw = a.getWidth() / 4, ph = a.getHeight() / 4;
            for (int i = 0; i < drumPads.size(); ++i)
                drumPads[i]->setBounds (juce::Rectangle<int> (a.getX() + (i % 4) * pw, a.getBottom() - (i / 4 + 1) * ph, pw, ph).reduced (2));
        }
    }

    // ---- MIDI fx ----
    if (midi)
    {
        auto a = midiFxSection.content();
        auto line = [&a] (int hh) { auto r = a.removeFromTop (hh); a.removeFromTop (4); return r; };
        arpOn->setBounds (line (22));
        auto r1 = line (22);
        arpMode->setBounds (r1.removeFromLeft (100)); r1.removeFromLeft (4);
        arpRate.setBounds (r1.removeFromLeft (64)); r1.removeFromLeft (4);
        arpOctaves->setBounds (r1);
        midiFxKnobs[0]->setBounds (line (76).withWidth (80));
        chordOn->setBounds (line (22));
        chordType->setBounds (line (22));
        scaleOn->setBounds (line (22));
        auto r2 = line (22);
        scaleRoot->setBounds (r2.removeFromLeft (60)); r2.removeFromLeft (4);
        scaleType->setBounds (r2);
    }

    // ---- fx (laid out in processing order) ----
    if (t != nullptr)
    {
        auto a = fxSection.content();
        for (int pos = 0; pos < FxParams::NumModules; ++pos)
        {
            const int module = t->fxParams.moduleAt (pos);
            auto it = std::find_if (fxGroups.begin(), fxGroups.end(), [module] (auto& gr) { return gr.module == module; });
            if (it == fxGroups.end()) continue;
            const int cols = juce::jmax (2, ((int) it->knobs.size() + 1) / 2);
            auto col = a.removeFromLeft (cols * 62 + 8).reduced (4, 0);
            auto head = col.removeFromTop (22);
            it->right->setBounds (head.removeFromRight (18).reduced (2, 4));
            it->left->setBounds (head.removeFromRight (18).reduced (2, 4));
            it->toggle->setBounds (head);
            it->left->setEnabled (pos > 0);
            it->right->setEnabled (pos < FxParams::NumModules - 1);
            col.removeFromTop (4);
            if (module == FxParams::Comp)
            {
                compSidechain.setBounds (col.removeFromBottom (22));
                col.removeFromBottom (4);
            }
            const int kh = juce::jmin (90, col.getHeight() / 2);
            const int kw = col.getWidth() / cols;
            for (size_t k = 0; k < it->knobs.size(); ++k)
                it->knobs[k]->setBounds (col.getX() + (int) (k % (size_t) cols) * kw, col.getY() + (int) (k / (size_t) cols) * kh, kw, kh);
        }
    }

    // ---- plugins ----
    {
        auto a = pluginSection.content();
        auto buttons = a.removeFromBottom (26);
        addPlugin.setBounds (buttons.removeFromLeft (130));
        buttons.removeFromLeft (6);
        scanPlugins.setBounds (buttons.removeFromLeft (130));
        a.removeFromBottom (4);
        for (auto* row : pluginRows)
            row->setBounds (a.removeFromTop (30));
    }

    // ---- io ----
    {
        auto a = ioSection.content();
        const bool audio = t != nullptr && t->type == Track::Type::Audio;
        audioInput.setVisible (audio);
        midiInput.setVisible (midi);
        midiOutput.setVisible (midi);
        a.removeFromTop (14);
        if (audio) audioInput.setBounds (a.removeFromTop (22));
        if (midi)
        {
            midiInput.setBounds (a.removeFromTop (22));
            a.removeFromTop (20);
            midiOutput.setBounds (a.removeFromTop (22));
        }
    }
    repaint();
}

void DevicePanel::rebuildIoChoices()
{
    auto* t = daw.getSelectedTrack();
    if (t == nullptr) return;

    audioInput.clear (juce::dontSendNotification);
    int numIns = 2;
    if (auto* dev = daw.engine->deviceManager.getCurrentAudioDevice())
        numIns = juce::jmax (1, dev->getActiveInputChannels().countNumberOfSetBits());
    for (int ch = 0; ch < juce::jmax (2, numIns); ++ch)
    {
        audioInput.addItem ("In " + juce::String (ch + 1) + "+" + juce::String (ch + 2) + " (stereo)", ch * 2 + 1);
        audioInput.addItem ("In " + juce::String (ch + 1) + " (mono)", ch * 2 + 2);
    }
    audioInput.setSelectedId (t->inputChannel.load() * 2 + (t->inputStereo.load() ? 1 : 2), juce::dontSendNotification);

    midiInput.clear (juce::dontSendNotification);
    midiInIds.clear();
    midiInput.addItem ("MIDI in: all devices", 1);
    for (auto& dev : juce::MidiInput::getAvailableDevices())
    {
        midiInIds.add (dev.identifier);
        midiInput.addItem ("MIDI in: " + dev.name, midiInIds.size() + 1);
    }
    midiInput.setSelectedItemIndex (t->midiInputId.isEmpty() ? 0 : juce::jmax (0, midiInIds.indexOf (t->midiInputId) + 1), juce::dontSendNotification);

    midiOutput.clear (juce::dontSendNotification);
    midiOutIds.clear();
    midiOutput.addItem ("MIDI out: none (internal)", 1);
    for (auto& dev : juce::MidiOutput::getAvailableDevices())
    {
        midiOutIds.add (dev.identifier);
        midiOutput.addItem ("MIDI out: " + dev.name, midiOutIds.size() + 1);
    }
    midiOutput.setSelectedItemIndex (t->midiOutputId.isEmpty() ? 0 : juce::jmax (0, midiOutIds.indexOf (t->midiOutputId) + 1), juce::dontSendNotification);

    compSidechain.clear (juce::dontSendNotification);
    sidechainIds = { 0 };
    compSidechain.addItem ("Sidechain: self", 1);
    for (auto& o : daw.project->tracks)
        if (o->id != t->id)
        {
            sidechainIds.push_back (o->id);
            compSidechain.addItem ("SC: " + o->name, (int) sidechainIds.size());
        }
    const auto it = std::find (sidechainIds.begin(), sidechainIds.end(), t->fxParams.compSidechain.load());
    compSidechain.setSelectedItemIndex (it != sidechainIds.end() ? (int) (it - sidechainIds.begin()) : 0, juce::dontSendNotification);
}

void DevicePanel::rebuildPluginRows()
{
    for (auto* r : pluginRows) pluginSection.removeChildComponent (r);
    pluginRows.clear();
    if (auto* t = daw.getSelectedTrack())
        for (int i = 0; i < (int) t->plugins.size(); ++i)
            pluginSection.addAndMakeVisible (pluginRows.add (new PluginRow (daw, t->id, i, [this] (juce::AudioPluginInstance& p, const juce::String& title)
            {
                if (openPluginEditor) openPluginEditor (p, title);
            })));
}

void DevicePanel::refresh()
{
    auto* t = daw.getSelectedTrack();
    for (auto* k : synthKnobs) k->refresh (t);
    for (auto* k : samplerKnobs) k->refresh (t);
    for (auto* k : fxKnobs) k->refresh (t);
    for (auto* k : midiFxKnobs) k->refresh (t);
    for (auto* tg : toggles) tg->refresh (t);
    for (auto* c : choices) c->refresh (t);

    if (t != nullptr)
    {
        instrumentChoice.setSelectedItemIndex (t->instrument.load(), juce::dontSendNotification);
        static const float rates[] = { 1.0f, 0.5f, 1.0f / 3.0f, 0.25f, 1.0f / 6.0f, 0.125f };
        int best = 0;
        for (int i = 0; i < 6; ++i) if (std::abs (rates[i] - t->midiFxParams.arpRate.load()) < std::abs (rates[best] - t->midiFxParams.arpRate.load())) best = i;
        arpRate.setSelectedItemIndex (best, juce::dontSendNotification);
        loadSample.setButtonText (t->samplerParams.file != juce::File() ? t->samplerParams.file.getFileName() : juce::String ("Load Sample..."));
        for (int i = 0; i < drumPads.size(); ++i)
        {
            auto& f = t->drumParams.pads[(size_t) i].file;
            drumPads[i]->setButtonText (f != juce::File() ? f.getFileNameWithoutExtension() : juce::String (DrumParams::defaultPadName (i)));
            drumPads[i]->setColour (juce::TextButton::buttonColourId, i == selectedPad ? Theme::accent.withAlpha (0.5f) : Theme::panelLight);
            drumPads[i]->setTooltip ("Click to play / select.  Shift-click to load a sample.");
        }
        padLevel.setValue (t->drumParams.pads[(size_t) selectedPad].level.load(), juce::dontSendNotification);
        padTune.setValue (t->drumParams.pads[(size_t) selectedPad].tune.load(), juce::dontSendNotification);
        rebuildIoChoices();
    }

    rebuildPluginRows();
    shownTrack = t != nullptr ? t->id : 0u;
    shownInstrument = t != nullptr ? t->instrument.load() : -1;
    layoutSections();
}

void DevicePanel::changeListenerCallback (juce::ChangeBroadcaster*)
{
    refresh();
}

void DevicePanel::timerCallback()
{
    // knobs follow automation playback
    if (! isShowing()) return;
    auto* t = daw.getSelectedTrack();
    if (t == nullptr || ! daw.engine->isPlaying()) return;
    for (auto* k : synthKnobs) k->refresh (t);
    for (auto* k : fxKnobs) k->refresh (t);
}

void DevicePanel::moveFxModule (int module, int delta)
{
    auto* t = daw.getSelectedTrack();
    if (t == nullptr) return;
    int order[FxParams::NumModules];
    int pos = -1;
    for (int i = 0; i < FxParams::NumModules; ++i)
    {
        order[i] = t->fxParams.moduleAt (i);
        if (order[i] == module) pos = i;
    }
    const int dest = pos + delta;
    if (pos < 0 || dest < 0 || dest >= FxParams::NumModules) return;
    daw.snapshot ("Reorder Effects");
    std::swap (order[pos], order[dest]);
    juce::uint32 packed = 0;
    for (int i = 0; i < FxParams::NumModules; ++i) packed |= (juce::uint32) order[i] << (3 * i);
    t->fxParams.order = packed;
    layoutSections();
}

void DevicePanel::showAddPluginMenu()
{
    auto* t = daw.getSelectedTrack();
    if (t == nullptr) return;

    if (! daw.plugins->hasPlugins())
    {
        daw.plugins->showScanner();
        return;
    }

    juce::PopupMenu m;
    auto types = daw.plugins->addPluginsToMenu (m);
    auto* settings = daw.properties.getUserSettings();
    const bool sandbox = settings != nullptr && settings->getBoolValue ("sandboxPlugins", false);
    m.addSeparator();
    m.addItem (100000, "Load in a Separate Process (crash-safe)", true, sandbox);
    const auto trackId = t->id;
    m.showMenuAsync (juce::PopupMenu::Options().withTargetComponent (&addPlugin), [this, types, trackId, sandbox] (int r)
    {
        if (r == 100000)
        {
            if (auto* st = daw.properties.getUserSettings()) st->setValue ("sandboxPlugins", ! sandbox);
            showAddPluginMenu();
            return;
        }
        if (r <= 0 || r > types.size()) return;
        auto* track = daw.project->findTrack (trackId);
        if (track == nullptr) return;

        daw.snapshot ("Add Plugin");
        juce::String error;
        const auto& desc = types.getReference (r - 1);
        if (! daw.project->addPlugin (*track, desc, error, sandbox))
        {
            Dialogs::warn ("Plugin", "Could not load " + desc.name + ":\n" + error);
            return;
        }
        if (desc.isInstrument && track->type == Track::Type::Midi)
            track->synthParams.enabled = false;   // the plugin replaces the built-in synth

        auto& slot = *track->plugins.back();
        if (openPluginEditor && slot.instance != nullptr)
            openPluginEditor (*slot.instance, track->name + " - " + slot.instance->getName());
    });
}

//==============================================================================
// Synth presets
//==============================================================================
static juce::File synthPresetFolder()
{
    auto f = juce::File::getSpecialLocation (juce::File::userApplicationDataDirectory).getChildFile ("JuceDAW").getChildFile ("Synth Presets");
    f.createDirectory();
    return f;
}

void DevicePanel::showSynthPresetMenu()
{
    auto* t = daw.getSelectedTrack();
    if (t == nullptr) return;
    juce::PopupMenu m, factory;
    static const char* names[] = { "Init", "Warm Pad", "Pluck", "Sub Bass", "Supersaw Lead", "Wobble", "Soft Keys", "Brass" };
    for (int i = 0; i < (int) std::size (names); ++i) factory.addItem (100 + i, names[i]);
    m.addSubMenu ("Factory", factory);
    auto files = synthPresetFolder().findChildFiles (juce::File::findFiles, false, "*.jsynth");
    files.sort();
    if (! files.isEmpty())
    {
        juce::PopupMenu user;
        for (int i = 0; i < files.size(); ++i) user.addItem (200 + i, files[i].getFileNameWithoutExtension());
        m.addSubMenu ("User", user);
    }
    m.addSeparator();
    m.addItem (1, "Save Preset...");

    m.showMenuAsync (juce::PopupMenu::Options().withTargetComponent (&synthPresets), [this, files] (int r)
    {
        auto* tr = daw.getSelectedTrack();
        if (tr == nullptr || r == 0) return;
        auto& s = tr->synthParams;
        if (r == 1)
        {
            Dialogs::askText ("Save Synth Preset", "Preset name:", "My Sound", [this] (const juce::String& name)
            {
                if (auto* t2 = daw.getSelectedTrack(); t2 != nullptr && name.isNotEmpty())
                    synthParamsToXml (t2->synthParams)->writeTo (synthPresetFolder().getChildFile (juce::File::createLegalFileName (name) + ".jsynth"));
            });
            return;
        }
        daw.snapshot ("Synth Preset");
        if (r >= 200)
        {
            if (auto xml = juce::XmlDocument::parse (files[r - 200])) synthParamsFromXml (s, *xml);
        }
        else
        {
            SynthParams init;
            s.copyFrom (init);
            switch (r - 100)
            {
                case 1: s.waveform = SynthParams::Saw; s.attack = 0.6f; s.release = 1.5f; s.cutoff = 1400.0f; s.unison = 4; s.spread = 18.0f;
                        s.lfoTarget = SynthParams::LfoCutoff; s.lfoRate = 0.3f; s.lfoDepth = 0.2f; s.level = 0.35f; break;
                case 2: s.waveform = SynthParams::Square; s.attack = 0.001f; s.decay = 0.25f; s.sustain = 0.0f; s.release = 0.25f;
                        s.cutoff = 600.0f; s.fenvAmount = 3.0f; s.fenvDecay = 0.18f; break;
                case 3: s.waveform = SynthParams::Sine; s.attack = 0.003f; s.sustain = 0.9f; s.release = 0.1f; s.detune = 0.0f;
                        s.cutoff = 900.0f; s.glide = 0.05f; s.level = 0.7f; break;
                case 4: s.waveform = SynthParams::Saw; s.unison = 7; s.spread = 30.0f; s.cutoff = 6000.0f; s.release = 0.4f; s.level = 0.35f; break;
                case 5: s.waveform = SynthParams::Saw; s.cutoff = 300.0f; s.resonance = 3.0f; s.lfoTarget = SynthParams::LfoCutoff;
                        s.lfoRate = 3.0f; s.lfoDepth = 0.8f; s.sustain = 1.0f; break;
                case 6: s.waveform = SynthParams::Triangle; s.attack = 0.002f; s.decay = 1.2f; s.sustain = 0.2f; s.release = 0.6f;
                        s.cutoff = 3000.0f; s.lfoTarget = SynthParams::LfoAmp; s.lfoRate = 4.5f; s.lfoDepth = 0.15f; break;
                case 7: s.waveform = SynthParams::Saw; s.attack = 0.06f; s.cutoff = 900.0f; s.fenvAmount = 2.0f; s.fenvAttack = 0.08f;
                        s.fenvDecay = 0.4f; s.fenvSustain = 0.3f; s.unison = 2; s.spread = 8.0f; break;
                default: break;
            }
        }
        refresh();
    });
}

void DevicePanel::loadSamplerFile()
{
    auto chooser = std::make_shared<juce::FileChooser> ("Load Sample", juce::File::getSpecialLocation (juce::File::userMusicDirectory), "*.wav;*.aif;*.aiff;*.flac;*.ogg;*.mp3");
    chooser->launchAsync (juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles, [this, chooser] (const juce::FileChooser& fc)
    {
        auto f = fc.getResult();
        auto* t = daw.getSelectedTrack();
        if (f == juce::File() || t == nullptr) return;
        juce::String err;
        auto a = daw.assets.load (f, &err, false);
        if (a == nullptr) { Dialogs::warn ("Sampler", err); return; }
        daw.snapshot ("Load Sample");
        t->samplerParams.file = f;
        {
            const juce::ScopedLock sl (daw.project->lock);
            t->samplerParams.sample = a;
        }
        refresh();
    });
}

void DevicePanel::loadDrumPad (int pad)
{
    auto chooser = std::make_shared<juce::FileChooser> ("Load Drum Sample", juce::File::getSpecialLocation (juce::File::userMusicDirectory), "*.wav;*.aif;*.aiff;*.flac;*.ogg;*.mp3");
    chooser->launchAsync (juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles, [this, chooser, pad] (const juce::FileChooser& fc)
    {
        auto f = fc.getResult();
        auto* t = daw.getSelectedTrack();
        if (f == juce::File() || t == nullptr) return;
        juce::String err;
        auto a = daw.assets.load (f, &err, false);
        if (a == nullptr) { Dialogs::warn ("Drum Machine", err); return; }
        daw.snapshot ("Load Drum Sample");
        t->drumParams.pads[(size_t) pad].file = f;
        {
            const juce::ScopedLock sl (daw.project->lock);
            t->drumParams.pads[(size_t) pad].sample = a;
        }
        selectedPad = pad;
        refresh();
    });
}
