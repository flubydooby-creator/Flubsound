// Flubsound Pro - the per-strip processing chain (the heart of the engine).
//
//   in (2 / 6 / 8 ch)
//    -> input gain -> AutoLevel (LUFS)                 [all input channels]
//    -> content analysis tap (docs/11 E34; ContentAnalysis.h): reads only,
//       while Smart macros (setSmartMacros) or a reader need it
//    -> ActiveChannelDetector (5.1/7.1: surround or stereo-only content?)
//    -> fold to stereo, one of (crossfaded, docs/11 E01 / E27):
//         HeadphoneVirtualizer (5.1/7.1 -> binaural, virt.on),
//         ITU-R BS.775 downmix at -3 dB (virt.on off), or
//         stereo passthrough (unity BS.775: FL/FR-only content, a forced
//         stereo fold or a game that renders its own HRTF);
//       the LFE is folded by the same LfeFold in all three
//       - from here on the chain is STEREO
//    -> (dry reference for the global bypass, input meters, "pre" tap)
//    -> automatic preamp (auto.preamp, docs/11 E11; unity while off)
//    -> loudness contour (contour.on, docs/11 E32; LoudnessContour.h): the
//       ISO 226 lift for the playback level below the reference, with its
//       own headroom trim; idle and untouched while off
//    -> [slot] SpectralNoiseGate      (Quality latency profile only)
//    -> [slot] Neural (AsyncModelProcessor; only while a model is installed
//              and eligible for the latency profile, see setNeuralModel)
//    -> Warmth tilt (warmth.tone, docs/11 E14; ToneTilt.h): a body bell up
//       and a high shelf down with automatic level compensation, ahead of
//       every stage the SafetyGovernor scales or taps (its measure stays
//       open loop, and the bell does not lift the bass engine's
//       harmonics); idle and untouched at 0
//    -> [slot] ParametricEq (10 bands)
//    -> [slot] DynamicEq (4 user bands + 4 internal mode bands)
//    -> [slot] BassEngine
//    -> [slot] ClarityEnhancer
//    -> [slot] Saturator (oversampled)
//    -> [slot] Smoothness (SmoothnessGuard, docs/11 E07; smooth.amount, off
//              by default): a de-esser that takes back what the slots
//              since the dynamic EQ's input added to the sibilant band,
//              against that input (the reference, delayed by the slots in
//              between); zero latency
//    -> [slot] StereoSpatializer      (forced width 1 / space 0 / crossfeed 0 /
//                                      focus 0 when the virtualiser produced
//                                      binaural output or the game renders
//                                      its own HRTF, virt.ownHrtf)
//    -> personal per-ear stage (docs/11 E33; PersonalProfile.h): the
//       listener's per-ear gain, balance and 8-band EQ with its headroom
//       reservation, from setPersonalProfile() (not a parameter); the
//       identity, untouched, without a profile
//    -> [slot] Compressor (look-ahead, up/down), with the Startle Guard
//              (guard.range, docs/11 E21; StartleGuard.h) measuring its
//              input and turning down its output: a fast, programme-relative
//              ceiling for loud events that uses the slot's latency as its
//              look-ahead (off by default)
//    -> [slot] LoudnessMaximizer (glue + clipper + true-peak limiter)
//    -> output gain -> global bypass crossfade (dry delayed by total latency,
//       optionally loudness matched) -> meters / analyser taps
//    -> delta listen (docs/13 S08; momentary, setDeltaListen: the output
//       crossfaded to processed minus the aligned original, or to one
//       module's own delta; idle and untouched while off) -> out (2 ch)
//
// Per block (RT): input sanitiser -> snapshot store -> MacroMap (Boost
// Intensity + mode macros, governed; at protection strength Normal / Strict
// also the base drives, see Protection.h) -> mode policy -> push params into
// modules -> process -> telemetry (limiter GR, measured THD+N of saturator +
// clipper; at Normal / Strict the maximizer's share is at least its
// whole-stage residual, the limiter's gain modulation included, docs/11
// E06 step 1) -> SafetyGovernor / AutoDrive updates for the next block. At
// Normal / Strict the governor runs its measured loop (docs/11 E06 Phase 3,
// Protection.h) on taps the chain takes around the slots: the bass engine's
// and the saturator .. maximizer span's input (mid, delayed by the span's
// latency) and output for two WeightedResidual analysers, the maximizer
// input's peaks and RMS per tick for the feed-forward (with the clipper's
// settings), the limiter's window GR for the release tie, and the input's
// and output's PLR; its
// harmonics scale multiplies bass.harmonics. The tonal-balance rule (docs/11
// E07) compares the dynamic EQ's input with the chain's output
// (TonalBalanceMeter) and its scale multiplies what the macros add to
// clarity.presence and clarity.air and the ranges of the Gaming Voice & Score
// band and the Music air band (the automatic preamp still sees the unscaled
// values). At Off none of this runs. The governor's readouts go to MeterBus
// once per host block (governor*, tonalLiftDb), and its learned state to a
// seqlock a replacing chain reads (adoptGovernorState, docs/11 E06 (2)).
//
// Bed-lift budget (max.bedLift, docs/11 E19 step 3; LoudnessMaximizer.h):
// the chain measures the lift ahead of the maximizer as the background
// (BackgroundTracker, the E19 minimum-statistics law, stepped every 10 ms
// on a 50 ms K-weighted level) of the maximizer's input minus that of the
// chain's input (after AutoLevel, whose levelling is on purpose): the bed's
// lift, which 20-80 ms cues barely move. The trackers step only on the
// programme's bed: not while a 400 ms loudness of the input reads more
// than 6 LU over its background (an event), nor while the maximizer's
// budget weight is below 1 (loud programme), nor for 2 s after either.
// Only while a budget is set; the result goes to the maximizer.
//
// Automatic preamp (docs/11 E11). The chain's static maximum boost is
// predicted from the effective values (macros included, the governor's
// scales not: the preamp follows what was asked for, not the governor's
// reaction to it; nor the GUI's momentary audition bypass) on the exact
// digital responses of the stages that can raise the level, in the chain's
// order: the loudness contour's lift net of its trim (docs/11 E32) and the
// Warmth tilt's sections with its level compensation at the target amount
// (docs/11 E14: the measured trim, in 0.25 dB steps), the parametric EQ
// (bands and output gain), the dynamic EQ (static gains, and each user and
// mode band's dynamic gain), the bass shelf (with the subsonic high-pass,
// less the headroom protection's withdrawal), the bass harmonics (added
// power) and Small Speaker Mode's high-pass, presence and the air shelf,
// the saturator's wet make-up, the Bs2b / Meier crossfeed's sum on a
// centred source (up to +2.7 dB at low frequencies) and the compressor's
// net gain (make-up minus its reduction, mixed); the surround fold's -3 dB
// trim counts against them. Left out: the transient shaper, the air and
// saturation harmonics, the maximizer's drive (loudness on purpose).
// Level-dependent terms (docs/11 E11, Phase 3 batch 5): presence (both
// laws), the dynamic EQ, the bass protection and the compressor are taken
// at a programme level - pink noise high-passed at 20 Hz, centred, at
// programmeDb RMS per channel: each term's detector reads the programme
// through the stages before it (pinkPowerDb), with its crest and spread
// fitted on that pink through the module itself (ProcessingChain.cpp). The
// chain's programme level is the loud parts' level of its input (after
// AutoLevel, before the preamp): the 3 s loudness (inLoudness) as a
// pink-equivalent RMS, held at its maximum for kProgrammeHoldSeconds, then
// released at kProgrammeReleaseDbPerSecond, gated at kProgrammeGateLufs,
// after kProgrammeWarmSeconds; kNominalProgrammeDb until then. The
// published prediction (getPredictedBoostDb) is the model at that level:
// on pink it is within 1 dB of the rendered transfer's maximum for every
// factory preset at Boost 0 / 50 / 100 (-30 .. -18 dBFS; hotter programme
// over-predicts where saturation compresses). The preamp's own model takes
// the boosts that withdraw on loud programme (presence, the dynamic EQ, the
// bass protection) at a quiet programme's size (kPreampQuietProgrammeDb):
// they withdraw only after their detectors' attack, so an onset - what
// reaches the limiter - still gets them in full; the compressor (its
// look-ahead meets the onsets) and the level-invariant terms as predicted.
// A Relative presence is level-invariant, so the preamp counts its lift on
// the programme's balance, not a full 6 dB.
// The prediction uses headroom::predictMaxBoostWith (the 1/12-octave grid
// and golden-section refinement of DeviceCorrection.h) with the programme
// weighting, on the audio thread without allocation, whenever an input
// changes, at most once per kHeadroomUpdateMs (two models while auto.preamp
// is on, 20 - 50 us each plus about 25 us per prediction).
// preamp = -max(0, prediction - auto.preampAllowance), glided over 20 ms.
// It is applied after the dry reference and the input meters: AutoLevel's
// detector does not see it (AutoLevel would otherwise cancel it), bypass
// compares against the unprocessed signal, and every module - EQ first -
// sees the lowered level, so a boosted chain reaches the maximizer with the
// headroom its boosts use instead of driving the limiter.
// Hot programme (auto.preampHot, docs/11 E11 Phase 3 batch 2; only with
// auto.preamp). On a hot master (peaks at -0.3 dBTP) what the allowance
// leaves in, the maximizer's drive (Boost's loudness) and the transient
// shaper's onset lift (Punch) have no room under the ceiling and only drive
// the limiter. The chain then holds the sample peak of what the preamp gets
// (per segment, the sanitiser's muted blocks left out; a new peak at once,
// held kHotHoldSeconds, then released at kHotReleaseDbPerSecond) and lowers
// the preamp further by
//   hot  = -clamp (peak + gain - ceiling, 0, max (0, gain))
//   gain = prediction + preamp (what the allowance leaves) + the applied
//          max.drive (the maximizer on; else 0, with a 0 dBFS ceiling)
//          + 0.5 x the applied clarity.attack (>= 0, Clarity on)
// so the held peak reaches the maximizer at its ceiling at most, and
// programme with room keeps all of it, bit for bit. The half attack is a
// tuned share (an onset rarely gets the whole attack gain; the whole one
// cost Punchy Pop another 1.3 LU on a hot master). The limiter still
// catches the first peak of a louder passage (no look-ahead).
// getAutoPreampDb() includes it.
//
// Input sanitiser (docs/11 E10 Phase 1), before anything else sees the block:
//   * a NaN / Inf anywhere drops the whole block (silence out) and resets the
//     signal path, not the control loops (they never see it);
//   * a finite sample beyond +24 dBFS (kSanitiseLimit; no real source gets
//     there, a driver or decoder fault does, e.g. 1e30) is muted - set to 0,
//     not clamped: a clamped +24 dBFS sample would still hit every detector in
//     the signal path - and the block is hidden from the control loops
//     (AutoLevel, AutoDrive, the governor's detectors, the loudness match),
//     which hold for it, so one corrupt sample cannot move them for seconds.
//   Both are counted on MeterBus (corruptSampleCount, droppedBlockCount).
//
// Latency is the sum of the slot latencies for the current latency profile
// and is constant until the next prepare(). Latency profiles (48 kHz):
//   Quality    : gate 1024, sat 2x HQ, clarity LA 1 ms, comp LA 3 ms, max 4x HQ + 2 ms TP limiter (1400 smp ~ 29.2 ms)
//   Balanced   : no gate,   sat 2x LQ, comp LA 1 ms, max 4x HQ + 1.5 ms  (192 smp = 4.0 ms)
//   LowLatency : no gate,   sat 2x LQ, comp LA 0.5 ms, max 2x LQ + 0.5 ms (100 smp ~ 2.1 ms)
// plus, while a neural model is active, its fixed latency L (docs/09 §1.1).
// Look-aheads and the gate frame are defined in ms (the frame is 21.3 ms,
// rounded to a power of two: 1024 at 44.1 / 48 kHz, 2048 at 96, 4096 at
// 192 kHz); the oversampler FIRs and the true-peak detector are in samples.
// Below 32 kHz (hands-free links) a requested Quality runs as Balanced
// (docs/11 E42a): getLatencyProfile() is the profile in effect,
// getRequestedLatencyProfile() the stored one.
//
// Neural slot (docs/09-future-roadmap.md §1.1). Empty by default: the slot is
// then skipped like the gate outside Quality, so latency and output are
// exactly those of a chain without it. A model installed with
// setNeuralModel() takes effect at the next prepare() (needsReprepare()
// reports the pending change), where it joins the chain only if
// isEligible (profile, L, sampleRate) holds, its sample rate matches and (in
// real time) maxBlockSize fits its safety frames; otherwise it stays out (no
// worker, no latency) and getNeuralStatus() says why. It sits after the gate and before the EQ: upstream of every dynamics
// stage, so the compressor and the maximizer's true-peak limiter act on what
// the model's controls did and the ceiling guarantee holds whatever gain it
// applies (up to AsyncModelConfig::maxGain); downstream of the gate, whose
// noise-floor statistics would otherwise pump with the model's frame-rate
// gain; and ahead of the tonal / saturation / width stages, so a model sees
// the source signal it was trained on rather than the user's colouring.
#pragma once

