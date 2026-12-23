// The strip's own true-peak hold after a loudness reset (the LOUDNESS panel's
// reset, MeterBus::resetLoudnessRequest): docs/13 S09, following S15's fix of
// the MASTER meter (tests/test_master_meter.cpp). Until then the chain
// cleared its meter's interpolator (TruePeakMeter::reset), which rang on the
// step from 0 to the programme: a reset in a loud passage held up to about
// 1 dB more than the strip ever played, and its PLR with it.
#include "TestFramework.h"
#include "TestSignals.h"

#include "flub/common/Math.h"
#include "flub/engine/ProcessingChain.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <string>

using namespace flub;
using namespace flub::param;
using namespace flubtest;

namespace
{
constexpr int kMaxBlock = 512;

/** A stereo strip with every module off: its output is its input, delayed. */
struct FlatStrip
{
    explicit FlatStrip (double sampleRate) : rate (sampleRate), chain (store), buffer (2, kMaxBlock)
    {
        for (int id : { GateOn, EqOn, DynEqOn, BassOn, ClarityOn, SaturationOn, SpatialOn, VirtualizerOn, CompressorOn, MaximizerOn })
            store.set (id, 0.0f);
        chain.prepare ({ rate, kMaxBlock, 2 });
    }

    /** One block of `n` samples of a sine at `levelDb` dBFS (its phase runs on). */
    void sine (double hz, double levelDb, int n)
    {
        const double amp = std::pow (10.0, levelDb / 20.0);
        for (int i = 0; i < n; ++i, ++position)
            buffer.ch[0][static_cast<size_t> (i)] = buffer.ch[1][static_cast<size_t> (i)]
                = static_cast<float> (amp * std::sin (kTwoPi * hz * static_cast<double> (position) / rate));
        chain.process (buffer.block (0, n));
    }

    void reset() { chain.meters().resetLoudnessRequest.store (true); } // as the LOUDNESS panel
    float hold() { return chain.meters().outTruePeakMaxDb.load(); }

    double rate;
    ParameterStore store;
    ProcessingChain chain;
    Planar buffer;
    int64_t position = 0;
};

/** The worst hold after a reset, over 48 phases of the sine and the block grid. */
float worstHoldAfterReset (double rate, double hz, double levelDb)
{
    FlatStrip strip (rate);
    for (int b = 0; b < 40; ++b)
        strip.sine (hz, levelDb, 480);
    float worst = -200.0f;
    for (int k = 0; k < 48; ++k)
    {
        strip.sine (hz, levelDb, 1 + (k * 37) % (kMaxBlock - 1));
        strip.reset();
        for (int b = 0; b < 6; ++b)
            strip.sine (hz, levelDb, 480);
        worst = std::max (worst, strip.hold());
    }
    return worst;
}

bool registerResetCases()
{
    for (const int rate : { 44100, 48000, 96000, 192000 })
        ::flubtest::Registrar (("Chain: a loudness reset during a loud sine leaves the strip's true-peak hold at the sine's true peak (S09) - "
                                + std::to_string (rate) + " Hz").c_str(),
                               [rate] {
                                   for (const double hz : { 60.0, 997.0, 5000.0 })
                                   {
                                       const float worst = worstHoldAfterReset (rate, hz, -1.5);
                                       std::printf ("    %d Hz, %.0f Hz sine at -1.5 dBFS: worst hold after a reset %.3f dBTP\n", rate, hz,
                                                    static_cast<double> (worst));
                                       CHECK_LE (worst, -1.45f);
                                       CHECK_GE (worst, -1.55f);
                                   }
                               },
                               __FILE__, __LINE__);
    return true;
}

[[maybe_unused]] const bool kResetCasesRegistered = registerResetCases();
} // namespace

TEST_CASE ("Chain: a loudness reset forgets the strip's earlier true peak and holds the next one, in 16-sample blocks too (S09)")
{
    for (const int block : { 16, 480 }) // 16: the outputs left out after a reset span two blocks
    {
        FlatStrip strip (48000.0);
        const auto run = [&] (double levelDb, double seconds)
        {
            for (int left = static_cast<int> (seconds * 48000.0); left > 0; left -= block)
                strip.sine (997.0, levelDb, std::min (block, left));
        };
        run (-3.0, 0.3);
        CHECK_NEAR (strip.hold(), -3.0, 0.05);
        // Quieter well before the reset: the step itself rings in the true waveform.
        run (-30.0, 0.2);
        CHECK_NEAR (strip.hold(), -3.0, 0.05);
        strip.reset();
        run (-30.0, 0.1);
        CHECK_NEAR (strip.hold(), -30.0, 0.05); // the -3 dBTP is gone
        run (-6.0, 0.2);
        CHECK_GE (strip.hold(), -6.05); // a later peak is held (the step adds its own overshoot)
        CHECK_LE (strip.hold(), -4.5);
    }
}
