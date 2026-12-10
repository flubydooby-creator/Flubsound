// App-level tests: delta listen (docs/13 S08), the hold-to-listen Δ.
//
// * The header's Δ: a mouse hold puts every strip's chain into delta listen
//   (ProcessingChain::setDeltaListen), the line under Bypass and Δ gives the
//   delta's level, the release ends it; nothing is stored (the strip's
//   parameters keep their version, the preset is not modified).
// * The button: Space / Return held while it has the focus (the key's
//   auto-repeat starts nothing more), a modifier chord is not a trigger; a
//   screen reader's press latches it (a toggle button, checked and "On"
//   with the readout as its value) and the next press ends it; disabling,
//   hiding or a key hold's focus loss ends a hold or a latch; every start
//   gets exactly one end.
// * A module card's Δ: the module's own delta on the selected strip, its
//   level on the card's note line; it takes the strip from the header's Δ
//   while held and gives it back; the rack's release (strip switch, engine
//   change) ends it; the Headphone Virtualizer's card has none.
// * The controller: a held header Δ carries over to a rebuilt engine and a
//   new strip layout; a module's Δ ends with the layout.
#include "AppTestSupport.h"

#include "engine/AudioEngineHost.h"
#include "engine/EngineController.h"
#include "engine/TestSignalGenerator.h"
#include "ui/DeltaListen.h"
#include "ui/HeaderBar.h"
#include "ui/ModuleRack.h"

#include "flub/analysis/LoudnessMeter.h"
#include "flub/engine/Parameters.h"
#include "flub/engine/ProcessingChain.h"

#include <array>
#include <iostream>
#include <memory>
#include <vector>

using namespace flub::app;
using namespace flub::param;
using flub::ProcessingChain;

namespace
{
const juce::String kDelta { juce::CharPointer_UTF8 ("\xce\x94") };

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

int singleStrip (EngineController& c, const char* name)
{
    flub::StripConfig strip;
    strip.name = name;
    c.setStripLayout ({ strip });
    c.setSelectedStrip (0);
    return 0;
}

void loadPreset (EngineController& c, int strip, const char* name)
{
    const auto* p = c.getPresetManager().findByName (name);
    REQUIRE (p != nullptr);
    juce::String error;
    REQUIRE (c.loadPreset (*p, strip, error));
}

/** Renders `seconds` of the master output in 512-sample blocks; returns its
    integrated loudness. */
float render (EngineController& c, TestSignalGenerator& source, double seconds)
{
    const double sr = c.getHost().getSampleRate();
    flub::LoudnessMeter meter;
    meter.prepare (sr, 2);
    std::vector<float> l (512), r (512);
    std::array<float*, 2> out { l.data(), r.data() };
    const int total = static_cast<int> (seconds * sr);
    for (int done = 0; done < total; done += 512)
    {
        const int n = juce::jmin (512, total - done);
        c.getHost().renderOffline (source, n, out.data(), 2);
        meter.process (flub::AudioBlock (out.data(), 2, n));
    }
    return meter.getIntegratedLufs();
}

bool everyStrip (EngineController& c, int request)
{
    for (int s = 0; s < c.getNumStrips(); ++s)
        if (c.getChain (s).getDeltaListenRequest() != request)
            return false;
    return true;
}

ui::ModuleCard* findCard (ui::ModuleRack& rack, const char* id)
{
    for (auto* card : rack.getShownCards())
        if (card->getDescriptor().id == id)
            return card;
    return nullptr;
}
} // namespace

