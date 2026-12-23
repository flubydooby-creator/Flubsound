// Flubsound Pro - main window content.
//
// Layout (scales from 800 x 560 to 2560 x 1440, proportional with limits):
//
//   +--------------------------------------------------------------------+
//   | HeaderBar: logo, mode, strip, presets, A/B, bypass, latency, gear  |
//   +--------------------------------------------------------------------+
//   | DeviceErrorBanner (only while the output is muted or failed, E51)  |
//   | DeviceAdviceBanner (only for a recognised headset / Bluetooth)     |
//   | NoticeBar (preset warnings, settings recovery, latency prompt,     |
//   |            hotkeys that are not active, R4.4)                      |
//   +-----------+----------------------------------------+---------------+
//   | Routing   | BoostPanel (Boost Intensity + macros)  | LevelMeters   |
//   | Panel     +----------------------------------------+               |
//   | (strips,  | AnalyzerPanel: SpectrumAnalyzer +      +---------------+
//   |  gain,    |   EqCurveEditor (largest area)         | LoudnessPanel |
//   |  apps)    +----------------------------------------+               |
//   |           | ModuleRack (scrolling cards)           |               |
//   +-----------+----------------------------------------+---------------+
//   | WaveformHistory (output envelope + short-term   | MasterMeterPanel |
//   | LUFS of the selected strip)                     | (the device mix) |
//   +-------------------------------------------------+------------------+
//
// Simple view (docs/11 E39, the default; AppSettings::getMainView keeps the
// last choice): the header and banners as above, then the BoostPanel in its
// Simple layout (larger dial, the five macros, up to three rows of active-now
// chips) over a SimpleStatusPanel (headset / output status, one loudness
// meter, the Advanced view button), at most 1180 px wide and centred. The
// routing panel, analyser, module rack, meters and history are hidden; the
// header's view button and the panel's Advanced view button switch views.
//
//   +--------------------------------------------------------------------+
//   | HeaderBar (with the view button)                                   |
//   +--------------------------------------------------------------------+
//   | banners (as above)                                                 |
//   |        +--------------------------------------------------+        |
//   |        | BoostPanel, Simple layout: dial | 5 macros       |        |
//   |        |                                 | ACTIVE chips   |        |
//   |        +------------------------+-------------------------+        |
//   |        | OUTPUT (headset)       | LOUDNESS (one meter)    |        |
//   |        +------------------------+-------------------------+        |
//   |        | ... in the Advanced view.        [Advanced view] |        |
//   +--------------------------------------------------------------------+
//
// Refresh model: one VBlankAttachment callback per display frame reads the
// selected strip's MeterBus into a MeterSnapshot, drains the analyser taps
// (AnalyzerFeed is their single consumer) and advances every view; views
// repaint only what changed and paint() never does analysis work. Controls
// are bound to the ParameterStore through ParameterBinders (30 Hz version
// polling); structural events arrive through EngineController::Listener. The
// accent colour follows the selected strip's mode.
//
// Narrow and short windows (docs/11 E39, down to the 800 x 560 minimum, e.g.
// 1093 x 614: a 1366 x 768 laptop at 125 %): below 1100 px the header
// reflows (HeaderBar::kNarrowWidth) and the routing panel leaves the row; it
// opens as a drawer over the analyser from the header's overflow menu
// (Escape or the same item closes it). Below 700 px of height the waveform
// history and the master meter are left out. The right column narrows to
// 220 px.
//
// Comparisons (docs/11 E37): the header's A/B is loudness matched
// (BankComparison), the rack's ears too (ListenMatch, sharing the header's
// estimator); the blind tests (AbxPanel, docs/13 S14) open over the whole
// window, header included, and end those comparisons first.
//
// UI scale and theme (Settings > General) are app-wide (Theme::applyUiScale,
// Theme::setTheme); the main component registers its window's design minimum
// (800 x 560) so the window's minimum size never exceeds its screen at a
// large UI scale.
//
// Contract with the shell: namespace flub::app::ui, constructible from an
// EngineController&, owned by MainWindow.
#pragma once

