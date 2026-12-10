// Headset / output-device profiles (Turtle Beach families and connection types).
#include "TestFramework.h"

#include "flub/engine/DeviceProfiles.h"

#include <algorithm>
#include <fstream>
#include <string>
#include <vector>

using namespace flub::device;

namespace
{
const Database& shippedDatabase()
{
    static Database db = [] {
        Database d;
        std::string err;
#ifdef FLUB_DEVICE_PROFILES
        const bool ok = d.loadFile (FLUB_DEVICE_PROFILES, err);
#else
        const bool ok = false;
#endif
        if (! ok)
            std::cerr << "device profile load failed: " << err << "\n";
        return d;
    }();
    return db;
}

std::string idOf (const Match& m) { return m.profile != nullptr ? m.profile->id : std::string ("(generic)"); }

bool hasMessageContaining (const Advice& a, const std::string& needle)
{
    return std::any_of (a.messages.begin(), a.messages.end(), [&] (const std::string& s) { return s.find (needle) != std::string::npos; });
}
} // namespace

TEST_CASE ("DeviceProfiles: shipped database loads and every entry is well formed")
{
    const auto& db = shippedDatabase();
    REQUIRE (db.profiles().size() >= 6);
    for (const auto& p : db.profiles())
    {
        CHECK (! p.id.empty());
        CHECK (! p.displayName.empty());
        CHECK (! p.matchAny.empty());
        CHECK (! p.gamingPreset.empty());
        CHECK (! p.musicPreset.empty());
        for (const auto& t : p.matchAny)
            CHECK (t == normalise (t)); // tokens are stored normalised
    }
}

TEST_CASE ("DeviceProfiles: Turtle Beach families are recognised from typical endpoint names")
{
    const auto& db = shippedDatabase();
    struct Case
    {
        const char* endpoint;
        const char* expectedId;
    };
    const Case cases[] = {
        { "Headphones (Stealth 700 Gen 2 MAX)", "turtle-beach-stealth" },
        { "Speakers (Turtle Beach Stealth Pro)", "turtle-beach-stealth" }, // family beats vendor-generic
        { "Headset Earphone (Stealth 600 Gen 3)", "turtle-beach-stealth" },
        { "Headphones (Recon 200 Gen 2)", "turtle-beach-recon" },
        { "Turtle Beach Elite Atlas Aero", "turtle-beach-atlas" },
        { "Speakers (Elite Pro 2 + SuperAmp)", "turtle-beach-elite-pro" },
        { "ROCCAT Syn Pro Air", "turtle-beach-roccat" },
        { "Speakers (Turtle Beach Ear Force Z60)", "turtle-beach-generic" },
        { "Headset Earphone (Xbox Wireless Headset)", "xbox-wireless-headset" },
        { "Headphones (PDP Airlite Pro Wireless)", "turtle-beach-pdp" }, // PDP is a Turtle Beach brand
        { "Speakers (Victrix Gambit Headset)", "turtle-beach-pdp" },
        { "Headset (LVL50 Wireless)", "turtle-beach-pdp" },
    };
    for (const auto& c : cases)
    {
        const auto m = db.match (c.endpoint, 48000.0, 2);
        if (idOf (m) != c.expectedId)
            std::cerr << "    endpoint '" << c.endpoint << "' matched " << idOf (m) << "\n";
        CHECK (idOf (m) == c.expectedId);
    }
}

TEST_CASE ("DeviceProfiles: unrelated devices do not match (no false positives)")
{
    const auto& db = shippedDatabase();
    for (const char* name : { "Speakers (Realtek(R) Audio)", "Razer Blade Stealth Speakers", "Headphones (WH-1000XM5)",
                              "MacBook Pro Speakers", "Built-in Audio Analog Stereo", "Stealthy Mic", "Reconnect Audio",
                              "Airliner Lounge Speakers", "Headphones (Victrixx)" })
        CHECK (idOf (db.match (name, 48000.0, 2)) == "(generic)");
}

