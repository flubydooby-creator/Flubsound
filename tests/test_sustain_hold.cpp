// docs/13 S11: the bass protection holds a steady withdrawal on sustained bass.
//
// SustainHold on its own (levels in, levels out), then the bass engine with it:
// intervals beating from 4 to 25 Hz, single hits and notes against the detector
// as it was before (followed to the bit), the recovery after a chord, kicks
// with bass lines, the cap, rates and block sizes, split protection.
#include "TestFramework.h"
#include "TestSignals.h"

#include "flub/dsp/BassEngine.h"
#include "flub/dsp/SustainHold.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <functional>
#include <limits>
#include <vector>

using namespace flub;
using namespace flubtest;

namespace
{
constexpr double kTick = 3000.0;     // control ticks per second at 48 kHz
constexpr double kFall = 57.9;       // dB per second: a 150 ms release
constexpr float kFloorDb = -160.0f;

int ticks (double ms) { return static_cast<int> (std::lround (ms * 0.001 * kTick)); }

/** Runs a level (dB) through a fresh hold. */
std::vector<float> held (const std::vector<float>& level, double rate = kTick)
{
    SustainHold h;
    h.prepare (rate, kFall);
    std::vector<float> out;
    out.reserve (level.size());
    for (const float v : level)
        out.push_back (h.process (v));
    return out;
}

std::vector<float> levelOf (double seconds, const std::function<double (double)>& f, double rate = kTick)
{
    std::vector<float> v (static_cast<size_t> (seconds * rate));
    for (size_t i = 0; i < v.size(); ++i)
        v[i] = std::max (kFloorDb, static_cast<float> (f (static_cast<double> (i) / rate)));
    return v;
}

/** A detector level that beats at `hz` between `top` and `top` - `dip` dB. */
double beat (double t, double hz, double top, double dip) { return top - 0.5 * dip * (1.0 - std::cos (kTwoPi * hz * t)); }

double rangeOf (const std::vector<float>& v, size_t from, size_t to)
{
    const auto [lo, hi] = std::minmax_element (v.begin() + static_cast<std::ptrdiff_t> (from), v.begin() + static_cast<std::ptrdiff_t> (to));
    return static_cast<double> (*hi - *lo);
}
} // namespace

TEST_CASE ("SustainHold: a hit, a decaying note, a slow swell and kicks 400 ms apart pass to the bit")
{
    const auto fallingFrom = [] (double t, double top, double rate) { return t < 0.0 ? -160.0 : top - rate * t; };
    struct Row
    {
        const char* what;
        std::function<double (double)> level;
    };
    const Row rows[] = {
        { "one hit, 58 dB/s", [&] (double t) { return fallingFrom (t - 0.5, -3.0, 58.0); } },
        { "a note decaying at 14 dB/s", [&] (double t) { return fallingFrom (t - 0.5, -3.0, 14.0); } },
        { "a note that stops", [] (double t) { return t < 0.5 ? -160.0 : t < 2.0 ? -6.0 : -6.0 - 58.0 * (t - 2.0); } },
        { "a 0.4 Hz swell", [] (double t) { return beat (t, 0.4, -6.0, 20.0); } },
        { "a 2.5 Hz swell", [] (double t) { return beat (t, 2.5, -6.0, 20.0); } },
        { "kicks 400 ms apart", [&] (double t) { return fallingFrom (std::fmod (t, 0.4), -4.0, 58.0); } },
        { "kicks 400 ms apart over a steady bass 6 dB lower", [&] (double t) { return std::max (-10.0, fallingFrom (std::fmod (t, 0.4), -4.0, 58.0)); } },
    };
    for (const auto& row : rows)
    {
        const auto level = levelOf (6.0, row.level);
        const auto out = held (level);
        size_t different = 0;
        for (size_t i = 0; i < level.size(); ++i)
            different += out[i] == level[i] ? 0u : 1u;
        std::printf ("    measured %s: %zu of %zu ticks differ from the detector\n", row.what, different, level.size());
        CHECK (different == 0);
    }
}

