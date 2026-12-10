// docs/13 S07: your own matched pair and your own correction file in
// flubsound-cli (tools/flubsound-cli/DemoAb.h, CorrectionFile.h).
//   * `demo --input song.wav --a "<settings>" --b "<settings>"`: the side
//     syntax (process's settings options, a bare preset name, a bare
//     key=value), the two files loudness-matched within 0.01 LU (only the
//     louder side turned down) and byte-identical on a re-run; --blind's
//     seeded order, its key file and an index that does not give the order
//     away.
//   * `--correction <ParametricEQ.txt>`: through `process`, the rendered
//     response of a synthetic curve with the main moves of the owner's
//     headset curve (about -6.4 dB at 125 Hz, +5.3 dB near 400 Hz, -5.1 dB
//     at 6.9 kHz) against an independent RBJ cookbook model, within 0.1 dB
//     from 20 Hz to 20 kHz, its file preamp and its automatic preamp
//     included; the file read as the app reads it; the demo pack's
//     device-correction pair with your curve; your curve on one side of a
//     pair.
// Every curve here is synthetic: no third-party measurement data is bundled.
#include "TestFramework.h"

#include "Analysis.h"
#include "CliOptions.h"
#include "Commands.h"
#include "CorrectionFile.h"
#include "Demo.h"
#include "DemoAb.h"

#include "flub/common/Math.h"
#include "flub/engine/Parameters.h"
#include "flub/io/FilePath.h"
#include "flub/io/WavFile.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <complex>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <random>
#include <sstream>
#include <string>
#include <utility>
#include <vector>

using namespace flub;
using namespace flub::cli;

namespace
{
namespace fs = std::filesystem;

/** A fresh folder below the system temp path, removed on destruction. */
struct AbTempDir
{
    explicit AbTempDir (const std::string& name)
    {
        static std::atomic<int> counter { 0 };
        for (int attempt = 0;; ++attempt)
        {
            const auto ticks = std::chrono::steady_clock::now().time_since_epoch().count();
            path = fs::temp_directory_path()
                   / ("flub_test_cli_ab_" + name + "_" + std::to_string (ticks) + "_" + std::to_string (std::random_device {}()) + "_"
                      + std::to_string (++counter));
            std::error_code ec;
            if (fs::create_directory (path, ec))
                break;
            REQUIRE (attempt < 100);
        }
    }

    ~AbTempDir()
    {
        std::error_code ec;
        fs::remove_all (path, ec);
    }

    AbTempDir (const AbTempDir&) = delete;
    AbTempDir& operator= (const AbTempDir&) = delete;

    std::string file (const std::string& name) const { return io::pathToUtf8 (path / io::pathFromUtf8 (name)); }

