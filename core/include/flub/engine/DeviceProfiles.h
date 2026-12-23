// Flubsound Pro - output-device (headset) profiles.
//
// Compatibility with a headset never depends on this file. Flubsound
// processes audio before the operating system hands it to ANY standard
// output device (analog jack, USB Audio Class device, 2.4 GHz USB dongle,
// Bluetooth A2DP/HFP). What profiles add is device-aware *advice and safety*:
//
//   * a true-peak ceiling cap per connection type (Bluetooth codecs overshoot:
//     -2 dBTP for A2DP, -3 dBTP for narrowband hands-free),
//   * warnings about stacking with on-board headset DSP (e.g. Turtle Beach
//     Superhuman Hearing, bass boost, virtual surround) and with the vendor's
//     control software,
//   * routing advice for headsets that expose separate Game / Chat endpoints,
//   * suggested factory presets.
//
// Profiles live in presets/devices/device-profiles.json (versioned, vendor
// neutral format). Matching is by case-insensitive tokens in the endpoint
// name (ordinary words only with a vendor or headset word, docs/11 E16:
// Database::match); the connection type comes from the platform layer when it can tell
// (Windows: the endpoint's device enumerator; macOS: the Core Audio transport
// type; Linux reports Unknown - PipeWire's device.bus is not queried) and
// otherwise from name/format heuristics (detectConnection()). Pure C++, no
// allocation after load(); not for the audio thread.
#pragma once

#include "flub/io/Json.h"

#include <cstdint>
#include <limits>
#include <string>
#include <vector>

namespace flub::device
{
enum class Connection : uint8_t
{
    Unknown = 0,
    Analog,             // 3.5 mm / onboard codec
    Usb,                // USB Audio Class (wired USB, or a 2.4 GHz wireless dongle)
    Bluetooth,          // A2DP (stereo, lossy codec)
    BluetoothHandsFree  // HFP/HSP (mono, 8 / 16 / 32 kHz while the mic is open)
};

/** Highest sample rate of a Bluetooth voice (hands-free) link: 8 kHz CVSD,
    16 kHz mSBC / LC3-WB, 32 kHz LC3-SWB. A Bluetooth endpoint at or below it
    is hands-free, and so is any mono endpoint at or below it. */
constexpr double kHandsFreeMaxRate = 32000.0;

const char* toString (Connection c) noexcept;
Connection connectionFromString (const std::string& s) noexcept;

/** A headset's sensitivity, for HearingGuard's listening-level estimate
    (docs/11 E32 (c)). Either the level a 0 dBFS sine plays at full endpoint
    volume (what a USB or wireless headset's own DAC and amplifier give; a
    coupler measurement), or a passive driver's dB SPL / mW with its
    impedance, which needs the source's output voltage as well
    (splAtFullScale). NaN = not known, the default: the guard is then off.
    JSON: "sensitivity": {"dbSplAtFullScale": 108} or {"dbSplPerMw": 104,
    "impedanceOhm": 32}, with an optional "source" ("manufacturer", "lab"). */
struct Sensitivity
{
    float dbSplAtFullScale = std::numeric_limits<float>::quiet_NaN();
    float dbSplPerMw = std::numeric_limits<float>::quiet_NaN();
    float impedanceOhm = std::numeric_limits<float>::quiet_NaN();
    std::string source;
};

/** dB SPL of a 0 dBFS sine at full endpoint volume, NaN when unknown:
    dbSplAtFullScale when given, else dbSplPerMw + 10 log10 (1000 V^2 / Z)
    with V = sourceVrmsAtFullScale (the output's RMS voltage for a 0 dBFS
    sine at full volume; NaN = not known, and then neither is the level). */
float splAtFullScale (const Sensitivity& s, float sourceVrmsAtFullScale = std::numeric_limits<float>::quiet_NaN()) noexcept;

/** docs/13 S01: where a published headphone correction for one model of a
    profile's family can be found. A pointer only: Flubsound ships no curve
    and opens nothing; the app shows these strings as plain, selectable text
    (Settings > Correction, the device banner) while the output has no
    correction of its own (EngineController::getPublishedCorrection). JSON,
    per profile: "publishedCorrections": [{"model": ..., "matchAny": [...],
    "file": ..., "source": ..., "target": ..., "locations": [...],
    "headsetMode": ...}]; an entry without a model or tokens is skipped. */
struct PublishedCorrection
{
    std::string model;                  // "Turtle Beach Stealth 600 Gen 3"
    std::vector<std::string> matchAny;  // normalised model tokens; any one in the endpoint name selects it
    std::string file;                   // the file to get ("Turtle Beach Stealth 600 Gen 3 ParametricEQ.txt")
    std::string source;                 // "AutoEq results > Rtings > Bruel & Kjaer 5128 over-ear"
    std::string target;                 // "Harman over-ear target, 48000 Hz"
    std::vector<std::string> locations; // plain text, never opened ("github.com/jaakkopasanen/AutoEq")
    std::string headsetMode;            // the mode the measurement assumes ("Set the headset to its default EQ ...")