TEST_CASE ("SustainHold: a beat from 4 to 25 Hz is followed for one dip, then the level holds at its peaks")
{
    for (const double hz : { 4.0, 5.0, 6.0, 8.0, 10.0, 13.0, 16.0, 20.0, 25.0 })
        for (const double dip : { 0.2, 1.0, 6.0, 20.0 })
        {
            const auto level = levelOf (4.0, [&] (double t) { return beat (t, hz, -6.0, dip); });
            const auto out = held (level);
            // The first peak that comes back is one period in; its turn is
            // seen a few ticks later, then nothing moves.
            const size_t from = static_cast<size_t> (1.25 / hz * kTick);
            const double range = rangeOf (out, from, out.size());
            CHECK_LE (range, 0.1);
            CHECK_LE (rangeOf (out, out.size() / 2, out.size()), 0.01);
            CHECK_NEAR (out.back(), -6.0, 0.05);
            for (size_t i = 0; i < out.size(); ++i)
                if (! (out[i] >= level[i]))
                {
                    CHECK (out[i] >= level[i]);
                    break;
                }
        }
}

TEST_CASE ("SustainHold: peaks that vary by 0.3 dB do not move the held level, a chord that decays or steps down takes it along")
{
    // 13 Hz beats whose peaks alternate between -6.0 and -6.3 dB in an
    // irregular pattern (the tones' phases at the crest).
    const auto varied = held (levelOf (4.0, [] (double t) {
        const int k = static_cast<int> (t * 13.0 + 0.5);
        return beat (t, 13.0, -6.0 - 0.15 * (k * 7 % 3), 8.0);
    }));
    const double range = rangeOf (varied, varied.size() / 2, varied.size());
    std::printf ("    measured 13 Hz beats, peaks varying by 0.3 dB: the held level moves %.3f dB\n", range);
    CHECK_LE (range, 0.03);

    // A chord decaying at 6 dB/s: the held level follows its peaks, at most 1.5 dB behind.
    const auto level = levelOf (4.0, [] (double t) { return beat (t, 13.0, -6.0, 8.0) - 6.0 * t; });
    const auto decaying = held (level);
    double behind = 0.0;
    for (size_t i = static_cast<size_t> (kTick); i < level.size(); ++i)
        behind = std::max (behind, static_cast<double> (decaying[i]) - (-6.0 - 6.0 * static_cast<double> (i) / kTick));
    std::printf ("    measured a chord decaying at 6 dB/s: the held level is at most %.2f dB over its peaks\n", behind);
    CHECK_LE (behind, 1.96); // the reach, 1.5 dB, + 0.46 dB from peak to peak
    // 1 dB down: most of the way in a second.
    const auto step = held (levelOf (4.0, [] (double t) { return beat (t, 13.0, t < 2.0 ? -6.0 : -7.0, 8.0); }));
    CHECK_NEAR (step[static_cast<size_t> (1.9 * kTick)], -6.0, 0.02);
    CHECK_LE (step[static_cast<size_t> (3.2 * kTick)], -6.6);
}

TEST_CASE ("SustainHold: the hold ends one peak spacing + 1/8 after the last peak, a louder peak ends it at once, NaN and inf leave no trace")
{
    for (const double hz : { 4.0, 13.0, 25.0 })
    {
        // The last peak at 2 s, then silence at the detector's release.
        const double stop = std::round (2.0 * hz) / hz;
        const auto level = levelOf (4.0, [&] (double t) { return t <= stop ? beat (t, hz, -6.0, 6.0) : -6.0 - kFall * (t - stop); });
        const auto out = held (level);
        const auto when = [&] (const std::vector<float>& v, float db) {
            size_t i = v.size();
            while (i > 0 && v[i - 1] < db)
                --i;
            return (static_cast<double> (i) / kTick - stop) * 1000.0;
        };
        const double before = when (level, -12.0f), after = when (out, -12.0f), spacing = 1000.0 / hz;
        std::printf ("    measured %.0f Hz beats stop: 6 dB down after %.0f ms (the detector: %.0f ms)\n", hz, after, before);
        CHECK_GE (after - before, spacing);                   // the next peak would still have been held
        CHECK_LE (after - before, spacing * 1.125 + 85.0);    // + the soft start of the release
    }

    // A hit 6 dB over the held chord: followed to the bit, up and down.
    {
        const auto level = levelOf (3.0, [] (double t) {
            const double chord = t < 1.5 ? beat (t, 13.0, -12.0, 6.0) : -160.0;
            return t < 1.5 ? chord : -4.0 - 58.0 * (t - 1.5);
        });
        const auto out = held (level);
        size_t different = 0;
        for (size_t i = static_cast<size_t> (1.5 * kTick) + 1; i < level.size(); ++i)
            different += out[i] == level[i] ? 0u : 1u;
        CHECK (different == 0);
    }

    // Non-finite levels leave nothing behind for longer than the hold's reach
    // in time; after a reset the hold is as new.
    SustainHold h;
    h.prepare (kTick, kFall);
    const auto level = levelOf (1.0, [] (double t) { return beat (t, 13.0, -6.0, 6.0); });
    for (const float v : level)
        h.process (v);
    CHECK (h.isHolding());
    for (const float v : { std::numeric_limits<float>::quiet_NaN(), std::numeric_limits<float>::infinity(), -std::numeric_limits<float>::infinity() })
    {
        h.process (v);
        std::vector<float> after;
        for (const float l : level)
            after.push_back (h.process (l));
        const size_t from = static_cast<size_t> (0.6 * kTick);
        CHECK (std::all_of (after.begin(), after.end(), [] (float l) { return std::isfinite (l); }));
        CHECK_LE (rangeOf (after, from, after.size()), 0.1);
        CHECK_NEAR (after.back(), -6.0, 0.05);
    }
    h.reset();
    CHECK (! h.isHolding());
    const auto fresh = held (level);
    size_t different = 0;
    for (size_t i = 0; i < level.size(); ++i)
        different += h.process (level[i]) == fresh[i] ? 0u : 1u;
    CHECK (different == 0);
}

