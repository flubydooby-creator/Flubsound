// App-level tests: the "This game sends stereo: virtualiser idle" line of a
// 5.1 / 7.1 strip (docs/13 S09, ui/VirtualiserNotice.h).
//
// * The tracker on its own: 10 s of stereo-only sound, silence, pauses,
//   surround, an engine restart, the window hidden for a while.
// * On the real chain of the Game strip: a stereo game in the 8-channel
//   capture, a real 7.1 bed, silence, the virtualiser switched off.
// * In the routing panel: a fixed place (nothing moves), the text at the
//   panel's narrowest, tooltip, screen reader, one announcement; the grey chip
//   of the Boost panel while the routing panel is hidden; the card's note.
//
// Set FLUB_APP_TEST_SNAPSHOT_DIR to also write PNGs of the panel.
#include "AppTestSupport.h"

#include "engine/EngineController.h"
#include "engine/TestSignalGenerator.h"
#include "ui/BoostPanel.h"
#include "ui/MainComponent.h"
#include "ui/ModuleCard.h"
#include "ui/ModuleRack.h"
#include "ui/RoutingPanel.h"
#include "ui/VirtualiserNotice.h"

#include "flub/engine/Parameters.h"

#include <algorithm>
#include <iostream>
#include <memory>
#include <string>
#include <vector>

using namespace flub::app;
using namespace flub::param;
using ui::VirtualiserIdleTracker;
using Programme = TestSignalGenerator::Programme;

namespace
{
/** Drives a tracker like a 60 Hz display does, with the chain's count. */
struct Watch
{
    VirtualiserIdleTracker tracker;
    VirtualiserIdleTracker::Input in { true, false, false, 0.0 };
    int changes = 0, announcements = 0;

    /** `sound`: stereo-only sound plays (the count goes on), else silence. */
    void run (double seconds, bool sound)
    {
        constexpr double dt = 1.0 / 60.0;
        for (int i = 0; i < juce::roundToInt (seconds / dt); ++i)
        {
            if (sound)
            {
                in.stereoOnlySeconds += dt;
                in.stereoFold = in.stereoFold || in.stereoOnlySeconds >= 2.0; // the detector's decision
            }
            step (dt);
        }
    }
    void step (double dt)
    {
        changes += tracker.update (in, dt) ? 1 : 0;
        announcements += tracker.takeAnnouncement() ? 1 : 0;
    }
    void surround()
    {
        in = { in.possible, false, true, 0.0 };
        step (1.0 / 60.0);
    }
    bool showing() const { return tracker.isShowing(); }
};

EngineController::Options headlessOptions (const flubapptest::TempFolder& temp)
{
    EngineController::Options o;
    o.openAudioDevice = false;
    o.restoreState = false;
    o.enableAppRouting = false;
    o.settingsFile = temp.file ("settings.xml");
    o.persistSettings = false;
    o.foregroundAppFactory = [] { return std::unique_ptr<flub::platform::ForegroundApp>(); };
    return o;
}

/** The Game strip of a real engine playing a programme, watched by a panel. */
struct GameRig
{
    GameRig() : controller (headlessOptions (temp)), source (controller.getHost().getSampleRate())
    {
        game = controller.findStrip ("Game");
        REQUIRE (controller.getStripChannels (game) == 8);
        controller.setSelectedStrip (game);
        // The virtualiser alone, so the tests stay fast.
        auto& params = controller.getSelectedParams();
        for (const int id : { GateOn, EqOn, DynEqOn, BassOn, ClarityOn, SaturationOn, SpatialOn, CompressorOn, MaximizerOn })
            params.set (id, 0.0f);
        params.set (VirtualizerOn, 1.0f);
    }

