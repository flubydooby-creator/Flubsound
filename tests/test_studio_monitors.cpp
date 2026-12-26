// Studio Monitors (docs/13 S13, docs/03 §7.10): the two speakers, the centre
// correction, the control room, level, clicks and hygiene of the module, then
// the parameters and the chain's rules around it.
#include "TestFramework.h"
#include "TestSignals.h"

#include "flub/analysis/LoudnessMeter.h"
#include "flub/analysis/SpatialMetrics.h"
#include "flub/common/Denormals.h"
#include "flub/dsp/Fft.h"
#include "flub/dsp/StudioMonitors.h"
#include "flub/engine/Parameters.h"
#include "flub/engine/ProcessingChain.h"
#include "flub/io/Json.h"
#include "flub/io/PresetIO.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <complex>
#include <cstdio>
#include <deque>
#include <functional>
#include <limits>
#include <numeric>
#include <string>
#include <vector>

using namespace flub;
using namespace flubtest;

namespace
{
constexpr double kFs = 48000.0;
using Vec = std::vector<float>;

struct Stereo
{
    Vec l, r;
    int size() const { return static_cast<int> (l.size()); }
};

/** in through the module, on and settled from the first sample. */
Stereo render (const Stereo& in, float room, double fs = kFs, int block = 512, bool on = true)
{
    ScopedNoDenormals noDenormals;
    StudioMonitors m;
    m.setParams ({ on, room });
    m.prepare ({ fs, block, 2 });
    Stereo out = in;
    float* ch[] = { out.l.data(), out.r.data() };
    for (int pos = 0; pos < in.size(); pos += block)
        m.process (AudioBlock (ch, 2, std::min (block, in.size() - pos), pos));
    return out;
}

/** Ear responses to an impulse with the given channel gains. */
BinauralIr response (float left, float right, float room, double fs = kFs, double seconds = 0.8)
{
    const auto n = static_cast<size_t> (seconds * fs);
    Stereo x { Vec (n), Vec (n) };
    x.l[0] = left;
    x.r[0] = right;
    Stereo y = render (x, room, fs);
    return { std::move (y.l), std::move (y.r) };
}

double energy (const Vec& x, int begin, int end)
{
    double e = 0.0;
    for (int i = std::max (0, begin); i < std::min (end, static_cast<int> (x.size())); ++i)
        e += static_cast<double> (x[static_cast<size_t> (i)]) * static_cast<double> (x[static_cast<size_t> (i)]);
    return e;
}

double db10 (double p) { return 10.0 * std::log10 (std::max (p, 1.0e-30)); }

/** Zero-phase-free band-pass: two Butterworth-like SVF pairs at the edges. */
Vec bandPass (const Vec& x, double loHz, double hiHz, double fs)
{
    SvfCoeffs hp = SvfCoeffs::make (FilterType::HighPass, loHz, 0.70710678, 0.0, fs);
    SvfCoeffs lp = SvfCoeffs::make (FilterType::LowPass, std::min (hiHz, 0.45 * fs), 0.70710678, 0.0, fs);
    SvfState s[4];
    Vec y = x;
    for (auto& v : y)
        v = svfTick (lp, s[3], svfTick (lp, s[2], svfTick (hp, s[1], svfTick (hp, s[0], v))));
    return y;
}

Vec octave (const Vec& x, double hz, double fs) { return bandPass (x, hz / std::sqrt (2.0), hz * std::sqrt (2.0), fs); }

Vec from (const Vec& x, double seconds, double fs)
{
    return Vec (x.begin() + static_cast<std::ptrdiff_t> (seconds * fs), x.end());
}

/** Reverberation time by backward integration, -5 .. -25 dB (T20). */
double rt60 (const Vec& x, double fs)
{
    std::vector<double> edc (x.size());
    double e = 0.0;
    for (size_t i = x.size(); i-- > 0;)
    {
        e += static_cast<double> (x[i]) * static_cast<double> (x[i]);
        edc[i] = e;
    }
    const auto at = [&] (double level) {
        size_t i = 0;
        while (i < edc.size() && db10 (edc[i] / edc[0]) > level)
            ++i;
        return static_cast<double> (i) / fs;
    };
    // Least squares over the range, so a ripple at one end does not decide.
    const double t0 = at (-5.0), t1 = at (-25.0);
    double sx = 0, sy = 0, sxx = 0, sxy = 0, n = 0;
    for (double t = t0; t < t1; t += (t1 - t0) / 200.0)
    {
        const double y = db10 (edc[static_cast<size_t> (t * fs)] / edc[0]);
        sx += t; sy += y; sxx += t * t; sxy += t * y; n += 1.0;
    }
    return -60.0 / ((n * sxy - sx * sy) / (n * sxx - sx * sx));
}

/** Per 1/3 octave: the level of a source at both ears (power mean) in dB re
    the same source with the module off, exact centres 31.5 Hz - 16 kHz.
    kind: 0 centre, 1 the mean of hard-left and hard-right (= uncorrelated). */
std::vector<double> toneDb (float room, int kind, double fs = kFs)
{
    const auto bands = thirdOctaveBands (fs, 31.5, 16000.0);
    std::vector<double> out (bands.size());
    const auto add = [&] (float l, float r, double reference) {
        const BinauralIr ir = response (l, r, room, fs, 0.9);
        const auto a = thirdOctaveLevelsDb (ir.left, fs, bands), b = thirdOctaveLevelsDb (ir.right, fs, bands);
        for (size_t i = 0; i < bands.size(); ++i)
            out[i] += (std::pow (10.0, 0.1 * a[i]) + std::pow (10.0, 0.1 * b[i])) / reference;
    };
    if (kind == 0)
        add (1.0f, 1.0f, 2.0);
    else
    {
        add (1.0f, 0.0f, 2.0);
        add (0.0f, 1.0f, 2.0);
    }
    for (auto& v : out)
        v = db10 (v);
    return out;
}

/** The centred source's response at both ears without the correction, dB re off. */
double uncorrectedCentreDb (double hz)
{
    const double w = kTwoPi * hz, a = 0.0875, c = 343.0;
    const auto path = [&] (double degrees) {
        const double alpha = 1.05 + 0.95 * std::cos (degrees * 1.2 * kPi / 180.0);
        const double t = degrees * kPi / 180.0;
        const double delay = a / c * (t < kPi / 2.0 ? 1.0 - std::cos (t) : 1.0 + t - kPi / 2.0);
        const std::complex<double> s (0.0, w * a / (2.0 * c));
        return (1.0 + alpha * s) / (1.0 + s) * std::exp (std::complex<double> (0.0, -w * delay));
    };
    return 20.0 * std::log10 (std::abs (path (60.0) + path (120.0)) / std::sqrt (2.0));
}

double loudness (const Stereo& x, double fs = kFs)
{
    LoudnessMeter meter;
    meter.prepare (fs, 2);
    Stereo copy = x;
    float* ch[] = { copy.l.data(), copy.r.data() };
    for (int pos = 0; pos < x.size(); pos += 480)
        meter.process (AudioBlock (ch, 2, std::min (480, x.size() - pos), pos));
    return static_cast<double> (meter.getIntegratedLufs());
}

double peakDb (const Stereo& x)
{
    return toDb (std::max (peakAbs (x.l.data(), x.size()), peakAbs (x.r.data(), x.size())));
}

/** Music-like programmes, 8 s over Am - F - C - G, one bar a second, mixed the
    usual way (kick, bass and voice in the middle): a band (drums, bass, a
    lead line, wide guitars and hats), a synthwave mix (a panned arpeggio, a
    saw bass, a wide detuned pad) and a voice with an acoustic guitar. */
Stereo programme (int which)
{
    const int n = static_cast<int> (8.0 * kFs);
    static const Vec table = [] {
        Vec t (2049); // one period of a saw of 14 partials, softened as a filtered synth's
        for (size_t i = 0; i < t.size(); ++i)
            for (int k = 1; k <= 14; ++k)
                t[i] += static_cast<float> (std::sin (kTwoPi * k * static_cast<double> (i) / 2048.0) / (k * std::sqrt (1.0 + 0.04 * k * k)));
        return t;
    }();
    Stereo x { Vec (static_cast<size_t> (n)), Vec (static_cast<size_t> (n)) };
    const Vec noiseL = whiteNoise (n, 1.0f, 11u), noiseR = whiteNoise (n, 1.0f, 12u);
    std::array<double, 10> phase {};
    const auto saw = [&] (size_t v, double hz) {
        phase[v] = std::fmod (phase[v] + hz / kFs, 1.0);
        const double at = phase[v] * 2048.0;
        const auto i = static_cast<size_t> (at);
        return static_cast<double> (table[i]) + (at - static_cast<double> (i)) * static_cast<double> (table[i + 1] - table[i]);
    };
    constexpr double chords[4][4] = { { 55.0, 220.0, 261.6, 329.6 }, { 43.65, 220.0, 261.6, 349.2 }, { 65.41, 196.0, 261.6, 329.6 }, { 49.0, 196.0, 246.9, 293.7 } };
    constexpr double melody[] = { 440.0, 523.3, 659.3, 587.3, 523.3, 440.0, 349.2, 440.0, 392.0, 523.3, 659.3, 784.0, 587.3, 493.9, 392.0, 493.9 };
    double hpL = 0, hpR = 0, lastL = 0, lastR = 0;
    for (int i = 0; i < n; ++i)
    {
        const auto s = static_cast<size_t> (i);
        const double t = i / kFs, beat = std::fmod (t, 0.5), eighth = std::fmod (t, 0.25), sixteenth = std::fmod (t, 0.125);
        const auto& chord = chords[static_cast<int> (t) % 4];
        const double note = melody[static_cast<int> (t / 0.25) % 16];
        const double nl = static_cast<double> (noiseL[s]), nr = static_cast<double> (noiseR[s]);
        hpL = 0.7 * (hpL + nl - lastL);
        hpR = 0.7 * (hpR + nr - lastR);
        lastL = nl;
        lastR = nr;
        const double kick = 0.5 * std::exp (-beat * 14.0) * std::sin (kTwoPi * (50.0 * beat + 5.0 * (1.0 - std::exp (-beat * 35.0))));
        double l = 0, r = 0;
        if (which == 0)
        {
            const double lead = 0.11 * saw (0, note * (1.0 + 0.004 * std::sin (kTwoPi * 5.0 * t)));
            const double snare = 0.16 * std::exp (-std::fmod (t + 0.5, 1.0) * 18.0) * nl;
            const double middle = kick + 0.16 * saw (1, chord[0]) + lead + snare;
            l = middle + 0.05 * (saw (2, chord[1]) + saw (3, chord[2]) + saw (4, chord[3])) + 0.05 * std::exp (-eighth * 40.0) * hpL;
            r = middle + 0.05 * (saw (5, 1.003 * chord[1]) + saw (6, 0.997 * chord[2]) + saw (7, 1.004 * chord[3])) + 0.03 * std::exp (-eighth * 40.0) * hpL;
        }
        else if (which == 1)
        {
            const double arp = 0.13 * std::exp (-sixteenth * 12.0) * saw (0, 2.0 * chord[1 + static_cast<int> (t / 0.125) % 3]);
            const double middle = 0.8 * kick + 0.2 * (0.4 + 0.6 * std::min (1.0, beat * 6.0)) * saw (1, chord[0]) + 0.05 * saw (8, note);
            l = middle + arp + 0.05 * (saw (2, chord[1]) + saw (3, chord[2]) + saw (4, chord[3])) + 0.02 * hpL;
            r = middle + 0.5 * arp + 0.05 * (saw (5, 1.006 * chord[1]) + saw (6, 0.994 * chord[2]) + saw (7, 1.006 * chord[3])) + 0.02 * hpR;
        }
        else
        {
            const double gate = std::fmod (t, 0.6) < 0.45 ? 1.0 : 0.05;
            const double voice = 0.18 * gate * saw (0, 0.5 * note * (1.0 + 0.01 * std::sin (kTwoPi * 5.5 * t))) + 0.02 * gate * hpL;
            const double pluck = 0.09 * std::exp (-eighth * 9.0) * (saw (1, chord[1 + static_cast<int> (t / 0.25) % 3]) + 0.6 * saw (2, 2.0 * chord[2]) + saw (3, 2.0 * chord[0]));
            l = voice + pluck;
            r = voice + 0.4 * pluck;
        }
        x.l[s] = static_cast<float> (0.7 * l);
        x.r[s] = static_cast<float> (0.7 * r);
    }
    return x;
}
const char* const kProgrammes[] = { "band", "synthwave", "voice and guitar" };

/** Largest |second difference| (a click's signature on a smooth signal). */
double maxCurvature (const Vec& x, int start, int length)
{
    double m = 0.0;
    for (int i = std::max (1, start); i < std::min (start + length, static_cast<int> (x.size()) - 1); ++i)
    {
        const auto s = static_cast<size_t> (i);
        m = std::max (m, std::abs (static_cast<double> (x[s + 1]) - 2.0 * static_cast<double> (x[s]) + static_cast<double> (x[s - 1])));
    }
    return m;
}

constexpr double kOctaves[] = { 125.0, 250.0, 500.0, 1000.0, 2000.0, 4000.0, 8000.0 };
} // namespace

