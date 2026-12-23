// Discontinuity detector and the CLI soak (docs/11 E53 steps 2 and 4, Linux
// slice): the detector (flub/analysis/Discontinuity.h) reads nothing on
// clean programme and flags each injected break once, as the right type and
// at the right frame; the soak (tools/flubsound-cli/Soak.h) runs the chain on
// generated programme with parameter automation for 10 s and reports none,
// and flags a 1-sample skip injected into its stream.
#include "TestFramework.h"
#include "TestSignals.h"

#include "CliOptions.h"
#include "Soak.h"

#include "flub/analysis/Discontinuity.h"
#include "flub/analysis/LoudnessMeter.h"
#include "flub/common/AudioBlock.h"
#include "flub/common/Math.h"
#include "flub/dsp/ParametricEq.h"
#include "flub/engine/Parameters.h"
#include "flub/engine/ProcessingChain.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <limits>
#include <memory>
#include <string>
#include <vector>

using namespace flub;
using namespace flub::cli;
using namespace flubtest;

namespace
{
constexpr double kFs = 48000.0;
constexpr int kN = 48000; // 1 s

/** Runs a detector over mono `x` (as one channel) in blocks of `block`. */
DiscontinuityDetector detect (const std::vector<float>& x, int block = 512, const DiscontinuitySettings& s = DiscontinuitySettings {})
{
    DiscontinuityDetector d;
    d.prepare (kFs, 1, s);
    for (size_t pos = 0; pos < x.size(); pos += static_cast<size_t> (block))
    {
        const float* ch[] = { x.data() + pos };
        d.process (ch, static_cast<int> (std::min (x.size() - pos, static_cast<size_t> (block))));
    }
    d.finish();
    return d;
}

/** Smooth tonal programme: a bass, a chord of 250 ms notes with 20 ms
    raised-cosine attacks and releases, a 997 Hz lead with vibrato, at about
    -12 dBFS. */
std::vector<float> tonal (int n)
{
    std::vector<float> x (static_cast<size_t> (n));
    for (int i = 0; i < n; ++i)
    {
        const double t = i / kFs;
        const double note = std::fmod (t, 0.25), attack = note < 0.02 ? 0.5 - 0.5 * std::cos (kPi * note / 0.02) : 1.0;
        const double release = note > 0.23 ? 0.5 + 0.5 * std::cos (kPi * (note - 0.23) / 0.02) : 1.0;
        const double env = attack * release * std::exp (-4.0 * note);
        double v = 0.2 * std::sin (kTwoPi * 55.0 * t);
        v += env * (0.08 * std::sin (kTwoPi * 220.0 * t) + 0.06 * std::sin (kTwoPi * 277.2 * t) + 0.05 * std::sin (kTwoPi * 329.6 * t));
        v += 0.05 * std::sin (kTwoPi * 997.0 * t + 3.0 * std::sin (kTwoPi * 5.0 * t));
        x[static_cast<size_t> (i)] = static_cast<float> (v);
    }
    return x;
}

/** First-order 10 Hz high-pass (a DC blocker): Kellet pink noise keeps
    rising down to about 9 Hz, which reads as DC wander at -30 dBFS. */
std::vector<float> highPassed (std::vector<float> x)
{
    const double k = std::exp (-kTwoPi * 10.0 / kFs);
    double x1 = 0.0, y1 = 0.0;
    for (auto& v : x)
    {
        const double y = k * (y1 + v - x1);
        x1 = v;
        y1 = y;
        v = static_cast<float> (y);
    }
    return x;
}

bool onlyEvent (const DiscontinuityDetector& d, DiscontinuityType type, int64_t frame, int64_t tolerance)
{
    return d.total() == 1 && d.count (type) == 1 && d.events().size() == 1 && d.events()[0].type == type
           && std::abs (d.events()[0].frame - frame) <= tolerance;
}
} // namespace

TEST_CASE ("Discontinuity detector: clean programme reads nothing (tones 40 Hz - 16 kHz, tonal music, pink noise, onsets, fades, silence)")
{
    for (double hz : { 40.0, 100.0, 997.0, 5000.0, 12000.0, 16000.0 })
        CHECK (detect (sine (hz, kFs, kN, 0.5f)).total() == 0);
    CHECK (detect (tonal (2 * kN)).total() == 0);
    CHECK (detect (highPassed (pinkNoise (2 * kN, 0.1f))).total() == 0);
    CHECK (detect (highPassed (pinkNoise (2 * kN, 0.001f))).total() == 0);
    CHECK (detect (std::vector<float> (static_cast<size_t> (kN), 0.0f)).total() == 0);

    // A sound that starts or stops on a smooth 5 ms ramp, and one that starts
    // abruptly on a zero crossing into noise (a gate opening): not breaks.
    auto x = tonal (kN);
    for (int i = 0; i < kN; ++i)
    {
        const double t = i / kFs;
        const double g = t < 0.3 ? 0.0 : t < 0.305 ? 0.5 - 0.5 * std::cos (kPi * (t - 0.3) / 0.005) : t < 0.7 ? 1.0 : t < 0.705 ? 0.5 + 0.5 * std::cos (kPi * (t - 0.7) / 0.005) : 0.0;
        x[static_cast<size_t> (i)] *= static_cast<float> (g);
    }
    CHECK (detect (x).total() == 0);
    auto burst = std::vector<float> (static_cast<size_t> (kN), 0.0f);
    const auto noise = pinkNoise (kN / 2, 0.1f);
    std::copy (noise.begin(), noise.end(), burst.begin() + kN / 4);
    CHECK (detect (burst).count (DiscontinuityType::Click) == 0);

    // Below the floor (-50 dBFS residual) nothing counts, whatever the ratio.
    auto quiet = sine (997.0, kFs, kN, 1.0e-5f);
    quiet[static_cast<size_t> (kN / 2)] += 1.0e-5f;
    CHECK (detect (quiet).total() == 0);
}

