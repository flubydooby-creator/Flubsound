// Delta listen (docs/13 S08): ProcessingChain::setDeltaListen /
// setModuleDeltaListen play only what the chain (or one module) adds - the
// processed output minus the time-aligned original - for the app's
// hold-to-listen "Δ". Targets from the roadmap: all processing off -> the
// delta at or below -140 dBFS; a +6 dB EQ bell gives exactly the bell's
// difference within 0.1 dB; block-size invariance (64 .. 4096); click-free
// press and release, the normal output back bit for bit after the release;
// the meters keep reading the normal output; no allocation.
#include "TestFramework.h"
#include "TestSignals.h"

#include "flub/analysis/Discontinuity.h"
#include "flub/common/Denormals.h"
#include "flub/common/Math.h"
#include "flub/engine/ProcessingChain.h"

#include <complex>
#include <functional>
#include <iomanip>
#include <iostream>
#include <limits>
#include <vector>

using namespace flub;
using namespace flub::param;
using namespace flubtest;

namespace
{
constexpr double kFs = 48000.0;

void allModulesOff (ParameterStore& s)
{
    for (int id : { GateOn, EqOn, DynEqOn, BassOn, ClarityOn, SaturationOn, SpatialOn, VirtualizerOn, CompressorOn, MaximizerOn })
        s.set (id, 0.0f);
}

/** Sines at `freqs` (Hz), `amplitude` each, on every channel (the right a
    little quieter, so the two channels differ). */
Planar tones (int numChannels, int numSamples, std::initializer_list<double> freqs, float amplitude)
{
    Planar p (numChannels, numSamples);
    for (int c = 0; c < numChannels; ++c)
        for (int i = 0; i < numSamples; ++i)
        {
            double v = 0.0;
            int k = 0;
            for (double f : freqs)
                v += std::sin (kTwoPi * f * i / kFs + 0.7 * k++ + 0.3 * c);
            p.ch[static_cast<size_t> (c)][static_cast<size_t> (i)] = static_cast<float> ((c == 1 ? 0.8 : 1.0) * amplitude * v);
        }
    return p;
}

/** Music-like stereo programme: a pulsing bass, a chord and noise hats. */
Planar programme (int numChannels, int numSamples, float level = 0.3f)
{
    Planar p (numChannels, numSamples);
    FastRandom rng (11);
    for (int i = 0; i < numSamples; ++i)
    {
        const double t = i / kFs;
        const double beat = std::fmod (t, 0.5);
        const double kick = std::exp (-beat * 18.0) * std::sin (kTwoPi * (50.0 + 80.0 * std::exp (-beat * 30.0)) * beat);
        const double hat = (std::fmod (t + 0.25, 0.5) < 0.03 ? 0.3 : 0.0) * rng.nextBipolar();
        const double chord = 0.2 * std::sin (kTwoPi * 220.0 * t) + 0.15 * std::sin (kTwoPi * 277.2 * t + 0.4) + 0.12 * std::sin (kTwoPi * 329.6 * t + 1.1);
        for (int c = 0; c < numChannels; ++c)
            p.ch[static_cast<size_t> (c)][static_cast<size_t> (i)]
                = level * static_cast<float> (kick + (c % 2 == 0 ? 1.0 : 0.8) * hat + (c % 2 == 0 ? 1.0 : 0.7) * chord);
    }
    return p;
}

/** Runs the chain over the buffer in blocks; `before (pos)` runs ahead of
    the block that starts at pos, `after (pos, length)` after it. */
void render (ProcessingChain& chain, Planar& buf, int blockSize, const std::function<void (int)>& before = {},
             const std::function<void (int, int)>& after = {})
{
    ScopedNoDenormals noDenormals;
    const int n = buf.numSamples();
    for (int pos = 0; pos < n; pos += blockSize)
    {
        const int length = std::min (blockSize, n - pos);
        if (before)
            before (pos);
        chain.process (buf.block (pos, length));
        if (after)
            after (pos, length);
    }
}

std::complex<double> phasor (const float* x, int n, double freq)
{
    std::complex<double> acc;
    for (int i = 0; i < n; ++i)
        acc += static_cast<double> (x[i]) * std::polar (1.0, -kTwoPi * freq * i / kFs);
    return 2.0 * acc / static_cast<double> (n);
}

/** The +gainDb bell at f0 with quality q, as the textbook analogue prototype
    under the bilinear transform prewarped at f0 (an independent model of
    the EQ's band: H(s) = (s^2 + s A / Q + 1) / (s^2 + s / (A Q) + 1),
    A = 10^(gain / 40), s = j tan (pi f / fs) / tan (pi f0 / fs)). */
std::complex<double> bell (double f, double f0, double gainDb, double q)
{
    const double a = std::pow (10.0, gainDb / 40.0);
    const std::complex<double> s (0.0, std::tan (kPi * f / kFs) / std::tan (kPi * f0 / kFs));
    return (s * s + s * (a / q) + 1.0) / (s * s + s / (a * q) + 1.0);
}

double maxAbs (const Planar& p, int from, int to)
{
    double m = 0.0;
    for (const auto& c : p.ch)
        for (int i = from; i < to; ++i)
            m = std::max (m, static_cast<double> (std::abs (c[static_cast<size_t> (i)])));
    return m;
}

double maxDiff (const Planar& a, const Planar& b, int from, int to)
{
    double m = 0.0;
    for (size_t c = 0; c < 2; ++c)
        for (int i = from; i < to; ++i)
            m = std::max (m, static_cast<double> (std::abs (a.ch[c][static_cast<size_t> (i)] - b.ch[c][static_cast<size_t> (i)])));
    return m;
}

/** The delta with every module off, at a latency profile and input layout. */
void checkNull (LatencyProfileValue profile, int channels)
{
    ParameterStore store;
    allModulesOff (store);
    store.set (LatencyProfile, static_cast<float> (static_cast<int> (profile)));
    ProcessingChain chain (store);
    chain.prepare ({ kFs, 512, channels });
    const uint32_t version = store.version();
    chain.setDeltaListen (true);
    CHECK (store.version() == version); // momentary: not a parameter
    const int n = 48000;
    Planar buf = programme (channels, n);
    render (chain, buf, 512);
    // After the alignment delay (<= the chain latency) and the 30 ms fade.
    const int from = chain.getLatencySamples() + 2 * static_cast<int> (ProcessingChain::kDeltaFadeMs * 0.001 * kFs);
    const double peak = maxAbs (buf, from, n);
    std::cout << "    delta, every module off (profile " << static_cast<int> (profile) << ", " << channels << " ch, latency "
              << chain.getLatencySamples() << "): peak " << toDb (peak) << " dBFS, readout RMS " << chain.getDeltaRmsDb() << " / peak "
              << chain.getDeltaPeakDb() << " dBFS\n";
    CHECK (chain.getDeltaListenMix() == 1.0f);
    CHECK_LE (peak, dbToGain (-140.0f));
    CHECK_LE (chain.getDeltaRmsDb(), -140.0f);
    CHECK_LE (chain.getDeltaPeakDb(), -140.0f);
}

/** The settings of the roadmap's listening check: Music, Boost, Punch and
    Warmth at 100 % (boost < 1 for the same check at a lower Boost). */
void owner (ParameterStore& store, float boost = 1.0f)
{
    store.set (Mode, static_cast<float> (static_cast<int> (ModeValue::Music)));
    store.set (BoostIntensity, boost);
    store.set (Macro1, 1.0f);
    store.set (Macro5, 1.0f);
}

/** A synthwave-like bar at 110 BPM, stereo: four-on-the-floor kick, a
    gated-noise snare on 2 and 4, an eighth-note saw bass and a detuned
    saw-pad chord (A minor), mastered to about -1 dBFS peaks. */
Planar synthwave (int numSamples)
{
    Planar p (2, numSamples);
    FastRandom rng (7);
    const double beat = 60.0 / 110.0;
    const auto saw = [] (double phase) { return 2.0 * (phase - std::floor (phase)) - 1.0; };
    for (int i = 0; i < numSamples; ++i)
    {
        const double t = i / kFs;
        const double inBeat = std::fmod (t, beat);
        const int beatIndex = static_cast<int> (t / beat);
        const double kick = std::exp (-inBeat * 14.0) * std::sin (kTwoPi * (45.0 + 90.0 * std::exp (-inBeat * 35.0)) * inBeat);
        const double snare = (beatIndex % 2 == 1) ? std::exp (-inBeat * 22.0) * rng.nextBipolar() : 0.0;
        const double eighth = std::fmod (t, beat * 0.5);
        const double bass = saw (55.0 * t) * std::exp (-eighth * 6.0);
        double padL = 0.0, padR = 0.0;
        for (double f : { 220.0, 261.63, 329.63 })
        {
            padL += saw (f * 0.997 * t) + saw (f * 1.004 * t + 0.31);
            padR += saw (f * 1.003 * t + 0.57) + saw (f * 0.995 * t + 0.13);
        }
        const double common = 0.42 * kick + 0.16 * snare + 0.13 * bass;
        p.ch[0][static_cast<size_t> (i)] = static_cast<float> (common + 0.035 * padL);
        p.ch[1][static_cast<size_t> (i)] = static_cast<float> (common + 0.035 * padR);
    }
    return p;
}

/** The roadmap's listening check measured: the delta's readout (RMS and
    peak, dBFS) of the chain and of each module after 1.5 s of the
    synthwave bar, at Music, Punch and Warmth 100 and the given Boost. */
void ownerCheck (float boost)
{
    const int n = static_cast<int> (1.5 * kFs);
    const Planar source = synthwave (n);
    Planar out { 2, 0 };
    int latency = 0;
    auto readout = [&] (int moduleEnable, float& rmsDb, float& peakDb)
    {
        ParameterStore store;
        owner (store, boost);
        ProcessingChain chain (store);
        chain.prepare ({ kFs, 512, 2 });
        if (moduleEnable >= 0)
            chain.setModuleDeltaListen (moduleEnable, true);
        else
            chain.setDeltaListen (true);
        out = source;
        render (chain, out, 512);
        latency = chain.getLatencySamples();
        rmsDb = chain.getDeltaRmsDb();
        peakDb = chain.getDeltaPeakDb();
        return chain.effectiveValue (moduleEnable >= 0 ? moduleEnable : EqOn) >= 0.5f;
    };
    float chainRms = 0.0f, chainPeak = 0.0f;
    readout (-1, chainRms, chainPeak);
    // How much of the delta is a plain level change: the delta y against the
    // aligned original x over the last second, y = a x + r with the least
    // squares a; a x is the share a level-matched delta (not built) would
    // take away, r what it would leave.
    double xx = 0.0, xy = 0.0, yy = 0.0;
    const int from = n - static_cast<int> (kFs);
    for (size_t c = 0; c < 2; ++c)
        for (int i = from; i < n; ++i)
        {
            const double x = source.ch[c][static_cast<size_t> (i - latency)], y = out.ch[c][static_cast<size_t> (i)];
            xx += x * x;
            xy += x * y;
            yy += y * y;
        }
    const double a = xy / xx, levelShare = a * xy / yy;
    const double samples = 2.0 * (n - from);
    std::cout << std::fixed << std::setprecision (1) << "    synthwave bar (" << 10.0 * std::log10 (xx / samples) << " dBFS rms), Boost "
              << 100.0f * boost << " %, Punch and Warmth 100 %: the chain's delta " << chainRms << " rms / " << chainPeak
              << " pk dBFS (both channels over the last second " << 10.0 * std::log10 (yy / samples) << " dBFS rms; a plain gain of "
              << toDb (std::abs (1.0 + a)) << " dB explains " << 100.0 * levelShare << " % of its power)\n";
    CHECK_GE (chainRms, -40.0f); // what Boost and the macros add is far from silent
    CHECK_LE (chainPeak, 0.0f);
    // Boost and the macros drive the first five (bass boost, presence / air /
    // attack, Warmth's Tube and Boost's drive, width, maximizer drive); the
    // dynamic EQ only where a band acts.
    struct Module
    {
        int id;
        const char* name;
        bool driven;
    };
    for (const Module& m : { Module { BassOn, "Bass Engine", true }, Module { ClarityOn, "Clarity", true }, Module { SaturationOn, "Saturation", true },
                             Module { SpatialOn, "Stereo & Space", true }, Module { MaximizerOn, "Loudness Maximizer", true },
                             Module { DynEqOn, "Dynamic EQ", false } })
    {
        float rms = 0.0f, peak = 0.0f;
        const bool active = readout (m.id, rms, peak);
        std::cout << "      " << m.name << (active ? "" : " (off)") << ": " << rms << " rms / " << peak << " pk dBFS\n";
        CHECK (std::isfinite (rms));
        CHECK_LE (peak, 0.0f);
        if (m.driven)
        {
            CHECK (active);
            CHECK_GE (peak, -100.0f); // an engaged module adds something
        }
    }
    std::cout << std::defaultfloat;
}
} // namespace

