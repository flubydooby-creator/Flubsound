// Flubsound Pro - how much sound waits in the output device's buffer
// (docs/11 E42e).
//
// A shared-mode WASAPI stream has a buffer of about two periods, and JUCE
// keeps it full: it renders a block as soon as the last one is written and
// then waits until the block fits. A block so waits 3.2 periods before Windows
// takes it (32 ms at 480 frames, measured), although it is ready after half a
// millisecond. The pacer holds the callback back instead, until the device
// has taken all but `spare` whole blocks: with none spare the block is
// rendered right after Windows took the last one and is taken one period
// later (10 ms at 480 frames), with one spare two periods later.
//
// What it costs is the time a late callback may take: with none spare the
// block must be written before Windows' next pass (measured: 9.4 of 10 ms).
// So the pacer times every callback against the device's own rhythm and
// grows by itself:
//   * an underrun (a pass of the device that found no block; the
//     OutputUnderrunMeter's count is the second witness, noteUnderruns()):
//     one block more at once. The device played a gap, so the capture FIFO
//     holds that block already and nothing else is lost. The level that
//     failed is not used again while this pacer lives (forget() clears it).
//     A gap of more than kMaxEmptyPasses passes is no late callback but a PC
//     that stood still or slept, which no level covers: neither witness's
//     count of it makes one fail.
//   * a callback that ended within kReserve of a period of its deadline: one
//     block more, as soon as the caller has it to spare (growthWanted() /
//     grow(): the capture FIFO saves the block up first, so growing costs no
//     dropout).
//   * back down one block (shrinkWanted() / shrink()) only after
//     kCleanSeconds (doubled after every growth) in which every callback
//     would have been in time at the lower level with the reserve to spare,
//     and never to a level that failed.
// The caller may ask for the whole buffer (setWhole: a strip reads the device
// input, whose blocks JUCE hands over with the output's, or the user turned
// this off): it is reached and left through the same growthWanted() /
// shrinkWanted() steps, so nothing is lost on the way.
// The highest level is the device's own way: the callback is never held back
// (the whole buffer full, exactly what JUCE does by itself).
//
// Plain C++, no JUCE, no clock of its own (tests drive it with a simulated
// device). start() and configuration: while no callback runs. ready(),
// callbackBegins(), callbackEnds(), noteUnderruns(), grow(), shrink(): the
// audio thread, wait-free. beginAt(), setWhole(), startOver(),
// askForGrowth() and getState(): any thread.
#pragma once

#include "flub/common/Realtime.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdint>

namespace flub::app
{
class OutputPacer
{
public:
    static constexpr int kMaxSpare = 6;
    /** The part of a period a callback must leave before its deadline. */
    static constexpr double kReserve = 0.25;
    static constexpr double kCleanSeconds = 30.0 * 60.0;
    static constexpr double kMaxCleanSeconds = 8.0 * 3600.0;
    /** The first callbacks of a stream (cold caches, the engine's fade-in) do
        not count against a level. */
    static constexpr double kSettleSeconds = 0.25;
    /** A device period from this on starts with no spare block: the longest
        callbacks measured (5.4 ms at 480 frames, 2.35 ms at 128; docs/13 S12)
        leave room in a 10 ms period, not in one of 2.7 ms. */
    static constexpr double kNoSpareFromMs = 5.0;

    struct Format
    {
        double sampleRate = 48000.0;
        int period = 480;       // frames per callback, and per pass of the device
        int bufferFrames = 960; // the stream's whole buffer
    };

    /** The spare blocks a device starts with that nothing is known about. */
    static int defaultSpare (const Format& f) noexcept
    {
        return 1000.0 * f.period >= kNoSpareFromMs * f.sampleRate ? 0 : 1;
    }

    /** The level at which the callback is not held back (the device's own way). */
    static int fullLevel (const Format& f) noexcept
    {
        return f.period > 0 ? std::clamp (f.bufferFrames / f.period, 1, kMaxSpare) : 1;
    }

    /** A new stream: `spare` blocks (clamped to the full level, raised over
        levels that failed at this period). Failures are kept while the
        period stays the same. */
    void start (const Format& f, int spare) noexcept
    {
        if (f.period != format.period || f.sampleRate != format.sampleRate)
            forget();
        format = f;
        periodNs = 1.0e9 * f.period / std::max (1.0, f.sampleRate);
        full = fullLevel (f);
        level = std::clamp (spare, 0, full);
        while (level < full && failed[static_cast<size_t> (level)])
            ++level;
        draining = level < full;
        haveGrid = false;
        wantGrow = false;
        consumed = written = 0;
        haveWitness = false;
        resume = -1;
        restartClean();
        sinceMissNs = 1.0e12;
        settleNs = kSettleSeconds * 1.0e9;
        begunStat.store (false, std::memory_order_relaxed);
        running.store (true, std::memory_order_release);
        publish();
    }

