// docs/13 S03: a fair Compare for the headphone correction, and the
// correction's level at the listener's ear.
//
// Compare plays the sound without the correction's filters. Matching it on
// the signal would get it backwards: a correction that cuts where the
// headphone is too loud and lifts its dips plays LOUDER on the wire but
// quieter at the ear. So DeviceCorrection estimates the loudness at the ear
// of a headphone that the curve brings to a stored Harman-type target
// (headphone = target - curve), K-weighted, on pink programme, and trims
// the Compare side by the difference.
//
// Measured here at a SIMULATED ear: pink noise through the correction
// (corrected / Compare / off) and then through a simulated headphone, whose
// response is another Harman-type target (built from filter sections, not
// from the stored table), with +-1.5 dB of unit-and-fit ripple, minus the
// curve; BS.1770 integrated loudness of what reaches the ear. Every curve
// here is synthetic: no third-party measurement data is bundled.
#include "TestFramework.h"
#include "TestSignals.h"

#include "flub/analysis/LoudnessMeter.h"
#include "flub/common/Math.h"
#include "flub/dsp/CorrectionLoudness.h"
#include "flub/dsp/DeviceCorrection.h"
#include "flub/dsp/Svf.h"
#include "flub/io/ParametricEqText.h"

#include <cmath>
#include <iostream>
#include <memory>
#include <string>
#include <vector>

using namespace flub;
using namespace flubtest;

namespace
{
constexpr double kFs = 48000.0;

// Made-up values with the main moves of a published correction for a closed
// wireless gaming headset: about -6.4 dB at 125 Hz, +5.3 dB near 400 Hz,
// +3.2 dB at 1.75 kHz, -5.1 dB at 6.9 kHz, a high shelf, preamp -6.5 dB.
constexpr const char* kHeadsetLike = "Preamp: -6.5 dB\n"
                                     "Filter 1: ON PK Fc 125 Hz Gain -6.7 dB Q 1.10\n"
                                     "Filter 2: ON PK Fc 400 Hz Gain 5.7 dB Q 1.70\n"
                                     "Filter 3: ON PK Fc 1750 Hz Gain 3.4 dB Q 0.90\n"
                                     "Filter 4: ON PK Fc 6900 Hz Gain -5.6 dB Q 1.20\n"
                                     "Filter 5: ON HSC Fc 12000 Hz Gain 4.0 dB Q 0.70\n";

// A bass-heavy correction (the CLI demo's example shape) and a single treble boost.
constexpr const char* kBassHeavy = "Filter 1: ON LSC Fc 105 Hz Gain 6.0 dB Q 0.70\n"
                                   "Filter 2: ON PK Fc 3000 Hz Gain -4.0 dB Q 1.40\n";
constexpr const char* kTrebleBell = "Filter 1: ON PK Fc 3000 Hz Gain 6.0 dB Q 1.00\n";

std::string firstLine (const char* text)
{
    const std::string t (text);
    return t.substr (0, t.find ('\n'));
}

CorrectionCurve parseOrFail (const char* text)
{
    CorrectionCurve c;
    const auto r = eqtext::parse (text, c);
    REQUIRE (r.ok);
    return c;
}

/** One SVF cascade (a simulated headphone). */
struct Cascade
{
    std::vector<SvfCoeffs> sections;
    std::vector<std::array<SvfState, 2>> states;

    void add (FilterType type, double freq, double q, double gainDb)
    {
        sections.push_back (SvfCoeffs::make (type, freq, q, gainDb, kFs));
        states.push_back ({});
    }

    void process (Planar& buf)
    {
        for (size_t s = 0; s < sections.size(); ++s)
            for (int c = 0; c < buf.numChannels(); ++c)
            {
                auto& state = states[s][static_cast<size_t> (c)];
                for (auto& x : buf.ch[static_cast<size_t> (c)])
                    x = svfTick (sections[s], state, x);
            }
    }
};

/** The simulated headphone: another Harman-type target (sections, within
    0.75 dB of the stored table), unit / fit ripple, minus the curve's
    filters (an RBJ bell or shelf with the opposite gain is its exact
    inverse; the file's Preamp is the correction's, not the headphone's). */
Cascade simulatedHeadphone (const CorrectionCurve& curve)
{
    Cascade h;
    h.add (FilterType::LowShelf, 150.0, 0.68, 6.0);
    h.add (FilterType::Bell, 2850.0, 1.6, 6.1);
    h.add (FilterType::Bell, 4400.0, 0.97, 6.0);
    h.add (FilterType::HighShelf, 14600.0, 0.66, -10.0);
    h.add (FilterType::Bell, 60.0, 1.0, 1.5); // fit-dependent bass
    h.add (FilterType::Bell, 800.0, 2.0, 1.0);
    h.add (FilterType::Bell, 5000.0, 2.0, -1.0);
    for (int i = 0; i < curve.numFilters; ++i)
    {
        auto inverse = curve.filters[static_cast<size_t> (i)];
        REQUIRE (inverse.channels == CorrectionFilter::kBoth);
        inverse.gainDb = -inverse.gainDb;
        h.sections.push_back (CorrectionCurve::design (inverse, kFs));
        h.states.push_back ({});
    }
    return h;
}

enum class Side
{
    Corrected,
    Compare,
    Off
};

/** BS.1770 integrated loudness (LUFS) at the simulated ear: 5 s of pink
    noise at -20 dBFS RMS through the correction (the first 0.5 s, its
    settling, not measured), then the headphone. `wire`: of the correction's
    output instead. */
double loudnessAt (const CorrectionCurve& curve, Side side, bool wire = false)
{
    const int n = static_cast<int> (5.0 * kFs), skip = static_cast<int> (0.5 * kFs);
    Planar buf (2, n);
    buf.ch[0] = pinkNoise (n, 0.1f, 11);
    buf.ch[1] = pinkNoise (n, 0.1f, 12);
    buf.rebind();

    DeviceCorrectionSettings s;
    s.curve = curve;
    s.enabled = side != Side::Off;
    s.compare = side == Side::Compare;
    DeviceCorrection dc;
    dc.prepare ({ kFs, 512, 2 });
    dc.setSettingsNow (s);
    processInBlocks (dc, buf, 512);
    if (! wire)
    {
        auto headphone = simulatedHeadphone (curve);
        headphone.process (buf);
    }

    LoudnessMeter meter;
    meter.prepare (kFs, 2);
    meter.process (buf.block (skip, n - skip));
    return meter.getIntegratedLufs();
}
} // namespace

