// Flubsound Pro CLI - command-line model, parsing and parameter resolution.
//
// Parsing is strict: unknown options, options that do not belong to the
// command, malformed numbers and out-of-range values are usage errors
// (exit code 2) with a message that says what was expected.
//
// Parameter precedence (later wins):
//   defaults -> --preset -> --mode -> --boost / --macro / --profile /
//   --ceiling -> --set key=value
// "Bypass All" is application state, never preset state (same rule as the
// app's PresetManager): a preset cannot bypass a render, only --set bypass=on.
#pragma once

#include "CorrectionFile.h"

#include "flub/engine/Parameters.h"
#include "flub/engine/Protection.h"
#include "flub/io/WavFile.h"

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace flub::cli
{
enum class Command
{
    None,
    Process,
    Batch,
    Analyze,
    Quality,
    Soak,
    Params,
    Presets,
    Demo,
    Help,
    Version
};

struct MacroSetting
{
    std::string which; // "1".."5" or a macro name of the active mode ("punch", "footsteps", ...)
    float percent = 0.0f;
};

struct ParamSetting
{
    std::string key, value;
};

struct RenderOptions
{
    std::string presetSpec; // file path or factory preset name
    std::string presetDir;  // explicit factory preset folder
    std::optional<param::ModeValue> mode;
    std::optional<float> boostPercent;
    std::vector<MacroSetting> macros;
    std::vector<ParamSetting> sets;
    std::optional<float> targetLufs;
    std::optional<float> ceilingDb;
    std::optional<param::LatencyProfileValue> profile;
    // SafetyGovernor reach (--protection): a host setting of the chain, not
    // a parameter (ProcessingChain::setProtectionStrength); Off like the app.
    ProtectionStrength protection = ProtectionStrength::Off;
    // Smart macros (--smart, docs/11 E34): a host setting of the chain like
    // protection; unset = the preset's own "smart" flag.
    std::optional<bool> smart;
    // Neural voice cleanup (--neural voice-cleanup, docs/03 §16): the
    // experimental model in the chain's neural slot, offline. process / batch.
    bool neuralVoiceCleanup = false;
    // A headphone / speaker correction file (--correction, docs/13 S07):
    // AutoEQ / Equalizer APO ParametricEQ.txt, run after the chain as the
    // app's device correction (CorrectionFile.h). process / batch / demo.
    std::string correctionPath;
    io::SampleFormat format = io::SampleFormat::Float32;
    int blockSize = 512;
};

struct CliOptions
{
    Command command = Command::None;
    std::string commandName;  // as typed
    std::string helpTopic;    // `help <command>` / `<command> --help`
    std::string input, output;
    std::string dir;          // `presets --dir`
    bool json = false;
    bool quiet = false;
    bool recursive = false;   // `batch --recursive`
    bool bands = false;       // `process` / `analyze --bands`: octave-band levels
    int jobs = 0;             // `batch --jobs` (0 = hardware concurrency)
    double rate = 48000.0;    // `quality --rate`: sample rate of the hygiene family; `soak --rate`
    // `analyze --events / --event-band / --glitches` (docs/11 E60, E53)
    bool events = false;      // scene events (with --bands: per octave band, and level tracks)
    double eventBandHz = 0.0; // the events list in one band (0 = full band)
    bool glitches = false;    // discontinuity detector
    bool bandCheck = false;   // `analyze --glitches` / `soak --band-check`: the detector's broadband check (off by default, docs/11 E53)
    bool spatial = false;     // `analyze --spatial`: IACC / DRR / diffuse field of binaural impulses (docs/11 E60)
    bool focusIld = false;    // `analyze --focus-ild`: ILD through the positional focus off / 50 / 100 % (docs/11 E24)
    bool stages = false;      // `quality --stages`: each stage's own reading (SteadyQuality.h, docs/13 S10)
    // `soak` (docs/11 E53)
    double soakSeconds = 600.0;
    uint32_t seed = 1;
    std::string automation = "user"; // off | user | all
    double intervalMs = 250.0;
    // `demo` (Demo.h): --seconds (built-in programme length), and whether
    // --format was given (the pack defaults to pcm24, not f32)
    double demoSeconds = 10.0;
    bool demoFormatSet = false;
    std::vector<std::string> demoOnly; // `demo --only`: pair names to render (empty = every pair)
    // `demo --a "<settings>" --b "<settings>" [--blind [--seed N]]` (docs/13
    // S07): your own pair. Each side is a `process` settings string as typed,
    // parsed into demoSideA / demoSideB (parseSideOptions).
    std::optional<std::string> demoA, demoB;
    RenderOptions demoSideA, demoSideB;
    bool demoBlind = false;
    bool seedSet = false;     // --seed was given (`soak`, `demo --blind`)
    bool demoSecondsSet = false; // `demo --seconds` was given (refused with --a / --b)
    RenderOptions render;
};

/** args excludes argv[0]. Returns false with a usage error message. */
bool parseCommandLine (const std::vector<std::string>& args, CliOptions& out, std::string& error);

/** One side of `demo --a / --b` (docs/13 S07): the settings options of
    `process` - --preset, --mode, --boost, --macro, --set, --ceiling,
    --profile, --protection, --smart, --neural, --correction - in one string,
    words separated by spaces, "..." or '...' quoting a value with spaces.
    Shorthand: a bare key=value word is a --set, other bare words name the
    preset ("Late Night boost=60%" = --preset "Late Night" --set boost=60%).
    An empty string, or the word "defaults", is the defaults. Returns false
    with a usage error. */
bool parseSideOptions (const std::string& text, RenderOptions& out, std::string& error);

struct ResolvedParameters
{
    std::vector<float> values;      // param::kNumParams base values for the store
    std::string presetDescription;  // "defaults", "factory preset 'X' (...)", ...
    bool smart = false;             // Smart macros: --smart, else the preset's "smart" flag (docs/11 E34)
    std::optional<CorrectionFile> correction; // --correction, read and parsed (docs/13 S07)
    std::vector<std::string> notes; // informational adjustments worth printing
};

/** Builds the base parameter table for a render (resolves the preset once;
    batch jobs copy the result). Returns false with a message on failure. */
bool buildParameters (const RenderOptions& options, ResolvedParameters& out, std::string& error);

/** Parses a --set value for parameter `id`: numbers (optionally with the
    parameter's unit, "k" / "kHz" for frequencies, "%" for percent values),
    choice labels or indices, and on/off/true/false/yes/no/1/0 for toggles.
    Out-of-range values are errors (not silently clamped). */
bool parseParameterValue (int id, const std::string& text, float& value, std::string& error);

/** Display form of a stored value ("-3.5 dB", "60 %", "Gaming", "on"). */
std::string formatParameterValue (int id, float value);

/** Short unit label ("dB", "Hz", "%", ...). */
const char* unitLabel (param::Unit unit) noexcept;
} // namespace flub::cli
