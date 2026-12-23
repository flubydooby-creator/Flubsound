// The Studio Reference factory preset (docs/13 S04, presets/README.md): a
// neutral headphone reference for music, as from a +-30 degree pair of studio
// monitors.
//
//   * nothing added: Boost and every macro 0, the tone stages off or flat,
//     the stereo width exactly 1 (so the width guard never acts), the
//     maximizer only as its -1 dBTP limiter (no drive, clipper or glue);
//   * a speaker-like crossfeed: Bs2b at 100 % puts a hard-left click into
//     the right ear 4.7-7 dB down at 125-500 Hz (1/3 octave, as
//     `flubsound-cli analyze --spatial` reads it; the roadmap's 4.7 is Bs2b
//     1.0's own 4.68 dB rounded) and 0.27 ms late (0.25 ms at 96 kHz,
//     docs/11 E12);
//   * a flat centre: the crossfeed sums a centred source to +2.7 dB below
//     200 Hz and -2.9 dB at 1.2 kHz (|N + X|); the preset's own EQ undoes
//     that, so the mono sum (the same |N + X| for every input) stays within
//     0.5 dB from 20 Hz to 20 kHz. The price: a hard-panned or uncorrelated
//     part gets the EQ itself (its |N|^2 + |X|^2 is 1), printed below;
//   * the loudness policy: within 1.5 LU of Flubsound Signature;
//   * a 5.1 / 7.1 source: the virtualiser is off, so the chain folds it to
//     stereo (ITU-R BS.775) and the crossfeed with its EQ stays on. With the
//     virtualiser on, the binaural policy would turn the crossfeed off and
//     leave the EQ alone on the sound (-2.7 dB of bass, +2.9 dB at 1.2 kHz).
//
// The chain is linear for these impulses (-6 dBFS: the limiter stays idle),
// so exact DFTs of the rendered responses give the transfer functions.
#include "TestFramework.h"
#include "TestSignals.h"

#ifdef FLUB_PRESET_DIR

    #include "Analysis.h"
    #include "OfflineRenderer.h"

    #include "flub/dsp/Bs775Fold.h"
    #include "flub/engine/MacroMap.h"
    #include "flub/io/PresetIO.h"

    #include <algorithm>
    #include <cmath>
    #include <complex>
    #include <cstdio>
    #include <filesystem>
    #include <string>
    #include <vector>

using namespace flub;
using namespace flub::param;
using namespace flubtest;

