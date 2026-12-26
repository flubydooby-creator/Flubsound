// Flubsound Pro - audio thread -> GUI telemetry.
//
// Scalars: relaxed atomics written once per block by the audio thread and
// polled by the GUI at display rate (~60 Hz). No locks, no allocation.
// Streams : SPSC rings (pre / post processing, mid = (L+R)/2 samples, and the
// post mid / side pairs) that feed the spectrum analyser, waveform and
// visualiser views. If the GUI is slow or hidden the rings simply fill and
// further pushes are dropped (never blocks audio).
#pragma once

#include "flub/common/SpscRing.h"

#include <array>
#include <atomic>
#include <cstdint>

namespace flub
{
struct MeterBus
{
    static constexpr int kMaxMeterChannels = 2;
    static constexpr int kMaxDynBands = 8;

    // Levels (dBFS)
    std::array<std::atomic<float>, kMaxMeterChannels> inPeakDb {}, inRmsDb {}, outPeakDb {}, outRmsDb {};
    std::atomic<float> outTruePeakDb { -160.0f };    // max over last block
    std::atomic<float> outTruePeakMaxDb { -160.0f }; // hold since reset

    // Loudness (LUFS / LU)
    std::atomic<float> inShortTermLufs { -160.0f };
    std::atomic<float> momentaryLufs { -160.0f }, shortTermLufs { -160.0f }, integratedLufs { -160.0f }, loudnessRangeLu { 0.0f };
    // Seconds since the integrated / LRA measurement started (docs/13 S15:
    // LRA is provisional for the first 60 s; LoudnessMeter::getMeasuredSeconds).
    std::atomic<float> loudnessSeconds { 0.0f };

    // Stereo
    std::atomic<float> correlation { 1.0f }, effectiveWidth { 1.0f };

    // Dynamics / protection (dB; reductions <= 0)
    std::atomic<float> compGainReductionDb { 0.0f }, compUpwardGainDb { 0.0f };
    std::atomic<float> maxGainReductionDb { 0.0f }, glueGainReductionDb { 0.0f }, clipEnergyRatioDb { -160.0f };
    std::atomic<float> distortionDb { -160.0f }; // measured THD+N of saturator + clipper (dB re output, 300 ms smoothing)
    // The share of the harmonics the bass harmonics and the air exciter add on
    // purpose (dB re their output, 300 ms smoothing; not budgeted, docs/03 §14.5).
    std::atomic<float> harmonicsDb { -160.0f };
    std::atomic<float> bassProtectionDb { 0.0f };
    std::array<std::atomic<float>, kMaxDynBands> dynEqGainDb {};
    std::atomic<float> governorScale { 1.0f };  // 1 = Boost Intensity fully applied
    // SafetyGovernor (docs/11 E06): its SafetyGovernor::State, the
    // SafetyGovernor::kReason* bits of the budgets that made it back off (0
    // while the scale is 1), and the ~3 s averages compared with the budgets.
    std::atomic<int> governorState { 0 };
    std::atomic<uint32_t> governorReason { 0 };
    std::atomic<float> governorGrDb { 0.0f }, governorDistortionDb { -160.0f };
    // The measured loop at protection strength Normal / Strict (docs/11 E06
    // Phase 3 / batch 2; the reason bits above then also carry
    // kReasonDynamics / kReasonHarmonics / kReasonTonal). governorStrength:
    // the ProtectionStrength the chain ran at. The harmonics and tonal scales
    // are 1 at Off. The audible residuals (WeightedResidual, dB re the
    // output) are what the drive loop compares (the drive span with the
    // bass engine's non-harmonic share) and what the harmonics loop compares,
    // and the bass engine's whole span; the output PLR over ~3 s; the
    // budgets they are held to in the current mode (SafetyGovernor::
    // budgetsFor). -160 dB / governorNoReading while Off or not yet measured.
    static constexpr float governorNoReading = 1000.0f; // PlrMeter::kNoReading
    std::atomic<int> governorStrength { 0 };
    std::atomic<float> governorHarmonicsScale { 1.0f }, governorTonalScale { 1.0f };
    std::atomic<float> governorDriveResidualDb { -160.0f }, governorHarmonicsResidualDb { -160.0f }, governorBassResidualDb { -160.0f };
    std::atomic<float> governorPlrDb { governorNoReading };
    std::atomic<float> governorResidualBudgetDb { -35.0f }, governorGrBudgetDb { -6.0f }, governorPlrBudgetDb { 8.0f };
    // Brightness (docs/11 E07, TonalBalanceMeter): the chain's net lift of
    // presence 2-5 kHz, harsh 5-10 kHz and air 10-16 kHz over its
    // 200 Hz - 1 kHz lift (dB), measured at Normal / Strict; -160 dB
    // otherwise. The budgets are SafetyGovernor::Budgets' presence / harsh / air.
    std::array<std::atomic<float>, 3> tonalLiftDb { { { -160.0f }, { -160.0f }, { -160.0f } } };
    std::array<std::atomic<float>, 3> tonalBudgetDb { { { 3.0f }, { 3.0f }, { 4.0f } } };
    // The Smoothness stage (docs/11 E07, SmoothnessGuard): its deepest cut
    // of the 5 - 10 kHz band over the last block (dB <= 0; 0 while it idles).
    std::atomic<float> smoothnessCutDb { 0.0f };
    std::atomic<float> autoLevelGainDb { 0.0f };
    std::atomic<float> autoDriveDb { 0.0f };