TEST_CASE ("Discontinuity detector: a skipped or repeated sample, an impulse and a step read as one click each, at the break")
{
    const int at = 24011;
    for (const auto& base : { sine (997.0, kFs, kN, 0.5f), sine (100.0, kFs, kN, 0.5f), tonal (kN) })
    {
        auto skip = base;
        skip.erase (skip.begin() + at);
        CHECK (onlyEvent (detect (skip), DiscontinuityType::Click, at, 4));

        auto repeat = base;
        repeat.insert (repeat.begin() + at, repeat[static_cast<size_t> (at)]);
        repeat.pop_back();
        CHECK (onlyEvent (detect (repeat), DiscontinuityType::Click, at, 4));

        auto impulse = base;
        impulse[static_cast<size_t> (at)] += 0.001f; // -60 dBFS
        const auto d = detect (impulse);
        CHECK (onlyEvent (d, DiscontinuityType::Click, at, 4));
        if (! d.events().empty())
            CHECK_NEAR (d.events()[0].levelDb, 20.0 * std::log10 (0.006), 1.0); // the 4th difference's peak: 6 x

        auto step = base;
        for (int i = at; i < kN; ++i)
            step[static_cast<size_t> (i)] += 0.003f; // -50 dBFS: under the DC-step threshold
        CHECK (onlyEvent (detect (step), DiscontinuityType::Click, at, 4));
    }

    // In broadband noise the residual is high: only a large break shows.
    auto noise = highPassed (pinkNoise (kN, 0.03f));
    noise[static_cast<size_t> (at)] += 0.001f;
    CHECK (detect (noise).total() == 0);
    noise[static_cast<size_t> (at)] += 0.3f;
    CHECK (onlyEvent (detect (noise), DiscontinuityType::Click, at, 4));
}

TEST_CASE ("Discontinuity detector: dropouts, non-finite runs and DC steps are their own events, edges not counted twice")
{
    const int at = 24011;
    auto x = tonal (kN);
    auto drop = x;
    std::fill (drop.begin() + at, drop.begin() + at + 256, 0.0f); // an underrun of 256 frames
    auto d = detect (drop);
    CHECK (onlyEvent (d, DiscontinuityType::Dropout, at, 0));
    if (! d.events().empty())
    {
        CHECK (d.events()[0].length == 256);
        CHECK_NEAR (d.events()[0].levelDb, -20.0, 6.0); // the programme's RMS before
    }
    // Shorter than 0.5 ms: a click (two: out and back), not a dropout.
    auto shortDrop = x;
    std::fill (shortDrop.begin() + at, shortDrop.begin() + at + 8, 0.0f);
    d = detect (shortDrop);
    CHECK (d.count (DiscontinuityType::Dropout) == 0 && d.count (DiscontinuityType::Click) >= 1);

    auto nan = x;
    std::fill (nan.begin() + at, nan.begin() + at + 3, std::numeric_limits<float>::quiet_NaN());
    nan[static_cast<size_t> (at + 5000)] = std::numeric_limits<float>::infinity();
    d = detect (nan);
    CHECK (d.count (DiscontinuityType::NonFinite) == 2 && d.total() == 2);
    if (d.events().size() == 2)
    {
        CHECK (d.events()[0].frame == at && d.events()[0].length == 3);
        CHECK (d.events()[1].frame == at + 5000 && d.events()[1].length == 1);
    }

    // A DC step of -26 dBFS, applied over 20 ms (no click): one DC step,
    // reported within dcStepWindowMs.
    auto dc = sine (100.0, kFs, 2 * kN, 0.5f);
    for (int i = at; i < 2 * kN; ++i)
        dc[static_cast<size_t> (i)] += static_cast<float> (0.05 * std::min (1.0, (i - at) / 960.0));
    d = detect (dc);
    CHECK (d.count (DiscontinuityType::DcStep) == 1 && d.total() == 1);
    if (! d.events().empty())
    {
        CHECK (d.events()[0].frame >= at && d.events()[0].frame <= at + 12000);
        CHECK (d.events()[0].levelDb >= -30.0f);
    }
    // The same step made abruptly is a click as well.
    for (int i = at; i < 2 * kN; ++i)
        dc[static_cast<size_t> (i)] = static_cast<float> (0.5 * std::sin (kTwoPi * 100.0 * i / kFs) + 0.05);
    d = detect (dc);
    CHECK (d.count (DiscontinuityType::DcStep) == 1 && d.count (DiscontinuityType::Click) == 1 && d.total() == 2);
}

TEST_CASE ("Discontinuity detector: block-size invariant, per channel, counts complete past maxReported, reset forgets")
{
    auto x = tonal (kN);
    for (int k = 0; k < 20; ++k)
        x[static_cast<size_t> (1000 + k * 2300)] += 0.01f;
    const auto a = detect (x, 1), b = detect (x, 37), c = detect (x, 4096);
    REQUIRE (a.count (DiscontinuityType::Click) == 20);
    CHECK (b.count (DiscontinuityType::Click) == 20 && c.count (DiscontinuityType::Click) == 20);
    for (size_t i = 0; i < a.events().size(); ++i)
        CHECK (a.events()[i].frame == c.events()[i].frame && a.events()[i].levelDb == c.events()[i].levelDb);

    DiscontinuitySettings s;
    s.maxReported = 5;
    const auto capped = detect (x, 512, s);
    CHECK (capped.count (DiscontinuityType::Click) == 20 && capped.events().size() == 5);

    // Two channels: a click on the right only.
    DiscontinuityDetector d;
    d.prepare (kFs, 2);
    const auto left = tonal (kN);
    auto right = left;
    right[30000] -= 0.01f;
    const float* ch[] = { left.data(), right.data() };
    d.process (ch, kN);
    d.finish();
    REQUIRE (d.total() == 1);
    CHECK (d.events()[0].channel == 1 && std::abs (d.events()[0].frame - 30000) <= 4);
    CHECK (d.framesSeen() == kN);
    d.reset();
    CHECK (d.total() == 0 && d.events().empty() && d.framesSeen() == 0);
}