#include "AbxPanel.h"
#include "AnalyzerFeed.h"
#include "AnalyzerPanel.h"
#include "BoostPanel.h"
#include "DeviceAdviceBanner.h"
#include "export/ExportDialog.h"
#include "FlubLookAndFeel.h"
#include "HeaderBar.h"
#include "LevelMeters.h"
#include "LoudnessPanel.h"
#include "MasterMeterPanel.h"
#include "MeterSnapshot.h"
#include "ModuleRack.h"
#include "NoticeBanners.h"
#include "RoutingPanel.h"
#include "SettingsDialog.h"
#include "SimpleStatusPanel.h"
#include "WaveformHistory.h"
#include "engine/EngineController.h"
#include "vis/VisualiserWindow.h"

#include <juce_gui_basics/juce_gui_basics.h>

#include <memory>
#include <optional>
#include <vector>

namespace flub::app::ui
{
class MainComponent final : public juce::Component, private EngineController::Listener
{
public:
    explicit MainComponent (EngineController& controller);
    ~MainComponent() override;

    /** Gives the settings dialog access to the application's hotkey manager. */
    void setHotkeyHooks (HotkeyHooks hooks) { hotkeyHooks = std::move (hooks); }

    /** Opens Settings on `page` (or switches the open dialog to it). */
    void openSettingsPage (SettingsDialog::Page page) { openSettings (page); }
    /** True while the Settings dialog is open on `page`. */
    bool isSettingsPageShowing (SettingsDialog::Page page) const;
    /** The open Settings dialog's content, nullptr when it is closed (tests). */
    SettingsDialog* getSettingsDialog() const;

    /** R4.4: posts the hotkey notice (NoticeBar::hotkeyNotice, "Fix in
        Settings" opens Settings > Hotkeys) when a failure it has not named
        yet appears (HotkeyManager::takeUnannouncedFailures; not while that
        page is showing, which shows them itself), listing every hotkey that
        still fails, the new ones first. Otherwise a notice already up is
        brought up to date (a fixed failure drops off), and it is taken away
        once no hotkey fails. Returns true when it posted. */
    bool announceHotkeyFailures (HotkeyManager& hotkeys);
    /** The tray bubble after announceHotkeyFailures posted while the window
        is not seen (hidden in the tray or minimised, e.g. started
        minimised): the hotkey notice's text; empty when `windowSeen` or no
        hotkey notice is current. */
    juce::String getHotkeyTrayText (bool windowSeen) const;

    /** The banners under the header (headless screenshots and tests). */
    DeviceErrorBanner& getDeviceErrorBanner() noexcept { return deviceError; }
    NoticeBar& getNoticeBar() noexcept { return notices; }
    BoostPanel& getBoostPanel() noexcept { return boost; }
    HeaderBar& getHeader() noexcept { return header; }
    SimpleStatusPanel& getSimplePanel() noexcept { return simple; }

    /** Simple or Advanced view (docs/11 E39). persist: remember the choice in
        the settings (every switch the user makes). */
    using View = AppSettings::MainView;
    void setView (View view, bool persist = true);
    View getView() const noexcept { return view; }
    /** The components of the Advanced view that the Simple view hides. */
    std::vector<juce::Component*> getAdvancedOnlyComponents();

    /** The blind A/B/X test of the selected strip's banks (docs/11 E37). */
    void openBlindTest();
    void closeBlindTest();
    AbxPanel* getBlindTest() noexcept { return abx.get(); }

    /** Narrow windows: the routing panel as a drawer (docs/11 E39). */
    void setRoutingDrawerOpen (bool open);
    bool isRoutingDrawerOpen() const noexcept { return routingDrawer; }
    ModuleRack& getRack() noexcept { return rack; }