#include "MacroMap.h"
#include "MeterBus.h"
#include "ModuleSlot.h"
#include "Parameters.h"
#include "PersonalProfile.h"
#include "Protection.h"
#include "StartleGuard.h"
#include "flub/analysis/LoudnessMeter.h"
#include "flub/analysis/PeakMeters.h"
#include "flub/common/Realtime.h"
#include "flub/common/SmoothedValue.h"
#include "flub/dsp/ActiveChannelDetector.h"
#include "flub/dsp/BackgroundTracker.h"
#include "flub/dsp/BassEngine.h"
#include "flub/dsp/Bs775Fold.h"
#include "flub/dsp/ClarityEnhancer.h"
#include "flub/dsp/Compressor.h"
#include "flub/dsp/DeviceCorrection.h"
#include "flub/dsp/DynamicEq.h"
#include "flub/dsp/HeadphoneVirtualizer.h"
#include "flub/dsp/LoudnessContour.h"
#include "flub/dsp/LoudnessMaximizer.h"
#include "flub/dsp/ParametricEq.h"
#include "flub/dsp/Saturator.h"
#include "flub/dsp/SmoothnessGuard.h"
#include "flub/dsp/SpectralNoiseGate.h"
#include "flub/dsp/StereoSpatializer.h"
#include "flub/dsp/ToneTilt.h"
#include "flub/dsp/TonalBalanceMeter.h"
#include "flub/dsp/WeightedResidual.h"
#include "flub/neural/AsyncModelProcessor.h"
#include "flub/neural/Eligibility.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <limits>
#include <memory>
#include <type_traits>
#include <vector>

namespace flub
{
struct ChainConfig
{
    double sampleRate = 48000.0;
    int maxBlockSize = 512;
    int inputChannels = 2; // 2, 6 (5.1) or 8 (7.1)
};

/** Settings for the neural slot (ProcessingChain::setNeuralModel). */
struct NeuralSlotConfig
{
    AsyncModelConfig processor;                     // safety frames, fallback, ramp, gain bound (offline is set from context)
    /** Offline (batch render, never an audio callback): any model is
        eligible, any block length is accepted, and the processor runs in
        offline mode, so a render faster than real time gets every frame's
        result (AsyncModelProcessor.h). */
    ModelContext context = ModelContext::Realtime;
};

/** Why the neural slot is (not) in the chain, as of the last prepare(). */
enum class NeuralSlotState : int
{
    Empty = 0,              // no model installed
    Active = 1,             // in the chain: latency includes the model's L
    Ineligible = 2,         // L exceeds the prepared latency profile's budget
    SampleRateMismatch = 3, // the model was trained for another sample rate
    InvalidModel = 4,       // the runner's description is invalid (inert processor)
    PrepareFailed = 5,      // the runner's prepare() or the worker thread threw
    BlockTooLarge = 6       // Realtime: maxBlockSize > safetyFrames * frameSize, so frames would miss whatever the model's speed
};

struct NeuralSlotStatus
{
    NeuralSlotState state = NeuralSlotState::Empty;
    int modelLatencySamples = 0; // the model's L (whether or not it is in the chain)
    bool changePending = false;  // setNeuralModel / clearNeuralModel since the last prepare()
};

/** One-line explanation of a state, for the UI (static storage). */
const char* neuralSlotReason (NeuralSlotState state) noexcept;

/** The neural slot's telemetry (AsyncModelProcessor counters, restarting at
    prepare()); zero while the slot is not in the chain. */
struct NeuralSlotCounters
{
    uint64_t deadlineMisses = 0, modelFailures = 0, framesProcessed = 0;
};

class ProcessingChain
{
public:
    explicit ProcessingChain (param::ParameterStore& store);