TEST_CASE ("Discontinuity detector: waveform structure is not a click - a clipped buzzy voice recurs every period, a kink breaks the slope only; zipper noise at the block rate is")
{
    // A 150 Hz voice with 20 harmonics (1/k), hard-clipped at 0.2: a spike
    // at every clipped corner, once per period.
    std::vector<float> voice (static_cast<size_t> (kN));
    for (int i = 0; i < kN; ++i)
    {
        double v = 0.0;
        for (int k = 1; k <= 20; ++k)
            v += 0.3 / k * std::sin (kTwoPi * 150.0 * k * i / kFs);
        voice[static_cast<size_t> (i)] = static_cast<float> (std::clamp (v, -0.2, 0.2));
    }
    auto d = detect (voice);
    CHECK (d.total() == 0);
    CHECK (d.recurring() + d.kinks() > 0);

    // One change of slope (K = 0.002 per sample, decaying) on a 60 Hz tone:
    // its 4th difference peaks at 2 K = -48 dBFS, over the floor - a kink.
    // A step of the same spike (3 J = 2 K) is a click.
    const int at = 24011;
    auto kink = sine (60.0, kFs, kN, 0.3f), step = kink;
    for (int i = at; i < kN; ++i)
    {
        const double t = i - at;
        kink[static_cast<size_t> (i)] += static_cast<float> (0.002 * t * std::exp (-t / 50.0));
        step[static_cast<size_t> (i)] += static_cast<float> (0.004 / 3.0);
    }
    d = detect (kink);
    CHECK (d.total() == 0 && d.kinks() == 1);
    CHECK (onlyEvent (detect (step), DiscontinuityType::Click, at, 4));

    // Zipper: a 220 Hz tone whose gain steps +0.1 dB at every 512th sample
    // for 20 blocks. Told the block size, each step is a click; not told,
    // the steps recur and read as structure.
    auto zipper = sine (220.0, kFs, kN, 0.3f);
    for (int i = 0; i < kN; ++i)
    {
        const int steps = std::clamp ((i - 10240) / 512 + 1, 0, 20);
        zipper[static_cast<size_t> (i)] *= static_cast<float> (std::pow (10.0, 0.1 * steps / 20.0));
    }
    DiscontinuitySettings s;
    s.blockSize = 512;
    CHECK (detect (zipper, 512, s).count (DiscontinuityType::Click) >= 15);
    CHECK (detect (zipper).count (DiscontinuityType::Click) == 0);
}

TEST_CASE ("Discontinuity detector: with the band check on (--band-check), a sharp onset under a high cut is band-limited, not a click; a break after the high cut still is; off by default (E53)")
{
    // The soak's game bed (white noise through two 800 Hz one-poles, about
    // -45 dBFS) with 12 ticks (one-sample impulses of 0.01), through the
    // EQ's 10 kHz High Cut (12 dB/oct) as a soak row had it: the high cut
    // makes each tick a smooth band-limited pulse, but it also takes the
    // bed's residual down, so all 12 read as clicks, up to 43 dB over it
    // (the threshold is 24). With the band check on they are set aside as
    // band-limited (such a pulse's residual has about 10 % of its energy at
    // 3/8 fs and above; a break has 70 - 80 %). The same signal is also what
    // a break made AHEAD of the high cut looks like (an impulse in the
    // stream, then the EQ): the check cannot tell a sharp onset of
    // programme from such a break, and hides both - so it is off by default
    // (the factory Lo-fi Chill has this 10 kHz high cut, and the soak loads
    // factory presets).
    CHECK (DiscontinuitySettings {}.minTopBandShare == 0.0f);
    constexpr int n = kN;
    std::vector<float> bed (static_cast<size_t> (n));
    FastRandom rng (11);
    const double a = 1.0 - std::exp (-kTwoPi * 800.0 / kFs);
    double lp1 = 0.0, lp2 = 0.0;
    for (auto& v : bed)
    {
        lp1 += a * (rng.nextBipolar() - lp1);
        lp2 += a * (lp1 - lp2);
        v = static_cast<float> (0.02 * lp2);
    }
    auto ticks = bed;
    for (int k = 0; k < 12; ++k)
        ticks[static_cast<size_t> (2011 + k * 3803)] += 0.01f;
    const auto highCut = [] (std::vector<float> x) {
        ParametricEq eq;
        eq.prepare ({ kFs, n, 1 });
        EqBandParams band;
        band.enabled = true;
        band.type = EqBandType::HighCut;
        band.frequency = 10000.0f;
        band.slopeDbPerOct = 12;
        eq.setBand (0, band);
        eq.reset();
        float* ch[] = { x.data() };
        eq.process (AudioBlock (ch, 1, n));
        return x;
    };
    const auto cut = highCut (ticks);
    DiscontinuitySettings on;
    on.minTopBandShare = DiscontinuitySettings::kBandCheckShare;
    const auto off = detect (cut), checked = detect (cut, 512, on);
    float worstOff = 0.0f;
    for (const auto& e : off.events())
        worstOff = std::max (worstOff, e.overDb);
    std::printf ("    measured ticks under the 10 kHz high cut: %lld clicks with the check off, the default (largest %.1f dB over), %lld with it on "
                 "(%lld set aside as band-limited)\n",
                 static_cast<long long> (off.count (DiscontinuityType::Click)), static_cast<double> (worstOff),
                 static_cast<long long> (checked.count (DiscontinuityType::Click)), static_cast<long long> (checked.bandLimited()));
    CHECK (off.count (DiscontinuityType::Click) == 12);
    CHECK (off.bandLimited() == 0);
    CHECK (checked.total() == 0);
    CHECK (checked.bandLimited() == 12);
    // Without the high cut the ticks are one-sample impulses - breaks: all 12
    // read, with the check on as well.
    CHECK (detect (ticks, 512, on).count (DiscontinuityType::Click) == 12);

    // A break made after the high cut is broadband, however band-limited the
    // programme: a -60 dBFS impulse and a -50 dBFS step on the bed under the
    // high cut each read once, with the check on or off.
    constexpr int at = 24011;
    const auto bedCut = highCut (bed);
    CHECK (detect (bedCut, 512, on).total() == 0);
    auto impulse = bedCut;
    impulse[static_cast<size_t> (at)] += 0.001f;
    auto step = bedCut;
    for (int i = at; i < n; ++i)
        step[static_cast<size_t> (i)] += 0.003f;
    const std::vector<float>* breaks[] = { &impulse, &step };
    for (const auto* x : breaks)
        for (const auto& s : { DiscontinuitySettings {}, on })
        {
            const auto d = detect (*x, 512, s);
            CHECK (d.count (DiscontinuityType::Click) == 1);
            CHECK (std::any_of (d.events().begin(), d.events().end(), [] (const Discontinuity& e) { return std::abs (e.frame - at) <= 4; }));
        }
}

