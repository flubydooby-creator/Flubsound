// Flubsound Pro - renders the two (or more) sides of a listening test from one
// recording (docs/13 S14): the same loop, each side with its own settings,
// all at one loudness.
//
// The loop. The recording is loopFrames + a tail of kLoopFadeMs. makePeriodic
// blends the tail into the loop's first kLoopFadeMs (equal power: the two
// ends of a programme are unrelated), so the input itself runs round and
// round without a break. Each side is a fresh chain, set up like the strip's
// own (LoopChainState), that first runs the loop's last kWarmUpSeconds - its
// levellers, detectors and tails then stand where the loop's start expects
// them - and then the loop plus kLoopFadeMs of its second pass, which is
// blended over the first (equal gain: the same programme twice). The chain's
// latency is taken off, so all sides are on one time line, and the seam is
// at the same place in all of them.
//
// The match. Every side's integrated loudness (BS.1770-4, gated) is measured
// over one turn of the loop, the 400 ms blocks across the seam included (it is
// heard going round); the louder ones are turned down to the quietest, measured
// again and corrected until they agree within kMatchToleranceLu. Nothing is
// ever turned up, so no side can clip that did not before.
//
// Not in the render: what comes after the strip in the mix (chat duck, strip
// gain, device correction, master limiter, hearing guard). The loops play in
// the strip's place, so they pass it live, as the strip does.
//
// LoopRenderer runs all of that on one worker thread; the owner polls it.
#pragma once

#include "flub/analysis/LoopCapture.h"
#include "flub/engine/LoopPlayer.h"
#include "flub/engine/PersonalProfile.h"
#include "flub/engine/ProcessingChain.h"

#include <juce_core/juce_core.h>

#include <atomic>
#include <memory>
#include <thread>
#include <vector>

namespace flub::app
{
class EngineController;

/** One side of a listening test: a name and the values it plays with. */
struct LoopSide
{
    juce::String name;
    std::vector<float> values; // param::kNumParams
    bool smart = false;        // Smart macros
};

/** What the host sets on a strip's chain besides its parameters. */
struct LoopChainState
{
    flub::ProtectionStrength protection = flub::ProtectionStrength::Off;
    float listeningLevelDb = 0.0f;
    bool onboardCap = false;
    bool headphones = false; // Studio Monitors may play (docs/13 S13)
    float safeSpeakerBassCapDb = flub::ProcessingChain::kNoBassCap;
    bool virtualiserHeldOff = false; // the safe speaker profile
    flub::PersonalProfile personal;
    bool voiceCleanup = false;       // the neural voice cleanup (Chat strip)

    static LoopChainState of (EngineController& controller, int strip);
};

struct LoopLevel
{
    float lufs = -100.0f;        // as rendered
    float trimDb = 0.0f;         // the gain that matched it, <= 0
    float matchedLufs = -100.0f; // measured after the trim
};

class LoopRenderer
{
public:
    static constexpr double kLoopFadeMs = 100.0;
    static constexpr double kWarmUpSeconds = 10.0;
    static constexpr float kMatchToleranceLu = 0.01f;

    struct Job
    {
        std::shared_ptr<const flub::LoopCapture> recording; // complete; loopFrames + tailFrames (rate) long
        int loopFrames = 0;
        double sampleRate = 48000.0;
        int blockSize = 512; // the live engine's
        std::vector<LoopSide> sides;
        LoopChainState chain;
    };
    struct Result
    {
        std::shared_ptr<const flub::LoopSet> loops; // nullptr: failed (error)
        std::vector<LoopLevel> levels;
        float spreadLu = 0.0f; // the loudest minus the quietest side after the match
        juce::String error;
    };

    LoopRenderer() = default;
    ~LoopRenderer(); // stops the worker (within a block) and joins it
    LoopRenderer (const LoopRenderer&) = delete;
    LoopRenderer& operator= (const LoopRenderer&) = delete;

    /** Starts the worker (ends an earlier job). */
    void start (Job job);
    void cancel();
    bool isRunning() const noexcept { return worker.joinable(); }
    /** True once when the job is done: `result` is then the caller's. */
    bool takeResult (Result& result);
    float getProgress() const noexcept { return progress.load (std::memory_order_relaxed); }

    // ---- The steps, for tests ------------------------------------------------
    static int tailFrames (double sampleRate) noexcept;
    /** The recording as one period: its tail blended into its start. */
    static flub::AudioBuffer makePeriodic (const flub::AudioBuffer& recording, int loopFrames, double sampleRate);
    /** One side's loop (stereo, loopFrames). False on an abort or an error. */
    static bool renderSide (const flub::AudioBuffer& periodic, const LoopSide& side, const LoopChainState& state, double sampleRate, int blockSize,
                            flub::AudioBuffer& out, juce::String& error, const std::atomic<bool>* abort = nullptr, std::atomic<float>* progress = nullptr,
                            float progressFrom = 0.0f, float progressTo = 1.0f);
    /** Integrated loudness of a stereo loop that goes round and round. */
    static float loudness (flub::AudioBuffer& loop, double sampleRate);
    /** Turns the louder loops down to the quietest; returns the spread left
        (LU). A silent loop among them: -1 (nothing changed). */
    static float matchLoudness (std::vector<flub::AudioBuffer>& loops, double sampleRate, std::vector<LoopLevel>& levels);
    /** All of it, on the calling thread. */
    static Result run (const Job& job, const std::atomic<bool>* abort = nullptr, std::atomic<float>* progress = nullptr);

private:
    std::thread worker;
    std::atomic<bool> abort { false }, done { false };
    std::atomic<float> progress { 0.0f };
    Result finished; // written by the worker, read after `done`
};
} // namespace flub::app
