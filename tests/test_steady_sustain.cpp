// docs/13 S18: steadier pads and bass chords.
//
// ChordHold on its own (levels in, a level out), the bass engine with it
// (dense chords in eight phase sets, kicks over chords and notes against the
// protection as docs/13 S11 left it), Clarity's bells and air exciter with
// ClarityParams::steadySustain (wide pads in eight phase sets, hits against
// the module without it), and the chain, which switches both on in Music.
#include "SteadyQuality.h"
#include "TestFramework.h"
#include "TestSignals.h"

#include "flub/dsp/BassEngine.h"
#include "flub/dsp/ChordHold.h"
#include "flub/dsp/ClarityEnhancer.h"
#include "flub/engine/Parameters.h"
#include "flub/engine/ProcessingChain.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <functional>
#include <limits>
#include <memory>
#include <string>
#include <utility>
#include <vector>

using namespace flub;
using namespace flubtest;

namespace
{
constexpr double kFs = 48000.0;
constexpr double kTick = 3000.0; // control ticks per second at 48 kHz
constexpr double kFall = 57.9;   // dB per second: a 150 ms release
using Signal = std::vector<float>;

int at (double seconds, double fs = kFs) { return static_cast<int> (std::lround (seconds * fs)); }

//==============================================================================
// ChordHold alone.

struct Level
{
    double db = -160.0;    // the detector's level; SustainHold's is taken as the same
    double powerDb = -160.0;
    bool hit = false;
};

std::vector<float> chordHeld (const std::vector<Level>& in, std::vector<bool>* holding = nullptr)
{
    ChordHold h;
    h.prepare (kTick, kFall);
    std::vector<float> out;
    out.reserve (in.size());
    for (const auto& v : in)
    {
        const auto db = static_cast<float> (v.db);
        out.push_back (h.process (db, static_cast<float> (std::pow (10.0, v.powerDb / 10.0)), db, v.hit));
        if (holding != nullptr)
            holding->push_back (h.isHolding());
    }
    return out;
}

std::vector<Level> levels (double seconds, const std::function<Level (double)>& f)
{
    std::vector<Level> v (static_cast<size_t> (seconds * kTick));
    for (size_t i = 0; i < v.size(); ++i)
        v[i] = f (static_cast<double> (i) / kTick);
    return v;
}

/** A chord's level: 9 beats a second whose peaks lie 0 to 3.5 dB under `top`, in an order that repeats after 0.89 s. */
double unevenBeats (double t, double top)
{
    static constexpr double kPeaks[8] = { 0.0, -2.6, -1.1, -3.5, -0.4, -3.0, -1.9, -2.2 };
    const double x = t * 9.0, frac = x - std::floor (x);
    return top + kPeaks[static_cast<int> (std::floor (x)) % 8] - 0.4 * (1.0 - std::cos (kTwoPi * (frac - 0.5)));
}

double rangeOf (const std::vector<float>& v, double from, double to)
{
    const auto [lo, hi] = std::minmax_element (v.begin() + static_cast<std::ptrdiff_t> (from * kTick), v.begin() + static_cast<std::ptrdiff_t> (to * kTick));
    return static_cast<double> (*hi - *lo);
}

//==============================================================================
// Signals.

void toPeak (Signal& x, double db)
{
    float peak = 0.0f;
    for (float v : x)
        peak = std::max (peak, std::abs (v));
    for (auto& v : x)
        v *= static_cast<float> (std::pow (10.0, db / 20.0)) / peak;
}

/** One second of sines at whole Hz (a table, so it is exactly periodic), tiled. */
struct Tones
{
    explicit Tones (double sampleRate) : fs (sampleRate), period (static_cast<size_t> (at (1.0, sampleRate))), sum (period, 0.0), table (period)
    {
        for (size_t i = 0; i < period; ++i)
            table[i] = std::sin (kTwoPi * static_cast<double> (i) / static_cast<double> (period));
    }
    void add (int hz, double amplitude, double phase)
    {
        size_t p = static_cast<size_t> (std::lround ((phase / kTwoPi - std::floor (phase / kTwoPi)) * static_cast<double> (period))) % period;
        for (auto& v : sum)
        {
            v += amplitude * table[p];
            p = (p + static_cast<size_t> (hz)) % period;
        }
        power += 0.5 * amplitude * amplitude;
        hzs.push_back (hz);
    }
    Signal tiled (double seconds, double rmsDb) const
    {
        const double g = std::pow (10.0, rmsDb / 20.0) / std::sqrt (power);
        Signal x (static_cast<size_t> (at (seconds, fs)));
        for (size_t i = 0; i < x.size(); ++i)
            x[i] = static_cast<float> (g * sum[i % period]);
        return x;
    }
    double fs;
    size_t period;
    std::vector<double> sum, table;
    std::vector<int> hzs;
    double power = 0.0;
};

/** The audit's dense chord (docs/13 S10): 31 tones 40 Hz .. 16 kHz, 1 / sqrt f, `seed`'s phases. */
Tones denseChord (uint32_t seed, double fs = kFs)
{
    Tones t (fs);
    FastRandom rng (seed);
    for (int k = 0; k <= 30; ++k)
    {
        const int hz = static_cast<int> (std::lround (40.0 * std::pow (400.0, k / 30.0)));
        t.add (hz, 1.0 / std::sqrt (static_cast<double> (hz)), kPi * static_cast<double> (rng.nextBipolar()));
    }
    return t;
}

/** One side of a pad: saws on three notes up to `maxHz` with free phases over a 55 Hz sine (whole Hz, so its two sides differ by 1 Hz). */
Tones padSide (uint32_t seed, int detuneHz, double fs = kFs, double maxHz = 15000.0)
{
    Tones t (fs);
    FastRandom rng (seed);
    for (const int root : { 220, 262, 330 })
        for (int k = 1; k * (root + detuneHz) < maxHz; ++k)
            t.add (k * (root + detuneHz), 1.0 / k, kPi * static_cast<double> (rng.nextBipolar()));
    t.add (55, 1.5, 0.0);
    return t;
}

/** What lies on none of the tones over the last second (20 Hz .. 20 kHz), dB re all of it. */
double restDb (const Signal& y, const Tones& t)
{
    const int n = static_cast<int> (t.period);
    cli::ExactSpectrum spectrum (n);
    std::vector<double> p, none;
    spectrum.power (y.data() + y.size() - static_cast<size_t> (n), nullptr, p, none);
    std::vector<bool> tone (p.size(), false);
    for (const int hz : t.hzs)
        tone[static_cast<size_t> (hz)] = true;
    double all = 0.0, rest = 0.0;
    for (size_t k = 20; k <= 20000; ++k)
    {
        all += p[k];
        rest += tone[k] ? 0.0 : p[k];
    }
    return 10.0 * std::log10 (std::max (1.0e-30, rest / all));
}

struct Hits
{
    std::string name;
    Signal x;
    std::vector<int> onsets;
};

/** `hit (index, t)` every `period` seconds, over `bed`. */
Hits train (const std::string& name, double period, double seconds, const std::function<double (int, double)>& hit, const Signal& bed = {}, double fs = kFs)
{
    Hits h;
    h.name = name;
    h.x = bed;
    h.x.resize (static_cast<size_t> (at (seconds, fs)));
    for (int k = 0; at (k * period, fs) < static_cast<int> (h.x.size()); ++k)
        h.onsets.push_back (at (k * period, fs));
    for (size_t k = 0; k < h.onsets.size(); ++k)
        for (int i = h.onsets[k]; i < static_cast<int> (h.x.size()) && i < (k + 1 < h.onsets.size() ? h.onsets[k + 1] : i + 1); ++i)
            h.x[static_cast<size_t> (i)] += static_cast<float> (hit (static_cast<int> (k), (i - h.onsets[k]) / fs));
    return h;
}

/** The E04 kick: a 130 -> 50 Hz chirp, e^-18t, -6 dBFS. */
double kick (int, double t) { return 0.5 * std::exp (-18.0 * t) * std::sin (kTwoPi * (50.0 + 80.0 * std::exp (-30.0 * t)) * t); }

/** A plucked saw: 3 ms attack, 90 ms decay, partials to 14 kHz as a naive ramp smoothed over one sample. */
double pluck (int index, double t)
{
    const double f = 220.0 * std::pow (2.0, (index * 5 % 12) / 12.0), p = std::fmod (f * t + 0.31 * index, 1.0);
    return 0.35 * (2.0 * p - 1.0) * std::min (1.0, t / 0.003) * std::exp (-t / 0.09);
}

/** Energy of x in [a, b), dB. */
double energyDb (const Signal& x, int a, int b)
{
    double e = 1.0e-14;
    for (int i = a; i < b; ++i)
        e += static_cast<double> (x[static_cast<size_t> (i)]) * x[static_cast<size_t> (i)];
    return 10.0 * std::log10 (e);
}

Signal highPassed (const Signal& x, double hz, double fs = kFs)
{
    Signal y = x;
    for (const double q : { 0.54119610, 1.30656296 })
    {
        const auto c = SvfCoeffs::make (FilterType::HighPass, hz, q, 0.0, fs);
        SvfState s;
        for (auto& v : y)
            v = svfTick (c, s, v);
    }
    return y;
}

//==============================================================================
// The bass engine.

/** What Synthwave gives the shelf in the chain at 30 % Boost. */
BassEngineParams synthwaveShelf (bool hold = true)
{
    BassEngineParams p;
    p.boostDb = 6.3f;
    p.boostFrequency = 55.0f;
    p.protectThresholdDb = -4.0f;
    p.chordHold = hold;
    return p;
}

/** ... and Electronic & Ambient. */
BassEngineParams electronicShelf (bool hold = true)
{
    auto p = synthwaveShelf (hold);
    p.boostDb = 5.8f;
    p.boostFrequency = 50.0f;
    return p;
}

struct Run
{
    Signal out;
    std::vector<double> withdrawal; // dB, one per control tick (16 samples)
};

Run runBass (const BassEngineParams& p, const Signal& x, double fs = kFs, int channels = 1, int block = 16)
{
    BassEngine be;
    be.setParams (p);
    be.prepare ({ fs, 4096, channels });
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

void checkChords (const char* what, const std::function<BassEngineParams (bool)>& shelf)
{
    double loudestWas = -300.0;
    for (uint32_t seed = 1; seed <= 8; ++seed)
    {
        const auto chord = denseChord (seed);
        const auto x = chord.tiled (6.0, -12.0);
        const double was = restDb (runBass (shelf (false), x).out, chord), is = restDb (runBass (shelf (true), x).out, chord);
        std::printf ("    measured %s's shelf, dense chords at -12 dBFS, phases %u: %.1f -> %.1f dB\n", what, seed, was, is);
        CHECK_LE (is, -70.0);
        loudestWas = std::max (loudestWas, was);
    }
    CHECK_GE (loudestWas, -30.0); // the gap: the hold for even beats alone (docs/13 S11)
}

/** Kicks at -6 dBFS peak over a sustained bass: the first 10 ms and the 140 ms after them against the engine without the hold. */
void checkKicksOver (const std::string& name, const Signal& bed, double seconds)
{
    double onset = 0.0, body = 0.0;
    for (const double bpm : { 60.0, 80.0, 100.0, 128.0, 140.0, 175.0 })
    {
        const auto h = train (name, 60.0 / bpm, seconds, kick, bed);
        const auto was = runBass (synthwaveShelf (false), h.x).out, is = runBass (synthwaveShelf (true), h.x).out;
        for (const int on : h.onsets)
            if (on >= at (1.0) && on + at (0.150) <= static_cast<int> (h.x.size()))
            {
                onset = std::max (onset, std::abs (energyDb (is, on, on + at (0.010)) - energyDb (was, on, on + at (0.010))));
                body = std::max (body, std::abs (energyDb (is, on + at (0.010), on + at (0.150)) - energyDb (was, on + at (0.010), on + at (0.150))));
            }
    }
    std::printf ("    measured %s, 60 to 175 kicks a minute: the first 10 ms within %.3f dB of the engine without the hold, 10-150 ms within %.3f dB\n", name.c_str(),
                 onset, body);
    CHECK_LE (onset, 0.2);
    CHECK_LE (body, 0.2);
}

//==============================================================================
// Clarity.

/** Flubsound Signature's Clarity in the chain. */
ClarityParams signatureClarity (bool steady = true)
{
    ClarityParams p;
    p.attackDb = 1.62f;
    p.attackHighDb = 0.26f;
    p.presence = 0.358f;
    p.air = 0.2f;
    p.deMud = 0.2f;
    p.onsetGate = true;
    p.steadySustain = steady;
    return p;
}

/** Synthwave's: Relative presence, no de-mud. */
ClarityParams synthwaveClarity (bool steady = true)
{
    auto p = signatureClarity (steady);
    p.attackDb = 0.75f;
    p.attackHighDb = 0.0f;
    p.presence = 0.427f;
    p.presenceFrequency = 3000.0f;
    p.presenceMode = PresenceMode::Relative;
    p.air = 0.256f;
    p.deMud = 0.0f;
    return p;
}

std::vector<Signal> runClarity (const ClarityParams& p, const std::vector<Signal>& x, double fs = kFs, int block = 512, float* distortionDb = nullptr)
{
    ClarityEnhancer ce;
    ce.setParams (p);
    ce.prepare ({ fs, 4096, static_cast<int> (x.size()) });
    Planar buf (static_cast<int> (x.size()), static_cast<int> (x[0].size()));
    for (size_t c = 0; c < x.size(); ++c)
        std::copy (x[c].begin(), x[c].end(), buf.ch[c].begin());
    processInBlocks (ce, buf, block);
    if (distortionDb != nullptr)
        *distortionDb = ce.getDistortionDb();
    return { buf.ch.begin(), buf.ch.end() };
}

Signal runClarityMono (const ClarityParams& p, const Signal& x, double fs = kFs, int block = 512) { return runClarity (p, { x }, fs, block)[0]; }

void checkPads (const char* what, const std::function<ClarityParams (bool)>& params, uint32_t from, uint32_t to)
{
    for (uint32_t seed = from; seed <= to; ++seed)
    {
        const auto l = padSide (seed, 0), r = padSide (seed + 100, 1);
        const std::vector<Signal> x { l.tiled (6.0, -18.0), r.tiled (6.0, -18.0) };
        const auto was = runClarity (params (false), x), is = runClarity (params (true), x);
        const double before = std::max (restDb (was[0], l), restDb (was[1], r)), after = std::max (restDb (is[0], l), restDb (is[1], r));
        std::printf ("    measured %s's Clarity on a wide pad, phases %u: %.1f -> %.1f dB\n", what, seed, before, after);
        CHECK_GE (before, -55.0);
        CHECK_LE (after, -100.0);
    }
}

/** Every onset past 1 s, full band and over 2 and 7 kHz, first 10 ms and 10 - 100 ms: Clarity against itself without steadySustain. */
void checkHits (const Hits& h)
{
    for (const auto& params : { signatureClarity, synthwaveClarity })
    {
        const auto was = runClarityMono (params (false), h.x), is = runClarityMono (params (true), h.x);
        double worst = 0.0;
        for (const double hz : { 0.0, 2000.0, 7000.0 })
        {
            const auto a = hz > 0.0 ? highPassed (was, hz) : was, b = hz > 0.0 ? highPassed (is, hz) : is;
            for (const int on : h.onsets)
                for (const auto& [t0, t1] : { std::pair { 0.0, 0.010 }, std::pair { 0.010, 0.100 } })
                    if (on >= at (1.0) && on + at (t1) <= static_cast<int> (h.x.size()))
                    {
                        const double level = energyDb (a, on + at (t0), on + at (t1));
                        if (level > -50.0) // something is there: the first 10 ms at -77 dBFS RMS or louder
                            worst = std::max (worst, std::abs (energyDb (b, on + at (t0), on + at (t1)) - level));
                    }
        }
        std::printf ("    measured %s, %s: every onset within %.3f dB, full band and over 2 and 7 kHz\n", h.name.c_str(),
                     params (true).presenceMode == PresenceMode::Relative ? "Synthwave" : "Signature", worst);
        CHECK_LE (worst, 0.3);
    }
}

Signal noise (double seconds, uint32_t seed, double rmsDb)
{
    Signal x (static_cast<size_t> (at (seconds)));
    FastRandom rng (seed);
    double b0 = 0.0, b1 = 0.0, b2 = 0.0, power = 0.0;
    for (auto& v : x) // pink (Kellet's economy filter)
    {
        const double w = static_cast<double> (rng.nextBipolar());
        b0 = 0.99765 * b0 + w * 0.0990460;
        b1 = 0.96300 * b1 + w * 0.2965164;
        b2 = 0.57000 * b2 + w * 1.0526913;
        v = static_cast<float> (b0 + b1 + b2 + w * 0.1848);
        power += static_cast<double> (v) * v;
    }
    const double g = std::pow (10.0, rmsDb / 20.0) / std::sqrt (power / static_cast<double> (x.size()));
    for (auto& v : x)
        v *= static_cast<float> (g);
    return x;
}
} // namespace

//==============================================================================
TEST_CASE ("ChordHold (docs/13 S18): uneven beats at a steady power are held at their loudest from 1.2 s on")
{
    std::vector<bool> holding;
    const auto in = levels (8.0, [] (double t) { return Level { unevenBeats (t, -6.0), -12.0 }; });
    const auto out = chordHeld (in, &holding);
    const double free = rangeOf (out, 0.2, 1.0), range = rangeOf (out, 4.0, 8.0);
    std::printf ("    measured beats whose peaks lie 3.5 dB apart: the level moves %.2f dB, held %.4f dB\n", free, range);
    CHECK_GE (free, 3.5);
    CHECK_LE (range, 0.01);
    CHECK_NEAR (out.back(), -6.0, 0.01);
    size_t first = 0;
    while (first < holding.size() && ! holding[first])
        ++first;
    CHECK_GE (static_cast<double> (first) / kTick, 1.2);
    CHECK_LE (static_cast<double> (first) / kTick, 1.7);
    for (size_t i = 0; i < in.size(); ++i)
        if (out[i] < static_cast<float> (in[i].db) || (i < first && out[i] != static_cast<float> (in[i].db)))
        {
            CHECK (out[i] >= static_cast<float> (in[i].db));
            CHECK (i >= first || out[i] == static_cast<float> (in[i].db)); // before: to the bit
            break;
        }
}

TEST_CASE ("ChordHold (docs/13 S18): a steady note, a decay, a swell, a power that swings, kicks 343 ms to 1 s apart and beats with a hit a second pass to the bit")
{
    const auto spaced = [] (double t, double period) { return std::max (-9.0, -5.0 - 58.0 * std::fmod (t, period)); };
    struct Row
    {
        const char* what;
        std::function<Level (double)> f;
    };
    const Row rows[] = {
        { "a steady note", [] (double) { return Level { -6.0, -9.0 }; } },
        { "a note decaying at 14 dB/s, beating", [] (double t) { return Level { unevenBeats (t, -3.0 - 14.0 * t), -9.0 - 14.0 * t }; } },
        { "beats that swell by 2 dB a second", [] (double t) { return Level { unevenBeats (t, -20.0 + 2.0 * t), -26.0 + 2.0 * t }; } },
        { "beats whose power swings by 4 dB (a wide reese)", [] (double t) { return Level { unevenBeats (t, -6.0), -12.0 + 2.0 * std::sin (kTwoPi * t) }; } },
        { "kicks 1 s apart over a note, steady power", [&] (double t) { return Level { spaced (t, 1.0), -12.0 }; } },
        { "kicks 469 ms apart over a note, steady power", [&] (double t) { return Level { spaced (t, 0.469), -12.0 }; } },
        { "kicks 343 ms apart over a note, steady power", [&] (double t) { return Level { spaced (t, 0.343), -12.0 }; } },
        { "beats with a hit a second", [] (double t) { return Level { unevenBeats (t, -6.0), -12.0, std::fmod (t, 1.0) < 0.02 }; } },
    };
    for (const auto& row : rows)
    {
        const auto in = levels (6.0, row.f);
        const auto out = chordHeld (in);
        size_t different = 0;
        for (size_t i = 0; i < in.size(); ++i)
            different += out[i] == static_cast<float> (in[i].db) ? 0u : 1u;
        std::printf ("    measured %s: %zu of %zu ticks differ\n", row.what, different, in.size());
        CHECK (different == 0);
    }
}

TEST_CASE ("ChordHold (docs/13 S18): a chord that stops lets go at the detector's release, at most 80 ms later; a hit, a step down, NaN and reset leave nothing behind")
{
    // It stops at 4 s, the detector falling at 58 dB/s, the power faster.
    const auto stops = levels (6.0, [] (double t) { return t < 4.0 ? Level { unevenBeats (t, -6.0), -12.0 } : Level { -8.0 - kFall * (t - 4.0), -12.0 - 90.0 * (t - 4.0) }; });
    const auto out = chordHeld (stops);
    double later = 0.0;
    for (size_t i = static_cast<size_t> (4.0 * kTick); i < out.size(); ++i)
        later = std::max (later, (static_cast<double> (out[i]) - stops[i].db) / kFall);
    std::printf ("    measured a chord that stops: the held level is at most %.0f ms behind the detector's\n", later * 1000.0);
    CHECK_LE (later, 0.080);

    // A hit ends it: 4.5 dB at the most, gone in 80 ms.
    const auto struck = levels (6.0, [] (double t) { return Level { unevenBeats (t, -6.0), -12.0, t >= 4.0 && t < 4.02 }; });
    const auto after = chordHeld (struck);
    size_t held = 0;
    for (size_t i = static_cast<size_t> (4.1 * kTick); i < static_cast<size_t> (5.1 * kTick); ++i)
        held += after[i] == static_cast<float> (struck[i].db) ? 0u : 1u;
    CHECK (held == 0);

    ChordHold h;
    h.prepare (kTick, kFall);
    const auto chord = levels (4.0, [] (double t) { return Level { unevenBeats (t, -6.0), -12.0 }; });
    const auto run = [&] {
        std::vector<float> v;
        for (const auto& l : chord)
            v.push_back (h.process (static_cast<float> (l.db), 0.0631f, static_cast<float> (l.db), l.hit));
        return v;
    };
    const auto fresh = run();
    CHECK (h.isHolding());
    for (const float bad : { std::numeric_limits<float>::quiet_NaN(), std::numeric_limits<float>::infinity() })
    {
        CHECK (h.process (-6.0f, bad, -6.0f, false) == -6.0f);
        CHECK (! h.isHolding());
        CHECK (run() == fresh); // as new
    }
    h.reset();
    CHECK (! h.isHolding());
    CHECK (run() == fresh);
}

//==============================================================================
TEST_CASE ("Bass protection (docs/13 S18): dense chords at -12 dBFS leave -70 dB or less through Synthwave's shelf in eight phase sets (-25 to -39 dB in six of them before)")
{
    checkChords ("Synthwave", synthwaveShelf);
}

TEST_CASE ("Bass protection (docs/13 S18): dense chords at -12 dBFS leave -70 dB or less through Electronic & Ambient's shelf in eight phase sets (-26 to -40 dB in six of them before)")
{
    checkChords ("Electronic & Ambient", electronicShelf);
}

TEST_CASE ("Bass protection (docs/13 S18): kicks keep their boost - over a chord 24, 18 and 12 dB down")
{
    for (const double db : { -24.0, -18.0, -12.0 })
        checkKicksOver ("kicks over a chord at " + std::to_string (static_cast<int> (db)) + " dBFS RMS", denseChord (4).tiled (5.0, db), 5.0);
}

TEST_CASE ("Bass protection (docs/13 S18): kicks keep their boost - over one sustained 55 Hz note, quieter, as loud and louder")
{
    for (const double db : { -14.0, -8.0, -6.0, -4.0 })
    {
        Tones note (kFs);
        note.add (55, 1.0, 0.0);
        checkKicksOver ("kicks over 55 Hz at " + std::to_string (static_cast<int> (db)) + " dBFS peak", note.tiled (5.0, db - 3.01), 5.0);
    }
}

TEST_CASE ("Bass protection (docs/13 S18): kicks alone and a rolling 16th bass are withdrawn as before, and the hold never gives level back")
{
    const auto kicks = train ("kicks", 60.0 / 128.0, 4.0, kick);
    CHECK (runBass (synthwaveShelf (true), kicks.x).out == runBass (synthwaveShelf (false), kicks.x).out); // to the bit

    const auto rolling = train ("16ths", 60.0 / 128.0 / 4.0, 5.0, [] (int, double t) {
        return 0.45 * std::exp (-t / 0.25) * std::clamp (t / 0.003, 0.0, 1.0) * std::clamp ((0.1172 - t) / 0.005, 0.0, 1.0) * std::sin (kTwoPi * 55.0 * t);
    });
    const auto chord = denseChord (8).tiled (5.0, -12.0);
    for (const auto* x : { &rolling.x, &chord })
    {
        const auto was = runBass (synthwaveShelf (false), *x).withdrawal, is = runBass (synthwaveShelf (true), *x).withdrawal;
        double deeper = 0.0, shallower = 0.0;
        for (size_t i = 0; i < was.size(); ++i)
        {
            deeper = std::max (deeper, is[i] - was[i]);
            shallower = std::max (shallower, was[i] - is[i]);
        }
        std::printf ("    measured %s: at most %.3f dB deeper, %.4f dB shallower\n", x == &chord ? "a dense chord" : "a rolling bass", deeper, shallower);
        CHECK_LE (shallower, 1.0e-3); // never more level into the stages after it
        CHECK_LE (deeper, x == &chord ? 4.5 : 0.05);
    }
}

TEST_CASE ("Bass protection (docs/13 S18): the boost comes back at most 80 ms later after a chord than without the hold")
{
    for (const uint32_t seed : { 2u, 4u })
    {
        auto x = denseChord (seed).tiled (5.0, -12.0);
        std::fill (x.begin() + at (3.5), x.end(), 0.0f);
        const auto recovery = [&] (bool hold) {
            const auto w = runBass (synthwaveShelf (hold), x).withdrawal;
            size_t i = w.size();
            while (i > 0 && w[i - 1] < 0.5)
                --i;
            CHECK (w.back() == 0.0);
            return (static_cast<double> (i) / kTick - 3.5) * 1000.0;
        };
        const double was = recovery (false), is = recovery (true);
        std::printf ("    measured a chord that stops, phases %u: withdrawal under 0.5 dB after %.0f -> %.0f ms\n", seed, was, is);
        CHECK_LE (is, was + 80.0);
    }
}

TEST_CASE ("Bass protection (docs/13 S18): dense chords at 44.1, 96 and 192 kHz")
{
    for (const double fs : { 44100.0, 96000.0, 192000.0 })
    {
        const auto chord = denseChord (4, fs);
        const double is = restDb (runBass (synthwaveShelf(), chord.tiled (4.0, -12.0), fs, 1, 512).out, chord);
        std::printf ("    measured a dense chord at %.1f kHz: %.1f dB\n", fs / 1000.0, is);
        CHECK_LE (is, -60.0);
    }
}

TEST_CASE ("Bass protection (docs/13 S18): a held chord with a hit renders the same in blocks of 1 to 4096 samples, mono as stereo, after a reset and after another rate; silence stays silent and NaN goes away")
{
    const auto h = train ("a kick at 0 and 2.2 s", 2.2, 2.6, kick, denseChord (4).tiled (2.6, -14.0));
    const auto ref = runBass (synthwaveShelf(), h.x, kFs, 2, 4096).out;
    for (const int block : { 1, 64, 441, 1024 })
        CHECK (runBass (synthwaveShelf(), h.x, kFs, 2, block).out == ref);
    CHECK (runBass (synthwaveShelf(), h.x, kFs, 1, 480).out == ref);

    BassEngine be;
    be.setParams (synthwaveShelf());
    be.prepare ({ 96000.0, 512, 2 });
    const auto play = [&] (bool poison) {
        Planar buf (2, static_cast<int> (h.x.size()));
        for (auto& c : buf.ch)
            std::copy (h.x.begin(), h.x.end(), c.begin());
        if (poison)
            buf.ch[0][static_cast<size_t> (at (1.8))] = std::numeric_limits<float>::quiet_NaN();
        processInBlocks (be, buf, 512);
        return buf.ch[0];
    };
    play (false);
    be.prepare ({ kFs, 512, 2 });
    CHECK (play (false) == ref);
    be.reset();
    CHECK (play (false) == ref);
    const auto poisoned = play (true);
    CHECK (std::all_of (poisoned.end() - at (0.5), poisoned.end(), [] (float v) { return std::isfinite (v); }));
    be.reset();
    CHECK (play (false) == ref);

    const Signal silence (static_cast<size_t> (at (2.0)));
    CHECK (runBass (synthwaveShelf(), silence).out == silence);
}

//==============================================================================
TEST_CASE ("Clarity (docs/13 S18): a wide pad leaves -100 dB or less through Signature's bells and exciter in eight phase sets (about -48 dB before) - phases 1 to 4")
{
    checkPads ("Signature", signatureClarity, 1, 4);
}

TEST_CASE ("Clarity (docs/13 S18): a wide pad leaves -100 dB or less through Signature's bells and exciter in eight phase sets (about -48 dB before) - phases 5 to 8")
{
    checkPads ("Signature", signatureClarity, 5, 8);
}

TEST_CASE ("Clarity (docs/13 S18): a wide pad leaves -100 dB or less through Synthwave's Relative presence and exciter in eight phase sets (about -46 dB before) - phases 1 to 4")
{
    checkPads ("Synthwave", synthwaveClarity, 1, 4);
}

TEST_CASE ("Clarity (docs/13 S18): a wide pad leaves -100 dB or less through Synthwave's Relative presence and exciter in eight phase sets (about -46 dB before) - phases 5 to 8")
{
    checkPads ("Synthwave", synthwaveClarity, 5, 8);
}

TEST_CASE ("Clarity (docs/13 S18): hits keep their lift within 0.3 dB - hats, plucks, consonants and kicks")
{
    FastRandom rng (77);
    checkHits (train ("16th hats", 0.117, 3.0, [&] (int, double t) { return 0.2 * std::exp (-t / 0.03) * static_cast<double> (rng.nextBipolar()); }));
    checkHits (train ("plucks", 0.234, 3.0, pluck));
    checkHits (train ("consonants before vowels", 0.3, 3.0, [&] (int, double t) {
        const double noisy = 0.12 * std::clamp (t / 0.01, 0.0, 1.0) * std::clamp ((0.09 - t) / 0.02, 0.0, 1.0) * static_cast<double> (rng.nextBipolar());
        const double u = t - 0.09, open = u < 0.0 ? 0.0 : std::min (1.0, u / 0.01) * std::exp (-u / 0.12);
        double vowel = 0.0;
        for (int k = 1; k <= 24; ++k)
            vowel += std::sin (kTwoPi * 130.0 * k * t) / (k * (1.0 + 0.04 * k * k));
        return noisy + 0.3 * open * vowel;
    }));
    checkHits (train ("kicks over a pad", 0.469, 3.0, kick, padSide (3, 0).tiled (3.0, -24.0)));
}

TEST_CASE ("Clarity (docs/13 S18): the exciter works in full on dull sounds and fades out where the highs are already there; what it leaves behind is less than 0.1 dB over 7 kHz")
{
    ClarityParams air;
    air.air = 0.5f;
    auto steady = air;
    steady.steadySustain = true;

    // Nothing of its own over 7 kHz: a 4.5 kHz tone, a saw that ends at 6 kHz.
    Tones tone (kFs), dull (kFs);
    tone.add (4500, 1.0, 0.0);
    for (int k = 1; k * 220 < 6000; ++k)
        dull.add (k * 220, 1.0 / k, 0.7 * k * k);
    for (const auto* t : { &tone, &dull })
    {
        const auto x = t->tiled (1.0, -20.0), a = runClarityMono (air, x), b = runClarityMono (steady, x);
        float moved = 0.0f, added = 0.0f;
        for (size_t i = static_cast<size_t> (at (0.5)); i < x.size(); ++i)
        {
            moved = std::max (moved, std::abs (a[i] - b[i]));
            added = std::max (added, std::abs (a[i] - x[i]));
        }
        CHECK (moved <= 1.0e-7f);
        CHECK (added >= 1.0e-3f); // it does add something
    }

    // A bright pad: it is out.
    const auto pad = padSide (5, 0);
    float with = 0.0f, without = 0.0f;
    runClarity (signatureClarity (false), { pad.tiled (2.0, -18.0) }, kFs, 512, &with);
    runClarity (signatureClarity (true), { pad.tiled (2.0, -18.0) }, kFs, 512, &without);
    std::printf ("    measured the exciter's harmonics on a bright pad: %.1f -> %.1f dB re the output\n", static_cast<double> (with), static_cast<double> (without));
    CHECK_GE (with, -55.0f);
    CHECK_LE (without, -120.0f);

    // Brightness: noise and pads, the whole band over 7 kHz.
    for (const auto& [name, x] : { std::pair<const char*, Signal> { "pink noise", noise (3.0, 5, -20.0) }, std::pair<const char*, Signal> { "a pad", pad.tiled (3.0, -18.0) },
                                   std::pair<const char*, Signal> { "a pad that ends at 9 kHz", padSide (5, 0, kFs, 9000.0).tiled (3.0, -18.0) } })
        for (const float amount : { 0.2f, 0.5f, 1.0f })
        {
            air.air = steady.air = amount;
            const auto a = highPassed (runClarityMono (air, x), 7000.0), b = highPassed (runClarityMono (steady, x), 7000.0);
            const int n = static_cast<int> (x.size());
            const double lost = energyDb (a, n / 3, n) - energyDb (b, n / 3, n);
            std::printf ("    measured %s at air %.1f: %.3f dB less over 7 kHz\n", name, static_cast<double> (amount), lost);
            CHECK_LE (std::abs (lost), 0.1);
        }
}

TEST_CASE ("Clarity (docs/13 S18): pads at 44.1, 96 and 192 kHz; the output does not depend on the block size, an earlier session or a second channel; silence stays silent")
{
    for (const double fs : { 44100.0, 96000.0, 192000.0 })
    {
        const auto pad = padSide (3, 0, fs);
        const double is = restDb (runClarityMono (signatureClarity(), pad.tiled (3.0, -18.0), fs), pad);
        std::printf ("    measured a pad at %.1f kHz: %.1f dB\n", fs / 1000.0, is);
        CHECK_LE (is, -60.0);
    }
    const auto h = train ("", 0.3, 1.5, kick, padSide (3, 0).tiled (1.5, -20.0));
    const auto ref = runClarityMono (synthwaveClarity(), h.x, kFs, 512);
    for (const int block : { 64, 441, 1024, 4096 })
        CHECK (runClarityMono (synthwaveClarity(), h.x, kFs, block) == ref);
    const auto both = runClarity (synthwaveClarity(), { h.x, h.x });
    CHECK (both[0] == ref);
    CHECK (both[1] == ref);

    ClarityEnhancer ce;
    ce.setParams (synthwaveClarity());
    for (const double fs : { 96000.0, kFs })
    {
        ce.prepare ({ fs, 512, 1 });
        Planar buf (1, static_cast<int> (h.x.size()));
        std::copy (h.x.begin(), h.x.end(), buf.ch[0].begin());
        processInBlocks (ce, buf, 512);
        if (fs == kFs)
            CHECK (buf.ch[0] == ref);
    }
    const Signal silence (static_cast<size_t> (at (0.5)));
    CHECK (runClarityMono (synthwaveClarity(), silence) == silence);
}

TEST_CASE ("Clarity (docs/13 S18): the presence and de-mud gains land where they did on steady tones; where the sound moves them by more than 1.2 dB they are the same to the bit; kicks and hats within 0.05 dB")
{
    auto params = [] (bool steady) {
        auto p = signatureClarity (steady);
        p.air = 0.0f; // the bells only
        p.presence = p.deMud = 0.5f;
        return p;
    };
    // Full lift (3 kHz at -43 dBFS RMS), half of it, and a mid tone the de-mud cuts.
    for (const auto& [hz, rmsDb] : { std::pair { 3000, -43.0 }, std::pair { 3000, -30.0 }, std::pair { 250, -20.0 } })
    {
        Tones tone (kFs);
        tone.add (hz, 1.0, 0.0);
        const auto x = tone.tiled (3.0, rmsDb), a = runClarityMono (params (false), x), b = runClarityMono (params (true), x);
        const int from = at (1.0), to = static_cast<int> (x.size());
        const double lift = energyDb (a, from, to) - energyDb (x, from, to), off = energyDb (b, from, to) - energyDb (a, from, to);
        std::printf ("    measured %d Hz at %.0f dBFS: %+.3f dB, with steadySustain %+.6f dB more\n", hz, rmsDb, lift, off);
        CHECK_GE (std::abs (lift), 0.5);
        CHECK_LE (std::abs (off), 0.001);
    }
    // Low and high notes of 200 ms by turns: both gains swing by 2 dB or more.
    const auto notes = train ("", 0.2, 3.0, [] (int k, double t) {
        const double open = std::clamp (t / 0.005, 0.0, 1.0) * std::clamp ((0.2 - t) / 0.005, 0.0, 1.0);
        return 0.1 * open * std::sin (kTwoPi * (k % 2 == 0 ? 250.0 : 3000.0) * t);
    }).x;
    const auto a = runClarityMono (params (false), notes), b = runClarityMono (params (true), notes);
    CHECK (a != notes);
    CHECK (std::equal (a.begin() + at (1.0), a.end(), b.begin() + at (1.0)));

    FastRandom rng (78);
    const auto beat = train ("", 0.234, 4.0, [&] (int k, double t) { return k % 2 == 0 ? kick (k, t) : 0.2 * std::exp (-t / 0.03) * static_cast<double> (rng.nextBipolar()); }).x;
    const auto c = runClarityMono (params (false), beat), d = runClarityMono (params (true), beat);
    double worst = 0.0;
    for (int from = at (1.0); from + at (0.1) <= static_cast<int> (beat.size()); from += at (0.1))
        worst = std::max (worst, std::abs (energyDb (d, from, from + at (0.1)) - energyDb (c, from, from + at (0.1))));
    std::printf ("    measured kicks and hats, 100 ms windows: within %.4f dB\n", worst);
    CHECK_LE (worst, 0.05);
}

TEST_CASE ("Clarity (docs/13 S18): what played before is forgotten to the bit once the music moves the gains; on a bare pad at most a little level is left of it")
{
    const auto pad = padSide (5, 0);
    const auto history = pad.tiled (2.0, -12.0);
    const auto after = [&] (const Signal& programme, bool afterPad) {
        Signal x (static_cast<size_t> (at (2.0)));
        if (afterPad)
            std::copy (history.begin(), history.end() - at (0.1), x.begin());
        x.insert (x.end(), programme.begin(), programme.end());
        const auto y = runClarityMono (signatureClarity(), x);
        return Signal (y.begin() + at (2.0), y.end());
    };
    const auto kicks = train ("", 0.469, 4.0, kick, padSide (3, 0).tiled (4.0, -24.0)).x;
    const auto a = after (kicks, false), b = after (kicks, true);
    CHECK (std::equal (a.begin() + at (3.0), a.end(), b.begin() + at (3.0)));

    const auto steady = padSide (3, 0).tiled (3.0, -18.0), c = after (steady, false), d = after (steady, true);
    Signal difference (c.size());
    for (size_t i = 0; i < c.size(); ++i)
        difference[i] = c[i] - d[i];
    const int from = at (2.0), to = at (3.0);
    const double left = energyDb (difference, from, to) - energyDb (c, from, to);
    std::printf ("    measured a pad after silence against after another pad: %.1f dB apart, %.3f dB of level\n", left, energyDb (c, from, to) - energyDb (d, from, to));
    CHECK_LE (left, -35.0);
}

TEST_CASE ("Clarity (docs/13 S18): switching steadySustain on a pad is click-free")
{
    const auto x = padSide (3, 0, kFs, 2500.0).tiled (3.0, -18.0); // nothing of its own over 10 kHz
    const auto peakOver10k = [&] (bool toggle) {
        ClarityEnhancer ce;
        auto p = signatureClarity (false);
        p.air = 0.0f;
        ce.setParams (p);
        ce.prepare ({ kFs, 480, 1 });
        Planar buf (1, static_cast<int> (x.size()));
        std::copy (x.begin(), x.end(), buf.ch[0].begin());
        for (int pos = 0, k = 0; pos < buf.numSamples(); pos += 480, ++k)
        {
            p.steadySustain = toggle && k % 20 < 10;
            ce.setParams (p);
            ce.process (buf.block (pos, std::min (480, buf.numSamples() - pos)));
        }
        const auto y = highPassed (highPassed (buf.ch[0], 10000.0), 10000.0);
        return toDb (peakAbs (y.data() + at (0.5), static_cast<int> (y.size()) - at (0.5)));
    };
    const double toggled = peakOver10k (true), plain = peakOver10k (false);
    std::printf ("    measured over 10 kHz: switching every 100 ms %.1f dBFS, never %.1f dBFS\n", toggled, plain);
    CHECK_LE (toggled, std::max (-95.0, plain + 3.0));
}

//==============================================================================
TEST_CASE ("Steady pads and bass chords (docs/13 S18): the chain switches both on in Music and keeps Gaming, whose cues are tuned on the moving gains, as it was")
{
    const auto rest = [] (param::ModeValue mode, bool bass, const Tones& t, double rmsDb) {
        auto store = std::make_unique<param::ParameterStore>();
        store->set (param::Mode, static_cast<float> (mode));
        for (const int id : { param::EqOn, param::DynEqOn, param::BassOn, param::ClarityOn, param::SpatialOn, param::CompressorOn, param::MaximizerOn, param::GateOn,
                              param::SaturationOn, param::VirtualizerOn })
            store->set (id, id == (bass ? param::BassOn : param::ClarityOn) ? 1.0f : 0.0f);
        for (const int id : { param::ClarityAttackDb, param::ClarityDeMud, param::ClarityPresence, param::BassTighten, param::BassHarmonics, param::BassMonoBelow })
            store->set (id, 0.0f);
        store->set (param::ClarityAir, 0.3f);
        store->set (param::BassBoostDb, 6.0f);
        store->set (param::BassBoostFreq, 55.0f);
        store->set (param::BassProtectDb, -4.0f);
        auto chain = std::make_unique<ProcessingChain> (*store);
        chain->prepare ({ kFs, 512, 2 });
        const auto x = t.tiled (5.0, rmsDb);
        Planar buf (2, static_cast<int> (x.size()));
        for (auto& c : buf.ch)
            std::copy (x.begin(), x.end(), c.begin());
        for (int pos = 0; pos < buf.numSamples(); pos += 512)
            chain->process (buf.block (pos, std::min (512, buf.numSamples() - pos)));
        return restDb (Signal (buf.ch[0].begin(), buf.ch[0].end()), t);
    };
    const auto pad = padSide (3, 0), chord = denseChord (4);
    const double padMusic = rest (param::ModeValue::Music, false, pad, -18.0), padGaming = rest (param::ModeValue::Gaming, false, pad, -18.0);
    const double chordMusic = rest (param::ModeValue::Music, true, chord, -12.0), chordGaming = rest (param::ModeValue::Gaming, true, chord, -12.0);
    std::printf ("    measured through the chain: a pad with the exciter, Music %.1f dB, Gaming %.1f dB; a chord with a 6 dB shelf, Music %.1f dB, Gaming %.1f dB\n",
                 padMusic, padGaming, chordMusic, chordGaming);
    CHECK_LE (padMusic, -70.0);
    CHECK_GE (padGaming, -55.0);
    CHECK_LE (chordMusic, -60.0);
    CHECK_GE (chordGaming, -40.0);
}