TEST_CASE ("Discontinuity detector: the band check reads only frames already seen, at short windows and a low rate too (E53 review)")
{
    // 8 kHz, windowMs 1, repeatMs 0.75: the look-ahead was guard + window =
    // 14 samples, but the band check reads the residual to 17 samples past
    // the centre, so its last three taps read ring slots not yet written -
    // the residual from ringSize (30) frames earlier. Here a full-scale
    // impulse sits exactly there (17 frames before a band-limited tick): its
    // broadband residual leaked into the tick's band check and made the tick
    // a click. prepare() now keeps the look-ahead at 17 or more.
    constexpr double fs = 8000.0;
    constexpr int n = 8000, at = 4001;
    DiscontinuitySettings s;
    s.windowMs = 1.0;
    s.repeatMs = 0.75;
    s.minTopBandShare = DiscontinuitySettings::kBandCheckShare;
    // A quiet 50 Hz bed (no exact zeros, so no dropout owns the impulse's
    // edges) and the tick, through the high cut.
    std::vector<float> x (static_cast<size_t> (n));
    for (int i = 0; i < n; ++i)
        x[static_cast<size_t> (i)] = static_cast<float> (0.01 * std::sin (kTwoPi * 50.0 * i / fs));
    x[static_cast<size_t> (at)] += 0.01f;
    {
        ParametricEq eq; // the 10 kHz high cut at 48 kHz, scaled to 8 kHz
        eq.prepare ({ fs, n, 1 });
        EqBandParams band;
        band.enabled = true;
        band.type = EqBandType::HighCut;
        band.frequency = static_cast<float> (10000.0 * fs / kFs);
        band.slopeDbPerOct = 12;
        eq.setBand (0, band);
        eq.reset();
        float* ch[] = { x.data() };
        eq.process (AudioBlock (ch, 1, n));
    }
    const auto run = [&s] (const std::vector<float>& signal) {
        DiscontinuityDetector d;
        d.prepare (8000.0, 1, s); // fs
        const float* ch[] = { signal.data() };
        d.process (ch, static_cast<int> (signal.size()));
        d.finish();
        return d;
    };
    const auto clicksNear = [] (const DiscontinuityDetector& d, int64_t frame) {
        return std::count_if (d.events().begin(), d.events().end(),
                              [frame] (const Discontinuity& e) { return e.type == DiscontinuityType::Click && std::abs (e.frame - frame) <= 4; });
    };
    const auto alone = run (x);
    auto withImpulse = x;
    withImpulse[static_cast<size_t> (at - 17)] += 0.9f;
    const auto both = run (withImpulse);
    std::printf ("    measured band-limited tick at 8 kHz: alone %lld click(s) near it, %lld band-limited; with a full-scale impulse 17 frames before it "
                 "%lld click(s) near the tick, %lld near the impulse, %lld band-limited\n",
                 static_cast<long long> (clicksNear (alone, at)), static_cast<long long> (alone.bandLimited()), static_cast<long long> (clicksNear (both, at)),
                 static_cast<long long> (clicksNear (both, at - 17)), static_cast<long long> (both.bandLimited()));
    CHECK (clicksNear (alone, at) == 0);
    CHECK (alone.bandLimited() >= 1);
    CHECK (clicksNear (both, at - 17) == 1); // the impulse itself is a break
    CHECK (clicksNear (both, at) == 0);      // the tick is still band-limited
    CHECK (both.bandLimited() == alone.bandLimited());
}

// ===========================================================================
// Soak (tools/flubsound-cli/Soak.h)
// ===========================================================================
namespace
{
std::vector<float> defaults()
{
    std::vector<float> v (static_cast<size_t> (param::kNumParams));
    for (int id = 0; id < param::kNumParams; ++id)
        v[static_cast<size_t> (id)] = param::layout()[static_cast<size_t> (id)].defaultValue;
    return v;
}

/** The factory presets, as `flubsound-cli soak` loads them. */
void addFactoryPresets (SoakSettings& s)
{
    for (const char* name : { "Flubsound Signature", "Competitive FPS", "Punchy Pop", "Late Night", "Lo-Fi Chill" })
    {
        CliOptions o;
        std::string error;
        REQUIRE (parseCommandLine ({ "soak", "--preset", name }, o, error));
        o.render.presetDir = FLUB_PRESET_DIR;
        ResolvedParameters p;
        REQUIRE (buildParameters (o.render, p, error));
        s.presets.push_back (p.values);
        s.presetNames.push_back (name);
    }
}
} // namespace