//==============================================================================
TEST_CASE ("StudioMonitors (S13): each speaker's ITD is 0.25 - 0.30 ms and its ILD rises with frequency, left and right mirrored; the near ear has no added latency")
{
    for (double fs : { 44100.0, 48000.0, 96000.0 })
    {
        const BinauralIr left = response (1.0f, 0.0f, 0.0f, fs, 0.3), right = response (0.0f, 1.0f, 0.0f, fs, 0.3);
        int lag = 0;
        const double iacc = interauralCrossCorrelation (left.left, left.right, 0, static_cast<int> (0.003 * fs), static_cast<int> (0.001 * fs), &lag);
        CHECK_GE (iacc, 0.5);
        // The lag to a fraction of a sample: the far ear's phase at 200 - 500 Hz has the ITD too, but the
        // envelope of the peak is what a listener lateralises; a parabola through the three samples around it.
        const auto xc = [&] (int k) {
            double s = 0.0;
            for (size_t i = 0; i + static_cast<size_t> (std::abs (k)) < left.left.size() / 8; ++i)
                s += static_cast<double> (left.left[i]) * static_cast<double> (left.right[i + static_cast<size_t> (k)]);
            return s;
        };
        const double y0 = xc (lag - 1), y1 = xc (lag), y2 = xc (lag + 1);
        const double itd = (lag + 0.5 * (y0 - y2) / (y0 - 2.0 * y1 + y2)) * 1000.0 / fs;
        std::printf ("    measured %.0f Hz: ITD %.3f ms; ILD", fs, itd);
        CHECK_GE (itd, 0.25);
        CHECK_LE (itd, 0.30);

        double previous = 0.0;
        for (double hz : { 250.0, 500.0, 1000.0, 2000.0, 4000.0, 8000.0 })
        {
            const auto ild = [&] (const BinauralIr& ir) {
                const Vec l = octave (ir.left, hz, fs), r = octave (ir.right, hz, fs);
                return db10 (energy (l, 0, static_cast<int> (l.size())) / energy (r, 0, static_cast<int> (r.size())));
            };
            const double d = ild (left);
            std::printf (" %.1f", d);
            CHECK_NEAR (ild (right), -d, 0.05);
            CHECK_GE (d, previous - 0.3);
            previous = d;
        }
        std::printf (" dB at 250 Hz - 8 kHz\n");
        CHECK_GE (previous, 9.0);
        CHECK_LE (previous, 16.0);
        // Zero latency: the first sample already holds the direct sound.
        CHECK_GE (std::abs (static_cast<double> (left.left[0])), 0.3);
    }
    StudioMonitors m;
    CHECK (m.latencySamples() == 0);
}

