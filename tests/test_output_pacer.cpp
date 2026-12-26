// docs/11 E42e: the output pacer (app/Source/engine/OutputPacer.h) against a
// simulated shared-mode output and JUCE's own render loop, in simulated time.
//
// The simulated device is the one measured on the owner's PC (docs/13 S12):
// the engine takes one period per pass, what it does not find is a gap; the
// buffer starts full of silence (1056 frames at 480, 280 at 128); JUCE writes
// what fits and waits for the next pass for the rest.
#include "TestFramework.h"

#include "../app/Source/engine/OutputPacer.h"

#include <cmath>
#include <functional>
#include <random>

using flub::app::OutputPacer;

namespace
{
struct SharedOutput
{
    int period, buffer;
    double passSeconds;
    int queued;
    int64_t passes = 0, lost = 0;
    int gaps = 0;

    SharedOutput (int p, int b, double ppm) : period (p), buffer (b), passSeconds (p / 48000.0 * (1.0 + 1.0e-6 * ppm)), queued (b) {}

    double nextPass() const { return static_cast<double> (passes + 1) * passSeconds; }
    void advance (double t)
    {
        while (nextPass() <= t)
        {
            ++passes;
            const int taken = std::min (queued, period);
            queued -= taken;
            if (counting && taken < period)
            {
                lost += period - taken;
                ++gaps;
            }
        }
    }
    bool counting = false;
};

struct Rig
{
    SharedOutput device;
    OutputPacer pacer;
    std::mt19937_64 rng { 7 };
    double t = 0.0, wakeLateMs = 0.05;
    int64_t callbacks = 0;
    double delayMs = 0.0; // callback start -> its first frame is played (nominally), of the last callback
    std::function<double (double)> callbackMs = [] (double) { return 0.5; };
    std::function<void (OutputPacer&)> host = [] (OutputPacer& p) { if (p.growthWanted()) p.grow(); if (p.shrinkWanted()) p.shrink(); };

    Rig (int period, int buffer, int spare, double ppm = 0.0) : device (period, buffer, ppm)
    {
        pacer.start ({ 48000.0, period, buffer }, spare);
    }

    double late() { return 1.0e-3 * wakeLateMs * std::uniform_real_distribution<double> (0.2, 1.0) (rng); }
    static uint64_t ns (double seconds) { return 1000000000ull + static_cast<uint64_t> (std::llround (seconds * 1.0e9)); }
    void waitForPass()
    {
        t = std::max (t, device.nextPass() + late());
        device.advance (t);
    }

    void once()
    {
        device.advance (t);
        while (! pacer.ready (device.queued))
            waitForPass();
        pacer.callbackBegins (ns (t), device.queued);
        const double begin = t;
        host (pacer);
        t += 1.0e-3 * callbackMs (t);
        pacer.callbackEnds (ns (t));
        ++callbacks;
        device.advance (t);
        int left = device.period;
        double plays = -1.0;
        while (left > 0)
        {
            const int n = std::min (device.buffer - device.queued, left);
            if (n == 0)
            {
                waitForPass();
                continue;
            }
            // A frame at place q of the buffer is played q frames after the next pass begins.
            if (plays < 0.0)
                plays = device.nextPass() + device.queued / 48000.0;
            device.queued += n;
            left -= n;
            device.counting = true;
        }
        delayMs = 1000.0 * (plays - begin);
    }

    void run (double seconds)
    {
        for (const double end = t + seconds; t < end;)
            once();
    }

    /** Blocks rendered beyond one per pass: what the capture FIFO had to give. */
    int64_t ahead() const { return callbacks - device.passes; }
};
} // namespace

TEST_CASE ("Output pacer: a block waits one period with none spare, two with one; not held back it is JUCE's own 3.2")
{
    struct Row { int period, buffer, spare; double delay; };
    for (const auto& row : { Row { 480, 1056, 0, 10.0 }, Row { 480, 1056, 1, 20.0 }, Row { 480, 1056, 2, 32.0 },
                             Row { 128, 280, 0, 2.667 }, Row { 128, 280, 1, 5.333 }, Row { 128, 280, 2, 8.5 } })
    {
        Rig rig (row.period, row.buffer, row.spare);
        rig.callbackMs = [] (double) { return 0.2; };
        rig.run (2.0);
        std::printf ("  %d frames, %d spare: %.2f ms from the callback to the output (reported %.2f)\n", row.period, row.spare, rig.delayMs,
                     rig.pacer.getState().delayMs());
        CHECK (rig.device.gaps == 0);
        CHECK_NEAR (rig.delayMs, row.delay, 0.1);
        CHECK_NEAR (rig.pacer.getState().delayMs(), row.delay, 0.05);
        CHECK (rig.pacer.getState().spare == row.spare);
        CHECK (rig.pacer.getState().heldBack() == (row.spare < 2));
    }
    CHECK (OutputPacer::defaultSpare ({ 48000.0, 480, 1056 }) == 0);
    CHECK (OutputPacer::defaultSpare ({ 48000.0, 256, 560 }) == 0);
    CHECK (OutputPacer::defaultSpare ({ 48000.0, 128, 280 }) == 1);
}