//==============================================================================
// The bass engine.
namespace
{
constexpr double kFs = 48000.0;

float dbfs (double db) { return static_cast<float> (std::pow (10.0, db / 20.0)); }

/** The audit's shelf (a Synthwave-type one): 5.5 dB at 55 Hz, protect -4 dB, nothing else on. */
BassEngineParams shelf()
{
    BassEngineParams p;
    p.subsonicHz = 0.0f;
    p.boostDb = 5.5f;
    p.boostFrequency = 55.0f;
    p.protectThresholdDb = -4.0f;
    return p;
}

/** Flubsound Signature's own bass values. */
BassEngineParams signatureShelf()
{
    auto p = shelf();
    p.boostDb = 1.5f;
    p.boostFrequency = 60.0f;
    p.protectThresholdDb = -6.0f;
    return p;
}

struct Run
{
    std::vector<float> out;
    std::vector<double> withdrawal; // dB, one per control tick (16 samples)
};

Run engine (const BassEngineParams& p, const std::vector<float>& x, double fs = kFs, int channels = 2, int block = 16)
{
    BassEngine be;
    ProcessSpec spec;
    spec.sampleRate = fs;
    spec.maxBlockSize = 4096;
    spec.numChannels = channels;
    be.setParams (p);
    be.prepare (spec);
    const int n = static_cast<int> (x.size());
    Planar buf (channels, n);
    for (auto& c : buf.ch)
        std::copy (x.begin(), x.end(), c.begin());
    Run r;
    for (int pos = 0; pos < n; pos += block)
    {
        be.process (buf.block (pos, std::min (block, n - pos)));
        r.withdrawal.push_back (be.getProtectionDb());
    }
    r.out = buf.ch[0];
    return r;
}

/** The detector's peak hold (TransientShaper::PeakHold): 25 ms in 3 closed buckets and the open one. */
struct ReferenceHold
{
    explicit ReferenceHold (double fs) : length (static_cast<int> (std::ceil (fs * 0.025 / 3.0))), countdown (length) {}

    float process (float x)
    {
        current = std::max (current, x);
        const float peak = std::max ({ current, closed[0], closed[1], closed[2] });
        if (--countdown == 0)
        {
            closed[oldest] = current;
            oldest = (oldest + 1) % 3;
            current = 0.0f;
            countdown = length;
        }
        return peak;
    }

