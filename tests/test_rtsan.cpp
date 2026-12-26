// RealtimeSanitizer build checks (-DFLUB_RTSAN=ON, CI job 'rtsan'; in every
// other build this file compiles to nothing). They make sure that job is
// green because the audio entry points really are checked, not because the
// annotation or the sanitizer silently went missing:
//  * compile time: ProcessingChain::process, MixEngine::process, every
//    Processor::process and Processor::reset override, and the module
//    setters the audio thread calls (ProcessingChain::applyParameters, the
//    master limiter's setParams from MixEngine::setMasterCeilingDb, and the
//    TransientShaper setters inside BassEngine / ClarityEnhancer::setParams)
//    carry [[clang::nonblocking]] (in Clang the effect is part of the
//    function type, so std::is_same sees it);
//  * run time: a nonblocking function that allocates is stopped by RTSan.
//    That runs in a forked child so the expected report does not end this
//    test run; it needs halt_on_error=1 (RTSan's default, and what CI sets).
// Everything else in flub_tests then runs under RTSan unchanged: the tests
// call the annotated process() functions from ordinary (non-real-time) test
// code, and only what happens inside those calls is checked.
#if defined(FLUB_RTSAN)

#include "TestFramework.h"

#include "flub/analysis/CallbackTiming.h"
#include "flub/analysis/Discontinuity.h"
#include "flub/analysis/MasterMeter.h"
#include "flub/analysis/StreamTap.h"
#include "flub/common/Realtime.h"
#include "flub/dsp/BackgroundTracker.h"
#include "flub/dsp/BassEngine.h"
#include "flub/dsp/Bs775Fold.h"
#include "flub/dsp/ClarityEnhancer.h"
#include "flub/dsp/Compressor.h"
#include "flub/dsp/DeviceCorrection.h"
#include "flub/dsp/DynamicEq.h"
#include "flub/dsp/HeadphoneVirtualizer.h"
#include "flub/dsp/LoudnessMaximizer.h"
#include "flub/dsp/ParametricEq.h"
#include "flub/dsp/Saturator.h"
#include "flub/dsp/SpectralNoiseGate.h"
#include "flub/dsp/StereoSpatializer.h"
#include "flub/dsp/StudioMonitors.h"
#include "flub/dsp/TransientShaper.h"
#include "flub/dsp/TruePeakLimiter.h"
#include "flub/engine/MixEngine.h"
#include "flub/engine/ProcessingChain.h"
#include "flub/neural/AsyncModelProcessor.h"

#include <type_traits>
#include <vector>

#if defined(__linux__) || defined(__APPLE__)
    #include <fcntl.h>
    #include <sys/wait.h>
    #include <unistd.h>
#endif

using namespace flub;