    void stop() noexcept { running.store (false, std::memory_order_release); }

    /** Every level may be tried again (another device). While no callback runs. */
    void forget() noexcept
    {
        failed.fill (false);
        cleanTargetNs = kCleanSeconds * 1.0e9;
    }

    // ---- Any thread ------------------------------------------------------------
    /** This stream is to begin with `spare` blocks (what the device needed
        before), never with a level of `failedLevels` (State::failedLevels of
        an earlier stream): taken up by the next callback. */
    void beginAt (int spare, uint32_t failedLevels = 0) noexcept
    {
        beginRequest.store (std::clamp (spare, 0, kMaxSpare) | static_cast<int> ((failedLevels & kLevelBits) << 8), std::memory_order_release);
    }
    /** Every level may be tried again (the user switched this off and on):
        back to the level a new device starts with, block by block. */
    void startOver() noexcept { startOverRequest.store (true, std::memory_order_release); }
    /** The whole buffer is wanted (true), or the level from before again (false). */
    void setWhole (bool on) noexcept { whole.store (on, std::memory_order_release); }
    /** One block more, please (the overload watchdog, docs/11 E42c): as after a near miss. */
    void askForGrowth() noexcept { growRequest.store (true, std::memory_order_release); }

    // ---- Audio thread --------------------------------------------------------
    /** May the callback run with `queued` frames still in the buffer? When
        not, wait for the device's next pass and ask again. */
    bool ready (int queued) const noexcept FLUB_NONBLOCKING
    {
        if (level >= full || (! haveGrid && whole.load (std::memory_order_acquire)))
            return true;
        // The stream starts with a buffer full of silence whose length is no
        // multiple of the period: let it run out once, so that whole blocks
        // meet whole passes from then on.
        return draining ? queued <= 0 : queued < (level + 1) * format.period;
    }

    /** The callback begins (after ready(), or after waiting was given up). */
    void callbackBegins (uint64_t nowNs, int queued) noexcept FLUB_NONBLOCKING
    {
        if (queued <= 0)
            draining = false;
        if (beginRequest.load (std::memory_order_relaxed) >= 0)
        {
            const int request = beginRequest.exchange (-1, std::memory_order_acquire);
            for (int i = 0; i <= kMaxSpare; ++i)
                failed[static_cast<size_t> (i)] = failed[static_cast<size_t> (i)] || ((request >> (8 + i)) & 1) != 0;
            level = std::clamp (request & 0xff, 0, full);
            while (level < full && failed[static_cast<size_t> (level)])
                ++level;
            restartClean();
            publish();
        }
        if (startOverRequest.load (std::memory_order_relaxed) && startOverRequest.exchange (false, std::memory_order_acquire))
        {
            failed.fill (false);
            cleanTargetNs = kCleanSeconds * 1.0e9;
            resume = std::min (level, defaultSpare (format));
            publish();
        }
        if (growRequest.load (std::memory_order_relaxed) && growRequest.exchange (false, std::memory_order_acquire))
            wantGrow = level < full;
        // The device's rhythm: it takes one period per pass. The passes since
        // the last callback follow from the frames it took; a pass cannot lie
        // after the moment it was seen.
        const auto now = static_cast<double> (nowNs - (haveGrid ? originNs : 0));
        if (! haveGrid)
        {
            haveGrid = true;
            if (whole.load (std::memory_order_acquire) && level < full)
            {
                resume = level; // from the start: the buffer is still full
                level = full;
                draining = false;
                publish();
            }
            originNs = nowNs;
            gridNs = 0.0;
            written = std::max (0, queued);
            consumed = 0;
        }
        else
        {
            const int64_t taken = written - std::max (0, queued);
            const double passes = std::floor (static_cast<double> (taken - consumed) / format.period + 0.5);
            consumed = taken;
            gridNs += passes * periodNs;
            if (now < gridNs)
            {
                gridNs = now;
            }
            else
            {
                // More time than the blocks taken account for: passes that
                // found nothing. (Many of them: the PC stood still.)
                const double empty = std::floor ((now - gridNs) / periodNs);
                gridNs = empty > kMaxEmptyPasses ? now : gridNs + empty * periodNs;
                gridNs += kGridLeak * (now - gridNs);
                if (empty > kMaxEmptyPasses)
                    sinceMissNs = 0.0; // the other witness is about to count this gap: seen, and no level's fault
                else if (empty >= 1.0 && settleNs <= 0.0)
                    missed();
            }
        }
        queuedStat.store (std::max (0, queued), std::memory_order_relaxed);
        begunStat.store (true, std::memory_order_release);
    }

