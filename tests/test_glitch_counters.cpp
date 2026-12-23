// docs/13 S12: the counters of real glitches on the audio path, against
// simulated Windows streams with known faults.
//   * OutputUnderrunMeter (app/Source/engine): gaps the output played, read
//     from the shared buffer's fill. The simulated audio engine takes one
//     period per pass and plays a gap for what is missing, as measured on the
//     owner's PC with stalled callbacks (S/PDIF, 480 and 128 frames).
//   * CaptureContinuity (app/Source/platform): gaps in a per-app capture,
//     read from the packets' times and flags.
// Plain C++, so every core and sanitizer leg runs them;
// tests/app/test_app_underruns.cpp has them inside the app's engine host.
#include "TestFramework.h"

#include "../app/Source/engine/OutputUnderrunMeter.h"
#include "../app/Source/platform/CaptureContinuity.h"

#include <cmath>
#include <cstdint>
#include <cstdio>
#include <vector>

using flub::app::OutputUnderrunMeter;
using flub::platform::CaptureContinuity;

namespace
{
/** Windows' shared-mode engine and JUCE's WASAPI loop, in simulated time. */
struct SimulatedOutput
{
    double rate;
    int block, period, bufferFrames;
    double now = 0.0, nextPass; // seconds
    int queued = 0;
    int64_t lost = 0; // frames the engine did not get
    int gaps = 0;     // runs of passes that found too little
    bool inGap = false, playing = false;
    OutputUnderrunMeter meter;

    SimulatedOutput (double sampleRate, int blockFrames, int periodFrames, int buffer)
        : rate (sampleRate), block (blockFrames), period (periodFrames), bufferFrames (buffer), nextPass (periodFrames / sampleRate)
    {
        meter.start (rate);
    }

    void advanceTo (double t)
    {
        for (; nextPass <= t; nextPass += period / rate)
        {
            const int taken = std::min (queued, period);
            queued -= taken;
            if (playing && taken < period)
            {
                lost += period - taken;
                gaps += inGap ? 0 : 1;
            }
            inGap = taken < period;
            playing = playing || taken > 0;
        }
        now = std::max (now, t);
    }

