// docs/13 S17: a dynamic-EQ band holds one gain on steady sound.
//
// SteadyGain on its own (levels and gains in, gains out), then the dynamic
// EQ's Music bands with it against the same band without it ("before"):
// chords, noise and intervals, then what must stay as it was - kicks, kicks
// over a chord, boomy bass lines, voices and 808s, the time to catch a new
// boom, sibilants -, minutes on end, sample rates, block sizes, switches,
// silence, NaN, and Gaming.
#include "TestFramework.h"
#include "TestSignals.h"

#include "flub/dsp/DynamicEq.h"
#include "flub/dsp/SteadyGain.h"
#include "flub/engine/Parameters.h"
#include "flub/engine/ProcessingChain.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <functional>
#include <initializer_list>
#include <limits>
#include <utility>
#include <vector>

using namespace flub;
using namespace flubtest;

namespace
{
constexpr double kFs = 48000.0;
constexpr double kTick = 3000.0; // control ticks per second at 48 kHz

// --- levels and gains -------------------------------------------------------

/** A level (dB) that beats at `hz` between `top` and `top` - `dip` dB. */
double beat (double t, double hz, double top, double dip) { return top - 0.5 * dip * (1.0 - std::cos (kTwoPi * hz * t)); }

struct Pair
{
    std::vector<float> given, out;
    std::vector<bool> holding; // the mean was applied
};

/** A level through a -14 dBFS, 2.5:1, 4 dB compressor (10 / 150 ms) and a SteadyGain. */
Pair compress (double seconds, const std::function<double (double)>& levelDb, double rate = kTick)
{
    GainSmoother smoother;
    smoother.prepare (rate, 10.0f, 150.0f, false);
    SteadyGain steady;
    steady.prepare (rate);
    Pair p;
    const auto n = static_cast<size_t> (seconds * rate);
    p.given.reserve (n);
    p.out.reserve (n);
    for (size_t i = 0; i < n; ++i)
    {
        const double level = std::max (-160.0, levelDb (static_cast<double> (i) / rate));
        const auto target = static_cast<float> (-std::min (4.0, std::max (0.0, level + 14.0) * 0.6));
        p.given.push_back (smoother.process (target));
        p.out.push_back (steady.process (static_cast<float> (level), p.given.back()));
        p.holding.push_back (steady.isHolding());
    }
    return p;
}

struct Stats
{
    double mean = 0.0, ride = 0.0; // the mean and the RMS movement about it (dB)
};

Stats statsOf (const std::vector<float>& v, size_t from, size_t to)
{
    double sum = 0.0, sq = 0.0;
    for (size_t i = from; i < to; ++i)
        sum += static_cast<double> (v[i]);
    const double mean = sum / static_cast<double> (to - from);
    for (size_t i = from; i < to; ++i)
        sq += (static_cast<double> (v[i]) - mean) * (static_cast<double> (v[i]) - mean);
    return { mean, std::sqrt (sq / static_cast<double> (to - from)) };
}

// --- sounds -----------------------------------------------------------------

std::vector<float> scaled (std::vector<float> x, double rmsDb)
{
    const double g = std::pow (10.0, rmsDb / 20.0) / rms (x.data(), static_cast<int> (x.size()));
    for (auto& v : x)
        v = static_cast<float> (v * g);
    return x;
}

std::vector<float> mixed (std::vector<float> a, const std::vector<float>& b)
{
    for (size_t i = 0; i < std::min (a.size(), b.size()); ++i)
        a[i] += b[i];
    return a;
}

/** A dense chord: 31 tones from 40 Hz to 16 kHz, `slope` dB per octave, whole
    Hz (it repeats every second), seeded phases. */
std::vector<float> chord (double seconds, double rmsDb, double fs = kFs, double slope = -3.0, uint32_t seed = 20590)
{
    FastRandom rng (seed);
    const auto period = static_cast<size_t> (fs);
    std::vector<double> one (period, 0.0);
    for (int k = 0; k < 31; ++k)
    {
        const double hz = std::round (40.0 * std::pow (400.0, k / 30.0));
        const double amplitude = std::pow (10.0, slope * std::log2 (hz / 40.0) / 20.0);
        const double phase = kPi * static_cast<double> (rng.nextBipolar());
        // A recurrence instead of a sine per sample: a second at 192 kHz x 31 tones.
        const double w = kTwoPi * hz / fs, c = 2.0 * std::cos (w);
        double y1 = std::sin (phase - w), y2 = std::sin (phase - 2.0 * w);
        for (auto& v : one)
        {
            const double y = c * y1 - y2;
            y2 = y1;
            y1 = y;
            v += amplitude * y;
        }
    }
    std::vector<float> x (static_cast<size_t> (seconds * fs));
    for (size_t i = 0; i < x.size(); ++i)
        x[i] = static_cast<float> (one[i % period]);
    return scaled (std::move (x), rmsDb);
}

/** Detuned saws (partials to 400 Hz: the de-boom band hears no more), at
    each note and each detuning in cents, seeded phases. */
std::vector<float> saws (std::initializer_list<double> notes, std::initializer_list<double> cents, double seconds, double rmsDb)
{
    FastRandom rng (11);
    std::vector<double> sum (static_cast<size_t> (seconds * kFs), 0.0);
    for (const double note : notes)
        for (const double c : cents)
        {
            const double hz = note * std::pow (2.0, c / 1200.0), start = kPi * static_cast<double> (rng.nextBipolar());
            for (int h = 1; hz * h < 400.0; ++h)
            {
                const double w = kTwoPi * hz * h / kFs, k = 2.0 * std::cos (w);
                double y1 = std::sin (start * h - w), y2 = std::sin (start * h - 2.0 * w);
                for (auto& v : sum)
                {
                    const double y = k * y1 - y2;
                    y2 = y1;
                    y1 = y;
                    v += y / h;
                }
            }
        }
    std::vector<float> x (sum.size());
    std::transform (sum.begin(), sum.end(), x.begin(), [] (double v) { return static_cast<float> (v); });
    return scaled (std::move (x), rmsDb);
}

/** A sound f(t, k) started every `period` seconds, t counted from its own start. */
std::vector<float> every (double seconds, double period, const std::function<double (double, int)>& f, double fs = kFs)
{
    std::vector<float> x (static_cast<size_t> (seconds * fs));
    for (size_t i = 0; i < x.size(); ++i)
    {
        const double t = static_cast<double> (i) / fs;
        const int k = static_cast<int> (t / period);
        x[i] = static_cast<float> (f (t - period * k, k));
    }
    return x;
}

/** A synthesised kick: a sine falling from 130 to 50 Hz, 100 ms decay. */
double kick (double t, double peakDb)
{
    if (t >= 0.4)
        return 0.0;
    return std::pow (10.0, peakDb / 20.0) * std::exp (-t / 0.1) * std::sin (kTwoPi * (50.0 * t + 80.0 * 0.02 * (1.0 - std::exp (-t / 0.02))));
}

/** A bass note: four partials, 4 ms attack, 10 ms release, an optional decay (s). */
double bassNote (double t, double hz, double length, double amplitude, double decay = 0.0)
{
    double e = std::min (1.0, t / 0.004) * std::clamp (1.0 - (t - length) / 0.010, 0.0, 1.0);
    if (e <= 0.0)
        return 0.0;
    if (decay > 0.0)
        e *= std::exp (-t / decay);
    double s = 0.0;
    static constexpr double partial[] = { 1.0, 0.5, 0.33, 0.25 };
    for (int h = 0; h < 4; ++h)
        s += partial[h] * std::sin (kTwoPi * hz * (h + 1) * t);
    return amplitude * e * s;
}

/** A bass line in eighths at 128 BPM through a resonance at 120 Hz: the notes near it boom. */
std::vector<float> boomyLine (double seconds)
{
    static constexpr double notes[] = { 110.0, 82.41, 123.47, 110.0, 82.41, 73.42, 123.47, 98.0 };
    return every (seconds, 60.0 / 256.0, [] (double t, int k) {
        const double hz = notes[k % 8];
        const double octaves = std::log2 (hz / 120.0) / 0.12;
        return bassNote (t, hz, 0.2, 0.18 * std::pow (10.0, 8.0 * std::exp (-octaves * octaves) / 20.0));
    });
}

/** A male voice close to the microphone: syllables of 100-280 ms, short gaps and pauses. */
std::vector<float> boomyVoice (double seconds, double rmsDb)
{
    FastRandom rng (7);
    const auto uniform = [&rng] (double lo, double hi) { return lo + (hi - lo) * 0.5 * (1.0 + static_cast<double> (rng.nextBipolar())); };
    std::vector<float> x (static_cast<size_t> (seconds * kFs), 0.0f);
    static constexpr double partial[] = { 1.0, 0.7, 0.45, 0.3, 0.3, 0.2 };
    double phase = 0.0;
    for (double start = 0.0; start < seconds;)
    {
        const double length = uniform (0.10, 0.28);
        const bool pause = uniform (0.0, 1.0) > 0.8;
        const double gap = pause ? uniform (0.25, 0.7) : uniform (0.03, 0.12);
        const double level = uniform (0.5, 1.0), pitch = 115.0 * (1.0 + uniform (-0.12, 0.15));
        const auto from = static_cast<size_t> (start * kFs);
        const auto to = std::min (x.size(), static_cast<size_t> ((start + length) * kFs));
        for (size_t i = from; i < to; ++i)
        {
            const double u = static_cast<double> (i - from) / (length * kFs);
            phase += kTwoPi * pitch * (1.0 + 0.08 * (u - 0.5)) / kFs;
            double s = 0.0;
            for (int h = 0; h < 6; ++h)
                s += partial[h] * std::sin ((h + 1) * phase);
            x[i] = static_cast<float> (level * std::min (1.0, u / 0.15) * std::min (1.0, (1.0 - u) / 0.3) * s);
        }
        start += length + gap;
    }
    return scaled (std::move (x), rmsDb);
}

// --- the dynamic EQ, one band -----------------------------------------------

/** The Music de-boom band (ProcessingChain.cpp) at a Boost of `boost`. */
DynEqBandParams deBoom (bool steady, double boost = 0.35)
{
    DynEqBandParams p;
    p.enabled = true;
    p.mode = DynEqMode::CutAbove;
    p.shape = EqBandType::Bell;
    p.frequency = 120.0f;
    p.q = 1.0f;
    p.thresholdDb = -14.0f;
    p.ratio = 2.5f;
    p.rangeDb = static_cast<float> (4.0 * boost);
    p.attackMs = 10.0f;
    p.releaseMs = 150.0f;
    p.noiseFloorDb = -80.0f;
    p.steadyGain = steady;
    return p;
}

/** A de-esser like the vocal presets' user bands. */
DynEqBandParams deEsser (bool steady)
{
    DynEqBandParams p = deBoom (steady);
    p.frequency = 7000.0f;
    p.q = 2.0f;
    p.thresholdDb = -30.0f;
    p.ratio = 3.0f;
    p.rangeDb = 4.0f;
    p.attackMs = 1.0f;
    p.releaseMs = 60.0f;
    return p;
}

struct Render
{
    std::vector<float> gain; // the band's gain after every control interval (16 samples)
    std::vector<float> out;  // channel 0
};

Render render (const DynEqBandParams& p, const std::vector<float>& x, double fs = kFs, int channels = 1, int block = DynamicEq::kControlInterval)
{
    DynamicEq eq;
    ProcessSpec spec;
    spec.sampleRate = fs;
    spec.numChannels = channels;
    spec.maxBlockSize = std::max (block, 64);
    eq.setBand (0, p);
    eq.prepare (spec);
    Planar buf (channels, static_cast<int> (x.size()));
    for (auto& c : buf.ch)
        std::copy (x.begin(), x.end(), c.begin());
    Render r;
    r.gain.reserve (x.size() / static_cast<size_t> (block) + 1);
    for (int pos = 0; pos < buf.numSamples(); pos += block)
    {
        eq.process (buf.block (pos, std::min (block, buf.numSamples() - pos)));
        r.gain.push_back (eq.getBandGainDb (0));
    }
    r.out = std::move (buf.ch[0]);
    return r;
}

struct Both
{
    Render before, after; // the plain band and the same band with the steady gain
};

Both renderBoth (const std::vector<float>& x, const DynEqBandParams& plain)
{
    DynEqBandParams steady = plain;
    steady.steadyGain = true;
    return { render (plain, x), render (steady, x) };
}

size_t tickAt (double seconds) { return static_cast<size_t> (seconds * kTick); }

/** The mean of the band's gain weighted with what it works on: the power of
    the input in every control interval. */
double weightedGain (const std::vector<float>& gain, const std::vector<float>& x, size_t from)
{
    double sum = 0.0, weight = 0.0;
    for (size_t i = from; i < gain.size(); ++i)
    {
        double p = 0.0;
        for (size_t k = i * 16; k < std::min (x.size(), i * 16 + 16); ++k)
            p += static_cast<double> (x[k]) * static_cast<double> (x[k]);
        sum += p * static_cast<double> (gain[i]);
        weight += p;
    }
    return weight > 0.0 ? sum / weight : 0.0;
}
} // namespace

