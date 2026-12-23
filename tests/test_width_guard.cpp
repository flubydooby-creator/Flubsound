// The width polarity guard (docs/13 S05, docs/11 E12; WidthGuard.h): steady on
// steady sound, decided per band, and never a loud anti-phase copy in the far
// ear. The stage alone here; the presets' settled rows are in
// test_steady_quality.cpp and tests/quality_targets.json.
#include "TestFramework.h"
#include "TestSignals.h"

#include "SteadyQuality.h"

#include "flub/common/Math.h"
#include "flub/dsp/StereoSpatializer.h"
#include "flub/dsp/Svf.h"
#include "flub/dsp/WidthGuard.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <limits>
#include <string>
#include <vector>

using namespace flub;
using namespace flubtest;

namespace
{
constexpr double kFs = 48000.0;

using Signal = std::vector<float>;

/** The width the factory presets reach (macros and Boost included). */
struct Setting
{
    const char* name;
    float width, lowCut, minCorrelation;
};
constexpr Setting kSignature { "Signature", 1.23f, 180.0f, 0.0f };
constexpr Setting kSynthwave { "Synthwave", 1.40f, 220.0f, 0.15f };

SpatializerParams widening (const Setting& s, bool safety = false)
{
    SpatializerParams p;
    p.width = s.width;
    p.widthLowCutHz = s.lowCut;
    p.autoMonoSafety = safety;
    p.minCorrelation = s.minCorrelation;
    return p;
}

Planar rendered (const SpatializerParams& p, const Signal& l, const Signal& r, double fs = kFs, int block = 512)
{
    StereoSpatializer sp;
    sp.setParams (p);
    sp.prepare ({ fs, 4096, 2 });
    sp.reset();
    Planar b (2, static_cast<int> (l.size()));
    b.ch[0] = l;
    b.ch[1] = r;
    b.rebind();
    processInBlocks (sp, b, block);
    return b;
}

Signal sum (const Signal& a, const Signal& b, float gb = 1.0f)
{
    Signal y (a);
    for (size_t i = 0; i < y.size(); ++i)
        y[i] += gb * b[i];
    return y;
}

double dot (const Signal& a, const Signal& b, size_t from, size_t to)
{
    double s = 0.0;
    for (size_t i = from; i < to; ++i)
        s += static_cast<double> (a[i]) * b[i];
    return s;
}

/** An octave band around fc: two Cytomic band-passes (the same filter on
    every signal of a regression leaves its coefficients unchanged). */
Signal octave (const Signal& x, double fc, double fs)
{
    const auto c = SvfCoeffs::make (FilterType::BandPass, fc, 1.41421356, 0.0, fs);
    SvfState a, b;
    Signal y (x.size());
    for (size_t i = 0; i < x.size(); ++i)
        y[i] = svfTick (c, b, svfTick (c, a, x[i]));
    return y;
}

/** The hard-left source's coefficient in the right output, per octave from
    250 Hz: R' = a h + b c by least squares over the settled part. */
std::vector<double> farCopy (const Setting& s, double levelDb, uint32_t seed, double fs, double top)
{
    const int n = static_cast<int> (8.0 * fs);
    const auto c = pinkNoise (n, 0.1f, seed);
    const auto h = pinkNoise (n, 0.1f * static_cast<float> (std::pow (10.0, levelDb / 20.0)), seed + 1u);
    const Planar out = rendered (widening (s), sum (c, h), c, fs);
    std::vector<double> copy;
    for (double fc = 250.0; fc <= top; fc *= 2.0)
    {
        const auto hb = octave (h, fc, fs), cb = octave (c, fc, fs), yb = octave (out.ch[1], fc, fs);
        const size_t from = static_cast<size_t> (2.0 * fs), to = hb.size();
        const double hh = dot (hb, hb, from, to), cc = dot (cb, cb, from, to), hc = dot (hb, cb, from, to);
        const double hy = dot (hb, yb, from, to), cy = dot (cb, yb, from, to);
        copy.push_back ((hy * cc - cy * hc) / (hh * cc - hc * hc));
    }
    return copy;
}

/** f = bin / 2 Hz, amplitude, phase in 1 / 96000 turns. */
struct Tone
{
    int bin;
    double amplitude;
    uint32_t phase;
};

constexpr int kPeriod = 96000; // 2 s: every tone on a 0.5 Hz grid

std::vector<double> period (const std::vector<Tone>& tones)
{
    static const std::vector<double> table = [] {
        std::vector<double> t (static_cast<size_t> (kPeriod));
        for (size_t i = 0; i < t.size(); ++i)
            t[i] = std::sin (kTwoPi * static_cast<double> (i) / kPeriod);
        return t;
    }();
    std::vector<double> x (static_cast<size_t> (kPeriod), 0.0);
    for (const auto& t : tones)
    {
        uint32_t at = t.phase % static_cast<uint32_t> (kPeriod);
        for (auto& v : x)
        {
            v += t.amplitude * table[at];
            at += static_cast<uint32_t> (t.bin);
            if (at >= static_cast<uint32_t> (kPeriod))
                at -= static_cast<uint32_t> (kPeriod);
        }
    }
    return x;
}

double meanSquare (const std::vector<double>& x)
{
    double p = 0.0;
    for (double v : x)
        p += v * v;
    return p / static_cast<double> (x.size());
}

void append (std::vector<Tone>& to, double f0, double gain, FastRandom& rng)
{
    for (int k = 1; k * f0 < 15000.0; ++k)
        to.push_back ({ static_cast<int> (std::lround (2.0 * k * f0)), gain / k, rng.nextU32() });
}

struct Scene
{
    Signal left, right;
    std::vector<int> bins;
};

Scene tiled (const std::vector<double>& l, const std::vector<double>& r, std::vector<int> bins, int seconds)
{
    Scene s;
    const size_t n = static_cast<size_t> (seconds) * 48000u;
    s.left.resize (n);
    s.right.resize (n);
    for (size_t i = 0; i < n; ++i)
    {
        s.left[i] = static_cast<float> (l[i % l.size()]);
        s.right[i] = static_cast<float> (r[i % r.size()]);
    }
    s.bins = std::move (bins);
    return s;
}

/** S10's wide pad (saws at 220 / 262 / 330 Hz, 0.5 Hz higher on the right,
    -18 dBFS RMS, over a centred 55 Hz sine) with the partials' phases from
    `seed`; `centreDb`: a centred chord of other notes, dB re the pad. */
Scene widePad (uint32_t seed, int seconds, bool withCentre = false, double centreDb = 0.0)
{
    FastRandom rng (seed);
    std::array<std::vector<Tone>, 2> side;
    for (double f0 : { 220.0, 262.0, 330.0 })
        for (size_t ch = 0; ch < 2; ++ch)
            append (side[ch], f0 + 0.5 * static_cast<double> (ch), 1.0, rng);
    auto l = period (side[0]), r = period (side[1]);
    std::vector<Tone> centre { { 110, 0.1259, 0u } };
    const double g = 0.1259 / std::sqrt (0.5 * (meanSquare (l) + meanSquare (r)));
    std::vector<double> c = period (centre);
    if (withCentre)
    {
        std::vector<Tone> chord;
        for (double f0 : { 196.0, 294.0, 392.0 })
            append (chord, f0, 1.0, rng);
        const auto v = period (chord);
        const double gc = 0.1259 * std::pow (10.0, centreDb / 20.0) / std::sqrt (meanSquare (v));
        for (size_t i = 0; i < c.size(); ++i)
            c[i] += gc * v[i];
        centre.insert (centre.end(), chord.begin(), chord.end());
    }
    std::vector<int> bins;
    for (const auto* list : { &side[0], &side[1], &centre })
        for (const auto& t : *list)
            bins.push_back (t.bin);
    for (size_t i = 0; i < l.size(); ++i)
    {
        l[i] = g * l[i] + c[i];
        r[i] = g * r[i] + c[i];
    }
    return tiled (l, r, std::move (bins), seconds);
}

Scene twoTones (int seconds)
{
    return tiled (period ({ { 600, 0.5, 0u }, { 940, 0.05, 0u } }), period ({ { 600, 0.05, 0u }, { 940, 0.5, 0u } }), { 600, 940 }, seconds);
}

/** Everything but the scene's tones, 20 Hz - 20 kHz, over the last 4 s (dB re
    the channel); the worse of L and R. */
double residualDb (const Planar& out, const std::vector<int>& bins)
{
    constexpr int window = 4 * 48000;
    cli::ExactSpectrum spectrum (window);
    std::vector<double> pl, pr;
    const size_t at = out.ch[0].size() - static_cast<size_t> (window);
    spectrum.power (out.ch[0].data() + at, out.ch[1].data() + at, pl, pr);
    double worst = -300.0;
    for (auto* p : { &pl, &pr })
    {
        double all = 0.0, rest = 0.0;
        for (size_t k = 80; k <= 80000; ++k)
            all += (*p)[k];
        for (int b : bins)
            (*p)[static_cast<size_t> (2 * b)] = 0.0;
        for (size_t k = 80; k <= 80000; ++k)
            rest += (*p)[k];
        worst = std::max (worst, 10.0 * std::log10 (rest / all + 1.0e-30));
    }
    return worst;
}

double maxCurvature (const Signal& x, size_t from, size_t to)
{
    double m = 0.0;
    for (size_t i = std::max<size_t> (from, 2); i < std::min (to, x.size()); ++i)
        m = std::max (m, std::abs (static_cast<double> (x[i]) - 2.0 * x[i - 1] + x[i - 2]));
    return m;
}

/** The worst of several noises: a guard that decides on a chance estimate
    passes one and fails the next. */
void checkFarCopy (const Setting& s, double fs = kFs, double top = 8000.0)
{
    std::vector<double> worst;
    for (uint32_t seed : { 901u, 1u, 11u })
    {
        const auto copy = farCopy (s, -6.0, seed, fs, top);
        worst.resize (copy.size(), 0.0);
        for (size_t i = 0; i < copy.size(); ++i)
            if (std::abs (copy[i]) > std::abs (worst[i]))
                worst[i] = copy[i];
    }
    double fc = 250.0;
    for (double a : worst)
    {
        std::printf ("    measured %s, %.1f kHz: hard-left pink 6 dB under a centred one, far-ear copy at %.0f Hz %+.4f (%.1f dB, the worst of 3 noises)\n",
                     s.name, fs / 1000.0, fc, a, toDb (std::abs (a)));
        CHECK_LE (std::abs (a), 0.1); // -20 dB
        fc *= 2.0;
    }
}

void checkPads (const Setting& s, bool safety)
{
    for (uint32_t seed : { 5205u, 1u, 2u, 5u, 6u })
    {
        const auto pad = widePad (seed, 14);
        const double db = residualDb (rendered (widening (s, safety), pad.left, pad.right), pad.bins);
        std::printf ("    measured %s wide pad, phase seed %u, mono safety %s: %.1f dB\n", s.name, seed, safety ? "on" : "off", db);
        CHECK_LE (db, -60.0);
    }
}

/** Largest copy of h in the right ear per 10 ms window (dB re the window of
    h), for the windows starting from .. to ms after `onset`. `add` is what
    the stage wrote into that ear. */
double leakDb (const Signal& add, const Signal& h, size_t onset, int fromMs, int toMs)
{
    double worst = 0.0;
    for (int ms = fromMs; ms < toMs; ms += 10)
    {
        const size_t a = onset + static_cast<size_t> (ms) * 48u, b = a + 480u;
        worst = std::max (worst, std::abs (dot (add, h, a, b)) / dot (h, h, a, b));
    }
    return toDb (worst);
}
} // namespace

