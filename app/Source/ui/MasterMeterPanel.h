// Flubsound Pro - the MASTER meter (docs/13 S15; docs/06 §6.7.1).
//
// What actually leaves for the output device: the final mix after the strip
// gains (with the comparison trims), the device correction, the master
// limiter and the hearing guard's cap (flub::MasterMeter, run by
// AudioEngineHost on the device buffer). The strips' own meters (LEVELS,
// LOUDNESS) read before all of that.
//
//   MASTER  to the device                                  [Reset]
//   M -14.2     S -13.9     I -14.0  LUFS
//   TP -1.0     LRA ~6.3    PLR 13.0
//
//   M / S / I  momentary (400 ms), short-term (3 s) and integrated loudness
//              since the reset (EBU R128 / BS.1770; "--.-" at or below
//              -70 LUFS)
//   TP         true-peak maximum since the reset (dBTP, red above -1)
//   LRA        loudness range since the reset, "~" and faint while it is
//              provisional (its first 60 s, EBU Tech 3342)
//   PLR        peak-to-loudness ratio = TP max - I ("--" until both exist)
//
// Reset (the button, or a click on I) starts a new measurement: integrated,
// LRA, PLR, the maxima and the true-peak hold (MasterMeter::requestReset).
// The max momentary / short-term (10 ms steps) and how long the measurement
// has run are in the tooltip and the accessible description. Values repaint
// at most every 0.05 s and only when one moved by 0.05 or more.
//
// MainComponent places it at the bottom right, under the right column, in the
// row of the output history (which then ends at the centre column); like the
// history it is left out below 700 px of height (docs/06 §3.3).
#pragma once

#include "flub/analysis/MasterMeter.h"

#include <juce_gui_basics/juce_gui_basics.h>

#include <functional>

namespace flub::app::ui
{
class MasterMeterPanel : public juce::Component, public juce::SettableTooltipClient
{
public:
    MasterMeterPanel();

    /** Once per display frame. */
    void update (const flub::MasterMeter::Readings& readings, double dtSeconds);

    /** Reset button / click on I: start a new measurement. */
    std::function<void()> onResetRequested;

    // ---- Text (tests, the loudness panel shares the LRA / PLR forms) ----
    /** "6.3", or "~6.3" while provisional (the first 60 s of a measurement). */
    static juce::String formatRange (float rangeLu, double measuredSeconds);
    /** TP max - I as "13.0", or "--" while either is missing (I at or below
        -70 LUFS, no peak). */
    static juce::String formatPlr (float truePeakMaxDb, float integratedLufs);
    /** "2 min 14 s" / "45 s" / "1 h 02 min". */
    static juce::String formatDuration (double seconds);
    /** The accessible description / tooltip text of these readings. */
    static juce::String describe (const flub::MasterMeter::Readings& readings);

    /** Displayed values (tests). */
    const flub::MasterMeter::Readings& getShown() const noexcept { return shown; }
    juce::TextButton& getResetButton() noexcept { return resetButton; }

    juce::String getTooltip() override;
    void paint (juce::Graphics& g) override;
    void resized() override;
    void mouseUp (const juce::MouseEvent& e) override;

private:
    static bool differs (const flub::MasterMeter::Readings& a, const flub::MasterMeter::Readings& b) noexcept;

    flub::MasterMeter::Readings shown, painted;
    float sinceRepaint = 0.0f, sinceDescription = 0.0f;
    juce::TextButton resetButton { "Reset" };
    juce::Rectangle<float> captionArea, bigRow, smallRow, integratedArea;
};
} // namespace flub::app::ui
