// docs/11 E42e: CaptureLanes - one app captured by Windows' per-process
// loopback and by its output device's loopback, against simulated clocks. The
// second channel carries the frame number, so every output sample tells how
// long ago the app played it.
#include "TestFramework.h"

#include "../app/Source/engine/CaptureLanes.cpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <functional>
#include <random>
#include <vector>

using flub::app::CaptureLanes;

namespace
{
constexpr int kBlock = 480;
constexpr int64_t kRamp = 48000;

struct Rig
{
    explicit Rig (unsigned seed = 1, int processLateFrames = 1777) : rng (seed), processLate (processLateFrames)
    {
        lanes.prepare (2, 48000.0, 48000.0, kBlock, true);
        noise.resize (131072);
        std::normal_distribution<float> normal (0.0f, 1.0f);
        std::vector<float> white (noise.size());
        for (auto& v : white)
            v = normal (rng);
        // Dull enough to be read between two samples in a straight line; twice round, so that the loop has no seam.
        float low = 0.0f, lower = 0.0f;
        for (size_t i = 0; i < 2 * white.size(); ++i)
        {
            low += 0.04f * (white[i & 131071] - low);
            noise[i & 131071] = lower += 0.04f * (low - lower);
        }
        packet.resize (2 * kBlock);
        left.resize (kBlock);
        right.resize (kBlock);
        app = [this] (int64_t n) { return noise[static_cast<size_t> (n & 131071)]; };
    }

    double u() { return std::uniform_real_distribution<double> (0.0, 1.0) (rng); }

    /** One 10 ms packet of the app's sound from frame `first` on. */
    void fill (int64_t first, bool withOthers)
    {
        for (int i = 0; i < kBlock; ++i)
        {
            const int64_t n = first + i;
            const bool plays = n >= 0 && playing (n);
            packet[static_cast<size_t> (2 * i)] = (plays ? app (n) : 0.0f) + (withOthers ? others (n) : 0.0f);
            packet[static_cast<size_t> (2 * i + 1)] = plays ? static_cast<float> (n % kRamp) / static_cast<float> (kRamp) : 0.0f;
        }
    }

    /** One pass of the engine: 10 ms. */
    void pass()
    {
        const double at = 0.01 * static_cast<double> (passes);
        const auto ns = [] (double t) { return 7000000000ull + static_cast<uint64_t> (1.0e9 * t); };
        const int64_t frame = passes * kBlock;
        if (endpointRuns && (playing (frame) || othersPlay))
        {
            fill (frame, true);
            for (auto& v : packet)
                v *= endpointGain;
            lanes.pushEndpoint (packet.data(), kBlock, 2, ns (at + 0.0005 + 0.0004 * u()));
        }
        // The process lane's packets: the same sound, processLate frames later, in its own packet grid.
        if (playing (frame) || ! processStops)
        {
            fill (frame - processLate, false);
            lanes.pushProcess (packet.data(), kBlock, 2, ns (at + 0.0008 + 0.0015 * u()));
        }
        float* out[2] { left.data(), right.data() };
        lanes.pull (out, 2, kBlock, false, ns (at + 0.004 + 0.0002 * u()));
        if (passes % 4 == 0)
            lanes.service (ns (at + 0.006));

        for (int i = 0; i < kBlock; ++i)
        {
            const float number = right[static_cast<size_t> (i)];
            const int64_t playedAt = passes * kBlock + i;
            // (The numbers' own jump rings in the resampler: a little distance to it.)
            skip = number > 0.02f && number < 0.98f ? std::max (0, skip - 1) : 100;
            if (skip == 0)
            {
                double age = static_cast<double> (playedAt % kRamp) - static_cast<double> (number) * kRamp;
                while (age < -2000.0)
                    age += kRamp;
                delayMs = age / 48.0;
                // The sound itself: what the app played `age` ago.
                const double want = static_cast<double> (playedAt) - age;
                const auto n = static_cast<int64_t> (std::floor (want));
                const auto f = static_cast<float> (want - static_cast<double> (n));
                const float expected = app (n) + f * (app (n + 1) - app (n));
                worst = std::max (worst, std::abs (left[static_cast<size_t> (i)] - expected));
                if (haveLast)
                    jump = std::max (jump, std::abs (delayMs - lastDelay));
                lastDelay = delayMs;
                haveLast = true;
            }
            else
                haveLast = false;
        }
        ++passes;
    }