TEST_CASE ("DeviceProfiles: connection detection (platform hint, hands-free names, narrowband formats)")
{
    CHECK (detectConnection ("Headset (Stealth 600 Gen 3 Hands-Free AG Audio)", 16000.0, 1) == Connection::BluetoothHandsFree);
    CHECK (detectConnection ("Whatever", 16000.0, 1) == Connection::BluetoothHandsFree);
    CHECK (detectConnection ("Whatever", 48000.0, 2, Connection::Bluetooth) == Connection::Bluetooth);
    CHECK (detectConnection ("Whatever", 16000.0, 1, Connection::Bluetooth) == Connection::BluetoothHandsFree);
    CHECK (detectConnection ("Speakers (USB Audio Device)", 48000.0, 2) == Connection::Usb);
    CHECK (detectConnection ("Speakers (Realtek(R) Audio)", 48000.0, 2) == Connection::Analog);
    CHECK (detectConnection ("Headphones (Stealth 700 Gen 2 MAX)", 48000.0, 2) == Connection::Unknown);
    // Unknown connection falls back to the matched family's typical connection.
    CHECK (shippedDatabase().match ("Headphones (Stealth 700 Gen 2 MAX)", 48000.0, 2).connection == Connection::Usb);
    CHECK (shippedDatabase().match ("Headphones (Recon 50)", 48000.0, 2).connection == Connection::Analog);
}

TEST_CASE ("DeviceProfiles: hands-free up to 32 kHz, 'wireless' is not USB, and Bluetooth evidence beats a profile's typical connection (docs/11 E17)")
{
    const auto& db = shippedDatabase();
    // Bluetooth voice links run at 8 / 16 / 32 kHz (CVSD, mSBC / LC3-WB,
    // LC3-SWB): a Bluetooth endpoint there is hands-free, A2DP rates are not.
    for (const double fs : { 8000.0, 16000.0, 32000.0 })
        CHECK (detectConnection ("Whatever", fs, 1, Connection::Bluetooth) == Connection::BluetoothHandsFree);
    CHECK (detectConnection ("Whatever", 44100.0, 2, Connection::Bluetooth) == Connection::Bluetooth);
    // No platform hint: a mono endpoint at a voice-link rate is hands-free,
    // whatever family the name matches (its typical connection is USB).
    CHECK (detectConnection ("Headset (Stealth 600 Gen 3)", 32000.0, 1) == Connection::BluetoothHandsFree);
    CHECK (db.match ("Headset (Stealth 600 Gen 3)", 32000.0, 1).connection == Connection::BluetoothHandsFree);
    CHECK (adviceFor (db.match ("Headset (Stealth 600 Gen 3)", 32000.0, 1), 32000.0, true).ceilingDbTp == -3.0f);
    CHECK (detectConnection ("Headset (Stealth 600 Gen 3)", 32000.0, 2) == Connection::Unknown); // stereo 32 kHz: no evidence
    CHECK (detectConnection ("Speakers", 48000.0, 1) == Connection::Unknown);                   // mono, but a full rate
    // "Wireless" alone is no evidence (a 2.4 GHz dongle and Bluetooth are both wireless).
    CHECK (detectConnection ("Wireless Headset", 48000.0, 2) == Connection::Unknown);
    CHECK (db.match ("Wireless Headset", 48000.0, 2).connection == Connection::Unknown);
    CHECK (detectConnection ("Wireless Headset (USB Audio)", 48000.0, 2) == Connection::Usb);
    // A Bluetooth Stealth Pro: the platform hint, or a BlueZ / PipeWire node
    // name on Linux, beats the family's typical USB connection (cap -2 dBTP).
    const auto hinted = db.match ("Stealth Pro", 48000.0, 2, Connection::Bluetooth);
    CHECK (idOf (hinted) == "turtle-beach-stealth");
    CHECK (hinted.connection == Connection::Bluetooth);
    CHECK (adviceFor (hinted, 48000.0, true).ceilingDbTp == -2.0f);
    CHECK (db.match ("Stealth Pro", 48000.0, 2).connection == Connection::Usb); // no evidence: the family's typical link
    for (const char* node : { "bluez_output.AA_BB_CC_DD_EE_FF.1", "Stealth Pro (bluez_output.AA_BB_CC_DD_EE_FF.a2dp-sink)", "Stealth Pro A2DP" })
    {
        const auto m = db.match (node, 48000.0, 2);
        CHECK (m.connection == Connection::Bluetooth);
        CHECK (adviceFor (m, 48000.0, true).ceilingDbTp == -2.0f);
    }
    CHECK (detectConnection ("bluez_output.AA_BB_CC_DD_EE_FF.headset-head-unit", 16000.0, 1) == Connection::BluetoothHandsFree);
}