namespace
{
constexpr float kImpulse = 0.5f; // -6 dBFS
constexpr double kLeftAt = 0.5, kCentreAt = 1.5, kStimulusSeconds = 2.5;
constexpr double kWindowBefore = 0.05, kWindowSeconds = 0.9;

preset::Preset loadPreset (const char* file)
{
    preset::Preset p;
    std::string error;
    if (! preset::load ((std::filesystem::path (FLUB_PRESET_DIR) / file).string(), p, error))
    {
        reportFailure (__FILE__, __LINE__, std::string ("presets/factory/") + file + " does not load: " + error);
        throw Failure {};
    }
    return p;
}

float at (const std::vector<float>& v, int id) { return v[static_cast<size_t> (id)]; }

/** A hard-left click at 0.5 s and a centred one at 1.5 s. */
io::AudioFileData clicks (double fs)
{
    io::AudioFileData in;
    in.sampleRate = fs;
    in.numChannels = 2;
    in.channels.assign (2, std::vector<float> (static_cast<size_t> (fs * kStimulusSeconds), 0.0f));
    in.channels[0][static_cast<size_t> (fs * kLeftAt)] = kImpulse;
    in.channels[0][static_cast<size_t> (fs * kCentreAt)] = kImpulse;
    in.channels[1][static_cast<size_t> (fs * kCentreAt)] = kImpulse;
    return in;
}

/** The same clicks on a 7.1 input (FL FR FC LFE BL BR SL SR): FL at 0.5 s, FC at 1.5 s. */
io::AudioFileData surroundClicks (double fs)
{
    io::AudioFileData in;
    in.sampleRate = fs;
    in.numChannels = 8;
    in.channels.assign (8, std::vector<float> (static_cast<size_t> (fs * kStimulusSeconds), 0.0f));
    in.channels[0][static_cast<size_t> (fs * kLeftAt)] = kImpulse;
    in.channels[2][static_cast<size_t> (fs * kCentreAt)] = kImpulse;
    return in;
}

/** DFT of x[begin, begin + n) at freq, re the click (a pass-through reads 1). */
std::complex<double> dft (const std::vector<float>& x, size_t begin, size_t n, double freq, double fs)
{
    const std::complex<double> step = std::polar (1.0, -kTwoPi * freq / fs);
    std::complex<double> phasor (1.0, 0.0), acc (0.0, 0.0);
    for (size_t i = 0; i < n; ++i)
    {
        acc += static_cast<double> (x[begin + i]) * phasor;
        phasor *= step;
    }
    return acc / static_cast<double> (kImpulse);
}

struct Response
{
    double farDb[5] {};  // right ear below left at 125 / 250 / 500 / 1k / 4k Hz (1/3 octave)
    double itdMs = 0.0;
    double centreMaxDb = -99.0, centreMinDb = 99.0, centreMaxHz = 0.0, centreMinHz = 0.0;
    double panMaxDb = -99.0, panMinDb = 99.0, panMaxHz = 0.0, panMinHz = 0.0;
};
constexpr double kFarHz[5] = { 125.0, 250.0, 500.0, 1000.0, 4000.0 };

/** centreGain / panGain: what a flat chain does to the centred / hard-left
    click (1 for a stereo input; the surround fold's gains for a 7.1 one). */
Response measure (const std::vector<float>& values, const io::AudioFileData& input, double centreGain = 1.0, double panGain = 1.0)
{
    const double fs = input.sampleRate;
    std::vector<std::vector<float>> out;
    int latency = 0;
    std::string error;
    REQUIRE (cli::renderPass (input, values, 512, out, latency, error));

    Response r;
    // ITD and far ear as `flubsound-cli analyze --spatial` reads them.
    const auto report = cli::spatialMetrics (out, fs);
    REQUIRE (report.responses.size() == 2);
    const auto& hardLeft = report.responses[0];
    REQUIRE (hardLeft.valid);
    r.itdMs = hardLeft.itdMs;
    for (size_t k = 0; k < 5; ++k)
    {
        const auto it = std::find (hardLeft.bandsHz.begin(), hardLeft.bandsHz.end(), kFarHz[k]);
        REQUIRE (it != hardLeft.bandsHz.end());
        const auto b = static_cast<size_t> (it - hardLeft.bandsHz.begin());
        r.farDb[k] = hardLeft.leftDb[b] - hardLeft.rightDb[b];
    }

    // The centre's mono sum and the hard-panned click's power (both ears), 20 Hz - 20 kHz.
    const auto n = static_cast<size_t> (fs * kWindowSeconds);
    const auto left = static_cast<size_t> (fs * (kLeftAt - kWindowBefore)), centre = static_cast<size_t> (fs * (kCentreAt - kWindowBefore));
    REQUIRE (centre + n <= out[0].size());
    constexpr int kPoints = 240;
    for (int i = 0; i < kPoints; ++i)
    {
        const double f = 20.0 * std::pow (1000.0, i / (kPoints - 1.0));
        const double c = 20.0 * std::log10 (std::abs (0.5 * (dft (out[0], centre, n, f, fs) + dft (out[1], centre, n, f, fs))) / centreGain);
        const double p = 10.0 * std::log10 ((std::norm (dft (out[0], left, n, f, fs)) + std::norm (dft (out[1], left, n, f, fs))) / (panGain * panGain));
        if (c > r.centreMaxDb)
        {
            r.centreMaxDb = c;
            r.centreMaxHz = f;
        }
        if (c < r.centreMinDb)
        {
            r.centreMinDb = c;
            r.centreMinHz = f;
        }
        if (p > r.panMaxDb)
        {
            r.panMaxDb = p;
            r.panMaxHz = f;
        }
        if (p < r.panMinDb)
        {
            r.panMinDb = p;
            r.panMinHz = f;
        }
    }
    return r;
}

void printResponse (const char* what, double fs, const Response& r)
{
    std::printf ("    measured %s at %.1f kHz: far ear %.2f / %.2f / %.2f / %.2f / %.2f dB down at 125 / 250 / 500 / 1k / 4k Hz, "
                 "ITD %.3f ms; centre (mono sum) %+.2f dB at %.0f Hz / %+.2f dB at %.0f Hz; hard-panned power %+.2f dB at %.0f Hz / "
                 "%+.2f dB at %.0f Hz\n",
                 what, fs / 1000.0, r.farDb[0], r.farDb[1], r.farDb[2], r.farDb[3], r.farDb[4], r.itdMs, r.centreMaxDb, r.centreMaxHz,
                 r.centreMinDb, r.centreMinHz, r.panMaxDb, r.panMaxHz, r.panMinDb, r.panMinHz);
}

void checkResponse (const Response& r, double expectedItdMs)
{
    for (int k = 0; k < 3; ++k) // 125 - 500 Hz: like a +-30 degree speaker pair
    {
        CHECK_GE (r.farDb[k], 4.6);
        CHECK_LE (r.farDb[k], 7.0);
    }
    CHECK (r.farDb[3] > r.farDb[2]); // the head shadow deepens with frequency
    CHECK (r.farDb[4] > r.farDb[3]);
    CHECK_NEAR (r.itdMs, expectedItdMs, 0.015);
    CHECK_LE (r.centreMaxDb, 0.5);
    CHECK_GE (r.centreMinDb, -0.5);
    // The trade: a hard-panned part gets the compensation EQ (Bs2b alone keeps its power within 0.01 dB).
    CHECK_LE (r.panMaxDb, 3.0);
    CHECK_GE (r.panMinDb, -3.0);
}

void checkSpeakerLikeAndFlat (double fs, double expectedItdMs)
{
    const auto p = loadPreset ("music-studio-reference.json");
    const auto r = measure (p.values, clicks (fs));
    printResponse ("Studio Reference", fs, r);
    checkResponse (r, expectedItdMs);

    // Without its EQ the same crossfeed lifts the centre's bass and dips 1.2 kHz (what the EQ is for).
    auto crossfeedOnly = p.values;
    for (int b = 0; b < kEqBands; ++b)
        crossfeedOnly[static_cast<size_t> (eq (b, EqFieldGain))] = 0.0f;
    const auto x = measure (crossfeedOnly, clicks (fs));
    printResponse ("the same without its EQ", fs, x);
    CHECK_GE (x.centreMaxDb, 2.5);
    CHECK_LE (x.centreMinDb, -2.5);
    CHECK_NEAR (x.panMaxDb, 0.0, 0.05);
    CHECK_NEAR (x.panMinDb, 0.0, 0.05);
}

// ---- Loudness against Signature -------------------------------------------
/** 8 s of a synth loop at 112 BPM, the owner's kind of music: a centred kick,
    clap and saw bass, a wide detuned saw pad, an arpeggio alternating
    between 70 % left and 70 % right and hats a little to the right. */
const std::vector<std::vector<float>>& synthLoop()
{
    static const std::vector<std::vector<float>> loop = [] {
        constexpr double fs = 48000.0, beat = 60.0 / 112.0;
        const int n = static_cast<int> (fs * 8.0);
        std::vector<std::vector<float>> c (2, std::vector<float> (static_cast<size_t> (n)));
        FastRandom rng (1312);
        double prevNoise = 0.0;
        const double roots[4] = { 55.0, 43.65, 65.41, 49.0 };
        const double chord[4][3] = { { 220.0, 261.63, 329.63 }, { 174.61, 220.0, 261.63 }, { 261.63, 329.63, 392.0 }, { 196.0, 246.94, 293.66 } };
        const auto saw = [] (double f, double t, int harmonics) {
            double s = 0.0;
            for (int h = 1; h <= harmonics; ++h)
                s += std::sin (kTwoPi * h * f * t) / h;
            return s;
        };
        for (int i = 0; i < n; ++i)
        {
            const double t = i / fs;
            const int bar = static_cast<int> (t / (4.0 * beat)) % 4;
            const double tb = std::fmod (t, beat), t8 = std::fmod (t, beat / 2.0), t16 = std::fmod (t, beat / 4.0);
            const double kick = 0.9 * std::exp (-tb * 10.0) * std::sin (kTwoPi * (45.0 * tb + 3.0 * (1.0 - std::exp (-tb * 30.0))));
            const double noise = rng.nextBipolar();
            const double clapT = std::fmod (t + beat, 2.0 * beat);
            const double clap = 0.35 * noise * std::exp (-clapT * 25.0);
            const double bass = 0.22 * std::exp (-t8 * 5.0) * saw (roots[bar], t, 8);
            double padL = 0.0, padR = 0.0;
            for (const double f : chord[bar])
            {
                padL += 0.035 * saw (f * 1.0029, t, 10) + 0.025 * saw (f * 0.9971, t + 0.0031, 10);
                padR += 0.035 * saw (f * 0.9971, t, 10) + 0.025 * saw (f * 1.0029, t + 0.0047, 10);
            }
            const int step = static_cast<int> (t / (beat / 4.0));
            const double arpF = 2.0 * chord[bar][step % 3];
            const double arp = 0.16 * std::exp (-t16 * 18.0) * (std::sin (kTwoPi * arpF * t) + std::sin (kTwoPi * 3.0 * arpF * t) / 3.0);
            const double arpPan = (step % 2) == 0 ? 0.85 : 0.15; // 70 % left / 70 % right
            const double hat = 0.10 * (noise - prevNoise) * std::exp (-t16 * 60.0);
            prevNoise = noise;
            const auto s = static_cast<size_t> (i);
            c[0][s] = static_cast<float> (kick + clap + bass + padL + 2.0 * arpPan * arp + 0.8 * hat);
            c[1][s] = static_cast<float> (kick + clap + bass + padR + 2.0 * (1.0 - arpPan) * arp + 1.2 * hat);
        }
        return c;
    }();
    return loop;
}

void checkLoudnessAgainstSignature (double inputLufs)
{
    io::AudioFileData in;
    in.sampleRate = 48000.0;
    in.numChannels = 2;
    in.channels = synthLoop();
    const auto gain = static_cast<float> (std::pow (10.0, (inputLufs - static_cast<double> (cli::analyse (in.channels, in.sampleRate).integratedLufs)) / 20.0));
    for (auto& ch : in.channels)
        for (auto& v : ch)
            v *= gain;
    const double measuredIn = static_cast<double> (cli::analyse (in.channels, in.sampleRate).integratedLufs);

    const auto render = [&in] (const char* file) {
        const auto p = loadPreset (file);
        std::vector<std::vector<float>> out;
        int latency = 0;
        std::string error;
        REQUIRE (cli::renderPass (in, p.values, 512, out, latency, error));
        return static_cast<double> (cli::analyse (out, in.sampleRate).integratedLufs);
    };
    const double signature = render ("music-flubsound-signature.json");
    const double reference = render ("music-studio-reference.json");
    std::printf ("    measured synth loop at %.2f LUFS: Signature %.2f LUFS (%+.2f LU), Studio Reference %.2f LUFS (%+.2f LU), "
                 "Studio Reference - Signature %+.2f LU\n",
                 measuredIn, signature, signature - measuredIn, reference, reference - measuredIn, reference - signature);
    CHECK_LE (std::abs (reference - signature), 1.5);
}
} // namespace

