// App-level tests: docs/13 S12, a silent device (AudioEngineHost::
// setDeviceSilent, --device-soak --silent-device): every sample the device is
// handed is exactly 0 - from its first callback to its last, over stops,
// restarts, a sample-rate and a size change, a device error, a device under
// another name, a latency probe and an engine that is not ready - while the
// output tap and the master meter still hear the engine.
// Fake devices only.
#include "AppTestSupport.h"

#include "engine/AudioEngineHost.h"
#include "engine/LatencyMeasurement.h"
#include "engine/TestSignalGenerator.h"
#include "shell/DeviceSoak.h"

#include <array>
#include <cmath>
#include <limits>
#include <memory>
#include <vector>

using namespace flub::app;

namespace
{
/** A device object for audioDeviceAboutToStart (its name and format). */
class NamedDevice final : public juce::AudioIODevice
{
public:
    NamedDevice (const juce::String& deviceName, double sampleRate, int block) : juce::AudioIODevice (deviceName, "Fake type"), rate (sampleRate), size (block) {}

    juce::StringArray getOutputChannelNames() override { return { "Left", "Right" }; }
    juce::StringArray getInputChannelNames() override { return {}; }
    juce::Array<double> getAvailableSampleRates() override { return { rate }; }
    juce::Array<int> getAvailableBufferSizes() override { return { size }; }
    int getDefaultBufferSize() override { return size; }
    juce::String open (const juce::BigInteger&, const juce::BigInteger&, double, int) override { return {}; }
    void close() override {}
    bool isOpen() override { return true; }
    void start (juce::AudioIODeviceCallback*) override {}
    void stop() override {}
    bool isPlaying() override { return true; }
    juce::String getLastError() override { return {}; }
    int getCurrentBufferSizeSamples() override { return size; }
    double getCurrentSampleRate() override { return rate; }
    int getCurrentBitDepth() override { return 32; }
    juce::BigInteger getActiveOutputChannels() const override { return 3; }
    juce::BigInteger getActiveInputChannels() const override { return {}; }
    int getOutputLatencyInSamples() override { return size; }
    int getInputLatencyInSamples() override { return 0; }

private:
    const double rate;
    const int size;
};

/** Runs callbacks the way a backend does and looks at every sample handed
    over. The buffers start as NaN, so a sample nobody wrote is seen too. */
struct Device
{
    AudioEngineHost& host;
    int64_t samples = 0, notZero = 0;

    void run (int block, int callbacks, int channels = 2)
    {
        std::vector<std::vector<float>> out (static_cast<size_t> (channels), std::vector<float> (static_cast<size_t> (block)));
        std::vector<float*> outs;
        for (auto& o : out)
            outs.push_back (o.data());
        for (int b = 0; b < callbacks; ++b)
        {
            for (auto& o : out)
                std::fill (o.begin(), o.end(), std::numeric_limits<float>::quiet_NaN());
            host.audioDeviceIOCallbackWithContext (nullptr, 0, outs.data(), channels, block, juce::AudioIODeviceCallbackContext {});
            for (const auto& o : out)
                for (const float v : o)
                {
                    ++samples;
                    notZero += v == 0.0f ? 0 : 1; // a NaN is not 0 either
                }
        }
    }
};

/** The loudest sample in the tap (emptied). */
float tapPeak (flub::StreamTap& tap)
{
    flub::StreamTap::Chunk chunk;
    float peak = 0.0f;
    while (tap.read (chunk))
        for (int i = 0; i < 2 * chunk.numFrames; ++i)
            peak = std::max (peak, std::abs (chunk.samples[i]));
    return peak;
}
} // namespace