    fs::path path;
};

std::string readBytes (const fs::path& path)
{
    std::ifstream in (path, std::ios::binary);
    std::stringstream s;
    s << in.rdbuf();
    return s.str();
}

void writeBytes (const std::string& path, const std::string& bytes)
{
    std::ofstream out (io::pathFromUtf8 (path), std::ios::binary | std::ios::trunc);
    out.write (bytes.data(), static_cast<std::streamsize> (bytes.size()));
    out.close();
    REQUIRE (static_cast<bool> (out));
}

/** A short stereo "song" (seeded): a bass line, a chord pad, kicks every
    0.5 s and hats every 0.25 s. Enough of each for the presets to act on. */
io::AudioFileData makeSong (double seconds, double rate = 48000.0)
{
    io::AudioFileData d;
    d.sampleRate = rate;
    d.numChannels = 2;
    const auto n = static_cast<size_t> (std::lround (seconds * rate));
    d.channels.assign (2, std::vector<float> (n, 0.0f));
    std::mt19937 rng (2026);
    std::uniform_real_distribution<float> noise (-1.0f, 1.0f);
    const double bassNotes[] = { 55.0, 73.42, 82.41, 65.41 };
    float previousNoise = 0.0f;
    for (size_t i = 0; i < n; ++i)
    {
        const double t = static_cast<double> (i) / rate;
        const double beat = std::fmod (t, 0.5), half = std::fmod (t, 0.25);
        const double bass = 0.22 * std::sin (kTwoPi * bassNotes[static_cast<size_t> (t / 0.5) % 4] * t);
        const double kick = 0.5 * std::exp (-beat / 0.08) * std::sin (kTwoPi * (45.0 + 40.0 * std::exp (-beat / 0.03)) * beat);
        const float white = noise (rng);
        const double hat = 0.06 * std::exp (-half / 0.02) * static_cast<double> (white - previousNoise); // a first difference: bright
        previousNoise = white;
        for (size_t c = 0; c < 2; ++c)
        {
            const double phase = c == 0 ? 0.0 : 0.7;
            const double pad = 0.04 * (std::sin (kTwoPi * 130.81 * t + phase) + std::sin (kTwoPi * 220.0 * t + phase)
                                       + std::sin (kTwoPi * 277.18 * t + 2.0 * phase) + std::sin (kTwoPi * 329.63 * t + 3.0 * phase)
                                       + std::sin (kTwoPi * 523.25 * t + 2.0 * phase) + std::sin (kTwoPi * 1318.5 * t + phase));
            d.channels[c][i] = static_cast<float> (bass + kick + pad + (c == 0 ? 1.2 : 0.8) * hat);
        }
    }
    return d;
}

/** Writes `song` as a float WAV and returns its path. */
std::string writeSong (const AbTempDir& dir, const std::string& name, const io::AudioFileData& song)
{
    const std::string path = dir.file (name);
    std::string error;
    REQUIRE (io::writeWav (path, song, io::SampleFormat::Float32, error));
    return path;
}

struct Measured
{
    LoudnessReport report;
    std::vector<BandLevel> bands;
};

/** A written file as `analyze --bands` measures it (an independent read). */
Measured measure (const fs::path& path)
{
    io::AudioFileData d;
    std::string error;
    REQUIRE (io::readWav (io::pathToUtf8 (path), d, error));
    return { analyse (d.channels, d.sampleRate), octaveBands (d.channels, d.sampleRate) };
}

float bandAt (const std::vector<BandLevel>& bands, float centreHz)
{
    const auto it = std::find_if (bands.begin(), bands.end(), [centreHz] (const BandLevel& b) { return std::abs (b.centreHz - centreHz) < 0.01f * centreHz; });
    REQUIRE (it != bands.end());
    return it->levelDb;
}

/** The options of one pair (side syntax as typed on the command line). */
DemoOptions pairOptions (const std::string& input, const std::string& outDir, const std::string& a, const std::string& b)
{
    DemoOptions o;
    o.input = input;
    o.outDir = outDir;
    o.ownPair = true;
    o.sideAText = a;
    o.sideBText = b;
    std::string error;
    if (! parseSideOptions (a, o.sideA, error) || ! parseSideOptions (b, o.sideB, error))
        std::cerr << "    side: " << error << "\n";
    REQUIRE (error.empty());
    return o;
}

// -----------------------------------------------------------------------------
// A synthetic correction curve in AutoEQ's ParametricEQ.txt layout, made up
// with the main moves of the owner's headset curve (docs/13 S07): about
// -6.4 dB at 125 Hz, +5.3 dB near 400 Hz, -5.1 dB at 6.9 kHz (the filters
// give -6.35 / +5.34 / -5.06 dB), and a Preamp line that leaves its largest
// boost at -0.14 dB near 410 Hz, as the real file's status line reads
// "max boost -0.1 dB at 395 Hz" (docs/13 Free today #1). The test keeps the
// filters twice - as text for the CLI, as numbers for the model - so the
// parser is checked too.
struct ModelFilter
{
    char type; // 'P' peak, 'L' low shelf, 'H' high shelf
    double fc, gainDb, q;
};

constexpr ModelFilter kCurveFilters[] = {
    { 'L', 105.0, -2.5, 0.70 }, { 'P', 125.0, -6.1, 0.90 }, { 'P', 400.0, 6.2, 1.10 },  { 'P', 1800.0, -1.6, 2.00 },
    { 'P', 3400.0, 2.2, 3.00 }, { 'P', 6900.0, -5.7, 2.40 }, { 'P', 9800.0, 1.8, 4.00 }, { 'H', 10000.0, 3.0, 0.70 },
};
constexpr double kCurvePreampDb = -5.5;

std::string curveText (bool withPreamp)
{
    std::string s = withPreamp ? "Preamp: -5.5 dB\n" : "";
    int i = 0;
    for (const auto& f : kCurveFilters)
    {
        char line[128];
        std::snprintf (line, sizeof (line), "Filter %d: ON %s Fc %g Hz Gain %.1f dB Q %.2f\n", ++i,
                       f.type == 'P' ? "PK" : (f.type == 'L' ? "LSC" : "HSC"), f.fc, f.gainDb, f.q);
        s += line;
    }
    return s;
}

/** Independent reference: the RBJ Audio-EQ-Cookbook biquads (direct-form
    coefficients in double) evaluated at z = e^jw. Shares no code with the
    engine's SVF design or with test_device_correction.cpp. */
double cookbookDb (const ModelFilter& f, double hz, double rate)
{
    const double w0 = kTwoPi * f.fc / rate, cw = std::cos (w0), sw = std::sin (w0);
    const double A = std::pow (10.0, f.gainDb / 40.0), alpha = sw / (2.0 * f.q), k = 2.0 * std::sqrt (A) * alpha;
    double b[3] {}, a[3] {};
    if (f.type == 'P')
    {
        b[0] = 1.0 + alpha * A, b[1] = -2.0 * cw, b[2] = 1.0 - alpha * A;
        a[0] = 1.0 + alpha / A, a[1] = -2.0 * cw, a[2] = 1.0 - alpha / A;
    }
    else if (f.type == 'L')
    {
        b[0] = A * ((A + 1.0) - (A - 1.0) * cw + k), b[1] = 2.0 * A * ((A - 1.0) - (A + 1.0) * cw), b[2] = A * ((A + 1.0) - (A - 1.0) * cw - k);
        a[0] = (A + 1.0) + (A - 1.0) * cw + k, a[1] = -2.0 * ((A - 1.0) + (A + 1.0) * cw), a[2] = (A + 1.0) + (A - 1.0) * cw - k;
    }
    else
    {
        b[0] = A * ((A + 1.0) + (A - 1.0) * cw + k), b[1] = -2.0 * A * ((A - 1.0) + (A + 1.0) * cw), b[2] = A * ((A + 1.0) + (A - 1.0) * cw - k);
        a[0] = (A + 1.0) - (A - 1.0) * cw + k, a[1] = 2.0 * ((A - 1.0) - (A + 1.0) * cw), a[2] = (A + 1.0) - (A - 1.0) * cw - k;
    }
    const std::complex<double> z1 = std::polar (1.0, -kTwoPi * hz / rate), z2 = z1 * z1;
    return 20.0 * std::log10 (std::abs ((b[0] + b[1] * z1 + b[2] * z2) / (a[0] + a[1] * z1 + a[2] * z2)));
}

/** The curve's response (its Preamp line and filters), dB. */
double curveDb (bool withPreamp, double hz, double rate)
{
    double db = withPreamp ? kCurvePreampDb : 0.0;
    for (const auto& f : kCurveFilters)
        db += cookbookDb (f, hz, rate);
    return db;
}

/** The curve's maximum over 20 Hz - 20 kHz (dB) and where it is, on a
    1/192-octave grid. */
std::pair<double, double> curveMaximum (bool withPreamp, double rate)
{
    double maxDb = -1.0e9, atHz = 0.0;
    for (double hz = 20.0; hz <= 20000.0; hz *= std::exp2 (1.0 / 192.0))
        if (const double db = curveDb (withPreamp, hz, rate); db > maxDb)
        {
            maxDb = db;
            atHz = hz;
        }
    return { maxDb, atHz };
}

/** The automatic preamp the app's correction adds (docs/11 E11): -max(0,
    the curve's maximum over 20 Hz - 20 kHz). */
double automaticPreampDb (bool withPreamp, double rate)
{
    return -std::max (0.0, curveMaximum (withPreamp, rate).first);
}

/** |DFT| (dB) of x at hz (Goertzel recurrence, any frequency). */
double dftDb (const std::vector<float>& x, double hz, double rate)
{
    const double w = kTwoPi * hz / rate, coeff = 2.0 * std::cos (w);
    double s1 = 0.0, s2 = 0.0;
    for (float v : x)
    {
        const double s0 = static_cast<double> (v) + coeff * s1 - s2;
        s2 = s1;
        s1 = s0;
    }
    const double re = s1 - s2 * std::cos (w), im = s2 * std::sin (w);
    return 20.0 * std::log10 (std::max (1.0e-15, std::sqrt (re * re + im * im)));
}

/** `--set` words that switch every module off: the chain then passes its
    input sample for sample (test_offline_render.cpp), so a render is the
    correction alone. */
std::vector<std::string> modulesOff()
{
    using namespace param;
    std::vector<std::string> words { "--set" };
    for (int id : { GateOn, EqOn, DynEqOn, BassOn, ClarityOn, SaturationOn, SpatialOn, VirtualizerOn, CompressorOn, MaximizerOn })
        words.push_back (layout()[static_cast<size_t> (id)].key + "=off");
    return words;
}

/** Runs `flubsound-cli <args>` (process) as main.cpp would; returns its exit code. */
int runProcessArgs (std::vector<std::string> args)
{
    CliOptions o;
    std::string error;
    if (! parseCommandLine (args, o, error))
    {
        std::cerr << "    usage: " << error << "\n";
        return kExitUsage;
    }
    o.quiet = true;
    return runProcess (o);
}
} // namespace