    int length, countdown;
    size_t oldest = 0;
    float current = 0.0f;
    float closed[3] = {};
};

/** The withdrawal as it was before docs/13 S11: LP2 at max (150 Hz, 1.5 x the
    shelf), 25 ms peak hold, 10 / 150 ms follower, 6 dB knee, 5 ms smoothing. */
std::vector<double> before (const BassEngineParams& p, const std::vector<float>& x, double fs = kFs)
{
    const auto lp = SvfCoeffs::make (FilterType::LowPass, std::max (150.0, 1.5 * static_cast<double> (p.boostFrequency)), 0.70710678118654752, 0.0, fs);
    SvfState state;
    ReferenceHold hold (fs);
    EnvelopeFollower env;
    env.prepare (fs, 10.0f, 150.0f);
    OnePoleSmoother smooth;
    smooth.reset (fs / 16.0, 5.0f, 0.0f);
    std::vector<double> w;
    for (size_t i = 0; i < x.size(); ++i)
    {
        env.process (hold.process (std::abs (svfTick (lp, state, x[i]))));
        if (i % 16 != 15)
            continue;
        const float excess = gainToDb (env.get()) + p.boostDb - p.protectThresholdDb;
        const float knee = excess <= -3.0f ? 0.0f : excess >= 3.0f ? excess : (excess + 3.0f) * (excess + 3.0f) / 12.0f;
        smooth.setTarget (std::clamp (knee, 0.0f, p.boostDb));
        w.push_back (static_cast<double> (std::clamp (smooth.next(), 0.0f, p.boostDb)));
    }
    return w;
}

/** Equal sines at integer frequencies, `peakDb` together. */
std::vector<float> tones (const std::vector<double>& hz, double peakDb, double seconds, double fs = kFs)
{
    std::vector<float> x (static_cast<size_t> (seconds * fs), 0.0f);
    for (size_t i = 0; i < x.size(); ++i)
    {
        double sum = 0.0;
        for (const double f : hz)
            sum += std::sin (kTwoPi * f * static_cast<double> (i) / fs);
        x[i] = static_cast<float> (sum * std::pow (10.0, peakDb / 20.0) / static_cast<double> (hz.size()));
    }
    return x;
}

/** Everything but the two tones, dB re the tones, over the last whole second
    (integer frequencies: they fit it exactly). Stricter than docs/13 S10's
    row, which sums the products m a +- k b: a slow drift counts as well. */
double intervalImd (const std::vector<float>& y, double a, double b, double fs = kFs)
{
    const size_t n = static_cast<size_t> (fs), start = y.size() - n;
    double re[2] = {}, im[2] = {};
    const double w[2] = { kTwoPi * a / fs, kTwoPi * b / fs };
    for (size_t i = 0; i < n; ++i)
        for (int t = 0; t < 2; ++t)
        {
            re[t] += y[start + i] * std::cos (w[t] * static_cast<double> (i)) * 2.0 / fs;
            im[t] += y[start + i] * std::sin (w[t] * static_cast<double> (i)) * 2.0 / fs;
        }
    double rest = 0.0;
    for (size_t i = 0; i < n; ++i)
    {
        double fit = 0.0;
        for (int t = 0; t < 2; ++t)
            fit += re[t] * std::cos (w[t] * static_cast<double> (i)) + im[t] * std::sin (w[t] * static_cast<double> (i));
        rest += (y[start + i] - fit) * (y[start + i] - fit) / fs;
    }
    return 10.0 * std::log10 (std::max (1.0e-30, rest) / (0.5 * (re[0] * re[0] + im[0] * im[0] + re[1] * re[1] + im[1] * im[1])));
}

double travel (const std::vector<double>& w, size_t from)
{
    double sum = 0.0;
    for (size_t i = from + 1; i < w.size(); ++i)
        sum += std::abs (w[i] - w[i - 1]);
    return sum;
}

double mean (const std::vector<double>& w, size_t from)
{
    double sum = 0.0;
    for (size_t i = from; i < w.size(); ++i)
        sum += w[i];
    return sum / static_cast<double> (w.size() - from);
}

double spread (std::vector<double> w, size_t from) // p95 - p5
{
    w.erase (w.begin(), w.begin() + static_cast<std::ptrdiff_t> (from));
    std::sort (w.begin(), w.end());
    return w[w.size() * 95 / 100] - w[w.size() * 5 / 100];
}

/** ms from `seconds` until the withdrawal stays under `db`. */
double recoveryMs (const std::vector<double>& w, double seconds, double db)
{
    size_t i = w.size();
    while (i > 0 && w[i - 1] < db)
        --i;
    return (static_cast<double> (i) / kTick - seconds) * 1000.0;
}

double kick (double t, double peak, double tau = 0.1)
{
    // 130 -> 50 Hz sweep, 400 ms.
    return t < 0.0 || t >= 0.4 ? 0.0 : peak * std::exp (-t / tau) * std::sin (kTwoPi * (50.0 * t + 80.0 * 0.02 * (1.0 - std::exp (-t / 0.02))));
}

std::vector<float> render (double seconds, const std::function<double (double)>& f)
{
    std::vector<float> x (static_cast<size_t> (seconds * kFs));
    for (size_t i = 0; i < x.size(); ++i)
        x[i] = static_cast<float> (f (static_cast<double> (i) / kFs));
    return x;
}
} // namespace

