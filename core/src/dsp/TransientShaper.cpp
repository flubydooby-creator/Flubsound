// Flubsound Pro - level-independent transient shaper.
//
// Per sample (detector input d = max_c |x_c|, shared by all channels):
//
//   h   = peak hold of d over ~25..33 ms (see PeakHold in the header)
//   e   = h + 1e-5                      (-100 dBFS floor, see kDetectorFloor)
//   attack pair  : A_fast (0.5 ms att), A_slow (20 ms att), both 60 ms release
//   sustain pair : S_slow (400 ms rel), S_fast (40 ms rel), both 1 ms attack
//   wA  = clamp (20 log10 (A_fast / A_slow) / 6 dB, 0, 1)
//   wS  = clamp (20 log10 (S_slow / S_fast) / 6 dB, 0, 1)
//   gdB = attackDb' * wA + sustainDb' * wS   (' = 20 ms parameter smoothing)
//   gain = 10^(smooth_1ms (gdB) / 20)
//
// Sustain gate (setSustainGatedByAttack, BassEngine's Tighten; docs/11 E04
// step 2): wS is multiplied by (1 - clamp (20 log10 (e / A_slow) / 6 dB, 0,
// 1)), so a negative sustain never lands on an onset. Without it, the
// sustain pair still reads the previous note's decay (S_slow high, S_fast
// near the floor) through a new note's first 2-3 ms, i.e. the whole cut
// sits on the first half-cycle of a kick. The held level e against A_slow
// (still at the previous note's release) opens the gate on the onset's
// first samples - A_fast's 0.5 ms would let the first millisecond through
// cut - and closes it only once A_slow has caught up with the held peak,
// 30-50 ms later, when the decay the sustain pair acts on begins.
//
// Only ratios of envelopes enter the gain, so the shaping follows the shape
// of the envelope, not its level. The peak hold in front of the followers is
// what keeps steady low notes clean: without it the 0.5 ms / 1 ms attack
// followers re-acquire every waveform peak and the pairs disagree by a few
// dB at twice the note frequency, i.e. +-12 dB settings would amplitude-
// modulate a sustained bass note. With the hold a steady tone reads as a
// constant, both envelopes of a pair converge and the indicators are 0.
//
// Neutral (attackDb = sustainDb = 0 and all smoothing landed): the four
// envelopes still run (so re-enabling starts from a consistent state), the
// log / exp work is skipped and computeGain() returns exactly 1.0f, so
// process() leaves the audio bit-exact.
//
// CPU per sample: one max per channel, 4 one-pole followers, at most two
// logs (only while an indicator is inside its 0..6 dB range) and one exp.
//
// Timing (docs/11 E04 step 3): the constants above are Timing's defaults.
// The band shapers of ClarityEnhancer's 3-band path hold for 25 ms / a third
// of their split / 3 ms, attack their slow envelope in 10 / 8 / 4 ms (an
// onset reads as one for about 0.7 of that, so the lift sits on the onset
// and is gone 40 ms later) and release the attack pair program-dependently:
//
//   w   = clamp (20 log10 (A_slow / e) / 6 dB, 0, 1)   (the fall of the held level under A_slow)
//   rel = coeff (attackReleaseMs) + (coeff (fastReleaseMs) - coeff (attackReleaseMs)) * w
//
// so after a decaying hit or in a gap both envelopes of the pair follow the
// held level down fast (the next hit, 75 ms later, reads as a full onset
// again), while the shallow dips of a sustained sound release them slowly
// (no onset read on every dip). Both envelopes share rel, so their ratio -
// the onset indicator - is unchanged while they fall. The speed divides
// the slow attack and both releases (not the hold, which only removes
// ripple, and not the sustain pair). The mid and high band shapers also
// have an onset floor (docs/11 E04 step 4): wA = clamp ((20 log10 (A_fast /
// A_slow) - 1.5 dB) / 4.5 dB, 0, 1), so the dB or two by which a short hold
// follows steady noise's own peaks is not read as an onset.
//
// computeOnset() (BassEngine's Impact punch, docs/11 E20) runs the hold and
// the attack pair only and returns wA.
//
// Onset gate (docs/13 S06; ClarityEnhancer's shapers): wA alone reads every
// beat of a sustained low interval, dense chord, reese or supersaw as an
// onset (the held level dips and re-rises by 2-5 dB, 5 to 20 times a second:
// Punch 100 on 50 + 63 Hz moved the gain by several dB per beat, a -23.0 dB
// residual). Raising the onset floor would take the same dB off every real
// hit, so the attack gain is gated instead: attackDb' * wA * max (gate,
// other gate), where wA is unchanged and
//
//   B    = background: attack = the pair's slow attack, release 150 ms
//   G    = the pair A_fast / A_slow once more on a 14 ms hold, release 2 ms
//   e    = max (ramp (A_fast / B), ramp (G_fast / G_slow), ramp (A_fast / A_slow),
//               weak gap of the full band * ramp' (A_fast / A_slow))
//   gate = e while e rises; held for 4 slow attacks after the last e that
//          reached it; then falls towards e with the slow attack's time
//
// B: a sustained sound's beats return to the level they fell from, so they
// never stand out of it (steady sines, saws, chords, supersaws: 2.2 dB at
// most in the full band, 1.6 dB in the low band); a kick, snare, hat or
// note after a rest does. G: notes repeated at one level (16ths at 128 BPM,
// 117 ms apart) do not stand out of B either, but each starts from a gap:
// with the short hold and release a 25 ms gap reads as a rise of 9 to 17 dB,
// the narrow dips of beats as 7 dB (pairs) to 9 dB (the deepest of many
// chords of pure sines). The rise ramp (mid band only) catches bass notes
// that follow each other almost without a gap. The last term catches hits
// that ring into the next (a snare roll: 32nds over a 40 ms tail stand 1 dB
// out of B and start from a gap of 7 dB): the full band's gap ramp from 4.6
// dB on (getWeakGap()) times a smaller rise in the mid or the high band.
// Sustained sounds have one or the other: the beats of sines and chords dip
// 5 - 6 dB but rise 3 dB at most in the mid band and 1.3 dB in the high
// one; the waveform peaks of bright low saws rise 3 - 14 dB there but leave
// gaps of 4.4 dB at most.
// setOnsetGateEnabled() crossfades the gate with 1 over 20 ms.
//
// Sustain floor (timing.sustainFloorDb, Tighten): wS = clamp ((20 log10
// (S_slow / S_fast) - floor) / (6 dB - floor), 0, 1): exactly 0 on a steady
// sound and on the dips of a beating one, as before from 6 dB on.
#include "flub/dsp/TransientShaper.h"