// =============================================================================
// The command line
// =============================================================================
TEST_CASE ("CLI demo --a / --b (S07): a side is process's settings options, a bare preset name or a bare key=value")
{
    RenderOptions side;
    std::string error;

    REQUIRE (parseSideOptions ("Late Night boost=60%", side, error));
    CHECK (side.presetSpec == "Late Night");
    REQUIRE (side.sets.size() == 1);
    CHECK (side.sets[0].key == "boost");
    CHECK (side.sets[0].value == "60%");

    REQUIRE (parseSideOptions ("--preset 'Flubsound Signature' --macro warmth=60 2=30 --set eq.0.gain=3 bass.freq=60Hz --smart on", side, error));
    CHECK (side.presetSpec == "Flubsound Signature");
    REQUIRE (side.macros.size() == 2);
    CHECK (side.macros[1].which == "2");
    CHECK (side.sets.size() == 2);
    CHECK (side.smart.has_value() && *side.smart);

    REQUIRE (parseSideOptions ("--preset=\"Late Night\" --mode music --boost 40 --ceiling -2 --profile quality --protection normal", side, error));
    CHECK (side.presetSpec == "Late Night");
    CHECK (side.boostPercent.has_value() && *side.boostPercent == 40.0f);
    CHECK (side.ceilingDb.has_value() && *side.ceilingDb == -2.0f);
    CHECK (side.protection == ProtectionStrength::Normal);

    REQUIRE (parseSideOptions ("Signature --correction \"my headset.txt\"", side, error));
    CHECK (side.presetSpec == "Signature");
    CHECK (side.correctionPath == "my headset.txt");

    // The defaults: an empty side, or the word "defaults" (PowerShell 5.1 drops "").
    for (const char* text : { "", "   ", "defaults", "Default", "defaults boost=20%" })
    {
        REQUIRE (parseSideOptions (text, side, error));
        CHECK (side.presetSpec.empty());
    }
    CHECK (side.sets.size() == 1);

    // Refusals name the problem.
    CHECK (! parseSideOptions ("--jobs 2", side, error));
    CHECK (error.find ("not a side setting") != std::string::npos);
    CHECK (! parseSideOptions ("--bogus 1", side, error));
    CHECK (error.find ("unknown option") != std::string::npos);
    CHECK (! parseSideOptions ("--preset 'Late Night", side, error));
    CHECK (error.find ("quote") != std::string::npos);
    CHECK (! parseSideOptions ("--preset Late Night", side, error)); // unquoted: "Night" is a second preset
    CHECK (error.find ("one preset per side") != std::string::npos);
    CHECK (! parseSideOptions ("--boost", side, error));
    CHECK (error.find ("needs a value") != std::string::npos);
    CHECK (! parseSideOptions ("--boost 140", side, error));
    CHECK (! parseSideOptions ("--target-lufs -14", side, error)); // moves max.drive: not a comparison

    // The demo command: both sides, a file, and --blind / --seed only with them.
    CliOptions o;
    REQUIRE (parseCommandLine ({ "demo", "--input", "song.wav", "--a", "Late Night", "--b", "--preset Synthwave --boost 60", "--blind", "--seed",
                                 "7", "--out", "ab", "--correction", "c.txt" },
                               o, error));
    CHECK (o.demoA.has_value() && *o.demoA == "Late Night");
    CHECK (o.demoSideA.presetSpec == "Late Night");
    CHECK (o.demoSideB.presetSpec == "Synthwave");
    CHECK (o.demoSideB.boostPercent.has_value());
    CHECK (o.demoBlind);
    CHECK (o.seedSet && o.seed == 7u);
    CHECK (o.render.correctionPath == "c.txt");
    REQUIRE (parseCommandLine ({ "demo", "-i", "song.wav", "--a=", "--b", "defaults boost=50%" }, o, error));
    CHECK (o.demoA.has_value() && o.demoA->empty());

    CHECK (! parseCommandLine ({ "demo", "--input", "song.wav", "--a", "Late Night" }, o, error));
    CHECK (error.find ("go together") != std::string::npos);
    CHECK (! parseCommandLine ({ "demo", "--a", "Late Night", "--b", "Synthwave" }, o, error));
    CHECK (error.find ("--input") != std::string::npos);
    CHECK (! parseCommandLine ({ "demo", "--blind" }, o, error));
    CHECK (error.find ("--blind") != std::string::npos);
    CHECK (! parseCommandLine ({ "demo", "-i", "s.wav", "--a", "x", "--b", "y", "--seed", "3" }, o, error));
    CHECK (error.find ("--seed") != std::string::npos);
    CHECK (! parseCommandLine ({ "demo", "-i", "s.wav", "--a", "x", "--b", "y", "--only", "night" }, o, error));
    CHECK (! parseCommandLine ({ "demo", "-i", "s.wav", "--a", "x", "--b", "y", "--seconds", "5" }, o, error)); // the whole file
    CHECK (error.find ("--seconds") != std::string::npos);
    CHECK (! parseCommandLine ({ "demo", "-i", "s.wav", "--a", "x", "--b", "--jobs 2" }, o, error));
    CHECK (error.find ("--b") != std::string::npos);
    CHECK (! parseCommandLine ({ "demo", "--boost", "50" }, o, error)); // demo itself still takes no settings

    // --correction: process, batch and demo; not quality, soak or analyze.
    REQUIRE (parseCommandLine ({ "process", "-i", "a.wav", "-o", "b.wav", "--correction", "c.txt" }, o, error));
    CHECK (o.render.correctionPath == "c.txt");
    REQUIRE (parseCommandLine ({ "batch", "-i", "in", "-o", "out", "--correction=c.txt" }, o, error));
    CHECK (o.render.correctionPath == "c.txt");
    CHECK (! parseCommandLine ({ "quality", "--correction", "c.txt" }, o, error));
    CHECK (! parseCommandLine ({ "analyze", "-i", "a.wav", "--correction", "c.txt" }, o, error));
    CHECK (! parseCommandLine ({ "process", "-i", "a.wav", "-o", "b.wav", "--correction", "" }, o, error));
}