namespace
{
template <class Module>
constexpr bool hasNonblockingProcess = std::is_same_v<decltype (&Module::process), void (Module::*) (const AudioBlock&) noexcept FLUB_NONBLOCKING>;

// Not vacuous: without the attribute the type differs.
static_assert (! std::is_same_v<void (Processor::*) (const AudioBlock&) noexcept, void (Processor::*) (const AudioBlock&) noexcept FLUB_NONBLOCKING>,
               "FLUB_RTSAN is defined but FLUB_NONBLOCKING expanded to nothing");

static_assert (hasNonblockingProcess<Processor>);
static_assert (hasNonblockingProcess<BassEngine>);
static_assert (hasNonblockingProcess<ClarityEnhancer>);
static_assert (hasNonblockingProcess<Compressor>);
static_assert (hasNonblockingProcess<DeviceCorrection>);
static_assert (hasNonblockingProcess<DynamicEq>);
static_assert (hasNonblockingProcess<HeadphoneVirtualizer>);
static_assert (hasNonblockingProcess<LoudnessMaximizer>);
static_assert (hasNonblockingProcess<ParametricEq>);
static_assert (hasNonblockingProcess<Saturator>);
static_assert (hasNonblockingProcess<SpectralNoiseGate>);
static_assert (hasNonblockingProcess<StereoSpatializer>);
static_assert (hasNonblockingProcess<StudioMonitors>);
static_assert (hasNonblockingProcess<TruePeakLimiter>);
static_assert (hasNonblockingProcess<AsyncModelProcessor>);
static_assert (hasNonblockingProcess<ProcessingChain>);
static_assert (std::is_same_v<decltype (&MixEngine::process),
                              void (MixEngine::*) (const AudioBlock* const*, const AudioBlock&) noexcept FLUB_NONBLOCKING>);

// reset(): ProcessingChain::resetSignalState (a NaN / Inf block), ModuleSlot::reset and
// ModuleSlot::process (re-activation) and applyParameters (virtualiser
// format change) call it on the audio thread.
template <class Module>
constexpr bool hasNonblockingReset = std::is_same_v<decltype (&Module::reset), void (Module::*)() noexcept FLUB_NONBLOCKING>;

static_assert (! std::is_same_v<void (Processor::*)() noexcept, void (Processor::*)() noexcept FLUB_NONBLOCKING>);
static_assert (hasNonblockingReset<Processor>);
static_assert (hasNonblockingReset<BassEngine>);
static_assert (hasNonblockingReset<ClarityEnhancer>);
static_assert (hasNonblockingReset<Compressor>);
static_assert (hasNonblockingReset<DeviceCorrection>);
static_assert (hasNonblockingReset<DynamicEq>);
static_assert (hasNonblockingReset<HeadphoneVirtualizer>);
static_assert (hasNonblockingReset<LoudnessMaximizer>);
static_assert (hasNonblockingReset<ParametricEq>);
static_assert (hasNonblockingReset<Saturator>);
static_assert (hasNonblockingReset<SpectralNoiseGate>);
static_assert (hasNonblockingReset<StereoSpatializer>);
static_assert (hasNonblockingReset<StudioMonitors>);
static_assert (hasNonblockingReset<TruePeakLimiter>);
static_assert (hasNonblockingReset<TransientShaper>);
static_assert (hasNonblockingReset<AsyncModelProcessor>);
// The Compressor's relative upward floor (docs/11 E19) steps its background
// tracker per control tick.
static_assert (hasNonblockingReset<BackgroundTracker>);
static_assert (std::is_same_v<decltype (&BackgroundTracker::update), float (BackgroundTracker::*) (float, float) noexcept FLUB_NONBLOCKING>);
// A dynamic-EQ band's steady gain (docs/13 S17), stepped per control tick.
static_assert (hasNonblockingReset<SteadyGain>);
static_assert (std::is_same_v<decltype (&SteadyGain::process), float (SteadyGain::*) (float, float, bool) noexcept FLUB_NONBLOCKING>);
// The chain's fold headroom (docs/11 E28a) and the per-frame LFE path of
// the app's capture FIFO and test signal (docs/11 E01).
static_assert (hasNonblockingReset<FoldHeadroom>);
static_assert (std::is_same_v<decltype (&FoldHeadroom::next), float (FoldHeadroom::*) (float) noexcept FLUB_NONBLOCKING>);
static_assert (std::is_same_v<decltype (&FoldHeadroom::process), void (FoldHeadroom::*) (float*, float*, int) noexcept FLUB_NONBLOCKING>);
static_assert (std::is_same_v<decltype (&LfeFold::next), float (LfeFold::*) (float) noexcept FLUB_NONBLOCKING>);
// The glitch detector (docs/11 E53) can watch a real-time stream.
static_assert (std::is_same_v<decltype (&DiscontinuityDetector::process), void (DiscontinuityDetector::*) (const float* const*, int) noexcept FLUB_NONBLOCKING>);
// The device callback's timing histograms (docs/11 E45): recorded once per
// callback by the app's AudioEngineHost.
static_assert (std::is_same_v<decltype (&CallbackTiming::record), void (CallbackTiming::*) (uint64_t, uint64_t, uint64_t) noexcept FLUB_NONBLOCKING>);
static_assert (std::is_same_v<decltype (&CallbackTiming::restartIntervals), void (CallbackTiming::*)() noexcept FLUB_NONBLOCKING>);
static_assert (std::is_same_v<decltype (&TimingHistogram::add), void (TimingHistogram::*) (uint64_t) noexcept FLUB_NONBLOCKING>);
static_assert (std::is_same_v<decltype (&TimingHistogram::bucketFor), int (*) (uint64_t) noexcept FLUB_NONBLOCKING>);
// The real-device soak's copy of the final device output (docs/11 E53),
// written once per callback by the app's AudioEngineHost while a soak runs.
static_assert (std::is_same_v<decltype (&StreamTap::write), void (StreamTap::*) (const float* const*, int, int) noexcept FLUB_NONBLOCKING>);
// The MASTER meter (docs/13 S15): run by the app's AudioEngineHost on the
// device buffer once per callback; its reset is requested from the GUI.
static_assert (std::is_same_v<decltype (&MasterMeter::process), void (MasterMeter::*) (const float* const*, int, int) noexcept FLUB_NONBLOCKING>);
static_assert (std::is_same_v<decltype (&MasterMeter::requestReset), void (MasterMeter::*)() noexcept FLUB_NONBLOCKING>);
// MixEngine's idle freeze (docs/11 E45): its switches, set between process()
// calls on the audio thread (the freeze and wake themselves run inside
// MixEngine::process, asserted above; tests/test_idle_freeze.cpp checks that
// they allocate nothing).
static_assert (std::is_same_v<decltype (&MixEngine::setIdleFreeze), void (MixEngine::*) (bool) noexcept FLUB_NONBLOCKING>);
static_assert (std::is_same_v<decltype (&MixEngine::setIdleHoldSeconds), void (MixEngine::*) (double) noexcept FLUB_NONBLOCKING>);

// Parameter setters called once per block by ProcessingChain::applyParameters
// (TruePeakLimiter::setParams also by MixEngine::setMasterCeilingDb, which the
// app's device callback calls; the TransientShaper setters from BassEngine /
// ClarityEnhancer::setParams).
template <class Module, class Params>
constexpr bool hasNonblockingSetParams =
    std::is_same_v<decltype (&Module::setParams), void (Module::*) (const Params&) noexcept FLUB_NONBLOCKING>;

static_assert (hasNonblockingSetParams<BassEngine, BassEngineParams>);
static_assert (hasNonblockingSetParams<ClarityEnhancer, ClarityParams>);
static_assert (hasNonblockingSetParams<Compressor, CompressorParams>);
static_assert (hasNonblockingSetParams<HeadphoneVirtualizer, VirtualizerParams>);
static_assert (hasNonblockingSetParams<LoudnessMaximizer, MaximizerParams>);
static_assert (std::is_same_v<decltype (&LoudnessMaximizer::setUpstreamLiftDb), void (LoudnessMaximizer::*) (float) noexcept FLUB_NONBLOCKING>);
// The bass span's reference (docs/13 S10): ProcessingChain's protection tap
// hands the engine its buffer each block, and clears its states at a span restart.
static_assert (std::is_same_v<decltype (&BassEngine::setLinearReference), void (BassEngine::*) (float*, float) noexcept FLUB_NONBLOCKING>);
static_assert (std::is_same_v<decltype (&BassEngine::resetLinearReference), void (BassEngine::*)() noexcept FLUB_NONBLOCKING>);
static_assert (hasNonblockingSetParams<Saturator, SaturatorParams>);
static_assert (hasNonblockingSetParams<SpectralNoiseGate, NoiseGateParams>);
static_assert (hasNonblockingSetParams<StereoSpatializer, SpatializerParams>);
static_assert (hasNonblockingSetParams<StudioMonitors, StudioMonitorsParams>);
static_assert (hasNonblockingSetParams<TruePeakLimiter, LimiterParams>);
static_assert (std::is_same_v<decltype (&DynamicEq::setBand), void (DynamicEq::*) (int, const DynEqBandParams&) noexcept FLUB_NONBLOCKING>);
static_assert (std::is_same_v<decltype (&ParametricEq::setBand), void (ParametricEq::*) (int, const EqBandParams&) noexcept FLUB_NONBLOCKING>);
static_assert (std::is_same_v<decltype (&ParametricEq::setOutputGainDb), void (ParametricEq::*) (float) noexcept FLUB_NONBLOCKING>);
static_assert (std::is_same_v<decltype (&TransientShaper::setAttackDb), void (TransientShaper::*) (float) noexcept FLUB_NONBLOCKING>);
static_assert (std::is_same_v<decltype (&TransientShaper::setSustainDb), void (TransientShaper::*) (float) noexcept FLUB_NONBLOCKING>);
static_assert (std::is_same_v<decltype (&TransientShaper::setSustainGatedByAttack), void (TransientShaper::*) (bool) noexcept FLUB_NONBLOCKING>);
// The onset gate (docs/13 S06), switched by ClarityEnhancer::setParams; the
// per-sample reads feed the other bands' shapers.
static_assert (std::is_same_v<decltype (&TransientShaper::setOnsetGateEnabled), void (TransientShaper::*) (bool) noexcept FLUB_NONBLOCKING>);
static_assert (std::is_same_v<decltype (&TransientShaper::getOnsetGate), float (TransientShaper::*)() const noexcept FLUB_NONBLOCKING>);
static_assert (std::is_same_v<decltype (&TransientShaper::getWeakGap), float (TransientShaper::*)() const noexcept FLUB_NONBLOCKING>);
// The automatic preamp's static-boost prediction (docs/11 E11), run by
// ProcessingChain::applyParameters when its inputs change.
// Two overloads since docs/11 E11 p3b5 (the programme-level context): each
// selected by its exact nonblocking type.
static_assert (std::is_same_v<decltype (static_cast<void (*) (const float*, double, bool, ProcessingChain::StaticBoostModel&) noexcept FLUB_NONBLOCKING> (
                                  &ProcessingChain::buildStaticBoostModel)),
                              void (*) (const float*, double, bool, ProcessingChain::StaticBoostModel&) noexcept FLUB_NONBLOCKING>);
static_assert (std::is_same_v<decltype (static_cast<void (*) (const float*, double, bool, ProcessingChain::StaticBoostModel&,
                                                              const ProcessingChain::BoostModelContext&) noexcept FLUB_NONBLOCKING> (
                                  &ProcessingChain::buildStaticBoostModel)),
                              void (*) (const float*, double, bool, ProcessingChain::StaticBoostModel&, const ProcessingChain::BoostModelContext&) noexcept
                                  FLUB_NONBLOCKING>);
static_assert (std::is_same_v<decltype (&ProcessingChain::predictStaticBoost),
                              headroom::Prediction (*) (const ProcessingChain::StaticBoostModel&, headroom::Weighting) noexcept FLUB_NONBLOCKING>);
static_assert (std::is_same_v<decltype (&ProcessingChain::StaticBoostModel::responseDb),
                              double (ProcessingChain::StaticBoostModel::*) (double) const noexcept FLUB_NONBLOCKING>);

#if defined(__linux__) || defined(__APPLE__)
/** Deliberately breaks the real-time contract: the vector escapes, so the
    allocation cannot be optimised away. */
[[gnu::noinline]] void growInRealtimeContext (std::vector<float>& v) noexcept FLUB_NONBLOCKING
{
    v.resize (v.size() + 4096);
}
#endif
} // namespace