TEST_CASE ("Studio Reference: Boost, macros, tone stages and width neutral, the limiter only as a -1 dBTP safety (docs/13 S04)")
{
    const auto p = loadPreset ("music-studio-reference.json");
    CHECK (p.name == "Studio Reference");
    CHECK (p.category == "Music");
    CHECK (! p.smart);
    CHECK (std::lround (at (p.values, Mode)) == static_cast<long> (ModeValue::Music));
    CHECK (at (p.values, BoostIntensity) == 0.0f);
    for (int m : { Macro1, Macro2, Macro3, Macro4, Macro5 })
        CHECK (at (p.values, m) == 0.0f);

    std::vector<float> eff (static_cast<size_t> (kNumParams));
    MacroMap::apply (p.values.data(), eff.data(), 1.0f);
    // Width exactly as recorded (the width guard acts only above 1), no space, focus or level stages.
    CHECK (at (eff, SpatialOn) > 0.5f);
    CHECK (at (eff, SpatialWidth) == 1.0f);
    CHECK (at (eff, SpatialSpace) == 0.0f);
    CHECK (at (eff, SpatialFocus) == 0.0f);
    CHECK (at (eff, SpatialCrossfeed) == 1.0f);
    CHECK (std::lround (at (eff, SpatialCrossfeedType)) == static_cast<long> (CrossfeedTypeValue::Bs2b));
    for (int off : { DynEqOn, BassOn, ClarityOn, SaturationOn, CompressorOn, GateOn, ContourOn, AutoLevelOn, AutoPreampOn, VirtualizerOn })
        CHECK (at (eff, off) < 0.5f);
    for (int zero : { WarmthTone, SmoothAmount, InputGainDb, OutputGainDb, EqOutputGainDb, MaxDriveDb, MaxClipAmount, MaxGlue, MaxLfLimit })
        CHECK (at (eff, zero) == 0.0f);
    CHECK (std::lround (at (eff, GuardRange)) == 0);
    // The limiter as a -1 dBTP safety, nothing that adds loudness.
    CHECK (at (eff, MaximizerOn) > 0.5f);
    CHECK (at (eff, MaxCeilingDb) == -1.0f);
    CHECK (at (eff, MaxAutoDrive) < 0.5f);
    // The EQ only compensates the crossfeed's centre: 1 - 8 kHz and the 32 - 250 Hz / 8 - 16 kHz bands stay flat.
    for (int b : { 0, 1, 2, 3, 8, 9 })
        CHECK (at (eff, eq (b, EqFieldGain)) == 0.0f);
}