TEST_CASE ("StudioMonitors (S13): the centre correction brings the pair's 1.3 - 1.6 kHz hollow from -7 dB to the compromise (within 2.7 dB of off), bass within 1.2 dB")
{
    double before = 0.0, after = 0.0;
    const auto bands = thirdOctaveBands (kFs, 31.5, 16000.0);
    const auto tone = toneDb (0.0f, 0);
    REQUIRE (tone.size() == bands.size());
    for (size_t i = 0; i < bands.size(); ++i)
    {
        double p = 0.0;
        for (int k = -8; k <= 8; ++k)
            p += std::pow (10.0, 0.1 * uncorrectedCentreDb (thirdOctaveExactHz (bands[i]) * std::pow (2.0, k / 48.0))) / 17.0;
        const double raw = db10 (p);
        if (bands[i] >= 1000.0 && bands[i] <= 2000.0)
        {
            before = std::min (before, raw);
            after = std::min (after, tone[i]);
        }
        if (bands[i] <= 400.0)
        {
            CHECK_GE (raw, 1.5);
            CHECK_LE (std::abs (tone[i]), 1.2);
        }
        CHECK_LE (std::abs (tone[i]), 2.7);
    }
    std::printf ("    measured centred source, deepest 1/3 octave 1 - 2 kHz: %.2f dB without the correction, %.2f dB with it\n", before, after);
    CHECK_LE (before, -6.5);
    CHECK_GE (after, -2.7);
    CHECK_LE (after, -1.0); // a compromise, not an inverse
}

TEST_CASE ("StudioMonitors (S13): 1/3-octave tone against off, centred and wide, at Room 0 / 50 / 100 %")
{
    const auto bands = thirdOctaveBands (kFs, 31.5, 16000.0);
    for (float room : { 0.0f, 0.5f, 1.0f })
        for (int kind = 0; kind < 2; ++kind)
        {
            const auto tone = toneDb (room, kind);
            size_t worst = 0;
            for (size_t i = 0; i < bands.size(); ++i)
                if (std::abs (tone[i]) > std::abs (tone[worst]))
                    worst = i;
            std::printf ("    measured Room %3.0f %%, %s source: largest deviation %+.2f dB at %.0f Hz\n", 100.0 * static_cast<double> (room),
                         kind == 0 ? "centred" : "wide   ", tone[worst], bands[worst]);
            CHECK_LE (std::abs (tone[worst]), room < 0.75f ? 3.0 : 4.0);
        }
}

TEST_CASE ("StudioMonitors (S13): six early reflections per speaker within 15 ms, each at least 10 dB under the direct sound at 100 %")
{
    const auto window = [] (const Vec& l, const Vec& r, double ms) {
        const int at = static_cast<int> (ms * 0.001 * kFs), half = static_cast<int> (0.0004 * kFs);
        return energy (l, at - half, at + half) + energy (r, at - half, at + half);
    };
    for (int speaker = 0; speaker < 2; ++speaker)
    {
        const BinauralIr ir = response (speaker == 0 ? 1.0f : 0.0f, speaker == 0 ? 0.0f : 1.0f, 1.0f);
        const Vec l = bandPass (ir.left, 1000.0, 8000.0, kFs), r = bandPass (ir.right, 1000.0, 8000.0, kFs);
        const double direct = energy (l, 0, 96) + energy (r, 0, 96);
        // Local maxima of a 0.8 ms window from 3 to 15.5 ms.
        std::vector<std::pair<double, double>> found; // ms, dB
        const double step = 0.05;
        for (double ms = 3.0; ms <= 15.5; ms += step)
        {
            const double e = window (l, r, ms);
            bool peak = true;
            for (double o = -0.3; o <= 0.31 && peak; o += step)
                peak = window (l, r, ms + o) <= e;
            if (peak && db10 (e / direct) > -22.0 && (found.empty() || ms - found.back().first > 0.5))
                found.push_back ({ ms, db10 (e / direct) });
        }
        std::printf ("    measured %s speaker:", speaker == 0 ? "left " : "right");
        for (const auto& f : found)
        {
            std::printf (" %.1f ms %.1f dB", f.first, f.second);
            CHECK_LE (f.second, -10.0);
        }
        std::printf ("\n");
        CHECK (found.size() >= 6);
    }
}

TEST_CASE ("StudioMonitors (S13): RT60 per octave 125 Hz - 8 kHz lies between 0.2 and 0.4 s at every sample rate")
{
    for (double fs : { 44100.0, 48000.0, 96000.0 })
    {
        const BinauralIr ir = response (1.0f, 0.0f, 1.0f, fs, 0.9);
        std::printf ("    measured %.0f Hz, RT60:", fs);
        for (double hz : kOctaves)
        {
            const double t = rt60 (from (octave (ir.left, hz, fs), 0.02, fs), fs);
            std::printf (" %.0f Hz %.2f s", hz, t);
            CHECK_GE (t, 0.19);
            CHECK_LE (t, 0.40);
        }
        std::printf ("\n");
    }
}

