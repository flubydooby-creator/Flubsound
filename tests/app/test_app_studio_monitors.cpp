// App-level tests: Studio Monitors (docs/13 S13). The core half - the
// speakers, the room and the chain's rules - is tests/test_studio_monitors.cpp.
// Here:
//   * The lock: "This output is headphones" is the user's word per output
//     endpoint (AppSettings::DeviceEndpointEntry), stored beside the headset
//     enhancement answer without counting as one, given to every chain, and
//     taken back at each device start before the device's first callback.
//     A fake backend stands in for the devices: no audio device is opened.
//   * The Stereo & Space card's switch and Room, what the card and the Boost
//     panel say while it plays or waits, Settings > Audio's switch and the
//     correction page's line. With FLUB_APP_TEST_SNAPSHOT_DIR set the last
//     case writes the card and the pages as PNGs.
#include "AppTestSupport.h"

#include "engine/EngineController.h"
#include "engine/LoopRenderer.h"
#include "ui/BoostPanel.h"
#include "ui/MainComponent.h"
#include "ui/ModuleCard.h"
#include "ui/ModuleRack.h"
#include "ui/ParameterBinding.h"
#include "ui/SettingsDialog.h"

#include <functional>
#include <memory>
#include <string>
#include <utility>
#include <vector>

using namespace flub::app;
using namespace flub::param;
using State = flub::StudioMonitorsState;

namespace
{
constexpr const char* kHeadset = "Speakers (Stealth 600PC Gen 3)"; // what Windows calls the owner's headset
constexpr const char* kSpeakers = "Speakers (Realtek(R) Audio)";
constexpr int kBlock = 480;

using Endpoints = std::vector<flub::platform::OutputEndpointIdentity>;

flub::platform::OutputEndpointIdentity endpoint (const char* id, const char* name, const char* hardwareId)
{
    flub::platform::OutputEndpointIdentity e;
    e.id = id;
    e.name = name;
    e.hardwareId = hardwareId;
    return e;
}

EngineController::Options headlessOptions (const flubapptest::TempFolder& temp, std::shared_ptr<Endpoints> endpoints, bool persist = false)
{
    EngineController::Options o;
    o.openAudioDevice = false;
    o.restoreState = false;
    o.enableAppRouting = false;
    o.settingsFile = temp.file ("settings.xml");
    o.persistSettings = persist;
    o.outputEndpoints = [endpoints] { return *endpoints; };
    o.foregroundAppFactory = [] { return std::unique_ptr<flub::platform::ForegroundApp>(); };
    return o;
}

std::shared_ptr<Endpoints> twoOutputs()
{
    return std::make_shared<Endpoints> (Endpoints { endpoint ("{0.0.0.00000000}.{aaaa}", kHeadset, "USB\\VID_10F5&PID_0A01&MI_00"),
                                                    endpoint ("{0.0.0.00000000}.{bbbb}", kSpeakers, "HDAUDIO\\FUNC_01&VEN_10EC&DEV_0897") });
}

bool everyChain (EngineController& controller, bool confirmed)
{
    bool all = true;
    for (int s = 0; s < controller.getNumStrips(); ++s)
        all = all && controller.getChain (s).getHeadphonesConfirmed() == confirmed;
    return all;
}

// ---- A fake device backend ----
class FakeDevice final : public juce::AudioIODevice
{
public:
    explicit FakeDevice (const juce::String& deviceName) : juce::AudioIODevice (deviceName, "FakeOutputs") {}
    ~FakeDevice() override { stop(); }