TEST_CASE ("Studio Reference: a hard-left click 4.7-7 dB down in the far ear at 125-500 Hz and 0.27 ms late, the centre flat within 0.5 dB (docs/13 S04) - 44.1 kHz")
{
    checkSpeakerLikeAndFlat (44100.0, 0.27);
}

TEST_CASE ("Studio Reference: a hard-left click 4.7-7 dB down in the far ear at 125-500 Hz and 0.27 ms late, the centre flat within 0.5 dB (docs/13 S04) - 48 kHz")
{
    checkSpeakerLikeAndFlat (48000.0, 0.27);
}

TEST_CASE ("Studio Reference: a hard-left click 4.7-7 dB down in the far ear at 125-500 Hz and 0.27 ms late, the centre flat within 0.5 dB (docs/13 S04) - 96 kHz")
{
    checkSpeakerLikeAndFlat (96000.0, 0.25);
}

TEST_CASE ("Studio Reference: a 7.1 source folded to stereo keeps the same crossfeed and a flat centre (the virtualiser off, docs/13 S04)")
{
    // The surround fold (Bs775Fold, -3 dB matrix and -3 dB trim) puts FC into each side at k * k and FL into the left at k.
    constexpr double k = Bs775Fold::kMatrixGain;
    const auto p = loadPreset ("music-studio-reference.json");
    const auto r = measure (p.values, surroundClicks (48000.0), k * k, k);
    printResponse ("Studio Reference on FL / FC of a 7.1 input", 48000.0, r);
    checkResponse (r, 0.27);
}

TEST_CASE ("Studio Reference: within 1.5 LU of Flubsound Signature on a synth loop (docs/13 S04, the loudness policy) - -30 LUFS")
{
    checkLoudnessAgainstSignature (-30.0);
}

TEST_CASE ("Studio Reference: within 1.5 LU of Flubsound Signature on a synth loop (docs/13 S04, the loudness policy) - -21 LUFS")
{
    checkLoudnessAgainstSignature (-21.0);
}

TEST_CASE ("Studio Reference: within 1.5 LU of Flubsound Signature on a synth loop (docs/13 S04, the loudness policy) - -14 LUFS")
{
    checkLoudnessAgainstSignature (-14.0);
}

TEST_CASE ("Studio Reference: within 1.5 LU of Flubsound Signature on a synth loop (docs/13 S04, the loudness policy) - -9 LUFS")
{
    checkLoudnessAgainstSignature (-9.0); // as hot as a dense master: both limiters work
}

#endif