    // Input channels (5.1 / 7.1 strips, docs/11 E27): bit c = channel c
    // carries content (ActiveChannelDetector); the fold in use (0 surround,
    // 1 stereo passthrough), whether surround content was confirmed, and the
    // seconds of stereo-only sound since the detection started (docs/13 S09:
    // silence does not count; 0 once surround is confirmed).
    std::atomic<uint32_t> activeChannelMask { 0 };
    std::atomic<int> inputFold { 0 };
    std::atomic<bool> surroundConfirmed { false };
    std::atomic<double> stereoOnlySeconds { 0.0 };

    // Engine
    std::atomic<float> latencyMs { 0.0f };
    std::atomic<uint64_t> safetyClipCount { 0 };
    // Input sanitiser (docs/11 E10), since prepare(): finite samples beyond
    // +24 dBFS muted, and blocks dropped for a NaN / Inf.
    std::atomic<uint64_t> corruptSampleCount { 0 }, droppedBlockCount { 0 };

    /** GUI -> audio: request integrated loudness / TP-hold reset. */
    std::atomic<bool> resetLoudnessRequest { false };

    // The on-board enhancement cap (docs/11 E16, ProcessingChain::
    // setOnboardEnhancementCap): true while it caps Footsteps / Detail and
    // holds the virtualiser off, including its glide in and out.
    std::atomic<bool> onboardCapActive { false };
    // Studio Monitors (docs/13 S13): a StudioMonitorsState.
    std::atomic<int> studioMonitorsState { 0 };

    // Surround folds (docs/11 E28a): the virtualiser's level-match make-up
    // (dB, 0 while it does not run) and the deepest fold-headroom gain of
    // the block (dB <= 0: the virtualiser's or the BS.775 fold's, whichever
    // ran; 0 on a stereo strip or below 0 dBFS).
    std::atomic<float> virtMakeupDb { 0.0f }, foldHeadroomDb { 0.0f };
};

/** What the chain does with spatial.monitors (docs/13 S13): off, playing, or
    asked for but held off, and why. */
enum class StudioMonitorsState : int
{
    Off = 0,          // the switch, or the Stereo & Space module, is off
    Playing,
    NotHeadphones,    // the host has not confirmed the output as headphones
    HeldByVirtualiser, // the headphone virtualiser (or the game's own HRTF) is already placing speakers
    NotInGaming       // Gaming mode: the room would blur the cues, as crossfeed does
};

/** One sample of the post tap's stereo stream: mid (L + R) / 2 and side (L - R) / 2. */
struct StereoTapFrame
{
    float mid = 0.0f, side = 0.0f;
};

struct AnalyzerTaps
{
    static constexpr size_t kCapacity = 1 << 15; // ~0.68 s at 48 kHz

    SpscRing<float> pre { kCapacity };
    SpscRing<float> post { kCapacity };
    // The post tap as mid / side pairs, written right after `post` (same
    // block, same length): the analyser's stereo views (stereo width,
    // goniometer, stereo field, correlation). One ring of pairs, so mid and
    // side can never slip against each other (a drop or a trim takes both).
    SpscRing<StereoTapFrame> postStereo { kCapacity };
};

// Listening level (docs/11 E32 (c)): HearingGuard's readings for the mix
// output as a whole (MixEngine::getHearingGuard().meters(), not a strip's
// bus). Estimates, the louder ear's, in dB(A) SPL; kUnknown while the
// sensitivity is unknown. Doses are fractions of the weekly allowance (80
// dB(A) for 40 h). Written once per block by the audio thread.
struct HearingMeters
{
    static constexpr float kUnknown = -1000.0f;

    std::atomic<bool> known { false };
    std::atomic<float> levelDbA { kUnknown };      // 125 ms ("Fast")
    std::atomic<float> leq5sDbA { kUnknown };      // the cap's window
    std::atomic<float> sessionLeqDbA { kUnknown }; // since prepare()
    // sessionDose: monotonic since the guard was first prepared (carried
    // across engine swaps); doseToday: the host's baseline + the session
    // dose since the baseline was set.
    std::atomic<double> sessionDose { 0.0 }, doseToday { 0.0 };
    std::atomic<float> capGainDb { 0.0f };          // <= 0
    std::atomic<bool> capActive { false };          // the cap's gain is below 1
    std::atomic<uint64_t> capSteps { 0 };           // chunks the budget forced a step in
};
} // namespace flub