TEST_CASE ("Output pacer: a quarter of an hour with callbacks up to 6 ms late, clocks 200 ppm apart: no gap, nothing grows")
{
    for (const double ppm : { -200.0, 200.0 })
    {
        Rig rig (480, 1056, 0, ppm);
        rig.wakeLateMs = 0.4;
        std::mt19937_64 rng (3);
        rig.callbackMs = [&rng] (double) { return std::uniform_real_distribution<double> (0, 1) (rng) < 0.01 ? 6.0 : 0.8; };
        rig.run (900.0);
        const auto s = rig.pacer.getState();
        std::printf ("  %+.0f ppm: %lld callbacks, latest %.2f ms after the pass\n", ppm, static_cast<long long> (rig.callbacks), s.latestMs);
        CHECK (rig.device.gaps == 0);
        CHECK (s.spare == 0);
        CHECK (s.growths == 0);
        CHECK (s.latestMs > 5.9);
        CHECK (s.latestMs < 7.2);
    }
}

TEST_CASE ("Output pacer: one stall of 15 ms is one gap, one block more for good, and nothing is taken from the capture for it")
{
    Rig rig (480, 1056, 0);
    rig.run (5.0);
    const auto before = rig.ahead();
    rig.callbackMs = [&rig] (double) { rig.callbackMs = [] (double) { return 0.5; }; return 15.0; };
    rig.run (1.0);
    auto s = rig.pacer.getState();
    CHECK (rig.device.gaps == 1);
    CHECK (rig.device.lost == 480);
    CHECK (s.spare == 1);
    CHECK (s.misses == 1);
    CHECK (s.growths == 1);
    CHECK_NEAR (rig.delayMs, 20.0, 0.1);
    // The gap left one block in the FIFO; the new spare block is that one.
    CHECK (rig.ahead() == before);
    // The same stall again is no gap now; ten quiet hours do not try the level that failed.
    rig.callbackMs = [&rig] (double) { rig.callbackMs = [] (double) { return 0.5; }; return 15.0; };
    rig.run (10.0 * 3600.0);
    s = rig.pacer.getState();
    CHECK (rig.device.gaps == 1);
    CHECK (s.spare == 1);
    CHECK (s.shrinks == 0);
}

TEST_CASE ("Output pacer: a callback that ends close to its deadline asks for a block before there is a gap, and gives it back late")
{
    Rig rig (480, 1056, 0);
    bool saved = false;
    rig.host = [&saved] (OutputPacer& p) { if (p.growthWanted() && saved) p.grow(); if (p.shrinkWanted()) p.shrink(); };
    rig.run (5.0);
    rig.callbackMs = [&rig] (double) { rig.callbackMs = [] (double) { return 0.5; }; return 8.0; };
    rig.run (1.0);
    CHECK (rig.device.gaps == 0);
    CHECK (rig.pacer.growthWanted()); // asked, but the caller has not saved the block up
    CHECK (rig.pacer.getState().spare == 0);
    CHECK (rig.pacer.getState().nearMisses == 1);
    const auto before = rig.ahead();
    saved = true;
    rig.run (0.1);
    CHECK (rig.pacer.getState().spare == 1);
    CHECK (rig.ahead() == before + 1); // the saved block went to the device
    rig.run (3500.0);
    CHECK (rig.pacer.getState().spare == 1);
    rig.run (200.0); // an hour after growing (twice the half hour of a level that never grew)
    CHECK (rig.pacer.getState().spare == 0);
    CHECK (rig.pacer.getState().shrinks == 1);
    CHECK (rig.ahead() == before);
    CHECK (rig.device.gaps == 0);
}

TEST_CASE ("Output pacer: a level known to be too low is given back after a clean half hour, not while callbacks run too late for it")
{
    Rig rig (480, 1056, 1); // what an earlier run remembered
    rig.callbackMs = [] (double t) { return std::fmod (t, 600.0) < 0.02 ? 9.0 : 0.5; }; // too late for the lower level, every ten minutes
    rig.run (3.0 * 3600.0);
    CHECK (rig.pacer.getState().spare == 1);
    rig.callbackMs = [] (double) { return 0.5; };
    rig.run (3700.0);
    CHECK (rig.pacer.getState().spare == 0);
    CHECK (rig.device.gaps == 0);
}

