#include "LoudnessPanel.h"

#include "MasterMeterPanel.h"
#include "Theme.h"
#include "engine/EngineController.h"

#include "flub/engine/MeterBus.h"
#include "flub/engine/Protection.h"

#include <cmath>
#include <vector>

namespace flub::app::ui
{
namespace
{
constexpr float kGrReleaseDbPerSecond = 18.0f;

float finiteOr (float v, float fallback)
{
    return std::isfinite (v) ? v : fallback;
}

bool differs (float a, float b, float tolerance)
{
    return std::abs (a - b) > tolerance;
}

/** The dose row repaints on what it shows: 0.5 dB, 0.1 % of the allowance, the flags. */
bool hearingDiffers (const LoudnessPanel::HearingReadout& a, const LoudnessPanel::HearingReadout& b)
{
    return a.known != b.known || a.capOn != b.capOn || a.capActive != b.capActive || a.capDbA != b.capDbA
           || differs (a.levelDbA, b.levelDbA, 0.5f) || std::abs (a.doseToday - b.doseToday) >= 0.001;
}
} // namespace

LoudnessPanel::LoudnessPanel()
{
    setTitle ("Loudness and dynamics");
    setDescription ("LUFS momentary, short-term and integrated loudness, loudness range, gain reduction and stereo correlation.");
    setOpaque (false);
}

void LoudnessPanel::update (const MeterSnapshot& s, double dtSeconds)
{
    const auto dt = static_cast<float> (juce::jlimit (0.0, 0.25, dtSeconds));
    const float release = kGrReleaseDbPerSecond * dt;
    auto followGr = [release] (float& value, float target)
    {
        // Reductions are <= 0: jump down instantly, recover at a fixed rate.
        target = juce::jmin (0.0f, finiteOr (target, 0.0f));
        value = juce::jmin (target, value + release);
    };

    shown.active = s.active;
    if (hearingSource != nullptr)
        shown.hearing = hearingSource(); // docs/11 E32 (c)
    shown.momentary = finiteOr (s.momentaryLufs, -160.0f);
    shown.shortTerm = finiteOr (s.shortTermLufs, -160.0f);
    shown.integrated = finiteOr (s.integratedLufs, -160.0f);
    shown.range = finiteOr (s.loudnessRangeLu, 0.0f);
    shown.loudnessSeconds = std::isfinite (s.loudnessSeconds) ? static_cast<double> (s.loudnessSeconds) : 0.0;
    shown.truePeakMax = finiteOr (s.outTruePeakMaxDb, -160.0f);
    shown.autoLevel = finiteOr (s.autoLevelGainDb, 0.0f);
    shown.inShortTerm = finiteOr (s.inShortTermLufs, -160.0f);
    shown.preamp = finiteOr (s.autoPreampDb, 0.0f);
    {
        // Time share with the maximizer's limiter more than 1 dB down: an
        // exponential average of "active" over about kLimiterActiveSeconds,
        // on the raw (unheld) reading of each frame.
        const bool limiting = s.active && finiteOr (s.maxGainReductionDb, 0.0f) < kLimiterActiveThresholdDb;
        shown.limiterActive += ((limiting ? 1.0f : 0.0f) - shown.limiterActive) * (1.0f - std::exp (-dt / kLimiterActiveSeconds));
    }

    followGr (shown.comp, s.active ? s.compGainReductionDb : 0.0f);
    followGr (shown.limiter, s.active ? s.maxGainReductionDb : 0.0f);
    followGr (shown.glue, s.active ? s.glueGainReductionDb : 0.0f);
    followGr (shown.bass, s.active ? s.bassProtectionDb : 0.0f);
    followGr (shown.master, s.active ? s.masterGainReductionDb : 0.0f);
    shown.compUp = juce::jmax (s.active ? finiteOr (s.compUpwardGainDb, 0.0f) : 0.0f, shown.compUp - release);
    // What the Safety Governor weighs: measured THD+N of the saturator and the
    // clipper, floored by the clipper's clip-energy ratio (03 §14.5).
    const float distortion = juce::jmax (finiteOr (s.distortionDb, -160.0f), finiteOr (s.clipEnergyRatioDb, -160.0f));
    shown.clip = juce::jmax (s.active ? distortion : -160.0f, shown.clip - release * 2.0f);
    shown.harmonics = juce::jmax (s.active ? finiteOr (s.harmonicsDb, -160.0f) : -160.0f, shown.harmonics - release * 2.0f);

    // The measured loop (docs/11 E06 / E07): readings are 3 s averages, shown as they are.
    shown.strength = s.governorStrength;
    shown.residual = finiteOr (s.governorDriveResidualDb, -160.0f);
    shown.residualBudget = finiteOr (s.governorResidualBudgetDb, -35.0f);
    shown.plr = finiteOr (s.governorPlrDb, flub::MeterBus::governorNoReading);
    shown.plrBudget = finiteOr (s.governorPlrBudgetDb, 0.0f);
    for (size_t b = 0; b < shown.lift.size(); ++b)
    {
        shown.lift[b] = finiteOr (s.tonalLiftDb[b], -160.0f);
        shown.liftBudget[b] = finiteOr (s.tonalBudgetDb[b], 3.0f);
    }

    const float smooth = 1.0f - std::exp (-dt / 0.15f);
    shown.correlation += (juce::jlimit (-1.0f, 1.0f, finiteOr (s.correlation, 1.0f)) - shown.correlation) * smooth;
    shown.width += (juce::jlimit (0.0f, 3.0f, finiteOr (s.effectiveWidth, 1.0f)) - shown.width) * smooth;

    const bool changed = shown.active != painted.active || differs (shown.momentary, painted.momentary, 0.05f)
                         || differs (shown.shortTerm, painted.shortTerm, 0.05f) || differs (shown.integrated, painted.integrated, 0.05f)
                         || differs (shown.range, painted.range, 0.05f) || differs (shown.truePeakMax, painted.truePeakMax, 0.05f)
                         || differs (shown.autoLevel, painted.autoLevel, 0.05f) || differs (shown.inShortTerm, painted.inShortTerm, 0.05f)
                         || differs (shown.limiterActive, painted.limiterActive, 0.005f) || differs (shown.preamp, painted.preamp, 0.05f)
                         || differs (shown.harmonics, painted.harmonics, 0.1f) || differs (shown.comp, painted.comp, 0.02f)
                         || differs (shown.compUp, painted.compUp, 0.02f) || differs (shown.limiter, painted.limiter, 0.02f)
                         || differs (shown.glue, painted.glue, 0.02f) || differs (shown.clip, painted.clip, 0.1f)
                         || differs (shown.bass, painted.bass, 0.02f) || differs (shown.master, painted.master, 0.02f)
                         || differs (shown.correlation, painted.correlation, 0.005f) || differs (shown.width, painted.width, 0.005f)
                         || shown.strength != painted.strength || differs (shown.residual, painted.residual, 0.1f)
                         || differs (shown.plr, painted.plr, 0.05f) || differs (shown.lift[0], painted.lift[0], 0.05f)
                         || differs (shown.lift[1], painted.lift[1], 0.05f) || differs (shown.lift[2], painted.lift[2], 0.05f)
                         || hearingDiffers (shown.hearing, painted.hearing)
                         || flub::LoudnessMeter::isRangeProvisional (shown.loudnessSeconds)
                                != flub::LoudnessMeter::isRangeProvisional (painted.loudnessSeconds);
    // Loudness readouts are read by eye: 20 Hz is plenty and halves the paint cost.
    sinceRepaint += dt;
    if (changed && sinceRepaint >= 0.05f)
    {
        sinceRepaint = 0.0f;
        repaint();
    }
}

void LoudnessPanel::setHearing (const HearingReadout& readout)
{
    const bool relayout = readout.known != shown.hearing.known;
    const bool changed = hearingDiffers (readout, shown.hearing);
    shown.hearing = readout;
    if (relayout || changed)
        repaint();
}

LoudnessPanel::HearingReadout LoudnessPanel::hearingReadoutOf (const EngineController& controller)
{
    const auto info = controller.getHearing();
    HearingReadout r;
    r.known = info.known;
    r.levelDbA = info.levelDbA;
    r.doseToday = info.doseToday;
    r.capOn = info.capEnabled;
    r.capActive = info.capActive;
    r.capDbA = info.capDbA;
    return r;
}

juce::String LoudnessPanel::formatDose (double fraction)
{
    const double pct = std::isfinite (fraction) ? juce::jmax (0.0, fraction) * 100.0 : 0.0;
    return (pct < 10.0 ? juce::String (pct, 1) : juce::String (juce::roundToInt (pct))) + " %";
}

void LoudnessPanel::reset()
{
    shown = {};
    painted = {};
    repaint();
}

juce::String LoudnessPanel::formatPlr (float plrDb, float budgetDb)
{
    if (! std::isfinite (plrDb) || plrDb >= flub::MeterBus::governorNoReading * 0.5f)
        return "--";
    return juce::String (plrDb, 1) + (budgetDb > 0.0f ? " / " + juce::String (budgetDb, 0) : juce::String());
}

juce::String LoudnessPanel::formatBrightness (const std::array<float, 3>& lift)
{
    juce::StringArray parts;
    for (const float l : lift)
    {
        if (! std::isfinite (l) || l <= -150.0f)
            return "--";
        parts.add (Theme::formatSignedDb (l, 1));
    }
    return parts.joinIntoString (" ");
}

juce::String LoudnessPanel::describeLimiterActive (float share01)
{
    const int pct = juce::roundToInt (juce::jlimit (0.0f, 1.0f, std::isfinite (share01) ? share01 : 0.0f) * 100.0f);
    return "Limiter active " + juce::String (pct) + " % of the last " + juce::String (juce::roundToInt (kLimiterActiveSeconds))
           + " s: the share of time the maximizer's limiter takes more than " + juce::String (juce::roundToInt (-kLimiterActiveThresholdDb))
           + " dB off. Above about 10 % it eats the enhancement; the automatic preamp (Settings > Processing) takes the boosts "
             "back before it.";
}

juce::String LoudnessPanel::getTooltip()
{
    if (limiterActiveArea.contains (getMouseXYRelative().toFloat()))
        return describeLimiterActive (shown.limiterActive);
    if (rangeArea.contains (getMouseXYRelative().toFloat()))
        return "Loudness range (EBU Tech 3342): the spread of the short-term loudness since the reset. Shown with ~ while it is "
               "provisional, its first 60 s.";
    if (plrArea.contains (getMouseXYRelative().toFloat()))
        return "PLR, the peak-to-loudness ratio: the true-peak maximum minus the integrated loudness, since the reset. The lower "
               "it is, the more the peaks are held down against the loudness.";
    if (doseShown && doseArea.contains (getMouseXYRelative().toFloat()))
        return "An estimate from the output, the system volume and the headset's sensitivity (Settings > Hearing), not a "
               "measurement: the level now, today's dose against the WHO reference of 80 dB(A) for 40 hours a week, and the "
               "listening-level cap.";
    return SettableTooltipClient::getTooltip();
}

juce::String LoudnessPanel::formatInOutDelta (float inLufs, float outLufs)
{
    if (! std::isfinite (inLufs) || ! std::isfinite (outLufs) || inLufs <= -70.0f || outLufs <= -70.0f)
        return "--";
    return Theme::formatSignedDb (outLufs - inLufs, 1) + " LU";
}

void LoudnessPanel::drawLevelRow (juce::Graphics& g, juce::Rectangle<float> row, const juce::String& name, float levelDb, float budgetDb,
                                  juce::Colour colour)
{
    const float nameWidth = juce::jmin (84.0f, row.getWidth() * 0.36f);
    g.setColour (Palette::muted);
    g.setFont (Theme::font (11.5f));
    g.drawText (name, row.removeFromLeft (nameWidth), juce::Justification::centredLeft, true);
    auto valueArea = row.removeFromRight (46.0f);
    auto bar = row.withSizeKeepingCentre (row.getWidth(), juce::jmin (6.0f, row.getHeight() - 6.0f));
    g.setColour (Palette::well);
    g.fillRoundedRectangle (bar, 2.0f);
    const float amount = juce::jlimit (0.0f, 1.0f, (levelDb + 60.0f) / 50.0f); // -60 .. -10 dB
    const bool hasBudget = budgetDb > -60.0f;
    if (amount > 0.001f)
    {
        g.setColour (hasBudget && levelDb > budgetDb ? Theme::statusColours (*this).hot : colour);
        g.fillRoundedRectangle (bar.withWidth (juce::jmax (2.0f, bar.getWidth() * amount)), 2.0f);
    }
    if (hasBudget)
    {
        const float budgetX = bar.getX() + bar.getWidth() * (budgetDb + 60.0f) / 50.0f;
        g.setColour (Palette::muted.withAlpha (0.7f));
        g.fillRect (budgetX - 0.5f, bar.getY() - 2.0f, 1.0f, bar.getHeight() + 4.0f);
    }
    g.setFont (Theme::numeric (11.5f, false));
    g.setColour (levelDb > -60.0f ? Palette::text : Palette::faint);
    g.drawText (levelDb > -60.0f ? juce::String (juce::roundToInt (levelDb)) : juce::String ("-inf"), valueArea, juce::Justification::centredRight,
                false);
}

void LoudnessPanel::drawGainReductionRow (juce::Graphics& g, juce::Rectangle<float> row, const juce::String& name, float reductionDb,
                                          float rangeDb, float upwardDb)
{
    const float nameWidth = juce::jmin (84.0f, row.getWidth() * 0.36f);
    const float valueWidth = 46.0f;
    g.setColour (Palette::muted);
    g.setFont (Theme::font (11.5f));
    g.drawText (name, row.removeFromLeft (nameWidth), juce::Justification::centredLeft, true);
    auto valueArea = row.removeFromRight (valueWidth);

    auto bar = row.withSizeKeepingCentre (row.getWidth(), juce::jmin (6.0f, row.getHeight() - 6.0f));
    g.setColour (Palette::well);
    g.fillRoundedRectangle (bar, 2.0f);

    const float amount = juce::jlimit (0.0f, 1.0f, -reductionDb / rangeDb);
    if (amount > 0.001f)
    {
        g.setColour (Theme::statusColours (*this).warn);
        g.fillRoundedRectangle (bar.withWidth (juce::jmax (2.0f, bar.getWidth() * amount)), 2.0f);
    }
    if (upwardDb > 0.05f)
    {
        const float up = juce::jlimit (0.0f, 1.0f, upwardDb / rangeDb);
        g.setColour (Theme::accent (*this).withAlpha (0.85f));
        g.fillRoundedRectangle (bar.withLeft (bar.getRight() - bar.getWidth() * up), 2.0f);
    }

    g.setFont (Theme::numeric (11.5f, false));
    g.setColour (amount > 0.001f ? Palette::text : Palette::faint);
    g.drawText (reductionDb < -0.05f ? juce::String (reductionDb, 1) : juce::String ("0.0"), valueArea, juce::Justification::centredRight, false);
}

void LoudnessPanel::paint (juce::Graphics& g)
{
    painted = shown;
    Theme::drawPanel (g, getLocalBounds().toFloat());
    const auto accent = Theme::accent (*this);
    const auto status = Theme::statusColours (*this); // follows the meter palette

    auto r = getLocalBounds().toFloat().reduced (14.0f, 12.0f);
    const int grRows = 7, stereoRows = 2, protectionRows = 2;
    // Compact when the full layout does not fit (a short window with a
    // banner): smaller captions, readouts and gaps, rows down to 12 px. The
    // PROTECTION section (a caption, a gap and two rows) only when it fits.
    constexpr float kFullFixed = 18.0f + 60.0f + 20.0f + 20.0f + 10.0f + 18.0f + 10.0f + 18.0f; // captions / readouts / gaps
    // docs/11 E32 (c): the dose row, only while the hearing guard knows the sensitivity.
    doseShown = shown.hearing.known;
    const float doseH = doseShown ? 20.0f : 0.0f;
    const bool compact = r.getHeight() < kFullFixed + doseH + 14.0f * static_cast<float> (grRows + stereoRows);
    const float captionH = compact ? 16.0f : 18.0f, bigH = compact ? 46.0f : 60.0f, gapH = compact ? 4.0f : 10.0f;
    const float minRowH = compact ? 12.0f : 14.0f;
    const float fixedWithout = 3.0f * captionH + bigH + 20.0f + 20.0f + doseH + 2.0f * gapH;
    protectionShown = r.getHeight() >= fixedWithout + captionH + gapH + minRowH * static_cast<float> (grRows + stereoRows + protectionRows);
    const float fixed = fixedWithout + (protectionShown ? captionH + gapH : 0.0f);
    const int rows = grRows + stereoRows + (protectionShown ? protectionRows : 0);
    const float rowH = juce::jlimit (minRowH, 22.0f, (r.getHeight() - fixed) / static_cast<float> (rows));

    // ---- Loudness ----
    Theme::drawCaption (g, "LOUDNESS", r.removeFromTop (captionH));
    {
        auto big = r.removeFromTop (bigH);
        const float colW = big.getWidth() / 3.0f;
        auto column = [&] (const juce::String& name, float lufs, bool emphasise) -> juce::Rectangle<float>
        {
            auto c = big.removeFromLeft (colW);
            const auto area = c;
            Theme::drawCaption (g, name, c.removeFromTop (14.0f), Palette::faint);
            g.setColour (lufs <= -70.0f ? Palette::faint : (emphasise ? accent : Palette::text));
            g.setFont (Theme::numeric (emphasise ? 25.0f : 21.0f));
            g.drawText (Theme::formatLufs (lufs), c.removeFromTop (30.0f), juce::Justification::centredLeft, false);
            if (c.getHeight() >= 10.0f) // no unit line when compact
            {
                g.setColour (Palette::faint);
                g.setFont (Theme::font (10.0f));
                g.drawText ("LUFS", c, juce::Justification::topLeft, false);
            }
            return area;
        };
        column ("MOMENT.", shown.momentary, false);
        column ("SHORT", shown.shortTerm, true);
        integratedArea = column ("INTEGR.", shown.integrated, false);
    }
    auto item = [&g] (juce::Rectangle<float>& row, float colW, const juce::String& name, const juce::String& value, juce::Colour colour)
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
    {
        // LRA (provisional for 60 s), TP, PLR (always; docs/13 S15) and AUTO,
        // each as wide as its text plus an equal share of the rest. When the
        // four do not fit (the narrow right column), TP is left out: LEVELS
        // above shows the same true-peak maximum.
        auto row = r.removeFromTop (20.0f);
        const auto plain = Palette::text.withAlpha (0.9f);
        struct Item
        {
            juce::String name, value;
            juce::Colour colour;
            juce::Rectangle<float>* area = nullptr;
        };
        const bool provisional = flub::LoudnessMeter::isRangeProvisional (shown.loudnessSeconds);
        const auto plr = MasterMeterPanel::formatPlr (shown.truePeakMax, shown.integrated);
        std::vector<Item> items {
            { "LRA", MasterMeterPanel::formatRange (shown.range, shown.loudnessSeconds), provisional ? Palette::faint : plain, &rangeArea },
            { "TP", Theme::formatDb (shown.truePeakMax, 1), shown.truePeakMax > -1.0f ? status.hot : plain },
            { "PLR", plr, plr == "--" ? Palette::faint : plain, &plrArea },
            { "AUTO", Theme::formatSignedDb (shown.autoLevel, 1), plain },
        };
        const auto captionFont = Theme::font (10.5f), valueFont = Theme::numeric (12.0f, false);
        const auto widthOf = [&] (const Item& it)
        {
            return juce::GlyphArrangement::getStringWidth (captionFont, it.name) + 4.0f
                   + juce::GlyphArrangement::getStringWidth (valueFont, it.value) + 6.0f;
        };
        float needed = 0.0f;
        for (const auto& it : items)
            needed += widthOf (it);
        if (needed > row.getWidth())
        {
            needed -= widthOf (items[1]);
            items.erase (items.begin() + 1);
        }
        const float spare = juce::jmax (0.0f, row.getWidth() - needed) / static_cast<float> (items.size());
        paintedLoudnessRow.clearQuick();
        rangeArea = plrArea = {};
        for (const auto& it : items)
        {
            const float colW = widthOf (it) + spare;
            if (it.area != nullptr)
                *it.area = row.withWidth (colW);
            item (row, colW, it.name, it.value, it.colour);
            paintedLoudnessRow.add (it.name + " " + it.value);
        }
    }
    {
        // What the strip does to loudness: short-term out - in, the limiter's
        // active share and the automatic preamp (docs/11 E38 / E11).
        auto row = r.removeFromTop (20.0f);
        const float colW = row.getWidth() / 3.0f;
        const auto plain = Palette::text.withAlpha (0.9f);
        const auto delta = formatInOutDelta (shown.active ? shown.inShortTerm : -160.0f, shown.shortTerm);
        item (row, colW * 1.25f, "IN>OUT", delta, delta == "--" ? Palette::faint : plain);
        const int limitPct = juce::roundToInt (shown.limiterActive * 100.0f);
        limiterActiveArea = row.withWidth (colW * 0.85f);
        item (row, colW * 0.85f, "LIM", juce::String (limitPct) + "%", limitPct > 10 ? status.warn : plain);
        item (row, colW * 0.9f, "PRE", shown.preamp < -0.05f ? Theme::formatSignedDb (shown.preamp, 1) : juce::String ("off"),
              shown.preamp < -0.05f ? plain : Palette::faint);
    }
    if (doseShown)
    {
        // The hearing guard's estimate (docs/11 E32 (c)): level now, today's
        // dose (warn from the whole weekly allowance), the cap.
        auto row = r.removeFromTop (doseH);
        doseArea = row;
        const float colW = row.getWidth() / 3.0f;
        const auto plain = Palette::text.withAlpha (0.9f);
        const bool level = shown.hearing.levelDbA > -500.0f;
        item (row, colW * 1.1f, "EST.", level ? juce::String (juce::roundToInt (shown.hearing.levelDbA)) + " dB(A)" : juce::String ("--"),
              level ? plain : Palette::faint);
        item (row, colW * 0.95f, "DOSE", formatDose (shown.hearing.doseToday), shown.hearing.doseToday >= 1.0 ? status.warn : plain);
        item (row, colW * 0.95f, "CAP", shown.hearing.capOn ? juce::String (juce::roundToInt (shown.hearing.capDbA)) : juce::String ("off"),
              shown.hearing.capActive ? status.warn : (shown.hearing.capOn ? plain : Palette::faint));
    }
    // ---- Dynamics ----
    r.removeFromTop (gapH);
    Theme::drawCaption (g, "GAIN REDUCTION", r.removeFromTop (captionH));
    drawGainReductionRow (g, r.removeFromTop (rowH), "Compressor", shown.comp, 12.0f, shown.compUp);
    drawGainReductionRow (g, r.removeFromTop (rowH), "Limiter", shown.limiter, 12.0f);
    drawGainReductionRow (g, r.removeFromTop (rowH), "Glue", shown.glue, 12.0f);
    drawGainReductionRow (g, r.removeFromTop (rowH), "Bass protect", shown.bass, 12.0f);
    drawGainReductionRow (g, r.removeFromTop (rowH), "Master", shown.master, 12.0f);
    // Distortion: measured THD+N of saturator + clipper (floored by the
    // clip-energy ratio), against the Safety Governor's budget; harmonics:
    // what the bass harmonics and the air exciter add on purpose.
    // Its budget is marked at Off only: Normal / Strict govern the audible
    // residual (PROTECTION below) against the mode's budget instead.
    drawLevelRow (g, r.removeFromTop (rowH), "Distortion", shown.clip, shown.strength == 0 ? flub::SafetyGovernor::kDistortionBudgetDb : -160.0f,
                  status.warn.withAlpha (0.8f));
    drawLevelRow (g, r.removeFromTop (rowH), "Harmonics", shown.harmonics, -160.0f, accent.withAlpha (0.8f));

    // ---- Protection: the measured loop's readings (docs/11 E06 / E07) ----
    if (protectionShown)
    {
        static const char* strengths[] = { "OFF", "NORMAL", "STRICT" };
        r.removeFromTop (gapH);
        Theme::drawCaption (g, juce::String ("PROTECTION  ") + strengths[juce::jlimit (0, 2, shown.strength)], r.removeFromTop (captionH));
        if (shown.strength == 0)
        {
            auto rows2 = r.removeFromTop (rowH * 2.0f);
            g.setColour (Palette::faint);
            g.setFont (Theme::font (11.0f));
            g.drawFittedText ("Measured at protection strength Normal or Strict (click the governor chip).", rows2.toNearestInt(),
                              juce::Justification::centredLeft, 2, 1.0f);
        }
        else
        {
            drawLevelRow (g, r.removeFromTop (rowH), "Audible dist.", shown.residual, shown.residualBudget, status.warn.withAlpha (0.8f));
            auto row = r.removeFromTop (rowH);
            const float colW = row.getWidth() * 0.5f;
            const auto plain = Palette::text.withAlpha (0.9f);
            const bool plrKnown = shown.plr < flub::MeterBus::governorNoReading * 0.5f;
            item (row, colW * 0.8f, "PLR", formatPlr (shown.plr, shown.plrBudget),
                  ! plrKnown ? Palette::faint : (shown.plrBudget > 0.0f && shown.plr < shown.plrBudget ? status.hot : plain));
            bool overBudget = false;
            for (size_t b = 0; b < shown.lift.size(); ++b)
                overBudget = overBudget || (shown.lift[b] > -150.0f && shown.lift[b] > shown.liftBudget[b]);
            const auto bright = formatBrightness (shown.lift);
            item (row, colW * 1.2f, "BRIGHT", bright, bright == "--" ? Palette::faint : (overBudget ? status.hot : plain));
        }
    }

    // ---- Stereo ----
    r.removeFromTop (gapH);
    Theme::drawCaption (g, "STEREO", r.removeFromTop (captionH));
    {
        auto row = r.removeFromTop (rowH);
        const float nameWidth = juce::jmin (84.0f, row.getWidth() * 0.36f);
        g.setColour (Palette::muted);
        g.setFont (Theme::font (11.5f));
        g.drawText ("Correlation", row.removeFromLeft (nameWidth), juce::Justification::centredLeft, true);
        auto valueArea = row.removeFromRight (46.0f);
        auto bar = row.withSizeKeepingCentre (row.getWidth(), juce::jmin (8.0f, row.getHeight() - 4.0f));
        g.setColour (Palette::well);
        g.fillRoundedRectangle (bar, 2.0f);
        const float centreX = bar.getCentreX();
        const float x = centreX + shown.correlation * bar.getWidth() * 0.5f;
        const auto colour = shown.correlation < 0.0f ? status.hot : (shown.correlation < 0.3f ? status.warn : status.safe);
        g.setColour (colour.withAlpha (0.35f));
        g.fillRect (juce::Rectangle<float>::leftTopRightBottom (juce::jmin (centreX, x), bar.getY(), juce::jmax (centreX, x), bar.getBottom()));
        g.setColour (Palette::muted.withAlpha (0.6f));
        g.fillRect (centreX - 0.5f, bar.getY() - 2.0f, 1.0f, bar.getHeight() + 4.0f);
        g.setColour (colour);
        g.fillRoundedRectangle (juce::Rectangle<float> (3.0f, bar.getHeight() + 6.0f).withCentre ({ x, bar.getCentreY() }), 1.5f);
        g.setFont (Theme::numeric (11.5f, false));
        g.setColour (Palette::text);
        g.drawText (juce::String (shown.correlation, 2), valueArea, juce::Justification::centredRight, false);
    }
    {
        auto row = r.removeFromTop (rowH);
        const float nameWidth = juce::jmin (84.0f, row.getWidth() * 0.36f);
        g.setColour (Palette::muted);
        g.setFont (Theme::font (11.5f));
        g.drawText ("Width", row.removeFromLeft (nameWidth), juce::Justification::centredLeft, true);
        auto valueArea = row.removeFromRight (46.0f);
        auto bar = row.withSizeKeepingCentre (row.getWidth(), juce::jmin (6.0f, row.getHeight() - 6.0f));
        g.setColour (Palette::well);
        g.fillRoundedRectangle (bar, 2.0f);
        const float amount = juce::jlimit (0.0f, 1.0f, shown.width / 2.0f); // 0 .. 200 %
        g.setColour (accent.withAlpha (0.85f));
        g.fillRoundedRectangle (bar.withWidth (juce::jmax (2.0f, bar.getWidth() * amount)), 2.0f);
        g.setColour (Palette::muted.withAlpha (0.6f));
        g.fillRect (bar.getCentreX() - 0.5f, bar.getY() - 2.0f, 1.0f, bar.getHeight() + 4.0f); // 100 %
        g.setFont (Theme::numeric (11.5f, false));
        g.setColour (Palette::text);
        g.drawText (juce::String (juce::roundToInt (shown.width * 100.0f)) + "%", valueArea, juce::Justification::centredRight, false);
    }
}

void LoudnessPanel::mouseUp (const juce::MouseEvent& e)
{
    if (integratedArea.contains (e.position) && onResetRequested != nullptr)
        onResetRequested();
}
} // namespace flub::app::ui
