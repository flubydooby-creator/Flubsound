// App-level tests: the latency per path into the device (docs/13 S15's
// readout, the header's figure and tooltip, Settings > Processing): each
// source that feeds a strip counts only its own parts, and an open device
// input that nothing reads is in no figure. (docs/11 E42e's parts of a path:
// test_app_short_delay.cpp.)
#include "AppTestSupport.h"

#include "engine/AudioEngineHost.h"
#include "engine/EngineController.h"
#include "platform/PlatformServices.h"
#include "ui/HeaderBar.h"
#include "ui/SettingsDialog.h"

#include <juce_audio_devices/juce_audio_devices.h>

#include <iostream>
#include <memory>
#include <string>

using namespace flub::app;

namespace
{
constexpr double kRate = 48000.0;
constexpr int kBlock = 512;

EngineController::Options headlessOptions (const flubapptest::TempFolder& temp)
{
    EngineController::Options o;
    o.openAudioDevice = false;
    o.restoreState = false;
    o.enableAppRouting = false;
    o.settingsFile = temp.file ("settings.xml");
    o.persistSettings = false;
    o.foregroundAppFactory = [] { return std::unique_ptr<flub::platform::ForegroundApp>(); };
    return o;
}

/** A device for AudioEngineHost::audioDeviceAboutToStart only (not in the
    device manager), as in test_app_overload.cpp. */
class PlainDevice final : public juce::AudioIODevice
{
public:
    PlainDevice() : juce::AudioIODevice ("Fake Output", "Fake") {}

    juce::StringArray getOutputChannelNames() override { return { "Left", "Right" }; }
    juce::StringArray getInputChannelNames() override { return {}; }
    juce::Array<double> getAvailableSampleRates() override { return { kRate }; }
    juce::Array<int> getAvailableBufferSizes() override { return { kBlock }; }
    int getDefaultBufferSize() override { return kBlock; }
    juce::String open (const juce::BigInteger&, const juce::BigInteger&, double, int) override { return {}; }
    void close() override {}
    bool isOpen() override { return true; }
    void start (juce::AudioIODeviceCallback*) override {}
    void stop() override {}
    bool isPlaying() override { return true; }
    juce::String getLastError() override { return {}; }
    int getCurrentBufferSizeSamples() override { return kBlock; }
    double getCurrentSampleRate() override { return kRate; }
    int getCurrentBitDepth() override { return 32; }
    juce::BigInteger getActiveOutputChannels() const override { return juce::BigInteger (0x3); }
    juce::BigInteger getActiveInputChannels() const override { return {}; }
    int getOutputLatencyInSamples() override { return kBlock; }
    int getInputLatencyInSamples() override { return 0; }
};

/** A per-app capture that runs and delivers nothing. */
class FakeCapture final : public flub::platform::ProcessLoopbackCapture
{
public:
    bool isSupported() const override { return true; }
    bool start (uint32_t, bool, double, int, FrameCallback, std::string&) override { return running = true; }
    void stop() override { running = false; }
    bool isRunning() const override { return running; }

private:
    bool running = false;
};
} // namespace