TEST_CASE ("Width guard (S05): the far-ear copy of a hard-panned source 6 dB under a centred one is -20 dB or lower per octave - Signature's width")
{
    checkFarCopy (kSignature);
}

TEST_CASE ("Width guard (S05): the far-ear copy of a hard-panned source 6 dB under a centred one is -20 dB or lower per octave - Synthwave's width")
{
    checkFarCopy (kSynthwave);
}

TEST_CASE ("Width guard (S05): the far-ear copy of a hard-panned source 6 dB under a centred one is -20 dB or lower per octave - 44.1 kHz")
{
    checkFarCopy (kSynthwave, 44100.0);
}

TEST_CASE ("Width guard (S05): the far-ear copy of a hard-panned source 6 dB under a centred one is -20 dB or lower per octave - 96 kHz")
{
    checkFarCopy (kSynthwave, 96000.0, 2000.0);
}

TEST_CASE ("Width guard (S05): two panned tones leave -80 dB or less in the width stage")
{
    const auto tones = twoTones (12);
    for (const auto& s : { kSignature, kSynthwave })
    {
        const double db = residualDb (rendered (widening (s), tones.left, tones.right), tones.bins);
        std::printf ("    measured %s two panned tones: %.1f dB\n", s.name, db);
        CHECK_LE (db, -80.0);
    }
}

