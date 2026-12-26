// Flubsound Pro - clarity & transient-detail enhancer.
//
// Stages in series, all zero latency (stage 1 has an optional look-ahead):
//
//   1. TransientShaper, full band, detector max_c |x_c| (see its header).
//      3-band path (docs/11 E04 step 3), running while attackLowDb or
//      attackHighDb is not 0: per band b a TransientShaper with its own
//      timing on a detector d_b = max_c |det_b,c|: the low band's det is
//      LR2 at lowSplitHz (two one-poles: 2.6 ms of group delay under the
//      split, where LR4's 3.8 ms left a 60 Hz onset's lift 4 ms late on
//      hits 75 ms apart, 4.7 against 9.8 dB), mid and high the LR4 bands
//      of ThreeBandSplitter (LR4 at lowSplitHz and 4 kHz). The gains apply
//      to complementary one-pole bands of x (docs/11 E04 step 4): low_c =
//      LP1_split (x_c), high_c = HP1_4k (x_c - low_c), mid_c = the rest, so
//      y_c = x_c + (g_low - 1) low_c + (g_mid - 1) mid_c + (g_high - 1)
//      high_c is exactly x_c at unity gains. Applying them to the LR4 bands
//      (step 3) summed to an all-pass whose 3 ms of group delay under
//      100 Hz took 2.4 dB off a kick's first 10 ms at any setting; the one-
//      pole bands overlap instead (a band's lift reaches its neighbours as
//      a shelf would: +12 dB on the low band lifts a 1 kHz pluck whose own
//      low skirt it reads by 0.6 dB). Band shapers: low 25 ms hold (steady
//      bass unmodulated), mid a hold of 1500 / split ms (split / 3 still
//      steady), high 3 ms; slow attack 10 / 8 / 4 ms, a program-dependent
//      release and, mid and high, a 1.5 dB onset floor (TransientShaper.cpp),
//      so an onset's lift sits on its first milliseconds and is back at
//      +12 dB on a hit 75 ms later, while steady noise is not lifted.
//      Switching on: the band shapers run for kBandWarmSlowAttacks slow-
//      attack times (their envelopes start from silence and would read the
//      running programme as an onset) while the output is still the full-
//      band shaper's, then the output crossfades to the band gains over
//      50 ms (a smoothstep: no kink at either end); switching off crossfades
//      back and stops the path. The full-band shaper keeps running
//      meanwhile, so it is current whenever it takes over. Both sides of the
//      crossfade are gains on x, so it has no dip. The split glides in log
//      frequency over 25 ms, per sample (the detectors' and the one-pole
//      bands' corners), the mid hold resized without clearing.
//      Onset gate (docs/13 S06, params.onsetGate; TransientShaper.cpp):
//      every shaper multiplies its attack gain by a gate that opens on a
//      clear onset, wA itself unchanged. The full-band shaper's gate, which
//      also sees the gaps between repeated notes, opens every band's; the
//      mid band's opens the low one as well (a gated bass note and a 13 Hz
//      beat look alike below 120 Hz, but only the note has harmonics that
//      start with it). A weak full-band gap opens the mid and the high band
//      where they rise at the same moment (a drum roll's ringing hits).
//      Look-ahead L (setLookaheadMs, docs/11 E04 step 5): every detector
//      reads x[n], the gains apply to x[n - L] (in both paths), so an
//      onset's lift is in place when it arrives; the module's latency is L
//      (neutral: x delayed, bit for bit). The stages below run on the
//      delayed signal.
//   2. De-mud: detector = unity band-pass 250 Hz Q 1 and the broadband signal,
//      both as linked mean squares (20 ms). Overshoot of the band level over
//      (broadband level - 12 dB) -> 6 dB soft knee -> ratio 2:1 -> cut of at
//      most 4 dB, faded out below -70..-60 dB RMS broadband. GainSmoother
//      15 ms attack (cut deepening) / 150 ms release. EQ: bell 250 Hz Q 1 at
//      deMud * cut.
//   3. Dynamic presence: detector = unity band-pass at presenceFrequency
//      Q 0.8, linked mean square (20 ms). boost = clamp ((-18 dB - L) / 4,
//      0, 6 dB) (i.e. full 6 dB at <= -42 dB RMS, none at >= -18 dB RMS),
//      faded out towards the -80 dB RMS noise floor so hiss is never lifted.
//      GainSmoother 5 ms (boost withdrawing) / 100 ms. EQ: bell Q 0.8 at
//      presence * boost.
//      presenceMode Relative (docs/11 E07 step 3): L is read against the
//      programme's own body instead of the fixed -18 dB: body = HP2 200 Hz
//      -> LP2 1 kHz (Butterworth), linked mean square (20 ms); balance
//      B = max (slow balance, fast balance), the slow one the band's and
//      the body's mean squares through 1 s one-poles (at control rate), the
//      fast one the 20 ms detectors'; boost = clamp ((kPresenceRelativeDb -
//      B) / 4, 0, 6 dB), the same noise-floor taper on L. Both followers
//      scale with the programme, so the lift does not depend on its level;
//      the fast balance withdraws the lift at once when the band jumps over
//      the body (a cymbal, an "s"), as the absolute law does on a loud band.
//      The body and the slow followers run only while Relative is
//      selected or still mixed in; they need kBalanceWarmMs to be valid.
//      steadySustain (docs/13 S18): a 20 ms mean of a pad's band still
//      rides its partials' beats by 0.05 to 0.6 dB, and every such move is a
//      sideband beside each partial (-60 to -68 dB on a wide pad). While
//      this gain, or the de-mud's, only ripples like that it stands still
//      (Stand): play = min (0.3 dB, r) (1 - smoothstep (0.6, 1.2 dB, r)), r
//      its range over the last 250 to 500 ms, closing at 3 dB/s; the applied
//      gain moves only to stay within the play. On a steady tone, and
//      where the sound moves the gain by more, the play is 0.
//      A switch between the modes crossfades the two laws' targets over
//      20 ms (after the warm-up, during which the old law stays in charge);
//      after a reset or with the stage coming on in Relative, the lift
//      starts from 0 once the followers are valid.
//   4. Air exciter, per channel: h = HP4 3.5 kHz (x), b = LP4 7 kHz (h)
//      (Butterworth). Envelopes E(.) = 7.5 ms peak hold -> 40 ms release;
//      env = smooth_0.5ms (max (E(|b|), -3 dB * E(|h|))); xn = clamp (b / env,
//      -1, 1); y = env (T2(xn) + 0.5 T3(xn)) (2nd + 3rd harmonic of a
//      sinusoid, level tracking the band linearly) -> HP4 7 kHz -> + air *
//      -12 dB. Then a high shelf 10 kHz Q 0.707 at 2 dB * air.
//      The polynomial is of order 3 and its input is band limited to 7 kHz,
//      so products stay below 21 kHz: no oversampling at 44.1 kHz. The peak
//      hold makes env constant on steady tones, so no modulation products.
//      The -3 dB * E(|h|) floor matters for content in the band's upper skirt
//      (> 7 kHz, where the LP4 is below -3 dB): normalised against its own
//      small band level it would be shaped at full depth, and its 3rd (above
//      fs / 6) or 2nd (above fs / 4) harmonic would alias. Against the floor
//      it is shaped only gently (a 9 kHz tone's alias drops by ~13 dB), while
//      everything below 7 kHz is normalised by the band envelope unchanged.
//      It also backs the exciter off when the top octave is already bright.
//      steadySustain (docs/13 S18): the shaper reads many partials at once,
//      so on a chord most of what it makes are products between them, which
//      no envelope avoids. Per channel, own = HP4 7 kHz (x) and added = what
//      is mixed in at full share, both as 20 ms mean squares; the share is
//      smoothstep (-20 dB, -12 dB, added / own) through 30 ms, and lands on
//      exactly 0 or 1. A bright pad (added 27 dB under its own highs) loses
//      the exciter and 0.02 dB of level over 7 kHz; a dull sound, where the
//      exciter is what is up there, keeps all of it. The 2 dB shelf stays.
//      Telemetry where the harmonics are added, per channel: the exciter's
//      input, air * -12 dB * HP4 7 kHz (b) (the linear branch: T3 below full
//      scale has a term proportional to b) and air * -12 dB * y
//      (ParallelDistortion.h).
//
// Control rate: every kControlInterval samples of absolute stream time the
// gain computers run, the smoothers advance and EQ designs are refreshed;
// new designs are reached by a per-sample glide across the next interval
// (TransientShaper::SvfGlide), so there is no zipper noise and the output does
// not depend on how the host splits blocks.
//
// Neutral parameters: the transient shaper returns exactly 1 and every other
// stage is inactive (skipped), so the output is bit-exact. A stage switched
// on starts from clean state with its amount ramping from 0 (20 ms); switched
// off it runs until its amount and EQ gain are exactly 0, then stops.
#include "flub/dsp/ClarityEnhancer.h"