    /** The callback has rendered its block; the device writes it now. */
    void callbackEnds (uint64_t nowNs) noexcept FLUB_NONBLOCKING
    {
        written += format.period;
        const double lateNs = std::max (0.0, static_cast<double> (nowNs - originNs) - gridNs);
        const bool stoodStill = lateNs > kMaxEmptyPasses * periodNs; // the whole PC, in the middle of this callback
        if (! stoodStill)
            worstLateNs = std::max (worstLateNs, lateNs);
        if (const auto us = static_cast<uint32_t> (std::min (4.0e9, 0.001 * lateNs)); us > latestUsStat.load (std::memory_order_relaxed))
            latestUsStat.store (us, std::memory_order_relaxed);
        cleanNs += periodNs;
        if (settleNs > 0.0)
            settleNs -= periodNs;
        else if (! stoodStill && level < full && lateNs > deadlineNs (level) - kReserve * periodNs)
        {
            // Too close: in time, but a little later would have been a gap.
            // (Past the deadline it is one: missed(), with the next callback.)
            if (! wantGrow && lateNs <= deadlineNs (level))
                nearMissStat.fetch_add (1, std::memory_order_relaxed);
            wantGrow = true;
        }
        // Clean for long enough, but one callback was too late for the level below: count again.
        if (cleanNs >= cleanTargetNs && level > 0 && ! inTimeFor (level - 1))
            restartClean();
        sinceMissNs = std::min (1.0e12, sinceMissNs + periodNs);
    }

    /** The output's underruns as counted by another witness
        (OutputUnderrunMeter): one the pacer did not see itself grows too. */
    void noteUnderruns (uint64_t count) noexcept FLUB_NONBLOCKING
    {
        const bool more = haveWitness && count > witnessed;
        haveWitness = true;
        witnessed = count;
        if (more && sinceMissNs > kWitnessNs && settleNs <= 0.0)
            missed();
    }

    /** A callback came close to its deadline: grow() once a block's worth of
        input is saved up. */
    bool growthWanted() const noexcept FLUB_NONBLOCKING
    {
        return level < full && (wantGrow || whole.load (std::memory_order_acquire));
    }

    void grow() noexcept FLUB_NONBLOCKING
    {
        if (level >= full)
            return;
        if (! wantGrow)
        {
            // On the way to the whole buffer: no level failed, and the way back is short.
            if (resume < 0)
                resume = level;
            ++level;
            restartClean();
            publish();
            return;
        }
        wantGrow = false;
        ++level;
        growthStat.fetch_add (1, std::memory_order_relaxed);
        if (resume >= 0)
            ++resume;
        restartClean();
        cleanTargetNs = std::min (kMaxCleanSeconds * 1.0e9, 2.0 * cleanTargetNs);
        publish();
    }

    /** Long enough without a late callback, and the lower level has not failed. */
    bool shrinkWanted() const noexcept FLUB_NONBLOCKING
    {
        if (level <= 0 || wantGrow || whole.load (std::memory_order_acquire))
            return false;
        if (resume >= 0 && level > resume)
            return ! failed[static_cast<size_t> (level - 1)];
        return cleanNs >= cleanTargetNs && ! failed[static_cast<size_t> (level - 1)] && inTimeFor (level - 1);
    }

    void shrink() noexcept FLUB_NONBLOCKING
    {
        if (level <= 0)
            return;
        --level;
        if (resume >= 0 && level <= resume)
            resume = -1;
        shrinkStat.fetch_add (1, std::memory_order_relaxed);
        restartClean();
        publish();
    }

    int spare() const noexcept FLUB_NONBLOCKING { return level; }
    int period() const noexcept FLUB_NONBLOCKING { return format.period; }

    // ---- Any thread ------------------------------------------------------------
    struct State
    {
        bool running = false;
        bool begun = false;       // a callback of this stream has run (until then beginAt() is not in these figures)
        int spare = 0;            // whole blocks waiting beside the one being taken
        int full = 1;             // the level that never holds the callback back
        int period = 0;           // frames
        int queuedFrames = 0;     // still in the buffer when the last callback began
        double sampleRate = 0.0;
        double latestMs = 0.0;    // the latest a block was ready after the pass it follows, since resetLatest()
        int needed = 0;           // the level to remember for this device (spare, or the one before the whole buffer was asked for)
        uint32_t failedLevels = 0; // bit n: with n spare blocks this device ran dry since start()
        uint32_t growths = 0, shrinks = 0, nearMisses = 0, misses = 0;

        /** From the start of a callback to the moment its first frame is
            played (nominally: what Windows adds after its own pass is not
            in it, nor in any other program's figures). */
        double delayMs() const noexcept { return sampleRate > 0.0 ? 1000.0 * (period + queuedFrames) / sampleRate : 0.0; }
        bool heldBack() const noexcept { return running && spare < full; }
    };

