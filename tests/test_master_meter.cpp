// Tests for the MASTER meter (docs/13 S15, flub/analysis/MasterMeter.h): EBU
// R128 loudness, true peak and PLR of the final device output, its reset
// hand-over, the same-rate restart that keeps the measurement, mono and
// partly null device buffers, the provisional LRA and real-time safety.
// The host-level cases (the mix after the master limiter) are in
// tests/app/test_app_master_meter.cpp.
#include "TestFramework.h"
#include "TestSignals.h"

#include "flub/analysis/MasterMeter.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <vector>

using namespace flub;
using namespace flubtest;

namespace
{
constexpr double kFs = 48000.0;
constexpr int kBlock = 480;

float dbfs (double db) { return static_cast<float> (std::pow (10.0, db / 20.0)); }

/** Feeds `seconds` of a 1 kHz sine at `levelDb` (dBFS peak) on `channels`
    device channels (both get the tone), in kBlock-sample callbacks. */
void feedSine (MasterMeter& m, double levelDb, double seconds, int channels = 2, double hz = 1000.0)
{
    const int total = static_cast<int> (std::lround (seconds * kFs));
    std::vector<float> l (kBlock), r (kBlock);
    static int64_t n = 0;
    for (int pos = 0; pos < total; pos += kBlock)
    {
        const int len = std::min (kBlock, total - pos);
        for (int i = 0; i < len; ++i, ++n)
            l[static_cast<size_t> (i)] = r[static_cast<size_t> (i)]
                = dbfs (levelDb) * static_cast<float> (std::sin (kTwoPi * hz * static_cast<double> (n) / kFs));
        const float* ptrs[2] = { l.data(), r.data() };
        m.process (ptrs, channels, len);
    }
}
} // namespace

TEST_CASE ("MasterMeter: a -23 dBFS stereo 1 kHz sine reads -23 LUFS, -23 dBTP and PLR 0.0")
{
    MasterMeter m;
    CHECK (m.getSampleRate() == kFs);
    feedSine (m, -23.0, 10.0);
    const auto r = m.read();
    CHECK_NEAR (r.momentaryLufs, -23.0, 0.05);
    CHECK_NEAR (r.shortTermLufs, -23.0, 0.05);
    CHECK_NEAR (r.integratedLufs, -23.0, 0.05);
    CHECK_NEAR (r.maxMomentaryLufs, -23.0, 0.05);
    CHECK_NEAR (r.truePeakMaxDb, -23.0, 0.05);
    CHECK_NEAR (r.truePeakDb, -23.0, 0.05);
    CHECK_NEAR (r.plrDb(), 0.0, 0.05); // a sine's peak-to-loudness ratio (analyze plrLu reads the same)
    CHECK_NEAR (r.measuredSeconds, 10.0, 1e-6);
    CHECK (r.isRangeProvisional()); // under 60 s
    CHECK_LE (r.loudnessRangeLu, 0.1);
}

TEST_CASE ("MasterMeter: PLR is missing until there is an integrated reading, and a reset starts a new measurement")
{
    MasterMeter m;
    MasterMeter::Readings r = m.read();
    CHECK (r.plrDb() == MasterMeter::kNoPlr);
    CHECK (r.integratedLufs == MasterMeter::kNoReading);
    const auto resetsAtStart = r.resets;

    feedSine (m, -10.0, 3.0);
    r = m.read();
    CHECK_NEAR (r.integratedLufs, -10.0, 0.05);
    CHECK_NEAR (r.truePeakMaxDb, -10.0, 0.05);

    // The programme drops to -30 dBFS well before the reset: a 20 dB step in
    // a sine rings in the true waveform itself (up to -25.6 dBTP right after
    // it), which a reset at the step would rightly measure.
    feedSine (m, -30.0, 0.2);
    const float integratedBefore = m.read().integratedLufs;

    // A reset is taken at the next process(): the hold and the integration
    // start over, the live momentary keeps running.
    m.requestReset();
    CHECK (m.read().integratedLufs == integratedBefore); // not yet: the audio thread takes it
    feedSine (m, -30.0, 0.01);
    r = m.read();
    CHECK (r.resets == resetsAtStart + 1);
    CHECK (r.integratedLufs == MasterMeter::kNoReading);
    CHECK (r.plrDb() == MasterMeter::kNoPlr);
    CHECK_LE (r.truePeakMaxDb, -29.9f); // the -10 dBTP hold is gone
    CHECK_LE (r.measuredSeconds, 0.011);
    feedSine (m, -30.0, 5.0);
    r = m.read();
    CHECK_NEAR (r.integratedLufs, -30.0, 0.05);
    CHECK_NEAR (r.maxMomentaryLufs, -30.0, 0.05); // nothing of the -10 dBFS part
    CHECK_NEAR (r.truePeakMaxDb, -30.0, 0.05);
    CHECK_NEAR (r.plrDb(), 0.0, 0.1);
}