    /** `seconds` of the programme on the Game strip; `afterFrame (dt)` runs as
        a display frame after every 50 ms of audio. */
    void play (Programme programme, double seconds, const std::function<void (double)>& afterFrame)
    {
        source.setProgramme (game, programme);
        const double rate = controller.getHost().getSampleRate();
        const int frame = juce::roundToInt (rate * 0.05);
        for (int i = 0; i < juce::roundToInt (seconds / 0.05); ++i)
        {
            for (int left = frame; left > 0; left -= 512)
                controller.renderOffline (source, std::min (512, left));
            afterFrame (static_cast<double> (frame) / rate);
        }
    }

    const flubapptest::TempFolder temp;
    EngineController controller;
    TestSignalGenerator source;
    int game = 0;
};

void writeSnapshot (juce::Component& c, const char* name)
{
    const auto dir = juce::SystemStats::getEnvironmentVariable ("FLUB_APP_TEST_SNAPSHOT_DIR", {});
    if (dir.isEmpty())
        return;
    const auto file = juce::File (dir).getChildFile (name);
    file.deleteFile();
    juce::FileOutputStream out (file);
    juce::PNGImageFormat png;
    CHECK (out.openedOk() && png.writeImageToStream (c.createComponentSnapshot (c.getLocalBounds(), true, 2.0f), out));
}
} // namespace

// =============================================================================
// The tracker
// =============================================================================
TEST_CASE ("App UI: the virtualiser idle notice shows after 10 s of stereo sound, holds through pauses and goes after 10 s of silence (S09)")
{
    Watch w;
    w.run (30.0, false);
    CHECK (! w.showing()); // silence is no evidence
    w.run (9.8, true);
    CHECK (! w.showing());
    w.run (0.5, true);
    CHECK (w.showing());
    CHECK (w.announcements == 1);

    // Menus and play: pauses of up to 9 s change nothing.
    for (const double pause : { 0.6, 3.0, 9.0 })
    {
        w.run (pause, false);
        CHECK (w.showing());
        w.run (2.0, true);
        CHECK (w.showing());
    }
    CHECK (w.changes == 1);

    // Silence for longer: gone, and it takes another 10 s of sound.
    w.run (10.2, false);
    CHECK (! w.showing());
    w.run (9.0, true);
    CHECK (! w.showing());
    w.run (1.5, true);
    CHECK (w.showing());
    CHECK (w.changes == 3);
    CHECK (w.announcements == 1); // said once

    // Short sounds with long silences between them (a paused game): never on and off.
    Watch sparse;
    for (int i = 0; i < 5; ++i)
    {
        sparse.run (12.0, false);
        sparse.run (1.5, true);
    }
    CHECK (! sparse.showing());
    CHECK (sparse.changes == 0);
}

TEST_CASE ("App UI: the virtualiser idle notice goes at once when surround arrives and stays away through a stereo menu; announced again after it (S09)")
{
    Watch w;
    w.run (12.0, true);
    REQUIRE (w.showing());
    w.surround();
    CHECK (! w.showing());
    // The detector keeps confirmed surround (count 0) through a stereo menu.
    w.run (20.0, false);
    CHECK (! w.showing());
    CHECK (w.changes == 2);

    // Another game, detected afresh.
    w.in = { true, false, false, 0.0 };
    w.run (10.5, true);
    CHECK (w.showing());
    CHECK (w.announcements == 2);

    // An engine restart (a buffer size change): the count starts over, the fold
    // is undecided for 2 s. The line stays, and is not announced again.
    w.in = { true, false, false, 0.0 };
    w.run (5.0, true);
    CHECK (w.showing());
    CHECK (w.changes == 3);
    CHECK (w.announcements == 2);
    w.in = { true, false, false, 0.0 };
    w.run (0.2, true);
    w.surround(); // ... or it decides for surround
    CHECK (! w.showing());
}