    /** Non-RT. Reads structural parameters (latency profile) from the store,
        swaps in a pending neural model and decides whether it is in the chain.
        A re-prepare at the same sample rate and input layout (a plug-in
        host's prepareToPlay) keeps what the SafetyGovernor has learned, as
        reset() does (Normal / Strict; docs/11 E06); a new rate or layout
        starts afresh. The automatic preamp's programme level starts again
        at kNominalProgrammeDb. */
    void prepare (const ChainConfig& config);
    void reset() noexcept;

    /** RT. io.numChannels == config.inputChannels, numSamples <= maxBlockSize.
        Output is written to channels 0/1; channels >= 2 are cleared. */
    void process (const AudioBlock& io) noexcept FLUB_NONBLOCKING;

    int getLatencySamples() const noexcept { return totalLatency; }
    /** The latency profile in effect since the last prepare() (constant until
        the next one): the stored latency.profile, except that Quality runs as
        Balanced below 32 kHz (docs/11 E42a). */
    param::LatencyProfileValue getLatencyProfile() const noexcept { return static_cast<param::LatencyProfileValue> (profileAtPrepare); }
    /** The latency.profile the store held at the last prepare(); differs from
        getLatencyProfile() only while Quality is clamped (for a UI note). */
    param::LatencyProfileValue getRequestedLatencyProfile() const noexcept { return static_cast<param::LatencyProfileValue> (requestedProfileAtPrepare); }
    double getSampleRate() const noexcept { return config.sampleRate; }
    const ChainConfig& getConfig() const noexcept { return config; }

    /** True when a structural parameter changed since prepare(), or a neural
        model was installed or cleared; the host must call prepare() again
        from a non-RT thread (with a short fade). */
    bool needsReprepare() const noexcept;

    /** Momentary "listen without this module" (the GUI's hold-to-bypass A/B):
        forces the module whose enable parameter is `enableParamId` (GateOn,
        EqOn, DynEqOn, BassOn, ClarityOn, SaturationOn, SpatialOn,
        CompressorOn, MaximizerOn, VirtualizerOn) off whatever the store or
        the macros say, through the module's normal click-free bypass fade.
        Callable from any thread (one atomic); not stored, not in presets.
        Other ids are ignored. */
    void setAuditionBypass (int enableParamId, bool bypassed) noexcept;
    bool isAuditionBypassed (int enableParamId) const noexcept;

    // ---- Delta listen (docs/13 S08; the app's hold-to-listen "Δ") ---------
    /** While on, the chain plays only what it adds: its processed output
        minus the time-aligned original. The original is the bypass
        reference (the input after input gain, AutoLevel and the 5.1 / 7.1
        fold, delayed by the chain latency) before its loudness match and
        safety limiter; the processed side is the output before the bypass
        crossfade and the comparison trim. So with Bypass off the delta is
        exactly what Bypass (unmatched) takes away, and it plays whatever
        Bypass is doing: a held delta overrides it. The meters, the loudness
        measures and the analyser taps keep reading the normal output, and no
        control loop sees the delta (it is mixed in after all of them).
        Switching in and out crossfades over kDeltaFadeMs, the bypass's ramp
        (after up to the chain latency of silence-free warm-up, see
        prepare()), so neither edge clicks; off, the output is untouched, bit
        for bit. Momentary: not a parameter, never stored, not in presets;
        prepare() keeps the request. Any thread (one atomic), taken at the
        next process() block. */
    void setDeltaListen (bool on) noexcept FLUB_NONBLOCKING;
    /** The delta of one module alone: its output minus its own input at its
        place in the chain (each delayed so the two line up), delayed by the
        latency after it so it plays in time with the rest. For the slotted
        modules (GateOn, EqOn, DynEqOn, BassOn, ClarityOn, SaturationOn,
        SpatialOn, CompressorOn - with the Startle Guard on its output -,
        MaximizerOn); false (nothing changes) for any other id. A module that
        is off, or out of the chain (the gate outside Quality), adds nothing:
        its delta is silence. on = false ends it only while it is this
        module's. Any thread (one atomic). */
    bool setModuleDeltaListen (int enableParamId, bool on) noexcept FLUB_NONBLOCKING;
    static bool supportsModuleDelta (int enableParamId) noexcept;
    /** The request as last set: 0 off, kDeltaChain, or kDeltaModule + the
        module's slot. Any thread. */
    int getDeltaListenRequest() const noexcept { return deltaRequest.load (std::memory_order_relaxed); }
    static constexpr int kDeltaOff = 0, kDeltaChain = 1, kDeltaModule = 2;
    static constexpr float kDeltaFadeMs = 30.0f;  // the crossfade (= the bypass crossfade)
    static constexpr float kDeltaRmsMs = 300.0f;  // the readout's RMS integration (as LevelMeter)
    static constexpr float kDeltaPeakFallDbPerSecond = 20.0f; // the readout's sample-peak release
    /** The delta's share of the output at the end of the last block (0 = the
        normal output, 1 = the delta alone). Any thread. */
    float getDeltaListenMix() const noexcept { return deltaMixPublished.load (std::memory_order_relaxed); }
    /** The delta's level while it runs (whether or not it is heard yet):
        RMS over kDeltaRmsMs and the sample peak (released at
        kDeltaPeakFallDbPerSecond) of the louder channel, dBFS, measured on
        the delta itself (not the crossfade); kMinusInfDb while the delta does
        not run. Published once per block; any thread. */
    float getDeltaRmsDb() const noexcept { return deltaRmsDb.load (std::memory_order_relaxed); }
    float getDeltaPeakDb() const noexcept { return deltaPeakDb.load (std::memory_order_relaxed); }

    /** 5.1 / 7.1 strips (docs/11 E27): forget the input-channel detection,
        including a confirmed-surround latch, and start over ("Surround,
        unconfirmed"), as prepare() does. For the host when the routed
        process or the source changes on the same device. Any thread (one
        atomic, taken by the next process()). */
    void redetectInputChannels() noexcept FLUB_NONBLOCKING { redetectRequest.store (true, std::memory_order_relaxed); }

    /** How far the SafetyGovernor reaches (Protection.h): Off (default)
        governs the macro amounts only, Normal also the base max.drive,
        sat.drive and bass.harmonics, Strict as Normal with the scale's floor
        at 0. A host / user safety setting, not a preset value: any thread
        (one atomic), taken by the next process(). */
    void setProtectionStrength (ProtectionStrength s) noexcept FLUB_NONBLOCKING { protectionStrength.store (static_cast<int> (s), std::memory_order_relaxed); }
    ProtectionStrength getProtectionStrength() const noexcept { return static_cast<ProtectionStrength> (protectionStrength.load (std::memory_order_relaxed)); }
    /** Non-RT, after prepare() and before this chain runs: takes over the
        protection strength of `previous` - the chain this one replaces
        (MixEngine::configureFrom, the crossfaded engine swap) - and what its
        SafetyGovernor has learned (SafetyGovernor::Memory, docs/11 E06 (2)),
        as published after previous's last block; `previous` may be running
        on the audio thread. The governor applies it at once (Off: the
        stepwise scale; Normal / Strict: the scales and the probe memory,
        held until the readings are back).
        reset() keeps it too at Normal / Strict (SafetyGovernor::restart), and
        so does a re-prepare at the same rate and layout. */
    void adoptGovernorState (const ProcessingChain& previous) noexcept;