    uint64_t ns() const { return 1'000'000'000ull + static_cast<uint64_t> (std::llround (now * 1.0e9)); }

    /** One round of the device loop: the callback takes `callbackSeconds`,
        then its block is written, waiting for space (woken `wake` late). */
    void callback (double callbackSeconds, double wake = 20.0e-6)
    {
        meter.callbackBegins (ns(), queued);
        advanceTo (now + callbackSeconds);
        meter.callbackEnds (ns(), queued, block);
        for (int left = block; left > 0;)
        {
            if (queued == bufferFrames)
                advanceTo (nextPass + wake);
            const int n = std::min (left, bufferFrames - queued);
            queued += n;
            left -= n;
        }
    }

    void run (double seconds)
    {
        for (const double end = now + seconds; now < end;)
            callback (0.0002);
    }
};

struct Row
{
    const char* name;
    double rate;
    int block, period, buffer;
};
constexpr Row kOwnerPc480 { "480", 48000.0, 480, 480, 1056 };
constexpr Row kOwnerPc128 { "128", 48000.0, 128, 128, 280 };

/** One stall of `stallMs` in an otherwise quiet run: the meter must agree
    with the engine about whether anything was lost, and how much. */
void checkStall (const Row& row, double stallMs, bool expectLoss)
{
    SimulatedOutput out (row.rate, row.block, row.period, row.buffer);
    out.run (3.0);
    CHECK (out.meter.counts().underruns == 0);
    out.callback (0.001 * stallMs);
    out.run (3.0);
    const auto counts = out.meter.counts();
    const double lostMs = 1000.0 * static_cast<double> (out.lost) / row.rate;
    std::printf ("    %g Hz, block %d, buffer %d, stall %g ms: %d gap(s), %.2f ms lost; counted %llu, %.2f ms\n", row.rate, row.block, row.buffer,
                 stallMs, out.gaps, lostMs, static_cast<unsigned long long> (counts.underruns), counts.lostMs());
    CHECK (out.gaps == (expectLoss ? 1 : 0));
    CHECK (counts.underruns == (expectLoss ? 1u : 0u));
    CHECK_NEAR (counts.lostMs(), lostMs, 0.25);
}
} // namespace

TEST_CASE ("Output underruns (docs/13 S12): one stalled callback of 30 ms counts exactly one underrun, as long as what was lost - 480 frames")
{
    checkStall (kOwnerPc480, 30.0, true);
}

TEST_CASE ("Output underruns (docs/13 S12): one stalled callback of 30 ms counts exactly one underrun, as long as what was lost - 128 frames")
{
    checkStall (kOwnerPc128, 30.0, true);
}

TEST_CASE ("Output underruns (docs/13 S12): a late callback the device buffer covers counts nothing")
{
    checkStall (kOwnerPc480, 15.0, false);
    checkStall (kOwnerPc128, 4.0, false);
}

TEST_CASE ("Output underruns (docs/13 S12): a stall that drains the buffer to exactly 0 but loses nothing counts nothing")
{
    // A buffer of exactly two periods: 25 ms take both, the third pass is the
    // first to miss frames. An empty buffer alone is not an underrun.
    const Row twoPeriods { "two periods", 48000.0, 480, 480, 960 };
    checkStall (twoPeriods, 25.0, false);
    checkStall (twoPeriods, 35.0, true);
}

TEST_CASE ("Output underruns (docs/13 S12): a 150 ms stall is one underrun, not one per missed pass")
{
    checkStall (kOwnerPc480, 150.0, true);
    checkStall (kOwnerPc128, 150.0, true);
}

TEST_CASE ("Output underruns (docs/13 S12): one stall counts once at 44.1, 96 and 192 kHz, at a block of 64 and of 4096 frames")
{
    checkStall ({ "44.1 kHz", 44100.0, 441, 441, 968 }, 40.0, true);
    checkStall ({ "96 kHz", 96000.0, 256, 256, 560 }, 25.0, true);
    checkStall ({ "192 kHz", 192000.0, 1920, 1920, 4224 }, 40.0, true);
    checkStall ({ "64", 48000.0, 64, 64, 136 }, 20.0, true);
    checkStall ({ "4096", 48000.0, 4096, 480, 9216 }, 250.0, true);
    checkStall ({ "4096", 48000.0, 4096, 480, 9216 }, 60.0, false);
}

TEST_CASE ("Output underruns (docs/13 S12): two stalls 200 ms apart are two; the counts survive a restart of the stream")
{
    SimulatedOutput out (48000.0, 480, 480, 1056);
    out.run (2.0);
    out.callback (0.035);
    out.run (0.2);
    out.callback (0.050);
    out.run (1.0);
    const auto counts = out.meter.counts();
    CHECK (out.gaps == 2);
    CHECK (counts.underruns == 2);
    CHECK_NEAR (counts.lostMs(), 1000.0 * static_cast<double> (out.lost) / 48000.0, 0.5);

    out.meter.start (48000.0);
    out.run (2.0);
    CHECK (out.meter.counts().underruns == 2);
    out.callback (0.035);
    out.run (1.0);
    CHECK (out.meter.counts().underruns == 3);
}

TEST_CASE ("Output underruns (docs/13 S12): ten quiet minutes with wake-up jitter, a drifting clock and hiccups of the audio engine itself count nothing")
{
    SimulatedOutput out (48000.0, 480, 480, 1056);
    uint32_t seed = 1;
    const auto uniform = [&seed] { return static_cast<double> ((seed = seed * 1664525u + 1013904223u) >> 8) / 16777216.0; };
    for (int i = 0; i < 60000; ++i)
    {
        // Up to 4 ms late to wake, callbacks of 0.1 to 5 ms; the device clock
        // runs 200 ppm slow; every ~20 s the audio engine itself skips 15 ms,
        // which takes less from the buffer without emptying it.
        out.nextPass += 200.0e-6 * 0.01;
        if (i % 2003 == 1500)
            out.nextPass += 0.015;
        const double r = uniform();
        out.callback (0.0001 + 0.0049 * r * r * r, 0.004 * uniform() * uniform());
    }
    CHECK (out.lost == 0);
    CHECK (out.meter.counts().underruns == 0);
}

TEST_CASE ("Output underruns (docs/13 S12): a PC that slept for 10 s is not an underrun, nor is a buffer that cannot be read")
{
    SimulatedOutput out (48000.0, 480, 480, 1056);
    out.run (2.0);
    out.now += 10.0; // the engine slept too
    out.nextPass += 10.0;
    out.queued = 0;
    out.run (2.0);
    CHECK (out.meter.counts().underruns == 0);

    OutputUnderrunMeter unread;
    unread.start (48000.0);
    for (int i = 0; i < 400; ++i)
    {
        unread.callbackBegins (static_cast<uint64_t> (i) * 10'000'000ull, -1);
        unread.callbackEnds (static_cast<uint64_t> (i) * 10'000'000ull + 500'000ull, -1, 480);
    }
    CHECK (unread.counts().underruns == 0);
}

namespace
{
/** A capture stream: 10 ms packets of a tone (or silence) with their times. */
struct SimulatedCapture
{
    CaptureContinuity continuity;
    std::vector<float> tone = std::vector<float> (960, 0.25f), silence = std::vector<float> (960, 0.0f);
    uint64_t timeNs = 5'000'000'000ull;
    bool first = true;

    SimulatedCapture() { continuity.begin (48000.0); }
    void packet (bool sound, bool flagged = false, double skipMs = 0.0, bool timed = true)
    {
        timeNs += static_cast<uint64_t> (std::llround (skipMs * 1.0e6));
        continuity.packet (timed ? timeNs : 0, flagged || first, sound ? tone.data() : nullptr, 480, 2);
        timeNs += 10'000'000ull;
        first = false;
    }
    void packets (int n, bool sound)
    {
        for (int i = 0; i < n; ++i)
            packet (sound);
    }
};
} // namespace

TEST_CASE ("Capture gaps (docs/13 S12): a steady stream counts nothing, its first packet's flag included; an unmeasured one says so")
{
    CHECK (! CaptureContinuity().counts().measured);
    SimulatedCapture c;
    c.packets (300, true);
    const auto g = c.continuity.counts();
    CHECK (g.measured);
    CHECK (g.gaps == 0);
    CHECK (g.silentGaps == 0);
    CHECK (g.lostFrames == 0);
}

TEST_CASE ("Capture gaps (docs/13 S12): frames lost while the reader was late count once, from the packet times alone (Windows sets no flag)")
{
    SimulatedCapture c;
    c.packets (50, true);
    c.packet (true, false, 120.0); // measured on the owner's PC: 150 ms late, 5760 frames gone, no flag
    c.packets (50, true);
    auto g = c.continuity.counts();
    CHECK (g.gaps == 1);
    CHECK (g.lostFrames == 5760);
    CHECK_NEAR (g.longestMs, 120.0, 0.01);
    CHECK (g.silentGaps == 0);

    // A flag counts too, whatever the time says; time stamps that wobble do not.
    c.packet (true, true);
    c.packet (true, false, 0.4);
    c.packets (10, true);
    g = c.continuity.counts();
    CHECK (g.gaps == 2);
    CHECK (g.lostFrames == 5760);
}

TEST_CASE ("Capture gaps (docs/13 S12): the jump when an app starts or stops playing is counted apart, one next to sound is not")
{
    SimulatedCapture c;
    c.packets (20, false);
    c.packet (false, false, 57.0); // Windows re-times the stream in the silence before the app plays
    c.packets (20, true);
    c.packets (20, false);
    c.packet (false, false, 25.0);
    auto g = c.continuity.counts();
    CHECK (g.gaps == 0);
    CHECK (g.silentGaps == 2);
    CHECK (g.lostFrames == 0);

    c.packet (true, false, 30.0); // sound right after the gap: something of it may be missing
    g = c.continuity.counts();
    CHECK (g.gaps == 1);
    CHECK (g.lostFrames == 1440);
}

TEST_CASE ("Capture gaps (docs/13 S12): a packet without a time is judged by its flag only; a new stream starts a new baseline and keeps the counts")
{
    SimulatedCapture c;
    c.packets (10, true);
    c.packet (true, false, 500.0, false);
    c.packet (true, false, 500.0);
    CHECK (c.continuity.counts().gaps == 0);
    c.packet (true, true, 0.0, false);
    CHECK (c.continuity.counts().gaps == 1);

    c.continuity.begin (48000.0);
    c.timeNs += 3'000'000'000ull;
    c.first = true;
    c.packets (10, true);
    CHECK (c.continuity.counts().gaps == 1);
}
