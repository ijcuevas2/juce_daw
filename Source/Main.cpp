#include "MainComponent.h"
#include "DemoDriver.h"
#include "PluginSandbox.h"
#include <iostream>

int runSelfTests();

class DawLookAndFeel final : public juce::LookAndFeel_V4
{
public:
    DawLookAndFeel() { applyTheme(); }

    void applyTheme()
    {
        const bool light = Theme::background.getPerceivedBrightness() > 0.5f;
        setColourScheme (juce::LookAndFeel_V4::ColourScheme (
            Theme::background.getARGB(),                        // windowBackground
            Theme::panelLight.getARGB(),                        // widgetBackground
            Theme::panel.getARGB(),                             // menuBackground
            Theme::barLine.getARGB(),                           // outline
            Theme::text.getARGB(),                              // defaultText
            (light ? Theme::panelLight.darker (0.08f) : Theme::panelLight.brighter (0.1f)).getARGB(),   // defaultFill
            0xffffffff,                                         // highlightedText
            Theme::accent.getARGB(),                            // highlightedFill
            Theme::text.getARGB()));                            // menuText
        setColour (juce::Slider::thumbColourId, Theme::accent);
        setColour (juce::Slider::rotarySliderFillColourId, Theme::accent);
        setColour (juce::Slider::trackColourId, Theme::accent.withAlpha (0.6f));
        setColour (juce::Slider::textBoxOutlineColourId, juce::Colours::transparentBlack);
        setColour (juce::Slider::textBoxTextColourId, Theme::text);
        setColour (juce::TextButton::buttonColourId, Theme::panelLight);
        setColour (juce::TextButton::textColourOffId, Theme::text);
        setColour (juce::ComboBox::backgroundColourId, Theme::panelLight);
        setColour (juce::ComboBox::textColourId, Theme::text);
        setColour (juce::ToggleButton::textColourId, Theme::text);
        setColour (juce::Label::textColourId, Theme::text);
        setColour (juce::TabbedButtonBar::tabOutlineColourId, juce::Colours::transparentBlack);
        setColour (juce::TabbedButtonBar::frontTextColourId, Theme::text);
        setColour (juce::TabbedButtonBar::tabTextColourId, Theme::textDim);
        setColour (juce::PopupMenu::backgroundColourId, Theme::panel);
        setColour (juce::PopupMenu::textColourId, Theme::text);
        setColour (juce::TooltipWindow::backgroundColourId, Theme::panelLight);
        setColour (juce::TooltipWindow::textColourId, Theme::text);
        setColour (juce::TextEditor::backgroundColourId, Theme::lane);
        setColour (juce::TextEditor::textColourId, Theme::text);
        setColour (juce::ListBox::backgroundColourId, Theme::background);
        setColour (juce::TreeView::backgroundColourId, Theme::background);
    }
};

class MainWindow final : public juce::DocumentWindow
{
public:
    explicit MainWindow (const juce::String& name)
        : juce::DocumentWindow (name, Theme::background, juce::DocumentWindow::allButtons)
    {
        setUsingNativeTitleBar (true);
        auto* mc = new MainComponent();
        mc->onThemeChanged = [this]
        {
            if (auto* lf = dynamic_cast<DawLookAndFeel*> (&juce::LookAndFeel::getDefaultLookAndFeel())) lf->applyTheme();
            setBackgroundColour (Theme::background);
            sendLookAndFeelChange();
        };
        setContentOwned (mc, true);
        setMenuBar (mc);
        setResizable (true, true);
        setResizeLimits (900, 600, 10000, 10000);
        centreWithSize (getWidth(), getHeight());
        setVisible (true);
        mc->grabKeyboardFocus();
    }

    ~MainWindow() override { setMenuBar (nullptr); }

    MainComponent& getMain() { return *static_cast<MainComponent*> (getContentComponent()); }

    void closeButtonPressed() override
    {
        juce::JUCEApplication::getInstance()->systemRequestedQuit();
    }
};

class JuceDawApplication final : public juce::JUCEApplication
{
public:
    const juce::String getApplicationName() override    { return JUCE_APPLICATION_NAME_STRING; }
    const juce::String getApplicationVersion() override { return JUCE_APPLICATION_VERSION_STRING; }
    bool moreThanOneInstanceAllowed() override          { return true; }