    /** The playback level relative to the loudness contour's reference, dB
        (docs/11 E32): the OS output endpoint's volume minus the volume the
        user set as the reference, from the host that reads it
        (PlatformServices EndpointVolume); added to contour.level, so a
        plug-in without it uses the parameter alone. Only the contour reads
        it, and only while contour.on. Any thread (one atomic), taken by the
        next process(). */
    void setListeningLevelDb (float dbReReference) noexcept FLUB_NONBLOCKING
    {
        listeningLevelDb.store (std::isfinite (dbReReference) ? dbReReference : 0.0f, std::memory_order_relaxed);
    }
    float getListeningLevelDb() const noexcept { return listeningLevelDb.load (std::memory_order_relaxed); }

    /** "Headset enhancement is ON" (docs/11 E16): the output device applies
        its own enhancement (Superhuman Hearing, on-board EQ or virtual
        surround). While on, Gaming Footsteps and Detail reach the chain at
        most at 30 % (MacroMap::kOnboardCapMacroLimit) and the virtualiser is
        held off (MacroMap::apply); the store and preset values are
        untouched. A host setting per output device, not a parameter: any
        thread (one atomic), glides in and out over kOnboardCapGlideMs from
        the next process() (at once at prepare(), and on a chain's first
        block). adoptGovernorState() carries it to a swapped-in chain.
        MeterBus::onboardCapActive reads true while any of it applies. */
    void setOnboardEnhancementCap (bool on) noexcept FLUB_NONBLOCKING { onboardCapRequest.store (on, std::memory_order_relaxed); }
    bool getOnboardEnhancementCap() const noexcept { return onboardCapRequest.load (std::memory_order_relaxed); }
    static constexpr float kOnboardCapGlideMs = 250.0f;

    /** "This output is headphones" (docs/13 S13). Studio Monitors plays two
        virtual loudspeakers, which on real loudspeakers would be a second
        room on top of the listener's, so the chain runs it only while its
        host has said so: false until then, and the host takes it back when
        the output changes to a device the user has not confirmed. A host
        setting per output device, not a parameter: any thread (one atomic),
        taken by the next process(), faded like the switch itself.
        adoptGovernorState() carries it to a swapped-in chain. The rest of
        the rules (applyParameters; MeterBus::studioMonitorsState says which
        one holds): Music mode only; not while the virtualiser renders the
        strip's surround or a game its own HRTF; while it runs the headphone
        crossfeed is 0. */
    void setHeadphonesConfirmed (bool on) noexcept FLUB_NONBLOCKING { headphonesConfirmed.store (on, std::memory_order_relaxed); }
    bool getHeadphonesConfirmed() const noexcept { return headphonesConfirmed.load (std::memory_order_relaxed); }

    /** Smart macros (docs/11 E34; a preset's "smart" flag, PresetIO.h): the
        content analysis tap (ContentAnalysis.h) runs in-line on the input,
        after AutoLevel and ahead of the stereo fold, and its state sets the
        multipliers MacroMap::apply puts on what the macros add
        (MacroMap::smartModulation: less attack and drive on a limited
        master, less bass on bass-heavy and less air on bright programme).
        They move once per governor tick (10 ms, so the result does not
        depend on the host block), down at kSmartFallPerTick and back up at
        kSmartRisePerTick, and hold while the state is not valid (the first
        second of programme) and through silence. Off (the default) is
        bit-identical to a chain without it; switched off, the multipliers
        glide back to 1 before the modulation is dropped. A host / preset
        setting, not a parameter: any thread (one atomic), taken by the next
        process(); adoptGovernorState() carries it and the multipliers. */
    void setSmartMacros (bool on) noexcept FLUB_NONBLOCKING { smartRequest.store (on, std::memory_order_relaxed); }
    bool getSmartMacros() const noexcept { return smartRequest.load (std::memory_order_relaxed); }
    static constexpr float kSmartFallPerTick = 0.04f, kSmartRisePerTick = 0.005f; // 0.25 s / 2 s for the whole range
    /** Runs the content analysis tap without Smart macros, for a reader of
        getContentAnalysis() (a meter, E38's chips). Any thread. */
    void setContentAnalysisTap (bool on) noexcept FLUB_NONBLOCKING { analysisTapRequest.store (on, std::memory_order_relaxed); }
    /** The tap's state as of its last programme frame (10 Hz); false while
        it has published nothing since prepare() / reset(). Any thread. */
    bool getContentAnalysis (AnalysisState& out) const noexcept { return analysisSnapshot.read (out); }
    /** The Smart multipliers applied in the last block (all 1 while off). Any thread. */
    MacroModulation getSmartModulation() const noexcept
    {
        constexpr auto rl = std::memory_order_relaxed;
        return { publishedModulation[0].load (rl), publishedModulation[1].load (rl), publishedModulation[2].load (rl),
                 publishedModulation[3].load (rl) };
    }

    /** The safe speaker profile's bass cap (docs/11 E51): while the host
        plays an unplanned fallback to speakers, the bass lift - the bass
        engine's boost plus the parametric EQ's positive low shelves and
        its positive bells at or below kSafeSpeakerBassBandHz - is scaled
        down together so that its sum stays within capDb (their total lift
        towards DC). The bass engine keeps running (subsonic, mono bass,
        Tighten, harmonics); nothing under the cap moves; the store and
        presets are untouched, and effectiveValue() shows the capped gains.
        +inf (the default) or anything not finite = no cap; negative values
        count as 0. A host setting, not a parameter: any thread (one
        atomic), taken by the next process(); the modules smooth the gain
        change (click-free). adoptGovernorState() carries it. */
    void setSafeSpeakerBassCapDb (float capDb) noexcept FLUB_NONBLOCKING
    {
        safeSpeakerBassCapDb.store (std::isfinite (capDb) ? std::max (0.0f, capDb) : kNoBassCap, std::memory_order_relaxed);
    }
    float getSafeSpeakerBassCapDb() const noexcept { return safeSpeakerBassCapDb.load (std::memory_order_relaxed); }
    static constexpr float kNoBassCap = std::numeric_limits<float>::infinity();
    static constexpr float kSafeSpeakerBassBandHz = 150.0f;

    /** The loudness contour as applied (docs/11 E32): its lift at 50 Hz
        (without the trim) and its headroom trim (dB <= 0). 0 while off. Any thread. */
    float getContourLiftAt50HzDb() const noexcept { return contour.getAppliedLiftAt50HzDb(); }
    float getContourTrimDb() const noexcept { return contour.getAppliedTrimDb(); }
    /** The contour itself (its target design), for tests and diagnostics on
        the audio thread or after a render. */
    const LoudnessContour& getLoudnessContour() const noexcept { return contour; }

    /** The Warmth tilt (docs/11 E14; ToneTilt.h): its amount and level
        compensation as applied, for tests and diagnostics. */
    const ToneTilt& getWarmthTilt() const noexcept { return warmthTilt; }

    // ---- Personal hearing profile (docs/11 E33; PersonalProfile.h) ------
    /** The listener's per-ear profile. Not a parameter: preset loads, A/B
        banks, the macros and the automatic profiles never touch it. On the
        thread that prepares the chain (never concurrently with prepare()):
        designs it and hands it to the audio thread wait-free, which
        crossfades to it (DeviceCorrection::kCrossfadeMs). prepare()
        re-designs it at the new rate; adoptGovernorState() carries it to a
        swapped-in chain. False if the hand-over ring was full (the audio
        thread has not run for several changes): retryPersonalProfile() (a
        host timer), the next call or prepare() hands it over. */
    bool setPersonalProfile (const PersonalProfile& profile) { return personal.setProfile (profile); }
    bool retryPersonalProfile() { return personal.retryPending(); }
    /** The profile last given (sanitised), its design and its headroom
        reservation (dB <= 0); on the thread that sets it. */
    const PersonalProfile& getPersonalProfile() const noexcept { return personal.getProfile(); }
    const CorrectionCurve& getPersonalCurve() const noexcept { return personal.getCurve(); }
    float getPersonalReservationDb() const noexcept { return personal.getReservationDb(); }
    /** Structural, before prepare(): where the per-ear stage runs.
        BeforeCompressor (the default) is the product's; AfterMaximizer is
        the measured alternative (PersonalProfile.h), which adds its per-ear
        limiters' latency. */
    void setPersonalPlacement (PersonalPlacement placement) noexcept { personalPlacement = placement; }
    PersonalPlacement getPersonalPlacement() const noexcept { return personal.getPlacement(); }