TEST_CASE ("App UI: the virtualiser idle notice needs the virtualiser on and sound now, also after the window was hidden (S09)")
{
    // Off (or Force stereo, a game's own HRTF, the headset cap): nothing. On
    // after a while of stereo: soon, that is when the user looks for an effect.
    Watch w;
    w.in.possible = false;
    w.run (20.0, true);
    CHECK (! w.showing());
    w.in.possible = true;
    w.run (0.3, true);
    w.run (0.4, true);
    CHECK (w.showing());
    w.in.possible = false;
    w.step (1.0 / 60.0);
    CHECK (! w.showing());

    // Hidden for ten minutes (no frames) while a stereo game ran and quit:
    // nothing plays now, so nothing is said.
    Watch hidden;
    hidden.run (3.0, true);
    hidden.in.stereoOnlySeconds += 600.0;
    hidden.run (30.0, false);
    CHECK (! hidden.showing());
    CHECK (hidden.changes == 0);
    // ... and while it still runs: said after half a second.
    hidden.in.stereoOnlySeconds += 600.0;
    hidden.run (0.7, true);
    CHECK (hidden.showing());

    // Large device buffers: the count goes on in steps of 186 ms.
    Watch steps;
    for (int i = 0; i < 60 * 12; ++i)
    {
        if (i % 11 == 0)
        {
            steps.in.stereoOnlySeconds += 11.0 / 60.0;
            steps.in.stereoFold = steps.in.stereoOnlySeconds >= 2.0;
        }
        steps.step (1.0 / 60.0);
    }
    CHECK (steps.showing());
    CHECK (steps.changes == 1);
}

// =============================================================================
// On the Game strip's chain
// =============================================================================
TEST_CASE ("App UI: the Game strip says a stereo game leaves its virtualiser idle after 10 s, at a fixed place, and stops when 7.1 arrives (S09)")
{
    GameRig rig;
    auto& controller = rig.controller;
    ui::RoutingPanel panel (controller);
    panel.setSize (300, 900);
    panel.refreshRouting();
    auto* notice = panel.getVirtualiserNotice (rig.game);
    REQUIRE (notice != nullptr);
    const int music = controller.findStrip ("Music");
    CHECK (panel.getVirtualiserNotice (music) == nullptr); // a stereo strip has none
    std::vector<juce::String> announced;
    notice->onAnnounce = [&announced] (const juce::String& text) { announced.push_back (text); };
    const auto frame = [&panel] (double dt) { panel.updateMeters (dt); };
    const auto rowHeight = notice->getParentComponent()->getHeight();
    const auto place = notice->getBounds();

    rig.play (Programme::Silence, 2.0, frame);
    CHECK (! notice->isVisible());
    rig.play (Programme::Music, 9.0, frame); // the front pair only, as a stereo game's capture
    CHECK (! notice->isVisible());
    CHECK (! panel.isVirtualiserIdle (rig.game));
    rig.play (Programme::Music, 1.5, frame);
    CHECK (notice->isVisible());
    CHECK (panel.isVirtualiserIdle (rig.game));
    CHECK (! panel.isVirtualiserIdle (music));
    REQUIRE (announced.size() == 1);
    CHECK (announced[0] == "This game sends stereo: virtualiser idle");
    CHECK (panel.getStripDescription (rig.game).endsWith ("This game sends stereo: virtualiser idle"));

    // Nothing moved for it.
    CHECK (notice->getParentComponent()->getHeight() == rowHeight);
    CHECK (notice->getBounds() == place);
    CHECK (notice->getHeight() == ui::VirtualiserNotice::kHeight);
    CHECK (notice->getParentComponent()->getLocalBounds().contains (notice->getBounds()));

    // Why, and what changes it; plain text for a screen reader.
    CHECK (notice->getTooltip().contains ("7.1"));
    CHECK (notice->getTooltip().contains ("passes the stereo through unchanged"));
    CHECK (notice->getTooltip().contains ("3D headphone sound"));
#if JUCE_WINDOWS
    CHECK (notice->getTooltip().contains ("Windows spatial sound off"));
#endif
    CHECK (notice->getTitle() == notice->getFullText());
    CHECK (notice->getDescription() == ui::VirtualiserNotice::describe());

    // A click selects the strip, like the rest of the row.
    controller.setSelectedStrip (music);
    const auto now = juce::Time::getCurrentTime();
    const juce::MouseEvent click (juce::Desktop::getInstance().getMainMouseSource(), { 4.0f, 4.0f }, juce::ModifierKeys::leftButtonModifier,
                                  juce::MouseInputSource::defaultPressure, juce::MouseInputSource::defaultOrientation,
                                  juce::MouseInputSource::defaultRotation, juce::MouseInputSource::defaultTiltX,
                                  juce::MouseInputSource::defaultTiltY, notice, notice, now, { 4.0f, 4.0f }, now, 1, false);
    notice->mouseUp (click);
    CHECK (controller.getSelectedStrip() == rig.game);
    writeSnapshot (panel, "s09-routing-300.png");

    // The match starts and the game plays 7.1: gone within the detector's 250 ms.
    rig.play (Programme::Game71, 0.6, frame);
    CHECK (! notice->isVisible());
    CHECK (notice->getParentComponent()->getHeight() == rowHeight);
    CHECK (! panel.getStripDescription (rig.game).contains ("virtualiser idle"));
    rig.play (Programme::Music, 11.0, frame); // back in a stereo menu: the surround render stays
    CHECK (! notice->isVisible());
    CHECK (announced.size() == 1);
}