TEST_CASE ("MasterMeter: a reset during a loud sine leaves the true-peak hold at the sine's true peak")
{
    // Until the self-check of 2026-12-10 a reset also cleared the true-peak
    // interpolator, which then rang on the step from 0 to the programme: a
    // -1.5 dBFS sine read up to -0.42 dBTP (997 Hz) / -0.62 dBTP (5 kHz)
    // after a reset, red on the panel. The reset lands at 48 phases of the
    // sine and of the block grid.
    const float level = dbfs (-1.5);
    for (const double hz : { 997.0, 5000.0 })
    {
        float worst = -200.0f;
        for (int k = 0; k < 48; ++k)
        {
            MasterMeter m;
            std::vector<float> l (kBlock), r (kBlock);
            int64_t n = 0;
            const auto feed = [&] (int len)
            {
                for (int i = 0; i < len; ++i, ++n)
                    l[static_cast<size_t> (i)] = r[static_cast<size_t> (i)]
                        = level * static_cast<float> (std::sin (kTwoPi * hz * static_cast<double> (n) / kFs));
                const float* ptrs[2] = { l.data(), r.data() };
                m.process (ptrs, 2, len);
            };
            feed (1 + (k * 37) % (kBlock - 1));
            for (int b = 0; b < 20; ++b)
                feed (kBlock);
            m.requestReset();
            for (int b = 0; b < 10; ++b)
                feed (kBlock);
            worst = std::max (worst, m.read().truePeakMaxDb);
        }
        std::printf ("    %.0f Hz sine at -1.5 dBFS: worst true-peak hold after a reset %.3f dBTP\n", hz, static_cast<double> (worst));
        CHECK_LE (worst, -1.45f);
        CHECK_GE (worst, -1.55f);
    }
}

TEST_CASE ("MasterMeter: a device restart at the same rate keeps the measurement, a new rate starts one")
{
    MasterMeter m;
    feedSine (m, -20.0, 4.0);
    const auto before = m.read();
    CHECK (! m.prepare (kFs)); // same rate: nothing changes
    const auto same = m.read();
    CHECK (same.resets == before.resets);
    CHECK (same.integratedLufs == before.integratedLufs);
    CHECK (same.measuredSeconds == before.measuredSeconds);

    CHECK (m.prepare (44100.0));
    const auto fresh = m.read();
    CHECK (fresh.resets == before.resets + 1);
    CHECK (fresh.integratedLufs == MasterMeter::kNoReading);
    CHECK (fresh.measuredSeconds == 0.0);
    CHECK (m.getSampleRate() == 44100.0);
    CHECK (m.prepare (std::nan (""))); // nonsense: 48 kHz
    CHECK (m.getSampleRate() == kFs);
}

TEST_CASE ("MasterMeter: a mono device and null channels")
{
    // A one-channel device gets the mix's mid (L + R) / 2: one channel, weight 1.
    MasterMeter mono;
    feedSine (mono, -20.0, 3.0, 1);
    CHECK_NEAR (mono.read().integratedLufs, -23.01, 0.05);
    CHECK_NEAR (mono.read().truePeakMaxDb, -20.0, 0.05);

    // A device that leaves its first channel null: the next one is read.
    MasterMeter m;
    std::vector<float> r (kBlock);
    for (int i = 0; i < kBlock; ++i)
        r[static_cast<size_t> (i)] = 0.5f * static_cast<float> (std::sin (kTwoPi * 1000.0 * i / kFs));
    const float* ptrs[2] = { nullptr, r.data() };
    for (int b = 0; b < 100; ++b)
        m.process (ptrs, 2, kBlock);
    CHECK_NEAR (m.read().truePeakMaxDb, -6.02, 0.05);
    const float* none[2] = { nullptr, nullptr };
    m.process (none, 2, kBlock); // nothing to read: no crash, nothing changes
    m.process (nullptr, 0, kBlock);
    CHECK_NEAR (m.read().truePeakMaxDb, -6.02, 0.05);
}

TEST_CASE ("MasterMeter: LRA is provisional for the first 60 s of a measurement")
{
    MasterMeter m;
    feedSine (m, -30.0, 30.0);
    feedSine (m, -20.0, 29.9);
    auto r = m.read();
    CHECK (r.isRangeProvisional());
    CHECK_GE (r.loudnessRangeLu, 5.0f); // a range is shown, marked provisional
    feedSine (m, -20.0, 0.1);
    r = m.read();
    CHECK_NEAR (r.measuredSeconds, 60.0, 1e-6);
    CHECK (! r.isRangeProvisional());
}

TEST_CASE ("MasterMeter: process, requestReset and read do not allocate")
{
    MasterMeter m;
    std::vector<float> l (kBlock), r (kBlock);
    for (int i = 0; i < kBlock; ++i)
    {
        l[static_cast<size_t> (i)] = 0.3f * static_cast<float> (std::sin (kTwoPi * 440.0 * i / kFs));
        r[static_cast<size_t> (i)] = 0.2f * static_cast<float> (std::sin (kTwoPi * 660.0 * i / kFs));
    }
    const float* ptrs[2] = { l.data(), r.data() };
    float sink = 0.0f;

    AllocationGuard guard;
    for (int b = 0; b < 500; ++b) // 5 s: the gating, LRA and hop rings
    {
        if (b == 250)
            m.requestReset();
        m.process (ptrs, 2, kBlock);
        const auto readings = m.read();
        sink += readings.momentaryLufs + readings.integratedLufs + readings.truePeakMaxDb + readings.plrDb();
    }
    CHECK (guard.allocations() == 0);
    CHECK (std::isfinite (sink));
}