    /** Input samples with a magnitude above this (+24 dBFS) are corrupt and
        muted by the sanitiser (see the header comment). */
    static constexpr float kSanitiseLimit = 15.85f;

    /** The dynamic EQ's internal mode bands (footsteps / anti-masking / voice
        in Gaming, de-harsh / air / de-boom in Music) occupy bands 4..7. */
    static constexpr int kFirstModeBand = 4, kNumModeBands = 4;
    /** Centre / corner frequency of mode band `band` (4..7) in `mode`, for
        GUI markers; 0 for any other band. */
    static float modeBandFrequency (param::ModeValue mode, int band) noexcept;

    // ---- Neural slot (docs/09 §1.1) --------------------------------------
    /** Non-RT, on the thread that prepares the chain (never concurrently with
        prepare()). Installs a model; it replaces any previous one at the next
        prepare(), which also decides eligibility. A null runner is the same as
        clearNeuralModel(). */
    void setNeuralModel (std::unique_ptr<ModelRunner> runner, const NeuralSlotConfig& neuralConfig = {});
    /** Non-RT, as setNeuralModel(). Removes the model at the next prepare(). */
    void clearNeuralModel();

    /** State as of the last prepare(), plus whether a change is pending. Any thread. */
    NeuralSlotStatus getNeuralStatus() const noexcept FLUB_NONBLOCKING;
    /** Published by the audio thread once per block (relaxed atomics). Any thread. */
    NeuralSlotCounters getNeuralCounters() const noexcept FLUB_NONBLOCKING;

    /** Takes the active model out of the signal path (true) or back in, through
        the slot's click-free, latency-compensated bypass fade: the chain
        latency does not change. Any thread (one atomic); ignored while the
        slot is not in the chain. */
    void setNeuralBypass (bool bypassed) noexcept FLUB_NONBLOCKING { neuralBypass.store (bypassed, std::memory_order_relaxed); }
    bool isNeuralBypassed() const noexcept { return neuralBypass.load (std::memory_order_relaxed); }

    /** The active model's processor, nullptr while the slot is not in the
        chain. Valid until the next prepare(); for tests and diagnostics on
        the thread that prepares the chain (e.g. getPendingFrames()). */
    const AsyncModelProcessor* getNeuralProcessor() const noexcept { return neuralInChain ? neural.get() : nullptr; }

    // ---- Automatic preamp (docs/11 E11; see the header comment) ----------
    /** The chain's static response as far as it can raise the level: the
        exact digital responses of its level-independent boosting stages and
        a broadband gain. Trivially copyable, no allocation. */
    struct StaticBoostModel
    {
        static constexpr int kMaxSections = 64; // EQ 10 x 4, dynamic EQ 4, bass 3, clarity 2, warmth tilt 2, contour 4, Studio Monitors 4
        std::array<SvfCoeffs, kMaxSections> sections {};
        int numSections = 0;
        double gainDb = 0.0; // EQ output, saturation make-up, the compressor's net gain, the surround fold's trim, the contour's and Warmth's trims
        double sampleRate = 48000.0;
        // The Bs2b / Meier crossfeed's sum on a centred source (docs/11 E11):
        // 1 - nearCut LP + far z^-D LP, LP the head shadow (tan (pi fc / fs)
        // in xfeedTan), D in seconds; far 0 = none.
        double xfeedNearCut = 0.0, xfeedFar = 0.0, xfeedTan = 1.0, xfeedDelaySeconds = 0.0;
        // Studio Monitors (docs/13 S13): the two speakers' sum on a centred
        // source; its centre correction is in the sections, its make-up in
        // gainDb. The room is left out (it adds power, not level at a peak).
        bool monitors = false;
        // The bass harmonics (docs/11 E11): power added after the first
        // harmSplit sections and harmGainDb of broadband gain (the later
        // stages act on both), harmPower (re the programme) x a fall above
        // the cutoff x the harmonics' band filters (harmBand); 0 = none.
        int harmSplit = 0;
        double harmGainDb = 0.0, harmPower = 0.0, harmCutoffHz = 100.0;
        std::array<SvfCoeffs, 3> harmBand {};

        /** Magnitude in dB at freqHz. RT-safe. */
        double responseDb (double freqHz) const noexcept FLUB_NONBLOCKING;
    };

    /** The programme the model's level-dependent terms assume (docs/11 E11):
        pink noise at programmeDb (RMS per channel, dBFS) at the chain's
        input, centred; what the chain puts ahead of every module (the
        loudness contour's sections, its and the Warmth tilt's trims); and
        the dynamic EQ's mode bands as the mode policy set them. */
    static constexpr double kNominalProgrammeDb = -18.0; // AutoLevel's default target
    /** The automatic preamp's model takes the boosts that withdraw on loud
        programme (presence, the dynamic EQ, the bass protection) at a
        programme this quiet (dBFS, as programmeDb): their full size, over
        every noise-floor taper (see the header comment). */
    static constexpr double kPreampQuietProgrammeDb = -50.0;
    struct BoostModelContext
    {
        double programmeDb = kNominalProgrammeDb;
        // The automatic preamp ahead of the modules (dB <= 0): the terms that
        // withdraw a boost on loud programme (presence, the dynamic EQ, the
        // bass protection) see the programme this much lower; the
        // compressor's net gain is taken at programmeDb (see the header
        // comment).
        double preampDb = 0.0;
        const SvfCoeffs* preSections = nullptr;
        int numPreSections = 0;
        double preGainDb = 0.0;
        const DynEqBandParams* modeBands = nullptr;
        int numModeBands = 0;
        // The onset-only boosts (docs/11 E20: Gaming Impact's LF burst and
        // its harmonics) count: the automatic preamp's model, which makes
        // room for the onsets; a steady programme never gets them.
        bool onsets = false;
        double impactScale = 1.0; // the Smart macros' bass multiplier on the burst (docs/11 E34)
    };

    /** Builds the model from effective values (param::kNumParams entries; a
        module counts when its enable value is on). surroundFold: a 5.1 / 7.1
        strip folds through the virtualiser or the BS.775 downmix (-3 dB).
        Presence and the compressor are taken at the context's programme
        level (see the header comment). RT-safe. */
    static void buildStaticBoostModel (const float* effective, double sampleRate, bool surroundFold,
                                       StaticBoostModel& model, const BoostModelContext& context) noexcept FLUB_NONBLOCKING;
    /** At kNominalProgrammeDb, nothing ahead of the modules. RT-safe. */
    static void buildStaticBoostModel (const float* effective, double sampleRate, bool surroundFold,
                                       StaticBoostModel& model) noexcept FLUB_NONBLOCKING;
    /** The model the chain's prediction is made of, at programmeDb instead of
        the measured level: the effective values (with the governor's
        scales), the mode bands, the contour and the Warmth trim as of the
        last block (docs/11 E11; tests and tools). Not while another thread
        runs process(). */
    void buildHeadroomModel (StaticBoostModel& model, double programmeDb) const noexcept;
    /** Maximum of the model's response over 20 Hz .. min (20 kHz, 0.49 fs). RT-safe. */
    static headroom::Prediction predictStaticBoost (const StaticBoostModel& model,
                                                    headroom::Weighting weighting) noexcept FLUB_NONBLOCKING;

    /** The latest programme-weighted prediction behind the automatic preamp
        (dB, and where), and the preamp it asks for (dB <= 0; 0 while
        auto.preamp is off). Published by the audio thread; any thread. */
    float getPredictedBoostDb() const noexcept { return predictedBoostDb.load (std::memory_order_relaxed); }
    float getPredictedBoostHz() const noexcept { return predictedBoostHz.load (std::memory_order_relaxed); }
    float getAutoPreampDb() const noexcept { return autoPreampDb.load (std::memory_order_relaxed); }
    /** The programme level the prediction last assumed (RMS per channel of a
        pink-equivalent programme, dBFS; kNominalProgrammeDb until the input
        has been measured for kProgrammeWarmSeconds). Any thread. */
    float getModelProgrammeDb() const noexcept { return modelProgrammeDb.load (std::memory_order_relaxed); }

