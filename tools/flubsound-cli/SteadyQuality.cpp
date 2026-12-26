#include "SteadyQuality.h"

#include "OfflineRenderer.h"

#include "flub/common/AudioBlock.h"
#include "flub/common/Math.h"
#include "flub/dsp/BassEngine.h"
#include "flub/dsp/Crossover.h"
#include "flub/dsp/LoudnessMaximizer.h"
#include "flub/dsp/WeightedResidual.h"
#include "flub/engine/MacroMap.h"
#include "flub/engine/Parameters.h"
#include "flub/engine/ProcessingChain.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <memory>

namespace flub::cli
{
using namespace param;

// ===========================================================================
// Exact DFT: a mixed-radix (2, 3, 4, 5) Stockham FFT for lengths with only
// those factors (every window here: 0.5 s at 48 kHz is 2^6 x 3 x 5^3),
// Bluestein over a radix-2 FFT for any other length; double precision.
// ===========================================================================
namespace
{
using Cd = std::complex<double>;

int nextPowerOfTwo (int v)
{
    int p = 1;
    while (p < v)
        p <<= 1;
    return p;
}

/** n's factors 4, 2, 3, 5 (largest power of 4 first), or empty when another prime divides it. */
std::vector<int> radicesOf (int n)
{
    std::vector<int> r;
    while (n % 4 == 0)
    {
        r.push_back (4);
        n /= 4;
    }
    for (int p : { 2, 3, 5 })
        while (n % p == 0)
        {
            r.push_back (p);
            n /= p;
        }
    return n == 1 ? r : std::vector<int>();
}
} // namespace

ExactSpectrum::ExactSpectrum (int length) : n (std::max (2, length))
{
    radices = radicesOf (n);
    if (! radices.empty())
    {
        // Twiddles e^{-j 2 pi k / n}, k < n.
        twiddles.resize (static_cast<size_t> (n));
        for (int k = 0; k < n; ++k)
            twiddles[static_cast<size_t> (k)] = std::polar (1.0, -kTwoPi * k / n);
        work.resize (static_cast<size_t> (n));
        scratch.resize (static_cast<size_t> (n));
        return;
    }
    m = nextPowerOfTwo (2 * n - 1);
    // Twiddles e^{-j 2 pi k / m}, k < m / 2 (every stage reads them at its stride).
    table.resize (static_cast<size_t> (m / 2));
    for (int k = 0; k < m / 2; ++k)
        table[static_cast<size_t> (k)] = std::polar (1.0, -kTwoPi * k / m);
    // Chirp w_k = e^{-j pi k^2 / n}; k^2 is reduced mod 2n in integers, so the
    // angle stays exact for any length.
    chirp.resize (static_cast<size_t> (n));
    const int64_t twoN = 2 * static_cast<int64_t> (n);
    for (int k = 0; k < n; ++k)
    {
        const int64_t q = (static_cast<int64_t> (k) * k) % twoN;
        chirp[static_cast<size_t> (k)] = std::polar (1.0, -kPi * static_cast<double> (q) / n);
    }
    kernel.assign (static_cast<size_t> (m), Cd());
    kernel[0] = std::conj (chirp[0]);
    for (int k = 1; k < n; ++k)
        kernel[static_cast<size_t> (k)] = kernel[static_cast<size_t> (m - k)] = std::conj (chirp[static_cast<size_t> (k)]);
    fft (kernel, false);
    work.resize (static_cast<size_t> (m));
}

void ExactSpectrum::fft (std::vector<Cd>& a, bool inverse) const
{
    const size_t total = a.size();
    for (size_t i = 1, j = 0; i < total; ++i)
    {
        size_t bit = total >> 1;
        for (; (j & bit) != 0; bit >>= 1)
            j ^= bit;
        j ^= bit;
        if (i < j)
            std::swap (a[i], a[j]);
    }
    for (size_t len = 2; len <= total; len <<= 1)
    {
        const size_t half = len / 2, stride = total / len;
        for (size_t i = 0; i < total; i += len)
            for (size_t k = 0; k < half; ++k)
            {
                const Cd w = inverse ? std::conj (table[k * stride]) : table[k * stride];
                const Cd u = a[i + k], v = a[i + k + half] * w;
                a[i + k] = u + v;
                a[i + k + half] = u - v;
            }
    }
    if (inverse)
        for (auto& x : a)
            x /= static_cast<double> (total);
}

void ExactSpectrum::stockham()
{
    // Decimation in frequency, auto-sorting: a stage of radix r on
    // sub-transforms of length len = r x mm at stride s writes
    //   y[q + s (r p + k)] = W_len^(p k) sum_j x[q + s (p + j mm)] W_r^(j k),
    // and the sub-transforms of length mm continue at stride r s; after
    // the last stage bin k of the whole transform sits at index k.
    std::vector<Cd>* x = &work;
    std::vector<Cd>* y = &scratch;
    size_t s = 1, len = static_cast<size_t> (n);
    const size_t total = static_cast<size_t> (n);
    for (int r : radices)
    {
        const size_t rr = static_cast<size_t> (r), mm = len / rr, step = total / len; // W_len^e = twiddles[e step]
        std::array<Cd, 25> dft {}; // W_r^(j k)
        for (size_t j = 0; j < rr; ++j)
            for (size_t k = 0; k < rr; ++k)
                dft[j * rr + k] = twiddles[((j * k) % rr) * (total / rr)];
        std::array<Cd, 5> in {};
        for (size_t p = 0; p < mm; ++p)
            for (size_t q = 0; q < s; ++q)
            {
                for (size_t j = 0; j < rr; ++j)
                    in[j] = (*x)[q + s * (p + j * mm)];
                for (size_t k = 0; k < rr; ++k)
                {
                    Cd sum = in[0];
                    for (size_t j = 1; j < rr; ++j)
                        sum += in[j] * dft[j * rr + k];
                    (*y)[q + s * (rr * p + k)] = k == 0 ? sum : sum * twiddles[((p * k) % len) * step];
                }
            }
        std::swap (x, y);
        s *= rr;
        len = mm;
    }
    if (x != &work)
        work.swap (scratch);
}

void ExactSpectrum::power (const float* a, const float* b, std::vector<double>& pa, std::vector<double>& pb)
{
    // z = a + j b: one transform gives both real spectra.
    if (! radices.empty())
    {
        for (int k = 0; k < n; ++k)
            work[static_cast<size_t> (k)] = Cd (a[k], b != nullptr ? b[k] : 0.0f);
        stockham();
    }
    else
    {
        std::fill (work.begin(), work.end(), Cd());
        for (int k = 0; k < n; ++k)
            work[static_cast<size_t> (k)] = Cd (a[k], b != nullptr ? b[k] : 0.0f) * chirp[static_cast<size_t> (k)];
        fft (work, false);
        for (size_t k = 0; k < work.size(); ++k)
            work[k] *= kernel[k];
        fft (work, true);
        for (int k = 0; k < n; ++k)
            work[static_cast<size_t> (k)] *= chirp[static_cast<size_t> (k)];
    }
    const auto z = [this] (int k) { return work[static_cast<size_t> (k)]; };
    const int bins = n / 2 + 1;
    pa.assign (static_cast<size_t> (bins), 0.0);
    pb.assign (static_cast<size_t> (bins), 0.0);
    const double scale = 1.0 / (static_cast<double> (n) * n);
    for (int k = 0; k < bins; ++k)
    {
        const Cd zk = z (k), zc = std::conj (z (k == 0 ? 0 : n - k));
        const Cd xa = 0.5 * (zk + zc), xb = Cd (0.0, -0.5) * (zk - zc);
        const bool edge = k == 0 || (n % 2 == 0 && k == n / 2);
        const double w = (edge ? 1.0 : 2.0) * scale;
        pa[static_cast<size_t> (k)] = w * std::norm (xa);
        pb[static_cast<size_t> (k)] = w * std::norm (xb);
    }
}

// ===========================================================================
// Stimuli
// ===========================================================================
namespace
{
constexpr double kFs = 48000.0;
constexpr int kTable = 96000; // 2 fs: a tone on a 0.5 Hz grid has an integer phase step
constexpr double kHop = 0.5;  // settling curve hop (s)

int samples (double seconds) { return static_cast<int> (std::lround (seconds * kFs)); }

const std::vector<double>& sineTable()
{
    static const std::vector<double> t = [] {
        std::vector<double> v (static_cast<size_t> (kTable));
        for (int k = 0; k < kTable; ++k)
            v[static_cast<size_t> (k)] = std::sin (kTwoPi * k / kTable);
        return v;
    }();
    return t;
}

/** A component: frequency (a multiple of 0.5 Hz), peak amplitude, phase (table index). */
struct Tone
{
    double hz = 0.0, amplitude = 0.0;
    int phase = 0;
};

/** One period (`period` samples) of a sum of tones. */
std::vector<double> periodOf (const std::vector<Tone>& tones, int period)
{
    const auto& t = sineTable();
    std::vector<double> x (static_cast<size_t> (period), 0.0);
    for (const auto& tone : tones)
    {
        const int64_t q = std::llround (2.0 * tone.hz); // phase step in table entries per sample
        int64_t m = tone.phase;
        for (int i = 0; i < period; ++i)
        {
            x[static_cast<size_t> (i)] += tone.amplitude * t[static_cast<size_t> (m)];
            m += q;
            m %= kTable;
        }
    }
    return x;
}

/** The period tiled to `length` samples, as float. */
std::vector<float> tiled (const std::vector<double>& period, int length, double gain = 1.0)
{
    std::vector<float> x (static_cast<size_t> (length));
    const size_t p = period.size();
    for (size_t i = 0; i < x.size(); ++i)
        x[i] = static_cast<float> (gain * period[i % p]);
    return x;
}

int phaseOf (double radians)
{
    const double cycles = radians / kTwoPi;
    const auto k = static_cast<int> (std::lround ((cycles - std::floor (cycles)) * kTable));
    return k % kTable;
}

/** The E59 multitone's frequencies (Commands.cpp multitoneFrequencies). */
std::vector<double> chordFrequencies()
{
    std::vector<double> f;
    for (int k = 0; k <= 30; ++k)
    {
        const double hz = std::round (40.0 * std::pow (400.0, k / 30.0));
        if (f.empty() || hz > f.back())
            f.push_back (hz);
    }
    return f;
}

struct Stimulus
{
    std::string id;
    double levelDbfs = 0.0;
    bool stereo = false;
    int period = 48000;              // samples: the analysis grid is 1 / period
    std::vector<float> left, right;  // full length
    std::vector<double> tones;       // every excited frequency (Hz)
    double harmonicsOf = 0.0;        // sine997: THD over its harmonics
};

Stimulus makeSine (int length)
{
    Stimulus s;
    s.id = "sine997";
    s.levelDbfs = -6.0;
    s.tones = { 997.0 };
    s.harmonicsOf = 997.0;
    const auto p = periodOf ({ { 997.0, 0.5, 0 } }, s.period);
    s.left = s.right = tiled (p, length);
    return s;
}

Stimulus makeTwoTones (int length)
{
    Stimulus s;
    s.id = "twoTones";
    s.levelDbfs = -6.0;
    s.stereo = true;
    s.tones = { 300.0, 470.0 };
    s.left = tiled (periodOf ({ { 300.0, 0.5, 0 }, { 470.0, 0.05, 0 } }, s.period), length);
    s.right = tiled (periodOf ({ { 300.0, 0.05, 0 }, { 470.0, 0.5, 0 } }, s.period), length);
    return s;
}

Stimulus makePad (int length, uint32_t seed)
{
    Stimulus s;
    s.id = "pad";
    s.levelDbfs = -18.0;
    s.stereo = true;
    s.period = 96000; // 0.5 Hz detune: 2 s
    FastRandom rng (seed != 0 ? seed : 5205u);
    std::vector<Tone> left, right;
    for (double f0 : { 220.0, 262.0, 330.0 })
        for (int side = 0; side < 2; ++side)
        {
            const double f = f0 + 0.5 * side;
            for (int k = 1; k * f < 15000.0; ++k)
            {
                const int phase = static_cast<int> (rng.nextU32() % static_cast<uint32_t> (kTable));
                (side == 0 ? left : right).push_back ({ k * f, 1.0 / k, phase });
                s.tones.push_back (k * f);
            }
        }
    const auto l = periodOf (left, s.period), r = periodOf (right, s.period);
    double power = 0.0;
    for (size_t i = 0; i < l.size(); ++i)
        power += 0.5 * (l[i] * l[i] + r[i] * r[i]);
    const double g = std::pow (10.0, -18.0 / 20.0) / std::sqrt (power / static_cast<double> (l.size()));
    const auto bass = periodOf ({ { 55.0, std::pow (10.0, -18.0 / 20.0), 0 } }, s.period);
    std::vector<double> pl (l.size()), pr (r.size());
    for (size_t i = 0; i < l.size(); ++i)
    {
        pl[i] = g * l[i] + bass[i];
        pr[i] = g * r[i] + bass[i];
    }
    s.tones.push_back (55.0);
    std::sort (s.tones.begin(), s.tones.end());
    s.tones.erase (std::unique (s.tones.begin(), s.tones.end()), s.tones.end());
    s.left = tiled (pl, length);
    s.right = tiled (pr, length);
    return s;
}

Stimulus makeBass (int length, double levelDbfs)
{
    Stimulus s;
    s.id = "bassInterval";
    s.levelDbfs = levelDbfs;
    s.tones = { 50.0, 63.0 };
    const double a = 0.5 * std::pow (10.0, levelDbfs / 20.0);
    s.left = s.right = tiled (periodOf ({ { 50.0, a, 0 }, { 63.0, a, 0 } }, s.period), length);
    return s;
}

Stimulus makeChords (int length, double levelDbfs, uint32_t seed)
{
    Stimulus s;
    s.id = "chords";
    s.levelDbfs = levelDbfs;
    s.tones = chordFrequencies();
    // The E59 multitone: pink amplitudes, phases from FastRandom (20590).
    FastRandom rng (seed != 0 ? seed : 20590u);
    std::vector<Tone> parts;
    double power = 0.0;
    for (double f : s.tones)
    {
        const double a = 1.0 / std::sqrt (f);
        const double phase = kPi * rng.nextBipolar();
        parts.push_back ({ f, a, phaseOf (phase) }); // sin (2 pi f t + phase), as E59's multitone
        power += 0.5 * a * a;
    }
    const double g = std::pow (10.0, levelDbfs / 20.0) / std::sqrt (power);
    s.left = s.right = tiled (periodOf (parts, s.period), length, g);
    return s;
}

// ===========================================================================
// Analysis
// ===========================================================================
double toDb (double ratio) { return ratio > 0.0 ? 10.0 * std::log10 (std::max (1.0e-30, ratio)) : -300.0; }

/** The bins of one analysis (length n samples) and what each one is. */
struct BinMap
{
    int first = 0, last = 0;        // in-band bins [first, last]
    std::vector<uint8_t> kind;      // 0 other, 1 tone, 2 near a tone, 4 far from every tone
    std::vector<int> harmonics;     // sine997: bins of harmonics 2..10
    std::vector<int> products;      // bassInterval: the IM products' bins
    std::vector<int> toneBins;
};

int binOf (double hz, int n)
{
    return static_cast<int> (std::lround (hz * n / kFs));
}

BinMap binMap (const Stimulus& s, int n)
{
    BinMap b;
    const double df = kFs / n;
    b.first = static_cast<int> (std::ceil (20.0 / df - 1.0e-9));
    b.last = std::min (n / 2, static_cast<int> (std::floor (20000.0 / df + 1.0e-9)));
    b.kind.assign (static_cast<size_t> (n / 2 + 1), 4);
    const int nearBins = static_cast<int> (std::floor (2.0 / df + 1.0e-9));
    const int farBins = static_cast<int> (std::floor (10.0 / df + 1.0e-9));
    for (double f : s.tones)
    {
        const int k = binOf (f, n);
        b.toneBins.push_back (k);
        for (int j = std::max (0, k - farBins); j <= std::min (n / 2, k + farBins); ++j)
        {
            auto& kind = b.kind[static_cast<size_t> (j)];
            if (std::abs (j - k) <= nearBins)
                kind = static_cast<uint8_t> (kind == 1 ? 1 : 2);
            else if (kind == 4)
                kind = 0;
        }
    }
    for (int k : b.toneBins)
        b.kind[static_cast<size_t> (k)] = 1;
    if (s.harmonicsOf > 0.0)
        for (int h = 2; h <= 10 && h * s.harmonicsOf <= 20000.0; ++h)
            b.harmonics.push_back (binOf (h * s.harmonicsOf, n));
    if (s.id == "bassInterval")
    {
        const double f1 = s.tones[0], f2 = s.tones[1];
        std::vector<double> found;
        const auto isHarmonic = [] (double f, double f0) {
            const double h = std::round (f / f0);
            return h >= 1.0 && std::abs (f - h * f0) < 1.0e-6;
        };
        for (int mm = 1; mm < 5; ++mm)
            for (int kk = 1; mm + kk <= 5; ++kk)
                for (double f : { mm * f1 + kk * f2, std::abs (mm * f1 - kk * f2) })
                    if (f >= 20.0 && f <= 20000.0 && ! isHarmonic (f, f1) && ! isHarmonic (f, f2)
                        && std::none_of (found.begin(), found.end(), [f] (double p) { return std::abs (p - f) < 1.0e-6; }))
                        found.push_back (f);
        for (double f : found)
            b.products.push_back (binOf (f, n));
    }
    return b;
}

struct Sums
{
    double total = 0.0, residual = 0.0, nearTone = 0.0, far = 0.0, tones = 0.0;
};

Sums sums (const std::vector<double>& p, const BinMap& b)
{
    Sums s;
    for (int k = b.first; k <= b.last; ++k)
    {
        const double v = p[static_cast<size_t> (k)];
        const uint8_t kind = b.kind[static_cast<size_t> (k)];
        s.total += v;
        if (kind == 1)
        {
            s.tones += v;
            continue;
        }
        s.residual += v;
        if (kind == 2)
            s.nearTone += v;
        else if (kind == 4)
            s.far += v;
    }
    return s;
}

SteadyChannel channelReading (const std::vector<double>& p, const BinMap& b)
{
    const Sums s = sums (p, b);
    SteadyChannel c;
    c.powerDbfs = toDb (s.total / 0.5); // re a full-scale sine
    if (! (s.total > 0.0))
        return c;
    c.residualDb = toDb (s.residual / s.total);
    c.nearDb = toDb (s.nearTone / s.total);
    c.farDb = toDb (s.far / s.total);
    if (! b.harmonics.empty())
    {
        double thd = 0.0;
        for (int k : b.harmonics)
            thd += p[static_cast<size_t> (k)];
        c.thdDb = toDb (thd / s.total);
        c.noiseDb = toDb (std::max (0.0, s.residual - thd) / s.total);
    }
    return c;
}

/** The worse of the left and right channels' residuals (each re its own
    in-band power) per window of `window` samples every kHop s: the settling
    curve (a stage that only touches the side, the width guard, shows in it). */
std::vector<double> settlingCurve (const std::vector<float>& left, const std::vector<float>& right, const Stimulus& s, int window)
{
    ExactSpectrum dft (window);
    const BinMap b = binMap (s, window);
    const int hop = samples (kHop);
    std::vector<double> curve;
    std::vector<double> pl, pr;
    for (int a = 0; a + window <= static_cast<int> (left.size()); a += hop)
    {
        dft.power (left.data() + a, right.data() + a, pl, pr);
        const Sums sl = sums (pl, b), sr = sums (pr, b);
        const double l = sl.total > 0.0 ? toDb (sl.residual / sl.total) : -300.0;
        const double r = sr.total > 0.0 ? toDb (sr.residual / sr.total) : -300.0;
        curve.push_back (std::max (l, r));
    }
    return curve;
}

double settleTime (const std::vector<double>& curve)
{
    if (curve.empty())
        return 0.0;
    const double last = curve.back();
    size_t from = curve.size() - 1;
    while (from > 0)
    {
        const double v = curve[from - 1];
        const bool quiet = v <= SteadyReport::kSettleFloorDb && last <= SteadyReport::kSettleFloorDb;
        if (! quiet && std::abs (v - last) > SteadyReport::kSettleToleranceDb)
            break;
        --from;
    }
    return static_cast<double> (from) * kHop;
}

SteadyRow analyse (const Stimulus& s, const std::vector<std::vector<float>>& out, bool curves)
{
    const int length = static_cast<int> (out[0].size());
    const int n = samples (SteadyReport::kMeasureSeconds);
    const int from = length - n;
    SteadyRow row;
    row.id = s.id;
    row.levelDbfs = s.levelDbfs;
    row.stereo = s.stereo;
    row.windowSeconds = s.period / kFs;

    const BinMap b = binMap (s, n);
    ExactSpectrum dft (n);
    std::vector<double> pl, pr, pm, ps;
    dft.power (out[0].data() + from, out[1].data() + from, pl, pr);
    std::vector<float> mid (static_cast<size_t> (n)), side (static_cast<size_t> (n));
    for (int i = 0; i < n; ++i)
    {
        const float l = out[0][static_cast<size_t> (from + i)], r = out[1][static_cast<size_t> (from + i)];
        mid[static_cast<size_t> (i)] = 0.5f * (l + r);
        side[static_cast<size_t> (i)] = 0.5f * (l - r);
    }
    dft.power (mid.data(), side.data(), pm, ps);
    row.left = channelReading (pl, b);
    row.right = channelReading (pr, b);
    row.mid = channelReading (pm, b);
    row.side = channelReading (ps, b);
    row.worstDb = std::max (row.left.residualDb, row.right.residualDb);
    const Sums sm = sums (pm, b), ss = sums (ps, b);
    row.sideDb = sm.total > 0.0 && ss.total > 0.0 ? toDb (ss.total / sm.total) : -300.0;
    if (! b.products.empty())
    {
        double products = 0.0, tones = 0.0;
        for (int k : b.products)
            products += pm[static_cast<size_t> (k)];
        for (int k : b.toneBins)
            tones += pm[static_cast<size_t> (k)];
        row.imdDb = tones > 0.0 ? toDb (products / tones) : -300.0;
    }
    if (curves)
    {
        row.curveDb = settlingCurve (out[0], out[1], s, s.period);
        row.settleSeconds = settleTime (row.curveDb);
        row.settled = row.settleSeconds <= SteadyReport::kSettleSeconds + 1.0e-9;
        if (s.harmonicsOf > 0.0)
        {
            // The windows that start 1 .. 2 s after the onset.
            double worst = -300.0;
            for (size_t i = 0; i < row.curveDb.size(); ++i)
            {
                const double t = static_cast<double> (i) * kHop;
                if (t >= 1.0 - 1.0e-9 && t <= 2.0 + 1.0e-9)
                    worst = std::max (worst, row.curveDb[i]);
            }
            row.onsetDb = worst;
        }
    }
    return row;
}

std::vector<Stimulus> stimuliFor (unsigned families, int length, uint32_t seed)
{
    std::vector<Stimulus> list;
    if ((families & kSteadySine) != 0)
        list.push_back (makeSine (length));
    if ((families & kSteadyTwoTones) != 0)
        list.push_back (makeTwoTones (length));
    if ((families & kSteadyPad) != 0)
        list.push_back (makePad (length, seed));
    if ((families & kSteadyBass) != 0)
        for (double level : { -12.0, -6.0 })
            list.push_back (makeBass (length, level));
    if ((families & kSteadyChords) != 0)
        for (double level : { -24.0, -18.0, -12.0 })
            list.push_back (makeChords (length, level, seed));
    return list;
}

io::AudioFileData fileOf (const std::vector<float>& left, const std::vector<float>& right)
{
    io::AudioFileData d;
    d.sampleRate = kFs;
    d.numChannels = 2;
    d.channels = { left, right };
    return d;
}

bool render (const io::AudioFileData& in, const std::vector<float>& values, const SteadyOptions& o, std::vector<std::vector<float>>& out,
             std::string& error)
{
    int latency = 0;
    if (! renderPassHolding (in, values, o.blockSize, o.heldOff, out, latency, error, nullptr, o.protection, o.smartMacros))
        return false;
    if (o.inject)
        o.inject (out);
    return true;
}
} // namespace

const SteadyRow* SteadyReport::find (const std::string& id, double levelDbfs) const noexcept
{
    for (const auto& r : rows)
        if (r.id == id && (levelDbfs == 0.0 || std::abs (r.levelDbfs - levelDbfs) < 1.0e-9))
            return &r;
    return nullptr;
}

double SteadyReport::settleSeconds() const noexcept
{
    double t = 0.0;
    for (const auto& r : rows)
        t = std::max (t, r.settleSeconds);
    return t;
}

bool measureSteady (const std::vector<float>& values, const SteadyOptions& options, SteadyReport& report, std::string& error)
{
    report = SteadyReport();
    const int length = samples (SteadyReport::kSettleSeconds + SteadyReport::kMeasureSeconds);
    std::vector<std::vector<float>> out;
    for (const auto& s : stimuliFor (options.families, length, options.phaseSeed))
    {
        const bool several = s.id == "bassInterval" || s.id == "chords";
        if (several && ! options.levels.empty()
            && std::none_of (options.levels.begin(), options.levels.end(), [&] (double l) { return std::abs (l - s.levelDbfs) < 1.0e-9; }))
            continue;
        if (! render (fileOf (s.left, s.right), values, options, out, error))
            return false;
        report.rows.push_back (analyse (s, out, options.curves));
    }
    return true;
}

// ===========================================================================
// Per-stage readings
// ===========================================================================
namespace
{
struct StageDef
{
    const char* name;
    int enableId; // -1: the Smoothness stage (smooth.amount; no audition switch)
};
// The chain's slots in order (ProcessingChain.h); the virtualiser is left
// out (it renders 5.1 / 7.1 input only, and these stimuli are stereo).
constexpr StageDef kStages[] = { { "gate", GateOn },           { "eq", EqOn },
                                 { "dynamic-eq", DynEqOn },    { "bass", BassOn },
                                 { "clarity", ClarityOn },     { "saturator", SaturationOn },
                                 { "smoothness", -1 },         { "spatial", SpatialOn },
                                 { "compressor", CompressorOn }, { "maximizer", MaximizerOn } };

/** Effective values (macros, governor at its start, mode policies) of a chain set to `values`. */
std::vector<float> effectiveOf (const std::vector<float>& values, const SteadyOptions& o)
{
    auto store = std::make_unique<ParameterStore>();
    for (int id = 0; id < kNumParams; ++id)
        store->set (Bank::A, id, values[static_cast<size_t> (id)]);
    store->setActiveBank (Bank::A);
    auto chain = std::make_unique<ProcessingChain> (*store);
    chain->setProtectionStrength (o.protection);
    chain->setSmartMacros (o.smartMacros);
    chain->prepare ({ kFs, o.blockSize, 2 });
    AudioBuffer io (2, o.blockSize);
    io.clear();
    chain->process (io.block (2, o.blockSize));
    std::vector<float> e (static_cast<size_t> (kNumParams));
    for (int id = 0; id < kNumParams; ++id)
        e[static_cast<size_t> (id)] = chain->effectiveValue (id);
    return e;
}

} // namespace

std::vector<float> steadyPink (double seconds)
{
    const int n = samples (seconds);
    FastRandom rng (5959);
    std::vector<float> v (static_cast<size_t> (n));
    double b0 = 0.0, b1 = 0.0, b2 = 0.0, b3 = 0.0, b4 = 0.0, b5 = 0.0, b6 = 0.0, acc = 0.0;
    for (auto& s : v)
    {
        const double w = rng.nextBipolar();
        b0 = 0.99886 * b0 + w * 0.0555179;
        b1 = 0.99332 * b1 + w * 0.0750759;
        b2 = 0.96900 * b2 + w * 0.1538520;
        b3 = 0.86650 * b3 + w * 0.3104856;
        b4 = 0.55000 * b4 + w * 0.5329522;
        b5 = -0.7616 * b5 - w * 0.0168980;
        const double p = b0 + b1 + b2 + b3 + b4 + b5 + b6 + w * 0.5362;
        b6 = w * 0.115926;
        s = static_cast<float> (p);
        acc += p * p;
    }
    const double g = std::pow (10.0, -18.0 / 20.0) / std::sqrt (acc / n);
    for (auto& s : v)
        s = static_cast<float> (s * g);
    return v;
}

namespace
{

/** True when the maximizer's band stage (glue, LF-first limiter) is in the
    path of a render with `values` (e: their effective values): the
    maximizer is on and not held off, and its glue is armed (by the base
    value or a macro, ProcessingChain::applyParameters) or its LF-first
    limiter is on. */
bool bandStageIn (const std::vector<float>& values, const std::vector<float>& e, const std::vector<int>& heldOff)
{
    if (e[static_cast<size_t> (MaximizerOn)] < 0.5f || std::find (heldOff.begin(), heldOff.end(), static_cast<int> (MaximizerOn)) != heldOff.end())
        return false;
    return values[static_cast<size_t> (MaxGlue)] > 0.0f || MacroMap::isArmed (values.data(), MaxGlue) || e[static_cast<size_t> (MaxGlue)] > 0.0f
           || e[static_cast<size_t> (MaxLfLimit)] > 0.0f;
}

/** True when the bass engine is in the path of a render with effective
    values `e` (on and not held off). */
bool bassIn (const std::vector<float>& e, const std::vector<int>& heldOff)
{
    return e[static_cast<size_t> (BassOn)] >= 0.5f && std::find (heldOff.begin(), heldOff.end(), static_cast<int> (BassOn)) == heldOff.end();
}

/** Passes `x` through the bass engine's linear front end (subsonic
    high-pass, mono bass) at the effective values `e`, as the loop's bass
    span reference does (BassEngine::setLinearReference): the same engine,
    its stages settled on silence first, then run on silence beside `x`. */
void bassFront (std::vector<float>& x, const std::vector<float>& e)
{
    BassEngine engine;
    ProcessSpec spec;
    spec.sampleRate = kFs;
    engine.prepare (spec);
    BassEngineParams bp;
    bp.monoBelowHz = e[static_cast<size_t> (BassMonoBelow)];
    bp.subsonicHz = e[static_cast<size_t> (BassSubsonic)];
    bp.subsonicOrder = std::lround (e[static_cast<size_t> (BassSubsonicOrder)]) == static_cast<long> (SubsonicOrderValue::Slope12) ? 2 : 4;
    engine.setParams (bp);
    const int block = spec.maxBlockSize, n = static_cast<int> (x.size());
    std::vector<float> l (static_cast<size_t> (block)), r (l.size());
    float* ch[2] = { l.data(), r.data() };
    const auto silence = [&] (int len) {
        std::fill (l.begin(), l.end(), 0.0f);
        std::fill (r.begin(), r.end(), 0.0f);
        engine.process (AudioBlock (ch, 2, len));
    };
    for (int i = 0; i < samples (1.0); i += block) // the switch-in crossfades and corner glides
        silence (block);
    for (int pos = 0; pos < n; pos += block)
    {
        engine.setLinearReference (x.data() + pos, 1.0f);
        silence (std::min (block, n - pos));
    }
}

/** The protection loop's metric (WeightedResidual) of a render against its
    input (mid): its readings (0.3 s averages) power-averaged every 10 ms
    over the last 4 s of the 6 s pink, so the figure does not depend on
    where one 0.3 s average happens to end. As the loop's spans do (docs/13
    S10), the reference passes the linear filters of the stages in the path:
    the bass engine's subsonic high-pass and mono bass (`bassStage`) and the
    maximizer's band-stage all-pass (`bandStage`): a phase is not distortion. */
bool pinkResidual (const std::vector<float>& values, const SteadyOptions& o, bool bassStage, bool bandStage, double& audibleDb, double& residualDb,
                   std::string& error)
{
    const auto x = steadyPink();
    std::vector<std::vector<float>> out;
    if (! render (fileOf (x, x), values, o, out, error))
        return false;
    std::vector<float> mid (x.size());
    for (size_t i = 0; i < mid.size(); ++i)
        mid[i] = 0.5f * (out[0][i] + out[1][i]);
    auto reference = x;
    if (bassStage)
        bassFront (reference, effectiveOf (values, o));
    if (bandStage)
    {
        ThreeBandSplitter allPass;
        allPass.prepare (kFs, LoudnessMaximizer::kGlueLowMidHz, LoudnessMaximizer::kGlueMidHighHz);
        for (auto& v : reference)
        {
            float low = 0.0f, middle = 0.0f, high = 0.0f;
            allPass.processSample (0, v, low, middle, high);
            v = low + middle + high;
        }
    }
    WeightedResidual meter;
    meter.prepare (kFs);
    const int tick = samples (0.010), from = samples (2.0), n = static_cast<int> (x.size());
    double audible = 0.0, plain = 0.0;
    int readings = 0;
    for (int a = 0; a < n; a += tick)
    {
        const int len = std::min (tick, n - a);
        meter.process (reference.data() + a, mid.data() + a, len);
        if (a >= from && meter.hasReading())
        {
            audible += std::pow (10.0, 0.1 * static_cast<double> (meter.getWeightedDb()));
            plain += std::pow (10.0, 0.1 * static_cast<double> (meter.getResidualDb()));
            ++readings;
        }
    }
    audibleDb = readings > 0 ? toDb (audible / readings) : -300.0;
    residualDb = readings > 0 ? toDb (plain / readings) : -300.0;
    return true;
}
} // namespace

bool measureStages (const std::vector<float>& values, const SteadyOptions& options, StageReport& report, std::string& error)
{
    report = StageReport();
    const auto e = effectiveOf (values, options);
    std::vector<int> all;
    for (const auto& s : kStages)
        if (s.enableId >= 0)
            all.push_back (s.enableId);
    auto noSmooth = values;
    noSmooth[static_cast<size_t> (SmoothAmount)] = 0.0f;

    double unused = 0.0;
    SteadyOptions o = options;
    o.heldOff = all;
    const auto band = [&e] (const std::vector<float>& v, const SteadyOptions& so) { return bandStageIn (v, e, so.heldOff); };
    const auto bassOf = [&e] (const SteadyOptions& so) { return bassIn (e, so.heldOff); };
    if (! measureSteady (noSmooth, o, report.none, error)
        || (options.stagePink && ! pinkResidual (noSmooth, o, bassOf (o), band (noSmooth, o), report.pinkAudibleNoneDb, unused, error))
        || (options.stagePink && ! pinkResidual (values, options, bassOf (options), band (values, options), report.pinkAudibleAllDb, unused, error)))
        return false;
    for (const auto& s : kStages)
    {
        StageReading r;
        r.name = s.name;
        r.active = s.enableId >= 0 ? e[static_cast<size_t> (s.enableId)] >= 0.5f : e[static_cast<size_t> (SmoothAmount)] > 0.0f;
        if (r.active)
        {
            // Solo: every other module held off (the Smoothness stage by its amount).
            SteadyOptions solo = options;
            for (int id : all)
                if (id != s.enableId)
                    solo.heldOff.push_back (id);
            const auto& soloValues = s.enableId >= 0 ? noSmooth : values;
            // Without: the whole chain with this stage held off.
            SteadyOptions without = options;
            if (s.enableId >= 0)
                without.heldOff.push_back (s.enableId);
            without.curves = false;
            const auto& withoutValues = s.enableId >= 0 ? values : noSmooth;
            if (! measureSteady (soloValues, solo, r.solo, error) || ! measureSteady (withoutValues, without, r.without, error)
                || (options.stagePink
                    && ! pinkResidual (soloValues, solo, bassOf (solo), band (soloValues, solo), r.pinkAudibleDb, r.pinkResidualDb, error))
                || (options.stagePink
                    && ! pinkResidual (withoutValues, without, bassOf (without), band (withoutValues, without), r.pinkWithoutAudibleDb, unused,
                                       error)))
                return false;
        }
        report.stages.push_back (std::move (r));
    }
    return true;
}

// ===========================================================================
// Reports
// ===========================================================================
namespace
{
json::Value db (double v) { return v > -299.0 ? json::Value (std::round (v * 100.0) / 100.0) : json::Value(); }

std::string fmt (const char* format, double v)
{
    char buf[64];
    std::snprintf (buf, sizeof (buf), format, v);
    return buf;
}

std::string dbText (double v) { return v > -299.0 ? fmt ("%.1f", v) : std::string ("-inf"); }

json::Value channelToJson (const SteadyChannel& c, bool sine)
{
    json::Value v;
    v.set ("residualDb", db (c.residualDb));
    v.set ("nearDb", db (c.nearDb));
    v.set ("farDb", db (c.farDb));
    if (sine)
    {
        v.set ("thdDb", db (c.thdDb));
        v.set ("noiseDb", db (c.noiseDb));
    }
    v.set ("levelDbfs", db (c.powerDbfs));
    return v;
}

json::Value rowToJson (const SteadyRow& r, bool withCurve)
{
    const bool sine = r.id == "sine997";
    json::Value v;
    v.set ("levelDbfs", r.levelDbfs);
    v.set ("worstDb", db (r.worstDb));
    v.set ("L", channelToJson (r.left, sine));
    v.set ("R", channelToJson (r.right, sine));
    if (r.stereo)
    {
        v.set ("M", channelToJson (r.mid, sine));
        v.set ("S", channelToJson (r.side, sine));
    }
    else
        v.set ("sideDb", db (r.sideDb));
    if (r.id == "bassInterval")
        v.set ("imdDb", db (r.imdDb));
    if (sine)
        v.set ("onsetDb", db (r.onsetDb));
    if (withCurve && ! r.curveDb.empty())
    {
        v.set ("settleSeconds", r.settleSeconds);
        v.set ("settled", r.settled);
        json::Value curve { json::Value::Array {} };
        for (double c : r.curveDb)
            curve.push (db (c));
        v.set ("windowSeconds", r.windowSeconds);
        v.set ("curveDb", std::move (curve));
    }
    return v;
}

json::Value reportToJsonImpl (const SteadyReport& report, bool withCurves)
{
    json::Value v;
    v.set ("settleSeconds", SteadyReport::kSettleSeconds);
    v.set ("measureSeconds", SteadyReport::kMeasureSeconds);
    json::Value bass { json::Value::Array {} }, chords { json::Value::Array {} };
    for (const auto& r : report.rows)
    {
        if (r.id == "bassInterval")
            bass.push (rowToJson (r, withCurves));
        else if (r.id == "chords")
            chords.push (rowToJson (r, withCurves));
        else
            v.set (r.id, rowToJson (r, withCurves));
    }
    if (! bass.asArray().empty())
        v.set ("bassInterval", std::move (bass));
    if (! chords.asArray().empty())
        v.set ("chords", std::move (chords));
    if (withCurves)
        v.set ("chainSettleSeconds", report.settleSeconds());
    return v;
}

std::string rowName (const SteadyRow& r)
{
    if (r.id == "sine997")
        return "997 Hz -6 dBFS";
    if (r.id == "twoTones")
        return "two panned tones";
    if (r.id == "pad")
        return "wide pad -18 dBFS";
    if (r.id == "bassInterval")
        return "bass 50+63 Hz " + fmt ("%.0f", r.levelDbfs);
    return "chords " + fmt ("%.0f dBFS", r.levelDbfs);
}

/** A row's short name for the stage table's columns. */
std::string columnName (const SteadyRow& r)
{
    if (r.id == "sine997")
        return "997 Hz";
    if (r.id == "twoTones")
        return "2 tones";
    if (r.id == "pad")
        return "pad";
    return (r.id == "bassInterval" ? "bass " : "chords ") + fmt ("%.0f", r.levelDbfs);
}

/** One compact figure per row for the stage table: the residual (IMD for the bass interval). */
double rowFigure (const SteadyRow& r) { return r.id == "bassInterval" ? r.imdDb : r.worstDb; }
} // namespace

json::Value steadyToJson (const SteadyReport& report) { return reportToJsonImpl (report, true); }

json::Value stagesToJson (const StageReport& report)
{
    json::Value list { json::Value::Array {} };
    for (const auto& s : report.stages)
    {
        json::Value v;
        v.set ("stage", s.name);
        v.set ("active", s.active);
        if (s.active)
        {
            v.set ("solo", reportToJsonImpl (s.solo, false));
            v.set ("soloSettleSeconds", s.solo.settleSeconds());
            v.set ("without", reportToJsonImpl (s.without, false));
            v.set ("pinkAudibleDb", db (s.pinkAudibleDb));
            v.set ("pinkResidualDb", db (s.pinkResidualDb));
            v.set ("pinkWithoutAudibleDb", db (s.pinkWithoutAudibleDb));
        }
        list.push (std::move (v));
    }
    json::Value v;
    v.set ("none", reportToJsonImpl (report.none, false));
    v.set ("pinkAudibleNoneDb", db (report.pinkAudibleNoneDb));
    v.set ("pinkAudibleAllDb", db (report.pinkAudibleAllDb));
    v.set ("stages", std::move (list));
    return v;
}

std::string formatSteady (const SteadyReport& report)
{
    std::string s = "Settled : after " + fmt ("%.0f s", SteadyReport::kSettleSeconds) + ", over " + fmt ("%.0f s", SteadyReport::kMeasureSeconds)
                    + ", 20 Hz - 20 kHz, dB re each channel (residual: all but the tones; near: within 2 Hz of a tone; far: > 10 Hz)\n";
    for (const auto& r : report.rows)
    {
        char buf[256];
        std::snprintf (buf, sizeof (buf), "  %-22s", rowName (r).c_str());
        s += buf;
        if (r.id == "sine997")
            s += "THD+N L " + dbText (r.left.residualDb) + " R " + dbText (r.right.residualDb) + " (THD " + dbText (std::max (r.left.thdDb, r.right.thdDb))
                 + ", N " + dbText (std::max (r.left.noiseDb, r.right.noiseDb)) + ")";
        else
            s += "L " + dbText (r.left.residualDb) + " R " + dbText (r.right.residualDb);
        if (r.stereo)
            s += " S " + dbText (r.side.residualDb) + " M " + dbText (r.mid.residualDb);
        else
            s += ", side " + dbText (r.sideDb);
        s += "; near " + dbText (std::max (r.left.nearDb, r.right.nearDb)) + ", far " + dbText (std::max (r.left.farDb, r.right.farDb));
        if (r.id == "bassInterval")
            s += "; IMD " + dbText (r.imdDb);
        if (r.id == "sine997" && ! r.curveDb.empty())
            s += "; 1-3 s after the onset " + dbText (r.onsetDb);
        if (! r.curveDb.empty())
            s += "; settled " + (r.settled ? std::string() : std::string ("only ")) + "after " + fmt ("%.1f s", r.settleSeconds);
        s += " dB\n";
    }
    return s;
}

std::string formatStages (const StageReport& report)
{
    if (report.none.rows.empty())
        return {};
    std::string s = "Stages  : each stage alone (every other module held off) / the chain without it: settled residual dB (bass: IMD), "
                    "the stage's settling time alone, and the audible residual on pink -18 dBFS (the protection loop's measure)\n";
    char buf[512];
    std::snprintf (buf, sizeof (buf), "  %-12s", "");
    s += buf;
    for (const auto& r : report.none.rows)
    {
        std::snprintf (buf, sizeof (buf), " %16s", columnName (r).c_str());
        s += buf;
    }
    s += "   settle  pink\n";
    const auto line = [&] (const std::string& name, const SteadyReport& solo, const SteadyReport* without, const std::string& tail) {
        std::snprintf (buf, sizeof (buf), "  %-12s", name.c_str());
        std::string l = buf;
        for (size_t i = 0; i < solo.rows.size(); ++i)
        {
            std::string cell = dbText (rowFigure (solo.rows[i]));
            if (without != nullptr && i < without->rows.size())
                cell += " / " + dbText (rowFigure (without->rows[i]));
            std::snprintf (buf, sizeof (buf), " %16s", cell.c_str());
            l += buf;
        }
        return l + tail + "\n";
    };
    s += line ("(none)", report.none, nullptr,
               fmt ("   %5.1f s", report.none.settleSeconds()) + "   " + dbText (report.pinkAudibleNoneDb) + " (whole chain " + dbText (report.pinkAudibleAllDb) + ")");
    for (const auto& st : report.stages)
    {
        if (! st.active)
        {
            s += "  " + st.name + ": off\n";
            continue;
        }
        s += line (st.name, st.solo, &st.without,
                   fmt ("   %5.1f s", st.solo.settleSeconds()) + "   " + dbText (st.pinkAudibleDb) + " / " + dbText (st.pinkWithoutAudibleDb));
    }
    return s;
}
} // namespace flub::cli