TEST_CASE ("Soak: the programme is deterministic, stays under full scale, and reads clean to the detector (its own self-check)")
{
    SoakProgramme a (kFs, 7), b (kFs, 7), c (kFs, 8);
    const int n = static_cast<int> (SoakProgramme::kSceneSeconds * kFs * 5); // one cycle of the five scenes
    std::vector<float> al (static_cast<size_t> (n)), ar (al), bl (al), br (al), cl (al), cr (al);
    a.render (al.data(), ar.data(), n);
    for (int pos = 0; pos < n; pos += 480) // another block size: the same stream
        b.render (bl.data() + pos, br.data() + pos, std::min (480, n - pos));
    c.render (cl.data(), cr.data(), n);
    CHECK (al == bl && ar == br);
    CHECK (al != cl);
    float peak = 0.0f;
    for (int i = 0; i < n; ++i)
        peak = std::max ({ peak, std::abs (al[static_cast<size_t> (i)]), std::abs (ar[static_cast<size_t> (i)]) });
    CHECK (peak < 0.891f); // -1 dBFS
    CHECK (peak > 0.3f);
    // The fade scene (24 .. 30 s) fades out over 26.9 .. 27.0 s and holds
    // digital silence until 28.0 s.
    const auto silentFrom = static_cast<size_t> (27.01 * kFs), silentTo = static_cast<size_t> (27.99 * kFs);
    CHECK (std::all_of (al.begin() + static_cast<std::ptrdiff_t> (silentFrom), al.begin() + static_cast<std::ptrdiff_t> (silentTo), [] (float v) { return v == 0.0f; }));
    DiscontinuityDetector d;
    d.prepare (kFs, 2);
    const float* ch[] = { al.data(), ar.data() };
    d.process (ch, n);
    d.finish();
    CHECK (d.total() == 0);
}

TEST_CASE ("Soak: the programme is the same for a seed on every compiler - its random draws do not depend on the order a call's arguments are evaluated in (E53 review)")
{
    // Until 2026-10-08 the chord notes (`pan (add (...), uniform (...))`)
    // and the syllables (two uniform() arguments of one add()) drew their
    // random numbers in the order the compiler evaluated a call's arguments
    // in: clang left to right, MSVC and gcc right to left, so clang rendered
    // another programme for the same seed (the bypassed Loud scene at +10 dB:
    // -10.987 LUFS on the clang legs, -11.102 on MSVC). Each scene's RMS per
    // channel against the values MSVC 19.51 renders (MSVC's order; with
    // clang's order emulated on MSVC every scene but the game scene, which
    // has no chords or syllables, moves by 0.06 - 0.32 dB): only the maths
    // library's last bits may differ between platforms.
    static constexpr double kMsvcRmsDb[5][2] = { { -23.365270, -23.567822 }, { -29.539609, -30.013380 }, { -29.895055, -29.895055 },
                                                 { -19.451604, -19.658598 }, { -30.163235, -30.208445 } };
    SoakProgramme programme (kFs, 7);
    const int scene = static_cast<int> (SoakProgramme::kSceneSeconds * kFs);
    std::vector<float> l (static_cast<size_t> (scene)), r (l);
    double worst = 0.0;
    for (int k = 0; k < 5; ++k)
    {
        programme.render (l.data(), r.data(), scene);
        const float* sides[] = { l.data(), r.data() };
        for (int c = 0; c < 2; ++c)
        {
            double sum = 0.0;
            for (int i = 0; i < scene; ++i)
                sum += static_cast<double> (sides[c][i]) * static_cast<double> (sides[c][i]);
            const double db = 10.0 * std::log10 (std::max (sum / scene, 1.0e-30));
            std::printf ("    measured scene %d, channel %d: %.6f dB RMS (MSVC %.6f)\n", k, c, db, kMsvcRmsDb[k][c]);
            worst = std::max (worst, std::abs (db - kMsvcRmsDb[k][c]));
        }
    }
    std::printf ("    measured largest difference from MSVC's programme: %.2e dB\n", worst);
    CHECK (worst < 1.0e-3);
}

TEST_CASE ("Soak: 10 s of the chain under user automation (E53 CI soak): no click, dropout, NaN or DC step")
{
    SoakSettings s;
    s.seconds = 10.0;
    s.seed = 1;
    addFactoryPresets (s);
    SoakReport r;
    std::string error;
    REQUIRE (soakChain (defaults(), s, r, error));
    CHECK (r.frames == 480000);
    CHECK (r.actions >= 25 && r.actions <= 60); // one per 250 ms +- 50 %
    CHECK (r.inputTotal() == 0);
    CHECK (r.output[static_cast<size_t> (DiscontinuityType::Dropout)] == 0);
    CHECK (r.output[static_cast<size_t> (DiscontinuityType::NonFinite)] == 0);
    CHECK (r.output[static_cast<size_t> (DiscontinuityType::DcStep)] == 0);
    CHECK (r.outputPeakDbfs <= -0.9f); // the ceiling (-1 dBTP) holds through every action
    // docs/11 E53 Done-when: 0 discontinuities. Every click this soak found
    // was the global bypass engaging (about 1.4 ms after "bypass -> on"),
    // fixed in ProcessingChain step 7 (see the KnownGap closed case below).
    CHECK (r.output[static_cast<size_t> (DiscontinuityType::Click)] == 0);
    CHECK (r.detections.empty());
}

TEST_CASE ("Soak: a 1-sample skip, a 256-frame dropout and a NaN injected into the output stream are each flagged once, where they are")
{
    SoakSettings s;
    s.seconds = 3.0;
    s.automation = SoakAutomation::Off;
    const int64_t skipAt = 53768, dropAt = 90007, nanAt = 120003; // 1.12 / 1.88 / 2.5 s: the music scene
    std::array<float, 2> previous {};
    s.inject = [&] (int64_t start, float* const* out, int n) {
        for (int c = 0; c < 2; ++c)
            for (int i = 0; i < n; ++i)
            {
                const int64_t f = start + i;
                // Skip: everything before skipAt is one sample late, so sample
                // skipAt - 1 never appears.
                const float v = out[c][i];
                if (f < skipAt)
                {
                    out[c][i] = previous[static_cast<size_t> (c)];
                    previous[static_cast<size_t> (c)] = v;
                }
                if (f >= dropAt && f < dropAt + 256)
                    out[c][i] = 0.0f;
                if (f == nanAt && c == 0)
                    out[c][i] = std::numeric_limits<float>::quiet_NaN();
            }
    };
    SoakReport r;
    std::string error;
    REQUIRE (soakChain (defaults(), s, r, error));
    CHECK (r.inputTotal() == 0);
    CHECK (r.output[static_cast<size_t> (DiscontinuityType::Click)] == 2); // the skip, on both channels
    CHECK (r.output[static_cast<size_t> (DiscontinuityType::Dropout)] == 2);
    CHECK (r.output[static_cast<size_t> (DiscontinuityType::NonFinite)] == 1);
    CHECK (r.output[static_cast<size_t> (DiscontinuityType::DcStep)] == 0);
    for (const auto& d : r.detections)
    {
        CHECK (! d.bypassed);
        if (d.event.type == DiscontinuityType::Click)
            CHECK (std::abs (d.event.frame - skipAt) <= 4);
        if (d.event.type == DiscontinuityType::Dropout)
            CHECK (d.event.frame == dropAt && d.event.length == 256);
        if (d.event.type == DiscontinuityType::NonFinite)
            CHECK (d.event.frame == nanAt && d.event.channel == 0);
    }
    const auto injected = soakToJson (r);
    REQUIRE (! injected["detections"].asArray().empty());
    CHECK (injected["detections"].asArray().front()["bypassed"].isBool());
    CHECK (! injected["detections"].asArray().front()["bypassed"].asBool (true));

    // The same run without the injections is clean, and its JSON says so.
    s.inject = {};
    REQUIRE (soakChain (defaults(), s, r, error));
    CHECK (r.outputTotal() == 0);
    const auto j = soakToJson (r);
    CHECK (j["output"]["total"].asNumber() == 0.0);
    CHECK (j["automation"].asString() == "off");
    CHECK (j["detections"].asArray().empty());
    CHECK (formatSoak (r).find ("no discontinuities") != std::string::npos);
}