//==============================================================================
TEST_CASE ("SteadyGain: hits, notes that end, syllables and a slow swell pass as they are")
{
    const auto falling = [] (double t, double top, double rate) { return t < 0.0 ? -160.0 : top - rate * t; };
    struct Row
    {
        const char* what;
        double apartDb; // allowed
        std::function<double (double)> level;
    };
    const Row rows[] = {
        { "silence", 0.0, [] (double) { return -160.0; } },
        { "kicks at 120 BPM", 0.0, [&] (double t) { return falling (std::fmod (t, 0.5), -3.0, 87.0); } },
        { "kicks at 175 BPM", 0.0, [&] (double t) { return falling (std::fmod (t, 60.0 / 175.0), -6.0, 87.0); } },
        { "sixteenths with gaps", 0.0, [&] (double t) { return falling (std::fmod (t, 0.117), -8.0, 200.0); } },
        { "syllables, four a second", 0.0, [] (double t) { return beat (t, 4.0, -8.0, 40.0); } },
        { "one hit after silence, 87 dB/s", 0.0, [&] (double t) { return falling (t - 0.5, -3.0, 87.0); } },
        { "a note that starts and stays", 1.0e-4, [] (double t) { return t < 0.5 ? -160.0 : -10.0; } }, // it settles, then stands still
        { "a 1 Hz swell of 40 dB", 0.2, [] (double t) { return beat (t, 1.0, -6.0, 40.0); } }, // its crest is held briefly
    };
    for (const auto& row : rows)
    {
        const Pair p = compress (6.0, row.level);
        double apart = 0.0;
        for (size_t i = 0; i < p.out.size(); ++i)
            apart = std::max (apart, static_cast<double> (std::abs (p.out[i] - p.given[i])));
        std::printf ("    measured %s: at most %.5f dB from the plain gain\n", row.what, apart);
        CHECK_LE (apart, row.apartDb);
    }
}

