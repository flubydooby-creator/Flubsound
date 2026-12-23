// App-level tests (docs/13 S01, S03): the published-correction pointer and
// the fair Compare on Settings > Correction and the device banner.
//
// * S01: when the output matches a device profile whose model has a
//   published correction (presets/devices/device-profiles.json,
//   "publishedCorrections"), Settings > Correction names it as plain,
//   selectable text (no links), says in two lines how to import it and in
//   which mode the headset must be; the device banner names it too. An
//   unmatched output shows none, and once a curve is imported for the output
//   its status line (preamp, max boost) shows instead.
// * S03: the page shows the Compare trim (the uncorrected side matched to
//   the corrected side's estimated loudness at the ear).
// Synthetic curves only: no third-party measurement data is bundled.
#include "AppTestSupport.h"

#include "engine/EngineController.h"
#include "ui/DeviceAdviceBanner.h"
#include "ui/SettingsDialog.h"
#include "ui/Theme.h"

#include <functional>
#include <iostream>
#include <memory>

using namespace flub::app;

namespace
{
constexpr const char* kStealth = "Speakers (Stealth 600PC Gen 3)"; // the owner's dongle (Windows calls it Speakers)
constexpr const char* kStealthReplugged = "Speakers (2- Stealth 600PC Gen 3)";
constexpr const char* kOtherStealth = "Headset Earphone (Stealth 700 Gen 2)"; // the same profile, no published correction here
constexpr const char* kSpeakers = "Speakers (Realtek(R) Audio)";              // no profile
constexpr const char* kModel = "Turtle Beach Stealth 600 Gen 3";

// Made-up values with the main moves of a published correction for a closed
// wireless gaming headset (about -6.4 dB at 125 Hz, +5.3 dB near 400 Hz,
// -5.1 dB at 6.9 kHz, preamp -6.5 dB); not a measurement.
constexpr const char* kHeadsetLike = "Preamp: -6.5 dB\n"
                                     "Filter 1: ON PK Fc 125 Hz Gain -6.7 dB Q 1.10\n"
                                     "Filter 2: ON PK Fc 400 Hz Gain 5.7 dB Q 1.70\n"
                                     "Filter 3: ON PK Fc 1750 Hz Gain 3.4 dB Q 0.90\n"
                                     "Filter 4: ON PK Fc 6900 Hz Gain -5.6 dB Q 1.20\n"
                                     "Filter 5: ON HSC Fc 12000 Hz Gain 4.0 dB Q 0.70\n";

EngineController::Options headlessOptions (const flubapptest::TempFolder& temp)
{
    EngineController::Options o;
    o.openAudioDevice = false;
    o.restoreState = false;
    o.enableAppRouting = false;
    o.settingsFile = temp.file ("settings.xml");
    o.persistSettings = false;
    return o;
}

ui::HotkeyHooks noHotkeys()
{
    ui::HotkeyHooks hooks;
    hooks.isSupported = [] { return false; };
    hooks.getFailures = [] { return juce::StringArray(); };
    hooks.reRegister = [] {};
    return hooks;
}

template <typename T>
T* findChild (juce::Component& root, const std::function<bool (T&)>& match)
{
    for (auto* child : root.getChildren())
    {
        if (auto* t = dynamic_cast<T*> (child); t != nullptr && match (*t))
            return t;
        if (auto* found = findChild<T> (*child, match))
            return found;
    }
    return nullptr;
}

/** Bounds of `c` in `root`'s coordinates. */
juce::Rectangle<int> boundsIn (juce::Component& root, juce::Component& c)
{
    return root.getLocalArea (&c, c.getLocalBounds());
}
} // namespace

