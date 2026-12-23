// Flubsound Pro - delta listen (docs/13 S08): the hold-to-listen Δ button.
//
// While the Δ is held the engine plays only what Flubsound adds: the
// processed sound minus the time-aligned original (ProcessingChain::
// setDeltaListen), so the limiter, the clipper or Warmth can be heard on
// their own. The header's Δ (beside Bypass, global like it) takes every
// strip; a module card's Δ takes that module alone on the selected strip
// (setModuleDeltaListen). The engine crossfades in and out over 30 ms, so
// neither the press nor the release clicks.
//
// Keyboard: hold Space or Return while the button has the focus. A screen
// reader's press (and its toggle action) latches it instead: the button
// stays lit, reads "On" with the delta's level as its value, and the next
// press ends it. Like the module card's ear it never sticks: a hold or a
// latch ends when the button is hidden or disabled, when a key hold loses
// the focus, and when the app goes to the background (a 10 Hz check); a
// mouse hold ended that way stays ended until the next press.
// Momentary: no parameter, nothing stored, never part of a preset.
#pragma once

#include "Widgets.h"

#include <juce_gui_basics/juce_gui_basics.h>

#include <functional>
#include <memory>

namespace flub::app::ui
{
class DeltaButton : public IconButton, private juce::Timer
{
public:
    DeltaButton (const juce::String& accessibleTitle, IconButton::Style buttonStyle = IconButton::Style::Ghost);
    ~DeltaButton() override;

    /** Called with true when a hold (or a latch) starts and with false when
        it ends; every start gets exactly one end. */
    std::function<void (bool on)> onDelta;

    bool isListening() const noexcept { return listening; }
    bool isLatched() const noexcept { return latched; }
    /** Ends a hold or a latch now (a strip switch, a reconfiguration). */
    void stop();
    /** Starts or ends the latch: what the screen reader's press does. */
    void toggleLatch();
    /** The delta's level while it plays (the screen reader's value). */
    void setReadout (const juce::String& newReadout);
    juce::String getReadout() const { return readout; }

    /** The Δ glyph on the 24 x 24 icon grid. */
    static Icon icon();

    bool keyPressed (const juce::KeyPress& key) override;
    bool keyStateChanged (bool anyKeyDown) override;
    void focusLost (FocusChangeType cause) override;
    void enablementChanged() override;
    void visibilityChanged() override;
    std::unique_ptr<juce::AccessibilityHandler> createAccessibilityHandler() override;

protected:
    void buttonStateChanged() override;

private:
    class Accessibility;

    void start();
    void end();
    void setLit (bool on);
    void timerCallback() override;

    bool listening = false, keyHeld = false, latched = false, startedInForeground = false;
    bool updatingToggle = false, ignoreHeldMouse = false;
    juce::String readout;
};

/** The delta's level as the header and the module cards show it while it
    plays: "Δ -31.2 rms / -18.0 pk dBFS" (RMS over 300 ms and the sample
    peak, ProcessingChain::getDeltaRmsDb / getDeltaPeakDb); below
    kDeltaSilentDb "Δ below -120 dBFS". */
juce::String formatDeltaReadout (float rmsDb, float peakDb);
inline constexpr float kDeltaSilentDb = -120.0f;
} // namespace flub::app::ui