#include "flub/common/Math.h"

#include <algorithm>
#include <cmath>

namespace flub
{
namespace
{
constexpr float kFastAttackMs = 0.5f;
constexpr float kSustainPairAttackMs = 1.0f;
constexpr float kSlowReleaseMs = 400.0f;
constexpr float kFastReleaseMs = 40.0f;

// Gated sustain: a cut the onset gate lifts returns this fast, so a kick
// arriving while the previous decay's cut is still in place keeps its first
// milliseconds (Tighten 0.5 on kicks, first 10 ms: -0.62 dB with the 1 ms
// smoothing, -0.31 dB with this; 0.2 ms reached -0.13 dB but its sidebands
// broke the -80 dBFS click bound of tests/test_bass_engine.cpp's feature
// toggling). Tighten applies the gain to its low band only.
constexpr float kGatedReturnMs = 0.5f;
constexpr float kParamSmoothMs = 20.0f;
constexpr float kMaxDb = 12.0f;

// The hold must span half a period of the lowest note that should read as
// "steady": 25 ms = 20 Hz (rectified period).
constexpr double kHoldMs = 25.0;

// The mid and high band shapers' onset floor (docs/11 E04 step 4): their
// short holds (12.5 / 3 ms) follow the peaks of steady noise, whose rises
// of a dB or two read as small onsets; ignoring the first 1.5 dB of a rise
// leaves steady noise alone (+12 dB attack: +0.23 / +0.53 -> 0.00 dB) and
// hits 75 ms apart at 10.6 / 10.1 dB (10.7 / 10.3 without it).
constexpr float kBandOnsetFloorDb = 1.5f;

// The onset gate (docs/13 S06; see the header comment).
constexpr float kGateBackgroundReleaseMs = 150.0f;
constexpr double kGateGapHoldMs = 14.0; // half a period of 36 Hz: a bass note's own cycles are no gaps
constexpr float kGateGapReleaseMs = 2.0f;
constexpr float kGateHoldSlowAttacks = 4.0f;
constexpr float kGateClosed = 1.0e-4f;  // a fading gate lands on 0 here

// Added to the detector input (-100 dBFS). Adding a constant to a branching
// one-pole follower adds the same constant to its output, so this equals a
// floor on every envelope: they stay normal floats in silence (no subnormal
// crawl), both envelopes of a pair converge on the floor so fading hiss is
// not read as a decay, and the ratios below never divide by zero.
constexpr float kDetectorFloor = 1.0e-5f;
constexpr float kMaxDetector = 1.0e6f;

// Indicators saturate at 6 dB: ratio 10^(6/20).
constexpr float kIndicatorRangeDb = 6.0f;
constexpr float kFullScaleRatio = 1.99526231f;
constexpr float kLnRatioToWeight = 20.0f / (2.30258509f * kIndicatorRangeDb);
constexpr float kDbToLn = 0.115129255f; // ln(10) / 20

/** clamp (20 log10 (ratio) / 6 dB, 0, 1); the log is only evaluated inside the ramp. */
float indicatorWeight (float ratio) noexcept
{
    if (ratio <= 1.0f)
        return 0.0f;
    if (ratio >= kFullScaleRatio)
        return 1.0f;
    return std::log (ratio) * kLnRatioToWeight;
}
} // namespace

TransientShaper::Timing TransientShaper::Timing::lowBand() noexcept
{
    Timing t;
    t.holdMs = kHoldMs; // the anti-ripple hold: steady bass is never modulated
    t.slowAttackMs = 10.0f;
    t.attackReleaseMs = 40.0f;
    t.fastReleaseMs = 4.0f;
    t.gainSmoothMs = 0.3f;
    return t;
}

TransientShaper::Timing TransientShaper::Timing::midBand (double splitHz) noexcept
{
    // The rectified period of split / 3 (half its period): its LR4 high-pass
    // passes that at -38 dB, and at -38 dB a +-12 dB ripple would still
    // move the output 0.4 dB.
    Timing t;
    t.holdMs = 1500.0 / std::clamp (splitHz, 60.0, 200.0);
    t.slowAttackMs = 8.0f;
    t.attackReleaseMs = 50.0f;
    t.fastReleaseMs = 6.0f;
    t.gainSmoothMs = 0.3f;
    t.onsetFloorDb = kBandOnsetFloorDb;
    return t;
}

TransientShaper::Timing TransientShaper::Timing::highBand() noexcept
{
    Timing t;
    t.holdMs = 3.0; // 2 ms read steady noise's own peaks as onsets: +1.3 dB on Gaussian white noise at +12 dB, 0.9 dB with 3
    t.slowAttackMs = 4.0f;
    t.attackReleaseMs = 40.0f;
    t.fastReleaseMs = 3.0f;
    t.gainSmoothMs = 0.25f;
    t.onsetFloorDb = kBandOnsetFloorDb;
    return t;
}

void TransientShaper::RatioRamp::set (float fromDb, float toDb) noexcept
{
    *this = {};
    if (toDb > fromDb)
    {
        from = std::pow (10.0f, fromDb / 20.0f);
        slope = 1.0f / (std::pow (10.0f, toDb / 20.0f) - from);
    }
}

void TransientShaper::prepare (double sampleRate) noexcept
{
    sr = sampleRate > 0.0 ? sampleRate : 48000.0;
    hold.prepare (sr, timing.holdMs);
    attackFast.prepare (sr, kFastAttackMs, timing.attackReleaseMs);
    attackSlow.prepare (sr, timing.slowAttackMs, timing.attackReleaseMs);
    sustainSlow.prepare (sr, kSustainPairAttackMs, kSlowReleaseMs);
    sustainFast.prepare (sr, kSustainPairAttackMs, kFastReleaseMs);
    gainCoeff = onePoleCoeff (timing.gainSmoothMs, sr);
    gatedReturnCoeff = onePoleCoeff (kGatedReturnMs, sr);
    programRelease = timing.fastReleaseMs > 0.0f;
    const float floorDb = std::clamp (timing.onsetFloorDb, 0.0f, kIndicatorRangeDb - 1.0f);
    onsetFloorRatio = std::pow (10.0f, floorDb / 20.0f);
    onsetFloorScale = 20.0f / (2.30258509f * (kIndicatorRangeDb - floorDb));
    const float sustainFloor = std::clamp (timing.sustainFloorDb, 0.0f, kIndicatorRangeDb - 1.0f);
    sustainFloorRatio = std::pow (10.0f, sustainFloor / 20.0f);
    sustainFloorScale = 20.0f / (2.30258509f * (kIndicatorRangeDb - sustainFloor));
    hasGate = timing.gate.noveltyToDb > 0.0f;
    novelty.set (timing.gate.noveltyFromDb, timing.gate.noveltyToDb);
    gap.set (timing.gate.gapFromDb, timing.gate.gapToDb);
    weakGapRamp.set (timing.gate.weakGapFromDb, timing.gate.weakGapToDb);
    rise.set (timing.gate.riseFromDb, timing.gate.riseToDb);
    hit.set (timing.gate.hitFromDb, timing.gate.hitToDb);
    readsGaps = timing.gate.gapToDb > 0.0f || timing.gate.weakGapToDb > 0.0f;
    gapHold.prepare (sr, kGateGapHoldMs);
    gapRelease = onePoleCoeff (kGateGapReleaseMs, sr);
    updateTimes();
    reset();
}

void TransientShaper::updateTimes() noexcept
{
    const float slowAttack = timing.slowAttackMs / speed;
    const float release = timing.attackReleaseMs / speed;
    attackFast.setTimes (kFastAttackMs, release);
    attackSlow.setTimes (slowAttack, release);
    progFastAttack = onePoleCoeff (kFastAttackMs, sr);
    progSlowAttack = onePoleCoeff (slowAttack, sr);
    progSlowRelease = onePoleCoeff (release, sr);
    progFastRelease = programRelease ? onePoleCoeff (timing.fastReleaseMs / speed, sr) : progSlowRelease;
    backgroundRelease = onePoleCoeff (kGateBackgroundReleaseMs / speed, sr);
    gateHold = msToSamples (kGateHoldSlowAttacks * slowAttack, sr);
    gateFade = progSlowAttack;
}

void TransientShaper::setSpeed (float newSpeed) noexcept FLUB_NONBLOCKING
{
    if (std::isnan (newSpeed))
        return;
    const float s = std::clamp (newSpeed, 0.5f, 2.0f);
    if (s == speed)
        return;
    speed = s;
    updateTimes();
}

void TransientShaper::setHoldMs (double holdMs) noexcept FLUB_NONBLOCKING
{
    if (! (holdMs > 0.0) || holdMs == timing.holdMs)
        return;
    timing.holdMs = holdMs;
    hold.resize (sr, holdMs);
}

void TransientShaper::reset() noexcept FLUB_NONBLOCKING
{
    hold.reset();
    attackFast.reset (kDetectorFloor);
    attackSlow.reset (kDetectorFloor);
    progFast = progSlow = kDetectorFloor;
    gapHold.reset();
    gapFast = gapSlow = background = kDetectorFloor;
    gate = weakGap = 0.0f;
    gateHoldLeft = 0;
    gateAmount.reset (sr, kParamSmoothMs, gateEnabled ? 1.0f : 0.0f);
    sustainSlow.reset (kDetectorFloor);
    sustainFast.reset (kDetectorFloor);
    attackAmount.reset (sr, kParamSmoothMs, attackDb);
    sustainAmount.reset (sr, kParamSmoothMs, sustainDb);
    gainDbState = 0.0f;
}

void TransientShaper::setAttackDb (float db) noexcept FLUB_NONBLOCKING
{
    if (std::isnan (db))
        return; // keep the last valid setting
    attackDb = std::clamp (db, -kMaxDb, kMaxDb);
    attackAmount.setTarget (attackDb);
}

void TransientShaper::setSustainDb (float db) noexcept FLUB_NONBLOCKING
{
    if (std::isnan (db))
        return;
    sustainDb = std::clamp (db, -kMaxDb, kMaxDb);
    sustainAmount.setTarget (sustainDb);
}

void TransientShaper::setOnsetGateEnabled (bool enabled) noexcept FLUB_NONBLOCKING
{
    gateEnabled = enabled;
    gateAmount.setTarget (enabled ? 1.0f : 0.0f);
}

void TransientShaper::updateAttackPair (float d, float& aFast, float& aSlow) noexcept
{
    if (programRelease)
    {
        // Program-dependent release (see the header comment): both envelopes
        // of the pair share the release coefficient, chosen by how far the
        // held level has fallen under A_slow.
        const float w = indicatorWeight (progSlow / d);
        const float rel = progSlowRelease + (progFastRelease - progSlowRelease) * w;
        progFast = d + (d > progFast ? progFastAttack : rel) * (progFast - d);
        progSlow = d + (d > progSlow ? progSlowAttack : rel) * (progSlow - d);
        aFast = progFast;
        aSlow = progSlow;
    }
    else
    {
        aFast = attackFast.process (d);
        aSlow = attackSlow.process (d);
    }
}

float TransientShaper::computeOnset (float linkedAbs) noexcept FLUB_NONBLOCKING
{
    // As computeGain(): NaN reads as silence, huge values saturate. The
    // sustain pair, the amounts and the gain smoothing do not run.
    float x = 0.0f;
    if (linkedAbs > 0.0f)
        x = std::min (linkedAbs, kMaxDetector);
    const float d = hold.process (x) + kDetectorFloor;
    float aFast, aSlow;
    updateAttackPair (d, aFast, aSlow);
    return attackWeight (aFast / aSlow);
}

float TransientShaper::attackWeight (float ratio) const noexcept
{
    if (onsetFloorRatio == 1.0f)
        return indicatorWeight (ratio);
    // clamp ((20 log10 (ratio) - floor) / (6 dB - floor), 0, 1).
    if (ratio <= onsetFloorRatio)
        return 0.0f;
    if (ratio >= kFullScaleRatio)
        return 1.0f;
    return std::log (ratio / onsetFloorRatio) * onsetFloorScale;
}

float TransientShaper::sustainWeight (float ratio) const noexcept
{
    if (sustainFloorRatio == 1.0f)
        return indicatorWeight (ratio);
    // clamp ((20 log10 (ratio) - floor) / (6 dB - floor), 0, 1).
    if (ratio <= sustainFloorRatio)
        return 0.0f;
    if (ratio >= kFullScaleRatio)
        return 1.0f;
    return std::log (ratio / sustainFloorRatio) * sustainFloorScale;
}

void TransientShaper::updateOnsetGate (float x, float d, float aFast, float aSlow, float otherWeakGap) noexcept
{
    background = d + (d > background ? progSlowAttack : backgroundRelease) * (background - d);
    float evidence = std::max ({ novelty.at (aFast, background), rise.at (aFast, aSlow), otherWeakGap * hit.at (aFast, aSlow) });
    if (readsGaps)
    {
        const float g = gapHold.process (x) + kDetectorFloor;
        gapFast = g + (g > gapFast ? progFastAttack : gapRelease) * (gapFast - g);
        gapSlow = g + (g > gapSlow ? progSlowAttack : gapRelease) * (gapSlow - g);
        evidence = std::max (evidence, gap.at (gapFast, gapSlow));
        weakGap = weakGapRamp.at (gapFast, gapSlow);
    }

    if (evidence > 0.0f && evidence >= gate)
    {
        gate = evidence;
        gateHoldLeft = gateHold;
    }
    else if (gateHoldLeft > 0)
    {
        --gateHoldLeft;
    }
    else
    {
        gate = evidence + gateFade * (gate - evidence);
        if (gate < kGateClosed)
            gate = 0.0f;
    }
}

float TransientShaper::computeGain (float linkedAbs, float otherGate, float otherWeakGap, float sustainScale) noexcept
{
    // NaN reads as silence, +inf / huge values saturate: the envelopes can
    // never be poisoned by a bad input sample.
    float x = 0.0f;
    if (linkedAbs > 0.0f)
        x = std::min (linkedAbs, kMaxDetector);

    const float d = hold.process (x) + kDetectorFloor;
    float aFast, aSlow;
    updateAttackPair (d, aFast, aSlow);
    const float gated = hasGate ? gateAmount.next() : 0.0f;
    if (gated > 0.0f)
        updateOnsetGate (x, d, aFast, aSlow, otherWeakGap);
    const float sSlow = sustainSlow.process (d);
    const float sFast = sustainFast.process (d);

    const float atk = attackAmount.next();
    const float sus = sustainAmount.next();

    float targetDb = 0.0f;
    if (atk != 0.0f)
    {
        float open = 1.0f;
        if (gated > 0.0f)
        {
            open = std::max (gate, otherGate);
            open += (1.0f - gated) * (1.0f - open);
        }
        targetDb += atk * attackWeight (aFast / aSlow) * open;
    }
    if (sus != 0.0f)
        targetDb += sus * sustainScale * sustainWeight (sSlow / sFast) * (sustainGated ? 1.0f - indicatorWeight (d / aSlow) : 1.0f);

    // ~1 ms smoothing of the gain in dB (symmetric, so the envelope shape is
    // not skewed), landing exactly on the target so neutral returns 1.0f.
    // (a gated sustain cut returns faster, see kGatedReturnMs).
    const float coeff = sustainGated && targetDb > gainDbState ? gatedReturnCoeff : gainCoeff;
    gainDbState = targetDb + coeff * (gainDbState - targetDb);
    if (std::abs (gainDbState - targetDb) < 1.0e-6f)
        gainDbState = targetDb;

    return gainDbState == 0.0f ? 1.0f : std::exp (gainDbState * kDbToLn);
}

void TransientShaper::process (const AudioBlock& block) noexcept
{
    const int numCh = std::min (block.numChannels, kMaxChannels);
    if (numCh <= 0)
        return;

    for (int i = 0; i < block.numSamples; ++i)
    {
        float linked = 0.0f;
        for (int c = 0; c < numCh; ++c)
            linked = std::max (linked, std::abs (block.channel (c)[i]));

        const float g = computeGain (linked);
        if (g != 1.0f)
            for (int c = 0; c < numCh; ++c)
                block.channel (c)[i] *= g;
    }
}
} // namespace flub
