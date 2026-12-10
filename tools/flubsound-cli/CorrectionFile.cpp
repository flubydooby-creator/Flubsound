#include "CorrectionFile.h"

#include "flub/io/FilePath.h"
#include "flub/io/ParametricEqText.h"

#include <cmath>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <system_error>

namespace flub::cli
{
namespace
{
constexpr std::uintmax_t kMaxFileBytes = 256 * 1024; // as the app's import: ParametricEQ.txt files are a few hundred bytes

void appendUtf8 (std::string& out, uint32_t cp)
{
    if (cp < 0x80)
        out += static_cast<char> (cp);
    else if (cp < 0x800)
    {
        out += static_cast<char> (0xC0 | (cp >> 6));
        out += static_cast<char> (0x80 | (cp & 0x3F));
    }
    else if (cp < 0x10000)
    {
        out += static_cast<char> (0xE0 | (cp >> 12));
        out += static_cast<char> (0x80 | ((cp >> 6) & 0x3F));
        out += static_cast<char> (0x80 | (cp & 0x3F));
    }
    else
    {
        out += static_cast<char> (0xF0 | (cp >> 18));
        out += static_cast<char> (0x80 | ((cp >> 12) & 0x3F));
        out += static_cast<char> (0x80 | ((cp >> 6) & 0x3F));
        out += static_cast<char> (0x80 | (cp & 0x3F));
    }
}

/** UTF-16 with a byte-order mark (as Notepad's "Unicode" saves it) to UTF-8;
    any other bytes are returned as they are (eqtext::parse takes UTF-8 and
    skips its byte-order mark). Unpaired surrogates become U+FFFD. */
bool decodeText (const std::string& bytes, std::string& text, std::string& error)
{
    const auto byte = [&bytes] (size_t i) { return static_cast<uint8_t> (bytes[i]); };
    const bool le = bytes.size() >= 2 && byte (0) == 0xFF && byte (1) == 0xFE;
    const bool be = bytes.size() >= 2 && byte (0) == 0xFE && byte (1) == 0xFF;
    if (! le && ! be)
    {
        text = bytes;
        return true;
    }
    if (bytes.size() % 2 != 0)
    {
        error = "not a text file (UTF-16 with an odd number of bytes)";
        return false;
    }
    text.clear();
    const auto unit = [&] (size_t i) {
        return static_cast<uint32_t> (le ? (byte (i) | (byte (i + 1) << 8)) : ((byte (i) << 8) | byte (i + 1)));
    };
    for (size_t i = 2; i + 1 < bytes.size(); i += 2)
    {
        uint32_t cp = unit (i);
        if (cp >= 0xD800 && cp < 0xDC00 && i + 3 < bytes.size())
        {
            const uint32_t low = unit (i + 2);
            if (low >= 0xDC00 && low < 0xE000)
            {
                cp = 0x10000 + ((cp - 0xD800) << 10) + (low - 0xDC00);
                i += 2;
            }
            else
                cp = 0xFFFD;
        }
        else if (cp >= 0xD800 && cp < 0xE000)
            cp = 0xFFFD;
        appendUtf8 (text, cp);
    }
    return true;
}

std::string formatHz (double hz)
{
    char buf[32];
    if (hz >= 1000.0)
        std::snprintf (buf, sizeof (buf), "%.1f kHz", hz / 1000.0);
    else
        std::snprintf (buf, sizeof (buf), "%ld Hz", std::lround (hz));
    return buf;
}
} // namespace

bool loadCorrectionFile (const std::string& path, CorrectionFile& out, std::string& error)
{
    out = CorrectionFile();
    out.path = path;
    const auto p = io::pathFromUtf8 (path);
    out.name = io::pathToUtf8 (p.filename());

    std::error_code ec;
    if (! std::filesystem::is_regular_file (p, ec))
    {
        error = "correction file not found: " + path;
        return false;
    }
    const auto size = std::filesystem::file_size (p, ec);
    if (ec || size > kMaxFileBytes)
    {
        error = path + ": not a ParametricEQ.txt (the file is larger than 256 KB)";
        return false;
    }
    std::ifstream in (p, std::ios::binary);
    const std::string bytes ((std::istreambuf_iterator<char> (in)), std::istreambuf_iterator<char>());
    if (! in.good() && ! in.eof())
    {
        error = "cannot read " + path;
        return false;
    }

    std::string text;
    if (! decodeText (bytes, text, error))
    {
        error = path + ": " + error;
        return false;
    }
    CorrectionCurve parsed;
    const auto result = eqtext::parse (text, parsed);
    if (! result.ok)
    {
        error = path + ": " + result.error;
        return false;
    }
    // The app stores eqtext::format (curve) and parses that again when it
    // applies the curve; parse (format (c)) == c, so this is the same curve.
    out.text = eqtext::format (parsed);
    if (! eqtext::parse (out.text, out.curve).ok || ! (out.curve == parsed))
    {
        error = path + ": internal error: the curve does not survive the app's stored form";
        return false;
    }
    out.warnings = result.warnings;
    return true;
}

DeviceCorrectionSettings correctionSettings (const CorrectionCurve& curve)
{
    DeviceCorrectionSettings s;
    s.curve = curve;
    s.enabled = true;
    s.compare = false;
    s.allowanceDb = 0.0f;
    return s;
}

CorrectionSummary summariseCorrection (const CorrectionCurve& curve, double sampleRate)
{
    // The stage itself designs the curve at the rate: its preamp and
    // prediction are exactly what a render (and the app) uses.
    DeviceCorrection stage;
    stage.setSettingsNow (correctionSettings (curve));
    stage.prepare ({ sampleRate, 512, 2 });
    CorrectionSummary s;
    s.filters = curve.numFilters;
    s.preampDb = stage.getPreampDb();
    s.maxBoostDb = stage.getPrediction().maxBoostDb;
    s.maxBoostHz = stage.getPrediction().atHz;
    return s;
}

std::string describeCorrection (const std::string& name, const CorrectionSummary& summary)
{
    char buf[96];
    std::snprintf (buf, sizeof (buf), "  -  preamp %.1f dB (max boost %+.1f dB at ", static_cast<double> (summary.preampDb) + 0.0,
                   summary.maxBoostDb);
    return (name.empty() ? std::string ("Imported curve") : name) + "  -  " + std::to_string (summary.filters)
           + (summary.filters == 1 ? " filter" : " filters") + buf + formatHz (summary.maxBoostHz) + ")";
}
} // namespace flub::cli