TEST_CASE ("App UI: a real 7.1 game and a Game strip with its virtualiser off never show the idle notice; switching it on does (S09)")
{
    GameRig rig;
    ui::RoutingPanel panel (rig.controller);
    panel.setSize (300, 900);
    auto* notice = panel.getVirtualiserNotice (rig.game);
    REQUIRE (notice != nullptr);
    notice->onAnnounce = nullptr;
    int shownFrames = 0;
    const auto frame = [&] (double dt)
    {
        panel.updateMeters (dt);
        shownFrames += notice->isVisible() ? 1 : 0;
    };
    auto& params = rig.controller.getSelectedParams();
    params.set (VirtualizerOn, 0.0f);
    rig.play (Programme::Music, 12.0, frame);
    CHECK (shownFrames == 0);
    // Force stereo is the user's own choice, not an idle virtualiser to explain.
    params.set (VirtualizerOn, 1.0f);
    params.set (VirtInputMode, static_cast<float> (InputModeValue::ForceStereo));
    rig.play (Programme::Music, 1.0, frame);
    CHECK (shownFrames == 0);
    params.set (VirtInputMode, static_cast<float> (InputModeValue::Auto));
    rig.play (Programme::Music, 1.0, frame);
    CHECK (notice->isVisible());

    GameRig surround;
    ui::RoutingPanel other (surround.controller);
    other.setSize (300, 900);
    int shown = 0;
    surround.play (Programme::Game71, 12.0, [&] (double dt)
                   {
                       other.updateMeters (dt);
                       shown += other.isVirtualiserIdle (surround.game) ? 1 : 0;
                   });
    CHECK (shown == 0);
}

TEST_CASE ("App UI: the idle notice's text fits the routing panel at every width it can have (S09)")
{
    GameRig rig;
    ui::RoutingPanel panel (rig.controller);
    auto* notice = panel.getVirtualiserNotice (rig.game);
    REQUIRE (notice != nullptr);
    notice->onAnnounce = nullptr;
    notice->setShowing (true, true);
    for (const int width : { 228, 250, 280, 300 }) // MainComponent: 228 - 300, the drawer 280
    {
        panel.setSize (width, 900);
        const auto text = notice->getDrawnText();
        const float needs = juce::GlyphArrangement::getStringWidth (ui::Theme::font (11.0f), text);
        std::cerr << "    panel " << width << " px: line " << notice->getWidth() << " px, \"" << text << "\" needs " << needs << " px\n";
        CHECK (needs <= static_cast<float> (notice->getWidth()));
        CHECK (notice->getParentComponent()->getLocalBounds().contains (notice->getBounds()));
        if (width == 228)
            writeSnapshot (panel, "s09-routing-228.png");
    }
    // Any other surround strip speaks of itself.
    CHECK (ui::VirtualiserNotice ("Movies").getFullText() == "This strip gets stereo: virtualiser idle");
}

