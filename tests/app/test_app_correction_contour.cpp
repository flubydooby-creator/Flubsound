// App-level tests (docs/13 S03): the loudness contour counts the headphone
// correction's level change at the ear.
//
// With "Follow the system volume" the contour plays at the endpoint volume
// minus the reference volume (docs/11 E32). A correction (docs/11 E15)
// plays quieter at the ear (its preamp, and what its filters cut), so a
// listener raises the volume to make up for it: before S03 the contour read
// that as louder listening and gave too little bass lift (about 2.6 dB short
// at 50 Hz, 15 dB below the reference, for a headset's published curve).
// Now the controller hands every chain volume - reference + the correction's
// estimated at-ear level change since the reference was set
// (DeviceCorrection::getEarLevelDb). Synthetic curves only.
#include "AppTestSupport.h"

#include "engine/EngineController.h"
#include "ui/SettingsDialog.h"

#include "flub/dsp/LoudnessContour.h"
#include "flub/engine/Parameters.h"

#include <cmath>
#include <iostream>
#include <memory>
#include <mutex>
#include <string>

using namespace flub::app;
using flub::platform::EndpointVolume;

namespace
{
constexpr const char* kHeadphones = "Headphones (Test Headset USB)";

/** What the fake endpoint reports (thread-safe; the background poll is off here). */
struct FakeEndpoint
{
    void set (float volumeDb)
    {
        const std::scoped_lock hold (lock);
        volume = { true, volumeDb, false, {} };
    }
    EndpointVolume read (const std::string&)
    {
        const std::scoped_lock hold (lock);
        return volume;
    }

private:
    std::mutex lock;
    EndpointVolume volume { true, 0.0f, false, {} };
};

EngineController::Options optionsWith (const flubapptest::TempFolder& temp, const std::shared_ptr<FakeEndpoint>& endpoint)
{
    EngineController::Options o;
    o.openAudioDevice = false;
    o.restoreState = false;
    o.enableAppRouting = false;
    o.settingsFile = temp.file ("settings.xml");
    o.persistSettings = false;
    o.foregroundAppFactory = [] { return std::unique_ptr<flub::platform::ForegroundApp>(); };
    o.endpointVolumeReader = [endpoint] (const std::string& device) { return endpoint->read (device); };
    return o;
}

/** A quiet sine into one strip, so the chains run and the contour's applied
    lift settles (it slews at 60 dB/s). */
class SineSource final : public StripSignalSource
{
public:
    explicit SineSource (int stripIndex) : target (stripIndex) {}
    bool renderStrip (int strip, const flub::AudioBlock& block) override
    {
        if (strip != target)
            return false;
        for (int i = 0; i < block.numSamples; ++i)
        {
            const float v = 0.02f * static_cast<float> (std::sin (phase));
            for (int c = 0; c < block.numChannels; ++c)
                block.channel (c)[i] = v;
            phase += 2.0 * juce::MathConstants<double>::pi * 1000.0 / 48000.0;
        }
        return true;
    }

private:
    int target;
    double phase = 0.0;
};

/** The Music chain's applied contour lift at 50 Hz after 0.5 s of audio. */
float settledLift50 (EngineController& c, int strip)
{
    auto& host = c.getHost();
    const int block = host.getBlockSize();
    std::vector<float> left (static_cast<size_t> (block)), right (static_cast<size_t> (block));
    float* outs[] = { left.data(), right.data() };
    SineSource source (strip);
    for (int done = 0; done < static_cast<int> (0.5 * host.getSampleRate()); done += block)
        host.renderOffline (source, block, outs, 2);
    return c.getChain (strip).getContourLiftAt50HzDb();
}

/** ISO 226 50 Hz lift at `levelDb` re the reference, as the contour targets it. */
double isoLift50 (EngineController& c, int strip, float levelDb)
{
    const auto reference = static_cast<double> (c.getParams (strip).get (flub::param::ContourReferencePhon));
    return flub::iso226::relativeGainDb (4, reference, static_cast<double> (levelDb)); // kFrequencies[4] = 50 Hz
}

/** A controller on a simulated headphone output, the Music strip's contour on. */
struct Rig
{
    explicit Rig (float referenceDb)
    {
        endpoint->set (referenceDb);
        controller = std::make_unique<EngineController> (optionsWith (temp, endpoint));
        controller->simulateOutputDevice (kHeadphones, 48000.0, 2);
        music = controller->findStrip ("Music");
        REQUIRE (music >= 0);
        auto& store = controller->getParams (music);
        store.set (flub::param::Bank::A, flub::param::ContourOn, 1.0f);
        store.set (flub::param::Bank::B, flub::param::ContourOn, 1.0f);
    }

    void volume (float db)
    {
        endpoint->set (db);
        controller->pollEndpointVolume();
    }

    flubapptest::TempFolder temp;
    std::shared_ptr<FakeEndpoint> endpoint = std::make_shared<FakeEndpoint>();
    std::unique_ptr<EngineController> controller;
    int music = -1;
};
} // namespace