TEST_CASE ("App UI: holding the header's delta listen plays every strip's delta with its level under the button; the release ends it, nothing is stored (S08)")
{
    const flubapptest::TempFolder temp;
    EngineController c (headlessOptions (temp));
    ui::HeaderBar header (c);
    header.setSize (1280, 56);
    auto& delta = header.getDeltaButton();
    CHECK (delta.getTitle() == "Delta listen: hold to hear only what Flubsound adds");
    CHECK (header.getLocalBounds().contains (delta.getBounds()));
    CHECK (! delta.getBounds().intersects (header.getBankButton (Bank::B).getBounds()));

    // Every strip of the default layout, while the mouse holds it.
    REQUIRE (c.getNumStrips() > 1);
    delta.setState (juce::Button::buttonDown);
    CHECK (delta.isListening());
    CHECK (c.isDeltaListening());
    CHECK (everyStrip (c, ProcessingChain::kDeltaChain));
    delta.setState (juce::Button::buttonNormal);
    CHECK (! c.isDeltaListening());
    CHECK (everyStrip (c, ProcessingChain::kDeltaOff));

    // Club Loud on music: the delta plays and the line gives its level.
    const int strip = singleStrip (c, "Music");
    loadPreset (c, strip, "Club Loud");
    TestSignalGenerator source (c.getHost().getSampleRate());
    source.setProgramme (strip, TestSignalGenerator::Programme::Music, -12.0f);
    const float normalLufs = render (c, source, 1.0);
    const auto version = c.getParams (strip).version();
    CHECK (! c.isPresetModified (strip));
    header.updateStatus();
    CHECK (header.getDeltaCaption().isEmpty());

    delta.setState (juce::Button::buttonDown);
    const float heldLufs = render (c, source, 1.0);
    CHECK (c.getChain (strip).getDeltaListenMix() == 1.0f);
    header.updateStatus();
    const auto caption = header.getDeltaCaption();
    const auto readout = c.getDeltaReadout();
    std::cerr << "    Club Loud on music at -12 dB: output " << normalLufs << " LUFS, with the delta held " << heldLufs << " LUFS; \""
              << caption << "\"\n";
    CHECK (readout.running);
    CHECK (readout.rmsDb > -60.0f);
    CHECK (readout.rmsDb < 0.0f);
    CHECK (readout.peakDb >= readout.rmsDb);
    CHECK (caption == ui::formatDeltaReadout (readout.rmsDb, readout.peakDb));
    CHECK (caption.startsWith (kDelta + " "));
    CHECK (caption.contains (" rms / "));
    CHECK (delta.getReadout() == caption);
    CHECK (heldLufs != normalLufs);

    delta.setState (juce::Button::buttonNormal);
    CHECK (c.getChain (strip).getDeltaListenRequest() == ProcessingChain::kDeltaOff);
    render (c, source, 0.1);
    CHECK (c.getChain (strip).getDeltaListenMix() == 0.0f);
    CHECK (! c.getDeltaReadout().running);
    header.updateStatus();
    CHECK (header.getDeltaCaption().isEmpty());
    // Momentary: no parameter moved, the preset is not modified.
    CHECK (c.getParams (strip).version() == version);
    CHECK (! c.isPresetModified (strip));
}

TEST_CASE ("App UI: delta listen fits the header at 800 px and its readout formats the level (S08)")
{
    const flubapptest::TempFolder temp;
    EngineController c (headlessOptions (temp));
    ui::HeaderBar header (c);
    // The Δ takes its width (30 px below 1280, 32 from it, plus a 4 px gap)
    // from the preset box: at the narrow widths it keeps the 120 px the reflow
    // (E39) asks for; 1100 px, the compact header's narrowest, is the
    // tightest (106 px).
    for (const int w : { 800, 1093, 1100, 1279, 1280, 1920 })
    {
        header.setSize (w, 56);
        const auto d = header.getDeltaButton().getBounds();
        CHECK (header.getLocalBounds().contains (d));
        CHECK (d.getWidth() >= 30);
        CHECK (header.getPresetBox().getWidth() >= (header.isNarrow() ? 120 : 100));
        // It overlaps no other control (Bypass, the readout's neighbours).
        int overlaps = 0;
        for (auto* child : header.getChildren())
            if (child != &header.getDeltaButton() && child->isVisible() && child->getBounds().intersects (d))
                ++overlaps;
        // The readout line under Bypass and the Δ (HeaderBar::paint: their
        // union, 8 px wider each side, plus the caption lines' 12 px) holds the
        // widest readout uncut.
        const auto captionWidth = header.getBypassBounds().getUnion (d).getWidth() + 2 * 8 + 2 * 12;
        const auto widest = juce::GlyphArrangement::getStringWidth (ui::Theme::font (9.5f, true), ui::formatDeltaReadout (-119.9f, -119.9f));
        std::cerr << "    " << w << " px: delta " << d.getWidth() << " px at x " << d.getX() << ", preset box " << header.getPresetBox().getWidth()
                  << " px, overlaps " << overlaps << ", widest readout " << widest << " of " << captionWidth << " px\n";
        CHECK (overlaps == 0);
        CHECK (widest <= static_cast<float> (captionWidth));
    }
    CHECK (ui::formatDeltaReadout (-31.24f, -18.0f) == kDelta + " -31.2 rms / -18.0 pk dBFS");
    CHECK (ui::formatDeltaReadout (-160.0f, -160.0f) == kDelta + " below -120 dBFS");
    CHECK (ui::formatDeltaReadout (-150.0f, -119.0f) == kDelta + " -inf rms / -119.0 pk dBFS");
}

