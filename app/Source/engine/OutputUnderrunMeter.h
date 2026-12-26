// Flubsound Pro - output underruns of a shared-mode output, measured where they
// happen (docs/13 S12).
//
// JUCE's WASAPI device counts no output underrun: its xrun count is the
// microphone's (DATA_DISCONTINUITY of the input stream), and a late callback
// is only a candidate, because the device buffer holds about two periods. This
// meter reads the buffer itself. The host gives it, at the start and at the
// end of every device callback, how many frames are still queued in the
// stream's shared buffer (platform/OutputBufferProbe.h); together with the
// frames handed over that says how many the audio engine has taken.
//
// An underrun is counted when BOTH hold:
//   1. the buffer was seen empty: nothing queued at the end of a callback, or
//      no more than the block just written at the start of the next one; and
//   2. frames are really missing: from then on the engine has taken at least
//      kMinLossSeconds less than its rate times the time (against the same
//      reading from before), i.e. it ran out of sound and played a gap.
// (1) alone is not enough: a buffer of exactly two periods is drained to zero
// by a stall that loses nothing. (2) alone is not either: a hiccup of the
// audio engine itself takes less too, but not because Flubsound was late.
// Both were measured on the owner's PC with stalled callbacks (S/PDIF, 480 and
// 128 frames; docs/13 S12): the engine's take falls behind by exactly the
// frames of the pass that found too little.
//
// One stall is one underrun, however many passes found nothing: the loss is
// read once the buffer has been full again, kJudgeSeconds and at least
// kJudgeCallbacks callbacks after it was seen empty. Stalls closer together
// than that count as one (their losses add up). A loss under kMinLossSeconds
// is not counted, nor is a gap between callbacks of over kSuspendSeconds (the
// PC slept).
//
// Plain C++, no JUCE, no clock of its own (tests drive it with a simulated
// audio engine). callbackBegins() / callbackEnds(): the audio thread,
// wait-free. start(): while no callback runs. counts(): any thread.
#pragma once

#include "flub/common/Realtime.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdint>

namespace flub::app
{
class OutputUnderrunMeter
{
public:
    static constexpr double kMinLossSeconds = 0.001;
    static constexpr double kJudgeSeconds = 0.030;
    static constexpr int kJudgeCallbacks = 4;
    /** The first callbacks of a stream set the baseline only. */
    static constexpr int kSettleCallbacks = 16;
    /** The reference is the highest reading of the last one to two of these
        (short enough that 200 ppm between the device's clock and the
        system's stays well under kMinLossSeconds). */
    static constexpr double kReferenceSeconds = 1.0;
    static constexpr double kSuspendSeconds = 5.0;

    struct Counts
    {
        uint64_t underruns = 0;
        uint64_t lostMicros = 0; // how much of the output was a gap instead

        double lostMs() const noexcept { return 0.001 * static_cast<double> (lostMicros); }
    };

    /** A new stream at `sampleRate`; the counts are kept (they only grow).
        `minLossSeconds`: what counts as a loss. A stream that is not kept
        full (OutputPacer.h) is seen empty before every block, so only (2)
        tells: there half a period, because the readings themselves come as
        much later as the thread wakes up, and a gap is a whole period. */
    void start (double sampleRate, double minLossSeconds = kMinLossSeconds) noexcept
    {
        rate = sampleRate > 0.0 ? sampleRate : 48000.0;
        minLoss = std::max (kMinLossSeconds, minLossSeconds);
        settle = kSettleCallbacks;
        written = 0;
        haveOrigin = judging = haveReference = false;
    }

    /** A device callback begins at `nowNs` (a steady clock) with
        `queuedFrames` frames still in the buffer (< 0: not known). */
    void callbackBegins (uint64_t nowNs, int queuedFrames) noexcept FLUB_NONBLOCKING
    {
        if (queuedFrames < 0)
            return;
        if (haveOrigin && static_cast<double> (nowNs - lastBeginNs) > kSuspendSeconds * 1.0e9)
            start (rate, minLoss);
        lastBeginNs = nowNs;
        if (! haveOrigin)
        {
            haveOrigin = true;
            originNs = nowNs;
        }
        // Frames the engine has taken, against its rate: level while it runs,
        // lower for good after a gap.
        const double taken = static_cast<double> (written - queuedFrames) - rate * 1.0e-9 * static_cast<double> (nowNs - originNs);
        if (settle > 0)
        {
            if (--settle == 0)
                restartReference (nowNs, taken);
            return;
        }
        if (! judging && lastBlock > 0 && queuedFrames <= lastBlock)
            beginJudging (nowNs);
        if (! judging)
        {
            noteReference (nowNs, taken);
            return;
        }
        judged = judgeCallbacks == 0 ? taken : std::max (judged, taken);
        ++judgeCallbacks;
        if (judgeCallbacks < kJudgeCallbacks || static_cast<double> (nowNs - judgeStartNs) < kJudgeSeconds * 1.0e9)
            return;
        judging = false;
        const double missing = reference() - judged;
        if (missing >= minLoss * rate)
        {
            underruns.fetch_add (1, std::memory_order_relaxed);
            lostMicros.fetch_add (static_cast<uint64_t> (std::llround (1.0e6 * missing / rate)), std::memory_order_relaxed);
            restartReference (nowNs, judged);
        }
        else
            noteReference (nowNs, judged);
    }

    /** The callback ends with `queuedFrames` frames left; the device now
        writes the callback's `numFrames`. */
    void callbackEnds (uint64_t nowNs, int queuedFrames, int numFrames) noexcept FLUB_NONBLOCKING
    {
        written += numFrames;
        lastBlock = numFrames;
        if (queuedFrames == 0 && settle == 0 && ! judging)
            beginJudging (nowNs);
    }

    Counts counts() const noexcept
    {
        return { underruns.load (std::memory_order_relaxed), lostMicros.load (std::memory_order_relaxed) };
    }

private:
    void beginJudging (uint64_t nowNs) noexcept
    {
        judging = haveReference;
        judgeStartNs = nowNs;
        judgeCallbacks = 0;
    }

    double reference() const noexcept { return std::max (previousBest, currentBest); }

    void restartReference (uint64_t nowNs, double taken) noexcept
    {
        haveReference = true;
        previousBest = currentBest = taken;
        bucketStartNs = nowNs;
    }

    void noteReference (uint64_t nowNs, double taken) noexcept
    {
        if (static_cast<double> (nowNs - bucketStartNs) >= kReferenceSeconds * 1.0e9)
        {
            previousBest = currentBest;
            currentBest = taken;
            bucketStartNs = nowNs;
        }
        else
            currentBest = std::max (currentBest, taken);
    }

    // Audio thread (start() while no callback runs).
    double rate = 48000.0, minLoss = kMinLossSeconds;
    int settle = kSettleCallbacks, lastBlock = 0, judgeCallbacks = 0;
    int64_t written = 0;
    bool haveOrigin = false, haveReference = false, judging = false;
    uint64_t originNs = 0, lastBeginNs = 0, bucketStartNs = 0, judgeStartNs = 0;
    double previousBest = 0.0, currentBest = 0.0, judged = 0.0;

    std::atomic<uint64_t> underruns { 0 }, lostMicros { 0 };
};
} // namespace flub::app