    void run (double seconds)
    {
        for (int i = 0; i < static_cast<int> (std::lround (100.0 * seconds)); ++i)
            pass();
    }
    void clear() { worst = 0.0f; jump = 0.0; haveLast = false; }
    CaptureLanes::State state() const { return lanes.getState(); }

    std::mt19937_64 rng;
    CaptureLanes lanes;
    std::vector<float> noise, packet, left, right;
    int processLate;
    int64_t passes = 0;
    bool endpointRuns = true, othersPlay = false, processStops = false;
    float endpointGain = 1.0f;
    std::function<float (int64_t)> app;
    std::function<float (int64_t)> others = [] (int64_t) { return 0.0f; };
    std::function<bool (int64_t)> playing = [] (int64_t) { return true; };
    double delayMs = 0.0, lastDelay = 0.0, jump = 0.0;
    float worst = 0.0f;
    bool haveLast = false;
    int skip = 0;
};
} // namespace

TEST_CASE ("Capture lanes: the device's loopback takes over without a seam and the time won comes back at 1 ms a second")
{
    Rig rig;
    rig.run (4.0);
    CHECK (! rig.state().onEndpoint);
    const double before = rig.delayMs;
    rig.lanes.enableEndpoint (true);
    rig.clear();
    rig.run (3.0);
    CHECK (rig.state().onEndpoint);
    CHECK_NEAR (static_cast<double> (rig.state().lagMs), 1777.0 / 48.0, 2.0);
    rig.run (45.0);
    std::printf ("  delay %.2f -> %.2f ms, lag %.1f ms, largest step %.4f ms, largest difference %.4f\n", before, rig.delayMs,
                 rig.state().lagMs, rig.jump, static_cast<double> (rig.worst));
    CHECK_NEAR (before - rig.delayMs, 1777.0 / 48.0, 1.5);
    // Never a step in time: the ramp goes on by one frame a sample (1000 ppm at most).
    CHECK (rig.jump < 0.02);
    CHECK (rig.worst < 0.004f);
    CHECK (rig.state().stats.underruns == 0);
    CHECK (rig.state().ended == 0);
    // The time won is no step a gap left: it is taken back slowly, never cut.
    CHECK (rig.state().stats.skips == 0);
    CHECK (rig.state().stats.overflows == 0);
}

TEST_CASE ("Capture lanes: another app on that device: back on the app's own lane within 0.7 s, and a rest before the next try")
{
    Rig rig (2);
    rig.lanes.enableEndpoint (true);
    rig.run (8.0);
    REQUIRE (rig.state().onEndpoint);
    rig.othersPlay = true;
    rig.others = [] (int64_t n) { return 0.1f * static_cast<float> (std::sin (0.05 * static_cast<double> (n))); };
    rig.run (0.7);
    CHECK (! rig.state().onEndpoint);
    CHECK (rig.state().ended == 1);
    rig.clear();
    rig.run (2.0);
    CHECK (rig.worst < 0.004f); // nothing of the other app
    CHECK (rig.jump < 0.02);
    rig.others = [] (int64_t) { return 0.0f; };
    rig.run (1.5);
    CHECK (! rig.state().onEndpoint); // rests 5 s
    rig.run (4.0);
    CHECK (rig.state().onEndpoint);
}

TEST_CASE ("Capture lanes: a pause after which the lag is another: the device's lane stays, no underrun, no fallback")
{
    Rig rig (3);
    rig.lanes.enableEndpoint (true);
    rig.run (8.0);
    REQUIRE (rig.state().onEndpoint);
    const int64_t pauseFrom = rig.passes * kBlock, pauseTo = pauseFrom + 2 * 48000;
    rig.processStops = true;
    rig.playing = [=] (int64_t n) { return n < pauseFrom || n >= pauseTo; };
    rig.run (1.9);
    rig.processLate = 1650; // Windows starts the app's new stream with another lag
    rig.run (6.0);
    CHECK (rig.state().onEndpoint);
    CHECK (rig.state().ended == 0);
    CHECK (rig.state().stats.underruns == 0);
    CHECK (rig.state().stats.streaming);
    CHECK_NEAR (static_cast<double> (rig.state().lagMs), 1650.0 / 48.0, 2.5);
}