TEST_CASE ("KnownGap: a 1-sample skip in the chain's music output is flagged at 11 of 32 places (the others sit where the waveform barely moves)")
{
    // 6 s of the soak's music scene through the defaults, captured, then 32
    // skips 7919 frames apart. A skip is a break of one sample's worth of
    // slope: where the programme barely moves (a bass wave near its peak)
    // that is under the -50 dBFS floor, or a change of slope only.
    SoakSettings s;
    s.seconds = 6.0;
    s.automation = SoakAutomation::Off;
    std::vector<float> left;
    s.inject = [&left] (int64_t, float* const* out, int n) { left.insert (left.end(), out[0], out[0] + n); };
    SoakReport r;
    std::string error;
    REQUIRE (soakChain (defaults(), s, r, error));
    REQUIRE (left.size() == 288000);
    CHECK (detect (left).total() == 0);
    int flagged = 0, injected = 0;
    for (int64_t at = 275500; at >= 30011; at -= 7919, ++injected) // from the end, so earlier positions stay put
        left.erase (left.begin() + static_cast<std::ptrdiff_t> (at));
    const auto d = detect (left);
    for (int k = 0; k < injected; ++k)
    {
        const int64_t at = 30011 + 7919 * k - k; // where skip k sits once the k before it are gone
        flagged += std::any_of (d.events().begin(), d.events().end(), [at] (const Discontinuity& e) { return std::abs (e.frame - at) <= 4; }) ? 1 : 0;
    }
    CHECK (injected == 32);
    CHECK (d.total() == flagged); // nothing else
    // KNOWN_GAP: target every skip per docs/11 E53 Done-when ("an injected
    // 1-sample skip is flagged"); a phase-locked tone predictor (E53's
    // real-time soak) sees the skip wherever it falls.
    CHECK (flagged >= 11); // 11 today
}

TEST_CASE ("KnownGap closed: engaging the global bypass is click-free - the crossfade waits for the dry path's true-peak limiter (E53 soak finding)")
{
    // A 110 Hz tone at -10 dBFS through the defaults; bypass on (or off) at
    // block 100. The dry reference passes a true-peak limiter that runs only
    // while bypass is engaged (ProcessingChain step 7): started cold it
    // outputs silence for its latency (67 samples). The crossfade used to
    // start at once, so the dry path entered it as a step of ~4.7 % of the
    // dry signal (one click, -37.8 dB, 68 samples in); it now waits for the
    // limiter's latency.
    const auto run = [] (bool engage) {
        auto store = std::make_unique<param::ParameterStore>();
        store->setActiveBank (param::Bank::A);
        if (! engage)
            store->set (param::BypassAll, 1.0f);
        auto chain = std::make_unique<ProcessingChain> (*store);
        chain->prepare ({ kFs, 512, 2 });
        AudioBuffer io (2, 512);
        io.clear();
        chain->process (io.block (2, 512));
        chain->reset();
        std::vector<float> out;
        for (int blk = 0; blk < 200; ++blk)
        {
            if (blk == 100)
                store->set (param::BypassAll, engage ? 1.0f : 0.0f);
            for (int i = 0; i < 512; ++i)
                io.channel (0)[i] = io.channel (1)[i] = static_cast<float> (0.3 * std::sin (kTwoPi * 110.0 * (blk * 512 + i) / kFs));
            chain->process (io.block (2, 512));
            out.insert (out.end(), io.channel (0), io.channel (0) + 512);
        }
        return detect (out);
    };
    CHECK (run (true).total() == 0);  // engaging (was one click)
    CHECK (run (false).total() == 0); // disengaging
}

namespace
{
/** Clicks the detector reads in one 6 s scene of the soak's programme (seed
    6: Music 0 - 6 s, Game 6 - 12, Speech 12 - 18, Loud 18 - 24) through the
    plain defaults with only Boost and Macro 1 set (Music mode unless
    `gaming`). The chain starts cold at the scene, so its first 50 ms are not
    judged. */
int sceneClicks (double sceneStart, float boost, float macro1, float& worstOverDb, bool gaming = false)
{
    auto store = std::make_unique<param::ParameterStore>();
    if (gaming)
        store->set (param::Mode, static_cast<float> (param::ModeValue::Gaming));
    store->set (param::BoostIntensity, boost);
    store->set (param::Macro1, macro1);
    auto chain = std::make_unique<ProcessingChain> (*store);
    chain->prepare ({ kFs, 512, 2 });
    SoakProgramme programme (kFs, 6);
    const int skip = static_cast<int> (sceneStart * kFs), n = static_cast<int> (6.0 * kFs);
    AudioBuffer io (2, 512);
    for (int pos = 0; pos < skip; pos += 512)
        programme.render (io.channel (0), io.channel (1), std::min (512, skip - pos));
    DiscontinuityDetector d;
    d.prepare (kFs, 2);
    for (int pos = 0; pos < n; pos += 512)
    {
        const int len = std::min (512, n - pos);
        programme.render (io.channel (0), io.channel (1), len);
        chain->process (io.block (2, len));
        const float* ch[] = { io.channel (0), io.channel (1) };
        d.process (ch, len);
    }
    d.finish();
    int count = 0;
    worstOverDb = 0.0f;
    for (const auto& e : d.events())
        if (e.type == DiscontinuityType::Click && e.frame >= static_cast<int64_t> (0.05 * kFs))
        {
            ++count;
            worstOverDb = std::max (worstOverDb, e.overDb);
        }
    return count;
}
} // namespace

