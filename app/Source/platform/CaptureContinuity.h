// Flubsound Pro - gaps in a per-app capture, as the OS stamps its packets
// (docs/13 S12).
//
// Windows' process loopback hands the capture thread packets with a flag
// (AUDCLNT_BUFFERFLAGS_DATA_DISCONTINUITY) and the time each was recorded at.
// Measured on the owner's PC (Windows 11, build 26300; docs/13 S12): when the
// reader falls behind, frames are lost WITHOUT the flag; only the time jumps
// (150 ms late: 130.000 ms between two stamps that are 10 ms apart otherwise,
// and exactly the 5760 frames in between were missing). So a gap counts when
// the packet carries the flag or its time is more than kToleranceMs past the
// end of the packet before it.
//
// The time says how much was lost at least: with 128-frame packets it named
// 120 ms where 173 ms were missing. A comparison with a known programme is
// the only exact figure (the capture soak, shell/CaptureSoak.h).
//
// A gap between two silent stretches is counted apart: when an app starts or
// stops playing, Windows re-times the stream (25 to 57 ms, measured) and
// nothing audible is lost.
//
// Plain C++. packet(): the capture thread, wait-free. begin(): before that
// thread starts. counts(): any thread.
#pragma once

#include "flub/common/Realtime.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdint>

namespace flub::platform
{
/** What a capture lost before it reached Flubsound. */
struct CaptureGaps
{
    bool measured = false;    // the platform's capture reports packet times or flags
    uint64_t gaps = 0;        // gaps next to sound
    uint64_t lostFrames = 0;  // ... and the frames they lost, at least
    uint64_t silentGaps = 0;  // gaps between two silent stretches (the app started or stopped playing)
    double longestMs = 0.0;   // the longest gap next to sound
};

class CaptureContinuity
{
public:
    static constexpr double kToleranceMs = 1.0;
    /** Frames looked at on each side of a gap to call it silent. */
    static constexpr int kEdgeFrames = 32;

    /** A new stream at `sampleRate`: its first packet sets the baseline (it
        always carries the flag). The counts are kept. */
    void begin (double sampleRate) noexcept
    {
        rate = sampleRate > 0.0 ? sampleRate : 48000.0;
        havePrevious = false;
        measured.store (true, std::memory_order_relaxed);
    }

    /** One packet: recorded at `timeNs` (0 = not known), `flagged` = the OS
        says there is a gap before it. `samples` may be null (a silent packet). */
    void packet (uint64_t timeNs, bool flagged, const float* samples, int numFrames, int numChannels) noexcept FLUB_NONBLOCKING
    {
        if (numFrames <= 0)
            return;
        const bool headSilent = isSilent (samples, std::min (numFrames, kEdgeFrames), numChannels);
        double gapMs = 0.0;
        if (havePrevious && timeNs > 0 && nextNs > 0 && timeNs > nextNs)
            gapMs = 1.0e-6 * static_cast<double> (timeNs - nextNs);
        if (havePrevious && (flagged || gapMs > kToleranceMs))
        {
            if (headSilent && previousTailSilent)
                silentGaps.fetch_add (1, std::memory_order_relaxed);
            else
            {
                gaps.fetch_add (1, std::memory_order_relaxed);
                lostFrames.fetch_add (static_cast<uint64_t> (std::llround (0.001 * gapMs * rate)), std::memory_order_relaxed);
                longestMs.store (std::max (longestMs.load (std::memory_order_relaxed), gapMs), std::memory_order_relaxed);
            }
        }
        havePrevious = true;
        nextNs = timeNs > 0 ? timeNs + static_cast<uint64_t> (std::llround (1.0e9 * numFrames / rate)) : 0;
        const int tail = std::min (numFrames, kEdgeFrames);
        previousTailSilent = isSilent (samples != nullptr ? samples + static_cast<int64_t> (numFrames - tail) * numChannels : nullptr, tail, numChannels);
    }

    CaptureGaps counts() const noexcept
    {
        CaptureGaps g;
        g.measured = measured.load (std::memory_order_relaxed);
        g.gaps = gaps.load (std::memory_order_relaxed);
        g.lostFrames = lostFrames.load (std::memory_order_relaxed);
        g.silentGaps = silentGaps.load (std::memory_order_relaxed);
        g.longestMs = longestMs.load (std::memory_order_relaxed);
        return g;
    }

private:
    static bool isSilent (const float* samples, int numFrames, int numChannels) noexcept
    {
        if (samples == nullptr)
            return true;
        for (int i = 0; i < numFrames * numChannels; ++i)
            if (samples[i] != 0.0f)
                return false;
        return true;
    }

    // The capture thread's own (begin() before it starts).
    double rate = 48000.0;
    bool havePrevious = false, previousTailSilent = true;
    uint64_t nextNs = 0; // the time the next packet should carry

    std::atomic<bool> measured { false };
    std::atomic<uint64_t> gaps { 0 }, lostFrames { 0 }, silentGaps { 0 };
    std::atomic<double> longestMs { 0.0 };
};
} // namespace flub::platform