TEST_CASE ("Capture lanes: a steady tone fits at many lags: no offer until the sound changes")
{
    Rig rig (4);
    rig.app = [&] (int64_t n) { return 0.3f * static_cast<float> (std::sin (2.0 * 3.14159265358979 * static_cast<double> (n % 480) / 480.0)); };
    rig.lanes.enableEndpoint (true);
    // The frame numbers would tell the lag: without them here.
    rig.playing = [] (int64_t) { return true; };
    CaptureLanes& lanes = rig.lanes;
    std::vector<float> p (2 * kBlock);
    uint64_t t = 1000000000ull;
    std::vector<float> l (kBlock), r (kBlock);
    float* out[2] { l.data(), r.data() };
    const auto play = [&] (int count, bool tone) {
        for (int k = 0; k < count; ++k, t += 10000000ull)
        {
            const int64_t frame = static_cast<int64_t> (t / 10000000ull) * kBlock;
            const auto send = [&] (int64_t first, bool toProcess) {
                for (int i = 0; i < kBlock; ++i)
                    p[static_cast<size_t> (2 * i)] = p[static_cast<size_t> (2 * i + 1)] =
                        tone ? rig.app (first + i) : rig.noise[static_cast<size_t> ((first + i) & 131071)];
                toProcess ? lanes.pushProcess (p.data(), kBlock, 2, t + 1000000) : lanes.pushEndpoint (p.data(), kBlock, 2, t + 500000);
            };
            send (frame, false);
            send (frame - 1777, true);
            lanes.pull (out, 2, kBlock, false, t + 3000000);
            if (k % 4 == 0)
                lanes.service (t + 5000000);
        }
    };
    play (500, true);
    CHECK (lanes.getState().offers == 0);
    play (200, false);
    CHECK (lanes.getState().offers == 1);
    CHECK (lanes.getState().onEndpoint);
}

TEST_CASE ("Capture lanes: a device that plays the sound at another level is never used")
{
    Rig rig (5);
    rig.endpointGain = 0.8f;
    rig.lanes.enableEndpoint (true);
    rig.run (8.0);
    CHECK (rig.state().offers == 0);
    CHECK (! rig.state().onEndpoint);
}

TEST_CASE ("Capture lanes: the device's capture is switched off or dies: the app's own lane goes on")
{
    Rig rig (6);
    rig.lanes.enableEndpoint (true);
    rig.run (8.0);
    REQUIRE (rig.state().onEndpoint);
    rig.lanes.enableEndpoint (false);
    rig.run (0.05);
    CHECK (! rig.state().onEndpoint);
    rig.clear();
    rig.run (1.0);
    CHECK (rig.worst < 0.004f);
    CHECK (rig.state().stats.streaming);
    // Again on, taken over again, and then the capture dies without a word.
    rig.lanes.enableEndpoint (true);
    rig.run (3.0);
    REQUIRE (rig.state().onEndpoint);
    rig.endpointRuns = false;
    rig.run (1.0);
    CHECK (! rig.state().onEndpoint);
    CHECK (rig.state().stats.streaming);
}

TEST_CASE ("Capture lanes: the pacer's extra delay is reached on the lane that is heard")
{
    Rig rig (7);
    rig.lanes.enableEndpoint (true);
    rig.run (50.0);
    REQUIRE (rig.state().onEndpoint);
    const double before = rig.delayMs;
    rig.lanes.setExtraDelay (480.0);
    CHECK (! rig.lanes.isSettled());
    rig.run (14.0);
    CHECK (rig.lanes.isSettled());
    CHECK_NEAR (rig.delayMs - before, 10.0, 0.5);
}