TEST_CASE ("Delta listen (docs/13 S08): every module off, the delta stays at or below -140 dBFS - Balanced")
{
    checkNull (LatencyProfileValue::Balanced, 2);
}

TEST_CASE ("Delta listen (docs/13 S08): every module off, the delta stays at or below -140 dBFS - Quality")
{
    checkNull (LatencyProfileValue::Quality, 2);
}

TEST_CASE ("Delta listen (docs/13 S08): every module off, the delta stays at or below -140 dBFS - Low Latency")
{
    checkNull (LatencyProfileValue::LowLatency, 2);
}

TEST_CASE ("Delta listen (docs/13 S08): every module off, the delta stays at or below -140 dBFS - 7.1 strip (the fold is on both sides)")
{
    checkNull (LatencyProfileValue::Balanced, 8);
}

TEST_CASE ("Delta listen (docs/13 S08): a +6 dB EQ bell gives exactly the bell's difference, within 0.1 dB")
{
    // The output with the delta held is the processed minus the original:
    // per tone (H (f) - 1) X (f), H the bell. Measured on tones a whole
    // number of periods long in the last 0.5 s (the EQ settled), against an
    // independent model of the bell; the readout's RMS against the model's
    // (after 2 s: its 300 ms follower starts from silence with the delta and
    // reads 0.17 dB low after 1 s, 0.006 dB after 2 s).
    const double f0 = 1000.0, gainDb = 6.0, q = 1.0;
    ParameterStore store;
    allModulesOff (store);
    store.set (EqOn, 1.0f);
    store.set (eq (5, EqFieldFreq), static_cast<float> (f0));
    store.set (eq (5, EqFieldGain), static_cast<float> (gainDb));
    store.set (eq (5, EqFieldQ), static_cast<float> (q));
    ProcessingChain chain (store);
    chain.prepare ({ kFs, 512, 2 });
    chain.setDeltaListen (true);
    const int n = 96000, from = 72000;
    const auto freqs = { 250.0, 500.0, 1000.0, 2000.0, 4000.0 };
    const float amplitude = 0.05f;
    const Planar in = tones (2, n, freqs, amplitude);
    Planar buf = in;
    render (chain, buf, 512);
    const int lat = chain.getLatencySamples();
    double expectedPower = 0.0; // the left channel's mean square
    for (double f : freqs)
    {
        const auto x = phasor (in.ch[0].data() + from - lat, n - from, f);
        const auto y = phasor (buf.ch[0].data() + from, n - from, f);
        const auto expected = bell (f, f0, gainDb, q) - 1.0;
        const double gotDb = toDb (std::abs (y / x)), wantDb = toDb (std::abs (expected));
        const double phaseErr = std::abs (std::arg ((y / x) / expected)) * 180.0 / kPi;
        std::cout << "    +6 dB bell at 1 kHz, delta at " << f << " Hz: " << std::fixed << std::setprecision (3) << gotDb << " dB re the tone (model "
                  << wantDb << "), phase off by " << phaseErr << " deg\n"
                  << std::defaultfloat;
        CHECK_NEAR (gotDb, wantDb, 0.1);
        CHECK_LE (phaseErr, 1.0);
        expectedPower += 0.5 * std::norm (expected) * amplitude * amplitude;
    }
    // The readout: the louder channel (the left) over 300 ms.
    std::cout << "    readout RMS " << chain.getDeltaRmsDb() << " dBFS (model " << 10.0 * std::log10 (expectedPower) << ")\n";
    CHECK_NEAR (chain.getDeltaRmsDb(), 10.0 * std::log10 (expectedPower), 0.1);

    // The peak readout on one tone at the bell's centre: (A^2 - 1) x its amplitude.
    ParameterStore store1;
    allModulesOff (store1);
    store1.set (EqOn, 1.0f);
    store1.set (eq (5, EqFieldGain), static_cast<float> (gainDb));
    ProcessingChain chain1 (store1);
    chain1.prepare ({ kFs, 512, 2 });
    chain1.setDeltaListen (true);
    Planar one = tones (2, n, { f0 }, 0.25f);
    render (chain1, one, 512);
    const double wantPeakDb = toDb (0.25 * std::abs (bell (f0, f0, gainDb, q) - 1.0));
    std::cout << "    one 1 kHz tone at -12 dBFS: peak readout " << chain1.getDeltaPeakDb() << " dBFS (model " << wantPeakDb << "), RMS "
              << chain1.getDeltaRmsDb() << " (model " << wantPeakDb - 3.0103 << ")\n";
    CHECK_NEAR (chain1.getDeltaPeakDb(), wantPeakDb, 0.1);
    CHECK_NEAR (chain1.getDeltaRmsDb(), wantPeakDb - 3.0103, 0.1);
}