#if defined(__linux__) || defined(__APPLE__)
TEST_CASE ("RTSan: an allocation inside a nonblocking function stops the process (sanitizer self-test)")
{
    const pid_t child = fork();
    REQUIRE (child >= 0);
    if (child == 0)
    {
        // The report is expected; keep it out of the test log.
        if (const int devNull = open ("/dev/null", O_WRONLY); devNull >= 0)
            dup2 (devNull, STDERR_FILENO);
        std::vector<float> v;
        growInRealtimeContext (v);
        _exit (0); // reached only if RTSan did not intervene
    }
    int status = 0;
    REQUIRE (waitpid (child, &status, 0) == child);
    CHECK (! (WIFEXITED (status) && WEXITSTATUS (status) == 0));
}
#endif

// Measured THD+N (tests/test_distortion.cpp): the estimator and its 25 ms
// window, which the Saturator and the maximizer's clipper run inside
// process(), and the monitor / governor updates ProcessingChain::process
// calls every block.
#include "flub/dsp/DistortionEstimator.h"
#include "flub/dsp/WeightedResidual.h"
#include "flub/engine/Protection.h"

static_assert (std::is_same_v<decltype (&DistortionSums::add), void (DistortionSums::*) (float, float) noexcept FLUB_NONBLOCKING>);
static_assert (std::is_same_v<decltype (&DistortionSums::residualEnergy), double (DistortionSums::*)() const noexcept FLUB_NONBLOCKING>);
static_assert (std::is_same_v<decltype (&DistortionSums::outputEnergy), double (DistortionSums::*)() const noexcept FLUB_NONBLOCKING>);
static_assert (std::is_same_v<decltype (&DistortionSums::merge), void (DistortionSums::*) (const DistortionSums&) noexcept FLUB_NONBLOCKING>);
static_assert (std::is_same_v<decltype (&DistortionSums::isFinite), bool (DistortionSums::*)() const noexcept FLUB_NONBLOCKING>);
static_assert (std::is_same_v<decltype (&DistortionWindow::advance), bool (DistortionWindow::*) (int, float&, float*) noexcept FLUB_NONBLOCKING>);
static_assert (hasNonblockingReset<DistortionWindow>);
static_assert (std::is_same_v<decltype (&DistortionEnergy::add), void (DistortionEnergy::*) (const DistortionSums&) noexcept FLUB_NONBLOCKING>);
static_assert (std::is_same_v<decltype (&DistortionEnergy::ratioDb), float (DistortionEnergy::*)() const noexcept FLUB_NONBLOCKING>);
static_assert (std::is_same_v<decltype (&DistortionMonitor::update), float (DistortionMonitor::*) (float, float, int) noexcept FLUB_NONBLOCKING>);
static_assert (std::is_same_v<decltype (&DistortionMonitor::combineDb), float (*) (float, float) noexcept FLUB_NONBLOCKING>);
static_assert (hasNonblockingReset<DistortionMonitor>);
static_assert (std::is_same_v<decltype (&SafetyGovernor::update), void (SafetyGovernor::*) (float, float, int) noexcept FLUB_NONBLOCKING>);
static_assert (hasNonblockingReset<SafetyGovernor>);
// The governor's 10 ms tick grid, protection strength and hidden-block
// path (docs/11 E06 slice / E10 Phase 1, tests/test_protection_gaps.cpp).
static_assert (std::is_same_v<decltype (&SafetyGovernor::skip), void (SafetyGovernor::*) (int) noexcept FLUB_NONBLOCKING>);
static_assert (std::is_same_v<decltype (&SafetyGovernor::setStrength), void (SafetyGovernor::*) (ProtectionStrength) noexcept FLUB_NONBLOCKING>);
static_assert (std::is_same_v<decltype (&SafetyGovernor::restartTickGrid), void (SafetyGovernor::*)() noexcept FLUB_NONBLOCKING>);
static_assert (std::is_same_v<decltype (&SafetyGovernor::samplesToNextTick), int (SafetyGovernor::*)() const noexcept FLUB_NONBLOCKING>);
static_assert (std::is_same_v<decltype (&ProcessingChain::setProtectionStrength), void (ProcessingChain::*) (ProtectionStrength) noexcept FLUB_NONBLOCKING>);
// The measured loop at Normal / Strict (docs/11 E06 Phase 3,
// tests/test_protection_measured.cpp): the governor's update and settings,
// the feed-forward's and the PLR meter's per-tick work, and the span
// analyser ProcessingChain::process feeds every segment.
static_assert (std::is_same_v<decltype (&SafetyGovernor::updateMeasured), void (SafetyGovernor::*) (const SafetyGovernor::Readings&, int) noexcept FLUB_NONBLOCKING>);
static_assert (std::is_same_v<decltype (&SafetyGovernor::setMusicMode), void (SafetyGovernor::*) (bool) noexcept FLUB_NONBLOCKING>);
static_assert (std::is_same_v<decltype (&SafetyGovernor::setHarmonicsReplaceFundamental), void (SafetyGovernor::*) (bool) noexcept FLUB_NONBLOCKING>);
static_assert (std::is_same_v<decltype (&DriveFeedForward::push), void (DriveFeedForward::*) (float) noexcept FLUB_NONBLOCKING>);
static_assert (std::is_same_v<decltype (&DriveFeedForward::driveForBudget), float (DriveFeedForward::*) (float, float) const noexcept FLUB_NONBLOCKING>);
static_assert (hasNonblockingReset<DriveFeedForward>);
// docs/11 E06 batch 2: the feed-forward's clipper model and tick RMS, its
// reading check, and the governor's learned state (restart() is what the
// chain's reset() calls; restoreMemory() at the next tick; the chain
// publishes getMemory() every block).
static_assert (std::is_same_v<decltype (&DriveFeedForward::pushTick), void (DriveFeedForward::*) (float, float) noexcept FLUB_NONBLOCKING>);
static_assert (std::is_same_v<decltype (&DriveFeedForward::setClipper), void (DriveFeedForward::*) (float, float, float) noexcept FLUB_NONBLOCKING>);
static_assert (std::is_same_v<decltype (&DriveFeedForward::hasReading), bool (DriveFeedForward::*)() const noexcept FLUB_NONBLOCKING>);
static_assert (std::is_same_v<decltype (&SafetyGovernor::restart), void (SafetyGovernor::*)() noexcept FLUB_NONBLOCKING>);
static_assert (std::is_same_v<decltype (&SafetyGovernor::getMemory), SafetyGovernor::Memory (SafetyGovernor::*)() const noexcept FLUB_NONBLOCKING>);
static_assert (std::is_same_v<decltype (&SafetyGovernor::restoreMemory), void (SafetyGovernor::*) (const SafetyGovernor::Memory&) noexcept FLUB_NONBLOCKING>);
static_assert (hasNonblockingProcess<PlrMeter>);
static_assert (std::is_same_v<decltype (&PlrMeter::tick), void (PlrMeter::*)() noexcept FLUB_NONBLOCKING>);
static_assert (std::is_same_v<decltype (&PlrMeter::getPlrDb), float (PlrMeter::*)() const noexcept FLUB_NONBLOCKING>);
static_assert (hasNonblockingReset<PlrMeter>);
static_assert (std::is_same_v<decltype (&WeightedResidual::process), void (WeightedResidual::*) (const float*, const float*, int) noexcept FLUB_NONBLOCKING>);
static_assert (hasNonblockingReset<WeightedResidual>);