TEST_CASE ("SteadyGain: a single note's gain settles as fast as without it, also after a louder note")
{
    // While the plain gain is still on its way it is followed, not averaged:
    // a mean would drag the start of its way along (0.48 dB here, and
    // Signature at 997 Hz 1 s after the start -93.9 instead of -103.0 dB).
    const Pair p = compress (6.0, [] (double t) { return t < 0.5 ? -160.0 : t < 3.0 ? -8.0 : -16.0; });
    double apart = 0.0;
    for (size_t i = 0; i < p.out.size(); ++i)
        if (i < tickAt (3.0) || i >= tickAt (3.05)) // the softer level is seen 22 ms late (the detector's 25 ms release)
            apart = std::max (apart, static_cast<double> (std::abs (p.out[i] - p.given[i])));
    std::printf ("    measured a note at -8, then at -16 dBFS: at most %.5f dB from the plain gain\n", apart);
    CHECK_LE (apart, 1.0e-4);
    CHECK (p.holding.back()); // and the note is held once its gain stands still
}

TEST_CASE ("SteadyGain: beats of 5 to 25 Hz get one gain, their mean")
{
    double worst = 0.0;
    for (const double hz : { 5.0, 7.0, 10.0, 16.0, 25.0 })
        for (const double dip : { 1.0, 3.0, 7.0 })
        {
            // The threshold (-14) lies inside the movement: the crests reach -12.
            const Pair p = compress (12.0, [&] (double t) { return beat (t, hz, -12.0, dip); });
            const size_t from = tickAt (8.0);
            const Stats given = statsOf (p.given, from, p.given.size()), out = statsOf (p.out, from, p.out.size());
            CHECK_NEAR (out.mean, given.mean, 0.02);
            CHECK_LE (out.ride, 0.05 * given.ride + 1.0e-4);
            worst = std::max (worst, out.ride / std::max (1.0e-6, given.ride));
        }
    std::printf ("    measured beats of 5-25 Hz: at most %.4f of the plain gain's movement is left\n", worst);
}