    juce::StringArray getOutputChannelNames() override { return { "Left", "Right" }; }
    juce::StringArray getInputChannelNames() override { return {}; }
    juce::Array<double> getAvailableSampleRates() override { return { 48000.0 }; }
    juce::Array<int> getAvailableBufferSizes() override { return { kBlock }; }
    int getDefaultBufferSize() override { return kBlock; }
    juce::String open (const juce::BigInteger&, const juce::BigInteger& outs, double, int) override
    {
        activeOuts = outs;
        opened = true;
        return {};
    }
    void close() override
    {
        stop();
        opened = false;
    }
    bool isOpen() override { return opened; }
    void start (juce::AudioIODeviceCallback* cb) override
    {
        if (cb != nullptr && callback == nullptr)
        {
            cb->audioDeviceAboutToStart (this);
            callback = cb;
        }
    }
    void stop() override
    {
        if (auto* cb = std::exchange (callback, nullptr))
            cb->audioDeviceStopped();
    }
    /** The backend restarts its stream by itself, without a word to the device manager. */
    void restart()
    {
        auto* cb = callback;
        stop();
        start (cb);
    }
    bool isPlaying() override { return callback != nullptr; }
    juce::String getLastError() override { return {}; }
    int getCurrentBufferSizeSamples() override { return kBlock; }
    double getCurrentSampleRate() override { return 48000.0; }
    int getCurrentBitDepth() override { return 32; }
    juce::BigInteger getActiveOutputChannels() const override { return activeOuts; }
    juce::BigInteger getActiveInputChannels() const override { return {}; }
    int getOutputLatencyInSamples() override { return kBlock; }
    int getInputLatencyInSamples() override { return 0; }

private:
    juce::AudioIODeviceCallback* callback = nullptr;
    juce::BigInteger activeOuts;
    bool opened = false;
};

class FakeOutputs final : public juce::AudioIODeviceType
{
public:
    FakeOutputs() : juce::AudioIODeviceType ("FakeOutputs") {}
    void scanForDevices() override {}
    juce::StringArray getDeviceNames (bool wantInputNames) const override
    {
        return wantInputNames ? juce::StringArray() : juce::StringArray { kSpeakers, kHeadset };
    }
    int getDefaultDeviceIndex (bool) const override { return 0; }
    int getIndexOfDevice (juce::AudioIODevice* device, bool asInput) const override
    {
        return device != nullptr && ! asInput ? getDeviceNames (false).indexOf (device->getName()) : -1;
    }
    bool hasSeparateInputsAndOutputs() const override { return true; }
    juce::AudioIODevice* createDevice (const juce::String& outputName, const juce::String&) override
    {
        return getDeviceNames (false).contains (outputName) ? new FakeDevice (outputName) : nullptr;
    }
};

class FakeWatcher final : public flub::platform::AudioDeviceWatcher
{
public:
    explicit FakeWatcher (std::shared_ptr<Endpoints> e) : endpoints (std::move (e)) {}
    bool isSupported() const override { return true; }
    Endpoints listOutputs() override { return *endpoints; }
    bool start (Listener) override { return true; }
    void stop() override {}

private:
    std::shared_ptr<Endpoints> endpoints;
};

template <typename T>
T* findChild (juce::Component& root, const std::function<bool (T&)>& match)
{
    for (auto* child : root.getChildren())
    {
        if (auto* t = dynamic_cast<T*> (child); t != nullptr && match (*t))
            return t;
        if (auto* found = findChild<T> (*child, match))
            return found;
    }
    return nullptr;
}

template <typename T>
T* findByTitle (juce::Component& root, const juce::String& title)
{
    return findChild<T> (root, [&title] (T& t) { return t.getTitle() == title; });
}

void writeSnapshot (juce::Component& c, const char* name)
{
    const auto dir = juce::SystemStats::getEnvironmentVariable ("FLUB_APP_TEST_SNAPSHOT_DIR", {});
    if (dir.isEmpty())
        return;
    const auto file = juce::File (dir).getChildFile (name);
    file.deleteFile();
    juce::FileOutputStream out (file);
    juce::PNGImageFormat png;
    CHECK (out.openedOk() && png.writeImageToStream (c.createComponentSnapshot (c.getLocalBounds(), true, 2.0f), out));
}
} // namespace