// Neural slot (tests/test_neural_slot.cpp): ProcessingChain::process runs the
// slot's AsyncModelProcessor (process / reset asserted above) and publishes
// its counters; the bypass switch and the status / counter reads are atomics
// that any thread, the audio thread included, may call.
static_assert (std::is_same_v<decltype (&ProcessingChain::setNeuralBypass), void (ProcessingChain::*) (bool) noexcept FLUB_NONBLOCKING>);
static_assert (std::is_same_v<decltype (&ProcessingChain::getNeuralStatus), NeuralSlotStatus (ProcessingChain::*)() const noexcept FLUB_NONBLOCKING>);
static_assert (std::is_same_v<decltype (&ProcessingChain::getNeuralCounters), NeuralSlotCounters (ProcessingChain::*)() const noexcept FLUB_NONBLOCKING>);

// The TinyNet runtime and the voice cleanup model (tests/test_tinynet.cpp,
// tests/test_voice_cleanup.cpp). They run on AsyncModelProcessor's worker
// (or inside process() in offline mode), not on the audio thread, but
// inference must still be allocation-free, so they carry the annotation and
// RTSan checks every call the tests make. The BandGains renderer runs inside
// AsyncModelProcessor::process (asserted above).
#include "flub/neural/TinyNet.h"
#include "flub/neural/VoiceCleanupRunner.h"

static_assert (std::is_same_v<decltype (&nn::TinyNet::run), void (nn::TinyNet::*) (const float*) noexcept FLUB_NONBLOCKING>);
static_assert (hasNonblockingReset<nn::TinyNet>);
static_assert (std::is_same_v<decltype (&VoiceCleanupRunner::processFrame), void (VoiceCleanupRunner::*) (const float*, float*) noexcept FLUB_NONBLOCKING>);

// The intentional harmonic generators (tests/test_distortion.cpp): the
// two-reference estimator the bass engine's harmonics and the air exciter
// run inside process(), their readings, and the monitor's harmonics update
// ProcessingChain::process calls every block.
#include "flub/dsp/ParallelDistortion.h"

static_assert (std::is_same_v<decltype (&ParallelDistortionSums::add), void (ParallelDistortionSums::*) (float, float, float) noexcept FLUB_NONBLOCKING>);
static_assert (std::is_same_v<decltype (&ParallelDistortionSums::residualEnergy), double (ParallelDistortionSums::*)() const noexcept FLUB_NONBLOCKING>);
static_assert (std::is_same_v<decltype (&ParallelDistortionSums::outputEnergy), double (ParallelDistortionSums::*)() const noexcept FLUB_NONBLOCKING>);
static_assert (std::is_same_v<decltype (&ParallelDistortionSums::merge), void (ParallelDistortionSums::*) (const ParallelDistortionSums&) noexcept FLUB_NONBLOCKING>);
static_assert (std::is_same_v<decltype (&ParallelDistortionSums::isFinite), bool (ParallelDistortionSums::*)() const noexcept FLUB_NONBLOCKING>);
static_assert (std::is_same_v<decltype (&ParallelDistortionWindow::advance), bool (ParallelDistortionWindow::*) (int, float&) noexcept FLUB_NONBLOCKING>);
static_assert (hasNonblockingReset<ParallelDistortionWindow>);
static_assert (std::is_same_v<decltype (&BassEngine::getDistortionDb), float (BassEngine::*)() const noexcept FLUB_NONBLOCKING>);
static_assert (std::is_same_v<decltype (&ClarityEnhancer::getDistortionDb), float (ClarityEnhancer::*)() const noexcept FLUB_NONBLOCKING>);
static_assert (std::is_same_v<decltype (&DistortionMonitor::updateHarmonics), float (DistortionMonitor::*) (float, float, int) noexcept FLUB_NONBLOCKING>);

// The levelling and comparison loops ProcessingChain::process runs every
// block (tests/test_protection_gaps.cpp, docs/11 E21 / E37): AutoLevel and
// its gated measure with the upper gate, and the loudness-matched bypass.
static_assert (hasNonblockingProcess<GatedLoudness>);
static_assert (hasNonblockingProcess<AutoLevel>);
static_assert (std::is_same_v<decltype (&ComparisonMatcher::measureDry), void (ComparisonMatcher::*) (const AudioBlock&) noexcept FLUB_NONBLOCKING>);
static_assert (std::is_same_v<decltype (&ComparisonMatcher::measureWet), void (ComparisonMatcher::*) (const AudioBlock&) noexcept FLUB_NONBLOCKING>);
static_assert (std::is_same_v<decltype (&ComparisonMatcher::update), void (ComparisonMatcher::*) (bool, bool, int) noexcept FLUB_NONBLOCKING>);
static_assert (std::is_same_v<decltype (&ComparisonMatcher::updateUnmeasured), void (ComparisonMatcher::*) (bool, bool, int) noexcept FLUB_NONBLOCKING>);
static_assert (std::is_same_v<decltype (&AutoLevel::processUnmeasured), void (AutoLevel::*) (const AudioBlock&) noexcept FLUB_NONBLOCKING>);
static_assert (std::is_same_v<decltype (&GatedLoudness::restart), void (GatedLoudness::*)() noexcept FLUB_NONBLOCKING>); // AutoLevel's gap rule (docs/11 E21)
static_assert (std::is_same_v<decltype (&ComparisonMatcher::applyWetTrim), void (ComparisonMatcher::*) (const AudioBlock&) noexcept FLUB_NONBLOCKING>);
// The Startle Guard ProcessingChain::process runs around the compressor slot
// (tests/test_dynamics_guard.cpp, docs/11 E21) and its per-block settings.
static_assert (std::is_same_v<decltype (&StartleGuard::measure), void (StartleGuard::*) (const AudioBlock&, bool) noexcept FLUB_NONBLOCKING>);
static_assert (std::is_same_v<decltype (&StartleGuard::apply), void (StartleGuard::*) (const AudioBlock&) noexcept FLUB_NONBLOCKING>);
static_assert (std::is_same_v<decltype (&StartleGuard::setCeilingLu), void (StartleGuard::*) (float) noexcept FLUB_NONBLOCKING>);
static_assert (std::is_same_v<decltype (&StartleGuard::setLevelOffsetDb), void (StartleGuard::*) (float) noexcept FLUB_NONBLOCKING>);
static_assert (hasNonblockingReset<StartleGuard>);