TEST_CASE ("Bass protection (docs/13 S11): 50 Hz with a second note 4 to 25 Hz above it at -6 dBFS reads -55 dB or lower through a 5.5 dB shelf (was -23 dB at 4 Hz, -37 dB at 13 Hz)")
{
    for (const double beatHz : { 4.0, 5.0, 6.0, 8.0, 10.0, 13.0, 16.0, 20.0, 25.0 })
    {
        const auto r = engine (shelf(), tones ({ 50.0, 50.0 + beatHz }, -6.0, 4.0));
        const double imd = intervalImd (r.out, 50.0, 50.0 + beatHz);
        std::printf ("    measured 50 + %.0f Hz at -6 dBFS: rest %.1f dB, withdrawal %.2f dB, moving %.3f dB\n", 50.0 + beatHz, imd,
                     mean (r.withdrawal, r.withdrawal.size() * 3 / 4), spread (r.withdrawal, r.withdrawal.size() * 3 / 4));
        CHECK_LE (imd, -55.0);
        CHECK_GE (mean (r.withdrawal, r.withdrawal.size() * 3 / 4), 2.5); // it does withdraw
    }
}

TEST_CASE ("Bass protection (docs/13 S11): other intervals, levels and Signature's shelf read -55 dB or lower too")
{
    struct Row
    {
        double a, b, db;
        bool signature;
    };
    for (const Row& r : { Row { 40.0, 53.0, -6.0, false }, Row { 45.0, 58.0, -6.0, false }, Row { 30.0, 38.0, -6.0, false }, Row { 55.0, 65.0, -3.0, false },
                          Row { 65.0, 82.0, -6.0, false }, Row { 80.0, 93.0, -6.0, false }, Row { 50.0, 63.0, -9.0, false }, Row { 50.0, 63.0, -6.0, true },
                          Row { 41.0, 55.0, -8.0, true } })
    {
        const auto run = engine (r.signature ? signatureShelf() : shelf(), tones ({ r.a, r.b }, r.db, 4.0));
        const double imd = intervalImd (run.out, r.a, r.b);
        std::printf ("    measured %s, %.0f + %.0f Hz at %.0f dBFS: rest %.1f dB\n", r.signature ? "1.5 dB at 60 Hz, protect -6" : "5.5 dB at 55 Hz, protect -4", r.a, r.b,
                     r.db, imd);
        CHECK_LE (imd, -55.0);
    }
}

TEST_CASE ("Bass protection (docs/13 S11): 50 + 63 Hz reads -55 dB or lower at 44.1, 96 and 192 kHz")
{
    for (const double fs : { 44100.0, 96000.0, 192000.0 })
    {
        const auto r = engine (shelf(), tones ({ 50.0, 63.0 }, -6.0, 2.5, fs), fs, 1);
        const double imd = intervalImd (r.out, 50.0, 63.0, fs);
        std::printf ("    measured 50 + 63 Hz at %.1f kHz: rest %.1f dB\n", fs / 1000.0, imd);
        CHECK_LE (imd, -55.0);
    }
}

TEST_CASE ("Bass protection (docs/13 S11): the split protection's detectors hold a sustained chord too (50 + 63 Hz at -6 dBFS: -33.5 dB before)")
{
    auto p = shelf();
    p.splitProtection = true;
    for (const double beatHz : { 4.0, 8.0, 13.0, 25.0 })
    {
        const auto r = engine (p, tones ({ 50.0, 50.0 + beatHz }, -6.0, 4.0));
        const double imd = intervalImd (r.out, 50.0, 50.0 + beatHz);
        std::printf ("    measured split protection, 50 + %.0f Hz: rest %.1f dB\n", 50.0 + beatHz, imd);
        CHECK_LE (imd, -55.0);
    }
}