TEST_CASE ("StudioMonitors (S13): the tail is dense and does not flutter - echo density of noise by 40 ms, no periodic echo in its autocorrelation, no resonance above noise by more than 4 dB")
{
    for (int source = 0; source < 2; ++source)
    {
        const BinauralIr ir = response (1.0f, source == 0 ? 1.0f : 0.0f, 1.0f);
        const Vec& x = ir.left;
        // Echo density (Abel & Huang): the share of samples outside one
        // standard deviation in 20 ms, over that of Gaussian noise.
        const auto density = [&] (double ms) {
            const int c = static_cast<int> (ms * 0.001 * kFs), half = 480;
            double ww = 0, wp = 0, wo = 0;
            for (int i = -half; i <= half; ++i)
            {
                const double w = 0.5 + 0.5 * std::cos (kPi * i / half), v = static_cast<double> (x[static_cast<size_t> (c + i)]);
                ww += w;
                wp += w * v * v;
            }
            const double sigma = std::sqrt (wp / ww);
            for (int i = -half; i <= half; ++i)
                if (std::abs (static_cast<double> (x[static_cast<size_t> (c + i)])) > sigma)
                    wo += 0.5 + 0.5 * std::cos (kPi * i / half);
            return wo / ww / 0.3173;
        };
        const double d40 = density (40.0), d60 = density (60.0);

        // 40 - 300 ms with the decay taken out, then the power spectrum
        // flattened by its own 1/3-octave mean: autocorrelation and peak.
        constexpr int size = 32768;
        const int begin = static_cast<int> (0.04 * kFs), end = static_cast<int> (0.3 * kFs);
        std::vector<Fft::Complex> bins (size / 2 + 1);
        Vec t (size);
        const auto analyse = [&] (const std::function<double (int)>& sample) {
            std::fill (t.begin(), t.end(), 0.0f);
            for (int i = begin; i < end; ++i)
                t[static_cast<size_t> (i - begin)] = static_cast<float> (sample (i));
            Fft fft;
            fft.prepare (size);
            fft.forwardReal (t.data(), bins.data());
            std::vector<double> power (bins.size()), sum (bins.size() + 1);
            for (size_t i = 0; i < bins.size(); ++i)
            {
                power[i] = static_cast<double> (std::norm (bins[i]));
                sum[i + 1] = sum[i] + power[i];
            }
            double peak = 0.0;
            for (size_t i = 0; i < bins.size(); ++i)
            {
                const double hz = static_cast<double> (i) * kFs / size;
                double flat = 0.0;
                if (hz > 200.0 && hz < 10000.0)
                {
                    const auto lo = static_cast<size_t> (static_cast<double> (i) / 1.1225), hi = static_cast<size_t> (static_cast<double> (i) * 1.1225) + 1;
                    flat = power[i] / ((sum[hi] - sum[lo]) / static_cast<double> (hi - lo));
                }
                peak = std::max (peak, flat);
                bins[i] = { static_cast<float> (flat), 0.0f };
            }
            fft.inverseReal (bins.data(), t.data());
            double ac = 0.0;
            for (int i = static_cast<int> (0.002 * kFs); i < static_cast<int> (0.1 * kFs); ++i)
                ac = std::max (ac, std::abs (static_cast<double> (t[static_cast<size_t> (i)]) / static_cast<double> (t[0])));
            return std::pair { ac, db10 (peak) };
        };
        const Vec noise = whiteNoise (static_cast<int> (0.4 * kFs), 1.0f, 77u);
        const auto tail = analyse ([&] (int i) { return static_cast<double> (x[static_cast<size_t> (i)]) * std::exp (6.908 / 0.3 * i / kFs); });
        const auto reference = analyse ([&] (int i) { return static_cast<double> (noise[static_cast<size_t> (i)]); });
        std::printf ("    measured %s tail: echo density %.2f at 40 ms, %.2f at 60 ms; largest autocorrelation 2 - 100 ms %.3f (noise %.3f); "
                     "highest line %.1f dB over its 1/3 octave (noise %.1f)\n",
                     source == 0 ? "centred  " : "hard-left", d40, d60, tail.first, reference.first, tail.second, reference.second);
        CHECK_GE (d40, 0.7);
        CHECK_GE (d60, 0.85);
        CHECK_LE (tail.first, 0.2);
        CHECK_LE (tail.second, reference.second + 4.0);
    }
}

TEST_CASE ("StudioMonitors (S13): the late field is decorrelated between the ears above 1 kHz and coherent in the bass, and the room adds no level below 100 Hz")
{
    const BinauralIr ir = response (1.0f, 0.0f, 1.0f);
    std::printf ("    measured late (80 ms on) interaural correlation:");
    for (double hz : kOctaves)
    {
        const Vec l = from (octave (ir.left, hz, kFs), 0.08, kFs), r = from (octave (ir.right, hz, kFs), 0.08, kFs);
        const double c = interauralCrossCorrelation (l, r, 0, static_cast<int> (l.size()), 48);
        std::printf (" %.0f Hz %.2f", hz, c);
        if (hz >= 1000.0)
            CHECK_LE (c, 0.4);
        if (hz <= 125.0)
            CHECK_GE (c, 0.8);
    }
    std::printf ("\n");

    // Below 100 Hz: a centred source at Room 0 / 50 / 100 %.
    const auto bands = thirdOctaveBands (kFs, 31.5, 16000.0);
    const auto dry = toneDb (0.0f, 0), half = toneDb (0.5f, 0), full = toneDb (1.0f, 0);
    double most = -100.0;
    for (size_t i = 0; i < bands.size() && bands[i] <= 100.0; ++i)
        most = std::max ({ most, half[i] - dry[i], full[i] - dry[i] });
    std::printf ("    measured bass (31.5 - 100 Hz) the room adds to a centred source: at most %+.2f dB\n", most);
    CHECK_LE (most, 0.3);
}

TEST_CASE ("StudioMonitors (S13): pink noise keeps its loudness within 0.3 LU at every Room, centred, hard-panned and uncorrelated")
{
    const int n = static_cast<int> (2.0 * kFs);
    const Vec a = pinkNoise (n, 0.1f, 5u), b = pinkNoise (n, 0.1f, 6u), none (static_cast<size_t> (n));
    const std::pair<const char*, Stereo> sources[] = { { "centred", { a, a } }, { "left", { a, none } }, { "right", { none, a } }, { "uncorrelated", { a, b } } };
    for (float room : { 0.0f, 0.25f, 0.5f, 0.75f, 1.0f })
    {
        std::printf ("    measured Room %3.0f %%:", 100.0 * static_cast<double> (room));
        for (const auto& s : sources)
        {
            const double d = loudness (render (s.second, room)) - loudness (s.second);
            std::printf (" %s %+.2f LU", s.first, d);
            CHECK_LE (std::abs (d), 0.3);
        }
        std::printf ("\n");
    }
}

TEST_CASE ("StudioMonitors (S13): three music-like programmes keep their loudness within 0.3 LU at Room 0, 50 and 100 %")
{
    for (int p = 0; p < 3; ++p)
    {
        const Stereo x = programme (p);
        std::printf ("    measured %-16s (%.1f LUFS):", kProgrammes[p], loudness (x));
        for (float room : { 0.0f, 0.5f, 1.0f })
        {
            const Stereo y = render (x, room);
            const double d = loudness (y) - loudness (x);
            std::printf (" Room %3.0f %% %+.2f LU, peak %+.2f dB;", 100.0 * static_cast<double> (room), d, peakDb (y) - peakDb (x));
            CHECK_LE (std::abs (d), 0.3);
        }
        std::printf ("\n");
    }
}

TEST_CASE ("StudioMonitors (S13): a mono sum of the two ears loses nothing - every 1/3 octave of a centred source stays within 3 dB of the mono input, a wide one's within 4 dB of its level")
{
    const auto bands = thirdOctaveBands (kFs, 31.5, 16000.0);
    for (float room : { 0.0f, 0.5f, 1.0f })
    {
        const auto sum = [&] (float l, float r) {
            const BinauralIr ir = response (l, r, room);
            Vec m (ir.left.size());
            for (size_t i = 0; i < m.size(); ++i)
                m[i] = 0.5f * (ir.left[i] + ir.right[i]);
            return thirdOctaveLevelsDb (m, kFs, bands);
        };
        const auto centre = sum (1.0f, 1.0f), side = sum (1.0f, 0.0f);
        double lowest = 100.0, highest = -100.0, sideLowest = 100.0;
        for (size_t i = 0; i < bands.size(); ++i)
        {
            lowest = std::min (lowest, centre[i]);
            highest = std::max (highest, centre[i]);
            sideLowest = std::min (sideLowest, side[i] + 6.02); // off: half of one channel
        }
        std::printf ("    measured mono sum, Room %3.0f %%: centre %+.2f .. %+.2f dB, a hard-panned source not under %+.2f dB\n",
                     100.0 * static_cast<double> (room), lowest, highest, sideLowest);
        CHECK_GE (lowest, -3.0);
        CHECK_LE (highest, 3.0);
        CHECK_GE (sideLowest, -4.0);
    }
}