    // ---- Governor measurements at protection strength Normal / Strict
    // (docs/11 E06 Phase 3; Protection.h). Published once per block;
    // any thread. -160 dB / PlrMeter::kNoReading while Off or not yet measured.
    /** The drive span's (saturator to maximizer) audible residual (WeightedResidual::getWeightedDb). */
    float getDriveResidualDb() const noexcept { return driveResidualDb.load (std::memory_order_relaxed); }
    /** The drive span's flat residual (WeightedResidual::getPlainResidualDb). */
    float getDriveResidualFlatDb() const noexcept { return driveResidualFlatDb.load (std::memory_order_relaxed); }
    /** The bass harmonics' share of the bass engine's audible residual (the harmonics loop's reading). */
    float getHarmonicsResidualDb() const noexcept { return harmonicsResidualDb.load (std::memory_order_relaxed); }
    /** The output's peak-to-loudness ratio over ~3 s (PlrMeter). */
    float getOutputPlrDb() const noexcept { return outputPlrDb.load (std::memory_order_relaxed); }
    /** The governor's extra scale on the bass harmonics (1 at Off). */
    float getGovernorHarmonicsScale() const noexcept { return governorHarmonicsScale.load (std::memory_order_relaxed); }
    /** The governor's scale on the macros' tonal lifts (docs/11 E07; 1 at Off). */
    float getGovernorTonalScale() const noexcept { return governorTonalScale.load (std::memory_order_relaxed); }
    /** The chain's net tonal lift of TonalBalanceMeter band `band`
        (Presence, Harsh, Air) over its 200 Hz - 1 kHz lift, dB: the
        brightness the chain adds (docs/11 E07). TonalBalanceMeter::kNoReading
        while Off or not yet measured. */
    float getTonalLiftDb (int band) const noexcept
    {
        return band > TonalBalanceMeter::Mids && band < TonalBalanceMeter::kNumBands
                   ? tonalLiftDb[static_cast<size_t> (band)].load (std::memory_order_relaxed)
                   : TonalBalanceMeter::kNoReading;
    }

    /** The Smoothness stage's deepest cut in the last block (dB <= 0; 0
        while smooth.amount is 0 and the slot is bypassed). Any thread. */
    float getSmoothnessCutDb() const noexcept { return smoothnessCutDb.load (std::memory_order_relaxed); }

    /** The Startle Guard's deepest gain in the last block (dB <= 0; 0 while
        guard.range is Off and released). Any thread. */
    float getStartleGuardGainDb() const noexcept { return startleGuard.getBlockGainDb(); }
    /** The guard itself (its bands' gains and references), for tests and
        diagnostics on the audio thread or after a render. */
    const StartleGuard& getStartleGuard() const noexcept { return startleGuard; }

    /** Tests only (docs/11 E53): false builds the bypass reference's limiter
        without its smooth take-over (LimiterEnvelope::smoothTakeover) from
        the next prepare() on, so a test can measure that fix's before -> after
        on the chain itself. Default true; the app never calls it. */
    void setBypassReferenceSmoothTakeoverForTests (bool on) noexcept { drySmoothTakeover = on; }

    MeterBus& meters() noexcept { return meterBus; }
    AnalyzerTaps& taps() noexcept { return analyzerTaps; }

    /** Last effective value of a parameter - after the macros and the chain's
        mode / format overrides (Gaming crossfeed, binaural lock, air below
        42 kHz, the Gaming compressor ratio), i.e. what is applied - for GUI
        "ghost" markers. The audio thread publishes all of them once per block
        (relaxed atomics), so this may be called from any thread. */
    float effectiveValue (int paramId) const noexcept
    {
        return paramId >= 0 && paramId < param::kNumParams ? publishedEffective[static_cast<size_t> (paramId)].load (std::memory_order_relaxed) : 0.0f;
    }

private:
    void applyParameters() noexcept;
    void publishEffective() noexcept;
    void publishMeters (const AudioBlock& out, int numSamples) noexcept;
    /** process() after the input sanitiser, for one segment of the block
        that ends at or before the governor's next tick. */
    void processSegment (const AudioBlock& io, bool contaminated) noexcept FLUB_NONBLOCKING;
    /** Folds one segment's module readings into blockReadings. */
    void accumulateReadings() noexcept;
    /** Governor taps at Normal / Strict (docs/11 E06 Phase 3), before slot
        `slot` processes: the tonal meter's reference (SDynEq, docs/11 E07),
        the bass span's input (SBass) and output (SClarity), the drive span's
        input (SSat), the maximizer's input peak (SMax); with kNumSlots, the
        drive span's and the tonal meter's output after the last slot. */
    void protectionTap (const AudioBlock& st, int slot, bool contaminated) noexcept FLUB_NONBLOCKING;
    /** The measured loop's readings for the governor's next tick
        (closesTick: this segment closes one, the feed-forward is predicted). */
    SafetyGovernor::Readings governorReadings (float limiterGrDb, float distortionDb, bool closesTick) noexcept FLUB_NONBLOCKING;
    /** reset() without the control loops (governor, AutoLevel, AutoDrive,
        ComparisonMatcher): the signal path, its meters and the distortion monitor. */
    void resetSignalState() noexcept;
    void foldToStereo (const AudioBlock& in) noexcept;
    /** Re-predicts the static boost when an input changed (at most once per
        kHeadroomUpdateMs; the first time after prepare() at once, with the
        preamp starting at its value) and sets the preamp's target. */
    void updateHeadroom (const float* e, bool surroundFold) noexcept FLUB_NONBLOCKING;
    void prepareNeuralSlot (const ProcessSpec& stereo);
    bool inChain (int slot) const noexcept { return (slot != SGate || gateInChain) && (slot != SNeural || neuralInChain); }

    param::ParameterStore& store;
    ChainConfig config;
    int profileAtPrepare = -1, requestedProfileAtPrepare = -1;
    int totalLatency = 0;

    std::vector<float> base, effective; // kNumParams each (allocated in ctor); audio thread only
    std::vector<float> governedBase;    // base with the governed base drives (protection Normal / Strict)
    std::vector<float> baseAtPrepare;   // structural values the chain was prepared with
    std::atomic<uint32_t> auditionMask { 0 }; // bit per module, see auditionBit()
    std::unique_ptr<std::atomic<float>[]> publishedEffective; // copy of effective for other threads

    // Modules (owned) and their bypass slots, in processing order.
    SpectralNoiseGate gate;
    ParametricEq paramEq;
    DynamicEq dynEq;
    BassEngine bass;
    ClarityEnhancer clarity;
    Saturator saturator;
    SmoothnessGuard smoothness;
    StereoSpatializer spatial;
    Compressor compressor;
    LoudnessMaximizer maximizer;
    HeadphoneVirtualizer virtualizer;

    // The neural processor is owned through a pointer (it is built around the
    // runner a host installs); its slot is part of the fixed array like every
    // other module, so it shares the bypass / latency / reset handling.
    std::unique_ptr<AsyncModelProcessor> neural;        // installed model (in the chain or not)
    std::unique_ptr<AsyncModelProcessor> pendingNeural; // setNeuralModel() until the next prepare()
    ModelContext neuralContext = ModelContext::Realtime, pendingContext = ModelContext::Realtime;

    enum SlotIndex { SGate, SNeural, SEq, SDynEq, SBass, SClarity, SSat, SSmooth, SSpatial, SComp, SMax, kNumSlots };
    std::array<ModuleSlot, kNumSlots> slots;
    bool gateInChain = false, neuralInChain = false;
    std::atomic<bool> neuralChangePending { false }, neuralBypass { false };
    std::atomic<int> neuralState { static_cast<int> (NeuralSlotState::Empty) }, neuralModelLatency { 0 };
    std::atomic<uint64_t> neuralMisses { 0 }, neuralFailures { 0 }, neuralFrames { 0 };