    void initialise (const juce::String& commandLine) override
    {
        // plugin scan / sandbox workers are copies of this executable
        if (PluginSandbox::runWorkerIfRequested (commandLine))
            return;

        juce::LookAndFeel::setDefaultLookAndFeel (&lookAndFeel);
        auto args = juce::StringArray::fromTokens (commandLine, true);

        if (args.contains ("--selftest"))
        {
            setApplicationReturnValue (runSelfTests());
            quit();
            return;
        }

        // Headless render:  JuceDAW --export out.wav [project.jdaw]   (no project = demo song)
        if (args.size() >= 2 && args[0] == "--export")
        {
            MainComponent mc;
            if (args.size() >= 3)
                mc.openFile (juce::File::getCurrentWorkingDirectory().getChildFile (args[2].unquoted()));
            juce::String error;
            const auto out = juce::File::getCurrentWorkingDirectory().getChildFile (args[1].unquoted());
            const bool ok = mc.renderTo (out, error);
            std::cout << (ok ? "Rendered " + out.getFullPathName() : "Export failed: " + error) << std::endl;
            setApplicationReturnValue (ok ? 0 : 1);
            quit();
            return;
        }

        // Scripted UI demo, recorded to video:  JuceDAW --demo out.mp4   (needs ffmpeg; best run on a virtual display)
        if (args.size() >= 2 && (args[0] == "--demo" || args[0] == "--tutorial" || args[0] == "--tutorial-script"))
        {
            const auto mode = args[0] == "--demo" ? DemoDriver::Mode::Demo
                            : args[0] == "--tutorial" ? DemoDriver::Mode::Tutorial : DemoDriver::Mode::TutorialScript;
            window = std::make_unique<MainWindow> (getApplicationName());
            lookAndFeel.applyTheme();
            window->sendLookAndFeelChange();
            const auto area = juce::Desktop::getInstance().getDisplays().getPrimaryDisplay()->userArea;
            window->setBounds (area.getX(), area.getY(), juce::jmin (1920, area.getWidth()), juce::jmin (1080, area.getHeight()));
            const auto out = juce::File::getCurrentWorkingDirectory().getChildFile (args[1].unquoted());
            juce::MessageManager::callAsync ([this, out, mode]
            {
                demo = std::make_unique<DemoDriver> (*window, window->getMain(), out, mode);
                demo->onFinished = [this] (bool ok)
                {
                    setApplicationReturnValue (ok ? 0 : 1);
                    juce::MessageManager::callAsync ([this] { demo.reset(); window->getMain().getDaw().dirty = false; quit(); });
                };
            });
            return;
        }

        window = std::make_unique<MainWindow> (getApplicationName());
        lookAndFeel.applyTheme();   // the window's Daw has loaded the saved theme by now
        window->sendLookAndFeelChange();
        {
            auto& d = window->getMain().getDaw();
            if (auto* s = d.properties.getUserSettings())
            {
                const double scale = s->getDoubleValue ("uiScale", 1.0);
                if (scale > 0.5 && scale < 3.0 && std::abs (scale - 1.0) > 0.01)
                    juce::Desktop::getInstance().setGlobalScaleFactor ((float) scale);
            }
            const bool crashed = ! d.lastExitWasCleanAtStartup;
            if (crashed)
                juce::MessageManager::callAsync ([this] { if (window != nullptr) window->getMain().checkForCrashRecovery(); });
        }

        auto arg = commandLine.unquoted().trim();
        if (arg.isNotEmpty() && juce::File::isAbsolutePath (arg) && juce::File (arg).existsAsFile())
            window->getMain().openFile (juce::File (arg));
    }

    void shutdown() override
    {
        demo.reset();
        window.reset();
        PluginSandbox::shutdownWorker();
        juce::LookAndFeel::setDefaultLookAndFeel (nullptr);
    }

    void systemRequestedQuit() override
    {
        if (window == nullptr) { quit(); return; }
        window->getMain().confirmDiscard ([] { juce::JUCEApplication::getInstance()->quit(); });
    }

    void anotherInstanceStarted (const juce::String&) override {}

private:
    DawLookAndFeel lookAndFeel;
    std::unique_ptr<MainWindow> window;
    std::unique_ptr<DemoDriver> demo;
};

START_JUCE_APPLICATION (JuceDawApplication)