TEST_CASE ("Delta listen (docs/13 S08): the EQ's own delta is the bell's difference with a limiter after it; the chain's delta is not")
{
    // A +6 dB bell and the maximizer driven 12 dB into its limiter: the
    // chain's delta holds the limiting too, the EQ's own delta only the bell.
    const double f0 = 1000.0, gainDb = 6.0;
    auto measure = [&] (bool moduleDelta)
    {
        ParameterStore store;
        allModulesOff (store);
        store.set (EqOn, 1.0f);
        store.set (eq (5, EqFieldGain), static_cast<float> (gainDb));
        store.set (MaximizerOn, 1.0f);
        store.set (MaxDriveDb, 12.0f);
        ProcessingChain chain (store);
        chain.prepare ({ kFs, 512, 2 });
        if (moduleDelta)
            CHECK (chain.setModuleDeltaListen (EqOn, true));
        else
            chain.setDeltaListen (true);
        const int n = 48000, from = 24000;
        const Planar in = tones (2, n, { 500.0, 1000.0, 2000.0 }, 0.2f);
        Planar buf = in;
        render (chain, buf, 512);
        const int lat = chain.getLatencySamples();
        double worst = 0.0;
        for (double f : { 500.0, 1000.0, 2000.0 })
        {
            const auto x = phasor (in.ch[0].data() + from - lat, n - from, f);
            const auto y = phasor (buf.ch[0].data() + from, n - from, f);
            worst = std::max (worst, std::abs (toDb (std::abs (y / x)) - toDb (std::abs (bell (f, f0, gainDb, 1.0) - 1.0))));
        }
        return worst;
    };
    const double chainErr = measure (false), moduleErr = measure (true);
    std::cout << "    bell + limiter: chain delta off the bell's difference by up to " << chainErr << " dB, the EQ's own delta by " << moduleErr << " dB\n";
    CHECK_GE (chainErr, 1.0);
    CHECK_LE (moduleErr, 0.1);
}