    // Gain staging / protection
    LinearSmoothedValue inputGain, outputGain, bypassMix, dryMatchGain;

    // Automatic preamp (docs/11 E11): the prediction's inputs as of the last
    // prediction (headroomKey), a copy of the effective values it is made
    // from (with the ungoverned bass boost), the model.
    static constexpr int kHeadroomKeySize = 186 + LoudnessContour::kNumSections + 3; // + the contour's sections and trim (E32), the Warmth trim (E14), the programme level
    static constexpr float kHeadroomUpdateMs = 10.0f;
    std::array<float, kHeadroomKeySize> headroomKey {};
    bool headroomKeyValid = false;
    int headroomHoldoff = 0; // samples until the next prediction may run
    std::vector<float> headroomInput, ungoverned; // kNumParams each (allocated in ctor)
    StaticBoostModel headroomModel, preampModel;
    float modeTame = 0.0f, modeTameThresholdDb = 0.0f; // the Tame band's depth and threshold as last applied (the mode bands' model)
    LinearSmoothedValue preampGain;
    std::atomic<float> predictedBoostDb { 0.0f }, predictedBoostHz { 1000.0f }, autoPreampDb { 0.0f };
    // Hot programme (auto.preampHot): the static preamp and what it leaves
    // in, the held input peak, and the extra preamp (dB <= 0).
    static constexpr float kHotHoldSeconds = 2.0f, kHotReleaseDbPerSecond = 1.0f;
    float staticPreampDb = 0.0f, staticGainDb = 0.0f;
    float hotPeakDb = kMinusInfDb, hotPreampDb = 0.0f;
    int hotHoldLeft = 0;
    void updateHotPreamp (const AudioBlock& st, bool contaminated) noexcept FLUB_NONBLOCKING;
    AutoLevel autoLevel;
    StartleGuard startleGuard;
    // The loudness contour (docs/11 E32) and the host's listening level.
    LoudnessContour contour;
    // The Warmth tilt (docs/11 E14), ahead of the parametric EQ slot, and its
    // level compensation at the target amount as the automatic preamp's
    // model last counted it (moved in 0.25 dB steps, audio thread).
    ToneTilt warmthTilt;
    float warmthTrimModelDb = 0.0f;
    // The programme level the model assumes (docs/11 E11): the loud parts'
    // level - the input's 3 s loudness (inLoudness) as a pink-equivalent RMS,
    // measured once kProgrammeWarmSeconds of input have passed since a
    // reset, held at its maximum (a louder reading at once; after
    // kProgrammeHoldSeconds it releases at kProgrammeReleaseDbPerSecond
    // towards the reading), gated below kProgrammeGateLufs - and the
    // prediction follows it in kProgrammeStepDb steps. Headroom matters in
    // the loud passages, and a level that followed the programme's
    // dynamics would turn the preamp into a slow expander.
    static constexpr float kProgrammeWarmSeconds = 3.0f, kProgrammeStepDb = 0.5f, kProgrammeGateLufs = -60.0f;
    static constexpr float kProgrammeHoldSeconds = 30.0f, kProgrammeReleaseDbPerSecond = 0.1f;
    static constexpr float kInLoudnessMs = 3000.0f, kProgrammeSettledSeconds = 30.0f; // inLoudness's time constant; its start-up counted this long
    float programmeDb = static_cast<float> (kNominalProgrammeDb), programmeHeldDb = kMinusInfDb;
    int programmeWarmLeft = 0, programmeHoldLeft = 0, programmeElapsed = 0;
    void trackProgrammeLevel (int numSamples, bool contaminated) noexcept FLUB_NONBLOCKING;
    std::atomic<float> modelProgrammeDb { static_cast<float> (kNominalProgrammeDb) };
    // The personal per-ear stage (docs/11 E33) and, at BeforeCompressor, the
    // output with it undone for the chain's own measures (personalView).
    PersonalEarStage personal;
    PersonalPlacement personalPlacement = PersonalPlacement::BeforeCompressor;
    AudioBuffer personalView;
    std::atomic<float> listeningLevelDb { 0.0f };
    // The on-board enhancement cap (docs/11 E16): requested (any thread) and
    // as applied, 0..1 (audio thread); snapped to the request on the first
    // block after prepare().
    std::atomic<bool> onboardCapRequest { false };
    float onboardCap = 0.0f;
    bool onboardCapSnap = true;
    // Studio Monitors (docs/13 S13): the host's word that the output is
    // headphones; whether the stage was heard in the last segment (audio
    // thread): the governor's measures then read around it, because a room's
    // tail is neither distortion nor brightness the drive adds. The drive
    // span starts behind it (monitorSpanDelay) and the saturator's own
    // THD+N stands in for the part ahead; the tonal meter reads ahead of it.
    std::atomic<bool> headphonesConfirmed { false };
    StudioMonitorsState monitorsState = StudioMonitorsState::Off;
    bool monitorsHeard = false;
    DelayLine monitorSpanDelay;
    void restartSpans() noexcept FLUB_NONBLOCKING;
    // The safe speaker profile's bass cap (docs/11 E51), dB; kNoBassCap = none.
    std::atomic<float> safeSpeakerBassCapDb { kNoBassCap };
    void applySafeSpeakerBassCap (float* e) const noexcept FLUB_NONBLOCKING;
    bool contourLfArmed = false; // the contour arms the maximizer's LF-first limiter (audio thread)
    // Boost's transient coupling (docs/11 E05 step 6, audio thread): the
    // limiter's programme GR, the GR of its transients over it (dB >= 0),
    // and the attack the coupling adds to the Clarity shaper.
    float programGrDb = 0.0f, transientGrDb = 0.0f, attackCoupleDb = 0.0f;
    float attackBeforeCoupleDb = 0.0f; // clarity.attack as applied without it
    void updateAttackCoupling (float limiterGrDb, bool active) noexcept FLUB_NONBLOCKING;
    // Smart macros (docs/11 E34, audio thread): the tap, whether it runs,
    // the multipliers as applied and whether apply() gets them (the request
    // or multipliers still gliding back to 1), and their copies for other threads.
    ContentAnalysis contentAnalysis;
    AnalysisSnapshot analysisSnapshot;
    std::atomic<bool> smartRequest { false }, analysisTapRequest { false };
    bool analysisRunning = false, smartApplied = false;
    /** The Smart macros' bass multiplier on Impact's burst (docs/11 E20, E34); 1 while Smart is not applied. */
    float impactSmartScale() const noexcept { return smartApplied ? smartMod.bass : 1.0f; }
    uint32_t analysisFramesPublished = 0;
    MacroModulation smartMod;
    std::array<std::atomic<float>, 4> publishedModulation { 1.0f, 1.0f, 1.0f, 1.0f };
    void updateSmartModulation (bool smartOn) noexcept FLUB_NONBLOCKING;
    void publishSmartModulation() noexcept FLUB_NONBLOCKING;
    AutoDrive autoDrive;
    SafetyGovernor governor;
    DistortionMonitor distortion;
    ComparisonMatcher loudnessMatch;
    std::atomic<int> protectionStrength { static_cast<int> (ProtectionStrength::Off) };
    ProtectionStrength appliedStrength = ProtectionStrength::Off; // as of the current segment (audio thread)
    /** The governor's learned state, published once per host block for a
        chain that takes over (adoptGovernorState): a seqlock of relaxed
        words (written on the audio thread, read on any). */
    struct GovernorMemoryBox
    {
        static_assert (std::is_trivially_copyable_v<SafetyGovernor::Memory>);
        static constexpr size_t kWords = (sizeof (SafetyGovernor::Memory) + sizeof (uint32_t) - 1) / sizeof (uint32_t);
        std::atomic<uint32_t> sequence { 0 };
        std::array<std::atomic<uint32_t>, kWords> words {};
        void publish (const SafetyGovernor::Memory& m) noexcept FLUB_NONBLOCKING;
        /** False if nothing was published or a write kept overlapping. */
        bool read (SafetyGovernor::Memory& m) const noexcept;
    };
    GovernorMemoryBox governorMemory;
    int governorLayout = 0; // input channels at the last prepare(): a re-prepare with the same keeps the learned state (docs/11 E06)
    // Measured loop (Normal / Strict, docs/11 E06 Phase 3): two spans, mid
    // channel, each input delayed by its span's latency: the bass engine
    // (its harmonics), and the saturator to the maximizer's output (the
    // drive); the pre-maximizer peaks; the input's and the output's PLR.
    WeightedResidual bassSpan, driveSpan;
    DelayLine bassSpanDelay, driveSpanDelay;
    // The spans' references pass the linear filters of their stages in the
    // share each is heard (docs/13 S10: a linear phase is not distortion):
    // the drive span the maximizer's band-stage all-pass, the bass span the
    // bass engine's subsonic high-pass and mono bass (BassEngine::setLinearReference).
    ThreeBandSplitter driveSpanAllPass;
    std::vector<float> bassSpanInput, driveSpanInput, spanOutput; // maxBlockSize each
    DriveFeedForward feedForward;
    PlrMeter plrMeter, inputPlrMeter;
    std::vector<float> quarterBase, quarterScale; // kNumParams each (ctor): the drive per unit of scale (applyParameters)
    float preMaxPeak = 0.0f, driveAtFullScale = 0.0f, lastHarmonicsResidualDb = kMinusInfDb, lastDriveLoopResidualDb = kMinusInfDb;
    std::array<double, 2> preMaxEnergy {}; // the tick's sum of squares per channel, and its length
    int preMaxSamples = 0;
    double bassShareSmoothedPow = 0.0; // the bass harmonics' share, per-tick one-pole (kBassShareSmoothing)
    static constexpr double kBassShareSmoothing = 0.967216; // exp (-10 ms / 300 ms)
    bool spanRunning = false;
    std::atomic<float> driveResidualDb { kMinusInfDb }, driveResidualFlatDb { kMinusInfDb }, harmonicsResidualDb { kMinusInfDb },
        outputPlrDb { PlrMeter::kNoReading },
        governorHarmonicsScale { 1.0f }, governorTonalScale { 1.0f };
    // The tonal-balance rule's meter (docs/11 E07): the dynamic EQ's input against the output.
    TonalBalanceMeter tonalMeter;
    std::array<std::atomic<float>, TonalBalanceMeter::kNumBands> tonalLiftDb {};
    // The Smoothness stage's reference: the dynamic EQ's input, copied
    // while the stage runs (it delays it by the slots in between).
    AudioBuffer smoothReference;
    std::atomic<float> smoothnessCutDb { 0.0f };
    uint64_t corruptSamples = 0, droppedBlocks = 0; // input sanitiser, since prepare()
    // The host block's module-meter extremes over its segments (process()).
    struct BlockReadings
    {
        float compGrDb = 0.0f, compUpDb = 0.0f, maxGrDb = 0.0f, glueGrDb = 0.0f, smoothCutDb = 0.0f;
        double clipRemoved = 0.0, clipInput = 0.0; // the clipper's energies (LoudnessMaximizer)
    };
    BlockReadings blockReadings;