TEST_CASE ("App UI: with the routing panel hidden the Boost panel names the idle virtualiser; the Virtualizer card's note says it too (S09)")
{
    GameRig rig;
    auto& controller = rig.controller;
    ui::MainComponent main (controller);
    main.setSize (1280, 820);
    main.setView (AppSettings::MainView::Simple, false);
    auto& routing = main.getRoutingPanel();
    routing.getVirtualiserNotice (rig.game)->onAnnounce = nullptr;
    using Stages = std::vector<ui::BoostPanel::ActiveStage>;
    const auto saysIdle = [] (const Stages& list) { return std::any_of (list.begin(), list.end(), [] (const auto& s) { return s.idle; }); };
    const auto namesVirtualiser = [] (const Stages& list)
    { return std::any_of (list.begin(), list.end(), [] (const auto& s) { return s.text == "Virtualizer"; }); };
    const auto stages = [&]() -> Stages
    {
        ui::MeterSnapshot snapshot;
        snapshot.read (controller.getChain (controller.getSelectedStrip()).meters());
        for (int i = 0; i < 16; ++i) // the chips refresh every 15 frames
            main.getBoostPanel().update (snapshot);
        return main.getBoostPanel().getActiveStages();
    };
    const auto frame = [&routing] (double dt) { routing.updateMeters (dt); };

    rig.play (Programme::Music, 5.0, frame);
    CHECK (! saysIdle (stages()));
    rig.play (Programme::Music, 6.0, frame);
    auto shown = stages();
    REQUIRE (! shown.empty());
    CHECK (shown.back().idle); // after the stages, so no other chip moves for it
    CHECK (shown.back().text == "Virtualizer idle: stereo");
    CHECK (shown.back().detail == ui::VirtualiserNotice::describe());
    CHECK (! namesVirtualiser (shown));
    writeSnapshot (main.getBoostPanel(), "s09-boost-simple.png");

    // Another strip's virtualiser is not this one's.
    controller.setSelectedStrip (controller.findStrip ("Music"));
    CHECK (! saysIdle (stages()));
    controller.setSelectedStrip (rig.game);

    // Advanced: the routing panel says it, so the chip goes; the card explains its idle knobs.
    main.setView (AppSettings::MainView::Advanced, false);
    REQUIRE (routing.isVisible());
    CHECK (! saysIdle (stages()));
    main.getRack().updateFromEngine();
    const ui::ModuleCard* card = nullptr;
    for (const auto* c : main.getRack().getShownCards())
        if (c->getDescriptor().id == "virt")
            card = c;
    REQUIRE (card != nullptr);
    CHECK (card->getNoteText() == "Idle: this strip gets stereo");

    // The game is closed: the card stops saying it when the line does.
    rig.play (Programme::Silence, 11.0, frame);
    main.getRack().updateFromEngine();
    CHECK (! routing.isVirtualiserIdle (rig.game));
    CHECK (card->getNoteText() != "Idle: this strip gets stereo");
    rig.play (Programme::Music, 11.0, frame);
    main.getRack().updateFromEngine();
    CHECK (card->getNoteText() == "Idle: this strip gets stereo");

    rig.play (Programme::Game71, 0.6, frame);
    main.getRack().updateFromEngine();
    CHECK (card->getNoteText() != "Idle: this strip gets stereo");
    CHECK (namesVirtualiser (stages()));
}
