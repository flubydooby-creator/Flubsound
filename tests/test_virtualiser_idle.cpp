// When a 5.1 / 7.1 strip's headphone virtualiser has nothing to do (docs/13
// S09): the detector's count of stereo-only sound (ActiveChannelDetector::
// getStereoOnlySeconds, MeterBus::stereoOnlySeconds), which the app's
// "virtualiser idle" notice reads (tests/app/test_app_virtualiser_notice.cpp),
// and the two renders the notice tells apart: two channels in an 8-channel
// stream equal the 2-channel input once the detector has decided, a real 7.1
// bed stays in the surround render.
#include "TestFramework.h"
#include "TestSignals.h"

#include "flub/common/Math.h"
#include "flub/dsp/ActiveChannelDetector.h"
#include "flub/engine/ProcessingChain.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <string>

using namespace flub;
using namespace flub::param;
using namespace flubtest;

namespace
{
/** Feeds `seconds` of 500 Hz-spaced sines at the given amplitudes. */
void feed (ActiveChannelDetector& d, double rate, int block, const std::array<float, 8>& amps, double seconds, int64_t& position)
{
    Planar buf (8, block);
    for (int64_t left = std::llround (seconds * rate); left > 0; left -= block)
    {
        const int n = static_cast<int> (std::min<int64_t> (block, left));
        for (int c = 0; c < 8; ++c)
            for (int i = 0; i < n; ++i)
                buf.ch[static_cast<size_t> (c)][static_cast<size_t> (i)] =
                    amps[static_cast<size_t> (c)]
                    * static_cast<float> (std::sin (kTwoPi * (500.0 + 60.0 * c) * static_cast<double> (position + i) / rate));
        position += n;
        d.process (buf.block (0, n));
    }
}

constexpr std::array<float, 8> kStereo { 0.1f, 0.1f, 0, 0, 0, 0, 0, 0 };
constexpr std::array<float, 8> kLeftOnly { 0.1f, 0, 0, 0, 0, 0, 0, 0 };
constexpr std::array<float, 8> kSilence {};
constexpr std::array<float, 8> kBed71 { 0.1f, 0.1f, 0.08f, 0.02f, 0.05f, 0.05f, 0.05f, 0.05f };

bool registerCountCases()
{
    struct Row
    {
        int rate, block;
    };
    for (const Row row : { Row { 48000, 480 }, Row { 48000, 64 }, Row { 44100, 4096 }, Row { 96000, 512 } })
        ::flubtest::Registrar (("ActiveChannelDetector: counts stereo-only sound, not silence; surround ends the count (S09) - "
                                + std::to_string (row.rate) + " Hz, " + std::to_string (row.block) + " samples").c_str(),
                               [row] {
                                   const double rate = row.rate;
                                   const double slack = 0.02 + 2.0 * row.block / rate; // the 50 ms followers' rise, whole blocks
                                   ActiveChannelDetector d;
                                   d.prepare (rate, 8);
                                   int64_t t = 0;
                                   CHECK (d.getStereoOnlySeconds() == 0.0);
                                   feed (d, rate, row.block, kSilence, 1.0, t);
                                   CHECK (d.getStereoOnlySeconds() == 0.0); // silence is not sound
                                   feed (d, rate, row.block, kStereo, 3.0, t);
                                   CHECK_NEAR (d.getStereoOnlySeconds(), 3.0, slack);
                                   // One channel (a mono game on FL) counts as well. (The follower's tail in
                                   // the silence after the sound is still above the floor for about 0.5 s.)
                                   feed (d, rate, row.block, kSilence, 2.0, t);
                                   const double held = d.getStereoOnlySeconds();
                                   CHECK_LE (held, 3.0 + slack + 0.6);
                                   feed (d, rate, row.block, kSilence, 2.0, t);
                                   CHECK (d.getStereoOnlySeconds() == held); // silence holds the count
                                   feed (d, rate, row.block, kLeftOnly, 2.0, t);
                                   CHECK_NEAR (d.getStereoOnlySeconds(), held + 2.0, slack);
                                   CHECK (d.getFold() == ActiveChannelDetector::Fold::Stereo);

                                   // Surround arrives: 0, and it stays 0 through a stereo menu (the latch).
                                   feed (d, rate, row.block, kBed71, 0.5, t);
                                   CHECK (d.isSurroundConfirmed());
                                   CHECK (d.getStereoOnlySeconds() == 0.0);
                                   feed (d, rate, row.block, kStereo, 3.0, t);
                                   CHECK (d.getStereoOnlySeconds() == 0.0);
                                   CHECK (d.getFold() == ActiveChannelDetector::Fold::Surround);
                                   d.reset();
                                   feed (d, rate, row.block, kStereo, 1.0, t);
                                   CHECK_NEAR (d.getStereoOnlySeconds(), 1.0, slack);
                               },
                               __FILE__, __LINE__);
    return true;
}

[[maybe_unused]] const bool kCountCasesRegistered = registerCountCases();

/** An 8-channel strip with only the virtualiser on (Enhanced, some room). */
void virtualiserOnly (ParameterStore& s)
{
    for (int id : { GateOn, EqOn, DynEqOn, BassOn, ClarityOn, SaturationOn, SpatialOn, CompressorOn, MaximizerOn })
        s.set (id, 0.0f);
    s.set (VirtualizerOn, 1.0f);
    s.set (VirtRoom, 0.3f);
    s.set (VirtRenderer, 1.0f); // Enhanced: its colour would show too
}
} // namespace

