// Sustained synths under Punch, Boost and Tighten (docs/13 S06): the onset
// gate of the transient shapers lifts onsets that stand clearly above the
// recent background or follow a gap, and leaves the beats of an interval, a
// chord, a reese or a supersaw alone; Tighten leaves every sustained sound
// exactly alone and its cut the mids. Each case compares the gate with the
// plain indicator (ClarityParams::onsetGate off, what shipped before).
#include "TestFramework.h"
#include "TestSignals.h"

#include "flub/dsp/BassEngine.h"
#include "flub/dsp/ClarityEnhancer.h"
#include "flub/dsp/TransientShaper.h"
#include "flub/engine/Parameters.h"
#include "flub/engine/ProcessingChain.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <functional>
#include <memory>
#include <string>
#include <utility>
#include <vector>

using namespace flub;
using namespace flubtest;

namespace
{
constexpr double kFs = 48000.0;
using Signal = std::vector<float>;

int at (double seconds, double fs = kFs) { return static_cast<int> (std::lround (seconds * fs)); }

/** Adds a * sin (2 pi f t + phase) from sample `from` on (a rotated phasor, re-seeded every 4096 samples). */
void addTone (Signal& x, double f, double a, double phase, double fs = kFs)
{
    const double w = kTwoPi * f / fs, c = std::cos (w), s = std::sin (w);
    for (size_t i = 0; i < x.size();)
    {
        const double p = kTwoPi * std::fmod (f * static_cast<double> (i) / fs, 1.0) + phase;
        double re = std::cos (p), im = std::sin (p);
        for (const size_t end = std::min (x.size(), i + 4096); i < end; ++i)
        {
            x[i] += static_cast<float> (a * im);
            const double next = re * c - im * s;
            im = re * s + im * c;
            re = next;
        }
    }
}

void toPeak (Signal& x, double db)
{
    float peak = 0.0f;
    for (float v : x)
        peak = std::max (peak, std::abs (v));
    for (auto& v : x)
        v *= static_cast<float> (std::pow (10.0, db / 20.0)) / peak;
}

Signal tones (const std::vector<double>& hz, double seconds, double peakDb, double fs = kFs)
{
    Signal x (static_cast<size_t> (at (seconds, fs)));
    for (double f : hz)
        addTone (x, f, 1.0, 0.0, fs);
    toPeak (x, peakDb);
    return x;
}

/** The quality command's dense chord shape: 31 tones 40 Hz - 16 kHz, 1 / sqrt f. */
Signal denseChord (double seconds, double peakDb, uint32_t seed)
{
    Signal x (static_cast<size_t> (at (seconds)));
    FastRandom rng (seed);
    for (int k = 0; k <= 30; ++k)
    {
        const double hz = std::round (40.0 * std::pow (400.0, k / 30.0));
        addTone (x, hz, 1.0 / std::sqrt (hz), 0.5 * kTwoPi * static_cast<double> (rng.nextBipolar()));
    }
    toPeak (x, peakDb);
    return x;
}

/** `voices` saws per root spread over +-detune, partials up to maxHz, free phases. */
Signal saws (const std::vector<double>& roots, int voices, double detune, double seconds, double peakDb, double maxHz, uint32_t seed)
{
    Signal x (static_cast<size_t> (at (seconds)));
    FastRandom rng (seed);
    for (double root : roots)
        for (int v = 0; v < voices; ++v)
        {
            const double f = root * (1.0 + (voices > 1 ? detune * (2.0 * v / (voices - 1) - 1.0) : 0.0));
            const double phase = static_cast<double> (rng.nextBipolar());
            for (int k = 1; k * f < maxHz; ++k)
                addTone (x, k * f, 1.0 / k, kTwoPi * k * phase);
        }
    toPeak (x, peakDb);
    return x;
}

struct Hits
{
    Signal x;
    std::vector<int> onsets;
};

/** `hit (index, t)` every `period` seconds, over `bed`. */
Hits train (double period, double seconds, const std::function<double (int, double)>& hit, const Signal& bed = {}, double fs = kFs)
{
    Hits h;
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

/** A gated synth bass note: `voices` slightly detuned saws of 45 partials at
    most with a new start phase per note, 2 ms attack, decay to `sustain`. */
double sawNote (double root, int voices, double gate, double sustain, double release, int index, double t)
{
    double v = 0.0;
    for (int q = 0; q < voices; ++q)
    {
        const double f = root * (1.0 + 0.006 * (q - 0.5 * (voices - 1)));
        const double phase = std::fmod (0.618 * (index + 1) + 0.37 * q, 1.0);
        // The first partials of a saw as a naive ramp, band-limited enough for a detector.
        const double p = std::fmod (f * t + phase, 1.0);
        v += (2.0 * p - 1.0) / voices;
    }
    const double env = std::min (1.0, t / 0.002) * (sustain + (1.0 - sustain) * std::exp (-t / 0.045));
    return 0.3 * v * env * (t > gate ? std::exp (-(t - gate) / release) : 1.0);
}

ClarityParams punch100 (bool gate)
{
    ClarityParams p;
    p.attackDb = 6.0f;
    p.attackHighDb = 2.5f;
    p.onsetGate = gate;
    return p;
}

/** Boost's coupled onset lift alone: the full-band path. */
ClarityParams boost60 (bool gate)
{
    ClarityParams p;
    p.attackDb = 2.0f;
    p.onsetGate = gate;
    return p;
}

Signal runClarity (const ClarityParams& p, const Signal& x, double fs = kFs, int block = 512)
{
    ClarityEnhancer ce;
    ce.setParams (p);
    ce.prepare ({ fs, 4096, 1 });
    Planar buf (1, static_cast<int> (x.size()));
    std::copy (x.begin(), x.end(), buf.ch[0].begin());
    processInBlocks (ce, buf, block);
    return buf.ch[0];
}

/** What is left of `out` after the best-fitting constant gain on `in`, re the output (dB), from `from` on. */
double residualDb (const Signal& out, const Signal& in, int from)
{
    double xy = 0.0, xx = 0.0, yy = 0.0, ee = 0.0;
    for (size_t i = static_cast<size_t> (from); i < in.size(); ++i)
    {
        xy += static_cast<double> (out[i]) * in[i];
        xx += static_cast<double> (in[i]) * in[i];
        yy += static_cast<double> (out[i]) * out[i];
    }
    const double g = xy / xx;
    for (size_t i = static_cast<size_t> (from); i < in.size(); ++i)
    {
        const double e = out[i] - g * in[i];
        ee += e * e;
    }
    return 10.0 * std::log10 (ee / yy + 1.0e-20);
}

/** Output over input energy (dB) in [a, b) seconds after every onset past 1 s. */
double liftDb (const Signal& out, const Hits& h, double a, double b, double fs = kFs)
{
    double in = 0.0, o = 0.0;
    for (int on : h.onsets)
        if (on >= at (1.0, fs) && on + at (b, fs) <= static_cast<int> (h.x.size()))
            for (int i = on + at (a, fs); i < on + at (b, fs); ++i)
            {
                const auto k = static_cast<size_t> (i);
                in += static_cast<double> (h.x[k]) * h.x[k];
                o += static_cast<double> (out[k]) * out[k];
            }
    return 10.0 * std::log10 (o / in);
}

/** The steady rows: Punch 100 (3-band path) and Boost 60 (full band), the
    residual with the gate at `maxDb` or lower, and the plain indicator's
    (the gap) at `minBeforeDb` or higher at Punch 100. */
void checkSteady (const std::string& name, const Signal& x, double maxDb, double minBeforeDb)
{
    const int from = at (1.5);
    const double before = residualDb (runClarity (punch100 (false), x), x, from), after = residualDb (runClarity (punch100 (true), x), x, from);
    const double boostBefore = residualDb (runClarity (boost60 (false), x), x, from), boostAfter = residualDb (runClarity (boost60 (true), x), x, from);
    std::printf ("    measured %s: Punch 100 %.1f -> %.1f dB, Boost 60 %.1f -> %.1f dB\n", name.c_str(), before, after, boostBefore, boostAfter);
    CHECK_GE (before, minBeforeDb);
    CHECK_LE (after, maxDb);
    CHECK_LE (boostAfter, maxDb);
}

/** The hit rows: the lift of 0 - 10 and 10 - 30 ms with the gate within
    `maxLossDb` of the plain indicator's, at Punch 100 and Boost 60. */
void checkHits (const std::string& name, const Hits& h, double maxLossDb)
{
    for (const bool punch : { true, false })
    {
        const auto off = runClarity (punch ? punch100 (false) : boost60 (false), h.x), on = runClarity (punch ? punch100 (true) : boost60 (true), h.x);
        const double onset0 = liftDb (off, h, 0.0, 0.010), onset1 = liftDb (on, h, 0.0, 0.010);
        const double body0 = liftDb (off, h, 0.010, 0.030), body1 = liftDb (on, h, 0.010, 0.030);
        std::printf ("    measured %s, %s: 0-10 ms %.2f -> %.2f dB, 10-30 ms %.2f -> %.2f dB\n", name.c_str(), punch ? "Punch 100" : "Boost 60", onset0, onset1,
                     body0, body1);
        CHECK_GE (onset1, onset0 - maxLossDb);
        CHECK_GE (body1, body0 - maxLossDb);
        CHECK_LE (onset1, onset0 + 0.05);
        CHECK_LE (body1, body0 + 0.05);
    }
}

Signal runTighten (float tighten, const Signal& x, double fs = kFs, int block = 256)
{
    BassEngineParams p;
    p.subsonicHz = 0.0f;
    p.tighten = tighten;
    BassEngine be;
    be.prepare ({ fs, 4096, 1 });
    be.setParams (p);
    be.reset();
    Planar buf (1, static_cast<int> (x.size()));
    std::copy (x.begin(), x.end(), buf.ch[0].begin());
    processInBlocks (be, buf, block);
    return buf.ch[0];
}

float largestDifference (const Signal& a, const Signal& b, int from)
{
    float d = 0.0f;
    for (size_t i = static_cast<size_t> (from); i < a.size(); ++i)
        d = std::max (d, std::abs (a[i] - b[i]));
    return d;
}
} // namespace

//==============================================================================
TEST_CASE ("Sustained synths (docs/13 S06): Punch 100 and Boost's onset lift leave their beats alone (-90 dB or lower; the plain indicator -17 to -40 dB) - bass intervals and a triad of sines")
{
    checkSteady ("50 + 63 Hz", tones ({ 50.0, 63.0 }, 4.0, -12.0), -90.0, -40.0);
    checkSteady ("40 + 53 Hz", tones ({ 40.0, 53.0 }, 4.0, -12.0), -90.0, -40.0);
    checkSteady ("82 + 98 Hz", tones ({ 82.0, 98.0 }, 4.0, -12.0), -90.0, -40.0);
    checkSteady ("55 + 69 + 82 Hz", tones ({ 55.0, 69.0, 82.0 }, 4.0, -12.0), -90.0, -40.0);
}

TEST_CASE ("Sustained synths (docs/13 S06): Punch 100 and Boost's onset lift leave their beats alone (-90 dB or lower; the plain indicator -17 to -40 dB) - dense chords")
{
    for (uint32_t seed : { 1u, 2u, 3u })
        checkSteady ("dense chord " + std::to_string (seed), denseChord (4.0, -6.0, seed), -90.0, -40.0);
}

TEST_CASE ("Sustained synths (docs/13 S06): Punch 100 lifts a supersaw chord's and a reese's beats at least 20 dB less than the plain indicator (-24 to -29 dB before), Boost's onset lift not at all")
{
    // Free-running detuned saws cancel for a moment now and then and come
    // back out of near silence, which is an onset; so not exactly unity.
    const std::pair<const char*, Signal> rows[] = {
        { "supersaw A minor, 7 voices", saws ({ 110.0, 131.0, 165.0 }, 7, 0.008, 4.0, -6.0, 8000.0, 11) },
        { "reese 55 Hz, 3 voices", saws ({ 55.0 }, 3, 0.01, 5.0, -6.0, 3000.0, 13) },
        { "reese 41 Hz, 5 voices wide", saws ({ 41.0 }, 5, 0.025, 5.0, -6.0, 3000.0, 14) },
    };
    for (const auto& [name, x] : rows)
    {
        const double before = residualDb (runClarity (punch100 (false), x), x, at (1.5)), after = residualDb (runClarity (punch100 (true), x), x, at (1.5));
        const double boost = residualDb (runClarity (boost60 (true), x), x, at (1.5));
        std::printf ("    measured %s: Punch 100 %.1f -> %.1f dB, Boost 60 %.1f dB\n", name, before, after, boost);
        CHECK_GE (before, -35.0);
        CHECK_LE (after, before - 20.0);
        CHECK_LE (after, -40.0);
        CHECK_LE (boost, -90.0);
    }
}

TEST_CASE ("Sustained synths (docs/13 S06): hits keep their onset lift (Punch 100, Boost 60) - kicks at 120, 150 and 175 BPM within 0.05 dB")
{
    for (double bpm : { 120.0, 150.0, 175.0 })
        checkHits ("kicks at " + std::to_string (static_cast<int> (bpm)) + " BPM", train (60.0 / bpm, 4.0, kick), 0.05);
}

TEST_CASE ("Sustained synths (docs/13 S06): hits keep their onset lift (Punch 100, Boost 60) - rolling 16th bass at 128 BPM within 0.1 dB, near-legato notes (9 ms gaps) within 0.5 dB, of three detuned saws within 1 dB")
{
    constexpr double s16 = 60.0 / 128.0 / 4.0; // 117 ms
    checkHits ("16th saw bass 55 Hz, 85 ms gate", train (s16, 4.0, [] (int k, double t) { return sawNote (55.0, 1, 0.085, 0.6, 0.008, k, t); }), 0.1);
    checkHits ("16th saw bass 41 Hz, 85 ms gate", train (s16, 4.0, [] (int k, double t) { return sawNote (41.2, 1, 0.085, 0.6, 0.008, k, t); }), 0.1);
    checkHits ("16th bass of 3 detuned saws, 85 ms gate", train (s16, 4.0, [] (int k, double t) { return sawNote (55.0, 3, 0.085, 0.6, 0.008, k, t); }), 0.1);
    checkHits ("16th sine bass 55 Hz, 85 ms gate", train (s16, 4.0, [] (int, double t) {
                   return 0.4 * std::min (1.0, t / 0.002) * (0.5 + 0.5 * std::exp (-t / 0.05)) * (t > 0.085 ? std::exp (-(t - 0.085) / 0.008) : 1.0)
                          * std::sin (kTwoPi * 55.0 * t);
               }),
               0.1);
    checkHits ("near-legato 16th saw bass 55 Hz, 108 ms gate", train (s16, 4.0, [] (int k, double t) { return sawNote (55.0, 1, 0.108, 0.7, 0.005, k, t); }), 0.5);
    // The price: notes of beating saws that nearly touch look like the beats of a held one.
    checkHits ("near-legato 16th bass of 3 detuned saws, 108 ms gate", train (s16, 4.0, [] (int k, double t) { return sawNote (65.0, 3, 0.108, 0.5, 0.005, k, t); }), 1.0);
}

TEST_CASE ("Sustained synths (docs/13 S06): hits keep their onset lift (Punch 100, Boost 60) - 16th hats and snares within 0.05 dB, a 16th and a 32nd snare roll that ring into the next hit within 0.5 dB")
{
    constexpr double s16 = 60.0 / 128.0 / 4.0;
    const auto noise = whiteNoise (at (4.0), 0.5f, 77);
    const auto hiss = [&noise] (int k, double t) { return static_cast<double> (noise[static_cast<size_t> ((k * 4801 + at (t)) % at (4.0))]); };
    const auto hat = [&] (int k, double t) { return hiss (k, t) * std::min (1.0, t / 0.0005) * std::exp (-t / 0.015); };
    const auto snare = [&hiss] (double tail) {
        return [&hiss, tail] (int k, double t) {
            return (0.6 * hiss (k, t) * std::exp (-t / tail) + 0.3 * std::exp (-t / (0.7 * tail)) * std::sin (kTwoPi * 190.0 * t)) * std::min (1.0, t / 0.0005);
        };
    };
    checkHits ("16th hats", train (s16, 4.0, hat), 0.05);
    checkHits ("snares at 128 BPM", train (4.0 * s16, 4.0, snare (0.05)), 0.05);
    checkHits ("16th snare roll, 80 ms tails", train (s16, 4.0, snare (0.08)), 0.5);
    checkHits ("32nd snare roll, 40 ms tails", train (0.5 * s16, 4.0, snare (0.04)), 0.5);
}

TEST_CASE ("Sustained synths (docs/13 S06): hits keep their onset lift (Punch 100, Boost 60) - kicks over a sustained pad 18 dB under them within 0.35 dB, over a loud one within 0.6 dB")
{
    const auto quiet = saws ({ 110.0, 131.0, 165.0, 220.0 }, 3, 0.006, 4.0, -24.0, 5000.0, 21), loud = saws ({ 110.0, 131.0, 165.0, 220.0 }, 3, 0.006, 4.0, -12.0, 5000.0, 21);
    checkHits ("kicks over a pad 18 dB under", train (60.0 / 128.0, 4.0, kick, quiet), 0.35);
    checkHits ("kicks over a pad 6 dB under", train (60.0 / 128.0, 4.0, kick, loud), 0.6);
}

TEST_CASE ("Sustained synths (docs/13 S06): the onset gate behaves the same at 44.1, 96 and 192 kHz and at the band speeds 0.5 and 2")
{
    for (double fs : { 44100.0, 96000.0, 192000.0 })
        for (float speed : { 0.5f, 1.0f, 2.0f })
        {
            if (fs != 44100.0 && speed != 1.0f)
                continue;
            auto on = punch100 (true), off = punch100 (false);
            on.transientSpeed = off.transientSpeed = speed;
            const auto dyad = tones ({ 50.0, 63.0 }, 2.5, -12.0, fs);
            const double residual = residualDb (runClarity (on, dyad, fs), dyad, at (1.5, fs));
            const auto kicks = train (0.4, 2.2, kick, {}, fs);
            const double with = liftDb (runClarity (on, kicks.x, fs), kicks, 0.0, 0.010, fs), without = liftDb (runClarity (off, kicks.x, fs), kicks, 0.0, 0.010, fs);
            std::printf ("    measured %.1f kHz, speed %.1f: 50 + 63 Hz %.1f dB, kick 0-10 ms %.2f -> %.2f dB\n", fs / 1000.0, static_cast<double> (speed), residual,
                         without, with);
            CHECK_LE (residual, -90.0);
            CHECK_NEAR (with, without, 0.05);
        }
}

TEST_CASE ("Sustained synths (docs/13 S06): the gated output does not depend on the block size (64 .. 4096) or on an earlier session at another rate, channels are linked, silence stays silent")
{
    const auto h = train (0.3, 2.0, kick, saws ({ 110.0, 165.0 }, 3, 0.006, 2.0, -18.0, 3000.0, 5));
    const auto ref = runClarity (punch100 (true), h.x, kFs, 512);
    for (int block : { 64, 480, 1024, 4096 })
        CHECK (runClarity (punch100 (true), h.x, kFs, block) == ref);

    ClarityEnhancer ce;
    ce.setParams (punch100 (true));
    ce.prepare ({ kFs, 512, 2 });
    Planar buf (2, static_cast<int> (h.x.size()));
    for (int c = 0; c < 2; ++c)
        std::copy (h.x.begin(), h.x.end(), buf.ch[static_cast<size_t> (c)].begin());
    processInBlocks (ce, buf, 512);
    CHECK (buf.ch[0] == ref);
    CHECK (buf.ch[1] == ref);

    // Prepared for 96 kHz, played, then prepared for 48 kHz: as new.
    ce.prepare ({ 96000.0, 512, 2 });
    processInBlocks (ce, buf, 512);
    ce.prepare ({ kFs, 512, 2 });
    for (int c = 0; c < 2; ++c)
        std::copy (h.x.begin(), h.x.end(), buf.ch[static_cast<size_t> (c)].begin());
    processInBlocks (ce, buf, 512);
    CHECK (buf.ch[0] == ref);

    const Signal silence (static_cast<size_t> (at (0.5)));
    CHECK (runClarity (punch100 (true), silence) == silence);
    CHECK (runTighten (1.0f, silence) == silence);
}

TEST_CASE ("Sustained synths (docs/13 S06): TransientShaper's gate is 0 on a steady interval and 1 on a hit; off it is the plain timing bit for bit; another shaper's gate opens it")
{
    TransientShaper::Timing gated;
    gated.gate = TransientShaper::OnsetGate::fullBand();
    TransientShaper on, off, plain;
    on.setTiming (gated);
    off.setTiming (gated);
    off.setOnsetGateEnabled (false);
    for (auto* ts : { &on, &off, &plain })
    {
        ts->prepare (kFs);
        ts->setAttackDb (12.0f);
        ts->reset();
    }
    auto x = tones ({ 50.0, 63.0 }, 2.0, -12.0);
    for (int i = at (1.5); i < at (2.0); ++i)
        x[static_cast<size_t> (i)] += static_cast<float> (2.0 * kick (0, (i - at (1.5)) / kFs));
    bool same = true, unity = true, moved = false;
    float opened = 0.0f, largest = 0.0f;
    for (int i = 0; i < static_cast<int> (x.size()); ++i)
    {
        const float d = std::abs (x[static_cast<size_t> (i)]);
        const float g = on.computeGain (d), gOff = off.computeGain (d), gPlain = plain.computeGain (d);
        same = same && gOff == gPlain;
        if (i >= at (0.5) && i < at (1.5))
        {
            unity = unity && g == 1.0f && on.getOnsetGate() == 0.0f;
            moved = moved || gPlain > 1.05f;
        }
        if (i >= at (1.5))
        {
            opened = std::max (opened, on.getOnsetGate());
            largest = std::max (largest, std::abs (g - gPlain));
        }
    }
    std::printf ("    measured a kick over 50 + 63 Hz: the gate opens to %.2f, the gain is within %.3f of the plain indicator's\n", static_cast<double> (opened),
                 static_cast<double> (largest));
    CHECK (same);
    CHECK (unity);
    CHECK (moved); // the plain indicator reads the beats as onsets
    CHECK (opened == 1.0f);
    CHECK_NEAR (plain.getOnsetGate(), 0.0, 0.0);

    // otherGate: with another shaper's gate open the lift is the plain one.
    on.reset();
    plain.reset();
    for (int i = 0; i < at (0.5); ++i)
        same = same && on.computeGain (std::abs (x[static_cast<size_t> (i)]), 1.0f) == plain.computeGain (std::abs (x[static_cast<size_t> (i)]));
    CHECK (same);
}

TEST_CASE ("Sustained synths (docs/13 S06): switching the onset gate on a beating interval is click-free")
{
    const auto x = tones ({ 50.0, 63.0 }, 3.0, -12.0);
    const auto hfPeakDb = [&] (bool toggle, bool gate) {
        ClarityEnhancer ce;
        ce.setParams (punch100 (gate));
        ce.prepare ({ kFs, 480, 1 });
        Planar buf (1, static_cast<int> (x.size()));
        std::copy (x.begin(), x.end(), buf.ch[0].begin());
        for (int pos = 0, k = 0; pos < buf.numSamples(); pos += 480, ++k)
        {
            if (toggle)
                ce.setParams (punch100 (k % 14 < 7)); // every 70 ms, across the 77 ms beat
            ce.process (buf.block (pos, std::min (480, buf.numSamples() - pos)));
        }
        const auto hp = SvfCoeffs::make (FilterType::HighPass, 3000.0, 0.7071, 0.0, kFs);
        SvfState s1, s2;
        float peak = 0.0f;
        for (int i = 0; i < buf.numSamples(); ++i)
        {
            const float y = svfTick (hp, s2, svfTick (hp, s1, buf.ch[0][static_cast<size_t> (i)]));
            if (i > at (0.5))
                peak = std::max (peak, std::abs (y));
        }
        return 20.0 * std::log10 (static_cast<double> (peak) + 1.0e-12);
    };
    const double toggled = hfPeakDb (true, true), plain = hfPeakDb (false, false); // without the 20 ms glide: -56 dBFS
    std::printf ("    measured over 3 kHz: switching the gate every 70 ms %.1f dBFS, the plain indicator's own gain moves %.1f dBFS\n", toggled, plain);
    CHECK_LE (toggled, -80.0);
}

TEST_CASE ("Sustained synths (docs/13 S06): the chain gates the onset lift in Music and keeps the plain indicator in Gaming, whose cues are tuned on it")
{
    const auto x = tones ({ 50.0, 63.0 }, 3.0, -12.0);
    const auto residual = [&] (param::ModeValue mode) {
        auto store = std::make_unique<param::ParameterStore>();
        store->set (param::Mode, static_cast<float> (mode));
        for (int id : { param::EqOn, param::DynEqOn, param::BassOn, param::SpatialOn, param::CompressorOn, param::MaximizerOn, param::GateOn, param::SaturationOn, param::VirtualizerOn })
            store->set (id, 0.0f);
        store->set (param::ClarityAttackDb, 6.0f);
        auto chain = std::make_unique<ProcessingChain> (*store);
        chain->prepare ({ kFs, 512, 2 });
        const int latency = chain->getLatencySamples(), n = static_cast<int> (x.size());
        Planar buf (2, n);
        for (int c = 0; c < 2; ++c)
            std::copy (x.begin(), x.end(), buf.ch[static_cast<size_t> (c)].begin());
        for (int pos = 0; pos < n; pos += 512)
            chain->process (buf.block (pos, std::min (512, n - pos)));
        const Signal out (buf.ch[0].begin() + latency, buf.ch[0].end()), in (x.begin(), x.end() - latency);
        return residualDb (out, in, at (1.5));
    };
    const double music = residual (param::ModeValue::Music), gaming = residual (param::ModeValue::Gaming);
    std::printf ("    measured 50 + 63 Hz through the chain at clarity.attack 6 dB: Music %.1f dB, Gaming %.1f dB\n", music, gaming);
    CHECK_LE (music, -90.0);
    CHECK_GE (gaming, -40.0);
}

//==============================================================================
TEST_CASE ("Sustained synths (docs/13 S06): Tighten leaves them exactly alone (0.1, 0.5 and 1; before, a 50 + 63 Hz interval -26 dB at 0.5) - bass intervals and a 1 kHz tone just after it starts; 220 Hz within 0.3 dB (1.1 dB before), then exactly")
{
    const std::pair<const char*, Signal> rows[] = {
        { "50 + 63 Hz", tones ({ 50.0, 63.0 }, 3.0, -12.0) },
        { "82 + 98 Hz", tones ({ 82.0, 98.0 }, 3.0, -12.0) },
        { "1 kHz", tones ({ 997.0 }, 3.0, -6.0) },
    };
    for (const auto& [name, x] : rows)
        for (float tighten : { 0.1f, 0.5f, 1.0f })
        {
            const float d = largestDifference (runTighten (tighten, x), x, at (0.1));
            std::printf ("    measured Tighten %.1f on %s: largest change %.1f dBFS from 0.1 s on\n", static_cast<double> (tighten), name,
                         20.0 * std::log10 (static_cast<double> (d) + 1.0e-12));
            CHECK (d == 0.0f);
        }

    // 220 Hz stands 15 dB down in the detector's band, half way through the
    // share fade: half of the cut is left while its start click rings out.
    const auto low = tones ({ 220.0 }, 3.0, -6.0), out = runTighten (0.5f, low);
    double worst = 0.0;
    for (int from = at (0.1); from < at (1.0); from += at (0.02))
        worst = std::max (worst, std::abs (toDb (rms (out.data() + from, at (0.02))) - toDb (rms (low.data() + from, at (0.02)))));
    std::printf ("    measured Tighten 0.5 on 220 Hz: %.2f dB at most from 0.1 to 1 s\n", worst);
    CHECK_LE (worst, 0.3);
    CHECK (largestDifference (out, low, at (1.0)) == 0.0f);
}

TEST_CASE ("Sustained synths (docs/13 S06): Tighten leaves a 55 Hz reese exactly alone in four of six phase sets (none before); where its voices cancel, the fade still reads as a decay (-21 dB or lower at 0.5, -18 dB before)")
{
    // Three saws 1 % apart: in seeds 13 and 14 the fundamentals cancel to
    // near silence over hundreds of ms, which is a decay to any detector.
    int exact = 0;
    double worst = -200.0;
    for (uint32_t seed : { 13u, 14u, 15u, 16u, 17u, 18u })
    {
        const auto x = saws ({ 55.0 }, 3, 0.01, 4.0, -6.0, 1500.0, seed);
        const auto y = runTighten (0.5f, x);
        exact += largestDifference (y, x, at (1.5)) == 0.0f ? 1 : 0;
        worst = std::max (worst, residualDb (y, x, at (1.5)));
    }
    std::printf ("    measured reese 55 Hz, Tighten 0.5: %d of 6 phase sets exactly alone, the worst %.1f dB\n", exact, worst);
    CHECK (exact >= 4);
    CHECK_LE (worst, -20.0);
}

TEST_CASE ("Sustained synths (docs/13 S06): Tighten leaves them exactly alone (0.1, 0.5 and 1; before, a 50 + 63 Hz interval -26 dB at 0.5) - dense chords (three phase sets)")
{
    for (uint32_t seed : { 1u, 2u, 3u })
    {
        const auto x = denseChord (4.0, -6.0, seed);
        const double half = residualDb (runTighten (0.5f, x), x, at (1.0));
        std::printf ("    measured dense chord %u: Tighten 0.5 %.1f dB\n", static_cast<unsigned> (seed), half);
        CHECK_LE (half, -90.0);
    }
}

TEST_CASE ("Sustained synths (docs/13 S06): Tighten's cut acts on bass decays and leaves the mids alone at 44.1, 48, 96 and 192 kHz")
{
    for (double fs : { 44100.0, 48000.0, 96000.0, 192000.0 })
    {
        // A 50 Hz note dying with tau 100 ms, alone and with a steady mid tone 12 dB under it.
        Signal bass (static_cast<size_t> (at (1.0, fs)));
        for (size_t i = 0; i < bass.size(); ++i)
        {
            const double t = static_cast<double> (i) / fs;
            bass[i] = static_cast<float> (0.5 * std::exp (-t / 0.1) * std::sin (kTwoPi * 50.0 * t));
        }
        const auto bassOut = runTighten (0.5f, bass, fs);
        double in = 0.0, out = 0.0;
        for (int i = at (0.25, fs); i < at (0.45, fs); ++i)
        {
            const auto k = static_cast<size_t> (i);
            in += static_cast<double> (bass[k]) * bass[k];
            out += static_cast<double> (bassOut[k]) * bassOut[k];
        }
        const double cut = 10.0 * std::log10 (out / in);
        CHECK_LE (cut, -4.0); // still a cut: the -6 dB of Tighten 0.5 less the low-pass's lag (-4.87 dB before)

        double worst = 0.0;
        for (double f : { 1000.0, 2000.0, 4000.0 })
        {
            Signal mixed = bass;
            Signal tone (bass.size());
            addTone (tone, f, 0.03, 0.0, fs);
            for (size_t i = 0; i < mixed.size(); ++i)
                mixed[i] += tone[i];
            const auto y = runTighten (0.5f, mixed, fs);
            const int from = at (0.25, fs), len = at (0.1, fs);
            const double change = 20.0 * std::log10 (toneAmplitude (y.data() + from, len, f, fs) / toneAmplitude (mixed.data() + from, len, f, fs));
            worst = std::max (worst, std::abs (change));
        }
        std::printf ("    measured %.1f kHz: Tighten 0.5 on a dying 50 Hz note %.2f dB (0.25-0.45 s); a mid tone (1 - 4 kHz) under it moves %.2f dB at most\n", fs / 1000.0,
                     cut, worst);
        CHECK_LE (worst, 0.35);
    }
}

TEST_CASE ("Sustained synths (docs/13 S06): while Tighten 0.5 cuts a dying bass note the mids move 0.4 dB at most (0.7 dB before), 0.1 dB at the presets' 0.1; decaying mids from 400 Hz up are untouched")
{
    Signal bass (static_cast<size_t> (at (1.0)));
    for (size_t i = 0; i < bass.size(); ++i)
    {
        const double t = static_cast<double> (i) / kFs;
        bass[i] = static_cast<float> (0.5 * std::exp (-t / 0.1) * std::sin (kTwoPi * 50.0 * t));
    }
    for (const auto& [tighten, limit] : { std::pair { 0.1f, 0.12 }, std::pair { 0.5f, 0.45 } })
    {
        double largest = -100.0, lowest = 100.0;
        for (double f : { 300.0, 400.0, 500.0, 700.0 })
        {
            Signal mixed = bass;
            Signal tone (bass.size());
            addTone (tone, f, 0.03, 0.0);
            for (size_t i = 0; i < mixed.size(); ++i)
                mixed[i] += tone[i];
            const auto y = runTighten (tighten, mixed);
            const int from = at (0.25), len = at (0.1);
            const double change = 20.0 * std::log10 (toneAmplitude (y.data() + from, len, f, kFs) / toneAmplitude (mixed.data() + from, len, f, kFs));
            largest = std::max (largest, change);
            lowest = std::min (lowest, change);
        }
        std::printf ("    measured Tighten %.1f under a dying 50 Hz note: 300 - 700 Hz tones move %.2f .. %.2f dB\n", static_cast<double> (tighten), lowest, largest);
        CHECK_LE (largest, limit);
        CHECK_GE (lowest, -limit);
    }

    for (double f : { 400.0, 1000.0, 4000.0 })
    {
        Signal x (static_cast<size_t> (at (1.0)));
        for (size_t i = 0; i < x.size(); ++i)
        {
            const double t = std::fmod (static_cast<double> (i) / kFs, 0.5);
            x[i] = static_cast<float> (0.5 * std::exp (-t / 0.08) * std::sin (kTwoPi * f * t));
        }
        const float d = largestDifference (runTighten (1.0f, x), x, 0);
        std::printf ("    measured Tighten 1 on decaying %.0f Hz notes: largest change %.1f dBFS\n", f, 20.0 * std::log10 (static_cast<double> (d) + 1.0e-12));
        CHECK_LE (d, 1.0e-3f);
    }
}