TEST_CASE ("DeviceCorrection (S03): Compare plays at the corrected side's loudness at a simulated ear (headset-like curve), within 0.3 LU")
{
    const auto curve = parseOrFail (kHeadsetLike);
    const double corrected = loudnessAt (curve, Side::Corrected), compare = loudnessAt (curve, Side::Compare);
    const double wire = loudnessAt (curve, Side::Corrected, true) - loudnessAt (curve, Side::Compare, true);
    // Its automatic preamp is 0 dB (the file's preamp covers the boost).
    const auto estimate = earloudness::estimate (curve, 0.0, kFs);
    const double wireUntrimmed = wire + estimate.compareTrimDb; // corrected - Compare without its trim
    std::cout << "    headset-like curve: at the ear Compare - corrected " << (compare - corrected) << " LU; on the wire corrected - Compare "
              << wire << " LU (" << wireUntrimmed << " LU without the trim); Compare trim " << estimate.compareTrimDb << " dB\n";
    CHECK (std::abs (compare - corrected) <= 0.3);
    // Matching on the signal would get it backwards: the corrected side is
    // louder on the wire, the uncorrected one louder at the ear.
    CHECK (wireUntrimmed > 0.5);
    CHECK (estimate.compareTrimDb < -0.5);
}

TEST_CASE ("DeviceCorrection (S03): the synthetic headset-like curve has the main moves of the published Stealth 600 Gen 3 correction")
{
    const auto curve = parseOrFail (kHeadsetLike);
    const auto filtersDb = [&curve] (double f) { return curve.responseDb (0, f, kFs) - static_cast<double> (curve.gainDb[0]); };
    std::cout << "    filters: 125 Hz " << filtersDb (125.0) << " dB, 400 Hz " << filtersDb (400.0) << " dB, 6.9 kHz " << filtersDb (6900.0)
              << " dB; preamp " << curve.gainDb[0] << " dB\n";
    CHECK_NEAR (filtersDb (125.0), -6.4, 0.2);
    CHECK_NEAR (filtersDb (400.0), 5.3, 0.2);
    CHECK_NEAR (filtersDb (6900.0), -5.1, 0.2);
    CHECK_NEAR (curve.gainDb[0], -6.5f, 1.0e-6f);
    CHECK (curve.gainDb[1] == curve.gainDb[0]);
}

TEST_CASE ("DeviceCorrection (S03): Compare plays at the corrected side's loudness at a simulated ear (bass-heavy curve), within 0.3 LU")
{
    const auto curve = parseOrFail (kBassHeavy);
    const double corrected = loudnessAt (curve, Side::Corrected), compare = loudnessAt (curve, Side::Compare);
    std::cout << "    bass-heavy curve: at the ear Compare - corrected " << (compare - corrected) << " LU\n";
    CHECK (std::abs (compare - corrected) <= 0.3);
}

TEST_CASE ("DeviceCorrection (S03): Compare plays at the corrected side's loudness at a simulated ear (treble bell), within 0.3 LU")
{
    const auto curve = parseOrFail (kTrebleBell);
    const double corrected = loudnessAt (curve, Side::Corrected), compare = loudnessAt (curve, Side::Compare);
    std::cout << "    +6 dB 3 kHz bell: at the ear Compare - corrected " << (compare - corrected) << " LU\n";
    CHECK (std::abs (compare - corrected) <= 0.3);
}