TEST_CASE ("DeviceProfiles: advice caps the ceiling per connection and warns about stacked headset DSP")
{
    const auto& db = shippedDatabase();

    const auto usb = adviceFor (db.match ("Headphones (Stealth 700 Gen 2 MAX)", 48000.0, 2), 48000.0, true);
    CHECK (usb.ceilingDbTp == -1.0f);
    CHECK (! usb.narrowband);
    CHECK (usb.suggestedPreset == "Competitive FPS");
    CHECK (hasMessageContaining (usb, "Superhuman Hearing"));
    CHECK (hasMessageContaining (usb, "virtual surround"));
    CHECK (hasMessageContaining (usb, "'Game' and 'Chat'"));

    const auto bt = adviceFor (db.match ("Headphones (Stealth 600 Gen 3)", 48000.0, 2, Connection::Bluetooth), 48000.0, false);
    CHECK (bt.ceilingDbTp == -2.0f);
    CHECK (bt.suggestedPreset == "Bluetooth Headphones");

    const auto hfp = adviceFor (db.match ("Headset (Stealth 600 Gen 3 Hands-Free AG Audio)", 16000.0, 1), 16000.0, true);
    CHECK (hfp.ceilingDbTp == -3.0f);
    CHECK (hfp.narrowband);
    CHECK (hasMessageContaining (hfp, "hands-free"));

    const auto generic = adviceFor (db.match ("Speakers (Realtek(R) Audio)", 44100.0, 2), 44100.0, false);
    CHECK (generic.ceilingDbTp == -1.0f);
    CHECK (generic.messages.empty());
    CHECK (generic.suggestedPreset.empty());
}

TEST_CASE ("DeviceProfiles: malformed files are rejected with an error")
{
    Database db;
    std::string err;
    flub::json::Value v;
    REQUIRE (flub::json::parse (R"({"format":"something-else","profiles":[]})", v, err));
    CHECK (! db.load (v, err));
    REQUIRE (flub::json::parse (R"({"format":"flubsound-device-profiles","version":1,"profiles":[{"id":"x"}]})", v, err));
    CHECK (! db.load (v, err));
    CHECK (! db.loadFile ("/nonexistent/profiles.json", err));
}

TEST_CASE ("DeviceProfiles: the embedded database is identical to presets/devices/device-profiles.json")
{
    // Regenerate with: python3 tools/scripts/embed-device-profiles.py
    Database builtIn;
    std::string err;
    REQUIRE (builtIn.loadBuiltIn (err));
    const auto& shipped = shippedDatabase();
    REQUIRE (builtIn.profiles().size() == shipped.profiles().size());
    for (size_t i = 0; i < builtIn.profiles().size(); ++i)
    {
        const auto& a = builtIn.profiles()[i];
        const auto& b = shipped.profiles()[i];
        CHECK (a.id == b.id);
        CHECK (a.matchAny == b.matchAny);
        CHECK (a.exclude == b.exclude);
        CHECK (a.generic == b.generic);
        CHECK (a.vendorWords == b.vendorWords);
        CHECK (a.notes == b.notes);
        CHECK (a.specificity == b.specificity);
        CHECK (a.gamingPreset == b.gamingPreset);
        CHECK (a.publishedCorrections == b.publishedCorrections);
    }
    CHECK (builtIn.headsetWords() == shipped.headsetWords());
    CHECK (builtIn.speakerWords() == shipped.speakerWords());
    CHECK (builtIn.otherVendorWords() == shipped.otherVendorWords());
}