TEST_CASE ("Chain: a stereo game in an 8-channel capture passes the virtualiser untouched, a real 7.1 bed stays surround (S09)")
{
    constexpr double fs = 48000.0;
    const int n = static_cast<int> (4.0 * fs / 480) * 480;
    ParameterStore s8, s71, s2;
    for (auto* s : { &s8, &s71, &s2 })
        virtualiserOnly (*s);
    ProcessingChain c8 (s8), c71 (s71), c2 (s2);
    c8.prepare ({ fs, 480, 8 });
    c71.prepare ({ fs, 480, 8 });
    c2.prepare ({ fs, 480, 2 });

    Planar stereo (8, n), bed (8, n), reference (2, n);
    for (int c = 0; c < 8; ++c)
    {
        const auto x = pinkNoise (n, 0.05f, static_cast<uint32_t> (900 + c));
        const auto ci = static_cast<size_t> (c);
        std::copy (x.begin(), x.end(), bed.ch[ci].begin());
        if (c < 2)
        {
            std::copy (x.begin(), x.end(), stereo.ch[ci].begin());
            std::copy (x.begin(), x.end(), reference.ch[ci].begin());
        }
    }
    for (int pos = 0; pos < n; pos += 480)
    {
        c8.process (stereo.block (pos, 480));
        c71.process (bed.block (pos, 480));
        c2.process (reference.block (pos, 480));
    }

    // After the decision (2 s) and its 400 ms ramp: the 2-channel strip's output.
    double worst = 0.0, bedDifference = 0.0;
    for (size_t c = 0; c < 2; ++c)
        for (int i = static_cast<int> (2.5 * fs); i < n; ++i)
        {
            const auto k = static_cast<size_t> (i);
            worst = std::max (worst, static_cast<double> (std::abs (stereo.ch[c][k] - reference.ch[c][k])));
            bedDifference = std::max (bedDifference, static_cast<double> (std::abs (bed.ch[c][k] - reference.ch[c][k])));
        }
    std::printf ("    measured FL / FR in 8 channels: largest difference from the 2-channel input after 2.5 s %.2e, stereo-only sound %.2f s\n", worst,
                 c8.meters().stereoOnlySeconds.load());
    CHECK_LE (worst, 1.0e-6);
    CHECK (c8.meters().inputFold.load() == 1);
    CHECK (! c8.meters().surroundConfirmed.load());
    CHECK_NEAR (c8.meters().stereoOnlySeconds.load(), 4.0, 0.05);

    CHECK_GE (bedDifference, 0.01); // rendered from all eight channels
    CHECK (c71.meters().inputFold.load() == 0);
    CHECK (c71.meters().surroundConfirmed.load());
    CHECK (c71.meters().stereoOnlySeconds.load() == 0.0);
    CHECK (c2.meters().inputFold.load() == 0); // a stereo strip has no fold to report
}