TEST_CASE ("App: latency per path - Edge on the headset is capture + engine + device out + Windows' buffer, without the device input")
{
    // The owner's numbers (docs/13 S15): capture FIFO 20.6, engine 5.4,
    // device out 10.0 (480 samples) and 12.0 of Windows' shared buffer. (A
    // full one is 22.0: docs/11 E42e measured it.)
    CHECK_NEAR (LatencyInfo::estimateOsBufferMs ("Windows Audio", 480, 48000.0), 22.0, 1.0e-9);
    CHECK_NEAR (LatencyInfo::estimateOsBufferMs ("Windows Audio (Low Latency Mode)", 480, 48000.0), 22.0, 1.0e-9);
    CHECK (LatencyInfo::estimateOsBufferMs ("Windows Audio (Exclusive Mode)", 480, 48000.0) == 0.0);
    CHECK (LatencyInfo::estimateOsBufferMs ("ASIO", 480, 48000.0) == 0.0);
    CHECK (LatencyInfo::estimateOsBufferMs ("CoreAudio", 480, 48000.0) == 0.0);

    LatencyInfo info;
    info.valid = true;
    info.estimated = true;
    info.deviceInputMs = 10.0; // the headset microphone: open, used by no strip
    info.deviceOutputMs = 10.0;
    info.engineMs = 5.4;
    info.osBufferMs = 12.0;
    info.osBufferEstimated = true;
    info.numStrips = 2;
    info.strips[1].outputMs = 5.4;
    info.numPaths = 1;
    info.paths[0] = { LatencyInfo::Path::Source::AppCapture, 1, 20.6, 5.4, 10.0, 0.0, 12.0 };
    CHECK_NEAR (info.readoutMs(), 48.0, 1.0e-9);
    CHECK (ui::HeaderBar::formatLatencyReadout (info) == "~48.0 ms");
    CHECK (AudioEngineHost::formatTotalLatency (info) == "48.0 ms (est.)");
    const auto line = ui::HeaderBar::describeLatencyPath (info.paths[0], "Music");
    CHECK (line == "Music from app capture: capture buffer 20.6 + engine 5.4 + device out 10.0 + Windows' buffer ~12.0 = 48.0 ms");
    const auto tip = ui::HeaderBar::describeLatency (info, { "Game", "Music" });
    std::cerr << "    " << tip.replace ("\n", "\n    ") << "\n";
    CHECK (tip.contains ("\n" + line));
    CHECK (tip.contains ("The device input (10.0 ms) is open but feeds no strip, so it is on no path."));
    CHECK (! tip.contains ("device in 10.0"));
    const auto settingsText = ui::SettingsDialog::describeLatencyPaths (info, { "Game", "Music" });
    CHECK (settingsText == "Music (app capture) 48.0 ms = capture 20.6 + engine 5.4 + out 10.0 + Windows ~12.0 (estimated)");

    // A second path from the device input: the readout is the longer one.
    info.deviceInputUsed = true;
    info.numPaths = 2;
    info.paths[1] = { LatencyInfo::Path::Source::DeviceInput, 0, 10.0, 3.1, 10.0, 0.0, 12.0 };
    CHECK_NEAR (info.readoutMs(), 48.0, 1.0e-9);
    info.paths[1].engineMs = 40.0;
    CHECK_NEAR (info.readoutMs(), 72.0, 1.0e-9);
    CHECK (ui::SettingsDialog::describeLatencyPaths (info, { "Game", "Music" }).contains ("\nGame (device input) 72.0 ms = in 10.0 + engine 40.0"));

    // No source on any strip: the engine and the output only.
    info.numPaths = 0;
    info.deviceInputUsed = false;
    CHECK_NEAR (info.readoutMs(), 5.4 + 10.0 + 12.0, 1.0e-9);
    CHECK (ui::HeaderBar::describeLatency (info, {}).contains ("\nNo source feeds a strip: engine 5.4 + device out 10.0 + Windows' buffer ~12.0 = 27.4"));
}

TEST_CASE ("App: latency per path - a captured strip's path from the host has its FIFO and no device input")
{
    const flubapptest::TempFolder temp;
    EngineController controller (headlessOptions (temp));
    auto& host = controller.getHost();
    host.setCaptureFactory ([] { return std::make_unique<FakeCapture>(); });
    PlainDevice device;
    host.audioDeviceAboutToStart (&device);
    auto info = controller.getLatencyInfo();
    CHECK (info.numPaths == 0); // nothing feeds a strip (PlainDevice has no inputs)
    CHECK (! info.deviceInputUsed);
    CHECK (info.osBufferMs == 0.0); // not a Windows Audio type

    juce::String error;
    REQUIRE (host.startProcessCapture (1, 4242, error) >= 0);
    info = controller.getLatencyInfo();
    REQUIRE (info.numPaths == 1);
    const auto& p = info.paths[0];
    const auto stats = host.getCaptures().at (0).stats;
    std::cerr << "    " << ui::HeaderBar::describeLatencyPath (p, "Music") << "\n";
    CHECK (p.source == LatencyInfo::Path::Source::AppCapture);
    CHECK (p.strip == 1);
    CHECK_NEAR (p.sourceMs, static_cast<double> (stats.targetMs + stats.resamplerDelayMs), 1.0e-6);
    CHECK_GE (p.sourceMs, 1.0);
    CHECK_NEAR (p.engineMs, info.strips[1].outputMs, 1.0e-9);
    CHECK_NEAR (p.outputMs, info.deviceOutputMs, 1.0e-9);
    CHECK_NEAR (info.readoutMs(), p.totalMs(), 1.0e-9);
    host.audioDeviceStopped();
    host.stopAllCaptures();
}
