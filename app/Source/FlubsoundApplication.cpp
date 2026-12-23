#include "FlubsoundApplication.h"

#include "diagnostics/DiagnosticsSession.h"
#include "diagnostics/ProcessStats.h"
#include "diagnostics/UpdateCheck.h"
#include "engine/EngineController.h"
#include "platform/PlatformBridge.h"
#include "shell/CaptureSoak.h"
#include "shell/DeviceSoak.h"
#include "shell/HotkeyManager.h"
#include "shell/MainWindow.h"
#include "shell/RemoteControl.h"
#include "shell/ScreenshotDriver.h"
#include "shell/TrayIcon.h"
#include "ui/FlubLookAndFeel.h"
#include "ui/MainComponent.h"
#include "ui/Osd.h"
#include "ui/Theme.h"

#include "Ctl.h"

#include <cstdio>
#include <optional>
#include <string>
#include <vector>

namespace flub::app
{
namespace
{
bool commandLineRequestsScreenshot()
{
    return juce::JUCEApplicationBase::getCommandLineParameterArray().contains ("--screenshot");
}

/** `--device-soak ...`: the headless real-device soak (docs/11 E53). */
bool commandLineRequestsDeviceSoak()
{
    return juce::JUCEApplicationBase::getCommandLineParameterArray().contains ("--device-soak");
}

/** `--ctl <action> ...`: forward one action to the running instance (docs/11 E56). */
bool commandLineRequestsControl()
{
    return juce::JUCEApplicationBase::getCommandLineParameterArray().contains ("--ctl");
}

std::unique_ptr<juce::LookAndFeel_V4> makeLookAndFeel()
{
    // The application-wide look-and-feel is the UI's own: dialogs, alert
    // windows, tooltips and the tray menu then match the main window, and
    // the main component switches its accent colour with the mode.
    return std::make_unique<ui::FlubLookAndFeel>();
}

/** Screenshot option `--theme standard|high-contrast` (default standard). */
bool parseScreenshotTheme (const juce::StringArray& args, ui::UiTheme& theme, juce::String& error)
{
    theme = ui::UiTheme::Standard;
    const int index = args.indexOf ("--theme");
    if (index < 0)
        return true;
    const auto value = index + 1 < args.size() ? args[index + 1].toLowerCase() : juce::String();
    if (value == "high-contrast" || value == "highcontrast")
        theme = ui::UiTheme::HighContrast;
    else if (value != "standard")
    {
        error = "--theme must be 'standard' or 'high-contrast'";
        return false;
    }
    return true;
}

void printLine (bool toStdErr, const juce::String& text)
{
    std::fprintf (toStdErr ? stderr : stdout, "%s\n", text.toRawUTF8());
    std::fflush (toStdErr ? stderr : stdout);
    // Problems also go to the diagnostic log (interactive mode only).
    if (toStdErr && juce::Logger::getCurrentLogger() != nullptr)
        juce::Logger::writeToLog (text);
}
} // namespace

FlubsoundApplication::FlubsoundApplication() = default;
FlubsoundApplication::~FlubsoundApplication() = default;

bool FlubsoundApplication::moreThanOneInstanceAllowed()
{
    // Headless screenshot and soak runs must never be swallowed by a running
    // instance; --ctl talks to it over the control socket itself and exits.
    if (commandLineRequestsScreenshot() || commandLineRequestsDeviceSoak() || commandLineRequestsControl())
        return true;

   #if JUCE_LINUX || JUCE_BSD
    // JUCE forwards nothing to a running instance here (its broadcast is not
    // implemented on Linux): ask it to show its window. If one answers, the
    // instance lock below ends this start; if none does, nothing happened.
    flub::cli::ctl::Request show;
    show.action = "Show";
    flub::cli::ctl::Reply reply;
    std::string error;
    flub::cli::ctl::sendRequest (flub::cli::ctl::defaultSocketPath(), show, reply, error, 1000);
   #endif
    return false;
}

void FlubsoundApplication::initialise (const juce::String&)
{
    if (commandLineRequestsControl())
    {
        forwardControlRequest();
        return;
    }

    lookAndFeel = makeLookAndFeel();
    juce::LookAndFeel::setDefaultLookAndFeel (lookAndFeel.get());

    screenshotMode = commandLineRequestsScreenshot();
    if (screenshotMode)
    {
        if (! initialiseScreenshot())
        {
            setApplicationReturnValue (2);
            quit();
        }
        return;
    }

    soakMode = commandLineRequestsDeviceSoak();
    if (soakMode)
    {
        initialiseDeviceSoak();
        return;
    }

    initialiseInteractive();
}

void FlubsoundApplication::initialiseInteractive()
{
    // First, so a crash during start-up is reported (docs/11 E54).
    diagnosticsSession = std::make_unique<diagnostics::DiagnosticsSession>();

    // Keep the audio / capture threads off efficiency cores (Windows EcoQoS).
    platform_bridge::disablePowerThrottling();

    controller = std::make_unique<EngineController>();
    if (controller->getLastDeviceError().isNotEmpty())
        std::fprintf (stderr, "Flubsound: audio device: %s\n", controller->getLastDeviceError().toRawUTF8()); // the log gets it from the monitor
    diagnosticsSession->attach (*controller);

    // Settings > General > UI scale and theme, before any window exists (the
    // saved window position is in the scaled coordinates).
    ui::Theme::applyUiScale (controller->getSettings().getUiScalePercent());
    ui::Theme::setTheme (controller->getSettings().getHighContrast() ? ui::UiTheme::HighContrast : ui::UiTheme::Standard);

    mainWindow = std::make_unique<MainWindow> (*controller, [this] { closeButtonPressed(); });

    TrayIcon::Callbacks trayCallbacks;
    trayCallbacks.openWindow = [this] { showMainWindow(); };
    trayCallbacks.quit = [this] { systemRequestedQuit(); };
    trayCallbacks.openHotkeySettings = [this] { openHotkeySettings(); };
    trayCallbacks.countHotkeyProblems = [this] { return hotkeys != nullptr ? static_cast<int> (hotkeys->getFailureList().size()) : 0; };
    trayIcon = std::make_unique<TrayIcon> (*controller, std::move (trayCallbacks));

    // docs/11 E56: hotkey (and `ctl`) feedback on the on-screen display; the
    // tray bubble while the display is off or Tournament mode holds it.
    osd = std::make_unique<ui::Osd> (*controller);
    const auto trayFallback = [this] (ui::Osd::Outcome outcome, const juce::String& feedback)
    {
        if ((outcome == ui::Osd::Outcome::Disabled || outcome == ui::Osd::Outcome::Tournament) && trayIcon != nullptr)
            trayIcon->notify ("Flubsound Pro", feedback);
    };
    hotkeys = std::make_unique<HotkeyManager> (*controller);
    hotkeys->onActionPerformed = [this, trayFallback] (HotkeyAction action, const juce::String& feedback)
    {
        trayFallback (osd != nullptr ? osd->showFeedback (action, feedback) : ui::Osd::Outcome::Disabled, feedback);
    };
    hotkeys->registerAll();
    for (const auto& failure : hotkeys->getFailures())
        printLine (true, "Flubsound: hotkey: " + failure);

    remoteControl = std::make_unique<RemoteControl> (*controller, *hotkeys);
    remoteControl->onShowWindow = [this] { showMainWindow(); };
    remoteControl->onFeedback = [this, trayFallback] (const juce::String& title, const juce::String& text, float level)
    {
        const auto outcome = osd != nullptr ? osd->show (title, text, level >= 0.0f ? std::optional<float> (level) : std::nullopt)
                                            : ui::Osd::Outcome::Disabled;
        trayFallback (outcome, title + ": " + text);
    };
    if (juce::String error; ! remoteControl->start (error))
        printLine (true, "Flubsound: remote control (flubsound-cli ctl): " + error);

    // docs/11 E54: the notify-only update check; nothing runs while it is off.
    updateCheck = diagnostics::update::startAtLaunch (controller->getSettings().getPropertiesFile(),
                                                      [this] (const juce::String& title, const juce::String& message)
                                                      {
                                                          if (trayIcon != nullptr)
                                                              trayIcon->notify (title, message);
                                                      });

   #if ! JUCE_MAC
    // An enabled start-up entry follows this executable if the app was moved,
    // updated in a new folder or its AppImage renamed. (macOS registers the
    // bundle itself, so there is nothing to refresh.)
    if (auto autoStart = platform_bridge::createAutoStart(); autoStart != nullptr && autoStart->isSupported() && autoStart->isEnabled())
    {
        std::string error;
        if (! autoStart->setEnabled (true, {}, error))
            printLine (true, "Flubsound: start with the OS: " + juce::String::fromUTF8 (error.c_str()));
    }
   #endif

    // The settings dialog edits the hotkeys: give it access to the manager.
    if (auto* content = dynamic_cast<ui::MainComponent*> (mainWindow->getContentComponent()))
    {
        ui::HotkeyHooks hooks;
        hooks.isSupported = [this] { return hotkeys != nullptr && hotkeys->isSupported(); };
        hooks.getFailures = [this] { return hotkeys != nullptr ? hotkeys->getFailures() : juce::StringArray(); };
        hooks.getStatus = [this] (HotkeyAction action) { return hotkeys != nullptr ? hotkeys->getStatus (action) : HotkeyManager::ActionStatus(); };
        hooks.reRegister = [this]
        {
            if (hotkeys != nullptr)
                hotkeys->registerAll(); // unregisters the previous chords first
        };
        hooks.pickFreeChord = [this] (HotkeyAction action)
        { return hotkeys != nullptr ? hotkeys->pickFreeChord (action) : HotkeyManager::PickResult(); };
        hooks.setSuspended = [this] (bool suspended)
        {
            if (hotkeys != nullptr)
                hotkeys->setSuspended (suspended);
        };
        content->setHotkeyHooks (std::move (hooks));

        // R4.4: a hotkey that cannot be registered is named once in the
        // notice under the header (and the tray menu links to the fix); a
        // later answer (the Wayland portal) or a change is checked after it
        // settles. The failures known now are announced below, once the
        // window is shown (or not).
        hotkeys->onStatusChanged = [this] { juce::MessageManager::callAsync ([this] { announceHotkeyFailures(); }); };
    }

    if (controller->getSettings().getStartMinimised())
    {
       #if JUCE_LINUX || JUCE_BSD
        // No guaranteed tray host on Linux desktops: start iconified instead.
        mainWindow->setVisible (true);
        mainWindow->setMinimised (true);
       #endif
    }
    else
    {
        mainWindow->setVisible (true);
    }
    announceHotkeyFailures();
}

bool FlubsoundApplication::initialiseScreenshot()
{
    ScreenshotDriver::Options options;
    juce::String error;
    ui::UiTheme theme {};
    if (! ScreenshotDriver::parseCommandLine (getCommandLineParameterArray(), options, error)
        || ! parseScreenshotTheme (getCommandLineParameterArray(), theme, error))
    {
        printLine (true, "Flubsound: " + (error.isNotEmpty() ? error : juce::String ("invalid --screenshot arguments")));
        return false;
    }

    // --theme picks the palette; --scale is also the UI scale (the snapshot
    // is rendered at that scale, which is exactly what the UI looks like at
    // it; the window keeps its --size in logical pixels).
    ui::Theme::setTheme (theme);
    ui::Theme::applyUiScale (juce::roundToInt (options.scale * 100.0f));

    EngineController::Options engineOptions;
    engineOptions.openAudioDevice = false;
    engineOptions.restoreState = false;
    engineOptions.enableAppRouting = false;
    engineOptions.persistSettings = false;
    engineOptions.settingsFile = juce::File::getSpecialLocation (juce::File::tempDirectory).getChildFile ("FlubsoundPro-screenshot.settings");
    controller = std::make_unique<EngineController> (engineOptions);

    mainWindow = std::make_unique<MainWindow> (*controller, [] { quit(); });
    mainWindow->setExactContentSize (options.width, options.height);
    mainWindow->setVisible (true);

    auto* content = mainWindow->getContentComponent();
    if (content == nullptr)
        return false;

    screenshot = std::make_unique<ScreenshotDriver> (*controller, *content, options,
                                                     [this] (bool ok, const juce::String& message)
                                                     {
                                                         printLine (! ok, message);
                                                         setApplicationReturnValue (ok ? 0 : 1);
                                                         quit();
                                                     });
    screenshot->start();
    return true;
}

void FlubsoundApplication::initialiseDeviceSoak()
{
    // docs/11 E53: shell/DeviceSoak.h. Exit codes: 0 clean, 1 findings, 2 bad
    // arguments, 3 the device could not be opened (or was refused), 4 aborted.
    // A windowed program may start with no standard output at all (it is
    // not given one): attach to the console of the process that started it
    // then. Output that leads somewhere (an inherited console, a file, the
    // pipe of tools/scripts/device-soak.py) stays as it is. (The capture
    // soak's source program says what it has to say in its status file.)
    if (! getCommandLineParameterArray().contains ("--soak-source"))
        diagnostics::attachToParentConsole();
    // As the app itself does: without a window, Windows would otherwise slow
    // the process and its timers down (EcoQoS), which is not the path soaked.
    platform_bridge::disablePowerThrottling();
    const auto finishNow = [this] (int code, const juce::String& message)
    {
        printLine (code >= 2, message);
        setApplicationReturnValue (code);
        quit();
    };

    DeviceSoakOptions options;
    juce::String error;
    if (! parseDeviceSoakCommandLine (getCommandLineParameterArray(), options, error))
        return finishNow (2, "Flubsound: " + (error.isNotEmpty() ? error : juce::String ("invalid --device-soak arguments")));
    if (options.list)
        return finishNow (0, DeviceSoak::listDevices (options));
    if (options.soakSource)
        return startSoakSource (options, finishNow);

    auto clock = DeviceSoak::Clock::Device;
    std::vector<SoakAction> script;
    juce::var reference;
    if (options.replay != juce::File())
    {
        // A report's session again, on the virtual device (no hardware).
        DeviceSoakOptions replayed;
        if (! DeviceSoak::readReplay (options.replay, replayed, script, error))
            return finishNow (2, "Flubsound: " + error);
        replayed.replay = options.replay;
        replayed.dumpAt = options.dumpAt;
        replayed.report = options.report != juce::File()
                              ? options.report
                              : options.replay.getSiblingFile (options.replay.getFileNameWithoutExtension() + "-replay.json");
        reference = juce::JSON::parse (options.replay.loadFileAsString());
        options = replayed;
        clock = DeviceSoak::Clock::Virtual;
    }
    else if (! DeviceSoak::resolveDevice (options, error))
    {
        return finishNow (3, "Flubsound: device soak: " + error);
    }
    const bool isCaptureSoak = options.captureSource.isNotEmpty();
    if (isCaptureSoak)
    {
        // The source's output is held to the same rules (it is heard there).
        auto source = options;
        source.device = options.captureSource;
        source.smallestBuffer = source.silentDevice = false;
        if (! DeviceSoak::resolveDevice (source, error))
            return finishNow (3, "Flubsound: capture soak: the source's output: " + error);
    }
    if (options.report == juce::File())
        options.report = juce::File::getCurrentWorkingDirectory().getChildFile ((isCaptureSoak ? "capture-soak-" : "device-soak-") + juce::Time::getCurrentTime().formatted ("%Y%m%d-%H%M%S")
                                                                                + ".json");

    // Temporary settings in a folder of their own (never the user's file).
    // The folder is not created: nothing is written there (doNotSave, no
    // routing journal, no personal profile) and nothing of another run is
    // read, so a crashed or killed soak leaves nothing behind. Shutdown
    // deletes it should anything have created it after all. (A capture soak
    // creates it for the two small files it shares with its source program.)
    soakFolder = juce::File::getSpecialLocation (juce::File::tempDirectory)
                     .getNonexistentChildFile ("FlubsoundPro-device-soak-" + juce::String::toHexString (juce::Random::getSystemRandom().nextInt64()), {}, false);
    controller = std::make_unique<EngineController> (DeviceSoak::makeEngineOptions (options, clock, soakFolder.getChildFile ("settings.xml")));

    if (isCaptureSoak)
        return startCaptureSoak (options, finishNow);

    if (options.ui)
    {
        mainWindow = std::make_unique<MainWindow> (*controller, [] { quit(); });
        mainWindow->setVisible (true);
    }

    deviceSoak = std::make_unique<DeviceSoak> (*controller, options, clock,
                                               [this] (int code, const juce::String& summary)
                                               {
                                                   printLine (false, summary);
                                                   setApplicationReturnValue (code);
                                                   quit();
                                               });
    if (clock == DeviceSoak::Clock::Virtual)
    {
        deviceSoak->setScriptedActions (std::move (script));
        deviceSoak->setReplayReference (reference);
    }
    printLine (false, "Flubsound: device soak on \"" + options.device + "\" [" + options.type + "], " + juce::String (options.minutes, 2)
                          + " min, report " + options.report.getFullPathName());
    if (clock == DeviceSoak::Clock::Device)
        printLine (false, options.silentDevice
                              ? juce::String ("Flubsound: that output is handed silence only; the engine runs and is checked as always")
                              : juce::String ("Flubsound: the soak plays a game scene and music up to full scale on that output; it is meant for an output "
                                              "nobody listens to"));
    if (! deviceSoak->start (error))
        return finishNow (3, "Flubsound: device soak: " + error);
}

void FlubsoundApplication::startCaptureSoak (const DeviceSoakOptions& options, const std::function<void (int, const juce::String&)>& finishNow)
{
    CaptureSoak::Parts parts;
    parts.source = std::make_unique<SoakSourceProcess> (options, soakFolder);
    captureSoak = std::make_unique<CaptureSoak> (*controller, options, CaptureSoak::Clock::Device, std::move (parts),
                                                 [this] (int code, const juce::String& summary)
                                                 {
                                                     printLine (false, summary);
                                                     setApplicationReturnValue (code);
                                                     quit();
                                                 });
    printLine (false, "Flubsound: capture soak: a program without a window plays music at -6 dB on \"" + options.captureSource
                          + "\"; Flubsound captures it and plays the result on \"" + options.device + "\""
                          + (options.silentDevice ? " (handed silence only)" : "") + ", " + juce::String (options.minutes, 2) + " min, report "
                          + options.report.getFullPathName());
    juce::String error;
    if (! captureSoak->start (error))
        finishNow (3, "Flubsound: capture soak: " + error);
}

void FlubsoundApplication::startSoakSource (DeviceSoakOptions options, const std::function<void (int, const juce::String&)>& finishNow)
{
    // The other end of a capture soak: no engine, no settings, no window.
    juce::String error;
    soakSourceTypes = std::make_unique<juce::AudioDeviceManager>(); // for its list of device types; opens nothing itself
    juce::AudioIODeviceType* type = nullptr;
    if (DeviceSoak::resolveDevice (options, error, soakSourceTypes.get()))
        for (auto* t : soakSourceTypes->getAvailableDeviceTypes())
            if (t->getTypeName() == options.type)
                type = t;
    soakSource = std::make_unique<SoakSourcePlayer> (options, [this] (int code, const juce::String& message)
                                                     {
                                                         if (message.isNotEmpty())
                                                             printLine (true, "Flubsound: soak source: " + message);
                                                         setApplicationReturnValue (code);
                                                         quit();
                                                     });
    if (type == nullptr)
    {
        soakSource->refuse (error);
        return finishNow (3, "Flubsound: soak source: " + error);
    }
    if (! soakSource->start (*type, error))
        finishNow (3, "Flubsound: soak source: " + error);
}

void FlubsoundApplication::shutdown()
{
    // A soak still running (the window was closed, or the system quits)
    // writes what it has.
    if (deviceSoak != nullptr && deviceSoak->isStarted() && ! deviceSoak->isFinished())
        deviceSoak->stop ("aborted: the app was closed");
    deviceSoak.reset();
    if (captureSoak != nullptr && captureSoak->isStarted())
        captureSoak->stop ("aborted: the app was closed");
    captureSoak.reset(); // ends its source program
    soakSource.reset();
    soakSourceTypes.reset();
    screenshot.reset();
    updateCheck.reset(); // cancels a running request
    remoteControl.reset(); // stops the socket before what it drives goes

    if (hotkeys != nullptr)
        hotkeys->unregisterAll();
    hotkeys.reset();
    osd.reset();
    trayIcon.reset();

    if (mainWindow != nullptr && ! screenshotMode && ! soakMode)
        mainWindow->saveWindowState();
    mainWindow.reset();

    if (diagnosticsSession != nullptr)
        diagnosticsSession->detach();
    if (controller != nullptr)
        controller->shutdown();
    controller.reset();
    if (soakFolder != juce::File())
        soakFolder.deleteRecursively();

    juce::LookAndFeel::setDefaultLookAndFeel (nullptr);
    lookAndFeel.reset();
    diagnosticsSession.reset(); // the "stopped" line; disarms the crash handler
}

void FlubsoundApplication::forwardControlRequest()
{
    // FlubsoundPro --ctl <action> [strip] [value]: the request of
    // `flubsound-cli ctl` (tools/flubsound-cli/Ctl.h), its reply printed and
    // its exit code returned. Never starts the app.
    const auto args = getCommandLineParameterArray();
    std::vector<std::string> words;
    for (int i = args.indexOf ("--ctl") + 1; i < args.size(); ++i)
        words.push_back (args[i].toStdString());
    std::string out, err;
    const int code = flub::cli::ctl::runCtl (words, out, err);
    std::fputs (out.c_str(), stdout);
    std::fputs (err.c_str(), stderr);
    std::fflush (stdout);
    std::fflush (stderr);
    setApplicationReturnValue (code);
    quit();
}

void FlubsoundApplication::systemRequestedQuit()
{
    quit();
}

void FlubsoundApplication::anotherInstanceStarted (const juce::String&)
{
    showMainWindow();
}

void FlubsoundApplication::showMainWindow()
{
    if (mainWindow == nullptr)
        return;
    mainWindow->setVisible (true);
    if (mainWindow->isMinimised())
        mainWindow->setMinimised (false);
    mainWindow->toFront (true);
}

void FlubsoundApplication::announceHotkeyFailures()
{
    if (hotkeys == nullptr || mainWindow == nullptr)
        return;
    auto* content = dynamic_cast<ui::MainComponent*> (mainWindow->getContentComponent());
    if (content == nullptr || ! content->announceHotkeyFailures (*hotkeys))
        return;
    // Started minimised (to the tray): the notice waits in the window nobody
    // sees, so the tray says it once too.
    const bool windowSeen = mainWindow->isVisible() && ! mainWindow->isMinimised();
    if (const auto text = content->getHotkeyTrayText (windowSeen); text.isNotEmpty() && trayIcon != nullptr)
        trayIcon->notify ("Flubsound Pro - hotkey not active", text);
}

void FlubsoundApplication::openHotkeySettings()
{
    showMainWindow();
    if (mainWindow != nullptr)
        if (auto* content = dynamic_cast<ui::MainComponent*> (mainWindow->getContentComponent()))
            content->openSettingsPage (ui::SettingsDialog::Page::Hotkeys);
}

void FlubsoundApplication::closeButtonPressed()
{
    if (controller != nullptr && controller->getSettings().getCloseToTray() && trayIcon != nullptr)
    {
       #if JUCE_LINUX || JUCE_BSD
        mainWindow->setMinimised (true);
       #else
        mainWindow->setVisible (false);
       #endif
        return;
    }
    systemRequestedQuit();
}
} // namespace flub::app