TEST_CASE ("Width guard (S05): a wide pad leaves -60 dB or less in the width stage at any phases - Signature's width")
{
    checkPads (kSignature, false);
}

TEST_CASE ("Width guard (S05): a wide pad leaves -60 dB or less in the width stage at any phases - Synthwave's width")
{
    checkPads (kSynthwave, false);
}

TEST_CASE ("Width guard (S05): a wide pad leaves -60 dB or less in the width stage at any phases - Synthwave's width with its mono safety")
{
    // The pad's correlation sits at Synthwave's 0.15 limit: the safety pulls
    // the width to 1 and lets go, again and again. The guard keeps listening
    // meanwhile, so the releases let nothing through.
    checkPads (kSynthwave, true);
}

TEST_CASE ("Width guard (S05): a wide pad under a centred chord is widened without modulation")
{
    for (double centreDb : { 3.0, 9.0 })
        for (const auto& s : { kSignature, kSynthwave })
        {
            const auto mix = widePad (5205u, 12, true, centreDb);
            const Planar out = rendered (widening (s), mix.left, mix.right);
            const double db = residualDb (out, mix.bins);
            Signal in (mix.left.size()), wide (mix.left.size());
            for (size_t i = 0; i < in.size(); ++i)
            {
                in[i] = 0.5f * (mix.left[i] - mix.right[i]);
                wide[i] = 0.5f * (out.ch[0][i] - out.ch[1][i]);
            }
            const size_t from = in.size() - 192000u, to = in.size();
            const double lift = 10.0 * std::log10 (dot (wide, wide, from, to) / dot (in, in, from, to));
            std::printf ("    measured %s, a centred chord %.0f dB over the pad: residual %.1f dB, side %+.2f dB (shelf %+.2f)\n", s.name, centreDb,
                         db, lift, 20.0 * std::log10 (static_cast<double> (s.width)));
            CHECK_LE (db, -60.0);
            CHECK_GE (lift, 0.8); // it still widens
        }
}