TEST_CASE ("App: the contour counts the correction (S03) - a -6 dB preamp made up with +6 dB of system volume keeps the 50 Hz lift")
{
    Rig rig (-10.0f);
    auto& c = *rig.controller;
    REQUIRE (flub::iso226::kFrequencies[4] == 50.0);
    c.setContourFollowsVolume (true); // reference -10 dB (no correction yet)
    rig.volume (-25.0f);              // 15 dB below the reference
    const float before = settledLift50 (c, rig.music);

    juce::String error;
    REQUIRE (c.importDeviceCorrectionText ("Preamp: -6 dB\n", "preamp.txt", error));
    rig.volume (-19.0f); // the listener makes up for the preamp
    const float after = settledLift50 (c, rig.music);
    const double iso = isoLift50 (c, rig.music, -15.0f);
    std::cout << "    50 Hz lift 15 dB below the reference: before the import " << before << " dB, after it with +6 dB of volume " << after
              << " dB (ISO 226 " << iso << " dB); chains at " << c.getChain (rig.music).getListeningLevelDb() << " dB\n";
    CHECK (std::abs (after - before) <= 0.5f);
    CHECK (std::abs (static_cast<double> (after) - iso) <= 1.0);
}

TEST_CASE ("App: the contour counts the correction (S03) - a reference set while the correction is on keeps the contour flat at that volume")
{
    Rig rig (-12.0f);
    auto& c = *rig.controller;
    juce::String error;
    REQUIRE (c.importDeviceCorrectionText ("Preamp: -6 dB\n", "preamp.txt", error));
    c.setContourFollowsVolume (true); // the reference is taken with the correction on
    CHECK (std::abs (c.getChain (rig.music).getListeningLevelDb()) < 0.01f);
    CHECK (std::abs (settledLift50 (c, rig.music)) < 0.05f);
    rig.volume (-27.0f); // 15 dB below it
    CHECK_NEAR (c.getChain (rig.music).getListeningLevelDb(), -15.0f, 0.01f);
}

TEST_CASE ("App: the contour counts the correction (S03) - a reference volume stored before S03 is taken as set with the output's correction")
{
    // Nothing changes on the update: a build before S03 stored the reference
    // without the correction it was set with; the first output opened since
    // supplies it.
    const flubapptest::TempFolder temp;
    auto endpoint = std::make_shared<FakeEndpoint>();
    endpoint->set (-20.0f);
    {
        auto o = optionsWith (temp, endpoint);
        o.persistSettings = true;
        EngineController c (o);
        c.simulateOutputDevice (kHeadphones, 48000.0, 2);
        juce::String error;
        REQUIRE (c.importDeviceCorrectionText ("Preamp: -6 dB\n", "preamp.txt", error));
        c.setContourFollowsVolume (true);
        c.setContourReferenceVolumeDb (-10.0f);
        REQUIRE (c.getSettings().getContourReferenceCorrectionDb().has_value());
        CHECK_NEAR (*c.getSettings().getContourReferenceCorrectionDb(), -6.0f, 1.0e-3f);
    }
    // As a build before S03 left the file: no correction with the reference.
    const auto file = temp.file ("settings.xml");
    auto xml = juce::parseXML (file);
    REQUIRE (xml != nullptr);
    int removed = 0;
    for (auto* e = xml->getFirstChildElement(); e != nullptr;)
    {
        auto* next = e->getNextElement();
        if (e->getStringAttribute ("name") == "contour.referenceCorrectionDb")
        {
            xml->removeChildElement (e, true);
            ++removed;
        }
        e = next;
    }
    REQUIRE (removed == 1);
    REQUIRE (xml->writeTo (file));

    EngineController c (optionsWith (temp, endpoint));
    CHECK (c.getSettings().getContourFollowsVolume());
    CHECK (! c.getSettings().getContourReferenceCorrectionDb().has_value());
    c.simulateOutputDevice (kHeadphones, 48000.0, 2);
    c.pollEndpointVolume();
    REQUIRE (c.getSettings().getContourReferenceCorrectionDb().has_value());
    CHECK_NEAR (*c.getSettings().getContourReferenceCorrectionDb(), -6.0f, 1.0e-3f);
    const int music = c.findStrip ("Music");
    REQUIRE (music >= 0);
    CHECK_NEAR (c.getChain (music).getListeningLevelDb(), -10.0f, 0.01f); // volume - reference, as before the update
    CHECK (std::abs (c.getListeningLevel().correctionDb) < 0.01f);
    // Then the correction switched off: 6 dB louder at the ear, counted.
    c.setDeviceCorrectionEnabled (false);
    CHECK_NEAR (c.getChain (music).getListeningLevelDb(), -4.0f, 0.01f);
    CHECK_NEAR (c.getListeningLevel().correctionDb, 6.0f, 0.01f);
}