// The loudness contour ProcessingChain::process runs after the preamp
// (tests/test_contour.cpp, docs/11 E32): its per-block setParams re-designs
// on the audio thread (ISO 226, the fit, the headroom prediction), the
// chain reads its target for the automatic preamp, and a host sets the
// listening level from any thread.
#include "flub/dsp/LoudnessContour.h"
static_assert (hasNonblockingProcess<LoudnessContour>);
static_assert (hasNonblockingReset<LoudnessContour>);
static_assert (hasNonblockingSetParams<LoudnessContour, LoudnessContourParams>);
static_assert (std::is_same_v<decltype (&LoudnessContour::targetLiftDb), double (LoudnessContour::*) (double) const noexcept FLUB_NONBLOCKING>);
static_assert (std::is_same_v<decltype (&LoudnessContour::getTargetSections), int (LoudnessContour::*) (SvfCoeffs*) const noexcept FLUB_NONBLOCKING>);
static_assert (std::is_same_v<decltype (&iso226::splDb), double (*) (int, double) noexcept FLUB_NONBLOCKING>);
static_assert (std::is_same_v<decltype (&iso226::relativeGainDb), double (*) (int, double, double) noexcept FLUB_NONBLOCKING>);
static_assert (std::is_same_v<decltype (&ProcessingChain::setListeningLevelDb), void (ProcessingChain::*) (float) noexcept FLUB_NONBLOCKING>);

// The surround fold and input-channel detection (tests/test_virtualizer_fold.cpp,
// docs/11 E01 / E27): ProcessingChain::process runs the detector and the
// BS.775 fold every block of a 5.1 / 7.1 strip, applyParameters sets the
// fold's LFE level, HeadphoneVirtualizer renders its LFE through the same
// LfeFold, and a host may ask for re-detection from any thread.
#include "flub/dsp/ActiveChannelDetector.h"
#include "flub/dsp/Bs775Fold.h"

static_assert (hasNonblockingProcess<ActiveChannelDetector>);
static_assert (hasNonblockingReset<ActiveChannelDetector>);
static_assert (std::is_same_v<decltype (&Bs775Fold::process), void (Bs775Fold::*) (const AudioBlock&, float) noexcept FLUB_NONBLOCKING>);
static_assert (hasNonblockingReset<Bs775Fold>);
static_assert (std::is_same_v<decltype (&Bs775Fold::setLfeGain), void (Bs775Fold::*) (float) noexcept FLUB_NONBLOCKING>);
static_assert (std::is_same_v<decltype (&LfeFold::addTo), void (LfeFold::*) (const float*, float*, float*, int) noexcept FLUB_NONBLOCKING>);
static_assert (std::is_same_v<decltype (&LfeFold::addToMono), void (LfeFold::*) (const float*, float*, int) noexcept FLUB_NONBLOCKING>);
static_assert (std::is_same_v<decltype (&LfeFold::skip), void (LfeFold::*) (int) noexcept FLUB_NONBLOCKING>);
static_assert (std::is_same_v<decltype (&LfeFold::setGain), void (LfeFold::*) (float) noexcept FLUB_NONBLOCKING>);
static_assert (std::is_same_v<decltype (&LfeFold::clearState), void (LfeFold::*)() noexcept FLUB_NONBLOCKING>);
static_assert (hasNonblockingReset<LfeFold>);
static_assert (std::is_same_v<decltype (&ProcessingChain::redetectInputChannels), void (ProcessingChain::*)() noexcept FLUB_NONBLOCKING>);

// The Smoothness stage (its slot, the reference and the output the chain
// hands it every segment) and the tonal-balance rule's meter, fed and ticked
// by ProcessingChain::process at protection strength Normal / Strict
// (docs/11 E07, tests/test_protection_tonal.cpp).
#include "flub/dsp/SmoothnessGuard.h"
#include "flub/dsp/TonalBalanceMeter.h"

static_assert (hasNonblockingProcess<SmoothnessGuard>);
static_assert (hasNonblockingReset<SmoothnessGuard>);
static_assert (hasNonblockingSetParams<SmoothnessGuard, SmoothnessParams>);
static_assert (std::is_same_v<decltype (&SmoothnessGuard::setReference), void (SmoothnessGuard::*) (const AudioBlock&) noexcept FLUB_NONBLOCKING>);
static_assert (std::is_same_v<decltype (&SmoothnessGuard::processDownstream), void (SmoothnessGuard::*) (const AudioBlock&) noexcept FLUB_NONBLOCKING>);
static_assert (std::is_same_v<decltype (&TonalBalanceMeter::processReference), void (TonalBalanceMeter::*) (const AudioBlock&) noexcept FLUB_NONBLOCKING>);
static_assert (std::is_same_v<decltype (&TonalBalanceMeter::processOutput), void (TonalBalanceMeter::*) (const AudioBlock&) noexcept FLUB_NONBLOCKING>);
static_assert (std::is_same_v<decltype (&TonalBalanceMeter::tick), void (TonalBalanceMeter::*)() noexcept FLUB_NONBLOCKING>);
static_assert (std::is_same_v<decltype (&TonalBalanceMeter::getLiftDb), float (TonalBalanceMeter::*) (int) const noexcept FLUB_NONBLOCKING>);
static_assert (hasNonblockingReset<TonalBalanceMeter>);

// The Warmth tilt ProcessingChain::process runs ahead of the module slots,
// its per-block setParams, and the sections the automatic preamp's model
// reads (docs/11 E14, tests/test_warmth.cpp).
#include "flub/dsp/ToneTilt.h"
static_assert (hasNonblockingProcess<ToneTilt>);
static_assert (hasNonblockingReset<ToneTilt>);
static_assert (hasNonblockingSetParams<ToneTilt, ToneTiltParams>);
static_assert (std::is_same_v<decltype (&ToneTilt::sections), void (*) (float, double, SvfCoeffs&, SvfCoeffs&) noexcept FLUB_NONBLOCKING>);

