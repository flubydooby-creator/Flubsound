// Flubsound Pro CLI - `demo --input song.wav --a "<settings>" --b "<settings>"
// [--blind [--seed N]] [--correction file.txt]`: your own A / B pair
// (docs/13 S07).
//
//   * Each side is a `process` settings string (parseSideOptions in
//     CliOptions.h: --preset, --mode, --boost, --macro, --set, --ceiling,
//     --profile, --protection, --smart, --neural, --correction; a bare word
//     names the preset, a bare key=value is a --set). Both sides render your
//     file exactly as `flubsound-cli process -i song.wav -o x.wav <side>`
//     would (renderFile: one strip's chain, latency-compensated, and a
//     correction after it as the app's device correction). A --correction
//     of `demo` itself applies to both sides unless a side names its own.
//   * Loudness: as in the built-in pack (docs/11 E37), only the louder side
//     is turned down to the quieter's integrated loudness (EBU R128), so the
//     two files are matched within 0.01 LU and nothing is raised into
//     clipping. index.txt gives both sides' levels before the match.
//   * Files: "<song> - A.wav" and "<song> - B.wav". With --blind they are
//     "<song> - P.wav" and "<song> - Q.wav" instead, one per side in an order
//     drawn from the seed (--seed N, else a random one), and blind-key.txt
//     says which is which; index.txt then says nothing that maps a file to a
//     side. The same options and seed write the same files, byte for byte.
#pragma once

#include "Analysis.h"
#include "Demo.h"
#include "OfflineRenderer.h"

#include <array>
#include <cstdint>
#include <functional>
#include <string>
#include <vector>

namespace flub::cli
{
struct DemoAbSide
{
    char letter = 'A';          // 'A' (--a) or 'B' (--b)
    std::string typed;          // the settings as typed ("" = the defaults)
    std::string options;        // the same as `process` options (with demo's --correction where it applies)
    std::string resolved;       // the preset, Smart macros and the correction as resolved
    std::string file;           // the written file's name
    LoudnessReport rendered;    // the render, before the loudness match
    float trimDb = 0.0f;        // gain applied before writing (<= 0)
    LoudnessReport report;      // the written file
    std::vector<BandLevel> bands; // the written file (analyze --bands)
    RenderStats stats;          // the chain's readouts over the render
    int latencySamples = 0;     // compensated
};

struct DemoAbResult
{
    std::string programme;      // "your file (song.wav): 44100 Hz, 2 ch, 3.50 s"
    std::array<DemoAbSide, 2> sides; // A, B
    bool matched = false;       // false: a side has no measurable integrated loudness
    bool blind = false;
    uint32_t seed = 0;          // --blind: the seed of the order
    bool sideAFirst = true;     // --blind: side A is in the P file
    std::string indexPath, keyPath; // keyPath: --blind only
    std::vector<std::string> notes;
};

/** --blind's order for a seed: true when side A goes into the P file
    (splitmix64, the same on every compiler and platform). */
bool blindSideAFirst (uint32_t seed) noexcept;

/** Renders, matches and writes the pair into options.outDir (created if
    needed): the two files, index.txt and with --blind blind-key.txt.
    `progress` (optional) receives one line per finished render. Returns
    false with a message on failure. Non-RT, allocates. */
bool makeAbPair (const DemoOptions& options, DemoAbResult& result, std::string& error,
                 const std::function<void (const std::string&)>& progress = {});

/** index.txt and blind-key.txt of a finished pair. */
std::string formatAbIndex (const DemoOptions& options, const DemoAbResult& result);
std::string formatBlindKey (const DemoOptions& options, const DemoAbResult& result);

/** `flubsound-cli demo --a ... --b ...` (runDemo hands over). */
int runAbPair (const DemoOptions& options, bool quiet);
} // namespace flub::cli