    bool operator== (const PublishedCorrection&) const = default;
};

struct Profile
{
    std::string id;          // "turtle-beach-stealth"
    std::string vendor;      // "Turtle Beach"
    std::string family;      // "Stealth"
    std::string displayName; // "Turtle Beach Stealth series"
    std::vector<std::string> matchAny; // normalised tokens; any one matching selects the profile
    std::vector<std::string> exclude;  // tokens that veto the profile
    // docs/11 E16: the matchAny tokens flagged "generic" (ordinary words such
    // as "atlas", "stealth", "recon", "pdp"), which count only next to one of
    // vendorWords or a headset-class word (Database::match).
    std::vector<std::string> generic;
    std::vector<std::string> vendorWords; // normalised: "turtle beach", ...
    int specificity = 1;                // higher wins (family > vendor-generic)

    Connection typicalConnection = Connection::Unknown;
    float ceilingDbTp = 0.0f;          // extra cap (0 = none beyond the connection cap)
    bool onboardDsp = false;            // headset/software can apply its own EQ / enhancement
    bool onboardVirtualSurround = false;
    bool mayExposeGameChat = false;     // may present separate Game and Chat endpoints
    std::string musicPreset, gamingPreset;
    std::vector<std::string> notes;
    Sensitivity sensitivity;            // docs/11 E32 (c); unknown unless the file gives one
    std::vector<PublishedCorrection> publishedCorrections; // docs/13 S01, per model of the family
    bool labVerified = false;           // validated on real hardware in the device lab
};

struct Match
{
    const Profile* profile = nullptr; // nullptr = generic device
    Connection connection = Connection::Unknown;
    int score = 0;
};

struct Advice
{
    float ceilingDbTp = -1.0f;         // apply as a cap (min with the user's ceiling)
    bool narrowband = false;            // <= 24 kHz sample rate (hands-free / speech modes)
    std::string suggestedPreset;        // for the current mode, may be empty
    std::vector<std::string> messages;  // user-facing guidance, most important first
};

/** Lower-case, non-alphanumerics collapsed to single spaces, trimmed. */
std::string normalise (const std::string& s);

/** Best-effort connection detection when the platform cannot tell (or to
    refine a Bluetooth hint into hands-free by the format). Evidence, in
    order: the platform hint; hands-free names ("Hands-Free", BlueZ "head
    unit", HFP / HSP); a mono format at a voice-link rate; Bluetooth names
    ("Bluetooth", "BT", BlueZ, A2DP); USB names ("USB", "dongle",
    "transmitter" - not "wireless"); onboard analog names. Any of these beats
    a matched profile's typicalConnection (Database::match). */
Connection detectConnection (const std::string& endpointName, double sampleRate, int outputChannels, Connection platformHint = Connection::Unknown);

/** The shipped profile database: presets/devices/device-profiles.json as a
    string literal in the committed, generated DeviceProfilesData.cpp. Edit
    the JSON, then regenerate with tools/scripts/embed-device-profiles.py
    (the build does not; test_device_profiles.cpp fails if the copy drifts). */
const char* builtInProfilesJson() noexcept;

class Database
{
public:
    bool load (const json::Value& root, std::string& error);
    bool loadFile (const std::string& path, std::string& error);
    /** Loads the embedded, shipped database. */
    bool loadBuiltIn (std::string& error);

    const std::vector<Profile>& profiles() const noexcept { return entries; }

    /** The highest-scoring profile (specificity * 1000 + the longest
        counted token), or none. A generic token (docs/11 E16) counts only
        when the name also holds one of the profile's vendorWords or one of
        the headset-class words, holds none of the speaker-class words
        (speaker, ceiling, soundbar, monitor, TV, HDMI, ...), and holds none
        of the other vendors' words unless it holds the profile's own:
        "Atlas Sound Ceiling Speaker" and "Headphones (Jabra Elite Pro)" match
        nothing, "Headphones (Atlas)" and "Turtle Beach Stealth" do. */
    Match match (const std::string& endpointName, double sampleRate, int outputChannels,
                 Connection platformHint = Connection::Unknown) const;

    /** The file's headsetWords / speakerWords / otherVendorWords, normalised. */
    const std::vector<std::string>& headsetWords() const noexcept { return headsetClass; }
    const std::vector<std::string>& speakerWords() const noexcept { return speakerClass; }
    const std::vector<std::string>& otherVendorWords() const noexcept { return otherVendors; }

private:
    std::vector<Profile> entries;
    std::vector<std::string> headsetClass, speakerClass, otherVendors;
};

/** Connection- and profile-specific safety caps and guidance. gamingMode
    selects the preset suggestion. */
Advice adviceFor (const Match& m, double sampleRate, bool gamingMode);

/** docs/13 S01: the matched profile's published correction whose model
    token is in `endpointName` (whole words, like matchAny); nullptr for no
    profile, no such model, or a Bluetooth hands-free link (narrowband
    speech audio, not the measured headphone sound). */
const PublishedCorrection* publishedCorrectionFor (const Match& m, const std::string& endpointName);
} // namespace flub::device