// The device callback's kernel thread id, recorded on the first callback of
// each new device thread for the message thread's RealtimeKit request
// (docs/11 E44, app/Source/platform; tests/test_platform_linux.cpp calls it).
#include "../app/Source/platform/PlatformServices.h"

static_assert (std::is_same_v<decltype (&flub::platform::RealtimeScheduling::currentThreadId), uint64_t (*)() noexcept FLUB_NONBLOCKING>);

// The native PipeWire node's cycle on PipeWire's data thread (docs/11 E48,
// app/Source/platform/pipewire; tests/test_platform_linux.cpp drives it).
#include "../app/Source/platform/pipewire/PipeWireCycle.h"

static_assert (std::is_same_v<decltype (&flub::platform::pipewire::CycleRunner::run),
                              int (flub::platform::pipewire::CycleRunner::*) (const float* const*, float* const*, uint32_t,
                                                                               flub::platform::NativeAudioNode::Callback&, uint64_t, uint32_t) noexcept FLUB_NONBLOCKING>);
static_assert (std::is_same_v<decltype (&flub::platform::NativeAudioNode::Callback::nodeProcess),
                              void (flub::platform::NativeAudioNode::Callback::*) (const float* const*, int, float* const*, int, int, uint64_t) noexcept FLUB_NONBLOCKING>);
// The node's xrun count, after each cycle on the same data thread (R1.2,
// tests/test_pipewire_cycle.cpp drives it on every platform).
static_assert (std::is_same_v<decltype (&flub::platform::pipewire::XrunCounter::cycleDone),
                              bool (flub::platform::pipewire::XrunCounter::*) (const flub::platform::pipewire::CycleClock&, uint64_t) noexcept FLUB_NONBLOCKING>);
// The PipeWire device settles the count at its first callback, from the data
// thread (R1.2 review; XrunCounter::restart is one atomic store).
static_assert (std::is_same_v<decltype (&flub::platform::pipewire::XrunCounter::restart),
                              void (flub::platform::pipewire::XrunCounter::*)() noexcept FLUB_NONBLOCKING>);
static_assert (std::is_same_v<decltype (&flub::platform::NativeAudioNode::settleXruns),
                              void (flub::platform::NativeAudioNode::*)() noexcept FLUB_NONBLOCKING>);

// The app's glitch counters (docs/13 S12, tests/test_glitch_counters.cpp
// drives them): the output underrun meter reads the device buffer at the
// start and the end of every device callback; the capture's gap counter runs
// per packet on the per-app capture thread.
#include "../app/Source/engine/OutputUnderrunMeter.h"
#include "../app/Source/platform/CaptureContinuity.h"

static_assert (std::is_same_v<decltype (&flub::app::OutputUnderrunMeter::callbackBegins),
                              void (flub::app::OutputUnderrunMeter::*) (uint64_t, int) noexcept FLUB_NONBLOCKING>);
static_assert (std::is_same_v<decltype (&flub::app::OutputUnderrunMeter::callbackEnds),
                              void (flub::app::OutputUnderrunMeter::*) (uint64_t, int, int) noexcept FLUB_NONBLOCKING>);
static_assert (std::is_same_v<decltype (&flub::platform::CaptureContinuity::packet),
                              void (flub::platform::CaptureContinuity::*) (uint64_t, bool, const float*, int, int) noexcept FLUB_NONBLOCKING>);

// The short delay (docs/11 E42e, tests/test_output_pacer.cpp,
// test_drift_fifo_locked.cpp and test_capture_lanes.cpp drive it): the output
// pacer at every device callback, the captures' FIFOs and lanes per callback
// and per packet.
#include "../app/Source/engine/CaptureLanes.h"
#include "../app/Source/engine/OutputPacer.h"

namespace
{
using Pacer = flub::app::OutputPacer;
using Lanes = flub::app::CaptureLanes;
using Fifo = flub::app::DriftCompensatedFifo;
template <typename Expected, typename Actual>
constexpr bool isCallable (Actual) { return std::is_same_v<Expected, Actual>; }
static_assert (isCallable<bool (Pacer::*) (int) const noexcept FLUB_NONBLOCKING> (&Pacer::ready));
static_assert (isCallable<void (Pacer::*) (uint64_t, int) noexcept FLUB_NONBLOCKING> (&Pacer::callbackBegins));
static_assert (isCallable<void (Pacer::*) (uint64_t) noexcept FLUB_NONBLOCKING> (&Pacer::callbackEnds));
static_assert (isCallable<void (Pacer::*) (uint64_t) noexcept FLUB_NONBLOCKING> (&Pacer::noteUnderruns));
static_assert (isCallable<bool (Pacer::*)() const noexcept FLUB_NONBLOCKING> (&Pacer::growthWanted));
static_assert (isCallable<void (Pacer::*)() noexcept FLUB_NONBLOCKING> (&Pacer::grow));
static_assert (isCallable<bool (Pacer::*)() const noexcept FLUB_NONBLOCKING> (&Pacer::shrinkWanted));
static_assert (isCallable<void (Pacer::*)() noexcept FLUB_NONBLOCKING> (&Pacer::shrink));
static_assert (isCallable<void (Lanes::*) (const float*, int, int, uint64_t) noexcept FLUB_NONBLOCKING> (&Lanes::pushProcess));
static_assert (isCallable<void (Lanes::*) (const float*, int, int, uint64_t) noexcept FLUB_NONBLOCKING> (&Lanes::pushEndpoint));
static_assert (isCallable<bool (Lanes::*) (float* const*, int, int, bool, uint64_t) noexcept FLUB_NONBLOCKING> (&Lanes::pull));
static_assert (isCallable<void (Lanes::*) (double) noexcept FLUB_NONBLOCKING> (&Lanes::setExtraDelay));
static_assert (isCallable<void (Lanes::*) (double) noexcept FLUB_NONBLOCKING> (&Lanes::shiftDelay));
static_assert (isCallable<bool (Lanes::*)() const noexcept FLUB_NONBLOCKING> (&Lanes::isSettled));
static_assert (isCallable<bool (Fifo::*) (const Fifo&, int64_t, uint64_t) noexcept FLUB_NONBLOCKING> (&Fifo::startAligned));
static_assert (isCallable<void (Fifo::*) (int) noexcept FLUB_NONBLOCKING> (&Fifo::hold));
} // namespace

// The app's live latency probe (docs/11 E42d, app/Source/engine): the
// device callback plays and records it (tests/app/test_app_latency_measure.cpp
// counts its allocations and locks: none).
#include "../app/Source/engine/LatencyMeasurement.h"