namespace
{
struct CorpusEntry
{
    std::string kind, expectedId, endpoint;
};

std::string trimmed (const std::string& s)
{
    const auto b = s.find_first_not_of (" \t\r");
    const auto e = s.find_last_not_of (" \t\r");
    return b == std::string::npos ? std::string() : s.substr (b, e - b + 1);
}

/** tests/data/endpoint-names-corpus.txt: "kind | expected id | endpoint name". */
std::vector<CorpusEntry> loadCorpus()
{
    std::vector<CorpusEntry> out;
#ifdef FLUB_ENDPOINT_CORPUS
    std::ifstream f (FLUB_ENDPOINT_CORPUS);
    std::string line;
    while (std::getline (f, line))
    {
        line = trimmed (line);
        if (line.empty() || line[0] == '#')
            continue;
        const auto a = line.find ('|');
        const auto b = a == std::string::npos ? a : line.find ('|', a + 1);
        if (b == std::string::npos)
            continue;
        out.push_back ({ trimmed (line.substr (0, a)), trimmed (line.substr (a + 1, b - a - 1)), trimmed (line.substr (b + 1)) });
    }
#endif
    return out;
}
} // namespace

TEST_CASE ("DeviceProfiles: endpoint-name corpus - no false positives, >= 95 % correct families, every Turtle Beach string right (docs/11 E16)")
{
    const auto& db = shippedDatabase();
    const auto corpus = loadCorpus();
    REQUIRE (corpus.size() >= 100);
    int headsets = 0, correct = 0, nonHeadsets = 0, falsePositives = 0, turtleBeachWrong = 0;
    for (const auto& c : corpus)
    {
        const auto m = db.match (c.endpoint, 48000.0, 2);
        const std::string got = m.profile != nullptr ? m.profile->id : "-";
        if (c.kind == "headset")
        {
            ++headsets;
            correct += got == c.expectedId ? 1 : 0;
            if (got != c.expectedId && c.expectedId.rfind ("turtle-beach", 0) == 0)
                ++turtleBeachWrong;
        }
        else
        {
            CHECK (c.expectedId == "-");
            nonHeadsets += c.kind == "nonheadset" ? 1 : 0;
            falsePositives += got != "-" ? 1 : 0;
        }
        if (got != c.expectedId)
            std::cerr << "    corpus: '" << c.endpoint << "' matched " << got << ", expected " << c.expectedId << "\n";
    }
    CHECK (nonHeadsets >= 30);
    CHECK (falsePositives == 0);
    REQUIRE (headsets > 0);
    CHECK (correct >= (95 * headsets + 99) / 100);
    CHECK (turtleBeachWrong == 0);
    std::cout << "    corpus: " << correct << " / " << headsets << " headset strings in the right family, " << falsePositives << " false positives on "
              << corpus.size() - static_cast<size_t> (headsets) << " others (" << nonHeadsets << " not headsets)\n";
}

