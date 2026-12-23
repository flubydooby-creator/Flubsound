// Flubsound Pro - the width stage's polarity guard (docs/11 E12, docs/13 S05).
//
// Widening raises S against an untouched M. The side signal it adds,
//   d = HS_w (S) - S = (w - 1) e,   e = the shelf's added shape of S,
// lands in the quieter ear with inverted polarity as soon as S passes that
// ear's own share of M. The guard decides per band how much of d is applied:
//   returned signal = (w - 1) sum_b share_b e_b,   sum_b e_b = e
// share_b = min (1, cap_b / (w - 1)), where cap_b is the side lift (S' = (1 +
// cap) S) the band can take. With every share at 1 the stage is exactly the
// linear high shelf; with every share at 0 it returns exactly 0.
//
// Before S05 one broad band of per-sample peak followers did this: the guard
// rippled at twice the signal frequency and multiplied d at audio rate (two
// panned tones: -42 dB of intermodulation), and it compared levels only, so a
// hard-panned part under a louder centre was widened like any other.
//
// Bands: kBands complementary bands of e (three cascaded SVF low-passes at
// 700 / 2200 / 6500 Hz, each band what the low-pass passes of the rest), so
// equal shares sum to the unsplit shelf. The detectors read the same bands of
// M, filtered by the same shape.
//
// Decision, per band: means of M^2, S^2 and M S over 32 samples, averaged
// over 1.5 s. They are powers over many periods, not waveform peaks, so they
// stand still on steady sound. With
//   r = M^2 / S^2             the level of the centre over the side,
//   q = |MS| / S^2            where the side's content sits: 1 = hard-panned
//                             to one side, (1 + p) / (1 - p) = a source p
//                             times quieter in the other ear, 0 = balanced
//                             (diffuse, or as much on the left as the right),
//   f = M^2 + S^2 - 2 |MS|    the quieter ear's power in the band,
//   x = 0.05 sqrt (r - q^2) sqrt (1.5 s / age)   the estimate's own error
//                             (age: how long the average has run, <= 1.5 s),
// the side lift the band can take is the largest of
//   room      0.8 sqrt (r) - 1        S' stays 2 dB below M (what the old
//             guard reached on average on noise); full at q <= 0.5, gone at
//             q >= 0.8, where the side's content sits in one ear (less x
//             while the average is young)
//   coherent  q - 1 - x               a single panned source: until its far
//             ear is silent, never past it
//   masked    0.06 sqrt (f / S^2) - 0.1   what the far ear's own content
//             covers (a hard-panned part 6 dB under a centre: copy -23 dB)
// and at most 1.25 sqrt (f / S^2) of 5 ms averages, so a hard-panned onset
// with nothing else in the far ear closes the band at once.
//
// Steady: r and q pass a play (backlash) of +-1.5 dB / +-0.2 first. Beating
// partials move them within it, so the share does not move at all and the
// width stage is linear and time-invariant (no intermodulation).
// Changes: a side 10 dB over the mean's (a new sound) and a passage 3 dB
// under the mean (100 ms average; quiet ambience is not to be judged by the
// explosion before it) both start the average again. A young average is a
// true mean, and its larger x keeps the band closed until the estimate can be
// trusted (about 0.1 s). A band whose side is silent (-120 dBFS) closes. The
// share opens in 60 ms and closes in 1 ms.
//
// Control rate: tick() every kInterval samples of stream time (the owner's
// control tick), shares ramp linearly between ticks. Real-time safe.
#pragma once

#include "Svf.h"

#include <array>
#include <cmath>
#include <cstddef>

namespace flub
{
class WidthGuard
{
public:
    static constexpr size_t kBands = 4;
    static constexpr int kInterval = 32; // samples between tick() calls

    void prepare (double sampleRate) noexcept;
    void reset() noexcept;

    /** The added shape of the high shelf of gain `width` (> 1) at the low cut,
        g0 = tan (pi fc / fs). Two square roots and two divisions. */
    void design (float width, float g0) noexcept
    {
        const float a = std::sqrt (width);
        const float g = g0 * std::sqrt (a), k = kShelfK;
        shape.a1 = 1.0f / (1.0f + g * (g + k));
        shape.a2 = g * shape.a1;
        shape.a3 = g * shape.a2;
        // (A^2 - 1, k (1 - A) A, 1 - A^2) / (A^2 - 1), A^2 = width.
        shape.m0 = 1.0f;
        shape.m1 = -k * a / (1.0f + a);
        shape.m2 = -1.0f;
        lift = width - 1.0f;
    }

    /** The side signal to add for this sample. */
    float process (float mid, float side) noexcept
    {
        float m = svfTick (shape, midShape, mid), s = svfTick (shape, sideShape, side);
        float added = 0.0f, unused = 0.0f;
        for (size_t b = 0; b < kBands; ++b)
        {
            float mb = m, sb = s;
            if (b + 1 < kBands)
            {
                svfTickRaw (split[b], midSplit[b], m, unused, mb);
                svfTickRaw (split[b], sideSplit[b], s, unused, sb);
                m -= mb;
                s -= sb;
            }
            sumMM[b] += mb * mb;
            sumSS[b] += sb * sb;
            sumMS[b] += mb * sb;
            share[b] += step[b];
            added += share[b] * sb;
        }
        return lift * added;
    }

    /** Control tick: closes the interval's sums and moves the shares. */
    void tick() noexcept;

    /** State below -300 dBFS flushed to 0; false when it is not finite. */
    bool sanitise() noexcept;

    /** Share of the shelf's lift band b gets (0 .. 1; bands from low to high). */
    float getShare (int band) const noexcept { return share[static_cast<size_t> (band)]; }

private:
    static constexpr float kShelfK = 1.41421356f; // 1 / Q, Q = 1 / sqrt 2

    template <typename T>
    using PerBand = std::array<T, kBands>;

    struct Means
    {
        float mm = 0.0f, ss = 0.0f, ms = 0.0f;
        void add (float m, float s, float c, float k) noexcept;
        /** The quieter ear's power (R^2 = M^2 + S^2 - 2 MS). */
        float quieterEar() const noexcept;
        float power() const noexcept { return mm + ss; }
    };

    float bandCap (size_t b) noexcept;

    SvfCoeffs shape;
    SvfState midShape, sideShape;
    std::array<SvfCoeffs, kBands - 1> split;
    std::array<SvfState, kBands - 1> midSplit, sideSplit;
    float lift = 0.0f; // width - 1

    PerBand<float> sumMM {}, sumSS {}, sumMS {};
    PerBand<Means> slow, fast, recent;
    PerBand<float> level {}, panned {}; // r and q behind their play; level 0 = none yet
    PerBand<float> age {};              // ticks the slow average has run, up to slowTicks
    PerBand<float> share {}, shareEnd {}, step {};
    float slowTicks = 1.0f, fastTicks = 1.0f;
    float slowCoeff = 0.0f, fastCoeff = 0.0f, recentCoeff = 0.0f, openCoeff = 0.0f, closeCoeff = 0.0f;
};
} // namespace flub