    State getState() const noexcept
    {
        State s;
        s.running = running.load (std::memory_order_acquire);
        s.begun = begunStat.load (std::memory_order_acquire);
        s.spare = spareStat.load (std::memory_order_relaxed);
        s.full = fullStat.load (std::memory_order_relaxed);
        s.period = periodStat.load (std::memory_order_relaxed);
        s.queuedFrames = queuedStat.load (std::memory_order_relaxed);
        s.sampleRate = rateStat.load (std::memory_order_relaxed);
        s.latestMs = 0.001 * latestUsStat.load (std::memory_order_relaxed);
        s.needed = neededStat.load (std::memory_order_relaxed);
        s.failedLevels = failedStat.load (std::memory_order_relaxed);
        s.growths = growthStat.load (std::memory_order_relaxed);
        s.shrinks = shrinkStat.load (std::memory_order_relaxed);
        s.nearMisses = nearMissStat.load (std::memory_order_relaxed);
        s.misses = missStat.load (std::memory_order_relaxed);
        return s;
    }

    void resetLatest() noexcept { latestUsStat.store (0, std::memory_order_relaxed); }

private:
    /** How far the estimated rhythm follows a callback that came after it:
        slow, so that late callbacks do not pull it along, but faster than
        any device's clock drifts (200 ppm: 0.4 ms off at most). */
    static constexpr double kGridLeak = 0.005;
    static constexpr uint32_t kLevelBits = (1u << (kMaxSpare + 1)) - 1;
    /** More passes than this without a block are no late callback (the PC stood still, or slept). */
    static constexpr double kMaxEmptyPasses = 50.0;
    /** The other witness counts a gap up to this much after the pacer did. */
    static constexpr double kWitnessNs = 0.25e9;

    /** After a pass that left `spareBlocks` whole blocks, the next one must
        be written before this. */
    double deadlineNs (int spareBlocks) const noexcept { return (spareBlocks + 1) * periodNs; }

    /** Every callback of the clean window would have been in time there. */
    bool inTimeFor (int spareBlocks) const noexcept { return worstLateNs <= deadlineNs (spareBlocks) - kReserve * periodNs; }

    /** The device ran out of sound: one block more from this pass on. */
    void missed() noexcept
    {
        missStat.fetch_add (1, std::memory_order_relaxed);
        sinceMissNs = 0.0;
        if (level >= full)
            return;
        failed[static_cast<size_t> (level)] = true;
        wantGrow = true;
        grow();
    }

    void restartClean() noexcept
    {
        cleanNs = 0.0;
        worstLateNs = 0.0;
    }

    void publish() noexcept
    {
        spareStat.store (level, std::memory_order_relaxed);
        neededStat.store (resume >= 0 ? std::min (resume, level) : level, std::memory_order_relaxed);
        uint32_t bits = 0;
        for (int i = 0; i <= kMaxSpare; ++i)
            bits |= failed[static_cast<size_t> (i)] ? 1u << i : 0u;
        failedStat.store (bits, std::memory_order_relaxed);
        fullStat.store (full, std::memory_order_relaxed);
        periodStat.store (format.period, std::memory_order_relaxed);
        rateStat.store (format.sampleRate, std::memory_order_relaxed);
    }

    // Audio thread (start() and forget() while no callback runs).
    Format format;
    double periodNs = 1.0e7;
    int level = 0, full = 1;
    int resume = -1; // the level to come back to from the whole buffer, -1: none
    bool draining = false, haveGrid = false, wantGrow = false, haveWitness = false;
    std::array<bool, static_cast<size_t> (kMaxSpare) + 1> failed {};
    uint64_t originNs = 0;
    double gridNs = 0.0;    // the device's latest pass, since originNs
    double worstLateNs = 0.0, cleanNs = 0.0, cleanTargetNs = kCleanSeconds * 1.0e9;
    double sinceMissNs = 1.0e12, settleNs = 0.0;
    int64_t written = 0, consumed = 0;
    uint64_t witnessed = 0;

    std::atomic<int> beginRequest { -1 };
    std::atomic<bool> whole { false }, growRequest { false }, startOverRequest { false };
    std::atomic<bool> running { false }, begunStat { false };
    std::atomic<int> spareStat { 0 }, neededStat { 0 }, fullStat { 1 }, periodStat { 0 }, queuedStat { 0 };
    std::atomic<double> rateStat { 0.0 };
    std::atomic<uint32_t> failedStat { 0 }, latestUsStat { 0 }, growthStat { 0 }, shrinkStat { 0 }, nearMissStat { 0 }, missStat { 0 };
};
} // namespace flub::app
