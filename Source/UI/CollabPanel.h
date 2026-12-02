#pragma once

#include "../Collaboration.h"

/** Host / join a collaboration session and see who's there. */
class CollabPanel final : public juce::Component,
                          private juce::Timer
{
public:
    CollabPanel (Daw& d, Collaboration& c) : daw (d), collab (c)
    {
        auto* settings = daw.properties.getUserSettings();
        nameEdit.setText (settings != nullptr ? settings->getValue ("collabName", juce::SystemStats::getFullUserName()) : juce::String());
        portEdit.setText (settings != nullptr ? settings->getValue ("collabPort", "38200") : juce::String ("38200"));
        addressEdit.setText (settings != nullptr ? settings->getValue ("collabAddress", "192.168.1.10:38200") : juce::String());
        portEdit.setInputRestrictions (5, "0123456789");

        for (auto* l : { &nameLabel, &portLabel, &addressLabel, &peersLabel })
        {
            l->setColour (juce::Label::textColourId, Theme::textDim);
            addAndMakeVisible (l);
        }
        for (auto* e : { &nameEdit, &portEdit, &addressEdit }) addAndMakeVisible (e);
        for (auto* b : { &hostButton, &joinButton, &leaveButton }) addAndMakeVisible (b);
        status.setColour (juce::Label::textColourId, Theme::text);
        addAndMakeVisible (status);
        peerList.setMultiLine (true);
        peerList.setReadOnly (true);
        addAndMakeVisible (peerList);

        juce::StringArray ips;
        for (auto& a : juce::IPAddress::getAllAddresses())
            if (a != juce::IPAddress::local()) ips.add (a.toString());
        myAddress.setText ("This computer: " + (ips.isEmpty() ? juce::String ("no network") : ips.joinIntoString (", ")), juce::dontSendNotification);
        myAddress.setColour (juce::Label::textColourId, Theme::textDim);
        addAndMakeVisible (myAddress);

        hostButton.onClick = [this]
        {
            save();
            juce::String error;
            if (! collab.host (portEdit.getText().getIntValue(), nameEdit.getText(), error)) collabError (error);
            refresh();
        };
        joinButton.onClick = [this]
        {
            if (daw.dirty && ! confirmedReplace)
            {
                juce::AlertWindow::showOkCancelBox (juce::MessageBoxIconType::QuestionIcon, "Join Session",
                    "Joining replaces your current project with the host's, and it has unsaved changes. Join anyway?", "Join", "Cancel", nullptr,
                    juce::ModalCallbackFunction::create ([safe = juce::Component::SafePointer<CollabPanel> (this)] (int r)
                    {
                        if (safe != nullptr && r == 1) { safe->confirmedReplace = true; safe->joinButton.onClick(); safe->confirmedReplace = false; }
                    }));
                return;
            }
            save();
            const auto text = addressEdit.getText().trim();
            const auto hostName = text.upToLastOccurrenceOf (":", false, false);
            const int port = text.contains (":") ? text.fromLastOccurrenceOf (":", false, false).getIntValue() : 38200;
            juce::String error;
            if (! collab.join (hostName.isNotEmpty() ? hostName : text, port, nameEdit.getText(), error)) collabError (error);
            refresh();
        };
        leaveButton.onClick = [this] { collab.leave(); refresh(); };
        setSize (520, 380);
        refresh();
        startTimerHz (4);
    }

    void paint (juce::Graphics& g) override { g.fillAll (Theme::panel); }

    void resized() override
    {
        auto r = getLocalBounds().reduced (14);
        auto row = [&] (int h) { auto x = r.removeFromTop (h); r.removeFromTop (8); return x; };
        auto a = row (26);
        nameLabel.setBounds (a.removeFromLeft (110));
        nameEdit.setBounds (a);
        a = row (26);
        portLabel.setBounds (a.removeFromLeft (110));
        portEdit.setBounds (a.removeFromLeft (80));
        a.removeFromLeft (10);
        hostButton.setBounds (a.removeFromLeft (150));
        myAddress.setBounds (row (20));
        a = row (26);
        addressLabel.setBounds (a.removeFromLeft (110));
        joinButton.setBounds (a.removeFromRight (90));
        a.removeFromRight (10);
        addressEdit.setBounds (a);
        a = row (26);
        leaveButton.setBounds (a.removeFromRight (90));
        status.setBounds (a);
        peersLabel.setBounds (row (20));
        peerList.setBounds (r);
    }

private:
    void timerCallback() override { refresh(); }

    void refresh()
    {
        status.setText (collab.getStatus(), juce::dontSendNotification);
        leaveButton.setEnabled (collab.isActive());
        hostButton.setEnabled (! collab.isActive());
        joinButton.setEnabled (! collab.isActive());
        juce::String text;
        if (collab.isActive())
        {
            text << nameEdit.getText() << " (you)" << (collab.isHosting() ? " - host" : "") << "\n";
            for (auto& p : collab.getPeers())
                text << p.name << " - " << daw.project->formatPosition (p.beat) << (p.playing ? "  (playing)" : "") << "\n";
        }
        else
            text = "Host a session, or join one with the host's address.\n"
                   "Edits are shared live: tracks, clips, notes, automation, devices and mixer.\n"
                   "Audio files are copied to whoever needs them.\n"
                   "Joining replaces your current project with the host's.";
        if (peerList.getText() != text) peerList.setText (text, false);
    }

    void save()
    {
        if (auto* s = daw.properties.getUserSettings())
        {
            s->setValue ("collabName", nameEdit.getText());
            s->setValue ("collabPort", portEdit.getText());
            s->setValue ("collabAddress", addressEdit.getText());
        }
    }

    static void collabError (const juce::String& e)
    {
        juce::AlertWindow::showMessageBoxAsync (juce::MessageBoxIconType::WarningIcon, "Collaboration", e);
    }

    Daw& daw;
    Collaboration& collab;
    juce::Label nameLabel { {}, "Your name" }, portLabel { {}, "Host on port" }, addressLabel { {}, "Join address" },
                peersLabel { {}, "In this session" }, status, myAddress;
    juce::TextEditor nameEdit, portEdit, addressEdit, peerList;
    juce::TextButton hostButton { "Host Session" }, joinButton { "Join" }, leaveButton { "Leave" };
    bool confirmedReplace = false;
};