#include "flub/common/Math.h"

#include <algorithm>
#include <cmath>

namespace flub
{
namespace
{
constexpr float kParamSmoothMs = 20.0f;
constexpr float kFreqGlideMs = 25.0f;
constexpr float kDetectorMs = 20.0f;   // mean-square time constant
constexpr float kTaperDb = 10.0f;      // gate / noise-floor fades
constexpr float kKneeDb = 6.0f;

// 2. De-mud.
constexpr double kDeMudHz = 250.0;
constexpr double kDeMudQ = 1.0;
constexpr float kDeMudRelativeDb = -12.0f; // threshold relative to the broadband level
constexpr float kDeMudSlope = 0.5f;        // 1 - 1 / ratio, ratio 2
constexpr float kDeMudRangeDb = 4.0f;
constexpr float kDeMudGateDb = -70.0f;     // broadband RMS below which it fades out
constexpr float kDeMudAttackMs = 15.0f;
constexpr float kDeMudReleaseMs = 150.0f;

// 3. Presence.
constexpr double kPresenceQ = 0.8;
constexpr float kPresenceMaxDb = 6.0f;
constexpr float kPresenceThresholdDb = -18.0f; // band RMS at which the boost is gone
constexpr float kPresenceSlope = 0.25f;        // dB of boost per dB below threshold
constexpr float kPresenceFloorDb = -80.0f;     // no lift at / below the noise floor
constexpr float kPresenceAttackMs = 5.0f;
constexpr float kPresenceReleaseMs = 100.0f;
// Relative presence (docs/11 E07 step 3). The threshold is set so that pink
// noise gets the lift the absolute law gives it at the chain's nominal
// level (-18 dBFS RMS, AutoLevel's default target): +1.9 dB at presence 1.
constexpr double kBodyLowHz = 200.0, kBodyHighHz = 1000.0;
constexpr float kPresenceRelativeDb = 8.0f;  // balance (band over body, dB) at which the boost is gone
constexpr float kBalanceMs = 1000.0f;        // slow followers
constexpr float kBalanceWarmMs = 60.0f;      // 3 x the fast detectors' time constant

// 4. Air.
constexpr double kAirLowHz = 3500.0;
constexpr double kAirHighHz = 7000.0;
constexpr double kAirShelfHz = 10000.0;
constexpr double kAirShelfQ = 0.70710678118654752;
constexpr float kAirShelfMaxDb = 2.0f;
constexpr float kAirMixMax = 0.251188643f;     // -12 dB
constexpr float kAirW2 = 1.0f, kAirW3 = 0.5f;  // 2nd / 3rd harmonic weights
constexpr double kAirHoldMs = 7.5;             // >= 26 periods of the band's lowest frequency
constexpr float kAirSkirtFloor = 0.70710678f;  // -3 dB: the LP4 7 kHz level at its corner
constexpr float kAirReleaseMs = 40.0f;
constexpr float kAirSmoothMs = 0.5f;

// 1. The 3-band path (docs/11 E04 step 3).
constexpr double kBandHighHz = 4000.0;
constexpr float kBandCrossfadeMs = 50.0f; // a gain crossfade (step 3's all-pass needed 50 ms: over 20 ms its dip drove the air exciter to -78 dBFS above 15 kHz)
constexpr float kBandWarmSlowAttacks = 5.0f; // the slowest band's slow attack x 5: its envelope within 1 % of the programme
constexpr float kBandSplitGlideMs = 25.0f;

// steadySustain (docs/13 S18).
constexpr float kPlayDb = 0.3f;         // at most, of a bell's gain before its amount: a pad moves it by 0.05 .. 0.6 dB in all
constexpr float kRippleDb = 0.6f;       // from this range on the play goes ...
constexpr float kMoveDb = 1.2f;         // ... and is gone
constexpr float kRangeMs = 250.0f;      // the range of this bucket and the one before it
constexpr float kPlayCloseMs = 100.0f;  // from kPlayDb to none
constexpr float kShareNoneDb = -20.0f;  // added over own content above 7 kHz: the exciter is out (0.04 dB of brightness) ...
constexpr float kShareAllDb = -12.0f;   // ... and fully in (0.27 dB)
constexpr float kShareMs = 30.0f;       // the share's one-pole
constexpr float kShareGate = 1.0e-12f;  // -120 dBFS of own content: below it nothing is compared

constexpr float kStateFlush = 1.0e-20f;
constexpr float kEnvFlush = 1.0e-15f;

float clampOr (float v, float lo, float hi, float fallback) noexcept
{
    return std::isnan (v) ? fallback : std::clamp (v, lo, hi);
}

ClarityParams sanitise (const ClarityParams& in, const ClarityParams& prev) noexcept
{
    ClarityParams p;
    p.attackDb = clampOr (in.attackDb, -12.0f, 12.0f, prev.attackDb);
    p.sustainDb = clampOr (in.sustainDb, -12.0f, 12.0f, prev.sustainDb);
    p.presence = clampOr (in.presence, 0.0f, 1.0f, prev.presence);
    p.presenceFrequency = clampOr (in.presenceFrequency, 1000.0f, 6000.0f, prev.presenceFrequency);
    p.air = clampOr (in.air, 0.0f, 1.0f, prev.air);
    p.deMud = clampOr (in.deMud, 0.0f, 1.0f, prev.deMud);
    p.presenceMode = in.presenceMode == PresenceMode::Relative ? PresenceMode::Relative : PresenceMode::Absolute;
    p.attackLowDb = clampOr (in.attackLowDb, -12.0f, 12.0f, prev.attackLowDb);
    p.attackHighDb = clampOr (in.attackHighDb, -12.0f, 12.0f, prev.attackHighDb);
    p.lowSplitHz = clampOr (in.lowSplitHz, 60.0f, 200.0f, prev.lowSplitHz);
    p.transientSpeed = clampOr (in.transientSpeed, 0.5f, 2.0f, prev.transientSpeed);
    p.onsetGate = in.onsetGate;
    p.steadySustain = in.steadySustain;
    return p;
}

float softKnee (float overDb) noexcept
{
    constexpr float halfKnee = 0.5f * kKneeDb;
    if (overDb <= -halfKnee)
        return 0.0f;
    if (overDb >= halfKnee)
        return overDb;
    const float t = overDb + halfKnee;
    return t * t / (2.0f * kKneeDb);
}

/** De-mud gain computer (dB, <= 0). */
float deMudGainDb (float bandDb, float broadDb) noexcept
{
    const float over = bandDb - (broadDb + kDeMudRelativeDb);
    const float cut = std::min (kDeMudRangeDb, softKnee (over) * kDeMudSlope);
    const float gate = std::clamp ((broadDb - kDeMudGateDb) / kTaperDb, 0.0f, 1.0f);
    return -cut * gate;
}

/** Presence gain computer (dB, >= 0): inverse level, tapered at the noise floor. */
float presenceGainDb (float bandDb) noexcept
{
    const float boost = std::clamp ((kPresenceThresholdDb - bandDb) * kPresenceSlope, 0.0f, kPresenceMaxDb);
    const float taper = std::clamp ((bandDb - kPresenceFloorDb) / kTaperDb, 0.0f, 1.0f);
    return boost * taper;
}

/** Relative presence gain computer (dB, >= 0): the band's balance over the
    body instead of its level; the same noise-floor taper on the band. */
float relativeGainDb (float bandDb, float balanceDb) noexcept
{
    const float boost = std::clamp ((kPresenceRelativeDb - balanceDb) * kPresenceSlope, 0.0f, kPresenceMaxDb);
    const float taper = std::clamp ((bandDb - kPresenceFloorDb) / kTaperDb, 0.0f, 1.0f);
    return boost * taper;
}

/** GainSmoother step that lands exactly on the target (no endless tail). */
float settle (GainSmoother& s, float targetDb) noexcept
{
    const float v = s.process (targetDb);
    if (std::abs (v - targetDb) < 1.0e-5f)
    {
        s.reset (targetDb);
        return targetDb;
    }
    return v;
}

float flushTiny (SvfState& s) noexcept
{
    if (std::abs (s.ic1) < kStateFlush)
        s.ic1 = 0.0f;
    if (std::abs (s.ic2) < kStateFlush)
        s.ic2 = 0.0f;
    return s.ic1 + s.ic2;
}

/** A TPT one-pole's g / (1 + g), g = tan (pi hz / fs) (the corner clamped as the SVFs'). */
float onePoleTptG (double hz, double sampleRate) noexcept
{
    const double g = std::tan (kPi * SvfCoeffs::clampFrequency (hz, sampleRate) / sampleRate);
    return static_cast<float> (g / (1.0 + g));
}

float flushTiny (float& v) noexcept
{
    if (std::abs (v) < kEnvFlush)
        v = 0.0f;
    return v;
}
} // namespace

//==============================================================================
void ClarityEnhancer::prepare (const ProcessSpec& newSpec)
{
    spec = newSpec;
    spec.numChannels = std::clamp (spec.numChannels, 1, kMaxChannels);
    if (! (spec.sampleRate > 0.0))
        spec.sampleRate = 48000.0;
    controlRate = spec.sampleRate / static_cast<double> (kControlInterval);
    const double sr = spec.sampleRate;

    msCoeff = onePoleCoeff (kDetectorMs, sr);
    using Timing = TransientShaper::Timing;
    using OnsetGate = TransientShaper::OnsetGate;
    auto gated = [] (Timing t, const OnsetGate& g) { t.gate = g; return t; };
    shaper.setTiming (gated ({}, OnsetGate::fullBand()));
    shaper.setOnsetGateEnabled (params.onsetGate);
    shaper.prepare (sr);
    bands.splitHz = params.lowSplitHz;
    bands.splitter.prepare (sr, bands.splitHz, kBandHighHz);
    bands.shapers[0].setTiming (gated (Timing::lowBand(), OnsetGate::lowBand()));
    bands.shapers[1].setTiming (gated (Timing::midBand (bands.splitHz), OnsetGate::midBand()));
    bands.shapers[2].setTiming (gated (Timing::highBand(), OnsetGate::highBand()));
    for (auto& ts : bands.shapers)
    {
        ts.setOnsetGateEnabled (params.onsetGate);
        ts.prepare (sr);
    }
    bands.highG = onePoleTptG (kBandHighHz, sr);
    lookahead = static_cast<int> (std::lround (lookaheadMs * 0.001 * sr));
    lookaheadBuf.assign (static_cast<size_t> (lookahead * spec.numChannels), 0.0f);

    deMud.detector = SvfCoeffs::make (FilterType::BandPass, kDeMudHz, kDeMudQ, 0.0, sr);
    deMud.gain.prepare (controlRate, kDeMudAttackMs, kDeMudReleaseMs, false);
    presence.gain.prepare (controlRate, kPresenceAttackMs, kPresenceReleaseMs, false);
    bodyFilters[0] = SvfCoeffs::make (FilterType::HighPass, kBodyLowHz, butterworthQ (1, 0), 0.0, sr);
    bodyFilters[1] = SvfCoeffs::make (FilterType::LowPass, kBodyHighHz, butterworthQ (1, 0), 0.0, sr);
    balanceCoeff = onePoleCoeff (kBalanceMs, controlRate);

    airFilters[0] = SvfCoeffs::make (FilterType::HighPass, kAirLowHz, butterworthQ (2, 0), 0.0, sr);
    airFilters[1] = SvfCoeffs::make (FilterType::HighPass, kAirLowHz, butterworthQ (2, 1), 0.0, sr);
    airFilters[2] = SvfCoeffs::make (FilterType::LowPass, kAirHighHz, butterworthQ (2, 0), 0.0, sr);
    airFilters[3] = SvfCoeffs::make (FilterType::LowPass, kAirHighHz, butterworthQ (2, 1), 0.0, sr);
    airFilters[4] = SvfCoeffs::make (FilterType::HighPass, kAirHighHz, butterworthQ (2, 0), 0.0, sr);
    airFilters[5] = SvfCoeffs::make (FilterType::HighPass, kAirHighHz, butterworthQ (2, 1), 0.0, sr);
    for (auto& ch : airChannels)
    {
        ch.bandHold.prepare (sr, kAirHoldMs);
        ch.highHold.prepare (sr, kAirHoldMs);
    }
    airReleaseCoeff = onePoleCoeff (kAirReleaseMs, sr);
    airSmoothCoeff = onePoleCoeff (kAirSmoothMs, sr);
    shareMsCoeff = onePoleCoeff (kDetectorMs, controlRate);
    shareCoeff = onePoleCoeff (kShareMs, controlRate);
    standBucketTicks = std::max (1, static_cast<int> (std::lround (static_cast<double> (kRangeMs) * 0.001 * controlRate)));
    standClosePerTick = static_cast<float> (static_cast<double> (kPlayDb) / (static_cast<double> (kPlayCloseMs) * 0.001 * controlRate));
    airMix.reset (sr, kParamSmoothMs, 0.0f);
    distortionWindow.prepare (sr);

    reset();
}

void ClarityEnhancer::reset() noexcept FLUB_NONBLOCKING
{
    controlCountdown = kControlInterval;
    const double sr = spec.sampleRate;

    // After a reset there is no previous output to click against: amounts
    // start at their targets; dynamic gains start neutral.
    shaper.reset();
    bands.splitHz = params.lowSplitHz;
    bands.logSplitHz.reset (sr, kBandSplitGlideMs, std::log (bands.splitHz));
    setApplySplit (bands.splitHz);
    bands.shapers[1].setHoldMs (TransientShaper::Timing::midBand (bands.splitHz).holdMs);
    bands.splitter.reset();
    for (auto& ts : bands.shapers)
        ts.reset();
    bands.active = wantsBands();
    bands.warmCountdown = 0;
    bands.mix.reset (sr, kBandCrossfadeMs, bands.active ? 1.0f : 0.0f);

    presenceHz = params.presenceFrequency;
    logPresenceHz.reset (controlRate, kFreqGlideMs, std::log (presenceHz));
    presence.detector = SvfCoeffs::make (FilterType::BandPass, presenceHz, kPresenceQ, 0.0, sr);

    auto resetBell = [this, sr] (DynamicBell& bell, float amount, double hz, double q)
    {
        bell.active = amount > 0.0f;
        bell.amount.reset (controlRate, kParamSmoothMs, amount);
        bell.gain.reset (0.0f);
        bell.stand.reset (0.0f);
        bell.appliedDb = 0.0f;
        bell.eq.setImmediate (SvfCoeffs::make (FilterType::Bell, hz, q, 0.0, sr));
    };
    resetBell (deMud, params.deMud, kDeMudHz, kDeMudQ);
    resetBell (presence, params.presence, presenceHz, kPresenceQ);
    balance.running = false;
    balance.mix.reset (controlRate, kParamSmoothMs, 0.0f);
    if (presence.active && params.presenceMode == PresenceMode::Relative)
        startBalance (true);

    airActive = params.air > 0.0f;
    airAmount.reset (controlRate, kParamSmoothMs, params.air);
    airMix.setImmediate (params.air * kAirMixMax);
    airShelfDb = kAirShelfMaxDb * params.air;
    airShelf.setImmediate (SvfCoeffs::make (FilterType::HighShelf, kAirShelfHz, kAirShelfQ, airShelfDb, sr));

    clearAllStates();
    distortionWindow.reset();
    distortionDb.store (kMinusInfDb, std::memory_order_relaxed);
}

//==============================================================================
void ClarityEnhancer::setParams (const ClarityParams& newParams) noexcept FLUB_NONBLOCKING
{
    const ClarityParams p = sanitise (newParams, params);
    if (p == params)
        return; // the chain pushes every block; unchanged values cost nothing
    params = p;

    shaper.setAttackDb (p.attackDb);
    shaper.setSustainDb (p.sustainDb);
    shaper.setOnsetGateEnabled (p.onsetGate);
    setBandTargets();
    if (wantsBands())
    {
        if (! bands.active)
            activateBands();
        else if (bands.warmCountdown == 0)
            bands.mix.setTarget (1.0f);
    }
    else if (bands.active)
    {
        bands.warmCountdown = 0; // still warming: the mix is at 0, the path stops at the next tick
        bands.mix.setTarget (0.0f);
    }
    logPresenceHz.setTarget (std::log (p.presenceFrequency));

    if (p.deMud > 0.0f && ! deMud.active)
        activateBell (deMud, kDeMudHz, kDeMudQ);
    deMud.amount.setTarget (p.deMud);

    if (p.presence > 0.0f && ! presence.active)
    {
        activateBell (presence, presenceHz, kPresenceQ);
        balance.running = false;
        balance.mix.setImmediate (0.0f);
        if (p.presenceMode == PresenceMode::Relative)
            startBalance (true);
    }
    presence.amount.setTarget (p.presence);

    if (p.air > 0.0f && ! airActive)
        activateAir();
    airAmount.setTarget (p.air);
    airMix.setTarget (p.air * kAirMixMax);
}

void ClarityEnhancer::setBandTargets() noexcept
{
    // clarity.attack and clarity.sustain act on every band; the offsets
    // move the outer bands' attack (each band within the shaper's +-12 dB).
    const ClarityParams& p = params;
    bands.shapers[0].setAttackDb (std::clamp (p.attackDb + p.attackLowDb, -12.0f, 12.0f));
    bands.shapers[1].setAttackDb (p.attackDb);
    bands.shapers[2].setAttackDb (std::clamp (p.attackDb + p.attackHighDb, -12.0f, 12.0f));
    for (auto& ts : bands.shapers)
    {
        ts.setSustainDb (p.sustainDb);
        ts.setSpeed (p.transientSpeed);
        ts.setOnsetGateEnabled (p.onsetGate);
    }
    bands.logSplitHz.setTarget (std::log (p.lowSplitHz));
}

void ClarityEnhancer::activateBands() noexcept
{
    // The shapers start from silence at their targets and warm up on the
    // programme before the crossfade may start (see the header comment).
    bands.active = true;
    bands.splitHz = params.lowSplitHz; // a split moved while the path was off lands at once
    bands.logSplitHz.setImmediate (std::log (bands.splitHz));
    setApplySplit (bands.splitHz);
    bands.shapers[1].setHoldMs (TransientShaper::Timing::midBand (bands.splitHz).holdMs);
    bands.splitter.reset();
    bands.lowState.fill (0.0f);
    bands.highState.fill (0.0f);
    bands.lowDetState1.fill (0.0f);
    bands.lowDetState2.fill (0.0f);
    for (auto& ts : bands.shapers)
        ts.reset();
    bands.mix.setImmediate (0.0f);
    const float warmMs = kBandWarmSlowAttacks * TransientShaper::Timing::lowBand().slowAttackMs / params.transientSpeed;
    bands.warmCountdown = std::max (1, msToSamples (warmMs, spec.sampleRate));
}

void ClarityEnhancer::setApplySplit (double hz) noexcept
{
    bands.splitter.setLowMidFrequency (hz);
    bands.lowG = onePoleTptG (hz, spec.sampleRate);
}

void ClarityEnhancer::delayFrame (std::array<float, kMaxChannels>& x, int numCh) noexcept
{
    if (lookahead == 0)
        return;
    for (int c = 0; c < numCh; ++c)
    {
        float& slot = lookaheadBuf[static_cast<size_t> (c * lookahead + lookaheadPos)];
        const float delayed = slot;
        slot = x[static_cast<size_t> (c)];
        x[static_cast<size_t> (c)] = delayed;
    }
    lookaheadPos = lookaheadPos + 1 == lookahead ? 0 : lookaheadPos + 1;
}

void ClarityEnhancer::activateBell (DynamicBell& bell, double hz, double q) noexcept
{
    // An inactive bell has landed on amount 0 / 0 dB; start from clean state.
    bell.active = true;
    bell.amount.setImmediate (0.0f);
    bell.gain.reset (0.0f);
    bell.stand.reset (0.0f);
    bell.appliedDb = 0.0f;
    bell.bandMs = bell.broadMs = 0.0f;
    bell.detectorState.fill ({});
    bell.eqState.fill ({});
    bell.eq.setImmediate (SvfCoeffs::make (FilterType::Bell, hz, q, 0.0, spec.sampleRate));
}

void ClarityEnhancer::startBalance (bool fromNothing) noexcept
{
    // The followers start empty and are valid after the warm-up. Coming
    // from nothing (a reset, the stage coming on) the relative law is in
    // charge at once and asks for no lift until then; switched from a
    // running absolute law, that law stays in charge through the warm-up.
    balance.running = true;
    balance.fromNothing = fromNothing;
    balance.warmTicks = std::max (1, static_cast<int> (std::ceil (kBalanceWarmMs * 0.001 * controlRate)));
    balance.bodyMs = balance.slowBandMs = balance.slowBodyMs = 0.0f;
    balance.bodyState.fill ({});
    if (fromNothing)
        balance.mix.setImmediate (1.0f);
}

float ClarityEnhancer::relativePresenceDb() const noexcept
{
    if (balance.warmTicks > 0)
        return 0.0f;
    const float slow = powerToDb (balance.slowBandMs) - powerToDb (balance.slowBodyMs);
    const float fast = powerToDb (presence.bandMs) - powerToDb (balance.bodyMs);
    return relativeGainDb (powerToDb (presence.bandMs), std::max (slow, fast));
}

void ClarityEnhancer::activateAir() noexcept
{
    airActive = true;
    airAmount.setImmediate (0.0f);
    airMix.setImmediate (0.0f);
    airShelfDb = 0.0f;
    airShelf.setImmediate (SvfCoeffs::make (FilterType::HighShelf, kAirShelfHz, kAirShelfQ, 0.0, spec.sampleRate));
    for (auto& ch : airChannels)
        ch.clear();
    airShelfState.fill ({});
}

void ClarityEnhancer::clearAllStates() noexcept
{
    bands.splitter.reset();
    bands.lowState.fill (0.0f);
    bands.highState.fill (0.0f);
    bands.lowDetState1.fill (0.0f);
    bands.lowDetState2.fill (0.0f);
    std::fill (lookaheadBuf.begin(), lookaheadBuf.end(), 0.0f);
    lookaheadPos = 0;
    for (auto* bell : { &deMud, &presence })
    {
        bell->bandMs = bell->broadMs = 0.0f;
        bell->detectorState.fill ({});
        bell->eqState.fill ({});
    }
    if (balance.running)
        startBalance (balance.fromNothing);
    for (auto& ch : airChannels)
        ch.clear();
    airShelfState.fill ({});
}

float ClarityEnhancer::flushStates() noexcept
{
    float sum = 0.0f;
    if (bands.active)
    {
        sum += bands.splitter.flushStates (spec.numChannels, kStateFlush);
        for (int c = 0; c < spec.numChannels; ++c)
        {
            const size_t ch = static_cast<size_t> (c);
            sum += flushTiny (bands.lowState[ch]) + flushTiny (bands.highState[ch]) + flushTiny (bands.lowDetState1[ch])
                 + flushTiny (bands.lowDetState2[ch]);
        }
    }
    for (auto* bell : { &deMud, &presence })
    {
        if (! bell->active)
            continue;
        sum += flushTiny (bell->bandMs) + flushTiny (bell->broadMs);
        for (int c = 0; c < spec.numChannels; ++c)
        {
            const size_t ch = static_cast<size_t> (c);
            sum += flushTiny (bell->detectorState[ch]) + flushTiny (bell->eqState[ch]);
        }
    }
    if (presence.active && balance.running)
    {
        sum += flushTiny (balance.bodyMs) + flushTiny (balance.slowBandMs) + flushTiny (balance.slowBodyMs);
        for (int c = 0; c < spec.numChannels; ++c)
            for (auto& s : balance.bodyState[static_cast<size_t> (c)])
                sum += flushTiny (s);
    }
    if (airActive)
    {
        for (int c = 0; c < spec.numChannels; ++c)
        {
            auto& ch = airChannels[static_cast<size_t> (c)];
            for (auto& s : ch.filters)
                sum += flushTiny (s);
            sum += flushTiny (ch.ownMs) + flushTiny (ch.addedMs) + ch.shareNext;
            sum += flushTiny (ch.bandRelease) + flushTiny (ch.highRelease) + flushTiny (ch.env)
                 + flushTiny (airShelfState[static_cast<size_t> (c)]);
        }
    }
    return sum;
}

//==============================================================================
float ClarityEnhancer::Stand::process (float gainDb, int bucketTicks, float closePerTick) noexcept
{
    if (--countdown <= 0)
    {
        lastHigh = high;
        lastLow = low;
        high = low = gainDb;
        countdown = bucketTicks;
    }
    high = std::max (high, gainDb);
    low = std::min (low, gainDb);
    const float range = std::max (high, lastHigh) - std::min (low, lastLow);
    const float target = std::min (kPlayDb, range) * (1.0f - smoothstep (kRippleDb, kMoveDb, range));
    play = std::max (target, play - closePerTick);
    return level = std::clamp (level, gainDb - play, gainDb + play);
}

/** A bell's smoothed gain (dB, before its amount), standing still with
    steadySustain while it only ripples. */
float ClarityEnhancer::standing (DynamicBell& bell, float gainDb) const noexcept
{
    if (params.steadySustain)
        return bell.stand.process (gainDb, standBucketTicks, standClosePerTick);
    bell.stand.reset (gainDb);
    return gainDb;
}

/** The exciter's share for the next control interval: none where the sound's
    own content above 7 kHz is far louder than what would be added. */
void ClarityEnhancer::updateAirShare (AirChannel& ch) const noexcept
{
    ch.share = ch.shareNext;
    float target = 1.0f;
    if (params.steadySustain)
    {
        constexpr float mean = 1.0f / static_cast<float> (kControlInterval);
        ch.ownMs = mean * ch.ownSum + shareMsCoeff * (ch.ownMs - mean * ch.ownSum);
        ch.addedMs = mean * ch.addedSum + shareMsCoeff * (ch.addedMs - mean * ch.addedSum);
        if (ch.ownMs > kShareGate)
            target = smoothstep (kShareNoneDb, kShareAllDb, powerToDb (ch.addedMs) - powerToDb (ch.ownMs));
    }
    ch.ownSum = ch.addedSum = 0.0f;
    const float next = target + shareCoeff * (ch.share - target);
    ch.shareNext = std::abs (next - target) < 1.0e-4f ? target : next; // lands: exactly out, exactly in
}

void ClarityEnhancer::updateBell (DynamicBell& bell, float gainDb, double hz, double q, bool moved) noexcept
{
    if (gainDb != bell.appliedDb || moved)
    {
        bell.appliedDb = gainDb;
        bell.eq.glideTo (SvfCoeffs::make (FilterType::Bell, hz, q, gainDb, spec.sampleRate));
    }
    else
    {
        bell.eq.ramping = false;
    }

    // Switched off and landed on an exact 0 dB identity: stop processing.
    if (bell.amount.getTarget() == 0.0f && bell.amount.getCurrent() == 0.0f && bell.eq.isIdentity())
        bell.active = false;
}

float ClarityEnhancer::updateBalance() noexcept
{
    // Relative presence (docs/11 E07 step 3): the slow followers, and the
    // mix between the two laws (see the header comment).
    const bool relative = params.presenceMode == PresenceMode::Relative;
    if (relative && ! balance.running)
        startBalance (false);
    if (balance.running)
    {
        if (balance.warmTicks > 0)
        {
            if (--balance.warmTicks == 0)
            {
                balance.slowBandMs = presence.bandMs;
                balance.slowBodyMs = balance.bodyMs;
            }
        }
        else
        {
            balance.slowBandMs = presence.bandMs + balanceCoeff * (balance.slowBandMs - presence.bandMs);
            balance.slowBodyMs = balance.bodyMs + balanceCoeff * (balance.slowBodyMs - balance.bodyMs);
        }
    }
    balance.mix.setTarget (relative && (balance.warmTicks == 0 || balance.fromNothing) ? 1.0f : 0.0f);
    const float mix = balance.mix.next();
    if (! relative && mix == 0.0f)
        balance.running = false;
    return mix;
}

void ClarityEnhancer::controlTick() noexcept
{
    const double sr = spec.sampleRate;

    // 1. The 3-band path: the split's glide; stop once faded out.
    if (bands.active)
    {
        if (! wantsBands() && bands.warmCountdown == 0 && bands.mix.getCurrent() == 0.0f && ! bands.mix.isSmoothing())
            bands.active = false;
    }

    bool presenceMoved = false;
    if (logPresenceHz.isSmoothing())
    {
        presenceHz = std::exp (logPresenceHz.next());
        presence.detector = SvfCoeffs::make (FilterType::BandPass, presenceHz, kPresenceQ, 0.0, sr);
        presenceMoved = true;
    }

    if (deMud.active)
    {
        const float amount = deMud.amount.next();
        const float target = deMudGainDb (powerToDb (deMud.bandMs), powerToDb (deMud.broadMs));
        updateBell (deMud, amount * standing (deMud, settle (deMud.gain, target)), kDeMudHz, kDeMudQ, false);
    }

    if (presence.active)
    {
        const float amount = presence.amount.next();
        float target = presenceGainDb (powerToDb (presence.bandMs));
        if (const float mix = updateBalance(); mix > 0.0f)
            target += mix * (relativePresenceDb() - target);
        updateBell (presence, amount * standing (presence, settle (presence.gain, target)), presenceHz, kPresenceQ, presenceMoved);
        if (! presence.active)
        {
            balance.running = false;
            balance.mix.setImmediate (0.0f);
        }
    }

    if (airActive)
    {
        const float amount = airAmount.next();
        const float shelfDb = kAirShelfMaxDb * amount;
        if (shelfDb != airShelfDb)
        {
            airShelfDb = shelfDb;
            airShelf.glideTo (SvfCoeffs::make (FilterType::HighShelf, kAirShelfHz, kAirShelfQ, shelfDb, sr));
        }
        else
        {
            airShelf.ramping = false;
        }
        for (int c = 0; c < spec.numChannels; ++c)
            updateAirShare (airChannels[static_cast<size_t> (c)]);

        if (airAmount.getTarget() == 0.0f && amount == 0.0f && airMix.getTarget() == 0.0f
            && ! airMix.isSmoothing() && airShelf.isIdentity())
            airActive = false;
    }

    if (! std::isfinite (flushStates()))
        clearAllStates();
}

//==============================================================================
void ClarityEnhancer::process (const AudioBlock& block) noexcept FLUB_NONBLOCKING
{
    const int numSamples = block.numSamples;
    const int numCh = std::min ({ block.numChannels, spec.numChannels, kMaxChannels });
    if (numSamples <= 0 || numCh <= 0)
        return;

    for (int pos = 0; pos < numSamples;)
    {
        const int len = std::min (numSamples - pos, controlCountdown);
        const int phase = kControlInterval - controlCountdown;

        // 1. Transient shaper: full band (one linked gain per sample; neutral
        // -> exactly 1) or the 3-band path.
        if (bands.active)
            processBands (block, numCh, pos, len);
        else
            processShaper (block, numCh, pos, len);

        // 2. De-mud, 3. presence, 4. air (each skipped while inactive).
        if (deMud.active)
            processBell (deMud, block, numCh, pos, len, phase, true);
        if (presence.active)
        {
            if (balance.running)
                processBody (block, numCh, pos, len);
            processBell (presence, block, numCh, pos, len, phase, false);
        }
        if (airActive)
            processAir (block, numCh, pos, len, phase);

        pos += len;
        controlCountdown -= len;
        if (controlCountdown == 0)
        {
            controlCountdown = kControlInterval;
            controlTick();
        }
    }

    // Exciter telemetry: a window without air (all sums 0) reads -160 dB.
    if (float db = kMinusInfDb; distortionWindow.advance (numSamples, db))
        distortionDb.store (db, std::memory_order_relaxed);
}

void ClarityEnhancer::processShaper (const AudioBlock& block, int numCh, int pos, int len) noexcept
{
    if (lookahead > 0)
    {
        // The shaper reads the signal lookahead samples ahead of what it shapes.
        std::array<float, kMaxChannels> x {};
        for (int i = pos; i < pos + len; ++i)
        {
            float linked = 0.0f;
            for (int c = 0; c < numCh; ++c)
            {
                x[static_cast<size_t> (c)] = block.channel (c)[i];
                linked = std::max (linked, std::abs (x[static_cast<size_t> (c)]));
            }
            const float g = shaper.computeGain (linked);
            delayFrame (x, numCh);
            for (int c = 0; c < numCh; ++c)
                block.channel (c)[i] = g != 1.0f ? x[static_cast<size_t> (c)] * g : x[static_cast<size_t> (c)];
        }
        return;
    }

    for (int i = pos; i < pos + len; ++i)
    {
        float linked = 0.0f;
        for (int c = 0; c < numCh; ++c)
            linked = std::max (linked, std::abs (block.channel (c)[i]));
        const float g = shaper.computeGain (linked);
        if (g != 1.0f)
            for (int c = 0; c < numCh; ++c)
                block.channel (c)[i] *= g;
    }
}

void ClarityEnhancer::processBands (const AudioBlock& block, int numCh, int pos, int len) noexcept
{
    std::array<float, kMaxChannels> x {};
    for (int i = pos; i < pos + len; ++i)
    {
        if (bands.logSplitHz.isSmoothing())
        {
            bands.splitHz = std::exp (bands.logSplitHz.next());
            setApplySplit (bands.splitHz);
            bands.shapers[1].setHoldMs (TransientShaper::Timing::midBand (bands.splitHz).holdMs);
        }

        // The detectors, on the (undelayed) signal: the LR4 mid and high
        // bands, and for the low band two one-poles at the split (LR2: its
        // 2.6 ms of group delay under the split against LR4's 3.8 ms keeps
        // the gain on a 60 Hz onset, whose one-pole band it lifts).
        float linked = 0.0f;
        std::array<float, 3> peak { 0.0f, 0.0f, 0.0f };
        for (int c = 0; c < numCh; ++c)
        {
            const size_t ch = static_cast<size_t> (c);
            float b0, b1, b2;
            x[ch] = block.channel (c)[i];
            bands.splitter.processSample (c, x[ch], b0, b1, b2);
            float& z1 = bands.lowDetState1[ch];
            const float v1 = (x[ch] - z1) * bands.lowG;
            const float lp1 = v1 + z1;
            z1 = lp1 + v1;
            float& z2 = bands.lowDetState2[ch];
            const float v2 = (lp1 - z2) * bands.lowG;
            const float lp2 = v2 + z2;
            z2 = lp2 + v2;
            linked = std::max (linked, std::abs (x[ch]));
            peak[0] = std::max (peak[0], std::abs (lp2));
            peak[1] = std::max (peak[1], std::abs (b1));
            peak[2] = std::max (peak[2], std::abs (b2));
        }

        // Every shaper runs every sample, so whichever path takes over is current.
        const float full = shaper.computeGain (linked);
        // An onset the full-band shaper's gate sees opens every band's gate,
        // and the mid band's opens the low one (docs/13 S06).
        const float gate = shaper.getOnsetGate(), weakGap = shaper.getWeakGap();
        const float gHigh = bands.shapers[2].computeGain (peak[2], gate, weakGap);
        const float gMid = bands.shapers[1].computeGain (peak[1], gate, weakGap);
        const float gLow = bands.shapers[0].computeGain (peak[0], std::max (gate, bands.shapers[1].getOnsetGate()));

        float m = 0.0f;
        if (bands.warmCountdown > 0)
        {
            if (--bands.warmCountdown == 0 && wantsBands())
                bands.mix.setTarget (1.0f);
        }
        else
        {
            // Smoothstep over the linear ramp: no kink at either end.
            const float t = bands.mix.next();
            m = t * t * (3.0f - 2.0f * t);
        }

        // The gains apply to the complementary one-pole bands of what the
        // shapers read lookahead samples ago: low + mid + high = x, so
        // unity gains leave it exactly, and no band's phase reaches another.
        delayFrame (x, numCh);
        for (int c = 0; c < numCh; ++c)
        {
            const size_t ch = static_cast<size_t> (c);
            const float in = x[ch];
            float& zl = bands.lowState[ch];
            const float vl = (in - zl) * bands.lowG;
            const float low = vl + zl;
            zl = low + vl;
            const float rest = in - low;
            float& zh = bands.highState[ch];
            const float vh = (rest - zh) * bands.highG;
            const float mid = vh + zh; // LP1 at 4 kHz of the rest
            zh = mid + vh;
            const float high = rest - mid;
            const float banded = in + (gLow - 1.0f) * low + (gMid - 1.0f) * mid + (gHigh - 1.0f) * high;
            block.channel (c)[i] = m == 1.0f ? banded : (1.0f - m) * full * in + m * banded;
        }
    }
}

void ClarityEnhancer::processBell (DynamicBell& bell, const AudioBlock& block, int numCh, int pos, int len, int phase,
                                   bool trackBroadband) noexcept
{
    const size_t n = static_cast<size_t> (len);

    // Linked detection on this stage's input: per sample, max over channels
    // of the squared band-pass output (and of the squared input for the
    // broadband reference), then one mean-square follower each.
    std::fill_n (scratchA.begin(), n, 0.0f);
    const SvfCoeffs det = bell.detector;
    for (int c = 0; c < numCh; ++c)
    {
        SvfState s = bell.detectorState[static_cast<size_t> (c)];
        const float* x = block.channel (c) + pos;
        for (size_t i = 0; i < n; ++i)
        {
            const float d = svfTick (det, s, x[i]);
            scratchA[i] = std::max (scratchA[i], d * d);
        }
        bell.detectorState[static_cast<size_t> (c)] = s;
    }
    for (size_t i = 0; i < n; ++i)
        bell.bandMs = scratchA[i] + msCoeff * (bell.bandMs - scratchA[i]);

    if (trackBroadband)
    {
        std::fill_n (scratchB.begin(), n, 0.0f);
        for (int c = 0; c < numCh; ++c)
        {
            const float* x = block.channel (c) + pos;
            for (size_t i = 0; i < n; ++i)
                scratchB[i] = std::max (scratchB[i], x[i] * x[i]);
        }
        for (size_t i = 0; i < n; ++i)
            bell.broadMs = scratchB[i] + msCoeff * (bell.broadMs - scratchB[i]);
    }

    // The EQ runs whenever the stage is active (also at 0 dB, where it is an
    // exact identity) so its state is always current when the gain moves.
    applyGlide (bell.eq, bell.eqState, block, numCh, pos, len, phase);
}

void ClarityEnhancer::processBody (const AudioBlock& block, int numCh, int pos, int len) noexcept
{
    // Relative presence's body (docs/11 E07 step 3), on the stage's input
    // as the band's detector: linked mean square of HP2 200 Hz -> LP2 1 kHz.
    const size_t n = static_cast<size_t> (len);
    std::fill_n (scratchB.begin(), n, 0.0f);
    for (int c = 0; c < numCh; ++c)
    {
        auto& st = balance.bodyState[static_cast<size_t> (c)];
        SvfState hp = st[0], lp = st[1];
        const float* x = block.channel (c) + pos;
        for (size_t i = 0; i < n; ++i)
        {
            const float b = svfTick (bodyFilters[1], lp, svfTick (bodyFilters[0], hp, x[i]));
            scratchB[i] = std::max (scratchB[i], b * b);
        }
        st[0] = hp;
        st[1] = lp;
    }
    for (size_t i = 0; i < n; ++i)
        balance.bodyMs = scratchB[i] + msCoeff * (balance.bodyMs - scratchB[i]);
}

void ClarityEnhancer::processAir (const AudioBlock& block, int numCh, int pos, int len, int phase) noexcept
{
    const size_t n = static_cast<size_t> (len);
    for (size_t i = 0; i < n; ++i)
        scratchA[i] = airMix.next();

    const bool compare = params.steadySustain; // the exciter against the sound's own highs
    for (int c = 0; c < numCh; ++c)
    {
        AirChannel& st = airChannels[static_cast<size_t> (c)];
        // The channel's share of the exciter, gliding across the control interval.
        constexpr float invInterval = 1.0f / static_cast<float> (kControlInterval);
        const float shareStep = (st.shareNext - st.share) * invInterval;
        for (size_t i = 0; i < n; ++i)
            scratchB[i] = scratchA[i] * (st.share + shareStep * static_cast<float> (phase + static_cast<int> (i) + 1));
        float ownSum = 0.0f, addedSum = 0.0f;
        float* d = block.channel (c) + pos;
        ParallelDistortionSums sums;
        for (size_t i = 0; i < n; ++i)
        {
            float high = svfTick (airFilters[0], st.filters[0], d[i]);
            high = svfTick (airFilters[1], st.filters[1], high); // everything above 3.5 kHz
            float b = svfTick (airFilters[2], st.filters[2], high);
            b = svfTick (airFilters[3], st.filters[3], b);       // the 3.5 - 7 kHz band

            // Envelopes: instant rise through the hold, 40 ms fall; then a
            // 0.5 ms smoother so level changes never step (a stepping env
            // would splatter through the -env term of T2).
            st.bandRelease = std::max (st.bandHold.process (std::abs (b)), st.bandRelease * airReleaseCoeff);
            st.highRelease = std::max (st.highHold.process (std::abs (high)), st.highRelease * airReleaseCoeff);
            const float target = std::max (st.bandRelease, kAirSkirtFloor * st.highRelease);
            st.env = target + airSmoothCoeff * (st.env - target);

            const float xn = st.env > 0.0f ? std::clamp (b / st.env, -1.0f, 1.0f) : 0.0f;
            const float x2 = xn * xn;
            const float h = kAirW2 * (2.0f * x2 - 1.0f) + kAirW3 * xn * (4.0f * x2 - 3.0f);
            float y = h * st.env;
            y = svfTick (airFilters[4], st.filters[4], y);
            y = svfTick (airFilters[5], st.filters[5], y);
            // Telemetry: the exciter's input and its linear branch (the band
            // through the same high-pass) against what it adds.
            float lin = svfTick (airFilters[4], st.filters[6], b);
            lin = svfTick (airFilters[5], st.filters[7], lin);
            const float added = scratchB[i] * y;
            if (compare)
            {
                float own = svfTick (airFilters[4], st.filters[8], d[i]);
                own = svfTick (airFilters[5], st.filters[9], own);
                ownSum += own * own;
                addedSum += scratchA[i] * scratchA[i] * y * y;
            }
            sums.add (d[i], scratchB[i] * lin, added);
            d[i] += added;
        }
        st.ownSum += ownSum;
        st.addedSum += addedSum;
        if (sums.isFinite())
            distortionWindow.channel (c).merge (sums);
    }

    applyGlide (airShelf, airShelfState, block, numCh, pos, len, phase);
}

void ClarityEnhancer::applyGlide (TransientShaper::SvfGlide& glide, std::array<SvfState, kMaxChannels>& state,
                                  const AudioBlock& block, int numCh, int pos, int len, int phase) noexcept
{
    const size_t n = static_cast<size_t> (len);
    if (glide.ramping)
    {
        // Ramp position from the global control phase: independent of block splits.
        constexpr float invInterval = 1.0f / static_cast<float> (kControlInterval);
        for (size_t i = 0; i < n; ++i)
            rampScratch[i] = glide.at (static_cast<float> (phase + static_cast<int> (i) + 1) * invInterval);
        for (int c = 0; c < numCh; ++c)
        {
            SvfState s = state[static_cast<size_t> (c)];
            float* d = block.channel (c) + pos;
            for (size_t i = 0; i < n; ++i)
                d[i] = svfTick (rampScratch[i], s, d[i]);
            state[static_cast<size_t> (c)] = s;
        }
    }
    else
    {
        const SvfCoeffs cf = glide.end;
        for (int c = 0; c < numCh; ++c)
        {
            SvfState s = state[static_cast<size_t> (c)];
            float* d = block.channel (c) + pos;
            for (size_t i = 0; i < n; ++i)
                d[i] = svfTick (cf, s, d[i]);
            state[static_cast<size_t> (c)] = s;
        }
    }
}
} // namespace flub