TEST_CASE ("App: S01 Settings > Correction names the published correction for 'Speakers (Stealth 600PC Gen 3)' as plain text; an unmatched output shows none")
{
    const flubapptest::TempFolder temp;
    EngineController controller (headlessOptions (temp));
    ui::SettingsDialog settings (controller, noHotkeys(), [] (ui::MeterPalette) {}, ui::MeterPalette::Standard);
    settings.setSize (ui::SettingsDialog::kMinWidth, ui::SettingsDialog::kMinHeight);
    settings.showPage (ui::SettingsDialog::Page::Correction);
    auto* pointer = findChild<juce::TextEditor> (settings, [] (juce::TextEditor& e) { return e.getTitle() == "Published correction for this headset"; });
    REQUIRE (pointer != nullptr);
    auto* onOff = findChild<juce::ToggleButton> (settings, [] (juce::ToggleButton& b) { return b.getButtonText() == "Correction on for this output"; });
    REQUIRE (onOff != nullptr);

    for (const char* name : { kStealth, kStealthReplugged })
    {
        controller.simulateOutputDevice (name, 48000.0, 2);
        settings.showPage (ui::SettingsDialog::Page::Correction);
        REQUIRE (controller.getPublishedCorrection() != nullptr);
        CHECK (controller.getPublishedCorrection()->model == kModel);
        CHECK (pointer->isVisible());
        const auto text = pointer->getText();
        std::cout << "    " << name << ":\n      " << text.replace ("\n", "\n      ") << "\n";
        CHECK (text.contains (kModel));
        CHECK (text.contains ("AutoEq results > Rtings > Bruel & Kjaer 5128 over-ear"));
        CHECK (text.contains ("Harman over-ear target, 48000 Hz"));
        CHECK (text.contains ("\"Turtle Beach Stealth 600 Gen 3 ParametricEQ.txt\""));
        CHECK (text.contains ("github.com/jaakkopasanen/AutoEq"));
        CHECK (text.contains ("autoeq.app"));
        CHECK (text.contains ("Settings > Correction > Import ParametricEQ.txt..., with this headset as the output"));
        CHECK (text.contains ("default EQ"));
        CHECK (text.contains ("Superhuman Hearing"));
        CHECK (! text.contains ("://")); // plain text, no links
        CHECK (juce::StringArray::fromLines (text).size() == 4); // what, where (how 1), import (how 2), the headset's mode
        // Selectable plain text: read-only, focusable (Ctrl+A / Ctrl+C), described for screen readers.
        CHECK (pointer->isReadOnly());
        CHECK (pointer->getWantsKeyboardFocus());
        CHECK (pointer->getHelpText().isNotEmpty());
        // Inside the page, under the switch, all of its text in view.
        auto* page = pointer->getParentComponent();
        REQUIRE (page != nullptr);
        CHECK (page->getLocalBounds().contains (pointer->getBounds()));
        CHECK (pointer->getY() >= onOff->getBottom());
        CHECK (pointer->getTextHeight() <= pointer->getHeight());
        CHECK (settings.getCorrectionStatusText().contains ("No correction for this output."));
    }

    // Unmatched output; and a matched family whose model has none.
    for (const char* name : { kSpeakers, kOtherStealth })
    {
        controller.simulateOutputDevice (name, 48000.0, 2);
        settings.showPage (ui::SettingsDialog::Page::Correction);
        CHECK (controller.getPublishedCorrection() == nullptr);
        CHECK (! pointer->isVisible());
    }
}

TEST_CASE ("App: S01 an imported curve replaces the pointer with its status line (preamp, max boost, the Compare trim); nothing on the page moves")
{
    const flubapptest::TempFolder temp;
    EngineController controller (headlessOptions (temp));
    ui::SettingsDialog settings (controller, noHotkeys(), [] (ui::MeterPalette) {}, ui::MeterPalette::Standard);
    settings.setSize (ui::SettingsDialog::kMinWidth, ui::SettingsDialog::kMinHeight);
    settings.showPage (ui::SettingsDialog::Page::Correction);
    controller.simulateOutputDevice (kStealth, 48000.0, 2);
    settings.showPage (ui::SettingsDialog::Page::Correction);
    auto* pointer = findChild<juce::TextEditor> (settings, [] (juce::TextEditor& e) { return e.getTitle() == "Published correction for this headset"; });
    auto* compare = findChild<juce::TextButton> (settings, [] (juce::TextButton& b) { return b.getButtonText() == "Compare"; });
    auto* onOff = findChild<juce::ToggleButton> (settings, [] (juce::ToggleButton& b) { return b.getButtonText() == "Correction on for this output"; });
    REQUIRE (pointer != nullptr);
    REQUIRE (compare != nullptr);
    REQUIRE (onOff != nullptr);
    REQUIRE (pointer->isVisible());
    const auto compareBefore = boundsIn (settings, *compare), switchBefore = boundsIn (settings, *onOff);
    CHECK (onOff->getBottom() <= onOff->getParentComponent()->getHeight()); // fits the smallest dialog

    juce::String error;
    REQUIRE (controller.importDeviceCorrectionText (kHeadsetLike, "Headset-like ParametricEQ.txt", error));
    settings.showPage (ui::SettingsDialog::Page::Correction);
    CHECK (controller.getPublishedCorrection() == nullptr);
    CHECK (controller.getPublishedCorrection (true) != nullptr); // the model still has one
    CHECK (! pointer->isVisible());
    const auto info = controller.getDeviceCorrection();
    const auto status = settings.getCorrectionStatusText();
    std::cout << "    status:\n      " << status.replace ("\n", "\n      ") << "\n";
    CHECK (status.contains ("Output: " + juce::String (kStealth)));
    CHECK (status.contains (ui::SettingsDialog::describeDeviceCorrection (info)));
    CHECK (status.contains ("preamp "));
    CHECK (status.contains ("max boost "));
    // The Compare trim, on the page.
    CHECK (info.compareTrimDb < -0.3f); // the uncorrected headset is the louder side at the ear for this curve
    CHECK (status.contains (ui::SettingsDialog::describeCorrectionCompare (info)));
    CHECK (ui::SettingsDialog::describeCorrectionCompare (info).contains (ui::Theme::formatSignedDb (info.compareTrimDb) + " dB"));
    // Nothing moved.
    CHECK (boundsIn (settings, *compare) == compareBefore);
    CHECK (boundsIn (settings, *onOff) == switchBefore);

    // Remove: the pointer is back, in the same place.
    controller.removeDeviceCorrection();
    settings.showPage (ui::SettingsDialog::Page::Correction);
    CHECK (pointer->isVisible());
    CHECK (boundsIn (settings, *compare) == compareBefore);
}