TEST_CASE ("SteadyGain: a steady sound's average cut does not creep over ten minutes")
{
    // Three beats that never line up again within the test.
    const Pair p = compress (600.0, [] (double t) {
        return -14.0 + 1.3 * std::cos (kTwoPi * 6.13 * t) + 1.1 * std::cos (kTwoPi * 7.81 * t + 1.0) + 0.9 * std::cos (kTwoPi * 11.37 * t + 2.0);
    });
    const Stats all = statsOf (p.given, tickAt (10.0), p.given.size());
    double lo = 0.0, hi = -99.0;
    for (int minute = 0; minute < 10; ++minute)
    {
        const Stats s = statsOf (p.out, tickAt (std::max (10.0, 60.0 * minute)), tickAt (60.0 * (minute + 1)));
        lo = std::min (lo, s.mean);
        hi = std::max (hi, s.mean);
    }
    std::printf ("    measured ten minutes: the plain gain averages %.4f dB, the held one %.4f .. %.4f dB per minute\n", all.mean, lo, hi);
    CHECK_NEAR (lo, all.mean, 0.01);
    CHECK_NEAR (hi, all.mean, 0.01);
}

TEST_CASE ("SteadyGain: a held gain gives way at once - to a louder sound, a softer one and a slow change")
{
    // 2 s after the start the level leaves the steady beats.
    const auto change = [] (double to) {
        return compress (4.0, [to] (double t) { return beat (t, 11.0, t < 2.0 ? -12.0 : to, 4.0); });
    };
    for (const double to : { -4.0, -24.0 })
    {
        // A louder level is seen within a tick, a softer one once the
        // detector's 25 ms release has fallen by the window (22 ms).
        const double seen = to > -12.0 ? 0.025 : 0.050;
        const Pair p = change (to);
        const size_t at = tickAt (2.0);
        REQUIRE (p.holding[at - 1]);
        double apart = 0.0;
        for (size_t i = at + tickAt (seen); i < at + tickAt (0.2); ++i)
            apart = std::max (apart, static_cast<double> (std::abs (p.out[i] - p.given[i])));
        std::printf ("    measured a change from -12 to %.0f dBFS: within %.4f dB of the plain gain after %.0f ms\n", to, apart, 1000.0 * seen);
        CHECK_LE (apart, 0.01);
        CHECK (p.out[at + tickAt (0.15)] == p.given[at + tickAt (0.15)]);
    }
    // 4 dB up (under the 5 dB window): seen in the gain within 0.3 s.
    const Pair p = change (-8.0);
    CHECK_LE (std::abs (p.out[tickAt (2.3)] - p.given[tickAt (2.3)]), 0.35f);
    // Told not to hold, it does not.
    SteadyGain free;
    free.prepare (kTick);
    bool same = true;
    for (int i = 0; i < 30000; ++i)
    {
        const auto g = static_cast<float> (-1.0 - std::cos (0.02 * i));
        same = same && free.process (-14.0f, g, false) == g;
    }
    CHECK (same);
    CHECK (! free.isHolding());
}

TEST_CASE ("SteadyGain: NaN and inf pass through once and leave no trace")
{
    SteadyGain s;
    s.prepare (kTick);
    for (int i = 0; i < 3000; ++i)
        s.process (-14.0f, i % 2 == 0 ? -1.0f : -2.0f);
    REQUIRE (s.isHolding());
    s.process (std::numeric_limits<float>::quiet_NaN(), -1.0f);
    s.process (-14.0f, std::numeric_limits<float>::infinity());
    s.process (-std::numeric_limits<float>::infinity(), -1.0f);
    CHECK (s.process (-14.0f, -1.5f) == -1.5f);
    for (int i = 0; i < 3000; ++i)
        CHECK (std::isfinite (s.process (-14.0f, -1.5f)));
    s.reset();
    CHECK (s.process (-20.0f, -0.25f) == -0.25f);
}