TEST_CASE ("DeviceProfiles: generic tokens need a vendor or headset word and no speaker or other-vendor word (docs/11 E16)")
{
    const auto& db = shippedDatabase();
    // The file's word classes load normalised.
    CHECK (std::find (db.headsetWords().begin(), db.headsetWords().end(), "headphones") != db.headsetWords().end());
    CHECK (std::find (db.speakerWords().begin(), db.speakerWords().end(), "hdmi") != db.speakerWords().end());
    CHECK (std::find (db.otherVendorWords().begin(), db.otherVendorWords().end(), "jabra") != db.otherVendorWords().end());
    // The single ordinary words the docs name are flagged generic.
    for (const char* id : { "turtle-beach-stealth", "turtle-beach-recon", "turtle-beach-atlas", "turtle-beach-pdp", "turtle-beach-elite-pro" })
    {
        const auto it = std::find_if (db.profiles().begin(), db.profiles().end(), [id] (const Profile& p) { return p.id == id; });
        REQUIRE (it != db.profiles().end());
        CHECK (! it->generic.empty());
        for (const auto& g : it->generic)
            CHECK (std::find (it->matchAny.begin(), it->matchAny.end(), g) != it->matchAny.end());
    }
    CHECK (idOf (db.match ("Atlas", 48000.0, 2)) == "(generic)");                        // alone: no
    CHECK (idOf (db.match ("Headphones (Atlas)", 48000.0, 2)) == "turtle-beach-atlas");  // headset word
    CHECK (idOf (db.match ("Turtle Beach Atlas", 48000.0, 2)) == "turtle-beach-atlas");  // vendor word
    CHECK (idOf (db.match ("Atlas Speaker", 48000.0, 2)) == "(generic)");                // speaker word
    CHECK (idOf (db.match ("Headphones (Atlas) HDMI", 48000.0, 2)) == "(generic)");      // speaker word beats headset word
    CHECK (idOf (db.match ("Headphones (Jabra Elite Pro)", 48000.0, 2)) == "(generic)"); // another vendor
    CHECK (idOf (db.match ("Turtle Beach Elite Pro for Sony", 48000.0, 2)) == "turtle-beach-elite-pro"); // own vendor beats it
    // A specific (non-generic) token needs nothing beside it; specificity scoring is unchanged.
    CHECK (idOf (db.match ("Stealth 700 Gen 2", 48000.0, 2)) == "turtle-beach-stealth");
    CHECK (idOf (db.match ("Speakers (Turtle Beach Stealth Pro)", 48000.0, 2)) == "turtle-beach-stealth");

    // A user file: string tokens and {token, generic} objects; malformed ones are skipped.
    Database user;
    std::string err;
    flub::json::Value v;
    REQUIRE (flub::json::parse (R"({"format":"flubsound-device-profiles","version":1,"headsetWords":["headset"],"speakerWords":["Speaker"],
        "profiles":[{"id":"probe","matchAny":["Probe X", {"token":"Probe","generic":true}, {"generic":true}, 7],"vendorWords":["ACME"]}]})",
                                v, err));
    REQUIRE (user.load (v, err));
    REQUIRE (user.profiles().size() == 1);
    CHECK (user.profiles()[0].matchAny == std::vector<std::string> ({ "probe x", "probe" }));
    CHECK (user.profiles()[0].generic == std::vector<std::string> ({ "probe" }));
    CHECK (idOf (user.match ("Probe X", 48000.0, 2)) == "probe");
    CHECK (idOf (user.match ("Probe", 48000.0, 2)) == "(generic)");
    CHECK (idOf (user.match ("ACME Probe", 48000.0, 2)) == "probe");
    CHECK (idOf (user.match ("Probe Headset", 48000.0, 2)) == "probe");
    CHECK (idOf (user.match ("Probe Headset Speaker", 48000.0, 2)) == "(generic)");
}