namespace
{
/** The soak programme's Loud scene (seed 6, 18 - 24 s), rendered once. */
const std::array<std::vector<float>, 2>& loudScene()
{
    static const std::array<std::vector<float>, 2> scene = [] {
        SoakProgramme programme (kFs, 6);
        const int skip = static_cast<int> (18.0 * kFs), n = static_cast<int> (6.0 * kFs);
        std::array<std::vector<float>, 2> s { std::vector<float> (static_cast<size_t> (n)), std::vector<float> (static_cast<size_t> (n)) };
        std::vector<float> a (512), b (512);
        for (int pos = 0; pos < skip; pos += 512)
            programme.render (a.data(), b.data(), std::min (512, skip - pos));
        for (int pos = 0; pos < n; pos += 512)
            programme.render (s[0].data() + pos, s[1].data() + pos, std::min (512, n - pos));
        return s;
    }();
    return scene;
}

/** Clicks in the Loud scene through the plain defaults with the global
    bypass engaged and the input gain at `inputGainDb` (the chain starts cold
    at the scene; its first 50 ms are not judged), and the output's
    integrated loudness; `smoothTakeover` false builds the bypass reference's
    limiter as it was before the fix (ProcessingChain::
    setBypassReferenceSmoothTakeoverForTests). */
int bypassedLoudClicks (float inputGainDb, bool smoothTakeover, float& worstOverDb, float& lufs)
{
    auto store = std::make_unique<param::ParameterStore>();
    store->set (param::BypassAll, 1.0f);
    store->set (param::InputGainDb, inputGainDb);
    auto chain = std::make_unique<ProcessingChain> (*store);
    chain->setBypassReferenceSmoothTakeoverForTests (smoothTakeover);
    chain->prepare ({ kFs, 512, 2 });
    const auto& scene = loudScene();
    const int n = static_cast<int> (scene[0].size());
    AudioBuffer io (2, 512);
    DiscontinuityDetector d;
    DiscontinuitySettings settings;
    settings.blockSize = 512;
    d.prepare (kFs, 2, settings);
    LoudnessMeter meter;
    meter.prepare (kFs, 2);
    for (int pos = 0; pos < n; pos += 512)
    {
        const int len = std::min (512, n - pos);
        for (int c = 0; c < 2; ++c)
            std::copy_n (scene[static_cast<size_t> (c)].data() + pos, len, io.channel (c));
        chain->process (io.block (2, len));
        const float* ch[] = { io.channel (0), io.channel (1) };
        d.process (ch, len);
        meter.process (io.block (2, len));
    }
    d.finish();
    int count = 0;
    worstOverDb = 0.0f;
    for (const auto& e : d.events())
        if (e.type == DiscontinuityType::Click && e.frame >= static_cast<int64_t> (0.05 * kFs))
        {
            ++count;
            worstOverDb = std::max (worstOverDb, e.overDb);
        }
    lufs = meter.getIntegratedLufs();
    return count;
}

void checkBypassedLoud (float inputGainDb)
{
    // The chain rendered twice, the bypass reference's limiter without and
    // with its smooth take-over: the clicks before -> after and the
    // take-over's own effect on loudness, measured on every compiler (MSVC
    // 19.51, 2026-10-08: 7 / 12 / 9 -> 0 clicks; -11.101 -> -11.102,
    // -10.336 -> -10.337, -10.497 -> -10.499 LUFS at +10 / +16 / +22 dB).
    float worstBefore = 0.0f, lufsBefore = 0.0f, worst = 0.0f, lufs = 0.0f;
    const int before = bypassedLoudClicks (inputGainDb, false, worstBefore, lufsBefore);
    const int clicks = bypassedLoudClicks (inputGainDb, true, worst, lufs);
    std::printf ("    measured clicks in the Loud scene, bypass on, input +%.0f dB: %d -> %d with the smooth take-over (largest %.1f -> %.1f dB over); "
                 "integrated %.3f -> %.3f LUFS\n",
                 static_cast<double> (inputGainDb), before, clicks, static_cast<double> (worstBefore), static_cast<double> (worst),
                 static_cast<double> (lufsBefore), static_cast<double> (lufs));
    CHECK (before >= 1); // the gap this closes is still there without the fix
    CHECK (clicks == 0);
    CHECK_NEAR (lufs, lufsBefore, 0.02); // the reference's loudness is unchanged
}
} // namespace

// docs/11 E53 class (c): the fuzz and user rows clicked while the global
// bypass was engaged and the automation had set input.gain to +9 .. +22 dB.
// The bypass reference's true-peak limiter then works 6 - 12 dB deep, and
// where an attack ramp took over from a gain still releasing from the last
// peak (g = min (ramp, release)), or the program envelope from the gain, the
// gain cornered within a sample. The reference limiter now releases ahead of
// its attack smoothing (LimiterEnvelope::smoothTakeover), so its gain has no
// corners; nothing changes with the bypass off (the limiter runs only while
// it is engaged). Each case renders the chain without the fix (the clicks,
// all at those corners) and with it.
TEST_CASE ("KnownGap closed: the bypass reference at +10 dB input gain reads no clicks in the soak's Loud scene - its limiter's attack takes over from a release without a corner (E53 class (c))")
{
    checkBypassedLoud (10.0f);
}

