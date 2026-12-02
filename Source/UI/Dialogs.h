#pragma once

#include "../Common.h"

/** Small async dialog helpers. */
namespace Dialogs
{
    inline void askText (const juce::String& title, const juce::String& label, const juce::String& initial,
                         std::function<void (const juce::String&)> onOk)
    {
        auto* w = new juce::AlertWindow (title, label, juce::MessageBoxIconType::NoIcon);
        w->addTextEditor ("value", initial);
        w->addButton ("OK", 1, juce::KeyPress (juce::KeyPress::returnKey));
        w->addButton ("Cancel", 0, juce::KeyPress (juce::KeyPress::escapeKey));
        w->enterModalState (true, juce::ModalCallbackFunction::create ([w, onOk] (int result)
        {
            if (result == 1 && onOk)
                onOk (w->getTextEditorContents ("value").trim());
        }), true);
    }

    inline void askNumber (const juce::String& title, const juce::String& label, double initial,
                           std::function<void (double)> onOk)
    {
        askText (title, label, juce::String (initial, 3).trimCharactersAtEnd ("0").trimCharactersAtEnd ("."),
                 [onOk] (const juce::String& s) { if (s.containsAnyOf ("0123456789")) onOk (s.getDoubleValue()); });
    }

    inline void info (const juce::String& title, const juce::String& message)
    {
        juce::AlertWindow::showMessageBoxAsync (juce::MessageBoxIconType::InfoIcon, title, message);
    }

    inline void warn (const juce::String& title, const juce::String& message)
    {
        juce::AlertWindow::showMessageBoxAsync (juce::MessageBoxIconType::WarningIcon, title, message);
    }

    /** Opens a resizable, non-modal window owning `content`. */
    inline juce::DialogWindow* showWindow (const juce::String& title, juce::Component* content, juce::Colour bg, bool modal = false)
    {
        juce::DialogWindow::LaunchOptions o;
        o.content.setOwned (content);
        o.dialogTitle = title;
        o.dialogBackgroundColour = bg;
        o.escapeKeyTriggersCloseButton = true;
        o.useNativeTitleBar = true;
        o.resizable = true;
        if (modal) o.componentToCentreAround = nullptr;
        return o.launchAsync();
    }
}