TEST_CASE ("App: Studio Monitors lock (S13): off until the user says 'headphones', per output endpoint, on every strip and every engine; not an answer to the headset question")
{
    const flubapptest::TempFolder temp;
    auto endpoints = twoOutputs();
    {
        EngineController controller (headlessOptions (temp, endpoints, true));
        CHECK (! controller.isOutputHeadphones());
        CHECK (! controller.setOutputHeadphones (true)); // no output is open
        CHECK (everyChain (controller, false));

        controller.simulateOutputDevice (kHeadset, 48000.0, 2);
        CHECK (! controller.isOutputHeadphones()); // however plainly a headset it is: only the user's word counts
        CHECK (everyChain (controller, false));
        REQUIRE (controller.setOutputHeadphones (true));
        CHECK (controller.isOutputHeadphones());
        CHECK (everyChain (controller, true));
        CHECK (! controller.getOnboardEnhancement().answered); // the device banner still asks its own question
        REQUIRE (controller.setOnboardEnhancement (true));
        CHECK (controller.getOnboardEnhancement().answered);
        CHECK (controller.isOutputHeadphones()); // one entry, both answers
        CHECK (controller.getSettings().getDeviceEndpoints().size() == 1);

        // Another output: withdrawn at once; back: given again.
        controller.simulateOutputDevice (kSpeakers, 48000.0, 2);
        CHECK (! controller.isOutputHeadphones());
        CHECK (everyChain (controller, false));
        controller.simulateOutputDevice (kHeadset, 48000.0, 2);
        CHECK (everyChain (controller, true));

        // Engines the host builds carry it, and so does a blind test's render.
        controller.getHost().reconfigure();
        CHECK (everyChain (controller, true));
        controller.setStripLayout (AudioEngineHost::defaultStripLayout());
        CHECK (everyChain (controller, true));
        CHECK (LoopChainState::of (controller, 0).headphones);
        controller.shutdown();
    }
    {
        EngineController again (headlessOptions (temp, endpoints, true));
        CHECK (everyChain (again, false));
        again.simulateOutputDevice (kHeadset, 48000.0, 2);
        CHECK (again.isOutputHeadphones());
        CHECK (everyChain (again, true));
        CHECK (! LoopChainState::of (again, 99).headphones);

        // The same headset in another USB port keeps it; another device that
        // only has its name does not.
        *endpoints = { endpoint ("{0.0.0.00000000}.{cccc}", "Speakers (2- Stealth 600PC Gen 3)", "USB\\VID_10F5&PID_0A01&MI_00") };
        again.simulateOutputDevice ("Speakers (2- Stealth 600PC Gen 3)", 48000.0, 2);
        CHECK (again.isOutputHeadphones());
        *endpoints = { endpoint ("{0.0.0.00000000}.{dddd}", kHeadset, "") };
        again.simulateOutputDevice (kHeadset, 48000.0, 2);
        CHECK (! again.isOutputHeadphones());
        CHECK (everyChain (again, false));
        again.shutdown();
    }
}

TEST_CASE ("App: Studio Monitors lock (S13): settings from before it load without a headphones answer and keep the headset one")
{
    const flubapptest::TempFolder temp;
    {
        AppSettings settings (temp.file ("settings.xml"), true);
        juce::XmlElement xml ("ENDPOINTS");
        auto* e = xml.createNewChildElement ("ENDPOINT");
        e->setAttribute ("id", "{0.0.0.00000000}.{aaaa}");
        e->setAttribute ("name", kHeadset);
        e->setAttribute ("onboardEnhancement", true);
        settings.setDeviceEndpoint ({ "{0.0.0.00000000}.{aaaa}", {}, kHeadset, true });
        const auto stored = settings.getDeviceEndpoints();
        REQUIRE (stored.size() == 1);
        CHECK (stored[0].onboardEnhancement);
        CHECK (stored[0].onboardAnswered);
        CHECK (! stored[0].headphones);
        // The element as an older version wrote it.
        juce::String endpointsKey;
        for (const auto& key : settings.getPropertiesFile().getAllProperties().getAllKeys())
            if (const auto value = settings.getPropertiesFile().getXmlValue (key); value != nullptr && value->hasTagName ("ENDPOINTS"))
                endpointsKey = key;
        REQUIRE (endpointsKey.isNotEmpty());
        settings.getPropertiesFile().setValue (endpointsKey, &xml);
        const auto old = settings.getDeviceEndpoints();
        REQUIRE (old.size() == 1);
        CHECK (old[0].onboardEnhancement);
        CHECK (old[0].onboardAnswered);
        CHECK (! old[0].headphones);
    }
}

