// Flubsound Pro - the device correction's loudness at the listener's ear
// (docs/13 S03). See CorrectionLoudness.h.
#include "flub/dsp/CorrectionLoudness.h"

#include "flub/analysis/LoudnessMeter.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <complex>

namespace flub::earloudness
{
namespace
{
struct Point
{
    double hz, db;
};

// A Harman-type over-ear target at the eardrum, relative to 1 kHz: a bass
// shelf of about +6 dB below 60 Hz, flat from 400 Hz to 1 kHz, the ear gain
// peaking near +9.5 dB at 3 kHz, falling to 0 dB at 10 kHz and -10 dB at
// 20 kHz. Our own smoothed approximation on 1/3-octave points; it only
// weighs the correction's frequencies (where the ear hears the programme),
// so a dB here or there moves the estimate by hundredths of an LU.
constexpr std::array<Point, 29> kTarget { { { 20.0, 6.0 },     { 40.0, 6.0 },     { 60.0, 5.8 },     { 80.0, 5.4 },    { 100.0, 4.8 },
                                            { 125.0, 3.9 },    { 160.0, 2.7 },    { 200.0, 1.7 },    { 250.0, 1.0 },   { 315.0, 0.5 },
                                            { 400.0, 0.2 },    { 500.0, 0.0 },    { 630.0, -0.2 },   { 800.0, -0.2 },  { 1000.0, 0.0 },
                                            { 1250.0, 0.6 },   { 1600.0, 2.0 },   { 2000.0, 4.5 },   { 2500.0, 7.8 },  { 3000.0, 9.5 },
                                            { 3500.0, 9.4 },   { 4000.0, 8.6 },   { 5000.0, 6.4 },   { 6300.0, 4.2 },  { 8000.0, 2.0 },
                                            { 10000.0, 0.2 },  { 12500.0, -2.4 }, { 16000.0, -6.0 }, { 20000.0, -10.0 } } };

constexpr int kPointsPerOctave = 24;

double powerOf (double db) noexcept { return std::pow (10.0, 0.1 * db); }
} // namespace

double targetDb (double freqHz) noexcept
{
    if (! std::isfinite (freqHz) || freqHz <= kTarget.front().hz)
        return kTarget.front().db;
    if (freqHz >= kTarget.back().hz)
        return kTarget.back().db;
    size_t i = 1;
    while (kTarget[i].hz < freqHz)
        ++i;
    const auto& a = kTarget[i - 1];
    const auto& b = kTarget[i];
    const double t = std::log (freqHz / a.hz) / std::log (b.hz / a.hz);
    return a.db + t * (b.db - a.db);
}

Estimate estimate (const CorrectionCurve& curve, double preampDb, double sampleRate) noexcept
{
    const double sr = sampleRate > 0.0 && std::isfinite (sampleRate) ? sampleRate : 48000.0;
    const double preamp = std::isfinite (preampDb) ? preampDb : 0.0;
    const double lo = 20.0, hi = std::max (lo, std::min (20000.0, 0.45 * sr));
    const auto k1 = LoudnessMeter::kWeightingStage1 (sr), k2 = LoudnessMeter::kWeightingStage2 (sr);
    const double octaves = std::log2 (hi / lo);
    const int steps = std::max (1, static_cast<int> (std::ceil (octaves * kPointsPerOctave)));

    // The filters' designs, once. Bells and shelves model the headphone's
    // deviation from the target (the headphone alone plays target - them);
    // pass, notch and all-pass filters are not a deviation of the headphone:
    // they only shape the corrected side.
    const int n = std::clamp (curve.numFilters, 0, CorrectionCurve::kMaxFilters);
    std::array<SvfCoeffs, CorrectionCurve::kMaxFilters> designs {};
    for (int i = 0; i < n; ++i)
        designs[static_cast<size_t> (i)] = CorrectionCurve::design (curve.filters[static_cast<size_t> (i)], sr);

    // Energies at the ear (pink: every log-spaced point weighs the same).
    double corrected = 0.0, compare = 0.0, off = 0.0;
    for (int i = 0; i <= steps; ++i)
    {
        const double f = lo * std::exp2 (octaves * static_cast<double> (i) / static_cast<double> (steps));
        const double k = std::norm (k1.response (f, sr) * k2.response (f, sr));
        const double w = powerOf (targetDb (f)) * (std::isfinite (k) ? k : 0.0);
        for (int ch = 0; ch < 2; ++ch)
        {
            const auto mask = ch == 0 ? CorrectionFilter::kLeft : CorrectionFilter::kRight;
            double deviation = 0.0, shaping = 0.0;
            for (int j = 0; j < n; ++j)
            {
                const auto& filter = curve.filters[static_cast<size_t> (j)];
                if ((filter.channels & mask) == 0)
                    continue;
                const double db = designs[static_cast<size_t> (j)].magnitudeDb (f, sr);
                if (filter.type == CorrectionFilterType::Peak || filter.type == CorrectionFilterType::LowShelf
                    || filter.type == CorrectionFilterType::HighShelf)
                    deviation += db;
                else
                    shaping += db;
            }
            if (! std::isfinite (deviation))
                deviation = 0.0;
            shaping = std::isfinite (shaping) ? std::max (shaping, -120.0) : 0.0;
            const double gain = curve.gainDb[static_cast<size_t> (ch)] + preamp;
            corrected += w * powerOf (gain + shaping);
            compare += w * powerOf (gain - deviation);
            off += w * powerOf (-deviation);
        }
    }

    Estimate e;
    if (corrected > 0.0 && compare > 0.0 && off > 0.0)
    {
        e.compareTrimDb = 10.0 * std::log10 (corrected / compare);
        e.levelDb = 10.0 * std::log10 (corrected / off);
    }
    if (! std::isfinite (e.compareTrimDb))
        e.compareTrimDb = 0.0;
    if (! std::isfinite (e.levelDb))
        e.levelDb = 0.0;
    return e;
}
} // namespace flub::earloudness