TEST_CASE ("StudioMonitors (S13): off, the block is bit-identical and nothing runs; switched off, it fades and stops")
{
    const Stereo x = programme (0);
    const Stereo off = render (x, 1.0f, kFs, 512, false);
    CHECK (off.l == x.l);
    CHECK (off.r == x.r);

    StudioMonitors m;
    m.prepare ({ kFs, 512, 2 });
    CHECK (! m.isRunning());
    m.setParams ({ true, 0.5f });
    CHECK (m.isRunning());
    Stereo y = x;
    float* ch[] = { y.l.data(), y.r.data() };
    const auto run = [&] (int first, int count) {
        for (int pos = first; pos < first + count; pos += 512)
            m.process (AudioBlock (ch, 2, 512, pos));
    };
    run (0, 512 * 100);
    m.setParams ({ false, 0.5f });
    CHECK (m.isRunning()); // fading
    run (512 * 100, 512 * 10);
    CHECK (! m.isRunning());
    run (512 * 110, 512 * 10);
    CHECK (std::equal (y.l.begin() + 512 * 110, y.l.begin() + 512 * 120, x.l.begin() + 512 * 110));
    CHECK (! std::equal (y.l.begin() + 512 * 50, y.l.begin() + 512 * 60, x.l.begin() + 512 * 50));
    // Mono and multichannel blocks are not touched.
    m.setParams ({ true, 0.5f });
    Stereo z = x;
    float* one[] = { z.l.data() };
    m.process (AudioBlock (one, 1, 512));
    CHECK (z.l == x.l);
}

TEST_CASE ("StudioMonitors (S13): the output does not depend on the block size (1 to 4096 samples, 44.1 - 192 kHz), Room and switch changes included")
{
    for (double fs : { 44100.0, 192000.0, 16000.0 })
    {
        const int n = 8 * 4096;
        Stereo x { whiteNoise (n, 0.25f, 3u), whiteNoise (n, 0.25f, 4u) };
        const auto run = [&] (int block) {
            ScopedNoDenormals noDenormals;
            StudioMonitors m;
            m.prepare ({ fs, 4096, 2 });
            Stereo y = x;
            float* ch[] = { y.l.data(), y.r.data() };
            for (int pos = 0; pos < n; pos += 4096)
            {
                m.setParams ({ pos >= 4096 && pos != 5 * 4096, pos >= 3 * 4096 ? 1.0f : 0.3f });
                for (int i = 0; i < 4096; i += block)
                    m.process (AudioBlock (ch, 2, std::min (block, 4096 - i), pos + i));
            }
            return y;
        };
        const Stereo reference = run (4096);
        CHECK (reference.l != x.l);
        for (int block : { 1, 64, 100, 480, 1024 })
        {
            const Stereo y = run (block);
            if (y.l != reference.l)
            {
                int i = 0;
                while (y.l[static_cast<size_t> (i)] == reference.l[static_cast<size_t> (i)])
                    ++i;
                std::printf ("    %.0f Hz, block %d: first difference at sample %d (%.9g / %.9g)\n", fs, block, i,
                             static_cast<double> (y.l[static_cast<size_t> (i)]), static_cast<double> (reference.l[static_cast<size_t> (i)]));
            }
            CHECK (y.l == reference.l);
            CHECK (y.r == reference.r);
        }
    }
}

TEST_CASE ("StudioMonitors (S13): tone and delay do not depend on the sample rate (44.1 - 192 kHz within 0.7 dB per 1/3 octave)")
{
    const auto reference = toneDb (0.5f, 0, 48000.0);
    for (double fs : { 44100.0, 96000.0, 192000.0 })
    {
        const auto tone = toneDb (0.5f, 0, fs);
        double worst = 0.0;
        for (size_t i = 0; i < reference.size(); ++i)
            worst = std::max (worst, std::abs (tone[i] - reference[i]));
        std::printf ("    measured %.0f Hz against 48 kHz: at most %.2f dB per 1/3 octave\n", fs, worst);
        CHECK_LE (worst, 0.7);
    }
}

TEST_CASE ("StudioMonitors (S13): switching on, off and moving Room is click-free")
{
    // A panned sine at its peak when the setting jumps: no curvature spike
    // above the steady renders' own.
    const int n = 24000, change = 9600;
    const auto check = [&] (StudioMonitorsParams a, StudioMonitorsParams b, double hz) {
        const Vec tone = sine (hz, kFs, n, 0.25f, 0.5 * kPi - kTwoPi * hz * change / kFs);
        const auto run = [&] (StudioMonitorsParams first, StudioMonitorsParams second) {
            ScopedNoDenormals noDenormals;
            StudioMonitors m;
            m.setParams (first);
            m.prepare ({ kFs, 480, 2 });
            Stereo y { tone, tone };
            for (auto& v : y.r)
                v *= 0.25f;
            float* ch[] = { y.l.data(), y.r.data() };
            for (int pos = 0; pos < n; pos += 480)
            {
                if (pos == change)
                    m.setParams (second);
                m.process (AudioBlock (ch, 2, 480, pos));
            }
            return y;
        };
        const Stereo from1 = run (a, a), to = run (b, b), jump = run (a, b);
        double worst = 0.0;
        for (int c = 0; c < 2; ++c)
        {
            const auto& s1 = c == 0 ? from1.l : from1.r;
            const auto& s2 = c == 0 ? to.l : to.r;
            const auto& j = c == 0 ? jump.l : jump.r;
            const double bound = std::max (maxCurvature (s1, 4800, 4800), maxCurvature (s2, 14400, 9000));
            worst = std::max (worst, maxCurvature (j, change - 100, 9600) / bound);
        }
        CHECK_LE (worst, 2.0);
        return worst;
    };
    double worst = 0.0;
    for (double hz : { 60.0, 300.0, 1410.0 })
    {
        worst = std::max (worst, check ({ false, 0.5f }, { true, 0.5f }, hz));
        worst = std::max (worst, check ({ true, 0.5f }, { false, 0.5f }, hz));
        worst = std::max (worst, check ({ true, 0.0f }, { true, 1.0f }, hz));
        worst = std::max (worst, check ({ true, 1.0f }, { true, 0.0f }, hz));
    }
    std::printf ("    measured switches: largest curvature %.2f x the steady renders' (limit 2)\n", worst);
}

TEST_CASE ("StudioMonitors (S13): silence decays to exact zero without denormals, NaN and infinite input are left behind, reset starts clean")
{
    StudioMonitors m; // no ScopedNoDenormals: the module's own hygiene
    m.setParams ({ true, 1.0f });
    m.prepare ({ kFs, 512, 2 });
    const Vec noise = whiteNoise (512, 0.5f, 8u);
    Stereo y { noise, noise };
    float* ch[] = { y.l.data(), y.r.data() };
    m.process (AudioBlock (ch, 2, 512));
    bool subnormal = false;
    int silentAt = -1;
    for (int b = 0; b < 1200; ++b) // 12.8 s
    {
        std::fill (y.l.begin(), y.l.end(), 0.0f);
        std::fill (y.r.begin(), y.r.end(), 0.0f);
        m.process (AudioBlock (ch, 2, 512));
        double sum = 0.0;
        for (int c = 0; c < 2; ++c)
            for (int i = 0; i < 512; ++i)
            {
                const float v = ch[c][i];
                sum += std::abs (static_cast<double> (v));
                subnormal = subnormal || (v != 0.0f && std::abs (v) < std::numeric_limits<float>::min());
            }
        if (sum == 0.0 && silentAt < 0)
            silentAt = b;
        if (silentAt >= 0)
            CHECK (sum == 0.0);
    }
    CHECK (! subnormal);
    CHECK (silentAt >= 0);
    std::printf ("    measured silence after %.2f s\n", silentAt * 512 / kFs);
    CHECK_LE (silentAt * 512 / kFs, 4.0);

    // The same input after NaN / inf renders what a fresh module renders.
    const auto poison = [&] (float bad) {
        std::fill (y.l.begin(), y.l.end(), 0.0f);
        std::fill (y.r.begin(), y.r.end(), 0.0f);
        y.l[100] = bad;
        m.process (AudioBlock (ch, 2, 512));
        for (int b = 0; b < 4; ++b)
        {
            y.l = y.r = noise;
            ch[0] = y.l.data();
            ch[1] = y.r.data();
            m.process (AudioBlock (ch, 2, 512));
        }
        bool finite = true;
        for (int i = 0; i < 512; ++i)
            finite = finite && std::isfinite (y.l[static_cast<size_t> (i)]) && std::isfinite (y.r[static_cast<size_t> (i)]);
        CHECK (finite);
    };
    poison (std::numeric_limits<float>::quiet_NaN());
    poison (std::numeric_limits<float>::infinity());

    m.reset();
    y.l = y.r = noise;
    ch[0] = y.l.data();
    ch[1] = y.r.data();
    m.process (AudioBlock (ch, 2, 512));
    const Stereo fresh = render ({ noise, noise }, 1.0f);
    CHECK (y.l == fresh.l);
    CHECK (y.r == fresh.r);
    m.prepare ({ kFs, 512, 2 }); // re-prepare
    y.l = y.r = noise;
    ch[0] = y.l.data();
    ch[1] = y.r.data();
    m.process (AudioBlock (ch, 2, 512));
    CHECK (y.l == fresh.l);
}