// =============================================================================
// The pair
// =============================================================================
TEST_CASE ("CLI demo --a / --b (S07): the pair is loudness-matched within 0.01 LU (only the louder side turned down) and identical on a re-run")
{
    AbTempDir dir ("matched");
    const std::string song = writeSong (dir, "my song.wav", makeSong (3.0));
    // Late Night levels to about -24 LUFS; Signature keeps the input's level.
    auto o = pairOptions (song, io::pathToUtf8 (dir.path / "run1"), "Late Night", "--preset 'Flubsound Signature' --macro warmth=60");
    o.jobs = 2; // default format: PCM24, TPDF dithered
    DemoAbResult r;
    std::string error;
    if (! makeAbPair (o, r, error))
        std::cerr << "    " << error << "\n";
    REQUIRE (error.empty());
    REQUIRE (r.matched);
    CHECK (! r.blind);
    CHECK (r.sides[0].file == "my song - A.wav");
    CHECK (r.sides[1].file == "my song - B.wav");

    const float la = r.sides[0].rendered.integratedLufs, lb = r.sides[1].rendered.integratedLufs;
    CHECK_GE (std::abs (la - lb), 3.0f); // the sides really differ in level before the match
    const auto a = measure (dir.path / "run1" / "my song - A.wav"), b = measure (dir.path / "run1" / "my song - B.wav");
    std::cerr << "    rendered A " << la << " / B " << lb << " LUFS; written A " << a.report.integratedLufs << " / B " << b.report.integratedLufs
              << " LUFS (trim A " << r.sides[0].trimDb << ", B " << r.sides[1].trimDb << " dB)\n";
    CHECK_LE (std::abs (a.report.integratedLufs - b.report.integratedLufs), 0.01f);
    // The louder side was turned down by the difference; the quieter one kept its level.
    const size_t louder = la > lb ? 0 : 1;
    CHECK_NEAR (r.sides[louder].trimDb, -std::abs (la - lb), 1.0e-4);
    CHECK (r.sides[1 - louder].trimDb == 0.0f);
    CHECK_NEAR ((louder == 0 ? b : a).report.integratedLufs, std::min (la, lb), 0.01);

    // The index describes both sides and their levels before the match.
    const std::string index = readBytes (dir.path / "run1" / "index.txt");
    for (const std::string& s : { std::string ("Late Night"), std::string ("--preset 'Flubsound Signature' --macro warmth=60"),
                                  std::string ("Late Night Low Volume"), std::string ("before the match: A ") + formatDb (la, 2) + " LUFS",
                                  std::string ("B ") + formatDb (lb, 2) + " LUFS", std::string ("my song - A.wav | my song - B.wav") })
    {
        if (index.find (s) == std::string::npos)
            std::cerr << "    index.txt lacks '" << s << "'\n";
        CHECK (index.find (s) != std::string::npos);
    }

    // A re-run (one worker this time) writes the same bytes.
    o.outDir = io::pathToUtf8 (dir.path / "run2");
    o.jobs = 1;
    DemoAbResult again;
    REQUIRE (makeAbPair (o, again, error));
    for (const char* name : { "my song - A.wav", "my song - B.wav", "index.txt" })
    {
        const std::string first = readBytes (dir.path / "run1" / name), second = readBytes (dir.path / "run2" / name);
        CHECK (! first.empty());
        CHECK (first == second);
    }
}

