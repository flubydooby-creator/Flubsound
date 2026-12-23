// Flubsound Pro - the width stage's polarity guard: control-rate decisions
// (the header holds the model; docs/03 section 7.3.1 the numbers behind it).
#include "flub/dsp/WidthGuard.h"

#include "flub/common/Math.h"

#include <algorithm>
#include <cmath>

namespace flub
{
namespace
{
constexpr double kSplitHz[] = { 700.0, 2200.0, 6500.0 };

// The decision's average: long enough that a pad detuned by 0.5 Hz (its M
// and S trade level every 2 s) stays inside the play below.
constexpr float kSlowMs = 1500.0f;
constexpr float kFastMs = 5.0f;     // a new onset
constexpr float kRecentMs = 100.0f; // a quieter passage
constexpr float kOpenMs = 60.0f, kCloseMs = 1.0f; // the share's own glide

constexpr float kLevelPlay = 1.41253754f; // 1.5 dB on r = M^2 / S^2
constexpr float kPannedPlay = 0.2f;       // on q = |MS| / S^2

constexpr float kRoomGain = 0.8f;                       // S' <= 0.8 M (-2 dB)
constexpr float kBalanced = 0.5f, kOneSided = 0.8f;     // q: the room is full .. gone
constexpr float kCoherentNoise = 0.05f;                 // q's error per sqrt (r - q^2), settled
constexpr float kMaskedGain = 0.06f, kMaskedOffset = 0.1f;
constexpr float kFastFarGain = 1.25f;

constexpr float kOnsetRatio = 10.0f; // a new sound: its side 10 dB over the mean's
constexpr float kMemoryRatio = 2.0f; // a quieter passage: 3 dB under the mean

constexpr float kSilence = 1.0e-12f;    // mean square of a silent side band (-120 dBFS)
constexpr float kPowerFloor = 1.0e-30f; // averages below this are flushed
constexpr float kStateFloor = 1.0e-15f; // filter states below -300 dBFS are flushed
constexpr float kShareSnap = 1.0e-5f;   // the glide lands exactly

float flushed (float v, float floor) noexcept { return std::abs (v) < floor ? 0.0f : v; }

void flush (SvfState& s) noexcept
{
    s.ic1 = flushed (s.ic1, kStateFloor);
    s.ic2 = flushed (s.ic2, kStateFloor);
}
} // namespace

void WidthGuard::Means::add (float m, float s, float c, float k) noexcept
{
    mm = flushed (m + k * (mm - m), kPowerFloor);
    ss = flushed (s + k * (ss - s), kPowerFloor);
    ms = flushed (c + k * (ms - c), kPowerFloor);
}

float WidthGuard::Means::quieterEar() const noexcept { return std::max (0.0f, mm + ss - 2.0f * std::abs (ms)); }

void WidthGuard::prepare (double sampleRate) noexcept
{
    for (size_t i = 0; i < split.size(); ++i)
        split[i] = SvfCoeffs::make (FilterType::LowPass, kSplitHz[i], 0.70710678, 0.0, sampleRate);
    const auto perTick = [sampleRate] (float ms) {
        return static_cast<float> (std::exp (-static_cast<double> (kInterval) / (static_cast<double> (ms) * 0.001 * sampleRate)));
    };
    const auto ticks = [sampleRate] (float ms) {
        return static_cast<float> (static_cast<double> (ms) * 0.001 * sampleRate / static_cast<double> (kInterval));
    };
    slowTicks = ticks (kSlowMs);
    fastTicks = ticks (kFastMs);
    slowCoeff = perTick (kSlowMs);
    fastCoeff = perTick (kFastMs);
    recentCoeff = perTick (kRecentMs);
    openCoeff = perTick (kOpenMs);
    closeCoeff = perTick (kCloseMs);
    reset();
}

void WidthGuard::reset() noexcept
{
    midShape.reset();
    sideShape.reset();
    midSplit.fill ({});
    sideSplit.fill ({});
    for (auto* a : { &sumMM, &sumSS, &sumMS, &level, &panned, &age, &share, &shareEnd, &step })
        a->fill (0.0f);
    slow.fill ({});
    fast.fill ({});
    recent.fill ({});
}

float WidthGuard::bandCap (size_t b) noexcept
{
    const Means& now = fast[b];
    const Means& mean = slow[b];
    if (now.ss < kSilence || mean.ss < kSilence)
    {
        level[b] = 0.0f; // the next sound sets the play's positions afresh
        return 0.0f;
    }
    const float r = mean.mm / mean.ss, q = std::abs (mean.ms) / mean.ss;
    if (level[b] > 0.0f)
    {
        level[b] = std::clamp (level[b], r / kLevelPlay, r * kLevelPlay);
        panned[b] = std::clamp (panned[b], q - kPannedPlay, q + kPannedPlay);
    }
    else
    {
        level[b] = r;
        panned[b] = q;
    }
    // A mean younger than kSlowMs is less certain: its error shrinks with the
    // square root of the time it has seen.
    const float noise = kCoherentNoise * std::sqrt (std::max (0.0f, r - q * q));
    const float young = noise * (std::sqrt (slowTicks / age[b]) - 1.0f);

    const float balanced = std::clamp ((kOneSided - panned[b] - young) / (kOneSided - kBalanced), 0.0f, 1.0f);
    const float room = balanced * (kRoomGain * std::sqrt (level[b]) - 1.0f - young);
    const float coherent = q - 1.0f - noise - young;
    const float masked = kMaskedGain * std::sqrt (mean.quieterEar() / mean.ss) - kMaskedOffset;
    const float onset = kFastFarGain * std::sqrt (now.quieterEar() / now.ss);
    return std::min (std::max ({ room, coherent, masked, 0.0f }), onset);
}

void WidthGuard::tick() noexcept
{
    constexpr float perSample = 1.0f / static_cast<float> (kInterval);
    for (size_t b = 0; b < kBands; ++b)
    {
        const float mm = sumMM[b] * perSample, ss = sumSS[b] * perSample, ms = sumMS[b] * perSample;
        sumMM[b] = sumSS[b] = sumMS[b] = 0.0f;
        fast[b].add (mm, ss, ms, fastCoeff);
        recent[b].add (mm, ss, ms, recentCoeff);
        // A true mean while it is young, then a one-pole average.
        age[b] = std::min (age[b] + 1.0f, slowTicks);
        slow[b].add (mm, ss, ms, std::min (slowCoeff, 1.0f - 1.0f / age[b]));
        // A side much louder than the mean is a new sound, and a much quieter
        // passage is not to be judged by the loud one before it: both start
        // the mean again from the last few ms.
        if (fast[b].ss > kOnsetRatio * slow[b].ss || recent[b].power() * kMemoryRatio < slow[b].power())
        {
            slow[b] = fast[b];
            age[b] = std::min (age[b], fastTicks);
        }

        const float cap = bandCap (b);
        const float target = cap > lift ? 1.0f : (cap > 0.0f ? cap / lift : 0.0f); // lift is 0 while the mono safety holds the width at 1
        const float from = shareEnd[b];
        float to = target + (target < from ? closeCoeff : openCoeff) * (from - target);
        if (std::abs (to - target) < kShareSnap)
            to = target;
        share[b] = from; // where the last ramp was heading, without its rounding
        step[b] = (to - from) * perSample;
        shareEnd[b] = to;
    }
}

bool WidthGuard::sanitise() noexcept
{
    float sum = midShape.ic1 + midShape.ic2 + sideShape.ic1 + sideShape.ic2;
    for (size_t i = 0; i < split.size(); ++i)
        sum += midSplit[i].ic1 + midSplit[i].ic2 + sideSplit[i].ic1 + sideSplit[i].ic2;
    for (size_t b = 0; b < kBands; ++b)
        sum += sumMM[b] + sumSS[b] + sumMS[b];
    if (! std::isfinite (sum))
        return false;
    flush (midShape);
    flush (sideShape);
    for (size_t i = 0; i < split.size(); ++i)
    {
        flush (midSplit[i]);
        flush (sideSplit[i]);
    }
    return true;
}
} // namespace flub