TEST_CASE ("KnownGap closed: the bypass reference at +16 dB input gain reads no clicks in the soak's Loud scene (E53 class (c))")
{
    checkBypassedLoud (16.0f);
}

TEST_CASE ("KnownGap closed: the bypass reference at +22 dB input gain reads no clicks in the soak's Loud scene (E53 class (c))")
{
    checkBypassedLoud (22.0f);
}

TEST_CASE ("KnownGap: Punch 53 % with Boost 66 % reads as clicks on the soak's speech voice - Clarity's onset lift into the maximizer (E53 fuzz triage; speech ticks at medium Boost accepted by the owner, 2026-10-06)")
{
    // docs/11 E53 (fuzz row triage): 5 of the fuzz row's 6 clicks, and 4 of
    // the user rows' 10, are the processing's own sound with no parameter
    // moving: Clarity's high-band onset lift (Punch) on syllable and kick
    // onsets going into the maximizer that Boost drives. The soak's Speech
    // scene (12 - 18 s of seed 6) through the plain defaults with only those
    // two macros set. Both macros are needed: either at 0 reads clean.
    const auto clicks = [] (float boost, float punch, float& worstOverDb) { return sceneClicks (12.0, boost, punch, worstOverDb); };
    float overOn = 0.0f, overNoPunch = 0.0f, overNoBoost = 0.0f;
    const int on = clicks (0.66f, 0.53f, overOn), noPunch = clicks (0.66f, 0.0f, overNoPunch), noBoost = clicks (0.0f, 0.53f, overNoBoost);
    std::printf ("    measured clicks in the Speech scene: Boost 66 + Punch 53 %d (largest %.1f dB over), Punch 0 %d, Boost 0 %d\n", on, overOn, noPunch, noBoost);
    // KNOWN_GAP, accepted by the owner (2026-10-06): speech ticks at medium
    // Boost (45 - 60 %) stay. Since Punch's attack rows fade out from Boost
    // 60 to 70 % (MacroMap::punchHighBoostScale) they are at 35 % here:
    // 8 -> 4 clicks (largest 38.8 -> 38.5 dB over).
    CHECK (on > 0);
    CHECK (noPunch == 0);
    CHECK (noBoost == 0);
}

TEST_CASE ("KnownGap closed: Music Punch at high Boost - the soak's Music scene reads no clicks at Boost 100 + Punch 100 or Boost 72 + Punch 77 (E04 / E53, owner decision 2026-10-06)")
{
    // The owner heard Punch's onset lift tick at Boost 100 + Punch 100 on
    // music (Boost 40 + Punch 100 sounds right). Punch's attack rows now fade
    // out from Boost 60 to 70 % (MacroMap::punchHighBoostScale). Before
    // (the rows unscaled): 4 clicks at Boost 100 + Punch 100 (largest 54.3 dB
    // over), 2 at Boost 72 + Punch 77 (54.4 dB); Punch 0 read 0 at both.
    // From Boost 70 % Punch's attack rows add nothing, so Boost 100 + Punch
    // 100 reads what Boost 100 alone reads: on Windows / MSVC 0, on Linux and
    // macOS 2 (the maximizer's own gain at full drive; the detector's verdict
    // on it differs by a hair between compilers), never Punch's. Since
    // docs/13 S06 (Boost's onset lift skips the beats of the chords) MSVC
    // reads 2 at Boost 100 as well, 0 at 40 - 95 %.
    float worst100 = 0.0f, worst72 = 0.0f, worstAlone = 0.0f;
    const int at100 = sceneClicks (0.0, 1.0f, 1.0f, worst100), at72 = sceneClicks (0.0, 0.72f, 0.77f, worst72);
    const int alone = sceneClicks (0.0, 1.0f, 0.0f, worstAlone);
    std::printf ("    measured clicks in the Music scene: Boost 100 + Punch 100 %d (before 4), Boost 100 alone %d, Boost 72 + Punch 77 %d (before 2)\n", at100, alone, at72);
    CHECK (at100 == alone);
    CHECK (at72 == 0);
}

TEST_CASE ("KnownGap: Music Punch at high Boost - the soak's Loud scene reads no clicks from Punch at Boost 72 + Punch 77; from Boost 75 % Boost alone reads clicks there (E04 / E53, owner decision 2026-10-06)")
{
    // The Loud scene (18 - 24 s) drives the maximizer to the ceiling. Before
    // (Punch's attack rows unscaled): 9 clicks at Boost 72 + Punch 77, 3 at
    // Boost 100 + Punch 100; Punch 0 read 0 at Boost 72. From Boost 70 %
    // Punch's attack rows add nothing, so Boost 100 + Punch 100 reads what
    // Boost 100 alone reads.
    float worst72 = 0.0f, worst100 = 0.0f, worstAlone = 0.0f;
    const int at72 = sceneClicks (18.0, 0.72f, 0.77f, worst72), at100 = sceneClicks (18.0, 1.0f, 1.0f, worst100);
    const int alone = sceneClicks (18.0, 1.0f, 0.0f, worstAlone);
    std::printf ("    measured clicks in the Loud scene: Boost 72 + Punch 77 %d (before 9), Boost 100 + Punch 100 %d (before 3), Boost 100 alone %d (largest %.1f dB over)\n",
                 at72, at100, alone, worstAlone);
    CHECK (at72 == 0);
    CHECK (at100 == alone);
    // KNOWN_GAP (left by the owner, 2026-10-06): on Windows / MSVC Boost alone
    // reads clicks in this scene from 75 % (Boost 75 / 80 / 85 / 92 / 100:
    // 2 / 5 / 1 / 2 / 3; since docs/13 S06, Boost 75 / 80 / 85 / 90 / 95 /
    // 100: 2 / 5 / 1 / 2 / 6 / 3 -> 3 / 2 / 0 / 2 / 1 / 2), the maximizer's
    // gain on the scene's onsets at full drive; on Linux and macOS this scene
    // reads 0 at Boost 100 (the detector's verdict differs by a hair between
    // compilers), so the count is printed, not pinned.
}