TEST_CASE ("App UI: the delta button holds with Space / Return, latches for a screen reader and never sticks (S08)")
{
    ui::DeltaButton b ("Delta listen");
    b.setSize (32, 32);
    b.setVisible (true); // as its owner shows it (a component starts hidden)
    int starts = 0, ends = 0;
    b.onDelta = [&] (bool on) { ++(on ? starts : ends); };

    // Space held while focused (its auto-repeat starts nothing more), then released.
    CHECK (b.keyPressed (juce::KeyPress (juce::KeyPress::spaceKey)));
    CHECK (b.isListening());
    CHECK (b.getToggleState()); // lit
    CHECK (b.keyPressed (juce::KeyPress (juce::KeyPress::spaceKey)));
    CHECK (starts == 1);
    b.keyStateChanged (false);
    CHECK (! b.isListening());
    CHECK (! b.getToggleState());
    CHECK (ends == 1);
    // Return the same; a modifier chord is not a trigger.
    CHECK (b.keyPressed (juce::KeyPress (juce::KeyPress::returnKey)));
    CHECK (b.isListening());
    b.keyStateChanged (false);
    CHECK (ends == 2);
    b.keyPressed (juce::KeyPress (juce::KeyPress::spaceKey, juce::ModifierKeys::shiftModifier, 0));
    CHECK (! b.isListening());
    // A key hold ends when the focus leaves.
    b.keyPressed (juce::KeyPress (juce::KeyPress::spaceKey));
    CHECK (b.isListening());
    b.focusLost (juce::Component::focusChangedDirectly);
    CHECK (! b.isListening());
    CHECK (ends == 3);
    b.keyStateChanged (false); // the key comes up later: nothing more
    CHECK (ends == 3);

    // The screen reader: a toggle button whose press latches, checked while
    // it plays, with the readout as its value; the next press ends it.
    auto handler = b.createAccessibilityHandler();
    REQUIRE (handler != nullptr);
    CHECK (handler->getRole() == juce::AccessibilityRole::toggleButton);
    CHECK (handler->getTitle() == "Delta listen");
    REQUIRE (handler->getValueInterface() != nullptr);
    CHECK (handler->getValueInterface()->getCurrentValueAsString() == "Off");
    CHECK (! handler->getCurrentState().isChecked());
    CHECK (handler->getActions().invoke (juce::AccessibilityActionType::press));
    CHECK (b.isListening());
    CHECK (b.isLatched());
    CHECK (handler->getCurrentState().isChecked());
    b.setReadout (kDelta + " -30.0 rms / -20.0 pk dBFS");
    CHECK (handler->getValueInterface()->getCurrentValueAsString() == "On, " + kDelta + " -30.0 rms / -20.0 pk dBFS");
    CHECK (handler->getActions().invoke (juce::AccessibilityActionType::press));
    CHECK (! b.isListening());
    CHECK (b.getReadout().isEmpty());
    CHECK (ends == 4);

    // A latch ends when the button is disabled or hidden.
    handler->getActions().invoke (juce::AccessibilityActionType::toggle);
    CHECK (b.isLatched());
    b.setEnabled (false);
    CHECK (! b.isListening());
    handler->getActions().invoke (juce::AccessibilityActionType::press); // disabled: no latch
    CHECK (! b.isListening());
    b.setEnabled (true);
    handler->getActions().invoke (juce::AccessibilityActionType::press);
    b.setVisible (false);
    CHECK (! b.isListening());
    b.setVisible (true);
    CHECK (ends == 6);

    // The mouse takes a latch over: its release ends it.
    handler->getActions().invoke (juce::AccessibilityActionType::press);
    b.setState (juce::Button::buttonDown);
    CHECK (b.isListening());
    CHECK (! b.isLatched());
    b.setState (juce::Button::buttonOver);
    CHECK (! b.isListening());
    // A mouse hold that the button is hidden under ends at once, once.
    b.setState (juce::Button::buttonDown);
    b.setVisible (false);
    CHECK (! b.isListening());
    b.setState (juce::Button::buttonNormal);
    CHECK (starts == ends);
    CHECK (starts == 8);
    b.setVisible (true);

    // A hold ended from outside (a strip switch, the safety timer) stays
    // ended while the mouse is still down; the next press starts again.
    b.setState (juce::Button::buttonDown);
    CHECK (b.isListening());
    b.stop();
    CHECK (! b.isListening());
    CHECK (b.getToggleState() == false);
    b.setState (juce::Button::buttonOver); // the mouse comes up: nothing more
    CHECK (! b.isListening());
    b.setState (juce::Button::buttonDown);
    CHECK (b.isListening());
    b.setState (juce::Button::buttonNormal);
    CHECK (! b.isListening());
    CHECK (starts == ends);
    CHECK (starts == 10);
}