    // Surround fold (5.1 / 7.1 input): the virtualiser's binaural render B,
    // the unity BS.775 matrix D (Bs775Fold, LFE included) and the detector.
    //   surround S = k D + virtMix (B - k D)   (virtMix: 20 ms, virt.on)
    //   output     = g (S + passMix (D - S))    (passMix: 400 ms, stereo fold)
    // g = 1 except during the passMix ramp p, where it holds the mix's RMS
    // on (1 - p) RMS_S + p RMS_D (block statistics pass*, see foldToStereo).
    // Paths whose weight is zero for a whole block are not run; one that
    // starts again is reset first (virtRan / foldRan).
    // foldHeadroom (docs/11 E28a) holds k D at or below 0 dBFS, as the
    // virtualiser holds B; it runs while k D is computed (reset when it
    // starts again, foldHeadroomRan). The deepest headroom gain of either
    // fold since the last publishMeters() is headroomBlockMinDb.
    Bs775Fold fold;
    FoldHeadroom foldHeadroom;
    ActiveChannelDetector inputDetector;
    LinearSmoothedValue virtMix, passMix;
    AudioBuffer foldScratch;
    double passSs = 0.0, passDd = 0.0, passSd = 0.0; // mean S^2, D^2, S D (both channels)
    float headroomBlockMinDb = 0.0f;
    bool virtRan = false, foldRan = false, foldHeadroomRan = false, passStatsValid = false;
    std::atomic<bool> redetectRequest { false };

    // Global bypass dry path (post input stage, stereo): delayed by
    // totalLatency - dryLimiter latency, then (while bypass is engaged)
    // loudness-matched and true-peak limited at the ceiling by dryLimiter
    // (with the LF-safe envelope, docs/11 E10, and the smooth take-over,
    // docs/11 E53), so it lines up with the processed path and never
    // overshoots.
    AudioBuffer dryBuffer;
    DelayLine dryDelay;
    TruePeakLimiter dryLimiter;
    bool drySmoothTakeover = true; // setBypassReferenceSmoothTakeoverForTests()
    bool dryLimiterRunning = false;
    int dryWarmup = 0; // samples the crossfade waits after a cold start of dryLimiter (its latency)

    // Delta listen (docs/13 S08, setDeltaListen): the delta of the host
    // block (each segment writes its part at deltaOffset), the alignment
    // delay that lines its source up with the output (the original's
    // dryLimiter share of the chain latency, or the latency after a module),
    // started from silence with the source, so the crossfade waits its
    // length (deltaWarmup); the source in effect (deltaApplied, as
    // deltaRequest) and the readout's followers.
    struct DeltaDelay
    {
        std::array<std::vector<float>, 2> line;
        int size = 1, delay = 0, writePos = 0;
        void prepare (int maxDelay);
        void start (int delaySamples) noexcept FLUB_NONBLOCKING;
        void process (const AudioBlock& block) noexcept FLUB_NONBLOCKING;
    };
    std::atomic<int> deltaRequest { kDeltaOff };
    int deltaApplied = kDeltaOff, deltaWarmup = 0, deltaOffset = 0;
    std::array<int, kNumSlots> deltaModuleDelay {}; // per slot: the latency after it
    int deltaChainDelay = 0;
    AudioBuffer deltaBuffer;
    DeltaDelay deltaDelay;
    LinearSmoothedValue deltaMix;
    std::array<MeanSquareFollower, 2> deltaRms;
    float deltaPeak = 0.0f, deltaPeakFall = 1.0f;
    std::atomic<float> deltaMixPublished { 0.0f }, deltaRmsDb { kMinusInfDb }, deltaPeakDb { kMinusInfDb };
    /** The slot a module's enable parameter switches (delta listen), -1 if none. */
    static int deltaSlotOf (int enableParamId) noexcept;
    /** At a host block's start: the request -> deltaApplied, the crossfade's target. */
    void updateDeltaListen() noexcept FLUB_NONBLOCKING;
    /** processSegment's part: the source's delta for this segment. */
    AudioBlock deltaSegment (int numSamples) noexcept;
    /** At a host block's end, after the meters: the crossfade and the readout. */
    void mixDeltaListen (const AudioBlock& out) noexcept FLUB_NONBLOCKING;

    // Metering
    LevelMeter inLevel, outLevel;
    TruePeakMeter outTruePeak;
    LoudnessMeter outLoudness;
    LoudnessFollower inLoudness;
    // The maximizer's bed-lift budget (docs/11 E19 step 3): the lift ahead
    // of it, as the background of its input's level over the chain input's.
    LoudnessFollower bedInShort, preMaxShort, bedEventLoudness;
    BackgroundTracker bedInBackground, preMaxBackground;
    int bedStepLength = 480, bedStepCount = 0; // background tracker steps (10 ms)
    int bedLiftHold = 0;                       // samples the measures hold for after an event or loud programme
    MeterBus meterBus;
    AnalyzerTaps analyzerTaps;
    std::vector<float> tapScratch;
    std::vector<StereoTapFrame> stereoTapScratch;
};
} // namespace flub