TEST_CASE ("DeviceCorrection (S03): the estimated level at the ear matches the simulated ear (headset-like curve), within 0.3 LU")
{
    const auto curve = parseOrFail (kHeadsetLike);
    DeviceCorrectionSettings s;
    s.curve = curve;
    DeviceCorrection dc;
    dc.prepare ({ kFs, 512, 2 });
    dc.setSettingsNow (s);
    const double simulated = loudnessAt (curve, Side::Corrected) - loudnessAt (curve, Side::Off);
    std::cout << "    headset-like curve: level at the ear, corrected - off: estimate " << dc.getEarLevelDb() << " dB, simulated ear "
              << simulated << " LU (Compare trim " << dc.getCompareTrimDb() << " dB, automatic preamp " << dc.getPreampDb() << " dB)\n";
    CHECK (std::abs (static_cast<double> (dc.getEarLevelDb()) - simulated) <= 0.3);
    // The same while comparing (Compare is matched to it); 0 while off.
    s.compare = true;
    dc.setSettingsNow (s);
    CHECK (std::abs (static_cast<double> (dc.getEarLevelDb()) - simulated) <= 0.3);
    s.enabled = false;
    dc.setSettingsNow (s);
    CHECK (dc.getEarLevelDb() == 0.0f);
    CHECK (dc.getCompareTrimDb() == 0.0f);
}

TEST_CASE ("DeviceCorrection (S03): a preamp alone is its own level at the ear; a curve's trim is a mean of its filters and never lifts Compare over the curve's maximum")
{
    // "Preamp: -6 dB" without filters: -6 dB at the ear, nothing to trim.
    DeviceCorrection dc;
    dc.prepare ({ kFs, 512, 2 });
    DeviceCorrectionSettings s;
    s.curve = parseOrFail ("Preamp: -6 dB\n");
    dc.setSettingsNow (s);
    CHECK_NEAR (dc.getEarLevelDb(), -6.0f, 1.0e-4f);
    CHECK_NEAR (dc.getCompareTrimDb(), 0.0f, 1.0e-4f);

    // Boost-only and cut-only curves: the trim lies between 0 and the
    // filters' extreme, and Compare's broadband gain stays at or under the
    // corrected side's maximum gain (getMaxGain of the same curve).
    for (const char* text : { "Filter: ON PK Fc 3000 Hz Gain 6 dB Q 1\n", "Filter: ON LSC Fc 105 Hz Gain 9 dB Q 0.7\n",
                              "Filter: ON PK Fc 125 Hz Gain -6.4 dB Q 1.1\nFilter: ON PK Fc 6900 Hz Gain -5.1 dB Q 1.2\n" })
    {
        s.curve = parseOrFail (text);
        s.compare = false;
        dc.setSettingsNow (s);
        const float corrected = dc.getMaxGain(), trim = dc.getCompareTrimDb();
        double lo = 0.0, hi = 0.0;
        for (double f = 20.0; f <= 20000.0; f *= 1.01)
        {
            lo = std::min (lo, s.curve.responseDb (0, f, kFs));
            hi = std::max (hi, s.curve.responseDb (0, f, kFs));
        }
        s.compare = true;
        dc.setSettingsNow (s);
        std::cout << "    " << firstLine (text) << ": trim " << trim << " dB (filters " << lo << " .. " << hi << " dB), Compare gain "
                  << gainToDb (dc.getMaxGain()) << " dB, corrected maximum " << gainToDb (corrected) << " dB\n";
        CHECK (trim >= lo - 1.0e-6);
        CHECK (trim <= hi + 1.0e-6);
        CHECK (dc.getMaxGain() <= corrected * 1.0001f);
    }
}

TEST_CASE ("DeviceCorrection (S03): pass, notch and all-pass filters keep the estimate finite and bounded")
{
    // They are not a deviation of the headphone (CorrectionLoudness.h): a
    // notch at a grid point must not read as an infinite dip of the headphone.
    const auto curve = parseOrFail ("Filter: ON HP Fc 20 Hz Q 0.7\nFilter: ON NO Fc 1000 Hz Q 4\nFilter: ON AP Fc 500 Hz Q 1\n"
                                    "Filter: ON PK Fc 3000 Hz Gain 3 dB Q 1\n");
    const auto e = earloudness::estimate (curve, -3.0, kFs);
    std::cout << "    HP + notch + all-pass + 3 dB bell: trim " << e.compareTrimDb << " dB, level " << e.levelDb << " dB\n";
    CHECK (std::isfinite (e.compareTrimDb));
    CHECK (std::isfinite (e.levelDb));
    CHECK (std::abs (e.compareTrimDb) < 3.0);
    CHECK (std::abs (e.levelDb + 3.0) < 3.0);
    // The stored target: +6 dB bass shelf, 0 dB at 1 kHz, the ear gain near +9.5 dB at 3 kHz.
    CHECK_NEAR (earloudness::targetDb (1000.0), 0.0, 1.0e-9);
    CHECK_NEAR (earloudness::targetDb (10.0), 6.0, 1.0e-9);
    CHECK_NEAR (earloudness::targetDb (3000.0), 9.5, 1.0e-9);
    CHECK (earloudness::targetDb (24000.0) == earloudness::targetDb (20000.0));
}