TEST_CASE ("DeviceProfiles (docs/13 S01): the Stealth 600 Gen 3 names its published correction (a pointer, no data); other outputs do not")
{
    const auto& db = shippedDatabase();
    const auto pointerFor = [&db] (const std::string& name, double rate = 48000.0, int channels = 2, Connection hint = Connection::Unknown)
    { return publishedCorrectionFor (db.match (name, rate, channels, hint), name); };

    // The owner's dongle (Windows calls it "Speakers"), and the A2DP link.
    for (const char* name : { "Speakers (Stealth 600PC Gen 3)", "Headphones (Stealth 600 Gen 3 Bluetooth)", "Turtle Beach Stealth 600 Gen 3" })
    {
        const auto* p = pointerFor (name);
        REQUIRE (p != nullptr);
        CHECK (p->model == "Turtle Beach Stealth 600 Gen 3");
        CHECK (p->file == "Turtle Beach Stealth 600 Gen 3 ParametricEQ.txt");
        CHECK (p->source == "AutoEq results > Rtings > Bruel & Kjaer 5128 over-ear");
        CHECK (p->target == "Harman over-ear target, 48000 Hz");
        CHECK ((p->locations == std::vector<std::string> { "github.com/jaakkopasanen/AutoEq", "autoeq.app" }));
        CHECK (p->headsetMode.find ("Superhuman Hearing") != std::string::npos);
        CHECK (p->headsetMode.find ("default EQ") != std::string::npos);
        for (const auto& l : p->locations)
            CHECK (l.find ("://") == std::string::npos); // plain text, not a link
    }
    // The hands-free link, another Stealth model, another generation, other devices: none.
    CHECK (pointerFor ("Headset (Stealth 600 Gen 3 Hands-Free AG Audio)", 16000.0, 1) == nullptr);
    CHECK (pointerFor ("Headphones (Stealth 600 Gen 3 Bluetooth)", 16000.0, 1, Connection::Bluetooth) == nullptr);
    CHECK (pointerFor ("Headset Earphone (Stealth 700 Gen 2)") == nullptr);
    CHECK (pointerFor ("Speakers (Stealth 600X Gen 2 USB)") == nullptr);
    CHECK (pointerFor ("Speakers (Realtek(R) Audio)") == nullptr);
    CHECK (pointerFor ("Gen 3 Speakers (Generic USB)") == nullptr);
}

TEST_CASE ("DeviceProfiles (docs/13 S01): a published correction for another headset is data only (a user file adds one without code)")
{
    const char* text = R"({"format":"flubsound-device-profiles","version":1,"profiles":[
        {"id":"x-family","displayName":"X headphones","matchAny":["x phones"],
         "publishedCorrections":[
            {"model":"X Phones 2","matchAny":["X Phones 2"],"file":"X Phones 2 ParametricEQ.txt","source":"AutoEq results > oratory1990",
             "target":"Harman over-ear target","locations":["github.com/jaakkopasanen/AutoEq", 7, ""],"headsetMode":"Use its flat mode."},
            {"model":"","matchAny":["x phones 3"]},
            {"model":"X Phones 4","matchAny":[]}]}]})";
    flub::json::Value v;
    std::string err;
    REQUIRE (flub::json::parse (text, v, err));
    Database db;
    REQUIRE (db.load (v, err));
    REQUIRE (db.profiles().size() == 1);
    REQUIRE (db.profiles()[0].publishedCorrections.size() == 1); // entries without a model or tokens are skipped
    const auto& pc = db.profiles()[0].publishedCorrections[0];
    CHECK (pc.matchAny == std::vector<std::string> { "x phones 2" }); // normalised
    CHECK (pc.locations == std::vector<std::string> { "github.com/jaakkopasanen/AutoEq" }); // non-strings and empty ones left out
    const auto m = db.match ("Headphones (X Phones 2)", 48000.0, 2);
    REQUIRE (publishedCorrectionFor (m, "Headphones (X Phones 2)") != nullptr);
    CHECK (publishedCorrectionFor (m, "Headphones (X Phones 2)")->model == "X Phones 2");
    CHECK (publishedCorrectionFor (db.match ("Headphones (X Phones 1)", 48000.0, 2), "Headphones (X Phones 1)") == nullptr);
    CHECK (publishedCorrectionFor (Match {}, "Headphones (X Phones 2)") == nullptr);
}