//==============================================================================
TEST_CASE ("DynamicEq steady gain: the de-boom band stands still on chords, noise and intervals, at the same average cut")
{
    const auto interval = [] (double a, double b) {
        return every (10.0, 1000.0, [a, b] (double t, int) { return 0.125 * (std::sin (kTwoPi * a * t) + std::sin (kTwoPi * b * t)); });
    };
    struct Row
    {
        const char* what;
        std::vector<float> x;
        double less, lessAtFullBoost; // the movement left, of the plain band's (range 1.4 dB, 4 dB)
    };
    const Row rows[] = {
        { "a dense chord at -18 dBFS", chord (10.0, -18.0), 0.10, 0.10 },
        { "the same with other phases", chord (10.0, -18.0, kFs, -3.0, 4242), 0.10, 0.10 },
        { "pink noise at -12 dBFS", pinkNoise (480000, 0.2512f), 0.35, 0.35 },
        { "a semitone, 110 + 116.5 Hz", interval (110.0, 116.54), 0.10, 0.10 },
        // Its slow swells reach past the window; at 4 dB of range the gain
        // follows them (kGainOffDb).
        { "a detuned D minor pad", saws ({ 73.42, 110.0, 146.83, 174.61, 261.63 }, { -5.0, 5.0 }, 10.0, -18.0), 0.35, 0.90 },
        // One note of three saws 15 cents apart swells by 20 dB once a second:
        // that is movement, not a steady sound, and it is followed as before.
        { "one note of three detuned saws", saws ({ 110.0 }, { -15.0, 0.0, 15.0 }, 10.0, -18.0), 1.1, 1.1 },
    };
    for (const double boost : { 0.35, 1.0 })
        for (const auto& row : rows)
        {
            const Both r = renderBoth (row.x, deBoom (false, boost));
            const size_t from = tickAt (5.0);
            const Stats before = statsOf (r.before.gain, from, r.before.gain.size()), after = statsOf (r.after.gain, from, r.after.gain.size());
            std::printf ("    measured %s, Boost %.0f %%: average %.3f -> %.3f dB, movement %.3f -> %.3f dB\n", row.what, 100.0 * boost, before.mean,
                         after.mean, before.ride, after.ride);
            CHECK_GE (before.ride, 0.1);
            CHECK_LE (after.ride, (boost < 0.5 ? row.less : row.lessAtFullBoost) * before.ride);
            CHECK_NEAR (after.mean, before.mean, 0.15);
        }
}

TEST_CASE ("DynamicEq steady gain: a treble band on a bright chord (a de-esser at 7 kHz) stands still too")
{
    // White-spectrum tones: the band's level straddles its threshold.
    const auto x = chord (8.0, -25.0, kFs, 0.0);
    const Both r = renderBoth (x, deEsser (false));
    const size_t from = tickAt (4.0);
    const Stats before = statsOf (r.before.gain, from, r.before.gain.size()), after = statsOf (r.after.gain, from, r.after.gain.size());
    std::printf ("    measured 7 kHz de-esser: average %.3f -> %.3f dB, movement %.3f -> %.3f dB\n", before.mean, after.mean, before.ride, after.ride);
    CHECK_GE (before.ride, 0.1);
    CHECK_LE (after.ride, 0.1 * before.ride);
    CHECK_NEAR (after.mean, before.mean, 0.1);
}

TEST_CASE ("DynamicEq steady gain: kicks alone are the plain band's output, bit for bit")
{
    for (const double bpm : { 90.0, 128.0, 175.0 })
        for (const double boost : { 0.35, 1.0 })
        {
            const auto x = every (6.0, 60.0 / bpm, [] (double t, int) { return kick (t, -3.0); });
            const Both r = renderBoth (x, deBoom (false, boost));
            CHECK_LE (*std::min_element (r.before.gain.begin(), r.before.gain.end()), -0.9f * static_cast<float> (4.0 * boost) + 0.6f);
            size_t different = 0;
            for (size_t i = 0; i < x.size(); ++i)
                different += r.before.out[i] == r.after.out[i] ? 0u : 1u;
            CHECK (different == 0);
        }
}

TEST_CASE ("DynamicEq steady gain: kicks over a chord keep their first 10 ms and their body within 0.2 dB")
{
    const auto bed = chord (16.0, -18.0);
    for (const double peakDb : { -3.0, -6.0 })
        for (const double boost : { 0.35, 1.0 })
        {
            const double period = 60.0 / 128.0;
            const auto x = mixed (every (16.0, period, [peakDb] (double t, int) { return kick (t, peakDb); }), bed);
            const Both r = renderBoth (x, deBoom (false, boost));
            // The gain difference over each kick's first 10 ms and its body (10 .. 100 ms).
            double first = 0.0, body = 0.0, worstFirst = 0.0;
            int kicks = 0;
            for (double t = 4.0 * period; t + 0.1 < 16.0; t += period, ++kicks)
            {
                const auto apart = [&] (double from, double to) {
                    return statsOf (r.after.gain, tickAt (t + from), tickAt (t + to)).mean - statsOf (r.before.gain, tickAt (t + from), tickAt (t + to)).mean;
                };
                first += apart (0.0, 0.010);
                worstFirst = std::max (worstFirst, std::abs (apart (0.0, 0.010)));
                body += apart (0.010, 0.100);
            }
            first /= kicks;
            body /= kicks;
            std::printf ("    measured kicks at %.0f dBFS over a chord, Boost %.0f %%: first 10 ms %+.3f dB (worst kick %.2f), body %+.3f dB\n", peakDb,
                         100.0 * boost, first, worstFirst, body);
            CHECK_LE (std::abs (first), 0.2);
            CHECK_LE (std::abs (body), 0.2);
            CHECK_LE (worstFirst, 0.6);
        }
}