TEST_CASE ("Delta listen (docs/13 S08): a module's delta is in time with the chain's (the EQ first, a transparent maximizer after it; the maximizer alone)")
{
    // Same delta two ways: the EQ's own delta, delayed by the latency after
    // it, against the chain's processed minus original. And the maximizer's
    // own delta (its audition of the limiting) against the chain's when it is
    // the only module.
    auto renderDelta = [] (bool eqOn, float driveDb, float level, int moduleEnable)
    {
        ParameterStore store;
        allModulesOff (store);
        store.set (EqOn, eqOn ? 1.0f : 0.0f);
        store.set (eq (5, EqFieldGain), 6.0f);
        store.set (MaximizerOn, 1.0f);
        store.set (MaxDriveDb, driveDb);
        ProcessingChain chain (store);
        chain.prepare ({ kFs, 256, 2 });
        if (moduleEnable >= 0)
            chain.setModuleDeltaListen (moduleEnable, true);
        else
            chain.setDeltaListen (true);
        Planar buf = programme (2, 24000, level);
        render (chain, buf, 256);
        return buf;
    };
    const int from = 4800;
    const double eqErr = maxDiff (renderDelta (true, 0.0f, 0.03f, EqOn), renderDelta (true, 0.0f, 0.03f, -1), from, 24000);
    const double maxErr = maxDiff (renderDelta (false, 12.0f, 0.5f, MaximizerOn), renderDelta (false, 12.0f, 0.5f, -1), from, 24000);
    std::cout << "    module vs chain delta: EQ " << toDb (eqErr) << " dBFS, maximizer " << toDb (maxErr) << " dBFS (largest difference)\n";
    CHECK_LE (eqErr, 1.0e-6);
    CHECK_LE (maxErr, 1.0e-6);
}