TEST_CASE ("Width guard (S05): with every band open the stage is the linear high shelf of the width")
{
    // A diffuse side 20 dB under the centre: every band can take the whole
    // lift, and the four bands' sum is the unsplit shelf.
    const int n = 5 * 48000;
    const auto m = pinkNoise (n, 0.1f, 31u), s = pinkNoise (n, 0.01f, 32u);
    const Planar out = rendered (widening (kSynthwave), sum (m, s), sum (m, s, -1.0f));
    const auto shelf = SvfCoeffs::make (FilterType::HighShelf, kSynthwave.lowCut, 0.70710678, 20.0 * std::log10 (static_cast<double> (kSynthwave.width)), kFs);
    SvfState state;
    double error = 0.0;
    for (size_t i = 0; i < s.size(); ++i)
    {
        const float want = svfTick (shelf, state, s[i]);
        if (i >= s.size() / 2)
            error = std::max (error, std::abs (0.5 * (static_cast<double> (out.ch[0][i]) - out.ch[1][i]) - want));
    }
    std::printf ("    measured largest difference from the shelf: %.2e (side RMS 1.0e-02)\n", error);
    CHECK_LE (error, 2.0e-6);
}

TEST_CASE ("Width guard (S05): a hard-panned sound that starts alone leaves the far ear silent, at once or soon after a wide bed")
{
    const size_t n = 6u * 48000u, onset = 5u * 48000u;
    const auto mid = pinkNoise (static_cast<int> (n), 0.1f, 41u), side = pinkNoise (static_cast<int> (n), 0.04f, 42u);
    auto h = pinkNoise (static_cast<int> (n), 0.1f, 43u);
    std::fill (h.begin(), h.begin() + static_cast<std::ptrdiff_t> (onset), 0.0f);
    {
        // From silence: exactly nothing, from the first sample.
        const Planar out = rendered (widening (kSynthwave), h, Signal (n, 0.0f));
        CHECK (peakAbs (out.ch[1].data(), static_cast<int> (n)) == 0.0);
        CHECK (out.ch[0] == h);
    }
    // After a wide bed the bands are open; what is left in the far ear has the
    // source's polarity inverted: -16.5 dB in the worst 10 ms right after the
    // bed (the same before S05), -27.9 dB after a 50 ms gap (silent before
    // S05: its envelopes had fallen), nothing after 200 ms.
    struct Row
    {
        int gapMs;
        double first, later; // dB: any 10 ms window; windows from 100 ms on
    };
    for (const auto& row : { Row { 0, -16.0, -100.0 }, Row { 50, -25.0, -100.0 }, Row { 200, -120.0, -120.0 } })
    {
        const size_t stop = onset - static_cast<size_t> (row.gapMs) * 48u;
        Signal l (h), r (n, 0.0f);
        for (size_t i = 0; i < stop; ++i)
        {
            l[i] += mid[i] + side[i];
            r[i] = mid[i] - side[i];
        }
        const Planar out = rendered (widening (kSynthwave), l, r);
        Signal add (n, 0.0f);
        for (size_t i = onset; i < n; ++i)
            add[i] = out.ch[1][i] - r[i];
        const double first = leakDb (add, h, onset, 0, 990), later = leakDb (add, h, onset, 100, 990);
        std::printf ("    measured hard-left onset %d ms after a wide bed: far ear %.1f dB re source at most, %.1f dB from 100 ms on\n", row.gapMs, first,
                     later);
        CHECK_LE (first, row.first);
        CHECK_LE (later, row.later);
    }
}

