// Flubsound Pro - the device correction's loudness at the listener's ear
// (docs/13 S03).
//
// A headphone correction (DeviceCorrection.h, docs/11 E15) brings a
// headphone to a target response at the ear: headphone + curve = target. So
// the headphone alone plays target - curve, and what the listener hears
// differs from what the wire carries. Measured on the signal, a correction
// that cuts where the headphone is too loud and lifts its dips can play
// LOUDER on the wire and quieter at the ear (a published curve for a closed
// wireless headset: +1.06 LU on the wire, 1.1-1.6 LU quieter at the ear).
//
// estimate() therefore weighs every frequency by one stored over-ear target
// shape (targetDb: a Harman-type shape, bass shelf and ear gain, our own
// smoothed approximation, no published table copied), K-weighting
// (BS.1770, LoudnessMeter's filters at the running rate) and pink programme
// (equal power per octave), from 20 Hz to 20 kHz (or 0.45 x the rate) on a
// 1/24-octave grid, and sums both channels. The bells and shelves are the
// headphone's deviation from the target; pass, notch and all-pass filters
// only shape the corrected side ("shaping"):
//   corrected at the ear  = target + shaping + file preamp + automatic preamp
//   Compare at the ear    = target - bells / shelves + file preamp + automatic preamp
//   off (headphone alone) = target - bells / shelves
// A flat target misses the at-ear figure by 0.4-0.7 LU on that curve; the
// target's shape lands within 0.04 LU (docs/13 S03). Pure, allocation-free,
// any thread (DeviceCorrection runs it on the control thread when it designs
// a curve).
#pragma once

#include "DeviceCorrection.h"

namespace flub::earloudness
{
/** The stored over-ear target shape (dB re 1 kHz) at freqHz:
    log-frequency interpolation of 1/3-octave points, held outside
    20 Hz .. 20 kHz. */
double targetDb (double freqHz) noexcept;

struct Estimate
{
    /** Gain for Compare (the filters off) so that it plays at the corrected
        side's estimated loudness at the ear: negative when the uncorrected
        headphone is louder there. */
    double compareTrimDb = 0.0;
    /** The correction's estimated loudness change at the ear against no
        correction (both preamps and the filters): what the loudness contour
        counts (docs/13 S03). */
    double levelDb = 0.0;
};

/** For `curve` with the automatic preamp `preampDb` (DeviceCorrection's,
    <= 0) at `sampleRate`. A curve without filters gives a 0 dB trim and its
    broadband gain as the level. */
Estimate estimate (const CorrectionCurve& curve, double preampDb, double sampleRate) noexcept;
} // namespace flub::earloudness