TEST_CASE ("Delta listen (docs/13 S08): press and release are click-free; the normal output is untouched before and bit for bit after")
{
    // The roadmap's listening check (Boost, Punch and Warmth 100 %) on a
    // tonal programme: the delta held from 0.25 s to 0.75 s. It is mixed in
    // after everything the chain measures, so nothing it does feeds back.
    const int n = 72000, press = 12288, release = 36864;
    auto run = [&] (bool hold)
    {
        ParameterStore store;
        owner (store);
        ProcessingChain chain (store);
        chain.prepare ({ kFs, 512, 2 });
        Planar buf = tones (2, n, { 110.0, 220.0, 330.0, 440.0, 1760.0 }, 0.08f);
        render (chain, buf, 512, [&] (int pos) {
            if (hold && pos == press)
                chain.setDeltaListen (true);
            if (hold && pos == release)
                chain.setDeltaListen (false);
        });
        CHECK (chain.getDeltaListenMix() == 0.0f);
        CHECK (chain.getDeltaRmsDb() == kMinusInfDb); // not running after the release
        return buf;
    };
    const Planar normal = run (false), held = run (true);
    const int fade = static_cast<int> (ProcessingChain::kDeltaFadeMs * 0.001 * kFs);
    CHECK (maxDiff (normal, held, 0, press) == 0.0);
    CHECK (maxDiff (normal, held, release + fade + 1, n) == 0.0);
    CHECK_GE (maxDiff (normal, held, press + fade + 512, release), 0.01); // the delta was heard

    // Clicks and dropouts per position: the held run has the normal run's
    // (the programme's own, the same frames) and none of its own.
    auto events = [] (const Planar& p)
    {
        DiscontinuityDetector detector;
        detector.prepare (kFs, 2);
        const float* ch[] = { p.ch[0].data(), p.ch[1].data() };
        detector.process (ch, p.numSamples());
        detector.finish();
        std::vector<int64_t> frames;
        for (const auto& e : detector.events())
            if (e.type == DiscontinuityType::Click || e.type == DiscontinuityType::Dropout)
                frames.push_back (e.frame);
        return frames;
    };
    const auto normalEvents = events (normal), heldEvents = events (held);
    std::cout << "    clicks / dropouts: normal " << normalEvents.size() << ", with the delta pressed and released " << heldEvents.size() << " (frames";
    for (auto f : heldEvents)
        std::cout << " " << f;
    std::cout << "; press " << press << ", release " << release << ")\n";
    CHECK (heldEvents == normalEvents);
}