TEST_CASE ("CLI demo --blind (S07): the seed's order decides which side is P, the key names it, the index does not, the same seed writes the same files")
{
    // The order function: either order from a seed, about half of each.
    int aFirst = 0;
    uint32_t seedAFirst = 0, seedBFirst = 0;
    for (uint32_t s = 1; s <= 1000; ++s)
    {
        const bool first = blindSideAFirst (s);
        aFirst += first ? 1 : 0;
        if (first && seedAFirst == 0)
            seedAFirst = s;
        if (! first && seedBFirst == 0)
            seedBFirst = s;
    }
    CHECK (aFirst > 450 && aFirst < 550);
    REQUIRE (seedAFirst != 0 && seedBFirst != 0);
    CHECK (blindSideAFirst (seedAFirst) == blindSideAFirst (seedAFirst));

    AbTempDir dir ("blind");
    const std::string song = writeSong (dir, "tune.wav", makeSong (1.5));
    auto o = pairOptions (song, io::pathToUtf8 (dir.path / "plain"), "defaults", "boost=60%");
    o.format = io::SampleFormat::Float32;
    DemoAbResult plain;
    std::string error;
    REQUIRE (makeAbPair (o, plain, error));
    const std::string bytesA = readBytes (dir.path / "plain" / "tune - A.wav"), bytesB = readBytes (dir.path / "plain" / "tune - B.wav");
    REQUIRE (! bytesA.empty() && bytesA != bytesB);

    o.blind = true;
    std::string firstIndex;
    for (const uint32_t seed : { seedAFirst, seedBFirst })
    {
        const fs::path out = dir.path / ("blind-" + std::to_string (seed));
        o.outDir = io::pathToUtf8 (out);
        o.seed = seed;
        DemoAbResult r;
        REQUIRE (makeAbPair (o, r, error));
        const bool sideAIsP = seed == seedAFirst;
        CHECK (r.blind && r.seed == seed && r.sideAFirst == sideAIsP);
        CHECK (! fs::exists (out / "tune - A.wav"));
        CHECK (readBytes (out / "tune - P.wav") == (sideAIsP ? bytesA : bytesB));
        CHECK (readBytes (out / "tune - Q.wav") == (sideAIsP ? bytesB : bytesA));

        // The key: the seed, then P and Q with their sides.
        const std::string key = readBytes (out / "blind-key.txt");
        CHECK (key.find ("Seed       : " + std::to_string (seed)) != std::string::npos);
        const auto p = key.find ("tune - P.wav\n  = side "), q = key.find ("tune - Q.wav\n  = side ");
        REQUIRE (p != std::string::npos && q != std::string::npos);
        CHECK (p < q);
        CHECK (key[p + std::string ("tune - P.wav\n  = side ").size()] == (sideAIsP ? 'A' : 'B'));
        CHECK (key[q + std::string ("tune - Q.wav\n  = side ").size()] == (sideAIsP ? 'B' : 'A'));

        // The index names both files and both sides, never which is which, nor the seed.
        const std::string index = readBytes (out / "index.txt");
        CHECK (index.find ("tune - P.wav | tune - Q.wav") != std::string::npos);
        CHECK (index.find ("blind-key.txt") != std::string::npos);
        CHECK (index.find ("= side") == std::string::npos);
        CHECK (index.find ("Seed") == std::string::npos);
        // Both orders write the same index: it holds nothing of the order.
        if (firstIndex.empty())
            firstIndex = index;
        else
            CHECK (index == firstIndex);
    }

    // The same seed again: the same files, key and index, byte for byte.
    o.outDir = io::pathToUtf8 (dir.path / "again");
    o.seed = seedBFirst;
    DemoAbResult again;
    REQUIRE (makeAbPair (o, again, error));
    const fs::path first = dir.path / ("blind-" + std::to_string (seedBFirst));
    for (const char* name : { "tune - P.wav", "tune - Q.wav", "blind-key.txt", "index.txt" })
        CHECK (readBytes (dir.path / "again" / name) == readBytes (first / name));

    // No --seed: one is drawn and written to the key.
    o.outDir = io::pathToUtf8 (dir.path / "drawn");
    o.seed = 0;
    DemoAbResult drawn;
    REQUIRE (makeAbPair (o, drawn, error));
    CHECK (drawn.seed != 0u);
    CHECK (readBytes (dir.path / "drawn" / "blind-key.txt").find ("--seed " + std::to_string (drawn.seed)) != std::string::npos);
}

