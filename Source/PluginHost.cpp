#include "PluginHost.h"
#include "ClapHost.h"
#include "PluginSandbox.h"

static constexpr const char* knownPluginsKey = "knownPlugins";

PluginHost::PluginHost (juce::ApplicationProperties& props) : properties (props)
{
    formatManager.addDefaultFormats();
   #if JUCEDAW_HAS_CLAP
    formatManager.addFormat (new ClapPluginFormat());
   #endif

    if (auto* settings = properties.getUserSettings())
        if (auto xml = settings->getXmlValue (knownPluginsKey))
            knownPlugins.recreateFromXml (*xml);

    knownPlugins.addChangeListener (this);
    knownPlugins.setCustomScanner (PluginSandbox::createOutOfProcessScanner());   // a crashing plugin only kills a worker
}

PluginHost::~PluginHost()
{
    knownPlugins.removeChangeListener (this);
    if (scannerWindow != nullptr)
        delete scannerWindow.getComponent();
}

void PluginHost::changeListenerCallback (juce::ChangeBroadcaster*)
{
    if (auto xml = knownPlugins.createXml())
        if (auto* settings = properties.getUserSettings())
        {
            settings->setValue (knownPluginsKey, xml.get());
            settings->saveIfNeeded();
        }
}

std::unique_ptr<juce::AudioPluginInstance> PluginHost::createInstance (const juce::PluginDescription& d,
                                                                       double sampleRate, int blockSize,
                                                                       juce::String& error, bool sandboxed)
{
    auto instance = sandboxed ? PluginSandbox::createSandboxedInstance (d, sampleRate, blockSize, error)
                              : formatManager.createPluginInstance (d, sampleRate, blockSize, error);
    if (instance == nullptr)
        return nullptr;

    instance->enableAllBuses();
    instance->prepareToPlay (sampleRate, blockSize);
    return instance;
}

juce::Array<juce::PluginDescription> PluginHost::addPluginsToMenu (juce::PopupMenu& menu) const
{
    auto types = knownPlugins.getTypes();
    std::sort (types.begin(), types.end(), [] (const auto& a, const auto& b)
    {
        if (a.isInstrument != b.isInstrument) return a.isInstrument;
        return a.name.compareIgnoreCase (b.name) < 0;
    });

    juce::PopupMenu instruments, effects;
    for (int i = 0; i < types.size(); ++i)
    {
        const auto& t = types.getReference (i);
        auto label = t.name + "  (" + t.manufacturerName + ", " + t.pluginFormatName + ")";
        (t.isInstrument ? instruments : effects).addItem (i + 1, label);
    }

    if (instruments.getNumItems() > 0) menu.addSubMenu ("Instruments", instruments);
    if (effects.getNumItems() > 0)     menu.addSubMenu ("Effects", effects);
    return types;
}

void PluginHost::showScanner()
{
    if (scannerWindow != nullptr)
    {
        scannerWindow->toFront (true);
        return;
    }

    auto deadMansPedal = properties.getUserSettings()->getFile().getSiblingFile ("RecentlyCrashedPluginsList");
    auto* list = new juce::PluginListComponent (formatManager, knownPlugins, deadMansPedal,
                                                properties.getUserSettings(), true);
    list->setSize (760, 520);

    juce::DialogWindow::LaunchOptions o;
    o.content.setOwned (list);
    o.dialogTitle = "Plugin Manager - press 'Options...' to scan for VST3 / LV2 / CLAP plugins";
    o.dialogBackgroundColour = juce::Colour (0xff23262b);
    o.escapeKeyTriggersCloseButton = true;
    o.useNativeTitleBar = true;
    o.resizable = true;
    scannerWindow = o.launchAsync();
}

//==============================================================================
PluginWindow::PluginWindow (juce::AudioPluginInstance& p, const juce::String& title)
    : juce::DocumentWindow (title, juce::Colour (0xff23262b), juce::DocumentWindow::closeButton),
      plugin (p)
{
    setUsingNativeTitleBar (true);

    juce::AudioProcessorEditor* editor = p.hasEditor() ? p.createEditorIfNeeded() : nullptr;
    if (editor == nullptr)
        editor = new juce::GenericAudioProcessorEditor (p);

    setContentOwned (editor, true);
    setResizable (editor->isResizable(), false);
    centreWithSize (getWidth(), getHeight());
    setVisible (true);
}

PluginWindow::~PluginWindow()
{
    clearContentComponent();
}