TEST_CASE ("Delta listen (docs/13 S08): the meters and the analyser keep reading the normal output while the delta plays")
{
    auto run = [] (bool hold, std::vector<float>& post)
    {
        ParameterStore store;
        owner (store);
        ProcessingChain chain (store);
        chain.prepare ({ kFs, 512, 2 });
        chain.setDeltaListen (hold);
        Planar buf = programme (2, 153600); // 3.2 s: the short-term loudness reads
        std::vector<float> scratch (512);
        render (chain, buf, 512, {}, [&] (int, int) {
            for (size_t got; (got = chain.taps().post.pop (scratch.data(), scratch.size())) > 0;)
                post.insert (post.end(), scratch.begin(), scratch.begin() + static_cast<std::ptrdiff_t> (got));
        });
        auto& m = chain.meters();
        return std::vector<float> { m.outPeakDb[0].load(), m.outRmsDb[0].load(), m.outRmsDb[1].load(), m.momentaryLufs.load(),
                                    m.shortTermLufs.load(), m.integratedLufs.load(), m.outTruePeakMaxDb.load(), chain.getDeltaRmsDb() };
    };
    std::vector<float> postNormal, postHeld;
    const auto normal = run (false, postNormal), held = run (true, postHeld);
    for (size_t i = 0; i + 1 < normal.size(); ++i)
        CHECK (normal[i] == held[i]);
    CHECK (postNormal.size() == postHeld.size());
    CHECK (postNormal == postHeld);
    CHECK (normal.back() == kMinusInfDb);
    std::cout << "    with the delta held: output short-term " << held[4] << " LUFS (as without it), delta RMS " << held.back() << " dBFS\n";
    CHECK_GE (held.back(), -60.0f); // the delta itself is far from silent
}