TEST_CASE ("App: Studio Monitors lock (S13): every device start takes the word back before the first callback - another output never gets it, the same one gets it again")
{
    const flubapptest::TempFolder temp;
    auto endpoints = twoOutputs();
    EngineController controller (headlessOptions (temp, endpoints));
    auto& host = controller.getHost();
    host.setDeviceWatcher (std::make_unique<FakeWatcher> (endpoints));
    host.getDeviceManager().addAudioDeviceType (std::make_unique<FakeOutputs>()); // first, so JUCE never adds the real ones
    juce::XmlElement saved ("DEVICESETUP");
    saved.setAttribute ("deviceType", "FakeOutputs");
    saved.setAttribute ("audioOutputDeviceName", kHeadset);
    REQUIRE (host.openDevice (&saved, 0, 2).isEmpty());
    const auto device = [&] { return dynamic_cast<FakeDevice*> (host.getDeviceManager().getCurrentAudioDevice()); };
    REQUIRE (device() != nullptr);
    // A headless controller does not listen to the device manager: this is
    // where its change message arrives (the manager's own device is read).
    const auto changeMessage = [&] { controller.simulateOutputDevice ({}, 48000.0, 2); };
    changeMessage();
    REQUIRE (controller.getOutputDeviceName() == kHeadset);
    REQUIRE (controller.setOutputHeadphones (true));
    CHECK (everyChain (controller, true));

    // The backend restarts its stream without telling the device manager: no
    // word at the start, the same output is read again and keeps it.
    device()->restart();
    CHECK (everyChain (controller, false));
    CHECK (flubapptest::pumpMessagesUntil ([&] { return everyChain (controller, true); }, 2000));

    // Another output: no word at its first callback, nor while the change
    // message is late (the controller still knows the headset, and its timer
    // runs), nor once the output is known.
    auto setup = host.getDeviceManager().getAudioDeviceSetup();
    setup.outputDeviceName = kSpeakers;
    REQUIRE (host.getDeviceManager().setAudioDeviceSetup (setup, true).isEmpty());
    REQUIRE (device() != nullptr);
    CHECK (device()->getName() == kSpeakers);
    CHECK (everyChain (controller, false));
    bool given = false;
    flubapptest::pumpMessagesUntil ([&] { given = given || ! everyChain (controller, false); return false; }, 300);
    CHECK (! given);
    CHECK (controller.getOutputDeviceName() == kHeadset);
    changeMessage();
    CHECK (everyChain (controller, false));
    CHECK (controller.getOutputDeviceName() == kSpeakers);
    CHECK (! controller.isOutputHeadphones());

    // Back to the headset.
    setup.outputDeviceName = kHeadset;
    REQUIRE (host.getDeviceManager().setAudioDeviceSetup (setup, true).isEmpty());
    CHECK (everyChain (controller, false));
    changeMessage();
    CHECK (everyChain (controller, true));
    host.closeDevice();
    controller.shutdown();
}