    /** The visualiser window (docs/06 §6.4.2): opens it (or brings it to the
        front) with `viewId`, else the view it showed last time, else the
        panel's view; restores its bounds, monitor and full screen from
        `ui.visualiserWindow`. Not while Tournament mode is on (docs/11 E55),
        which also closes an open one. */
    void openVisualiserWindow (const juce::String& viewId = {});
    void closeVisualiserWindow();
    vis::VisualiserWindow* getVisualiserWindow() noexcept { return visualiserWindow.get(); }
    AnalyzerPanel& getAnalyzerPanel() noexcept { return analyzer; }
    LoudnessPanel& getLoudnessPanel() noexcept { return loudness; }
    MasterMeterPanel& getMasterMeterPanel() noexcept { return masterMeter; } // docs/13 S15
    WaveformHistory& getHistory() noexcept { return history; }
    RoutingPanel& getRoutingPanel() noexcept { return routing; }

    void paint (juce::Graphics& g) override;
    void resized() override;
    bool keyPressed (const juce::KeyPress& key) override;
    void parentHierarchyChanged() override;

private:
    void frame (double timestampSeconds);
    void engineControllerChanged (EngineController::Change change) override;
    void applyMode (flub::param::ModeValue mode);
    void resetAnalysis();
    void requestLoudnessReset();
    /** Opens Settings (on `page`, else the Audio page), or brings the open
        dialog to the front; a page also switches an open dialog to it. */
    void openSettings (std::optional<SettingsDialog::Page> page = std::nullopt);
    /** Opens the Export / batch process dialog, or brings it to the front. */
    void openExport();
    void refreshDeviceBanner();
    void layoutSimple (juce::Rectangle<int> area);
    /** Posts the preset reader warnings and the latency-profile suggestion
        the controller queued (Change::Preset). */
    void takePresetNotices();
    juce::String currentStripSignature() const;
    void loadUiPreferences();
    void saveUiPreferences();
    void saveVisualiserWindowState();
    FlubLookAndFeel& lookAndFeel();

    EngineController& controller;
    std::unique_ptr<FlubLookAndFeel> ownLookAndFeel; // only when the app default is not a FlubLookAndFeel

    HeaderBar header;
    DeviceErrorBanner deviceError;
    DeviceAdviceBanner deviceBanner;
    NoticeBar notices;
    RoutingPanel routing;
    BoostPanel boost;
    AnalyzerPanel analyzer;
    ModuleRack rack;
    LevelMeters levels;
    LoudnessPanel loudness;
    WaveformHistory history;
    MasterMeterPanel masterMeter; // docs/13 S15: the device mix, under the right column in the history's row
    SimpleStatusPanel simple;
    View view = View::Advanced;
    std::unique_ptr<AbxPanel> abx;
    std::unique_ptr<vis::VisualiserWindow> visualiserWindow;
    bool routingDrawer = false;
    std::unique_ptr<juce::TooltipWindow> tooltips; // none in headless screenshot runs
    bool screenshotRun = false;                    // headless --screenshot: exact size, no window limits

    AnalyzerFeed feed;
    MeterSnapshot snapshot;
    HotkeyHooks hotkeyHooks;
    std::unique_ptr<juce::VBlankAttachment> vblank;
    juce::Component::SafePointer<juce::DialogWindow> settingsWindow, exportWindow;
    juce::String stripSignature; // names + channel counts: rebuild strip views only when it changes

    double lastFrameTime = -1.0;
    int frameCounter = 0, lastStrip = -1;
    uint32_t lastGeneration = 0;
    flub::param::ModeValue mode = flub::param::ModeValue::Music;
    bool modeKnown = false;
    std::optional<EngineController::LatencySuggestion> shownSuggestion; // the latency prompt on the notice bar

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (MainComponent)
};
} // namespace flub::app::ui