TEST_CASE ("Delta listen (docs/13 S08): block-size invariance (64 .. 4096)")
{
    // Pressed and released on sample positions every block size meets; the
    // delta and its readout do not depend on the host block.
    const int n = 61440, press = 8192, release = 40960;
    struct Result
    {
        Planar out { 2, 0 };
        float rmsDb = 0.0f, peakDb = 0.0f;
    };
    auto run = [&] (int blockSize)
    {
        ParameterStore store;
        owner (store);
        ProcessingChain chain (store);
        chain.prepare ({ kFs, 4096, 2 });
        Result r;
        r.out = programme (2, n);
        render (chain, r.out, blockSize, [&] (int pos) {
            if (pos == press)
                chain.setDeltaListen (true);
            if (pos == release)
            {
                r.rmsDb = chain.getDeltaRmsDb();
                r.peakDb = chain.getDeltaPeakDb();
                chain.setDeltaListen (false);
            }
        });
        return r;
    };
    const Result reference = run (512);
    CHECK_GE (reference.rmsDb, -60.0f);
    for (int bs : { 64, 128, 256, 1024, 2048, 4096 })
    {
        const Result r = run (bs);
        const double diff = maxDiff (reference.out, r.out, 0, n);
        std::cout << "    block " << bs << ": largest difference from 512 " << toDb (diff) << " dBFS, readout " << r.rmsDb << " / " << r.peakDb
                  << " dBFS (512: " << reference.rmsDb << " / " << reference.peakDb << ")\n";
        CHECK (diff == 0.0);
        CHECK (r.rmsDb == reference.rmsDb);
        CHECK (r.peakDb == reference.peakDb);
    }
}