TEST_CASE ("App: S01 the device banner names the published correction (after the enhancement question) and opens Settings > Correction")
{
    const flubapptest::TempFolder temp;
    EngineController controller (headlessOptions (temp));
    ui::DeviceAdviceBanner banner (controller);
    banner.setSize (1100, ui::DeviceAdviceBanner::kHeight);
    bool opened = false;
    banner.onCorrectionRequested = [&opened] { opened = true; };

    controller.simulateOutputDevice (kStealth, 48000.0, 2);
    banner.refresh();
    CHECK (banner.shouldShow());
    // The enhancement question comes first (the answer caps the macros).
    CHECK (banner.isAskingEnhancement());
    CHECK (! banner.getCorrectionButton().isVisible());
    CHECK (banner.getTooltip().contains (kModel)); // the full pointer is in the tooltip already
    controller.setOnboardEnhancement (false);
    banner.refresh();
    CHECK (! banner.isAskingEnhancement());
    std::cout << "    banner: " << banner.getAdviceText() << "\n";
    CHECK (banner.getAdviceText().contains (kModel));
    CHECK (banner.getAdviceText().contains ("Settings > Correction"));
    CHECK (banner.getCorrectionButton().isVisible());
    CHECK (! banner.getCorrectionButton().getBounds().isEmpty());
    CHECK (banner.getLocalBounds().contains (banner.getCorrectionButton().getBounds()));
    CHECK (banner.getTooltip().contains ("github.com/jaakkopasanen/AutoEq"));
    CHECK (banner.getTooltip().contains ("Superhuman Hearing"));
    CHECK (banner.getDescription().contains (kModel)); // screen readers
    banner.getCorrectionButton().triggerClick();
    flubapptest::pumpMessagesUntil ([&opened] { return opened; }, 2000);
    CHECK (opened);

    // A curve imported for the output: the banner no longer points to one.
    juce::String error;
    REQUIRE (controller.importDeviceCorrectionText (kHeadsetLike, "Headset-like ParametricEQ.txt", error));
    banner.refresh();
    CHECK (! banner.getAdviceText().contains (kModel));
    CHECK (! banner.getCorrectionButton().isVisible());
    controller.removeDeviceCorrection();

    // The same profile without a published correction for the model, and no profile.
    controller.simulateOutputDevice (kOtherStealth, 48000.0, 2);
    controller.setOnboardEnhancement (false);
    banner.refresh();
    CHECK (banner.shouldShow());
    CHECK (! banner.getAdviceText().contains (kModel));
    CHECK (! banner.getCorrectionButton().isVisible());
    controller.simulateOutputDevice (kSpeakers, 48000.0, 2);
    banner.refresh();
    CHECK (! banner.shouldShow());
}

TEST_CASE ("App: correction-6 EngineController tells the host which outputs are known headsets (a device profile matches them)")
{
    // The fallback's safe speaker profile asks the host; the Stealth's dongle
    // reports the Speakers form factor ("Speakers (Stealth 600PC Gen 3)"),
    // so its name must say headset (tests/app/test_app_device_selection.cpp
    // runs the fallback itself).
    const flubapptest::TempFolder temp;
    EngineController controller (headlessOptions (temp));
    auto& host = controller.getHost();
    CHECK (host.isRecognisedHeadset (kStealth));
    CHECK (host.isRecognisedHeadset (kStealthReplugged));
    CHECK (host.isRecognisedHeadset (kOtherStealth));
    CHECK (! host.isRecognisedHeadset (kSpeakers));
    CHECK (! host.isRecognisedHeadset ("Speakers (USB Audio Device)"));
    CHECK (! host.isRecognisedHeadset ("Digital Audio (S/PDIF) (High Definition Audio Device)"));
    CHECK (! host.isRecognisedHeadset ("Stealth Speaker Bar")); // a generic token next to a speaker word
}