TEST_CASE ("StudioMonitors (S13): process, setParams and reset allocate nothing; CPU per sample printed")
{
    StudioMonitors m;
    for (double fs : { 48000.0, 192000.0 })
    {
        m.setParams ({ true, 0.5f });
        m.prepare ({ fs, 480, 2 });
        Stereo x { whiteNoise (480, 0.25f, 3u), whiteNoise (480, 0.25f, 4u) };
        float* ch[] = { x.l.data(), x.r.data() };
        ScopedNoDenormals noDenormals;
        double best = 1.0e9;
        {
            AllocationGuard guard;
            for (int b = 0; b < 400; ++b)
            {
                for (int i = 0; i < 480; ++i)
                    ch[0][i] = ch[1][479 - i] = 0.3f * static_cast<float> ((i * 7919) % 97) / 97.0f - 0.15f;
                const auto t0 = std::chrono::steady_clock::now();
                m.process (AudioBlock (ch, 2, 480));
                best = std::min (best, std::chrono::duration<double, std::nano> (std::chrono::steady_clock::now() - t0).count() / 480.0);
                if (b == 200)
                    m.setParams ({ true, 0.7f });
                if (b == 300)
                    m.reset();
            }
            CHECK (guard.allocations() == 0);
        }
        std::printf ("    measured CPU, %.0f kHz stereo: %.0f ns per sample = %.2f %% of a core\n", fs / 1000.0, best, best * fs * 1.0e-7);
    }
}

//==============================================================================
// The parameters and the chain's rules (ProcessingChain::applyParameters).
namespace
{
using namespace flub::param;

/** Every module but Stereo & Space off, Music, the switch as given. */
void monitorsOnly (ParameterStore& s, bool on, float room = 0.5f)
{
    for (int id : { GateOn, EqOn, DynEqOn, BassOn, ClarityOn, SaturationOn, VirtualizerOn, CompressorOn, MaximizerOn })
        s.set (id, 0.0f);
    s.set (Mode, static_cast<float> (ModeValue::Music));
    s.set (SpatialOn, 1.0f);
    s.set (SpatialMonitors, on ? 1.0f : 0.0f);
    s.set (SpatialMonitorsRoom, room);
}

struct ChainRender
{
    Stereo out;
    StudioMonitorsState state = StudioMonitorsState::Off;
    double meanGrDb = 0.0, deepestGrDb = 0.0; // the maximizer's, mean over the blocks and deepest (dB, >= 0)
    float governorScale = 1.0f;
    int latency = 0;
};

/** x through a chain on s: headphones says what the host told it; change (if
    any) runs before the block at sample changeAt. */
ChainRender throughChain (ParameterStore& s, const Stereo& x, bool headphones = true, const std::function<void (ProcessingChain&)>& setUp = {},
                          int changeAt = -1, const std::function<void (ProcessingChain&)>& change = {})
{
    ScopedNoDenormals noDenormals;
    ProcessingChain chain (s);
    chain.prepare ({ kFs, 480, 2 });
    chain.setHeadphonesConfirmed (headphones);
    if (setUp)
        setUp (chain);
    ChainRender r { x };
    float* ch[] = { r.out.l.data(), r.out.r.data() };
    int blocks = 0;
    for (int pos = 0; pos < x.size(); pos += 480)
    {
        if (pos == changeAt)
            change (chain);
        chain.process (AudioBlock (ch, 2, std::min (480, x.size() - pos), pos));
        const double gr = -static_cast<double> (chain.meters().maxGainReductionDb.load());
        if (pos >= x.size() / 4)
        {
            r.meanGrDb += gr;
            r.deepestGrDb = std::max (r.deepestGrDb, gr);
            ++blocks;
        }
    }
    r.meanGrDb /= std::max (1, blocks);
    r.state = static_cast<StudioMonitorsState> (chain.meters().studioMonitorsState.load());
    r.governorScale = chain.meters().governorScale.load();
    r.latency = chain.getLatencySamples();
    return r;
}

/** A mastered programme: `programme` driven into a soft clip, about -9 LUFS, peak -0.3 dBFS. */
Stereo loudMaster (int which)
{
    Stereo x = programme (which);
    for (auto* c : { &x.l, &x.r })
        for (auto& v : *c)
            v = 0.966f * std::tanh (2.6f * v);
    return x;
}

const preset::Preset& factoryPreset (const char* file)
{
    static std::deque<std::pair<std::string, preset::Preset>> loaded; // a deque: the references handed out stay valid
    for (const auto& p : loaded)
        if (p.first == file)
            return p.second;
    preset::Preset p;
    std::string error;
    REQUIRE (preset::load (std::string (FLUB_PRESET_DIR) + "/" + file, p, error));
    loaded.push_back ({ file, p });
    return loaded.back().second;
}
} // namespace

TEST_CASE ("Parameters (S13): spatial.monitors and spatial.monitorsRoom - layout version 9, off and 50 % by default; a preset without them loads with Studio Monitors off, one with them keeps them")
{
    REQUIRE (findByKey ("spatial.monitors") == SpatialMonitors);
    REQUIRE (findByKey ("spatial.monitorsRoom") == SpatialMonitorsRoom);
    const auto& on = layout()[static_cast<size_t> (SpatialMonitors)];
    const auto& room = layout()[static_cast<size_t> (SpatialMonitorsRoom)];
    CHECK (on.sinceVersion == 9);
    CHECK (room.sinceVersion == 9);
    CHECK (on.unit == Unit::Toggle);
    CHECK (on.defaultValue == 0.0f);
    CHECK (room.unit == Unit::Percent);
    CHECK (room.defaultValue == 0.5f);
    CHECK (on.group == "Stereo");
    CHECK (! on.structural);
    CHECK (! room.structural);

    const auto load = [] (const std::string& text) {
        json::Value v;
        std::string error;
        REQUIRE (json::parse (text, v, error));
        preset::Preset pr;
        REQUIRE (preset::fromJson (v, pr, error));
        ParameterStore store;
        store.set (SpatialMonitors, 1.0f); // whatever was loaded before
        store.set (SpatialMonitorsRoom, 1.0f);
        preset::applyPresetToStore (pr, store, Bank::A);
        return std::pair { store.get (SpatialMonitors), store.get (SpatialMonitorsRoom) };
    };
    CHECK (load (R"({ "format": "flubsound-preset", "version": 2, "name": "old", "params": { "spatial.crossfeed": 0.3 } })") == std::pair (0.0f, 0.5f));
    CHECK (load (R"({ "format": "flubsound-preset", "version": 2, "name": "new", "params": { "spatial.monitors": true, "spatial.monitorsRoom": 0.8 } })") == std::pair (1.0f, 0.8f));
    ParameterStore store;
    store.set (SpatialMonitors, 1.0f);
    store.set (SpatialMonitorsRoom, 0.25f);
    const auto saved = preset::toJson (preset::captureFromStore (store, Bank::A), true);
    CHECK (saved["params"]["spatial.monitors"].asBool());
    CHECK_NEAR (saved["params"]["spatial.monitorsRoom"].asNumber(), 0.25, 1.0e-6);
}