TEST_CASE ("CLI demo --a / --b (S07): a side that cannot render fails before anything is written")
{
    AbTempDir dir ("refused");
    const std::string song = writeSong (dir, "s.wav", makeSong (0.5));
    DemoAbResult r;
    std::string error;
    auto o = pairOptions (song, io::pathToUtf8 (dir.path / "out"), "defaults", "No Such Preset");
    CHECK (! makeAbPair (o, r, error));
    CHECK (error.find ("side B") != std::string::npos);
    CHECK (! fs::exists (dir.path / "out"));
    o = pairOptions (song, io::pathToUtf8 (dir.path / "out"), "defaults", "--correction missing.txt");
    CHECK (! makeAbPair (o, r, error));
    CHECK (error.find ("--correction") != std::string::npos);
    o = pairOptions (io::pathToUtf8 (dir.path / "missing.wav"), io::pathToUtf8 (dir.path / "out"), "defaults", "defaults");
    CHECK (! makeAbPair (o, r, error));
    CHECK (! fs::exists (dir.path / "out"));
}

// =============================================================================
// --correction
// =============================================================================
TEST_CASE ("CLI --correction (S07): process renders the curve within 0.1 dB of an independent RBJ model, 20 Hz - 20 kHz, preamps included")
{
    AbTempDir dir ("response");
    // The synthetic curve really has the named moves (filters only, its Preamp line aside).
    const double at125 = curveDb (false, 125.0, 48000.0), at400 = curveDb (false, 400.0, 48000.0), at6900 = curveDb (false, 6900.0, 48000.0);
    std::cerr << "    curve: " << at125 << " dB at 125 Hz, " << at400 << " dB at 400 Hz, " << at6900 << " dB at 6.9 kHz\n";
    CHECK_NEAR (at125, -6.4, 0.1);
    CHECK_NEAR (at400, 5.3, 0.1);
    CHECK_NEAR (at6900, -5.1, 0.1);

    for (const double rate : { 48000.0, 44100.0 })
        for (const bool withPreamp : { true, false })
        {
            const std::string curve = dir.file (withPreamp ? "with preamp.txt" : "no preamp.txt");
            writeBytes (curve, curveText (withPreamp));

            // An impulse at -12 dBFS in both channels, 0.75 s: the curve's
            // slowest filter has rung out long before the end.
            io::AudioFileData impulse;
            impulse.sampleRate = rate;
            impulse.numChannels = 2;
            impulse.channels.assign (2, std::vector<float> (static_cast<size_t> (0.75 * rate), 0.0f));
            constexpr float kAmplitude = 0.25f;
            impulse.channels[0][0] = impulse.channels[1][0] = kAmplitude;
            const std::string in = dir.file ("impulse.wav"), out = dir.file ("corrected.wav"), flat = dir.file ("flat.wav");
            std::string error;
            REQUIRE (io::writeWav (in, impulse, io::SampleFormat::Float32, error));

            std::vector<std::string> args { "process", "-i", in, "-o", out, "--correction", curve };
            const auto off = modulesOff();
            args.insert (args.end(), off.begin(), off.end());
            REQUIRE (runProcessArgs (args) == kExitOk);
            // Without --correction the same command is the input itself.
            args[4] = flat;
            args.erase (args.begin() + 5, args.begin() + 7);
            REQUIRE (runProcessArgs (args) == kExitOk);

            io::AudioFileData corrected, plain;
            REQUIRE (io::readWav (out, corrected, error));
            REQUIRE (io::readWav (flat, plain, error));
            REQUIRE (corrected.numChannels == 2 && corrected.numFrames() == impulse.numFrames());
            double passthrough = 0.0;
            for (size_t c = 0; c < 2; ++c)
                for (size_t i = 0; i < plain.channels[c].size(); ++i)
                    passthrough = std::max (passthrough, static_cast<double> (std::abs (plain.channels[c][i] - impulse.channels[c][i])));
            CHECK_LE (passthrough, 1.0e-6);

            const double autoPreamp = automaticPreampDb (withPreamp, rate);
            double worst = 0.0, worstHz = 0.0;
            for (double hz = 20.0; hz <= 20000.0 * 1.0001; hz *= std::exp2 (1.0 / 24.0))
                for (size_t c = 0; c < 2; ++c)
                {
                    const double measured = dftDb (corrected.channels[c], hz, rate) - 20.0 * std::log10 (static_cast<double> (kAmplitude));
                    const double expected = curveDb (withPreamp, hz, rate) + autoPreamp;
                    if (std::abs (measured - expected) > worst)
                    {
                        worst = std::abs (measured - expected);
                        worstHz = hz;
                    }
                }
            std::cerr << "    " << rate << " Hz, " << (withPreamp ? "file preamp" : "no file preamp") << ": automatic preamp " << autoPreamp
                      << " dB, worst deviation " << worst << " dB at " << worstHz << " Hz\n";
            CHECK_LE (worst, 0.1);

            // What the CLI prints is what it applies: the stage's automatic
            // preamp, and the maximum boost it came from (where the model has it).
            CorrectionFile file;
            REQUIRE (loadCorrectionFile (curve, file, error));
            const auto summary = summariseCorrection (file.curve, rate);
            const auto [modelMaxDb, modelMaxHz] = curveMaximum (withPreamp, rate);
            std::cerr << "      status line: " << describeCorrection (file.name, summary) << " (model: max " << modelMaxDb << " dB at "
                      << modelMaxHz << " Hz)\n";
            CHECK_NEAR (summary.preampDb, autoPreamp, 0.02);
            CHECK_NEAR (summary.maxBoostDb, modelMaxDb, 0.01);
            CHECK_NEAR (summary.maxBoostHz, modelMaxHz, 0.01 * modelMaxHz);
            if (withPreamp)
                CHECK (autoPreamp == 0.0); // the file's own preamp leaves room for its largest boost
            else
                CHECK_LE (autoPreamp, -4.0);
        }
}