TEST_CASE ("Output pacer: stalls at every level end at the device's own way, which is never left again this session")
{
    Rig rig (480, 1056, 0);
    rig.callbackMs = [] (double t) { return std::fmod (t, 2.0) < 0.012 ? 25.0 : 0.5; };
    rig.run (20.0);
    CHECK (rig.pacer.getState().spare == 2);
    const int gaps = rig.device.gaps;
    rig.callbackMs = [] (double) { return 0.5; };
    rig.run (9.0 * 3600.0);
    CHECK (rig.pacer.getState().spare == 2);
    CHECK (rig.device.gaps == gaps);
    CHECK (rig.delayMs > 29.9); // JUCE's full buffer again: 32 ms, or 30 when whole blocks met whole passes before
    CHECK (rig.delayMs < 32.1);
    // The same stream started again (sleep, a re-plug) keeps what failed; another period does not.
    rig.pacer.start ({ 48000.0, 480, 1056 }, 0);
    CHECK (rig.pacer.getState().spare == 2);
    rig.pacer.start ({ 48000.0, 128, 280 }, 0);
    CHECK (rig.pacer.getState().spare == 0);
    rig.pacer.start ({ 48000.0, 480, 1056 }, 0);
    CHECK (rig.pacer.getState().spare == 0);
}

TEST_CASE ("Output pacer: a slow start, a PC that slept and the other witness's count")
{
    // The first callback of a stream may take long (cold caches): no level fails for it.
    Rig slow (480, 1056, 0);
    slow.callbackMs = [] (double t) { return t < 0.05 ? 25.0 : 0.5; };
    slow.run (3.0);
    CHECK (slow.pacer.getState().spare == 0);
    CHECK (slow.pacer.getState().misses == 0);
    // Sleep: minutes without a callback are no late callback.
    slow.t += 600.0;
    slow.device.counting = false;
    slow.run (2.0);
    CHECK (slow.pacer.getState().misses == 0);
    // An underrun only the meter saw still grows, once.
    uint64_t counted = 5;
    slow.host = [&counted] (OutputPacer& p) { p.noteUnderruns (counted); };
    slow.run (1.0);
    CHECK (slow.pacer.getState().spare == 0);
    counted = 6;
    slow.run (1.0);
    CHECK (slow.pacer.getState().spare == 1);
    CHECK (slow.pacer.getState().growths == 1);
}

TEST_CASE ("Output pacer: a freeze of the whole PC fails no level, between two callbacks or inside one, also when the other witness counts it")
{
    // Run, stand still for `seconds`, run on; the meter's count comes a few callbacks after the gap.
    const auto after = [] (double seconds, bool insideCallback)
    {
        Rig rig (480, 1056, 0);
        uint64_t counted = 0;
        rig.host = [&counted] (OutputPacer& p) { p.noteUnderruns (counted); if (p.growthWanted()) p.grow(); if (p.shrinkWanted()) p.shrink(); };
        rig.run (2.0);
        if (insideCallback)
            rig.callbackMs = [&rig, seconds] (double) { rig.callbackMs = [] (double) { return 0.5; }; return 1000.0 * seconds; };
        else
            rig.t += seconds;
        rig.once();
        rig.run (0.06);
        counted = 1;
        rig.run (2.0);
        return rig.pacer.getState();
    };
    for (const bool inside : { false, true })
        for (const double seconds : { 0.7, 3.0 })
        {
            const auto s = after (seconds, inside);
            CHECK (s.spare == 0);
            CHECK (s.failedLevels == 0u);
            CHECK (s.growths == 0);
            CHECK (s.misses == 0);
        }
    // A callback 0.2 s late is still a late callback, counted once.
    for (const bool inside : { false, true })
    {
        const auto s = after (0.2, inside);
        CHECK (s.spare == 1);
        CHECK (s.failedLevels == 1u);
        CHECK (s.misses == 1);
    }
}

TEST_CASE ("Output pacer: a remembered level from the first callback, the whole buffer on request and back, one block on request")
{
    Rig rig (480, 1056, 0);
    rig.pacer.beginAt (1);
    // Until a callback has run the figures do not show it: nobody may store them (State::begun).
    CHECK (! rig.pacer.getState().begun);
    CHECK (rig.pacer.getState().needed == 0);
    rig.once();
    CHECK (rig.pacer.getState().begun);
    CHECK (rig.pacer.getState().needed == 1);
    rig.run (5.0);
    CHECK (rig.pacer.getState().spare == 1);
    CHECK_NEAR (rig.delayMs, 20.0, 0.1);
    CHECK (rig.device.gaps == 0);

    rig.pacer.setWhole (true);
    rig.run (1.0);
    auto s = rig.pacer.getState();
    CHECK (s.spare == s.full);
    CHECK (! s.heldBack());
    CHECK (s.growths == 0); // nothing failed
    rig.pacer.setWhole (false);
    rig.run (1.0);
    s = rig.pacer.getState();
    CHECK (s.spare == 1);
    CHECK_NEAR (rig.delayMs, 20.0, 0.1);
    CHECK (rig.device.gaps == 0);

    rig.pacer.askForGrowth();
    rig.run (0.5);
    CHECK (rig.pacer.getState().spare == 2);
    CHECK (rig.pacer.getState().growths == 1);
    CHECK (rig.device.gaps == 0);

    rig.pacer.start ({ 48000.0, 480, 1056 }, 1);
    CHECK (! rig.pacer.getState().begun);
}