TEST_CASE ("Width guard (S05): a hard-panned sound that joins a centred one leaves its copy 30 dB down from the start")
{
    // Before S05: -19.1 / -14.3 dB in the worst 10 ms, for as long as both play.
    const size_t n = 6u * 48000u, onset = 4u * 48000u;
    const auto centre = pinkNoise (static_cast<int> (n), 0.1f, 71u);
    auto h = pinkNoise (static_cast<int> (n), 0.1f, 72u);
    std::fill (h.begin(), h.begin() + static_cast<std::ptrdiff_t> (onset), 0.0f);
    for (const auto& s : { kSignature, kSynthwave })
    {
        const Planar out = rendered (widening (s), sum (centre, h), centre);
        const double worst = leakDb (sum (out.ch[1], centre, -1.0f), h, onset, 0, 1990);
        std::printf ("    measured %s: far ear %.1f dB re the source at most in any 10 ms of the first 2 s\n", s.name, worst);
        CHECK_LE (worst, -30.0);
    }
}

TEST_CASE ("Width guard (S05): quiet ambience after an explosion is judged by itself, not by the explosion")
{
    // Diffuse ambience (as much side as centre) is not widened: S would pass
    // M. A centred explosion 30 dB over it opens the bands, and the decision
    // must come back with the ambience, not with the 1.5 s average's memory of
    // the explosion (30 dB are 10 s of it).
    const size_t n = 9u * 48000u, at = 3u * 48000u;
    const auto a = pinkNoise (static_cast<int> (n), 0.01f, 81u), b = pinkNoise (static_cast<int> (n), 0.01f, 82u);
    auto boom = pinkNoise (static_cast<int> (n), 0.3f, 83u);
    for (size_t i = 0; i < n; ++i)
        boom[i] *= i < at ? 0.0f : static_cast<float> (std::exp (-static_cast<double> (i - at) / (0.3 * kFs)));
    const Signal l = sum (a, boom), r = sum (b, boom);
    const Planar out = rendered (widening (kSynthwave), l, r);
    const auto liftDb = [&] (double fromS, double toS) {
        double in = 0.0, wide = 0.0;
        for (size_t i = static_cast<size_t> (fromS * kFs); i < static_cast<size_t> (toS * kFs); ++i)
        {
            const double si = static_cast<double> (l[i]) - r[i], so = static_cast<double> (out.ch[0][i]) - out.ch[1][i];
            in += si * si;
            wide += so * so;
        }
        return 10.0 * std::log10 (wide / in);
    };
    const double before = liftDb (2.0, 3.0), during = liftDb (3.2, 3.6), after = liftDb (6.0, 9.0);
    std::printf ("    measured side lift of the ambience: %.2f dB before, %.2f dB under the explosion, %.2f dB from 3 s after it\n", before, during, after);
    CHECK_LE (std::abs (before), 0.15);
    CHECK_LE (std::abs (after), 0.15);
}