TEST_CASE ("KNOWN_GAP (docs/13 S17): a kick no louder than the chord's own beats is averaged in with them - its body keeps 0.18 dB (Boost 35 %) and 0.42 dB (Boost 100 %) more than with the plain band (target 0.2 dB)")
{
    // Under kRiseDb over the mean the band cannot tell a kick from a beat, and
    // cuts both by the same mean: found on the combined batch 3 tree (whole
    // presets, kick -8 dBFS over a -18 dBFS chord: body +0.17 dB in Synthwave,
    // +0.24 in Signature, +0.31 in Punchy Pop). Louder kicks: the case above.
    const auto bed = chord (16.0, -18.0);
    for (const auto& [boost, today] : { std::pair { 0.35, 0.18 }, std::pair { 1.0, 0.42 } })
    {
        const double period = 0.6;
        const auto x = mixed (every (16.0, period, [] (double t, int) { return kick (t, -8.0); }), bed);
        const Both r = renderBoth (x, deBoom (false, boost));
        double body = 0.0, worst = 0.0;
        int kicks = 0;
        for (double t = 4.0 * period; t + 0.1 < 16.0; t += period, ++kicks)
        {
            const double apart = statsOf (r.after.gain, tickAt (t + 0.010), tickAt (t + 0.100)).mean - statsOf (r.before.gain, tickAt (t + 0.010), tickAt (t + 0.100)).mean;
            body += apart;
            worst = std::max (worst, std::abs (apart));
        }
        body /= kicks;
        std::printf ("    measured kicks at -8 dBFS over a chord, Boost %.0f %%: body %+.3f dB (worst kick %.2f)\n", 100.0 * boost, body, worst);
        CHECK_NEAR (body, today, 0.05);
    }
}

TEST_CASE ("DynamicEq steady gain: boomy bass lines, voices and 808s keep their average reduction within 0.5 dB")
{
    struct Row
    {
        const char* what;
        std::vector<float> x;
    };
    const Row rows[] = {
        { "a bass line on a 120 Hz resonance", boomyLine (15.0) },
        { "a booming voice", boomyVoice (15.0, -14.0) },
        { "an 808 at 55 Hz", every (15.0, 1.875, [] (double t, int) { return bassNote (t, 55.0, 1.7, 0.55, 0.6); }) },
        { "an 808 at 110 Hz", every (15.0, 0.9375, [] (double t, int) { return bassNote (t, 110.0, 0.9, 0.45, 0.35); }) },
    };
    for (const double boost : { 0.35, 1.0 })
        for (const auto& row : rows)
        {
            const Both r = renderBoth (row.x, deBoom (false, boost));
            const size_t from = tickAt (2.0);
            const double before = statsOf (r.before.gain, from, r.before.gain.size()).mean, after = statsOf (r.after.gain, from, r.after.gain.size()).mean;
            const double beforeW = weightedGain (r.before.gain, row.x, from), afterW = weightedGain (r.after.gain, row.x, from);
            std::printf ("    measured %s, Boost %.0f %%: average %.2f -> %.2f dB, on the sound's energy %.2f -> %.2f dB\n", row.what, 100.0 * boost,
                         before, after, beforeW, afterW);
            CHECK_LE (beforeW, -0.5); // it does tame
            CHECK_NEAR (after, before, 0.5);
            CHECK_NEAR (afterW, beforeW, 0.5);
        }
}

TEST_CASE ("DynamicEq steady gain: a new boom over a chord is caught no later than before + 10 ms")
{
    // A 120 Hz tone that enters 3, 6 or 10 dB over the threshold after 5 s of
    // a chord under the threshold (-24 dBFS) or on it (-18 dBFS), at six
    // moments of the chord. Caught: 90 % of the way from the chord's average
    // cut to the cut 0.3 s later.
    for (const double bedDb : { -24.0, -18.0 })
    {
        const auto bed = chord (6.6, bedDb);
        for (const double boost : { 0.35, 1.0 })
            for (const double over : { 3.0, 6.0, 10.0 })
            {
                double before = 0.0, after = 0.0;
                for (int e = 0; e < 6; ++e)
                {
                    const double at = 5.0 + 0.17 * e, amplitude = std::pow (10.0, (-14.0 + over) / 20.0);
                    auto x = bed;
                    x.resize (static_cast<size_t> ((at + 0.4) * kFs));
                    for (size_t i = static_cast<size_t> (at * kFs); i < x.size(); ++i)
                        x[i] += static_cast<float> (amplitude * std::sin (kTwoPi * 120.0 * (static_cast<double> (i) / kFs - at)));
                    const Both r = renderBoth (x, deBoom (false, boost));
                    const double start = statsOf (r.before.gain, tickAt (at - 1.0), tickAt (at)).mean;
                    const double end = statsOf (r.before.gain, tickAt (at + 0.25), tickAt (at + 0.35)).mean;
                    const auto caught = [&] (const std::vector<float>& g) {
                        size_t i = tickAt (at);
                        while (i < g.size() && static_cast<double> (g[i]) > start + 0.9 * (end - start))
                            ++i;
                        return 1000.0 * (static_cast<double> (i) / kTick - at);
                    };
                    before += caught (r.before.gain) / 6.0;
                    after += caught (r.after.gain) / 6.0;
                }
                std::printf ("    measured a boom %.0f dB over the threshold on a chord at %.0f dBFS, Boost %.0f %%: caught after %.1f -> %.1f ms\n", over,
                             bedDb, 100.0 * boost, before, after);
                CHECK_LE (after, before + 10.0);
            }
    }
}