TEST_CASE ("Chain (S13): Studio Monitors never plays on an output that is not confirmed as headphones - every sample is the switched-off chain's, and taking the word back stops it")
{
    const Stereo x = programme (0);
    ParameterStore off, on;
    monitorsOnly (off, false);
    monitorsOnly (on, true);
    ProcessingChain fresh (on);
    CHECK (! fresh.getHeadphonesConfirmed()); // locked until a host says otherwise
    const auto reference = throughChain (off, x), locked = throughChain (on, x, false), playing = throughChain (on, x, true);
    CHECK (reference.state == StudioMonitorsState::Off);
    CHECK (locked.state == StudioMonitorsState::NotHeadphones);
    CHECK (playing.state == StudioMonitorsState::Playing);
    CHECK (locked.out.l == reference.out.l);
    CHECK (locked.out.r == reference.out.r);
    CHECK (playing.out.l != reference.out.l);

    // The output changes to one the user has not confirmed (at 4 s).
    const int at = 480 * 400;
    const auto taken = throughChain (on, x, true, {}, at, [] (ProcessingChain& c) { c.setHeadphonesConfirmed (false); });
    CHECK (taken.state == StudioMonitorsState::NotHeadphones);
    CHECK (std::equal (taken.out.l.begin(), taken.out.l.begin() + at, playing.out.l.begin()));
    const int after = at + static_cast<int> (0.05 * kFs);
    CHECK (std::equal (taken.out.l.begin() + after, taken.out.l.end(), reference.out.l.begin() + after));

    // A chain that takes over carries the word.
    ParameterStore s2;
    monitorsOnly (s2, true);
    ProcessingChain a (s2), b (s2);
    a.prepare ({ kFs, 480, 2 });
    b.prepare ({ kFs, 480, 2 });
    a.setHeadphonesConfirmed (true);
    b.adoptGovernorState (a);
    CHECK (b.getHeadphonesConfirmed());
}

TEST_CASE ("Chain (S13): a chain prepared again (another output) starts without the monitors - the first sample on an unconfirmed output is already the switched-off chain's")
{
    const Stereo x = programme (0);
    const int n = 480, blocks = 50;
    ParameterStore off, on;
    monitorsOnly (off, false);
    monitorsOnly (on, true);
    ProcessingChain plain (off), monitors (on);
    const auto play = [&] (ProcessingChain& chain) {
        std::vector<float> out;
        std::vector<float> l (static_cast<size_t> (n)), r (static_cast<size_t> (n));
        for (int b = 0; b < blocks; ++b)
        {
            std::copy_n (x.l.begin() + b * n, n, l.begin());
            std::copy_n (x.r.begin() + b * n, n, r.begin());
            float* ch[] { l.data(), r.data() };
            chain.process ({ ch, 2, n });
            out.insert (out.end(), l.begin(), l.end());
            out.insert (out.end(), r.begin(), r.end());
        }
        return out;
    };
    plain.prepare ({ kFs, n, 2 });
    monitors.setHeadphonesConfirmed (true);
    monitors.prepare ({ kFs, n, 2 });
    CHECK (play (plain) != play (monitors));

    monitors.setHeadphonesConfirmed (false); // the device starts on another output
    plain.prepare ({ kFs, n, 2 });
    monitors.prepare ({ kFs, n, 2 });
    CHECK (play (plain) == play (monitors));
}

TEST_CASE ("Chain (S13): one speaker model at a time - Studio Monitors replaces the crossfeed, gives way to the virtualiser and to a game's own HRTF, and does not run in Gaming; no added latency")
{
    const Stereo x = programme (1);
    ParameterStore plain, both, gaming, gamingOff;
    monitorsOnly (plain, true);
    monitorsOnly (both, true);
    both.set (SpatialCrossfeed, 1.0f);
    const auto a = throughChain (plain, x), b = throughChain (both, x);
    CHECK (a.out.l == b.out.l);
    CHECK (a.out.r == b.out.r);
    monitorsOnly (gaming, true);
    monitorsOnly (gamingOff, false);
    gaming.set (Mode, static_cast<float> (ModeValue::Gaming));
    gamingOff.set (Mode, static_cast<float> (ModeValue::Gaming));
    const auto g = throughChain (gaming, x);
    CHECK (g.state == StudioMonitorsState::NotInGaming);
    CHECK (g.out.l == throughChain (gamingOff, x).out.l);
    ParameterStore off;
    monitorsOnly (off, false);
    CHECK (a.latency == throughChain (off, x).latency);

    // The stereo & space card off: its switch governs the monitors too.
    ParameterStore cardOff;
    monitorsOnly (cardOff, true);
    cardOff.set (SpatialOn, 0.0f);
    const auto c = throughChain (cardOff, x);
    ParameterStore cardAndSwitchOff;
    monitorsOnly (cardAndSwitchOff, false);
    cardAndSwitchOff.set (SpatialOn, 0.0f);
    CHECK (c.state == StudioMonitorsState::Off);
    CHECK (c.out.l == throughChain (cardAndSwitchOff, x).out.l);

    // 7.1 with the virtualiser rendering it, and a game's own HRTF.
    for (const bool ownHrtf : { false, true })
    {
        ParameterStore s;
        monitorsOnly (s, true);
        s.set (VirtualizerOn, 1.0f);
        s.set (VirtOwnHrtf, ownHrtf ? 1.0f : 0.0f);
        ProcessingChain chain (s);
        chain.prepare ({ kFs, 480, 8 });
        chain.setHeadphonesConfirmed (true);
        Planar bed (8, 480 * 4);
        for (size_t k = 0; k < 8; ++k)
            bed.ch[k] = whiteNoise (480 * 4, 0.1f, 50u + static_cast<uint32_t> (k));
        Planar again (8, 480 * 4);
        for (size_t k = 0; k < 8; ++k)
            std::copy (bed.ch[k].begin(), bed.ch[k].end(), again.ch[k].begin());
        for (int pos = 0; pos < again.numSamples(); pos += 480)
            chain.process (again.block (pos, 480));
        CHECK (static_cast<StudioMonitorsState> (chain.meters().studioMonitorsState.load()) == StudioMonitorsState::HeldByVirtualiser);
        CHECK (chain.effectiveValue (SpatialMonitors) == 0.0f);
    }
}