TEST_CASE ("CLI --correction (S07): the file is read as the app imports it; a file that cannot be used is a usage error")
{
    AbTempDir dir ("files");
    std::string error;
    const std::string text = curveText (true);
    const std::string utf8 = dir.file ("plain.txt");
    writeBytes (utf8, text);
    CorrectionFile reference;
    REQUIRE (loadCorrectionFile (utf8, reference, error));
    CHECK (reference.name == "plain.txt");
    CHECK (reference.curve.numFilters == 8);
    CHECK_NEAR (reference.curve.gainDb[0], kCurvePreampDb, 1.0e-6);

    // UTF-8 with a byte-order mark, UTF-16 LE / BE with one (Notepad's "Unicode").
    const std::string bom8 = "\xEF\xBB\xBF" + text;
    std::string le = "\xFF\xFE", be = "\xFE\xFF";
    for (const char ch : text)
    {
        le += ch;
        le += '\0';
        be += '\0';
        be += ch;
    }
    const std::vector<std::pair<std::string, std::string>> encoded { { "bom8.txt", bom8 }, { "utf16le.txt", le }, { "utf16be.txt", be } };
    for (const auto& [name, bytes] : encoded)
    {
        writeBytes (dir.file (name), bytes);
        CorrectionFile f;
        if (! loadCorrectionFile (dir.file (name), f, error))
            std::cerr << "    " << name << ": " << error << "\n";
        CHECK (f.curve == reference.curve);
    }

    // Warnings are kept; refusals name the file and the line.
    writeBytes (dir.file ("warn.txt"), text + "Device: Speakers\n");
    CorrectionFile warned;
    REQUIRE (loadCorrectionFile (dir.file ("warn.txt"), warned, error));
    CHECK (warned.curve == reference.curve);
    writeBytes (dir.file ("graphic.txt"), "GraphicEQ: 20 -3; 1000 0; 20000 2\n");
    CorrectionFile refused;
    CHECK (! loadCorrectionFile (dir.file ("graphic.txt"), refused, error));
    CHECK (error.find ("graphic.txt") != std::string::npos);
    CHECK (! loadCorrectionFile (dir.file ("missing.txt"), refused, error));
    CHECK (error.find ("not found") != std::string::npos);
    writeBytes (dir.file ("huge.txt"), std::string (300 * 1024, '#'));
    CHECK (! loadCorrectionFile (dir.file ("huge.txt"), refused, error));
    CHECK (error.find ("256 KB") != std::string::npos);

    // In `process`: a usage error (exit 2) before anything is read or written.
    const std::string in = dir.file ("in.wav"), out = dir.file ("out.wav");
    REQUIRE (io::writeWav (in, makeSong (0.5), io::SampleFormat::Float32, error));
    CHECK (runProcessArgs ({ "process", "-i", in, "-o", out, "--correction", dir.file ("graphic.txt") }) == kExitUsage);
    CHECK (runProcessArgs ({ "process", "-i", in, "-o", out, "--correction", dir.file ("missing.txt") }) == kExitUsage);
    CHECK (! fs::exists (io::pathFromUtf8 (out)));
}