TEST_CASE ("App UI: a module card's delta listen plays that module's delta on the selected strip, with its level on the note line (S08)")
{
    const flubapptest::TempFolder temp;
    EngineController c (headlessOptions (temp));
    const int strip = singleStrip (c, "Music");
    loadPreset (c, strip, "Club Loud");
    TestSignalGenerator source (c.getHost().getSampleRate());
    source.setProgramme (strip, TestSignalGenerator::Programme::Music, -12.0f);
    ui::ModuleRack rack (c);
    rack.setSize (1400, 240);
    rack.updateFromEngine();
    auto* maxCard = findCard (rack, "max");
    auto* virtCard = findCard (rack, "virt");
    REQUIRE (maxCard != nullptr);
    REQUIRE (virtCard != nullptr);
    CHECK (! virtCard->getDeltaButton().isVisible()); // no slot of its own
    auto& delta = maxCard->getDeltaButton();
    CHECK (delta.isVisible());
    CHECK (delta.isEnabled());
    CHECK (delta.getTitle() == "Delta: hold to hear only what this module adds");
    CHECK (maxCard->getLocalBounds().contains (delta.getBounds()));

    auto& chain = c.getChain (strip);
    delta.setState (juce::Button::buttonDown);
    const int moduleRequest = chain.getDeltaListenRequest();
    CHECK (moduleRequest >= ProcessingChain::kDeltaModule);
    render (c, source, 0.6);
    rack.updateFromEngine();
    const auto note = maxCard->getNoteText();
    std::cerr << "    Club Loud, the Loudness Maximizer's delta: \"" << note << "\"\n";
    CHECK (note.startsWith (kDelta + " "));
    CHECK (c.getDeltaReadout (strip).rmsDb > -80.0f);

    // The header's delta held as well: the module keeps the strip while held
    // and gives it back on release.
    c.setDeltaListen (true);
    CHECK (chain.getDeltaListenRequest() == moduleRequest);
    delta.setState (juce::Button::buttonNormal);
    CHECK (chain.getDeltaListenRequest() == ProcessingChain::kDeltaChain);
    c.setDeltaListen (false);
    CHECK (chain.getDeltaListenRequest() == ProcessingChain::kDeltaOff);
    rack.updateFromEngine();
    CHECK (! maxCard->getNoteText().startsWith (kDelta));

    // The rack's release (a strip switch, an engine change) ends a hold.
    delta.setState (juce::Button::buttonDown);
    CHECK (chain.getDeltaListenRequest() == moduleRequest);
    rack.releaseListening();
    CHECK (! delta.isListening());
    CHECK (chain.getDeltaListenRequest() == ProcessingChain::kDeltaOff);
    delta.setState (juce::Button::buttonNormal);
    CHECK (chain.getDeltaListenRequest() == ProcessingChain::kDeltaOff);
}

TEST_CASE ("App: a held delta listen carries over to a rebuilt engine and a new strip layout; a module's ends with the layout (S08)")
{
    const flubapptest::TempFolder temp;
    EngineController c (headlessOptions (temp));
    CHECK (! c.setModuleDeltaListen (0, VirtualizerOn, true)); // no delta of its own
    CHECK (everyStrip (c, ProcessingChain::kDeltaOff));
    c.setDeltaListen (true);
    CHECK (everyStrip (c, ProcessingChain::kDeltaChain));
    c.getHost().reconfigure(); // new chains
    CHECK (flubapptest::pumpMessagesUntil ([&] { return everyStrip (c, ProcessingChain::kDeltaChain); }, 1500));
    CHECK (c.setModuleDeltaListen (0, EqOn, true));
    CHECK (c.getChain (0).getDeltaListenRequest() >= ProcessingChain::kDeltaModule);
    c.setStripLayout (AudioEngineHost::defaultStripLayout());
    CHECK (flubapptest::pumpMessagesUntil ([&] { return everyStrip (c, ProcessingChain::kDeltaChain); }, 1500));
    c.setModuleDeltaListen (0, EqOn, false); // the card's late release changes nothing
    CHECK (everyStrip (c, ProcessingChain::kDeltaChain));
    c.setDeltaListen (false);
    CHECK (everyStrip (c, ProcessingChain::kDeltaOff));
}