TEST_CASE ("Chain (S13): switching Studio Monitors, taking the headphones back and loading a preset over it are click-free")
{
    // A panned 200 Hz sine at its peak when the setting changes.
    const int n = 480 * 100, change = 480 * 50;
    const double hz = 200.0;
    Vec tone = sine (hz, kFs, n, 0.25f, 0.5 * kPi - kTwoPi * hz * change / kFs), quiet = tone;
    for (auto& v : quiet)
        v *= 0.3f;
    const Stereo x { tone, quiet };
    const auto worst = [&] (const ChainRender& jump, std::initializer_list<const ChainRender*> steady) {
        double bound = 0.0;
        for (const auto* s : steady)
            for (const auto* c : { &s->out.l, &s->out.r })
                bound = std::max (bound, maxCurvature (*c, n / 2, n / 3));
        return std::max (maxCurvature (jump.out.l, change - 200, n / 3), maxCurvature (jump.out.r, change - 200, n / 3)) / bound;
    };
    ParameterStore offS, onS;
    monitorsOnly (offS, false);
    monitorsOnly (onS, true);
    const auto off = throughChain (offS, x), on = throughChain (onS, x);
    const auto flip = [&] (bool first, const std::function<void (ParameterStore&, ProcessingChain&)>& f, float crossfeed = 0.0f) {
        ParameterStore s;
        monitorsOnly (s, first);
        s.set (SpatialCrossfeed, crossfeed);
        return worst (throughChain (s, x, true, {}, change, [&] (ProcessingChain& c) { f (s, c); }), { &off, &on });
    };
    const double switchedOn = flip (false, [] (ParameterStore& s, ProcessingChain&) { s.set (SpatialMonitors, 1.0f); });
    const double switchedOff = flip (true, [] (ParameterStore& s, ProcessingChain&) { s.set (SpatialMonitors, 0.0f); });
    const double takenBack = flip (true, [] (ParameterStore&, ProcessingChain& c) { c.setHeadphonesConfirmed (false); });
    const double fromCrossfeed = flip (false, [] (ParameterStore& s, ProcessingChain&) { s.set (SpatialMonitors, 1.0f); }, 0.5f);

    // A factory preset loaded over it: the change is the preset's own; no
    // more than the same load without the monitors makes.
    const auto& preset = factoryPreset ("music-synthwave.json");
    const auto load = [&] (bool monitors) {
        ParameterStore s, after;
        preset::applyPresetToStore (factoryPreset ("music-flubsound-signature.json"), s, Bank::A);
        s.set (SpatialMonitors, monitors ? 1.0f : 0.0f);
        ParameterStore before;
        preset::applyPresetToStore (factoryPreset ("music-flubsound-signature.json"), before, Bank::A);
        before.set (SpatialMonitors, monitors ? 1.0f : 0.0f);
        preset::applyPresetToStore (preset, after, Bank::A);
        const auto a = throughChain (before, x), b = throughChain (after, x);
        return worst (throughChain (s, x, true, {}, change, [&] (ProcessingChain&) { preset::applyPresetToStore (preset, s, Bank::A); }), { &a, &b });
    };
    const double presetPlain = load (false), presetOver = load (true);
    std::printf ("    measured largest curvature against the steady renders': on %.2f x, off %.2f x, headphones taken back %.2f x, from crossfeed %.2f x; "
                 "Signature -> Synthwave %.2f x (without the monitors %.2f x)\n",
                 switchedOn, switchedOff, takenBack, fromCrossfeed, presetOver, presetPlain);
    for (double v : { switchedOn, switchedOff, takenBack, fromCrossfeed })
        CHECK_LE (v, 2.0);
    CHECK_LE (presetOver, std::max (2.0, 1.25 * presetPlain));
}

namespace
{
// One case per preset and programme (each case stays under 2 s).
void checkLimiterWork (const char* file, int p)
{
    const Stereo x = loudMaster (p);
    ParameterStore off, on;
    for (auto* s : { &off, &on })
        preset::applyPresetToStore (factoryPreset (file), *s, Bank::A);
    on.set (SpatialMonitors, 1.0f);
    const auto a = throughChain (off, x), b = throughChain (on, x);
    CHECK (b.state == StudioMonitorsState::Playing);
    std::printf ("    measured %-32s %-16s (%.1f LUFS): limiter mean %.2f -> %.2f dB, deepest %.2f -> %.2f dB, loudness %+.2f LU\n", file, kProgrammes[p],
                 loudness (x), a.meanGrDb, b.meanGrDb, a.deepestGrDb, b.deepestGrDb, loudness (b.out) - loudness (a.out));
    CHECK_LE (b.meanGrDb - a.meanGrDb, 0.5);
}

void checkGovernorScale (float boost)
{
    const Stereo x = programme (0);
    const auto scale = [&] (bool monitors) {
        ParameterStore s;
        preset::applyPresetToStore (factoryPreset ("music-flubsound-signature.json"), s, Bank::A);
        s.set (BoostIntensity, boost);
        s.set (SpatialMonitors, monitors ? 1.0f : 0.0f);
        s.set (SpatialMonitorsRoom, 1.0f);
        const auto r = throughChain (s, x, true, [] (ProcessingChain& c) { c.setProtectionStrength (ProtectionStrength::Normal); });
        return static_cast<double> (r.governorScale);
    };
    const double off = scale (false), on = scale (true);
    std::printf ("    measured governor scale at Boost %3.0f %%: %.3f without, %.3f with Studio Monitors (Room 100 %%)\n", 100.0 * static_cast<double> (boost), off, on);
    CHECK_NEAR (on, off, 0.08);
}
} // namespace

TEST_CASE ("Chain (S13): on loud masters the limiter works at most 0.5 dB more with Studio Monitors on - Signature, band") { checkLimiterWork ("music-flubsound-signature.json", 0); }
TEST_CASE ("Chain (S13): on loud masters the limiter works at most 0.5 dB more with Studio Monitors on - Signature, synthwave") { checkLimiterWork ("music-flubsound-signature.json", 1); }
TEST_CASE ("Chain (S13): on loud masters the limiter works at most 0.5 dB more with Studio Monitors on - Signature, voice and guitar") { checkLimiterWork ("music-flubsound-signature.json", 2); }
TEST_CASE ("Chain (S13): on loud masters the limiter works at most 0.5 dB more with Studio Monitors on - Club Loud, band") { checkLimiterWork ("music-club-loud.json", 0); }
TEST_CASE ("Chain (S13): on loud masters the limiter works at most 0.5 dB more with Studio Monitors on - Club Loud, synthwave") { checkLimiterWork ("music-club-loud.json", 1); }
TEST_CASE ("Chain (S13): on loud masters the limiter works at most 0.5 dB more with Studio Monitors on - Club Loud, voice and guitar") { checkLimiterWork ("music-club-loud.json", 2); }

TEST_CASE ("Chain (S13): the governor does not read the room as distortion or brightness (protection Normal, Room 100 %) - Boost 50 %") { checkGovernorScale (0.5f); }
TEST_CASE ("Chain (S13): the governor does not read the room as distortion or brightness (protection Normal, Room 100 %) - Boost 100 %") { checkGovernorScale (1.0f); }

TEST_CASE ("Chain (S13): the automatic preamp's model counts what Studio Monitors does to a centred source")
{
    ParameterStore s;
    monitorsOnly (s, true, 0.0f);
    std::vector<float> e (static_cast<size_t> (kNumParams));
    for (int i = 0; i < kNumParams; ++i)
        e[static_cast<size_t> (i)] = s.get (i);
    ProcessingChain::StaticBoostModel m;
    ProcessingChain::buildStaticBoostModel (e.data(), kFs, false, m);
    double worst = 0.0;
    for (double hz : { 40.0, 100.0, 250.0, 500.0, 1000.0, 1410.0, 2000.0, 3150.0, 5000.0, 8000.0 })
    {
        const Vec tone = sine (hz, kFs, 48000, 0.1f);
        const Stereo y = throughChain (s, { tone, tone }).out;
        const double measured = toDb (toneAmplitude (y.l.data() + 24000, 24000, hz, kFs) / 0.1);
        worst = std::max (worst, std::abs (measured - m.responseDb (hz)));
        CHECK_NEAR (StudioMonitors::centreGainDb (hz, 0.0f, kFs), m.responseDb (hz), 0.01);
    }
    std::printf ("    measured model against the chain, centred tones 40 Hz - 8 kHz, Room 0: at most %.2f dB apart\n", worst);
    CHECK_LE (worst, 0.6);
}