TEST_CASE ("App UI: Studio Monitors (S13): a switch and Room on the Stereo & Space card; the card and the Boost panel say whether it plays or why it waits, crossfeed dims while it plays")
{
    const flubapptest::TempFolder temp;
    EngineController controller (headlessOptions (temp, twoOutputs()));
    controller.simulateOutputDevice (kHeadset, 48000.0, 2);
    const int music = controller.findStrip ("Music");
    REQUIRE (music >= 0);
    controller.setSelectedStrip (music);
    auto& store = controller.getParams (music);
    store.set (SpatialOn, 1.0f);
    store.set (SpatialMonitors, 0.0f);

    ui::MainComponent main (controller);
    main.setSize (1500, 950);
    main.setView (AppSettings::MainView::Advanced, false);
    auto& rack = main.getRack();
    rack.updateFromEngine();
    auto* card = findChild<ui::ModuleCard> (rack, [] (ui::ModuleCard& c) { return c.getDescriptor().id == "spatial"; });
    REQUIRE (card != nullptr);
    auto* toggle = findByTitle<juce::ToggleButton> (*card, "Studio Monitors");
    auto* room = findByTitle<juce::Slider> (*card, "Monitor Room");
    auto* crossfeed = findByTitle<juce::Slider> (*card, juce::String (ui::ParamFormat::info (SpatialCrossfeed).name));
    REQUIRE (toggle != nullptr);
    REQUIRE (room != nullptr);
    REQUIRE (crossfeed != nullptr);
    CHECK (card->getLocalBounds().contains (card->getLocalArea (toggle, toggle->getLocalBounds())));
    CHECK (card->getLocalBounds().contains (card->getLocalArea (room, room->getLocalBounds())));
    CHECK (toggle->getWantsKeyboardFocus());
    CHECK (toggle->getTooltip().contains ("inside your head"));
    CHECK (room->getTooltip().contains ("dry speakers"));
    const auto alphaOf = [] (juce::Component& c) { float a = 1.0f; for (auto* p = &c; p != nullptr && dynamic_cast<ui::ModuleCard*> (p) == nullptr; p = p->getParentComponent()) a *= p->getAlpha(); return a; };
    CHECK (card->getNoteText().startsWith ("Hold the ear"));
    const auto bounds = card->getBounds();

    // On, but this output is not marked: it waits, and the note says where to mark it.
    toggle->setToggleState (true, juce::sendNotificationSync);
    CHECK (store.get (SpatialMonitors) == 1.0f);
    rack.updateFromEngine();
    CHECK (controller.getStudioMonitorsState (music) == State::NotHeadphones);
    CHECK (card->getNoteText().contains ("mark this output as headphones"));
    CHECK (toggle->getDescription() == card->getNoteText());
    CHECK (alphaOf (*crossfeed) > 0.9f);
    CHECK (alphaOf (*room) < 0.5f);
    ui::BoostPanel panel (controller);
    panel.setSize (960, 250);
    const auto chip = [&] (const char* text) {
        for (int frame = 0; frame < 15; ++frame) // the chips follow every 15th frame
            panel.update ({});
        for (const auto& s : panel.getActiveStages())
            if (s.text == text)
                return true;
        return false;
    };
    CHECK (chip ("Studio Monitors waits"));

    // Marked: it plays, and the crossfeed's knobs dim.
    REQUIRE (controller.setOutputHeadphones (true));
    rack.updateFromEngine();
    CHECK (controller.getStudioMonitorsState (music) == State::Playing);
    CHECK (card->getNoteText().startsWith ("Studio Monitors plays"));
    CHECK (alphaOf (*crossfeed) < 0.5f);
    CHECK (alphaOf (*room) > 0.9f);
    CHECK (! chip ("Studio Monitors waits"));
    room->setValue (0.8, juce::sendNotificationSync);
    CHECK_NEAR (store.get (SpatialMonitorsRoom), 0.8, 1.0e-6);
    CHECK (card->getBounds() == bounds); // off, waiting or playing: nothing moves

    // Gaming, and the output changing under it.
    store.set (Mode, static_cast<float> (ModeValue::Gaming));
    CHECK (controller.getStudioMonitorsState (music) == State::NotInGaming);
    store.set (Mode, static_cast<float> (ModeValue::Music));
    controller.simulateOutputDevice (kSpeakers, 48000.0, 2);
    rack.updateFromEngine();
    CHECK (card->getNoteText().contains ("mark this output as headphones"));
    store.set (SpatialMonitors, 0.0f);
    CHECK (controller.getStudioMonitorsState (music) == State::Off);
    CHECK (! chip ("Studio Monitors waits"));
}