TEST_CASE ("DynamicEq steady gain: sibilants of a voice alone are tamed as before, over music within 0.3 dB on average")
{
    // 90 ms bursts of high-passed noise twice a second.
    auto noise = whiteNoise (480000, 1.0f, 99);
    float previous = 0.0f;
    for (auto& v : noise) // first difference: +6 dB per octave
        v -= std::exchange (previous, v);
    noise = scaled (std::move (noise), -20.0);
    auto sibilants = noise;
    for (size_t i = 0; i < sibilants.size(); ++i)
    {
        const double u = std::fmod (static_cast<double> (i) / kFs, 0.5) / 0.09;
        sibilants[i] = u < 1.0 ? static_cast<float> (sibilants[i] * std::min (1.0, u / 0.2) * std::min (1.0, (1.0 - u) / 0.3)) : 0.0f;
    }
    const auto inSibilants = [] (const std::vector<float>& g) {
        double sum = 0.0;
        for (double t = 4.0; t < 9.6; t += 0.5)
            sum += statsOf (g, tickAt (t), tickAt (t + 0.09)).mean;
        return sum / 12.0;
    };
    const Both alone = renderBoth (sibilants, deEsser (false));
    CHECK_LE (inSibilants (alone.before.gain), -1.0);
    CHECK_NEAR (inSibilants (alone.after.gain), inSibilants (alone.before.gain), 0.001);
    const Both over = renderBoth (mixed (sibilants, chord (10.0, -20.0)), deEsser (false));
    std::printf ("    measured sibilants: alone %.3f -> %.3f dB, over a chord %.3f -> %.3f dB\n", inSibilants (alone.before.gain),
                 inSibilants (alone.after.gain), inSibilants (over.before.gain), inSibilants (over.after.gain));
    CHECK_NEAR (inSibilants (over.after.gain), inSibilants (over.before.gain), 0.3);
}

TEST_CASE ("DynamicEq steady gain: 44.1 to 192 kHz hold the same gain; mono and stereo agree to the bit")
{
    double reference = 0.0;
    for (const double fs : { 48000.0, 44100.0, 96000.0, 192000.0 })
    {
        const auto x = chord (5.0, -18.0, fs);
        DynEqBandParams p = deBoom (true);
        const Render after = render (p, x, fs, 1);
        p.steadyGain = false;
        const Render before = render (p, x, fs, 1);
        const size_t from = after.gain.size() * 3 / 5; // the last two of the chord's 1 s periods
        const Stats b = statsOf (before.gain, from, before.gain.size()), a = statsOf (after.gain, from, after.gain.size());
        std::printf ("    measured %.1f kHz: average %.3f -> %.3f dB, movement %.3f -> %.3f dB\n", fs / 1000.0, b.mean, a.mean, b.ride, a.ride);
        CHECK_LE (a.ride, 0.12 * b.ride);
        CHECK_NEAR (a.mean, b.mean, 0.05);
        if (fs == 48000.0)
            reference = a.mean;
        CHECK_NEAR (a.mean, reference, 0.03);
    }
    const auto x = chord (3.0, -18.0);
    const Render mono = render (deBoom (true), x, kFs, 1), stereo = render (deBoom (true), x, kFs, 2);
    CHECK (mono.out == stereo.out);
}

TEST_CASE ("DynamicEq steady gain: blocks of 1, 64, 480 and 4096 samples give the same output; prepare and reset start afresh")
{
    const auto x = mixed (chord (2.0, -18.0), every (2.0, 0.8, [] (double t, int) { return kick (t, -6.0); }));
    const Render reference = render (deBoom (true), x);
    for (const int block : { 1, 64, 480, 4096 })
        CHECK (render (deBoom (true), x, kFs, 1, block).out == reference.out);

    DynamicEq eq;
    ProcessSpec spec;
    spec.sampleRate = kFs;
    spec.numChannels = 1;
    spec.maxBlockSize = 512;
    eq.setBand (0, deBoom (true));
    eq.prepare (spec);
    const auto run = [&] {
        Planar buf (1, static_cast<int> (x.size()));
        std::copy (x.begin(), x.end(), buf.ch[0].begin());
        processInBlocks (eq, buf, 512);
        return buf.ch[0];
    };
    CHECK (run() == reference.out);
    eq.reset();
    CHECK (run() == reference.out);
    spec.sampleRate = 96000.0;
    eq.prepare (spec);
    run();
    spec.sampleRate = kFs;
    eq.prepare (spec);
    CHECK (run() == reference.out);
}

TEST_CASE ("DynamicEq steady gain: a new threshold or range is followed at once, and switching it on and off does not click")
{
    const auto x = chord (6.0, -18.0);
    // Every 0.5 s from 3 s on, one change; the gain per control interval.
    const auto run = [&x] (const std::function<DynEqBandParams (int)>& at) {
        DynamicEq eq;
        ProcessSpec spec;
        spec.sampleRate = kFs;
        spec.numChannels = 1;
        spec.maxBlockSize = 64;
        eq.setBand (0, at (0));
        eq.prepare (spec);
        Planar buf (1, static_cast<int> (x.size()));
        std::copy (x.begin(), x.end(), buf.ch[0].begin());
        std::vector<float> gain;
        for (int pos = 0, tick = 0; pos < buf.numSamples(); pos += 16, ++tick)
        {
            if (tick % 1500 == 0)
                eq.setBand (0, at (std::max (0, tick / 1500 - 5)));
            eq.process (buf.block (pos, 16));
            gain.push_back (eq.getBandGainDb (0));
        }
        return gain;
    };
    const auto step = [] (const std::vector<float>& g) {
        double m = 0.0;
        for (size_t i = tickAt (1.0) + 1; i < g.size(); ++i)
            m = std::max (m, static_cast<double> (std::abs (g[i] - g[i - 1])));
        return m;
    };
    // The threshold 6 dB down at 3 s: the held gain moves on with the plain one.
    const auto lowered = [] (bool steady) {
        return [steady] (int k) {
            DynEqBandParams p = deBoom (steady, 1.0);
            p.thresholdDb = k == 0 ? -14.0f : -20.0f;
            return p;
        };
    };
    const auto before = run (lowered (false)), after = run (lowered (true));
    const size_t settled = tickAt (3.2);
    std::printf ("    measured a threshold 6 dB down: 0.2 s later %.2f dB, the plain band %.2f dB\n", static_cast<double> (after[settled]),
                 static_cast<double> (before[settled]));
    CHECK_LE (static_cast<double> (after[settled]), statsOf (after, tickAt (2.5), tickAt (3.0)).mean - 1.0);
    CHECK_LE (std::abs (after[settled] - before[settled]), 0.05f);
    // The switch itself, twice a second: no step beyond the ones a kick makes.
    const double hop = step (run ([] (int k) { return deBoom (k % 2 == 1, 1.0); }));
    const double plain = step (run ([] (int) { return deBoom (false, 1.0); }));
    std::printf ("    measured the largest step per control interval (0.33 ms): %.4f dB with the switch, %.4f dB without\n", hop, plain);
    CHECK_LE (hop, plain + 0.12);
}