TEST_CASE ("App: S12 silent device: every sample handed over is 0 from the first callback to the last, in every state, while the tap hears the engine")
{
    AudioEngineHost host;
    host.setDeviceWatcher (nullptr);
    host.setAutomaticBufferSize (false);
    host.setDeviceSilent (true); // before any device runs, as the soak does
    CHECK (host.isDeviceSilent());
    TestSignalGenerator generator (48000.0);
    generator.setProgramme (0, TestSignalGenerator::Programme::Game71, 0.0f);
    generator.setProgramme (1, TestSignalGenerator::Programme::Music, 0.0f);
    flub::StreamTap tap;
    tap.prepare (96000);
    host.setOutputTap (&tap);
    host.setDeviceSignalSource (&generator);
    Device device { host };

    // A callback before any start, the first ones after it, a run.
    device.run (480, 2);
    NamedDevice first ("Out", 48000.0, 480);
    host.audioDeviceAboutToStart (&first);
    device.run (480, 1);
    device.run (480, 60);
    CHECK (tapPeak (tap) > 0.05f); // the engine plays
    CHECK (host.getMasterMeter().read().momentaryLufs > -60.0f);

    // Other channel counts and block sizes than announced.
    device.run (480, 5, 1);
    device.run (480, 5, 8);
    device.run (64, 20);
    device.run (1024, 5);

    // A latency probe writes to the device by itself: not here.
    auto loud = latency::liveProbeSettings (48000.0);
    loud.leadInSeconds = 0.0;
    auto session = std::make_unique<latency::ProbeSession> (loud, latency::Path::DeviceOnly, 1, 2);
    const auto* probe = session.get();
    tapPeak (tap);
    REQUIRE (host.startLatencyProbe (session));
    device.run (480, 30);
    CHECK (probe->position() > 0);     // it ran ...
    CHECK (tapPeak (tap) > 0.001f);    // ... and the tap heard its sweep
    host.cancelLatencyProbe();

    // The late callback a backend may still make after its stop, an error,
    // the next start at another rate and size, a stop, a start again.
    host.audioDeviceStopped();
    device.run (480, 2);
    host.audioDeviceError ("unplugged");
    device.run (480, 2);
    NamedDevice second ("Out", 96000.0, 256);
    host.audioDeviceAboutToStart (&second);
    device.run (256, 200);
    CHECK (tapPeak (tap) > 0.05f);
    host.audioDeviceStopped();
    host.audioDeviceAboutToStart (&first);
    device.run (480, 30);

    // A device under another name than the pinned output.
    host.audioDeviceStopped();
    host.setOutputPin ("Another Output");
    host.audioDeviceAboutToStart (&first);
    CHECK (host.isPinBlocked());
    device.run (480, 30);
    host.audioDeviceStopped();
    device.run (480, 1);

    std::cout << "    " << device.samples << " samples handed over, " << device.notZero << " of them not 0\n";
    CHECK (device.samples > 200000);
    CHECK (device.notZero == 0);

    // The same host heard: the check above is worth something.
    host.setOutputPin ({});
    host.setDeviceSilent (false);
    host.audioDeviceAboutToStart (&first);
    device.run (480, 40);
    CHECK (device.notZero > 10000);
    host.audioDeviceStopped();
    host.setDeviceSignalSource (nullptr);
    host.setOutputTap (nullptr);
}

TEST_CASE ("App: S12 silent device: the soak is silent from before its device opens, finds a fault in the engine's output all the same, and a replay stays silent")
{
    flubapptest::TempFolder folder;
    DeviceSoakOptions o;
    o.device = SoakVirtualDeviceType::kOutputName;
    o.minutes = 0.03;
    o.bufferSize = 480;
    o.sampleRate = 48000.0;
    o.seed = 7;
    o.automation = false;
    o.injectPulseAtSeconds = 1.05; // as in test_app_device_soak.cpp: a quiet moment of the programme
    o.stallAtSeconds = 0.5;        // --stall 0.5:20
    o.stallMs = 20.0;
    o.silentDevice = true;
    o.report = folder.file ("soak.json");

    EngineController controller (DeviceSoak::makeEngineOptions (o, DeviceSoak::Clock::Virtual, folder.file ("settings.xml")));
    CHECK (controller.getHost().isDeviceSilent()); // set before the device opened
    int exitCode = -1;
    {
        DeviceSoak soak (controller, o, DeviceSoak::Clock::Virtual, [&] (int code, const juce::String&) { exitCode = code; });
        juce::String error;
        REQUIRE (soak.start (error));
        flubapptest::pumpMessagesUntil ([&] { return soak.isFinished(); }, 20000);
        const auto report = soak.getReport();
        CHECK (exitCode == 1); // the pulse
        CHECK (static_cast<int> (report.getProperty ("discontinuities", {}).getProperty ("click", 0)) >= 1);
        CHECK (static_cast<bool> (report.getProperty ("device", {}).getProperty ("silent", false)));
        CHECK (static_cast<bool> (report.getProperty ("config", {}).getProperty ("silentDevice", false)));
        CHECK (soak.getSummary().contains ("SILENT: it was handed zeros only"));
        // The virtual device has no buffer to run dry: said, not counted.
        CHECK (! static_cast<bool> (report.getProperty ("timing", {}).getProperty ("outputUnderruns", {}).getProperty ("measured", true)));
        CHECK (soak.getSummary().contains ("output underruns not measured"));
        CHECK (static_cast<double> (report.getProperty ("timing", {}).getProperty ("durationMaxMs", 0.0)) >= 19.0); // one callback was held back
    }
    controller.shutdown();

    DeviceSoakOptions replayed;
    std::vector<SoakAction> script;
    juce::String error;
    REQUIRE (DeviceSoak::readReplay (o.report, replayed, script, error));
    CHECK (replayed.silentDevice);
}

TEST_CASE ("App: S12 silent device: the system default output is refused all the same, in other words")
{
    juce::AudioDeviceManager manager;
    manager.addAudioDeviceType (std::make_unique<SoakVirtualDeviceType> (juce::StringArray { "Default Output", "Other Output" }));
    DeviceSoakOptions o;
    o.type = SoakVirtualDeviceType::kTypeName;
    o.device = "Default Output";
    o.silentDevice = true;
    juce::String error;
    CHECK (! DeviceSoak::resolveDevice (o, error, &manager));
    CHECK (error.contains ("is the system default output"));
    CHECK (error.contains ("would only hand it silence"));
    o.allowAudible = true;
    CHECK (DeviceSoak::resolveDevice (o, error, &manager));
    o.allowAudible = false;
    o.device = "Other Output";
    CHECK (DeviceSoak::resolveDevice (o, error, &manager));
}