TEST_CASE ("Bass protection (docs/13 S11): a single hit, a note, an 808 and four on the floor are withdrawn and given back exactly as before")
{
    struct Row
    {
        const char* what;
        std::vector<float> x;
    };
    const double b = 60.0 / 128.0;
    const Row rows[] = {
        { "a 50 Hz note at -1 dBFS, 1 s", render (2.5, [] (double t) { return t < 1.0 ? 0.89 * std::sin (kTwoPi * 50.0 * t) : 0.0; }) },
        { "808, tau 0.5 s", render (2.5, [] (double t) { return 0.8 * std::exp (-t / 0.5) * std::sin (kTwoPi * 50.0 * t); }) },
        { "808, tau 1.2 s", render (3.0, [] (double t) { return 0.8 * std::exp (-t / 1.2) * std::sin (kTwoPi * 50.0 * t); }) },
        { "one kick", render (2.0, [] (double t) { return kick (t - 0.2, 0.9); }) },
        { "four on the floor, 128 BPM", render (4.0, [b] (double t) { return kick (std::fmod (t, b), 0.7); }) },
        { "a 0.4 Hz swell (55 + 55.4 Hz)", tones ({ 55.0, 55.4 }, -6.0, 5.0) },
    };
    for (const auto& row : rows)
        for (const auto& p : { shelf(), signatureShelf() })
        {
            const auto now = engine (p, row.x).withdrawal;
            const auto ref = before (p, row.x);
            double worst = 0.0, deepest = 0.0;
            for (size_t i = 0; i < std::min (now.size(), ref.size()); ++i)
            {
                worst = std::max (worst, std::abs (now[i] - ref[i]));
                deepest = std::max (deepest, now[i]);
            }
            CHECK_GE (deepest, 1.0);
            CHECK_LE (worst, 1.0e-4);
            if (&row == rows)
            {
                // Half of it is there 10 ms after the hit's first crest (a
                // quarter period, 5 ms, after its start).
                size_t half = 0;
                while (now[half] < 0.5 * deepest)
                    ++half;
                std::printf ("    measured %s: half of the withdrawal after %.1f ms (%.1f ms after the first crest)\n", row.what,
                             static_cast<double> (half + 1) / kTick * 1000.0, static_cast<double> (half + 1) / kTick * 1000.0 - 5.0);
                CHECK_LE (static_cast<double> (half + 1) / kTick * 1000.0, 15.1);
            }
        }
}

TEST_CASE ("Bass protection (docs/13 S11): the boost comes back after a sustained chord one beat + 1/8 later than before, after a single note as before")
{
    for (const double beatHz : { 4.0, 8.0, 13.0 })
    {
        // Stop at a crest, so before and after start from the same withdrawal.
        const double stop = 2.0;
        auto x = tones ({ 50.0, 50.0 + beatHz }, -6.0, 4.0);
        std::fill (x.begin() + static_cast<std::ptrdiff_t> (stop * kFs), x.end(), 0.0f);
        const auto now = engine (shelf(), x);
        const double was = recoveryMs (before (shelf(), x), stop, 0.5), is = recoveryMs (now.withdrawal, stop, 0.5);
        std::printf ("    measured 50 + %.0f Hz stops: withdrawal under 0.5 dB after %.0f -> %.0f ms\n", 50.0 + beatHz, was, is);
        CHECK_GE (is, was);
        CHECK_LE (is, was + 1125.0 / beatHz + 60.0);
        CHECK (now.withdrawal.back() == 0.0); // and all of it
    }
}