TEST_CASE ("Width guard (S05): width jumps on a wide pad and on a panned source are click-free")
{
    const size_t n = 4u * 48000u, change = 2u * 48000u;
    const auto pad = widePad (5205u, 4, true, 6.0);
    const auto x = sine (1000.0, kFs, static_cast<int> (n), 0.25f, 0.5 * kPi);
    const Signal quarter = [&] {
        Signal q (x);
        for (auto& v : q)
            v *= 0.25f;
        return q;
    }();
    SpatializerParams narrow, wide = widening ({ "wide stage", 1.51f, 220.0f, 0.0f });
    narrow.width = 0.7f;
    narrow.autoMonoSafety = false;
    const SpatializerParams all[] = { narrow, widening (kSignature), widening (kSynthwave), wide };
    double worst = 0.0;
    for (const bool panned : { false, true })
    {
        const Signal& l = panned ? x : pad.left;
        const Signal& r = panned ? quarter : pad.right;
        std::array<double, 4> steady {};
        for (size_t i = 0; i < 4; ++i)
        {
            const Planar b = rendered (all[i], l, r);
            steady[i] = std::max (maxCurvature (b.ch[0], change, n), maxCurvature (b.ch[1], change, n));
        }
        for (size_t from = 0; from < 4; ++from)
            for (size_t to = 0; to < 4; ++to)
            {
                if (from == to)
                    continue;
                StereoSpatializer sp;
                sp.setParams (all[from]);
                sp.prepare ({ kFs, 512, 2 });
                sp.reset();
                Planar b (2, static_cast<int> (n));
                b.ch[0] = l;
                b.ch[1] = r;
                b.rebind();
                for (size_t pos = 0; pos < n; pos += 480)
                {
                    if (pos == change)
                        sp.setParams (all[to]);
                    sp.process (b.block (static_cast<int> (pos), 480));
                }
                const double bound = std::max (steady[from], steady[to]);
                for (const auto& ch : b.ch)
                    worst = std::max (worst, maxCurvature (ch, change - 100, n) / bound);
            }
    }
    std::printf ("    measured largest curvature at a width jump: %.3f x the steady renders' (limit 1.5)\n", worst);
    CHECK_LE (worst, 1.5);
}

TEST_CASE ("Width guard (S05): any block size gives the same bits, and the mono sum stays")
{
    const auto pad = widePad (3u, 2, true, 3.0);
    const auto h = pinkNoise (static_cast<int> (pad.left.size()), 0.05f, 51u);
    const Signal l = sum (pad.left, h);
    const SpatializerParams p = widening (kSynthwave, true);
    const Planar reference = rendered (p, l, pad.right, kFs, 64);
    for (int block : { 1, 37, 480, 4096 })
    {
        const Planar other = rendered (p, l, pad.right, kFs, block);
        CHECK (other.ch == reference.ch);
    }
    double error = 0.0;
    for (size_t i = 0; i < l.size(); ++i)
        error = std::max (error, std::abs (static_cast<double> (reference.ch[0][i]) + reference.ch[1][i] - l[i] - pad.right[i]));
    CHECK_LE (error, 3.0e-7);
}

TEST_CASE ("Width guard (S05): the guard itself - silent, closed or open as its input asks, clean after NaN")
{
    WidthGuard guard;
    guard.prepare (kFs);
    const float g0 = static_cast<float> (std::tan (kPi * 200.0 / kFs));
    guard.design (1.4f, g0);
    const auto run = [&] (const Signal& m, const Signal& s) {
        double peak = 0.0;
        for (size_t i = 0; i < m.size(); ++i)
        {
            if (i % static_cast<size_t> (WidthGuard::kInterval) == 0)
            {
                guard.sanitise();
                guard.tick();
            }
            peak = std::max (peak, static_cast<double> (std::abs (guard.process (m[i], s[i]))));
        }
        return peak;
    };
    const auto shares = [&] (float lo, float hi) {
        for (int b = 0; b < static_cast<int> (WidthGuard::kBands); ++b)
            if (! (guard.getShare (b) >= lo && guard.getShare (b) <= hi))
                return false;
        return true;
    };
    const int n = 2 * 48000;
    const auto a = pinkNoise (n, 0.1f, 61u), b = pinkNoise (n, 0.02f, 62u);
    const Signal zero (static_cast<size_t> (n), 0.0f);
    CHECK (run (zero, zero) == 0.0);
    CHECK (shares (0.0f, 0.0f));
    CHECK (run (a, zero) == 0.0); // a mono programme
    guard.reset();
    CHECK (run (zero, a) == 0.0); // a pure side signal
    CHECK (shares (0.0f, 0.0f));
    guard.reset();
    CHECK (run (a, a) == 0.0); // hard left
    CHECK (shares (0.0f, 0.0f));
    guard.reset();
    CHECK (run (a, b) > 0.0); // a diffuse side 14 dB under the centre
    CHECK (shares (0.9999f, 1.0f));
    // Mono again: the side falls silent, the bands close and nothing is added.
    run (a, zero);
    CHECK (shares (0.0f, 0.0f));
    CHECK (guard.sanitise());
    guard.process (std::numeric_limits<float>::quiet_NaN(), 0.1f);
    CHECK (! guard.sanitise());
    guard.reset();
    CHECK (guard.sanitise());
    CHECK (run (a, b) > 0.0);
    CHECK (shares (0.9999f, 1.0f));
}