using flub::app::latency::ProbeSession;
static_assert (std::is_same_v<decltype (&ProbeSession::beginCallback), void (ProbeSession::*)() noexcept FLUB_NONBLOCKING>);
static_assert (std::is_same_v<decltype (&ProbeSession::isPlaying), bool (ProbeSession::*)() const noexcept FLUB_NONBLOCKING>);
static_assert (std::is_same_v<decltype (&ProbeSession::fillStrip), void (ProbeSession::*) (const AudioBlock&, int) const noexcept FLUB_NONBLOCKING>);
static_assert (std::is_same_v<decltype (&ProbeSession::muteOther), void (ProbeSession::*) (const AudioBlock&, int) const noexcept FLUB_NONBLOCKING>);
static_assert (std::is_same_v<decltype (&ProbeSession::process),
                              void (ProbeSession::*) (const float* const*, int, float* const*, int, int, bool) noexcept FLUB_NONBLOCKING>);

// The on-board enhancement cap (docs/11 E16): one atomic, any thread; the
// glide runs inside process(); tests/test_onboard_cap.cpp drives it.
static_assert (std::is_same_v<decltype (&ProcessingChain::setOnboardEnhancementCap), void (ProcessingChain::*) (bool) noexcept FLUB_NONBLOCKING>);
// "This output is headphones" (docs/13 S13): one atomic, any thread;
// tests/test_studio_monitors.cpp drives it.
static_assert (std::is_same_v<decltype (&ProcessingChain::setHeadphonesConfirmed), void (ProcessingChain::*) (bool) noexcept FLUB_NONBLOCKING>);
// The safe speaker profile's bass cap (docs/11 E51): one atomic, any thread;
// process() applies it; tests/test_safe_speaker_cap.cpp drives it.
static_assert (std::is_same_v<decltype (&ProcessingChain::setSafeSpeakerBassCapDb), void (ProcessingChain::*) (float) noexcept FLUB_NONBLOCKING>);

// Auto Level's gain, handed to the cue enhancer and the upward compressor by
// ProcessingChain::process every block (docs/11 E19 step 4, tests/test_scenes.cpp).
static_assert (std::is_same_v<decltype (&DynamicEq::setReferenceOffsetDb), void (DynamicEq::*) (float) noexcept FLUB_NONBLOCKING>);
static_assert (std::is_same_v<decltype (&Compressor::setReferenceOffsetDb), void (Compressor::*) (float) noexcept FLUB_NONBLOCKING>);

// The chat sidechain and ChatMix (docs/11 E22): the Chat strip's voice
// detector and the Game / Music ducks run inside MixEngine::process; the
// host's setters run between blocks (tests/test_mix_engine_sidechain.cpp).
#include "flub/dsp/ChatDucker.h"
#include "flub/dsp/VoiceActivity.h"
static_assert (std::is_same_v<decltype (&VoiceActivity::process), void (VoiceActivity::*) (const AudioBlock&) noexcept FLUB_NONBLOCKING>);
static_assert (std::is_same_v<decltype (&VoiceActivity::processSilence), void (VoiceActivity::*) (int) noexcept FLUB_NONBLOCKING>);
static_assert (std::is_same_v<decltype (&VoiceActivity::reset), void (VoiceActivity::*)() noexcept FLUB_NONBLOCKING>);
static_assert (std::is_same_v<decltype (&VoiceActivity::seedActive), void (VoiceActivity::*)() noexcept FLUB_NONBLOCKING>);
static_assert (std::is_same_v<decltype (&ChatDucker::process), void (ChatDucker::*) (const AudioBlock&, const ChatDucker::Control&) noexcept FLUB_NONBLOCKING>);
static_assert (std::is_same_v<decltype (&ChatDucker::skip), void (ChatDucker::*) (int, bool) noexcept FLUB_NONBLOCKING>);
static_assert (std::is_same_v<decltype (&ChatDucker::reset), void (ChatDucker::*) (float) noexcept FLUB_NONBLOCKING>);
static_assert (std::is_same_v<decltype (&MixEngine::setChatDuck), void (MixEngine::*) (bool, float) noexcept FLUB_NONBLOCKING>);
static_assert (std::is_same_v<decltype (&MixEngine::setChatMix), void (MixEngine::*) (float) noexcept FLUB_NONBLOCKING>);
// The duck's room for the chat (docs/11 E22 (1), 2026-10-08): the Chat
// strip's envelope and the device correction's largest gain, read inside
// MixEngine::process; the floor's setter from any thread.
static_assert (std::is_same_v<decltype (&ChatRoomEnvelope::process),
                              const float* (ChatRoomEnvelope::*) (const AudioBlock*, int, float, float) noexcept FLUB_NONBLOCKING>);
static_assert (std::is_same_v<decltype (&ChatRoomEnvelope::reset), void (ChatRoomEnvelope::*)() noexcept FLUB_NONBLOCKING>);
static_assert (std::is_same_v<decltype (&MixEngine::setChatRoomFloorDb), void (MixEngine::*) (float) noexcept FLUB_NONBLOCKING>);
static_assert (std::is_same_v<decltype (&DeviceCorrection::getMaxGain), float (DeviceCorrection::*)() const noexcept FLUB_NONBLOCKING>);

// The listening-level estimate and cap (docs/11 E32 (c)) after MixEngine's
// master limiter; the host's setters are relaxed atomics (tests/test_hearing_guard.cpp).
#include "flub/engine/HearingGuard.h"
static_assert (std::is_same_v<decltype (&HearingGuard::process), void (HearingGuard::*) (const AudioBlock&) noexcept FLUB_NONBLOCKING>);
static_assert (std::is_same_v<decltype (&HearingGuard::reset), void (HearingGuard::*)() noexcept FLUB_NONBLOCKING>);

// The personal per-ear stage ProcessingChain::process runs ahead of the
// compressor slot (or after the maximizer), its inverse for the chain's
// measures and the per-block ceiling (docs/11 E33, tests/test_personal_profile.cpp).
#include "flub/engine/PersonalProfile.h"
static_assert (hasNonblockingProcess<PersonalEarStage>);
static_assert (hasNonblockingReset<PersonalEarStage>);
static_assert (std::is_same_v<decltype (&PersonalEarStage::processInverse), void (PersonalEarStage::*) (const AudioBlock&) noexcept FLUB_NONBLOCKING>);
static_assert (std::is_same_v<decltype (&PersonalEarStage::setCeilingDb), void (PersonalEarStage::*) (float) noexcept FLUB_NONBLOCKING>);

// Clarity's 3-band transient shaper (docs/11 E04 step 3): the band shapers'
// speed and hold, set from ClarityEnhancer::setParams and its split glide.
static_assert (std::is_same_v<decltype (&TransientShaper::setSpeed), void (TransientShaper::*) (float) noexcept FLUB_NONBLOCKING>);
static_assert (std::is_same_v<decltype (&TransientShaper::setHoldMs), void (TransientShaper::*) (double) noexcept FLUB_NONBLOCKING>);
static_assert (std::is_same_v<decltype (&ClarityEnhancer::isBandPathActive), bool (ClarityEnhancer::*)() const noexcept FLUB_NONBLOCKING>);

