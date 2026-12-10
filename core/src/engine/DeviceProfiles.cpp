#include "flub/engine/DeviceProfiles.h"

#include "flub/io/FilePath.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <fstream>
#include <sstream>

namespace flub::device
{
const char* toString (Connection c) noexcept
{
    switch (c)
    {
        case Connection::Analog: return "analog";
        case Connection::Usb: return "usb";
        case Connection::Bluetooth: return "bluetooth";
        case Connection::BluetoothHandsFree: return "bluetooth-hands-free";
        case Connection::Unknown: break;
    }
    return "unknown";
}

Connection connectionFromString (const std::string& s) noexcept
{
    if (s == "analog") return Connection::Analog;
    if (s == "usb" || s == "wireless" || s == "2.4ghz") return Connection::Usb;
    if (s == "bluetooth") return Connection::Bluetooth;
    if (s == "bluetooth-hands-free") return Connection::BluetoothHandsFree;
    return Connection::Unknown;
}

std::string normalise (const std::string& s)
{
    std::string out;
    out.reserve (s.size());
    bool pendingSpace = false;
    for (unsigned char ch : s)
    {
        if (std::isalnum (ch))
        {
            if (pendingSpace && ! out.empty())
                out.push_back (' ');
            pendingSpace = false;
            out.push_back (static_cast<char> (std::tolower (ch)));
        }
        else
        {
            pendingSpace = true;
        }
    }
    return out;
}

namespace
{
/** Whole-word (token sequence) containment on normalised strings. */
bool containsToken (const std::string& haystack, const std::string& token)
{
    if (token.empty())
        return false;
    const std::string h = " " + haystack + " ";
    return h.find (" " + token + " ") != std::string::npos;
}

bool containsAny (const std::string& haystack, const std::vector<std::string>& tokens)
{
    return std::any_of (tokens.begin(), tokens.end(), [&] (const std::string& t) { return containsToken (haystack, t); });
}

/** The strings of a JSON array, normalised; empty ones and non-strings left out. */
std::vector<std::string> normalisedWords (const json::Value& array)
{
    std::vector<std::string> out;
    for (const auto& t : array.asArray())
        if (std::string w = normalise (t.asString()); ! w.empty())
            out.push_back (std::move (w));
    return out;
}
} // namespace

Connection detectConnection (const std::string& endpointName, double sampleRate, int outputChannels, Connection platformHint)
{
    // Bluetooth voice links run at 8 kHz (CVSD), 16 kHz (mSBC, LC3-WB) or
    // 32 kHz (LC3-SWB); A2DP runs at 44.1 / 48 kHz.
    const bool speechRate = sampleRate > 0.0 && sampleRate <= kHandsFreeMaxRate;
    if (platformHint != Connection::Unknown)
    {
        // A Bluetooth endpoint at a voice-link rate is the hands-free profile.
        if (platformHint == Connection::Bluetooth && speechRate)
            return Connection::BluetoothHandsFree;
        return platformHint;
    }

    // Name evidence: Windows ("... Hands-Free AG Audio"), PipeWire / BlueZ
    // node names ("bluez_output.<address>.a2dp-sink", "... headset-head-unit").
    const std::string n = normalise (endpointName);
    if (containsToken (n, "hands free") || containsToken (n, "handsfree") || containsToken (n, "head unit")
        || containsToken (n, "hfp") || containsToken (n, "hsp"))
        return Connection::BluetoothHandsFree;
    if (speechRate && outputChannels <= 1)
        return Connection::BluetoothHandsFree; // speech-rate mono: voice profile
    if (containsToken (n, "bluetooth") || containsToken (n, "bt") || containsToken (n, "bluez") || containsToken (n, "a2dp"))
        return Connection::Bluetooth;
    // "wireless" is not evidence: a 2.4 GHz dongle and a Bluetooth link are
    // both wireless (the matched profile's typical connection decides).
    if (containsToken (n, "usb") || containsToken (n, "dongle") || containsToken (n, "transmitter"))
        return Connection::Usb;
    if (containsToken (n, "realtek") || containsToken (n, "high definition audio") || containsToken (n, "line out"))
        return Connection::Analog;
    return Connection::Unknown;
}

float splAtFullScale (const Sensitivity& s, float sourceVrmsAtFullScale) noexcept
{
    if (std::isfinite (s.dbSplAtFullScale))
        return s.dbSplAtFullScale;
    if (std::isfinite (s.dbSplPerMw) && std::isfinite (s.impedanceOhm) && s.impedanceOhm > 0.0f
        && std::isfinite (sourceVrmsAtFullScale) && sourceVrmsAtFullScale > 0.0f)
    {
        const double milliwatts = 1000.0 * static_cast<double> (sourceVrmsAtFullScale) * static_cast<double> (sourceVrmsAtFullScale)
                                  / static_cast<double> (s.impedanceOhm);
        return static_cast<float> (static_cast<double> (s.dbSplPerMw) + 10.0 * std::log10 (milliwatts));
    }
    return std::numeric_limits<float>::quiet_NaN();
}

bool Database::load (const json::Value& root, std::string& error)
{
    if (root["format"].asString() != "flubsound-device-profiles")
    {
        error = "not a flubsound device profile file";
        return false;
    }
    if (root["version"].asNumber (0.0) > 1.0)
    {
        error = "device profile file is from a newer Flubsound version";
        return false;
    }

    std::vector<Profile> loaded;
    for (const auto& v : root["profiles"].asArray())
    {
        Profile p;
        p.id = v["id"].asString();
        p.vendor = v["vendor"].asString();
        p.family = v["family"].asString();
        p.displayName = v["displayName"].asString();
        // A token is a string, or {"token": ..., "generic": true} (docs/11 E16).
        for (const auto& t : v["matchAny"].asArray())
        {
            const std::string token = normalise (t.isObject() ? t["token"].asString() : t.asString());
            if (token.empty())
                continue;
            p.matchAny.push_back (token);
            if (t.isObject() && t["generic"].asBool (false))
                p.generic.push_back (token);
        }
        p.exclude = normalisedWords (v["exclude"]);
        p.vendorWords = normalisedWords (v["vendorWords"]);
        // Clamped before the casts (a user file may hold any number; found by
        // tests/fuzz/fuzz_state): out-of-range double -> int / float is UB, and
        // match() scores specificity * 1000 in an int. Shipped values are 1..3
        // and -3..0 dBTP; the maximizer ceiling ends at -12 dBTP.
        p.specificity = static_cast<int> (std::clamp (v["specificity"].asNumber (1.0), -1000.0, 1000.0));
        p.typicalConnection = connectionFromString (v["typicalConnection"].asString());
        p.ceilingDbTp = static_cast<float> (std::clamp (v["ceilingDbTp"].asNumber (0.0), -12.0, 0.0));
        p.onboardDsp = v["onboardDsp"].asBool (false);
        p.onboardVirtualSurround = v["onboardVirtualSurround"].asBool (false);
        p.mayExposeGameChat = v["mayExposeGameChat"].asBool (false);
        p.musicPreset = v["musicPreset"].asString();
        p.gamingPreset = v["gamingPreset"].asString();
        for (const auto& t : v["notes"].asArray())
            if (t.isString())
                p.notes.push_back (t.asString());
        p.labVerified = v["labVerified"].asBool (false);
        // docs/11 E32 (c): anything but a number in range is "not known".
        if (const auto& sv = v["sensitivity"]; sv.isObject())
        {
            const auto figure = [&sv] (const char* key, double lo, double hi) {
                const auto& f = sv[key];
                return f.isNumber() && f.asNumber() >= lo && f.asNumber() <= hi ? static_cast<float> (f.asNumber())
                                                                                  : std::numeric_limits<float>::quiet_NaN();
            };
            p.sensitivity.dbSplAtFullScale = figure ("dbSplAtFullScale", 60.0, 150.0);
            p.sensitivity.dbSplPerMw = figure ("dbSplPerMw", 60.0, 140.0);
            p.sensitivity.impedanceOhm = figure ("impedanceOhm", 1.0, 100000.0);
            p.sensitivity.source = sv["source"].asString();
        }
        // docs/13 S01: pointers to published corrections, per model.
        for (const auto& c : v["publishedCorrections"].asArray())
        {
            PublishedCorrection pc;
            pc.model = c["model"].asString();
            pc.matchAny = normalisedWords (c["matchAny"]);
            pc.file = c["file"].asString();
            pc.source = c["source"].asString();
            pc.target = c["target"].asString();
            for (const auto& l : c["locations"].asArray())
                if (l.isString() && ! l.asString().empty())
                    pc.locations.push_back (l.asString());
            pc.headsetMode = c["headsetMode"].asString();
            if (! pc.model.empty() && ! pc.matchAny.empty())
                p.publishedCorrections.push_back (std::move (pc));
        }

        if (p.id.empty() || p.matchAny.empty())
        {
            error = "profile without id or matchAny tokens";
            return false;
        }
        loaded.push_back (std::move (p));
    }
    entries = std::move (loaded);
    headsetClass = normalisedWords (root["headsetWords"]);
    speakerClass = normalisedWords (root["speakerWords"]);
    otherVendors = normalisedWords (root["otherVendorWords"]);
    return true;
}

bool Database::loadFile (const std::string& path, std::string& error)
{
    std::ifstream f (io::pathFromUtf8 (path), std::ios::binary);
    if (! f)
    {
        error = "cannot open " + path;
        return false;
    }
    std::stringstream ss;
    ss << f.rdbuf();
    json::Value v;
    if (! json::parse (ss.str(), v, error))
        return false;
    return load (v, error);
}

bool Database::loadBuiltIn (std::string& error)
{
    json::Value v;
    if (! json::parse (builtInProfilesJson(), v, error))
        return false;
    return load (v, error);
}

Match Database::match (const std::string& endpointName, double sampleRate, int outputChannels, Connection platformHint) const
{
    Match best;
    best.connection = detectConnection (endpointName, sampleRate, outputChannels, platformHint);
    const std::string n = normalise (endpointName);

    // Generic tokens (docs/11 E16): an ordinary word ("atlas", "stealth")
    // needs a vendor or headset-class word beside it and no speaker-class
    // word ("Atlas Sound Ceiling Speaker"); another vendor's name vetoes it
    // unless the profile's own vendor is named too ("Jabra Elite Pro").
    const bool headsetWord = containsAny (n, headsetClass);
    const bool speakerWord = containsAny (n, speakerClass);
    const bool otherVendor = containsAny (n, otherVendors);

    for (const auto& p : entries)
    {
        if (containsAny (n, p.exclude))
            continue;
        const bool ownVendor = containsAny (n, p.vendorWords);
        const bool genericCounts = ! speakerWord && (ownVendor || (headsetWord && ! otherVendor));
        int longest = 0;
        for (const auto& t : p.matchAny)
            if (containsToken (n, t) && (genericCounts || std::find (p.generic.begin(), p.generic.end(), t) == p.generic.end()))
                longest = std::max (longest, static_cast<int> (t.size()));
        if (longest == 0)
            continue;
        const int score = p.specificity * 1000 + longest;
        if (score > best.score)
        {
            best.profile = &p;
            best.score = score;
        }
    }

    if (best.connection == Connection::Unknown && best.profile != nullptr)
        best.connection = best.profile->typicalConnection;
    return best;
}

Advice adviceFor (const Match& m, double sampleRate, bool gamingMode)
{
    Advice a;
    a.narrowband = sampleRate > 0.0 && sampleRate <= 24000.0;

    switch (m.connection)
    {
        case Connection::Bluetooth:
            a.ceilingDbTp = -2.0f;
            a.messages.push_back ("Bluetooth output: the lossy codec can overshoot peaks, so the output ceiling is capped at -2 dBTP. "
                                  "Bluetooth adds its own ~100-300 ms of latency; for competitive play use the USB / 2.4 GHz dongle or a cable.");
            break;
        case Connection::BluetoothHandsFree:
            a.ceilingDbTp = -3.0f;
            a.messages.push_back ("The headset is in Bluetooth hands-free mode (microphone open): audio is mono and limited to speech bandwidth. "
                                  "For full-quality game and music audio, use the stereo (A2DP) endpoint or the headset's USB / 2.4 GHz connection, "
                                  "and a separate microphone path if possible.");
            break;
        case Connection::Usb:
        case Connection::Analog:
        case Connection::Unknown:
            break;
    }

    if (a.narrowband && m.connection != Connection::BluetoothHandsFree)
        a.messages.push_back ("The output runs at a low sample rate; Flubsound adapts automatically (the air exciter is disabled below 42 kHz), "
                              "but 48 kHz gives the best quality if the device supports it.");

    if (const Profile* p = m.profile)
    {
        if (p->ceilingDbTp < 0.0f)
            a.ceilingDbTp = std::min (a.ceilingDbTp, p->ceilingDbTp);
        if (p->onboardDsp)
            a.messages.push_back ("This headset (or its companion software) can apply its own EQ and enhancement. Use its flat / default "
                                  "sound setting while Flubsound is active, so the two do not stack.");
        if (p->onboardVirtualSurround)
            a.messages.push_back ("Turn off the headset's own virtual surround (and Windows Sonic / other spatial sound) when using "
                                  "Flubsound's Headphone Virtualizer: two HRTF stages in series sound muffled and distant.");
        if (p->mayExposeGameChat)
            a.messages.push_back ("If the headset shows separate 'Game' and 'Chat' outputs, send Flubsound's output to the Game output and leave "
                                  "voice chat apps on the Chat output, so the headset's game/chat balance control keeps working.");
        for (const auto& note : p->notes)
            a.messages.push_back (note);
        a.suggestedPreset = gamingMode ? p->gamingPreset : p->musicPreset;
    }

    if (m.connection == Connection::Bluetooth || m.connection == Connection::BluetoothHandsFree)
        a.suggestedPreset = "Bluetooth Headphones";
    return a;
}

const PublishedCorrection* publishedCorrectionFor (const Match& m, const std::string& endpointName)
{
    if (m.profile == nullptr || m.connection == Connection::BluetoothHandsFree)
        return nullptr;
    const std::string n = normalise (endpointName);
    for (const auto& c : m.profile->publishedCorrections)
        if (containsAny (n, c.matchAny))
            return &c;
    return nullptr;
}
} // namespace flub::device