TEST_CASE ("DynamicEq steady gain: silence, a stop and a NaN leave the band at rest; expanders ignore it")
{
    auto x = chord (4.0, -18.0);
    std::fill (x.begin() + 96000, x.end(), 0.0f);
    const Render r = render (deBoom (true), x);
    CHECK (r.gain.back() == 0.0f);
    CHECK (std::all_of (x.begin() + 96000, x.end(), [] (float v) { return v == 0.0f; }));
    CHECK (r.out.back() == 0.0f);
    for (size_t i = r.out.size() - 4800; i < r.out.size(); ++i)
        CHECK (r.out[i] == 0.0f || std::abs (r.out[i]) >= std::numeric_limits<float>::min());

    auto broken = chord (3.0, -18.0);
    broken[48000] = std::numeric_limits<float>::quiet_NaN();
    broken[60000] = std::numeric_limits<float>::infinity();
    const Render b = render (deBoom (true), broken);
    CHECK (std::all_of (b.out.begin() + 60064, b.out.end(), [] (float v) { return std::isfinite (v); }));
    CHECK_LE (std::abs (static_cast<double> (b.gain.back()) - statsOf (b.gain, tickAt (2.5), tickAt (3.0)).mean), 0.2);

    for (const DynEqMode mode : { DynEqMode::BoostAbove, DynEqMode::CutBelow, DynEqMode::CueLift })
    {
        DynEqBandParams p = deBoom (false, 1.0);
        p.mode = mode;
        const auto y = chord (2.0, -18.0);
        const Render plain = render (p, y);
        p.steadyGain = true;
        CHECK (render (p, y).out == plain.out);
    }
}

TEST_CASE ("DynamicEq steady gain: Music holds a user's band and the de-boom band on a chord, Gaming leaves its bands as they were")
{
    // The same band 0 in both modes, on the same chord, everything else off.
    const auto ride = [] (param::ModeValue mode, int band) {
        param::ParameterStore store;
        for (int id : { param::GateOn, param::EqOn, param::BassOn, param::ClarityOn, param::SaturationOn, param::SpatialOn, param::VirtualizerOn,
                        param::CompressorOn, param::MaximizerOn })
            store.set (id, 0.0f);
        store.set (param::Mode, static_cast<float> (mode));
        store.set (param::BoostIntensity, 0.35f);
        store.set (param::DynEqOn, 1.0f);
        store.set (param::dyn (0, param::DynFieldOn), 1.0f);
        store.set (param::dyn (0, param::DynFieldMode), static_cast<float> (DynEqMode::CutAbove));
        store.set (param::dyn (0, param::DynFieldFreq), 120.0f);
        store.set (param::dyn (0, param::DynFieldQ), 1.0f);
        store.set (param::dyn (0, param::DynFieldThreshold), -14.0f);
        store.set (param::dyn (0, param::DynFieldRatio), 2.5f);
        store.set (param::dyn (0, param::DynFieldRange), 4.0f);
        store.set (param::dyn (0, param::DynFieldAttack), 10.0f);
        store.set (param::dyn (0, param::DynFieldRelease), 150.0f);
        ProcessingChain chain (store);
        chain.prepare ({ kFs, 48, 2 });
        const auto x = chord (6.0, -18.0);
        std::vector<float> l (48), r (48), gain;
        for (size_t pos = 0; pos + 48 <= x.size(); pos += 48)
        {
            std::copy (x.begin() + static_cast<std::ptrdiff_t> (pos), x.begin() + static_cast<std::ptrdiff_t> (pos + 48), l.begin());
            r = l;
            float* ch[] = { l.data(), r.data() };
            chain.process (AudioBlock (ch, 2, 48));
            gain.push_back (chain.meters().dynEqGainDb[static_cast<size_t> (band)].load());
        }
        return statsOf (gain, gain.size() * 2 / 3, gain.size());
    };
    const Stats gaming = ride (param::ModeValue::Gaming, 0), music = ride (param::ModeValue::Music, 0), boom = ride (param::ModeValue::Music, 6);
    std::printf ("    measured on a chord: a user band moves %.3f dB in Gaming, %.3f dB in Music; the de-boom band %.3f dB\n", gaming.ride, music.ride,
                 boom.ride);
    CHECK_GE (gaming.ride, 0.2);
    CHECK_LE (music.ride, 0.1 * gaming.ride);
    CHECK_LE (boom.ride, 0.05);
    CHECK_LE (boom.mean, -0.2);
}
