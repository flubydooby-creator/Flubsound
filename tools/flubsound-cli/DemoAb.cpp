#include "DemoAb.h"

#include "CliOptions.h"
#include "Commands.h"

#include "flub/common/Math.h"
#include "flub/io/FilePath.h"
#include "flub/io/WavFile.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <exception>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <random>
#include <system_error>
#include <thread>

namespace flub::cli
{
namespace fs = std::filesystem;

namespace
{
std::string fixed (double v, int decimals, bool sign = false)
{
    char buf[48];
    std::snprintf (buf, sizeof (buf), sign ? "%+.*f" : "%.*f", decimals, v);
    return buf;
}

std::string number (double v)
{
    char buf[32];
    std::snprintf (buf, sizeof (buf), "%g", v);
    return buf;
}

/** Word wrap at `width`, continuation lines indented by `indent`. */
std::string wrap (const std::string& text, size_t indent, size_t width = 100)
{
    std::string out, line;
    size_t pos = 0;
    while (pos < text.size())
    {
        size_t end = text.find (' ', pos);
        if (end == std::string::npos)
            end = text.size();
        const std::string word = text.substr (pos, end - pos);
        if (! line.empty() && indent + line.size() + 1 + word.size() > width)
        {
            out += line + "\n" + std::string (indent, ' ');
            line.clear();
        }
        line += (line.empty() ? "" : " ") + word;
        pos = end + 1;
    }
    return out + line;
}

/** A value for a settings string: quoted when it holds a space or a quote. */
std::string quoted (const std::string& v)
{
    if (v.find_first_of (" \t\"'") == std::string::npos)
        return v;
    return v.find ('"') == std::string::npos ? "\"" + v + "\"" : "'" + v + "'";
}

/** A side's settings as `process` options ("" = the defaults). */
std::string formatOptions (const RenderOptions& r)
{
    using namespace param;
    std::string s;
    auto add = [&s] (const std::string& word) { s += (s.empty() ? "" : " ") + word; };
    if (! r.presetSpec.empty())
        add ("--preset " + quoted (r.presetSpec));
    if (r.mode)
        add (std::string ("--mode ") + (*r.mode == ModeValue::Music ? "music" : "gaming"));
    if (r.boostPercent)
        add ("--boost " + number (static_cast<double> (*r.boostPercent)));
    for (const auto& m : r.macros)
        add ("--macro " + quoted (m.which + "=" + number (static_cast<double> (m.percent))));
    if (! r.sets.empty())
    {
        std::string set = "--set";
        for (const auto& p : r.sets)
            set += " " + quoted (p.key + "=" + p.value);
        add (set);
    }
    if (r.ceilingDb)
        add ("--ceiling " + number (static_cast<double> (*r.ceilingDb)));
    if (r.profile)
        add (std::string ("--profile ")
             + (*r.profile == LatencyProfileValue::Quality    ? "quality"
                : *r.profile == LatencyProfileValue::Balanced ? "balanced"
                                                              : "low-latency"));
    if (r.protection != ProtectionStrength::Off)
        add (std::string ("--protection ") + (r.protection == ProtectionStrength::Normal ? "normal" : "strict"));
    if (r.smart)
        add (std::string ("--smart ") + (*r.smart ? "on" : "off"));
    if (r.neuralVoiceCleanup)
        add ("--neural voice-cleanup");
    if (! r.correctionPath.empty())
        add ("--correction " + quoted (r.correctionPath));
    return s;
}

std::string bandLabel (float hz)
{
    char buf[24];
    if (hz >= 1000.0f)
        std::snprintf (buf, sizeof (buf), "%gk", static_cast<double> (hz) / 1000.0);
    else
        std::snprintf (buf, sizeof (buf), "%g", static_cast<double> (hz));
    return buf;
}

/** "31.5 +0.3  63 +2.1 ... 16k -0.4": b minus a, dB, per octave band. */
std::string formatBandDelta (const std::vector<BandLevel>& a, const std::vector<BandLevel>& b)
{
    std::string s;
    for (size_t i = 0; i < std::min (a.size(), b.size()); ++i)
    {
        const bool measured = a[i].levelDb > kMinusInfDb && b[i].levelDb > kMinusInfDb;
        s += (s.empty() ? "" : "  ") + bandLabel (a[i].centreHz) + " "
             + (measured ? fixed (static_cast<double> (b[i].levelDb) - static_cast<double> (a[i].levelDb), 1, true) : "n/a");
    }
    return s;
}

/** The chain's readouts of one side (the pack's 'Readouts', per side). */
std::string describeReadouts (const RenderStats& st)
{
    std::string s = "limiter GR max " + fixed (st.limiterGrMaxDb, 1) + " dB (mean " + fixed (st.limiterGrMeanDb, 2) + ")";
    if (st.compGrMaxDb < -0.05f || st.compUpwardMaxDb > 0.05f)
        s += ", compressor GR max " + fixed (st.compGrMaxDb, 1) + " dB, upward max " + fixed (st.compUpwardMaxDb, 1) + " dB";
    if (st.clipActivePercent > 0.05f)
        s += ", clipper active " + fixed (st.clipActivePercent, 1) + " %";
    if (st.smoothnessCutMaxDb < -0.05f)
        s += ", Smoothness cut max " + fixed (st.smoothnessCutMaxDb, 1) + " dB";
    if (st.governorScaleMin < 0.99f)
        s += ", governor Boost scale min " + fixed (st.governorScaleMin, 2);
    if (st.autoLevelMinDb < -0.05f || st.autoLevelMaxDb > 0.05f)
        s += ", Auto Level " + fixed (st.autoLevelMinDb, 1) + ".." + fixed (st.autoLevelMaxDb, 1) + " dB";
    return s;
}

std::string levels (const LoudnessReport& r)
{
    return formatDb (r.integratedLufs, 2) + " LUFS, LRA " + fixed (r.loudnessRangeLu, 1) + " LU, true peak " + formatDb (r.truePeakDbtp, 1)
           + " dBTP";
}

uint32_t randomSeed()
{
    std::random_device device;
    const auto ticks = static_cast<uint64_t> (std::chrono::steady_clock::now().time_since_epoch().count());
    const uint32_t s = device() ^ static_cast<uint32_t> (ticks) ^ static_cast<uint32_t> (ticks >> 32);
    return s == 0 ? 1u : s;
}

bool writeText (const fs::path& path, const std::string& text)
{
    std::ofstream file (path, std::ios::binary | std::ios::trunc);
    file.write (text.data(), static_cast<std::streamsize> (text.size()));
    file.close();
    return static_cast<bool> (file);
}
} // namespace

bool blindSideAFirst (uint32_t seed) noexcept
{
    uint64_t z = static_cast<uint64_t> (seed) + 0x9E3779B97F4A7C15ull; // splitmix64
    z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ull;
    z = (z ^ (z >> 27)) * 0x94D049BB133111EBull;
    z ^= z >> 31;
    return (z >> 63) == 0;
}

bool makeAbPair (const DemoOptions& o, DemoAbResult& result, std::string& error, const std::function<void (const std::string&)>& progress)
{
    result = DemoAbResult();
    if (o.input.empty())
    {
        error = "your own pair renders your file: give --input <song.wav>";
        return false;
    }
    io::AudioFileData input;
    if (! io::readWav (o.input, input, error) || ! checkRenderable (input, error))
    {
        error = o.input + ": " + error;
        return false;
    }
    const fs::path inPath = io::pathFromUtf8 (o.input);
    std::string stem = io::pathToUtf8 (inPath.stem());
    if (stem.empty())
        stem = "pair";
    char shape[96];
    std::snprintf (shape, sizeof (shape), ": %.0f Hz, %d ch, %.2f s", input.sampleRate, input.numChannels,
                   static_cast<double> (input.numFrames()) / input.sampleRate);
    result.programme = "your file (" + io::pathToUtf8 (inPath.filename()) + ")" + shape;

    // ---- Both sides resolved up front: a bad setting fails before any work ----
    struct Job
    {
        std::vector<float> values;
        RenderSettings settings;
        RenderResult render;
        std::string error;
        bool ok = false;
    };
    std::array<Job, 2> jobs;
    const RenderOptions* given[2] = { &o.sideA, &o.sideB };
    const std::string* typed[2] = { &o.sideAText, &o.sideBText };
    for (size_t k = 0; k < 2; ++k)
    {
        DemoAbSide& side = result.sides[k];
        Job& job = jobs[k];
        side.letter = k == 0 ? 'A' : 'B';
        side.typed = *typed[k];
        RenderOptions options = *given[k];
        if (options.presetDir.empty())
            options.presetDir = o.presetDir;
        if (options.correctionPath.empty())
            options.correctionPath = o.correctionPath; // demo's own --correction: both sides
        options.blockSize = o.blockSize;
        ResolvedParameters params;
        if (! buildParameters (options, params, error))
        {
            error = std::string ("side ") + side.letter + " (" + (side.typed.empty() ? std::string ("the defaults") : side.typed) + "): " + error;
            return false;
        }
        // What `process` renders with these options: block size, protection,
        // Smart macros, the neural slot, the correction and, with --ceiling,
        // the ceiling check.
        job.settings = makeRenderSettings (options, params);
        job.values = std::move (params.values);

        side.options = formatOptions (options);
        side.resolved = params.presetDescription + (params.smart ? ", Smart macros on" : "");
        if (params.correction)
            side.resolved += ", headphone correction "
                             + describeCorrection (params.correction->name, summariseCorrection (params.correction->curve, input.sampleRate));
        for (const auto& n : params.notes)
            result.notes.push_back (std::string ("side ") + side.letter + ": " + n);
    }

    std::error_code ec;
    const fs::path outDir = io::pathFromUtf8 (o.outDir);
    fs::create_directories (outDir, ec);
    if (! fs::is_directory (outDir, ec))
    {
        error = "cannot create the output folder '" + o.outDir + "'";
        return false;
    }

    // ---- Render both sides (in parallel unless --jobs 1; each has its own chain) ----
    std::mutex progressMutex;
    auto render = [&] (size_t k) {
        Job& job = jobs[k];
        try
        {
            job.ok = renderFile (input, job.values, job.settings, job.render, job.error);
        }
        catch (const std::exception& e)
        {
            job.ok = false;
            job.error = e.what();
        }
        if (progress && job.ok)
        {
            const std::lock_guard<std::mutex> lock (progressMutex);
            const auto& side = result.sides[k];
            progress (std::string ("rendered side ") + side.letter + ": " + (side.options.empty() ? std::string ("the defaults") : side.options));
        }
    };
    bool threaded = false;
    std::thread second;
    if (o.jobs != 1)
    {
        try
        {
            second = std::thread (render, size_t { 1 });
            threaded = true;
        }
        catch (const std::system_error&)
        {
            threaded = false; // render both here
        }
    }
    render (0);
    if (threaded)
        second.join();
    else
        render (1);
    for (size_t k = 0; k < 2; ++k)
        if (! jobs[k].ok)
        {
            error = std::string ("side ") + result.sides[k].letter + ": " + jobs[k].error;
            return false;
        }

    // ---- Match: only the louder side is turned down (docs/11 E37) ----
    for (size_t k = 0; k < 2; ++k)
    {
        result.sides[k].rendered = jobs[k].render.outputReport;
        result.sides[k].stats = jobs[k].render.stats;
        result.sides[k].latencySamples = jobs[k].render.latencySamples;
        for (const auto& n : jobs[k].render.notes)
            result.notes.push_back (std::string ("side ") + result.sides[k].letter + ": " + n);
    }
    const float la = result.sides[0].rendered.integratedLufs, lb = result.sides[1].rendered.integratedLufs;
    result.matched = la > kMinusInfDb && lb > kMinusInfDb;
    if (result.matched)
        (la > lb ? result.sides[0].trimDb : result.sides[1].trimDb) = -std::abs (la - lb);
    else
        result.notes.push_back ("not loudness-matched: a side has no measurable integrated loudness (silence, or shorter than 0.4 s)");

    // ---- Names: A / B, or with --blind P / Q in the seed's order ----
    result.blind = o.blind;
    if (o.blind)
    {
        result.seed = o.seed != 0 ? o.seed : randomSeed();
        result.sideAFirst = blindSideAFirst (result.seed);
        result.sides[0].file = stem + (result.sideAFirst ? " - P.wav" : " - Q.wav");
        result.sides[1].file = stem + (result.sideAFirst ? " - Q.wav" : " - P.wav");
    }
    else
    {
        result.sides[0].file = stem + " - A.wav";
        result.sides[1].file = stem + " - B.wav";
    }

    // ---- Write, read back, measure (as `analyze --bands` reads the files) ----
    // In file order (A, B; or P, Q), so not even the files' times give the
    // blind order away.
    const size_t firstWritten = result.blind && ! result.sideAFirst ? 1 : 0;
    for (const size_t k : { firstWritten, 1 - firstWritten })
    {
        DemoAbSide& side = result.sides[k];
        io::AudioFileData data = std::move (jobs[k].render.output);
        if (side.trimDb < 0.0f)
        {
            const float g = std::pow (10.0f, side.trimDb / 20.0f);
            for (auto& c : data.channels)
                for (float& v : c)
                    v *= g;
        }
        const std::string path = io::pathToUtf8 (outDir / io::pathFromUtf8 (side.file));
        io::AudioFileData written;
        if (! io::writeWav (path, data, o.format, error) || ! io::readWav (path, written, error))
            return false;
        side.report = analyse (written.channels, written.sampleRate);
        side.bands = octaveBands (written.channels, written.sampleRate);
    }

    result.indexPath = io::pathToUtf8 (outDir / "index.txt");
    if (! writeText (outDir / "index.txt", formatAbIndex (o, result)))
    {
        error = "cannot write '" + result.indexPath + "'";
        return false;
    }
    if (o.blind)
    {
        result.keyPath = io::pathToUtf8 (outDir / "blind-key.txt");
        if (! writeText (outDir / "blind-key.txt", formatBlindKey (o, result)))
        {
            error = "cannot write '" + result.keyPath + "'";
            return false;
        }
    }
    return true;
}

std::string formatAbIndex (const DemoOptions& o, const DemoAbResult& r)
{
    const auto& a = r.sides[0];
    const auto& b = r.sides[1];
    std::string s;
    s += "Flubsound A / B pair - your file through two settings, loudness-matched\n";
    s += "========================================================================\n\n";
    s += wrap ("Made by `flubsound-cli demo --input <file> --a <settings> --b <settings>`. Both files are your file through the "
               "Flubsound processing chain, exactly as `flubsound-cli process -i <file> -o out.wav <options>` renders it: once with "
               "side A's settings and once with side B's. A headphone correction runs after the chain as the app's device "
               "correction does; the app's master limiter (-1 dBTP) is not part of the render, so compare the true peaks below. "
               "Play the files in turn, or load both into an ABX player.",
               0)
         + "\n\n";
    s += wrap ("Loudness: only the louder side is turned down to the quieter's integrated loudness (EBU R128), so neither side wins "
               "by level and nothing is raised into clipping. Judge over a whole chorus, not the first seconds.",
               0)
         + "\n\n";
    s += "Programme  : " + wrap (r.programme, 13) + "\n";
    for (const auto* side : { &a, &b })
    {
        s += std::string ("Side ") + side->letter + "     : " + wrap (side->typed.empty() ? std::string ("\"\" (the defaults)") : side->typed, 13)
             + "\n";
        s += "             " + wrap ("as process options: " + (side->options.empty() ? std::string ("none (the defaults)") : side->options), 13)
             + "\n";
        s += "             " + wrap ("resolved: " + side->resolved, 13) + "\n";
    }
    s += "Rendered   : " + wrap ("before the match: A " + levels (a.rendered) + " | B " + levels (b.rendered), 13) + "\n";
    if (! r.matched)
        s += "Level      : not matched (a side has no measurable integrated loudness)\n";
    else
    {
        const double diff = static_cast<double> (b.rendered.integratedLufs) - static_cast<double> (a.rendered.integratedLufs);
        const char* louder = a.trimDb < 0.0f ? "A" : "B";
        const double trim = -static_cast<double> (std::min (a.trimDb, b.trimDb));
        s += "Level      : " + wrap ("B rendered " + fixed (diff, 2, true) + " LU re A; "
                                     + (trim > 0.0 ? std::string ("side ") + louder + " turned down " + fixed (trim, 2) + " dB"
                                                   : std::string ("both sides rendered equally loud")),
                                     13)
             + "\n";
    }
    if (r.blind)
    {
        // Nothing here may depend on the order: the level is the match's
        // target (the quieter side's) and the files' measured difference.
        const std::string p = r.sideAFirst ? a.file : b.file, q = r.sideAFirst ? b.file : a.file;
        s += "Files      : " + wrap (p + " | " + q + " - blind: one is side A, the other side B, in an order drawn from a seed. "
                                     "Which is which is in blind-key.txt: open it only after judging.",
                                     13)
             + "\n";
        if (r.matched)
            s += "Loudness   : "
                 + wrap ("both files " + formatDb (std::min (a.rendered.integratedLufs, b.rendered.integratedLufs), 2)
                             + " LUFS (the quieter side's level); as written they differ by "
                             + fixed (std::abs (static_cast<double> (a.report.integratedLufs) - static_cast<double> (b.report.integratedLufs)), 3)
                             + " LU",
                         13)
                 + "\n";
    }
    else
    {
        s += "Files      : " + a.file + " | " + b.file + "\n";
        s += "Loudness   : " + wrap ("A " + levels (a.report) + " | B " + levels (b.report) + " (the files as written)", 13) + "\n";
    }
    s += "Band delta : B - A: " + formatBandDelta (a.bands, b.bands) + "\n";
    s += "Readouts   : " + wrap ("A: " + describeReadouts (a.stats) + " | B: " + describeReadouts (b.stats), 13) + "\n";
    s += "Latency    : " + wrap ("A " + std::to_string (a.latencySamples) + " samples, B " + std::to_string (b.latencySamples)
                                 + " samples, compensated: both files line up with your file sample for sample",
                                 13)
         + "\n";
    s += std::string ("Format     : ") + sampleFormatName (o.format) + (o.format == io::SampleFormat::Float32 ? "" : " (TPDF dithered)") + "\n";
    for (const auto& n : r.notes)
        s += "Note       : " + wrap (n, 13) + "\n";
    return s;
}

std::string formatBlindKey (const DemoOptions&, const DemoAbResult& r)
{
    std::string s;
    s += "Flubsound blind A / B - the key (open it only after judging)\n";
    s += "============================================================\n\n";
    s += "Seed       : " + std::to_string (r.seed) + " (`--blind --seed " + std::to_string (r.seed) + "` with the same options writes the same files)\n";
    const size_t first = r.sideAFirst ? 0 : 1;
    for (const size_t k : { first, 1 - first })
    {
        const auto& side = r.sides[k];
        s += side.file + "\n";
        s += std::string ("  = side ") + side.letter + ": " + wrap (side.typed.empty() ? std::string ("\"\" (the defaults)") : side.typed, 4) + "\n";
        s += "    " + wrap ("as process options: " + (side.options.empty() ? std::string ("none (the defaults)") : side.options), 4) + "\n";
        s += "    " + wrap ((side.trimDb < 0.0f ? "turned down " + fixed (-side.trimDb, 2) + " dB" : std::string ("not turned down")) + "; the file "
                            + levels (side.report),
                            4)
             + "\n";
    }
    return s;
}

int runAbPair (const DemoOptions& options, bool quiet)
{
    std::mutex printMutex;
    auto progress = [&] (const std::string& line) {
        if (quiet)
            return;
        const std::lock_guard<std::mutex> lock (printMutex);
        std::printf ("  %s\n", line.c_str());
        std::fflush (stdout);
    };
    if (! quiet)
        std::printf ("Rendering your A / B pair into %s ...\n", options.outDir.c_str());

    DemoAbResult result;
    std::string error;
    if (! makeAbPair (options, result, error, progress))
    {
        std::fprintf (stderr, "error: %s\n", error.c_str());
        return kExitFailure;
    }
    const std::string prefix = "warning: ";
    for (const auto& n : result.notes)
        if (n.find (prefix) != std::string::npos)
            std::fprintf (stderr, "note: %s\n", n.c_str());
    if (! quiet)
    {
        if (result.blind)
            std::printf ("Wrote %s and %s (blind, seed %u), %s and %s\n", result.sides[result.sideAFirst ? 0 : 1].file.c_str(),
                         result.sides[result.sideAFirst ? 1 : 0].file.c_str(), static_cast<unsigned> (result.seed), result.indexPath.c_str(),
                         result.keyPath.c_str());
        else
            std::printf ("Wrote %s and %s, %s\n", result.sides[0].file.c_str(), result.sides[1].file.c_str(), result.indexPath.c_str());
        const double la = result.sides[0].report.integratedLufs, lb = result.sides[1].report.integratedLufs;
        if (result.matched && result.blind) // nothing that depends on the order
            std::printf ("Matched: both files %.2f LUFS (they differ by %.3f LU)\n", std::min (la, lb), std::abs (la - lb));
        else if (result.matched)
            std::printf ("Matched: A %.2f LUFS, B %.2f LUFS (they differ by %.3f LU)\n", la, lb, std::abs (la - lb));
    }
    return kExitOk;
}
} // namespace flub::cli