TEST_CASE ("App UI: Studio Monitors (S13): Settings > Audio marks the output as headphones; the Correction page says that a curve is left alone")
{
    const flubapptest::TempFolder temp;
    EngineController controller (headlessOptions (temp, twoOutputs()));
    controller.simulateOutputDevice (kHeadset, 48000.0, 2);
    const int music = controller.findStrip ("Music");
    ui::HotkeyHooks hooks;
    hooks.isSupported = [] { return false; };
    hooks.getFailures = [] { return juce::StringArray(); };
    hooks.reRegister = [] {};
    ui::SettingsDialog settings (controller, hooks, [] (ui::MeterPalette) {}, ui::MeterPalette::Standard);
    settings.setSize (900, 700);
    settings.showPage (ui::SettingsDialog::Page::Audio);
    const auto find = [&] (const char* text) {
        return findChild<juce::ToggleButton> (settings, [text] (juce::ToggleButton& b) { return b.getButtonText().startsWith (text); });
    };
    auto* headphones = find ("This output is headphones");
    auto* enhancement = find ("Headset enhancement");
    REQUIRE (headphones != nullptr);
    REQUIRE (enhancement != nullptr);
    CHECK (headphones->isEnabled());
    CHECK (! headphones->getToggleState());
    CHECK (headphones->getWantsKeyboardFocus());
    CHECK (headphones->getTooltip().contains ("speakers"));
    CHECK (! headphones->getBounds().intersects (enhancement->getBounds()));
    headphones->setToggleState (true, juce::sendNotificationSync);
    if (! controller.isOutputHeadphones()) // onClick: the click's own path
    {
        headphones->setToggleState (false, juce::dontSendNotification);
        headphones->triggerClick();
        flubapptest::pumpMessagesUntil ([&] { return controller.isOutputHeadphones(); }, 2000);
    }
    CHECK (controller.isOutputHeadphones());
    writeSnapshot (settings, "studio-monitors-settings-audio.png");

    // The correction page's line: only with a curve on and the speakers playing.
    juce::String error;
    REQUIRE (controller.importDeviceCorrectionText ("Preamp: -3.0 dB\nFilter 1: ON PK Fc 3000 Hz Gain 3.0 dB Q 1.0\n", "headset.txt", error));
    const auto info = controller.getDeviceCorrection();
    CHECK (ui::SettingsDialog::describeCorrectionWithMonitors (info, false).isEmpty());
    CHECK (ui::SettingsDialog::describeCorrectionWithMonitors (info, true).contains ("does not say which target"));
    auto off = info;
    off.enabled = false;
    CHECK (ui::SettingsDialog::describeCorrectionWithMonitors (off, true).isEmpty());
    controller.getParams (music).set (SpatialMonitors, 1.0f);
    CHECK (controller.getStudioMonitorsState (music) == State::Playing);
    const auto before = controller.getHost().getDeviceCorrection();
    settings.showPage (ui::SettingsDialog::Page::Correction);
    writeSnapshot (settings, "studio-monitors-settings-correction.png");
    CHECK (controller.getHost().getDeviceCorrection() == before); // the curve is not touched

    if (juce::SystemStats::getEnvironmentVariable ("FLUB_APP_TEST_SNAPSHOT_DIR", {}).isNotEmpty())
    {
        controller.setSelectedStrip (music);
        controller.getParams (music).set (SpatialOn, 1.0f);
        ui::MainComponent main (controller);
        main.setSize (1500, 950);
        main.setView (AppSettings::MainView::Advanced, false);
        main.getRack().updateFromEngine();
        main.getRack().scrollToCard ("spatial");
        auto* card = findChild<ui::ModuleCard> (main, [] (ui::ModuleCard& c) { return c.getDescriptor().id == "spatial"; });
        REQUIRE (card != nullptr);
        writeSnapshot (*card, "studio-monitors-card-playing.png");
        controller.simulateOutputDevice (kSpeakers, 48000.0, 2);
        main.getRack().updateFromEngine();
        writeSnapshot (*card, "studio-monitors-card-waiting.png");
        writeSnapshot (main, "studio-monitors-main.png");
    }
}