TEST_CASE ("Delta listen (docs/13 S08): switching sources fades the old one out first; process() never allocates")
{
    ParameterStore store;
    owner (store);
    store.set (LatencyProfile, static_cast<float> (static_cast<int> (LatencyProfileValue::Quality))); // the gate is in the chain
    ProcessingChain chain (store);
    chain.prepare ({ kFs, 512, 2 });
    CHECK (! chain.setModuleDeltaListen (VirtualizerOn, true)); // no slot: ignored
    CHECK (! ProcessingChain::supportsModuleDelta (VirtualizerOn));
    CHECK (chain.getDeltaListenRequest() == ProcessingChain::kDeltaOff);
    Planar buf = programme (2, 512);
    const Planar source = buf;
    int blocks = 0;
    auto block = [&]
    {
        buf = source;
        chain.process (buf.block());
        ++blocks;
    };
    for (int i = 0; i < 10; ++i)
        block(); // warm up outside the guard (first-block work)
    AllocationGuard guard;
    chain.setDeltaListen (true);
    for (int i = 0; i < 10; ++i)
        block();
    CHECK (chain.getDeltaListenMix() == 1.0f);
    CHECK (chain.setModuleDeltaListen (EqOn, true)); // to the EQ's own: the chain's fades out first
    block();
    CHECK (chain.getDeltaListenMix() < 1.0f);
    CHECK (chain.getDeltaListenRequest() == ProcessingChain::kDeltaModule + 2);
    for (int id : { GateOn, EqOn, DynEqOn, BassOn, ClarityOn, SaturationOn, SpatialOn, CompressorOn, MaximizerOn })
    {
        CHECK (chain.setModuleDeltaListen (id, true));
        for (int i = 0; i < 12; ++i)
            block();
        CHECK (chain.getDeltaListenMix() == 1.0f);
        CHECK (chain.setModuleDeltaListen (EqOn, false)); // not the source in effect (unless it is): ignored
    }
    chain.setModuleDeltaListen (MaximizerOn, false);
    for (int i = 0; i < 10; ++i)
        block();
    CHECK (chain.getDeltaListenMix() == 0.0f);
    CHECK (chain.getDeltaRmsDb() == kMinusInfDb);
    CHECK (guard.allocations() == 0);
    CHECK (blocks > 100);
}

TEST_CASE ("Delta listen (docs/13 S08): the roadmap's listening check, readouts of the chain and the modules - Boost 100")
{
    ownerCheck (1.0f);
}

TEST_CASE ("Delta listen (docs/13 S08): the roadmap's listening check, readouts of the chain and the modules - Boost 50")
{
    ownerCheck (0.5f); // Punch's attack eases off above Boost 60 % (docs/11 E04): it is heard here
}

TEST_CASE ("Delta listen (docs/13 S08): the request survives prepare(); a NaN block restarts the delta, which nulls again")
{
    ParameterStore store;
    allModulesOff (store);
    ProcessingChain chain (store);
    chain.prepare ({ kFs, 512, 2 });
    chain.setDeltaListen (true);
    chain.prepare ({ kFs, 512, 2 }); // a re-prepare (rate, profile, layout): the request stays
    CHECK (chain.getDeltaListenRequest() == ProcessingChain::kDeltaChain);
    const int n = 48000, nanAt = 24064;
    Planar buf = programme (2, n);
    render (chain, buf, 512, [&] (int pos) {
        if (pos == nanAt)
            buf.ch[0][static_cast<size_t> (pos + 100)] = std::numeric_limits<float>::quiet_NaN();
    });
    CHECK (chain.getDeltaListenMix() == 1.0f);
    const int fade = 2 * static_cast<int> (ProcessingChain::kDeltaFadeMs * 0.001 * kFs);
    const double before = maxAbs (buf, chain.getLatencySamples() + fade, nanAt);
    const double after = maxAbs (buf, nanAt, n);
    std::cout << std::fixed << std::setprecision (1) << "    every module off, a NaN block at 0.5 s: the delta " << toDb (before) << " dBFS before, "
              << toDb (after) << " dBFS after\n"
              << std::defaultfloat;
    CHECK_LE (before, dbToGain (-140.0f));
    CHECK_LE (after, dbToGain (-140.0f));
    bool finite = true;
    for (const auto& ch : buf.ch)
        for (float x : ch)
            finite = finite && std::isfinite (x);
    CHECK (finite);
}