TEST_CASE ("Bass protection (docs/13 S11): it pumps with the kick no more than before - kicks with off-beat, sidechained and running bass lines")
{
    const double b = 60.0 / 128.0;
    const auto offBeat = [b] (double t) {
        const double u = std::fmod (t + 0.5 * b, b);
        return u < 0.45 * b ? 0.4 * std::clamp (u / 0.005, 0.0, 1.0) * std::clamp ((0.45 * b - u) / 0.02, 0.0, 1.0) * std::sin (kTwoPi * 55.0 * t) : 0.0;
    };
    const auto sidechained = [b] (double t, double f1, double f2) {
        return 0.25 * (1.0 - std::exp (-std::fmod (t, b) / 0.08)) * (std::sin (kTwoPi * f1 * t) + std::sin (kTwoPi * f2 * t));
    };
    const auto running = [b] (double t, int perBeat) {
        const double step = b / perBeat, u = std::fmod (t, step);
        return 0.45 * std::exp (-u / 0.25) * std::clamp (u / 0.003, 0.0, 1.0) * std::clamp ((step - u) / 0.005, 0.0, 1.0) * std::sin (kTwoPi * 55.0 * u);
    };
    struct Row
    {
        const char* what;
        std::function<double (double)> f;
    };
    const Row rows[] = {
        { "kicks", [&] (double t) { return kick (std::fmod (t, b), 0.7); } },
        { "kicks + off-beat bass", [&] (double t) { return 0.8 * (kick (std::fmod (t, b), 0.7) + offBeat (t)); } },
        { "kicks + sidechained 43 + 65 Hz", [&] (double t) { return 0.8 * (kick (std::fmod (t, b), 0.7) + sidechained (t, 43.0, 65.0)); } },
        { "kicks + sustained 55 Hz", [&] (double t) { return kick (std::fmod (t, b), 0.5) + 0.35 * std::sin (kTwoPi * 55.0 * t); } },
        { "8th-note bass", [&] (double t) { return running (t, 2); } },
        { "kicks + 16th-note bass", [&] (double t) { return 0.8 * (kick (std::fmod (t, b), 0.7) + running (t, 4)); } },
    };
    for (const auto& row : rows)
    {
        const auto x = render (6.0, row.f);
        const auto was = before (shelf(), x), is = engine (shelf(), x).withdrawal;
        const size_t from = is.size() / 3;
        const double seconds = static_cast<double> (is.size() - from) / kTick;
        std::printf ("    measured %s: gain travel %.1f -> %.1f dB/s, p95-p5 %.2f -> %.2f dB, mean withdrawal %.2f -> %.2f dB\n", row.what, travel (was, from) / seconds,
                     travel (is, from) / seconds, spread (was, from), spread (is, from), mean (was, from), mean (is, from));
        CHECK_LE (travel (is, from), 1.01 * travel (was, from) + 0.1);
        CHECK_LE (spread (is, from), spread (was, from) + 0.05);
        CHECK_GE (mean (is, from), mean (was, from) - 1.0e-3); // never less protection on average
    }
}

TEST_CASE ("Bass protection (docs/13 S11): a held chord stays within 0.5 dB of the cap, whichever is higher of the threshold and the input")
{
    for (const double inDb : { -8.0, -6.0, -3.0 })
        for (const double second : { 54.0, 63.0, 75.0 })
        {
            const auto x = tones ({ 50.0, second }, inDb, 3.0);
            const auto r = engine (shelf(), x);
            const int n = static_cast<int> (kFs);
            const double out = toDb (peakAbs (r.out.data() + r.out.size() - n, n)), in = toDb (peakAbs (x.data() + x.size() - n, n));
            CHECK_LE (out, std::max (-4.0, in) + 0.5);
        }
}

TEST_CASE ("Bass protection (docs/13 S11): a held chord renders the same in blocks of 1 to 4096 samples, mono as stereo, and after a reset")
{
    auto x = tones ({ 50.0, 63.0 }, -5.0, 1.5);
    const auto hit = render (1.5, [] (double t) { return kick (t - 0.9, 0.5); });
    for (size_t i = 0; i < x.size(); ++i)
        x[i] = 0.8f * (x[i] + hit[i]);
    for (const bool split : { false, true })
    {
        auto p = shelf();
        p.splitProtection = split;
        const auto ref = engine (p, x, kFs, 2, 4096).out;
        for (const int block : { 1, 64, 441, 480, 1024 })
        {
            const auto out = engine (p, x, kFs, 2, block).out;
            CHECK (out == ref);
        }
        CHECK (engine (p, x, kFs, 1, 512).out == ref);

        // The same instance again after reset(): nothing held is left.
        BassEngine be;
        ProcessSpec spec;
        spec.sampleRate = kFs;
        spec.maxBlockSize = 512;
        spec.numChannels = 2;
        be.setParams (p);
        be.prepare (spec);
        for (int pass = 0; pass < 2; ++pass)
        {
            Planar buf (2, static_cast<int> (x.size()));
            for (auto& c : buf.ch)
                std::copy (x.begin(), x.end(), c.begin());
            be.reset();
            processInBlocks (be, buf, 512);
            CHECK (buf.ch[0] == ref);
        }
    }
}