TEST_CASE ("CLI demo --correction (S07): the pack's device-correction pair plays your curve; --only without that pair is refused")
{
    AbTempDir dir ("pack");
    const std::string curve = dir.file ("My Headset ParametricEQ.txt");
    writeBytes (curve, curveText (true));
    DemoOptions o;
    o.outDir = io::pathToUtf8 (dir.path / "pack");
    o.seconds = 1.0;
    o.jobs = 2;
    o.only = { "device-correction" };
    o.correctionPath = curve;
    DemoResult r;
    std::string error;
    if (! makeDemoPack (o, r, error))
        std::cerr << "    " << error << "\n";
    REQUIRE (r.pairs.size() == 1);
    const auto& pair = r.pairs[0];
    CHECK (pair.spec.title.find ("your curve: My Headset ParametricEQ.txt") != std::string::npos);
    CHECK (readBytes (dir.path / "pack" / "index.txt").find ("your curve: My Headset ParametricEQ.txt") != std::string::npos);
    // The curve's shape, after the loudness match: 125 Hz well under 500 Hz.
    const float d125 = bandAt (pair.afterBands, 125.0f) - bandAt (pair.beforeBands, 125.0f);
    const float d500 = bandAt (pair.afterBands, 500.0f) - bandAt (pair.beforeBands, 500.0f);
    std::cerr << "    band delta 125 Hz " << d125 << " dB, 500 Hz " << d500 << " dB\n";
    CHECK_LE (d125, d500 - 3.0f);

    o.only = { "music-punch" };
    DemoResult without;
    CHECK (! makeDemoPack (o, without, error));
    CHECK (error.find ("device-correction") != std::string::npos);
}

TEST_CASE ("CLI demo --a / --b --correction (S07): a side's own --correction is your curve on that side only; demo's own goes to both")
{
    AbTempDir dir ("onoff");
    const std::string song = writeSong (dir, "song.wav", makeSong (1.5));
    const std::string curve = dir.file ("curve.txt");
    writeBytes (curve, curveText (true));

    auto o = pairOptions (song, io::pathToUtf8 (dir.path / "onoff"), "Signature", "Signature --correction \"" + curve + "\"");
    o.format = io::SampleFormat::Float32;
    DemoAbResult r;
    std::string error;
    REQUIRE (makeAbPair (o, r, error));
    CHECK (r.sides[0].options.find ("--correction") == std::string::npos);
    CHECK (r.sides[0].resolved.find ("headphone correction") == std::string::npos);
    CHECK (r.sides[1].options.find ("--correction") != std::string::npos);
    CHECK (r.sides[1].resolved.find ("headphone correction curve.txt  -  8 filters  -  preamp 0.0 dB") != std::string::npos);
    const float d125 = bandAt (r.sides[1].bands, 125.0f) - bandAt (r.sides[0].bands, 125.0f);
    const float d500 = bandAt (r.sides[1].bands, 500.0f) - bandAt (r.sides[0].bands, 500.0f);
    std::cerr << "    B - A: 125 Hz " << d125 << " dB, 500 Hz " << d500 << " dB\n";
    CHECK_LE (d125, d500 - 3.0f);

    // demo --correction: both sides, unless a side names its own.
    o = pairOptions (song, io::pathToUtf8 (dir.path / "both"), "Signature", "Synthwave");
    o.correctionPath = curve;
    REQUIRE (makeAbPair (o, r, error));
    CHECK (r.sides[0].options.find ("--correction") != std::string::npos);
    CHECK (r.sides[1].options.find ("--correction") != std::string::npos);
}