// The content analysis tap ProcessingChain::process runs in-line ahead of the
// fold, its hand-over to other threads, and the Smart macro setters the host
// calls (docs/11 E34, tests/test_content_analysis.cpp).
#include "flub/analysis/ContentAnalysis.h"
static_assert (std::is_same_v<decltype (&ContentAnalysis::process), void (ContentAnalysis::*) (const AudioBlock&, bool) noexcept FLUB_NONBLOCKING>);
static_assert (std::is_same_v<decltype (&ContentAnalysis::reset), void (ContentAnalysis::*)() noexcept FLUB_NONBLOCKING>);
static_assert (std::is_same_v<decltype (&AnalysisSnapshot::publish), void (AnalysisSnapshot::*) (const AnalysisState&) noexcept FLUB_NONBLOCKING>);
static_assert (std::is_same_v<decltype (&ProcessingChain::setSmartMacros), void (ProcessingChain::*) (bool) noexcept FLUB_NONBLOCKING>);
static_assert (std::is_same_v<decltype (&ProcessingChain::setContentAnalysisTap), void (ProcessingChain::*) (bool) noexcept FLUB_NONBLOCKING>);

// Impact's event-keyed punch (docs/11 E20): the onset detector BassEngine's
// process runs per sample, and the burst's reading (tests, meters).
static_assert (std::is_same_v<decltype (&TransientShaper::computeOnset), float (TransientShaper::*) (float) noexcept FLUB_NONBLOCKING>);
static_assert (std::is_same_v<decltype (&BassEngine::getImpactDb), float (BassEngine::*)() const noexcept FLUB_NONBLOCKING>);

// The neural worker's wake-up (docs/11 E35, flub/neural/WakeEvent.h):
// AsyncModelProcessor::process signals it at the end of a call that queued a
// frame. Its one OS call (SetEvent, a futex wake, semaphore_signal) never
// waits, but RTSan cannot tell it from a blocking call, so WakeEvent exempts
// that call on purpose. The case below shows that the exemption is needed
// (RTSan stops a bare futex wake) and that it works (signal() waking a
// sleeping waiter from a nonblocking function passes); every Neural,
// NeuralSlot and VoiceCleanup case runs signal() under RTSan as well.
#include "flub/neural/WakeEvent.h"
static_assert (std::is_same_v<decltype (&WakeEvent::signal), void (WakeEvent::*)() noexcept FLUB_NONBLOCKING>);

#if defined(__linux__)
    #include <linux/futex.h>
    #include <sys/syscall.h>

    #include <chrono>
    #include <cstdint>
    #include <thread>

namespace
{
[[gnu::noinline]] void bareFutexWake (uint32_t* word) noexcept FLUB_NONBLOCKING
{
    syscall (SYS_futex, word, FUTEX_WAKE_PRIVATE, 1, nullptr, nullptr, 0);
}

[[gnu::noinline]] void signalFromRealtime (WakeEvent& event) noexcept FLUB_NONBLOCKING
{
    event.signal();
}
} // namespace

TEST_CASE ("RTSan: the neural worker's wake-up call is exempted on purpose (RTSan stops a bare futex wake, not WakeEvent::signal)")
{
    // The bare system call in a nonblocking function: stopped (the report is
    // expected; keep it out of the test log).
    const pid_t bare = fork();
    REQUIRE (bare >= 0);
    if (bare == 0)
    {
        if (const int devNull = open ("/dev/null", O_WRONLY); devNull >= 0)
            dup2 (devNull, STDERR_FILENO);
        uint32_t word = 0;
        bareFutexWake (&word);
        _exit (0); // reached only if RTSan did not intervene
    }
    int status = 0;
    REQUIRE (waitpid (bare, &status, 0) == bare);
    CHECK (! (WIFEXITED (status) && WEXITSTATUS (status) == 0));

    // WakeEvent::signal() from a nonblocking function while the waiter sleeps
    // (so the OS call is made): it passes and wakes the waiter. In a child as
    // well, so a report fails this check instead of ending the run.
    const pid_t exempted = fork();
    REQUIRE (exempted >= 0);
    if (exempted == 0)
    {
        WakeEvent event;
        if (! event.isValid())
            _exit (3);
        for (int attempt = 0; attempt < 50; ++attempt)
        {
            WakeEvent::WaitResult result = WakeEvent::WaitResult::TimedOut;
            std::thread waiter ([&event, &result] { result = event.wait (2000000); });
            std::this_thread::sleep_for (std::chrono::milliseconds (10));
            signalFromRealtime (event);
            waiter.join();
            if (result == WakeEvent::WaitResult::Woken)
                _exit (0); // asleep, woken by the OS call RTSan let pass
            if (result == WakeEvent::WaitResult::TimedOut)
                _exit (4); // the signal was lost
            // Pending: the waiter was not asleep yet; again.
        }
        _exit (5);
    }
    REQUIRE (waitpid (exempted, &status, 0) == exempted);
    CHECK (WIFEXITED (status) && WEXITSTATUS (status) == 0);
}
#endif

// Delta listen (docs/13 S08, tests/test_delta_listen.cpp): the request
// setters (one relaxed atomic each, from any thread). The per-block work
// (ProcessingChain::updateDeltaListen, mixDeltaListen and the alignment
// ring DeltaDelay::start / process, all private and FLUB_NONBLOCKING) runs
// inside ProcessingChain::process; test_delta_listen.cpp drives it with the
// chain's and every module's delta under RTSan.
static_assert (std::is_same_v<decltype (&ProcessingChain::setDeltaListen), void (ProcessingChain::*) (bool) noexcept FLUB_NONBLOCKING>);
static_assert (std::is_same_v<decltype (&ProcessingChain::setModuleDeltaListen), bool (ProcessingChain::*) (int, bool) noexcept FLUB_NONBLOCKING>);

// The blind test's loops (docs/13 S14, tests/test_loop_player.cpp): the
// recording of a strip's input and the player, both called once per block by
// the app's AudioEngineHost, and the mixer's strip replacement. select() and
// finish() are the control thread's, atomics only.
#include "flub/analysis/LoopCapture.h"
#include "flub/engine/LoopPlayer.h"

static_assert (std::is_same_v<decltype (&LoopCapture::write), void (LoopCapture::*) (const float* const*, int, int) noexcept FLUB_NONBLOCKING>);
static_assert (std::is_same_v<decltype (&LoopPlayer::process), void (LoopPlayer::*) (int) noexcept FLUB_NONBLOCKING>);
static_assert (std::is_same_v<decltype (&LoopPlayer::select), void (LoopPlayer::*) (int) noexcept FLUB_NONBLOCKING>);
static_assert (std::is_same_v<decltype (&LoopPlayer::finish), void (LoopPlayer::*)() noexcept FLUB_NONBLOCKING>);
static_assert (std::is_same_v<decltype (&MixEngine::setStripReplacement), void (MixEngine::*) (const MixEngine::StripReplacement&) noexcept FLUB_NONBLOCKING>);

#endif // FLUB_RTSAN
