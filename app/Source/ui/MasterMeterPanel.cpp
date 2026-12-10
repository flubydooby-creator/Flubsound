#include "MasterMeterPanel.h"

#include "Theme.h"
#include "Widgets.h"

#include <cmath>

namespace flub::app::ui
{
namespace
{
constexpr float kGateLufs = -70.0f; // BS.1770's absolute gate: "--.-" at or below it

float finiteOr (float v, float fallback)
{
    return std::isfinite (v) ? v : fallback;
}

/** Sanitised copy: non-finite readings become "no reading". */
flub::MasterMeter::Readings sanitised (const flub::MasterMeter::Readings& r)
{
    auto s = r;
    s.momentaryLufs = finiteOr (r.momentaryLufs, flub::MasterMeter::kNoReading);
    s.shortTermLufs = finiteOr (r.shortTermLufs, flub::MasterMeter::kNoReading);
    s.integratedLufs = finiteOr (r.integratedLufs, flub::MasterMeter::kNoReading);
    s.loudnessRangeLu = finiteOr (r.loudnessRangeLu, 0.0f);
    s.maxMomentaryLufs = finiteOr (r.maxMomentaryLufs, flub::MasterMeter::kNoReading);
    s.maxShortTermLufs = finiteOr (r.maxShortTermLufs, flub::MasterMeter::kNoReading);
    s.truePeakDb = finiteOr (r.truePeakDb, flub::MasterMeter::kNoReading);
    s.truePeakMaxDb = finiteOr (r.truePeakMaxDb, flub::MasterMeter::kNoReading);
    s.measuredSeconds = std::isfinite (r.measuredSeconds) ? r.measuredSeconds : 0.0;
    return s;
}
} // namespace

MasterMeterPanel::MasterMeterPanel()
{
    setTitle ("Master meter");
    setDescription (describe ({}));
    setOpaque (false);
    Style::set (resetButton, "chip");
    Style::describe (resetButton, "Reset the master meter",
                     "Start a new measurement of what leaves for the device: integrated loudness, LRA, PLR, the maxima and the "
                     "true-peak hold");
    resetButton.onClick = [this]
    {
        if (onResetRequested != nullptr)
            onResetRequested();
    };
    addAndMakeVisible (resetButton);
}

bool MasterMeterPanel::differs (const flub::MasterMeter::Readings& a, const flub::MasterMeter::Readings& b) noexcept
{
    const auto moved = [] (float x, float y) { return std::abs (x - y) >= 0.05f; };
    return moved (a.momentaryLufs, b.momentaryLufs) || moved (a.shortTermLufs, b.shortTermLufs) || moved (a.integratedLufs, b.integratedLufs)
           || moved (a.loudnessRangeLu, b.loudnessRangeLu) || moved (a.truePeakMaxDb, b.truePeakMaxDb) || a.resets != b.resets
           || a.isRangeProvisional() != b.isRangeProvisional();
}

void MasterMeterPanel::update (const flub::MasterMeter::Readings& readings, double dtSeconds)
{
    const auto dt = static_cast<float> (juce::jlimit (0.0, 0.25, dtSeconds));
    shown = sanitised (readings);
    sinceRepaint += dt;
    sinceDescription += dt;
    // Read by eye: 20 Hz is plenty (as the loudness panel).
    if (differs (shown, painted) && sinceRepaint >= 0.05f)
    {
        sinceRepaint = 0.0f;
        repaint();
    }
    // Screen readers get the values in the description, at most once a second.
    if (sinceDescription >= 1.0f)
    {
        sinceDescription = 0.0f;
        if (const auto text = describe (shown); text != getDescription())
            setDescription (text);
    }
}

juce::String MasterMeterPanel::formatRange (float rangeLu, double measuredSeconds)
{
    const float lu = std::isfinite (rangeLu) ? juce::jmax (0.0f, rangeLu) : 0.0f;
    return (flub::LoudnessMeter::isRangeProvisional (measuredSeconds) ? "~" : "") + juce::String (lu, 1);
}

juce::String MasterMeterPanel::formatPlr (float truePeakMaxDb, float integratedLufs)
{
    flub::MasterMeter::Readings r;
    r.truePeakMaxDb = truePeakMaxDb;
    r.integratedLufs = integratedLufs;
    const float plr = r.plrDb();
    return plr >= flub::MasterMeter::kNoPlr ? juce::String ("--") : juce::String (plr, 1);
}

juce::String MasterMeterPanel::formatDuration (double seconds)
{
    const auto total = static_cast<juce::int64> (std::isfinite (seconds) && seconds > 0.0 ? std::floor (seconds) : 0.0);
    const auto h = total / 3600, m = (total / 60) % 60, s = total % 60;
    if (h > 0)
        return juce::String (h) + " h " + juce::String (m).paddedLeft ('0', 2) + " min";
    if (m > 0)
        return juce::String (m) + " min " + juce::String (s) + " s";
    return juce::String (s) + " s";
}

juce::String MasterMeterPanel::describe (const flub::MasterMeter::Readings& in)
{
    const auto r = sanitised (in);
    const auto lufs = [] (float v) { return v <= kGateLufs ? juce::String ("no reading") : juce::String (v, 1) + " LUFS"; };
    juce::String t;
    t << "Master meter, what leaves for the output device (after the strip gains, the correction and the master limiter). "
      << "Momentary " << lufs (r.momentaryLufs) << ", short-term " << lufs (r.shortTermLufs) << ", integrated " << lufs (r.integratedLufs)
      << ". True-peak maximum "
      << (r.truePeakMaxDb <= -99.0f ? juce::String ("none") : juce::String (r.truePeakMaxDb, 1) + " dBTP") << ". Loudness range "
      << juce::String (juce::jmax (0.0f, r.loudnessRangeLu), 1) << " LU"
      << (r.isRangeProvisional() ? " (provisional: the first 60 s of a measurement)" : "") << ". PLR "
      << (formatPlr (r.truePeakMaxDb, r.integratedLufs) == "--" ? juce::String ("not yet") : formatPlr (r.truePeakMaxDb, r.integratedLufs) + " dB")
      << ". Max momentary " << lufs (r.maxMomentaryLufs) << ", max short-term " << lufs (r.maxShortTermLufs) << ". Measured for "
      << formatDuration (r.measuredSeconds) << " since the reset.";
    return t;
}

juce::String MasterMeterPanel::getTooltip()
{
    if (resetButton.getBounds().toFloat().contains (getMouseXYRelative().toFloat()))
        return resetButton.getTooltip();
    return "What leaves for the output device: the final mix after the strip gains (and a comparison's trim), the headphone "
           "correction and the master limiter. The LEVELS and LOUDNESS panels above read the selected strip before all of that.\n"
           "M momentary (400 ms), S short-term (3 s), I integrated since the reset. TP: true-peak maximum since the reset. "
           "LRA: loudness range, shown with ~ while it is provisional (its first 60 s). PLR: TP max - I.\n"
           "Max momentary "
           + Theme::formatLufs (shown.maxMomentaryLufs) + ", max short-term " + Theme::formatLufs (shown.maxShortTermLufs)
           + " LUFS (10 ms steps). Measured for " + formatDuration (shown.measuredSeconds)
           + ". Reset (or click I) starts a new measurement.";
}

void MasterMeterPanel::resized()
{
    auto r = getLocalBounds().toFloat().reduced (14.0f, 8.0f);
    const bool compact = r.getHeight() < 66.0f;
    captionArea = r.removeFromTop (compact ? 16.0f : 18.0f);
    smallRow = r.removeFromBottom (compact ? 17.0f : 20.0f);
    bigRow = r;
    resetButton.setBounds (captionArea.removeFromRight (52.0f).withSizeKeepingCentre (52.0f, juce::jmin (18.0f, captionArea.getHeight()))
                               .getSmallestIntegerContainer());
}

void MasterMeterPanel::paint (juce::Graphics& g)
{
    painted = shown;
    Theme::drawPanel (g, getLocalBounds().toFloat());
    const auto status = Theme::statusColours (*this);
    const auto accent = Theme::accent (*this);
    const auto plain = Palette::text.withAlpha (0.9f);

    {
        auto caption = captionArea.withTrimmedRight (static_cast<float> (resetButton.getWidth()) + 6.0f);
        const float w = Theme::drawCaption (g, "MASTER", caption);
        g.setColour (Palette::faint);
        g.setFont (Theme::font (10.5f));
        g.drawText ("to the device", caption.withTrimmedLeft (w + 8.0f), juce::Justification::centredLeft, true);
    }

    // M / S / I: a faint letter, then the value (the integrated one in the accent).
    {
        auto row = bigRow;
        const float colW = row.getWidth() / 3.0f;
        const float size = juce::jlimit (14.0f, 24.0f, row.getHeight() * 0.72f);
        const auto column = [&] (const juce::String& name, float lufs, bool emphasise)
        {
            auto c = row.removeFromLeft (colW);
            const auto area = c;
            g.setColour (Palette::faint);
            g.setFont (Theme::font (11.0f));
            const float nw = juce::GlyphArrangement::getStringWidth (g.getCurrentFont(), name) + 4.0f;
            g.drawText (name, c.removeFromLeft (nw), juce::Justification::centredLeft, false);
            g.setColour (lufs <= kGateLufs ? Palette::faint : (emphasise ? accent : Palette::text));
            g.setFont (Theme::numeric (size));
            g.drawText (Theme::formatLufs (lufs), c, juce::Justification::centredLeft, true);
            return area;
        };
        column ("M", shown.momentaryLufs, false);
        column ("S", shown.shortTermLufs, false);
        integratedArea = column ("I", shown.integratedLufs, true);
    }

    // TP / LRA / PLR.
    {
        auto row = smallRow;
        const float colW = row.getWidth() / 3.0f;
        const auto item = [&] (const juce::String& name, const juce::String& value, juce::Colour colour)
        {
            auto c = row.removeFromLeft (colW);
            g.setColour (Palette::faint);
            g.setFont (Theme::font (10.5f));
            const float nw = juce::GlyphArrangement::getStringWidth (g.getCurrentFont(), name) + 4.0f;
            g.drawText (name, c.removeFromLeft (nw), juce::Justification::centredLeft, false);
            g.setColour (colour);
            g.setFont (Theme::numeric (12.0f, false));
            g.drawText (value, c, juce::Justification::centredLeft, true);
        };
        const bool peak = shown.truePeakMaxDb > -99.0f;
        item ("TP", Theme::formatDb (shown.truePeakMaxDb, 1), ! peak ? Palette::faint : (shown.truePeakMaxDb > -1.0f ? status.hot : plain));
        item ("LRA", formatRange (shown.loudnessRangeLu, shown.measuredSeconds), shown.isRangeProvisional() ? Palette::faint : plain);
        const auto plr = formatPlr (shown.truePeakMaxDb, shown.integratedLufs);
        item ("PLR", plr, plr == "--" ? Palette::faint : plain);
    }
}

void MasterMeterPanel::mouseUp (const juce::MouseEvent& e)
{
    if (integratedArea.contains (e.position) && onResetRequested != nullptr)
        onResetRequested();
}
} // namespace flub::app::ui
