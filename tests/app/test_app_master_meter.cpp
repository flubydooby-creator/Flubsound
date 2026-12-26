// App-level tests for docs/13 S15: the MASTER meter (the mix as it leaves for
// the device), PLR and the provisional LRA in the strip's LOUDNESS panel, the
// latency per path into the device and the read-only SIGNAL PATH block.
//
// The opt-in case "signal path of this PC's endpoints" prints what Windows
// reports for every active endpoint (read only: no stream is opened, nothing
// is changed); it runs only with FLUB_TEST_REAL_ENDPOINTS=1.
#include "AppTestSupport.h"

#include "engine/AudioEngineHost.h"
#include "engine/EngineController.h"
#include "platform/PlatformServices.h"
#include "ui/HeaderBar.h"
#include "ui/LoudnessPanel.h"
#include "ui/MainComponent.h"
#include "ui/MasterMeterPanel.h"
#include "ui/MeterSnapshot.h"
#include "ui/SettingsDialog.h"
#include "ui/SignalPathPanel.h"

#include "flub/analysis/LoudnessMeter.h"
#include "flub/engine/Parameters.h"

#include <juce_audio_devices/juce_audio_devices.h>

#include <array>
#include <cmath>
#include <cstdint>
#include <iostream>
#include <thread>
#include <vector>

using namespace flub::app;
using View = AppSettings::MainView;

namespace
{
constexpr double kRate = 48000.0;
constexpr int kBlock = 512;
constexpr double kPi = juce::MathConstants<double>::pi;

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

/** Independent white noise per strip and channel (strips 0 and 1), or a
    1 kHz sine on strip 1 only. */
class TestSource final : public StripSignalSource
{
public:
    enum class Kind
    {
        NoiseOnTwoStrips,
        SineOnMusic
    };
    TestSource (Kind k, float amp) : kind (k), amplitude (amp) {}

    bool renderStrip (int strip, const flub::AudioBlock& block) override
    {
        if (kind == Kind::SineOnMusic)
        {
            if (strip != 1)
                return false;
            for (int i = 0; i < block.numSamples; ++i, ++n)
                block.channel (0)[i] = block.channel (1)[i] =
                    amplitude * static_cast<float> (std::sin (2.0 * kPi * 1000.0 * static_cast<double> (n) / kRate));
            return true;
        }
        if (strip != 0 && strip != 1)
            return false;
        auto& seeds = state[static_cast<size_t> (strip)];
        for (int c = 0; c < 2; ++c)
            for (int i = 0; i < block.numSamples; ++i)
                block.channel (c)[i] = amplitude * (2.0f * uniform (seeds[static_cast<size_t> (c)]) - 1.0f);
        return true;
    }

private:
    static float uniform (uint32_t& s) noexcept
    {
        s ^= s << 13;
        s ^= s >> 17;
        s ^= s << 5;
        return static_cast<float> (s >> 8) / 16777216.0f;
    }

    Kind kind;
    float amplitude;
    int64_t n = 0;
    std::array<std::array<uint32_t, 2>, 2> state { { { 0x12345678u, 0x9e3779b9u }, { 0x7f4a7c15u, 0x2545f491u } } };
};

void bypassStrip (AudioEngineHost& host, int strip)
{
    auto& store = host.getMixEngine().params (strip);
    store.set (flub::param::Bank::A, flub::param::BypassAll, 1.0f);
    store.set (flub::param::Bank::B, flub::param::BypassAll, 1.0f);
}

/** Renders `seconds` with the caller's stereo output buffers, so the MASTER
    meter runs as it does on the device buffer. */
void render (AudioEngineHost& host, StripSignalSource& source, double seconds)
{
    std::array<std::vector<float>, 2> data { std::vector<float> (kBlock), std::vector<float> (kBlock) };
    std::array<float*, 2> outputs { data[0].data(), data[1].data() };
    const int blocks = static_cast<int> (seconds * kRate / kBlock);
    for (int b = 0; b < blocks; ++b)
        host.renderOffline (source, kBlock, outputs.data(), 2);
}

double powerSumLufs (double a, double b) { return 10.0 * std::log10 (std::pow (10.0, a / 10.0) + std::pow (10.0, b / 10.0)); }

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

/** Stands in for a platform::ProcessLoopbackCapture: the test delivers a
    stereo 440 Hz sine itself. */
class FakeCapture final : public flub::platform::ProcessLoopbackCapture
{
public:
    bool isSupported() const override { return true; }
    bool start (uint32_t, bool, double, int numChannels, FrameCallback frameCallback, std::string&) override
    {
        channels = numChannels;
        callback = std::move (frameCallback);
        running = true;
        return true;
    }
    void stop() override { running = false; }
    bool isRunning() const override { return running; }

    void deliver (int numFrames)
    {
        packet.resize (static_cast<size_t> (numFrames * channels));
        for (int i = 0; i < numFrames; ++i, ++frame)
            for (int c = 0; c < channels; ++c)
                packet[static_cast<size_t> (i * channels + c)] =
                    0.25f * static_cast<float> (std::sin (2.0 * kPi * 440.0 * static_cast<double> (frame) / kRate));
        if (running && callback != nullptr)
            callback (packet.data(), numFrames, channels);
    }

private:
    FrameCallback callback;
    std::vector<float> packet;
    int channels = 2;
    int64_t frame = 0;
    bool running = false;
};

flub::platform::EndpointSignalPath fakeEndpoint (const char* name, double mixRate, double deviceRate, int deviceBits)
{
    flub::platform::EndpointSignalPath p;
    p.known = true;
    p.name = name;
    p.id = "{0.0.0.00000000}.{fake}";
    p.mixRate = mixRate;
    p.mixChannels = 2;
    p.mixBits = 32;
    p.mixFloat = true;
    p.deviceRate = deviceRate;
    p.deviceChannels = 2;
    p.deviceBits = deviceBits == 24 ? 32 : deviceBits;
    p.deviceValidBits = deviceBits;
    p.effects = flub::platform::EndpointSignalPath::Effects::Allowed;
    p.effectsName = "Microsoft Audio Home Theater Effects";
    p.spatial = flub::platform::EndpointSignalPath::Spatial::Off;
    return p;
}
} // namespace

// =============================================================================
// MASTER meter: where it reads
// =============================================================================
TEST_CASE ("App: MASTER meter reads the summed mix after the strip gains; the strip's own meter reads before them")
{
    AudioEngineHost host;
    host.prepareOffline (kRate, kBlock);
    bypassStrip (host, 0);
    bypassStrip (host, 1);
    TestSource source (TestSource::Kind::NoiseOnTwoStrips, 0.1f);

    // Two strips of uncorrelated noise at equal loudness: the device gets
    // their power sum, +3.01 LU over either strip alone.
    render (host, source, 0.5); // settle the smoothers, then measure from a reset
    const auto measurements = host.getMasterMeter().read().resets;
    host.resetMasterMeter();
    render (host, source, 3.2);
    ui::MeterSnapshot game, music;
    game.read (host.getMixEngine().chain (0).meters());
    music.read (host.getMixEngine().chain (1).meters());
    auto master = host.getMasterMeter().read();
    const double expected = powerSumLufs (game.shortTermLufs, music.shortTermLufs);
    std::cerr << "    strips S " << game.shortTermLufs << " / " << music.shortTermLufs << " LUFS -> MASTER S " << master.shortTermLufs
              << " (power sum " << expected << "), I " << master.integratedLufs << ", " << master.measuredSeconds << " s\n";
    CHECK_NEAR (master.shortTermLufs, expected, 0.15);
    CHECK_NEAR (master.integratedLufs, expected, 0.15);
    CHECK (master.resets == measurements + 1);
    CHECK_NEAR (master.measuredSeconds, 3.2, 0.02);

    // The Music strip's gain at -6 dB: the MASTER meter follows (its power
    // a quarter), the strip's own short-term loudness does not move.
    const float musicBefore = music.shortTermLufs;
    host.setStripGainDb (1, -6.0f);
    render (host, source, 0.5);
    host.resetMasterMeter();
    render (host, source, 3.2);
    game.read (host.getMixEngine().chain (0).meters());
    music.read (host.getMixEngine().chain (1).meters());
    master = host.getMasterMeter().read();
    const double expectedDown = powerSumLufs (game.shortTermLufs, music.shortTermLufs - 6.02);
    std::cerr << "    Music at -6 dB: strip S " << music.shortTermLufs << " LUFS, MASTER S " << master.shortTermLufs << " (expected "
              << expectedDown << ")\n";
    CHECK_NEAR (music.shortTermLufs, musicBefore, 0.2);
    CHECK_NEAR (master.shortTermLufs, expectedDown, 0.15);
    CHECK (master.resets == measurements + 2);
}

TEST_CASE ("App: MASTER meter - the master limiter holds the device's true peak; PLR is TP max - I")
{
    AudioEngineHost host;
    host.prepareOffline (kRate, kBlock);
    bypassStrip (host, 1);
    host.setStripGainDb (1, 12.0f); // a full-scale sine 12 dB over: only the master limiter stands between it and the device
    TestSource source (TestSource::Kind::SineOnMusic, 1.0f);
    render (host, source, 0.5);
    host.resetMasterMeter();
    render (host, source, 2.0);
    const auto master = host.getMasterMeter().read();
    std::cerr << "    MASTER TP max " << master.truePeakMaxDb << " dBTP, I " << master.integratedLufs << " LUFS, PLR " << master.plrDb() << "\n";
    // The master limiter's ceiling is -1 dBTP (its known true-peak overs, up
    // to +0.9 dB, are on full-band material: docs/13, "Measured, but not
    // worth doing first"); on this 1 kHz sine it holds it: -1.05 dBTP. The
    // first build read -0.22 dBTP here: its reset cleared the true-peak
    // interpolator, which rang on the limited sine (fixed 2026-12-10).
    CHECK_LE (master.truePeakMaxDb, -0.9f);
    CHECK_GE (master.truePeakMaxDb, -1.5f);
    CHECK_NEAR (master.plrDb(), master.truePeakMaxDb - master.integratedLufs, 1.0e-4);
    // A 1 kHz sine's peak equals its loudness (BS.1770's calibration), so its
    // PLR is 0 within the 4x grid and the limiter's gain ripple (-0.004).
    CHECK_NEAR (master.plrDb(), 0.0f, 0.05f);
}

TEST_CASE ("App: MASTER meter - the device callback meters the device buffer, a restart at the same rate keeps the measurement")
{
    const flubapptest::TempFolder temp;
    EngineController controller (headlessOptions (temp));
    auto& host = controller.getHost();
    FakeCapture* capture = nullptr;
    host.setCaptureFactory ([&capture]
                            {
                                auto c = std::make_unique<FakeCapture>();
                                capture = c.get();
                                return c;
                            });
    PlainDevice device;
    host.audioDeviceAboutToStart (&device);
    juce::String error;
    REQUIRE (host.startProcessCapture (1, 4242, error) >= 0); // Music strip
    REQUIRE (capture != nullptr);

    // An independent BS.1770 meter on exactly the buffers handed to the device.
    flub::LoudnessMeter reference;
    reference.prepare (kRate, 2);
    const auto runCallbacks = [&] (int count)
    {
        std::thread deviceThread ([&]
        {
            std::array<std::vector<float>, 2> data { std::vector<float> (kBlock), std::vector<float> (kBlock) };
            std::array<float*, 2> outputs { data[0].data(), data[1].data() };
            const juce::AudioIODeviceCallbackContext context {};
            int64_t sample = 0, captured = 0;
            for (int b = 0; b < count; ++b)
            {
                while (captured < sample + 2 * kBlock)
                {
                    capture->deliver (480);
                    captured += 480;
                }
                host.audioDeviceIOCallbackWithContext (nullptr, 0, outputs.data(), 2, kBlock, context);
                flub::AudioBlock block;
                block.numSamples = kBlock;
                block.numChannels = 2;
                block.ch[0] = outputs[0];
                block.ch[1] = outputs[1];
                reference.process (block);
                sample += kBlock;
            }
        });
        deviceThread.join();
    };
    runCallbacks (300); // 3.2 s
    auto r = host.getMasterMeter().read();
    std::cerr << "    callback: MASTER I " << r.integratedLufs << " / reference " << reference.getIntegratedLufs() << " LUFS, M "
              << r.momentaryLufs << " / " << reference.getMomentaryLufs() << ", " << r.measuredSeconds << " s\n";
    REQUIRE (r.integratedLufs > -70.0f);
    CHECK_NEAR (r.integratedLufs, reference.getIntegratedLufs(), 0.01);
    CHECK_NEAR (r.momentaryLufs, reference.getMomentaryLufs(), 0.01);
    CHECK_NEAR (r.measuredSeconds, 300.0 * kBlock / kRate, 1.0e-6);

    // A device restart at the same rate keeps what was integrated.
    host.audioDeviceStopped();
    host.audioDeviceAboutToStart (&device);
    const auto kept = host.getMasterMeter().read();
    CHECK (kept.integratedLufs == r.integratedLufs);
    CHECK (kept.measuredSeconds == r.measuredSeconds);
    CHECK (kept.resets == r.resets);

    // Reset: taken at the next callback.
    const auto measurements = kept.resets;
    host.resetMasterMeter();
    runCallbacks (1);
    r = host.getMasterMeter().read();
    CHECK (r.resets == measurements + 1);
    CHECK_NEAR (r.measuredSeconds, kBlock / kRate, 1.0e-6);
    CHECK (r.truePeakMaxDb <= r.truePeakDb + 1.0e-6f); // the hold restarted with this block

    host.audioDeviceStopped();
    host.stopAllCaptures();
}

// =============================================================================
// MASTER meter: the panel and where MainComponent puts it
// =============================================================================
TEST_CASE ("App: MasterMeterPanel formats LRA (provisional for 60 s), PLR and the duration, and shows what it was given")
{
    using ui::MasterMeterPanel;
    CHECK (MasterMeterPanel::formatRange (6.34f, 12.0) == "~6.3");
    CHECK (MasterMeterPanel::formatRange (6.34f, 59.9) == "~6.3");
    CHECK (MasterMeterPanel::formatRange (6.34f, 60.0) == "6.3");
    CHECK (MasterMeterPanel::formatPlr (-1.0f, -14.0f) == "13.0");
    CHECK (MasterMeterPanel::formatPlr (-1.0f, -160.0f) == "--"); // no integrated loudness yet
    CHECK (MasterMeterPanel::formatPlr (-160.0f, -14.0f) == "--"); // no peak
    CHECK (MasterMeterPanel::formatDuration (45.0) == "45 s");
    CHECK (MasterMeterPanel::formatDuration (134.0) == "2 min 14 s");

    flub::MasterMeter::Readings r;
    r.momentaryLufs = -14.2f;
    r.shortTermLufs = -13.9f;
    r.integratedLufs = -14.0f;
    r.loudnessRangeLu = 6.3f;
    r.truePeakMaxDb = -1.0f;
    r.measuredSeconds = 30.0;
    ui::MasterMeterPanel panel;
    panel.setSize (251, 128);
    panel.update (r, 0.1);
    CHECK (panel.getShown().integratedLufs == -14.0f);
    const auto text = MasterMeterPanel::describe (r);
    std::cerr << "    " << text << "\n";
    CHECK (text.contains ("-14.0"));
    CHECK (text.contains ("13.0")); // PLR
    CHECK (text.contains ("provisional"));

    int resets = 0;
    panel.onResetRequested = [&resets] { ++resets; };
    panel.getResetButton().onClick();
    CHECK (resets == 1);
}

TEST_CASE ("App UI: MainComponent puts the MASTER meter under the right column in the history row, its Reset resets the host's meter")
{
    const flubapptest::TempFolder temp;
    EngineController controller (headlessOptions (temp));
    controller.getPresetManager().setUserPresetFolder (temp.file ("Presets"));
    ui::MainComponent main (controller);
    main.setView (View::Advanced, false);

    main.setSize (1280, 820);
    auto& master = main.getMasterMeterPanel();
    auto& loudness = main.getLoudnessPanel();
    auto& history = main.getHistory();
    REQUIRE (master.isVisible());
    CHECK (history.isVisible());
    CHECK (master.getX() == loudness.getX());
    CHECK (master.getRight() == loudness.getRight());
    CHECK (master.getY() >= loudness.getBottom());
    CHECK (master.getY() == history.getY());
    CHECK (master.getHeight() == history.getHeight());
    CHECK (history.getRight() < master.getX());
    CHECK (loudness.getHeight() == 398); // the right column above it did not move (test_app_ui_reflow)
    std::cerr << "    1280 x 820: MASTER " << master.getBounds().toString() << ", history " << history.getBounds().toString() << "\n";

    main.setSize (1280, 690); // below 700 px: both left out, as the history alone was
    CHECK (! master.isVisible());
    CHECK (! history.isVisible());
    main.setSize (1280, 820);
    CHECK (master.isVisible());

    // Reset reaches the host's meter (taken at its next block).
    TestSource source (TestSource::Kind::SineOnMusic, 0.1f);
    auto& host = controller.getHost();
    render (host, source, 0.2);
    const auto before = host.getMasterMeter().read().resets;
    master.getResetButton().onClick();
    render (host, source, 0.02);
    CHECK (host.getMasterMeter().read().resets == before + 1);
}

// =============================================================================
// LOUDNESS panel: PLR always, LRA provisional
// =============================================================================
TEST_CASE ("App: LoudnessPanel always paints PLR and marks LRA provisional for the first 60 s")
{
    ui::LoudnessPanel panel;
    panel.setSize (251, 328);
    ui::MeterSnapshot s;
    s.active = true;
    s.momentaryLufs = s.shortTermLufs = -14.0f;
    s.integratedLufs = -14.0f;
    s.loudnessRangeLu = 6.3f;
    s.outTruePeakMaxDb = -1.0f;
    s.loudnessSeconds = 20.0f;
    const auto paintRow = [&panel]
    {
        juce::Image image (juce::Image::ARGB, panel.getWidth(), panel.getHeight(), true);
        juce::Graphics g (image);
        panel.paintEntireComponent (g, true);
        return panel.getPaintedLoudnessRow();
    };
    for (int i = 0; i < 4; ++i)
        panel.update (s, 0.1);
    auto row = paintRow();
    std::cerr << "    20 s: " << row.joinIntoString (" | ") << "\n";
    CHECK (row.contains ("LRA ~6.3"));
    CHECK (row.contains ("PLR 13.0"));

    s.loudnessSeconds = 61.0f;
    panel.update (s, 0.1);
    row = paintRow();
    std::cerr << "    61 s: " << row.joinIntoString (" | ") << "\n";
    CHECK (row.contains ("LRA 6.3"));
    CHECK (row.contains ("PLR 13.0"));

    s.integratedLufs = -160.0f; // a new measurement: no integrated loudness yet
    s.loudnessSeconds = 0.5f;
    panel.update (s, 0.1);
    row = paintRow();
    CHECK (row.contains ("PLR --"));

    // The narrow right column (220 px at 800 x 560) still shows PLR; TP goes first.
    panel.setSize (220, 274);
    s.integratedLufs = -14.0f;
    panel.update (s, 0.1);
    row = paintRow();
    std::cerr << "    220 px: " << row.joinIntoString (" | ") << "\n";
    CHECK (row.contains ("PLR 13.0"));
}

// =============================================================================
// Latency per path (docs/13 S15 (d))
// =============================================================================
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
    FakeCapture* capture = nullptr;
    host.setCaptureFactory ([&capture]
                            {
                                auto c = std::make_unique<FakeCapture>();
                                capture = c.get();
                                return c;
                            });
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

// =============================================================================
// SIGNAL PATH (docs/13 S15 (c)), read only
// =============================================================================
TEST_CASE ("App: signal path text - resampling, the device format, effects and spatial sound from fake endpoints")
{
    using Entry = ui::SignalPathPanel::Entry;
    using flub::platform::EndpointSignalPath;
    CHECK (ui::SignalPathPanel::formatRate (48000.0) == "48 kHz");
    CHECK (ui::SignalPathPanel::formatRate (44100.0) == "44.1 kHz");
    CHECK (ui::SignalPathPanel::formatRate (22050.0) == "22.05 kHz");

    Entry output;
    output.role = Entry::Role::Output;
    output.label = "Output";
    output.deviceName = "Speakers (Stealth 600PC Gen 3)";
    output.streamRate = 48000.0;
    auto headset = fakeEndpoint ("Speakers (Stealth 600PC Gen 3)", 48000.0, 48000.0, 24);
    auto t = ui::SignalPathPanel::describe (output, headset, "Windows Audio");
    std::cerr << "    " << t.replace ("\n", "\n    ") << "\n";
    CHECK (t.startsWith ("Output: Speakers (Stealth 600PC Gen 3)\n"));
    CHECK (t.contains ("Windows mixes at 48 kHz, 32-bit float, 2 ch; the device takes 48 kHz, 24-bit (in 32), 2 ch."));
    CHECK (t.contains ("Flubsound plays at 48 kHz: Windows does not resample."));
    CHECK (t.contains ("Effects: allowed to run (Microsoft Audio Home Theater Effects). Spatial sound: off."));

    // Flubsound at 44.1 kHz into a 48 kHz endpoint: Windows resamples.
    output.streamRate = 44100.0;
    t = ui::SignalPathPanel::describe (output, headset, "Windows Audio");
    CHECK (t.contains ("Flubsound plays at 44.1 kHz: Windows resamples 44.1 kHz -> 48 kHz."));

    // Enhancements switched off, a spatial format on.
    headset.effects = EndpointSignalPath::Effects::Off;
    headset.spatial = EndpointSignalPath::Spatial::On;
    t = ui::SignalPathPanel::describe (output, headset, "Windows Audio");
    CHECK (t.contains ("Effects: installed, switched off (Audio enhancements: Off). Spatial sound: ON"));
    headset.effects = EndpointSignalPath::Effects::None;
    CHECK (ui::SignalPathPanel::describe (output, headset, "Windows Audio").contains ("Effects: none installed."));

    // Exclusive mode and ASIO bypass Windows' mix.
    output.streamRate = 48000.0;
    CHECK (ui::SignalPathPanel::describe (output, headset, "Windows Audio (Exclusive Mode)").contains ("Exclusive mode: Flubsound's 48 kHz stream goes straight to the device"));
    CHECK (ui::SignalPathPanel::describe (output, headset, "ASIO").contains ("ASIO: the driver gets Flubsound's stream directly"));

    // An app capture: the app's endpoint at 48 kHz, the capture at 44.1 kHz.
    Entry edge;
    edge.role = Entry::Role::AppCapture;
    edge.label = "Microsoft Edge (Music strip)";
    edge.endpointId = "{0.0.0.00000000}.{fake}";
    edge.streamRate = 44100.0;
    t = ui::SignalPathPanel::describe (edge, fakeEndpoint ("Digital Audio (S/PDIF) (High Definition Audio Device)", 48000.0, 48000.0, 16), "Windows Audio");
    std::cerr << "    " << t.replace ("\n", "\n    ") << "\n";
    CHECK (t.startsWith ("Microsoft Edge (Music strip) plays to Digital Audio (S/PDIF) (High Definition Audio Device)\n"));
    CHECK (t.contains ("the device: 48 kHz, 16-bit, 2 ch"));
    CHECK (t.contains ("Flubsound captures at 44.1 kHz: Windows resamples 48 kHz -> 44.1 kHz."));

    // Not readable (macOS, Linux, a non-Windows endpoint).
    EndpointSignalPath none;
    none.error = "not available on this system";
    CHECK (ui::SignalPathPanel::describe (output, none, "CoreAudio").endsWith ("\nNot available: not available on this system."));
}

TEST_CASE ("App: Settings > Audio puts SIGNAL PATH under LATENCY and reads the endpoints again only when they change")
{
    const flubapptest::TempFolder temp;
    EngineController controller (headlessOptions (temp));
    ui::HotkeyHooks hooks;
    hooks.isSupported = [] { return false; };
    hooks.getFailures = [] { return juce::StringArray(); };
    hooks.reRegister = [] {};
    ui::SettingsDialog settings (controller, hooks, [] (ui::MeterPalette) {}, ui::MeterPalette::Standard);
    settings.showPage (ui::SettingsDialog::Page::Audio);
    settings.setSize (780, 600);
    auto* panel = settings.getAudioSignalPathPanel();
    REQUIRE (panel != nullptr);

    int calls = 0;
    panel->setQuery ([&calls] (const ui::SignalPathPanel::Entry& e)
                     {
                         ++calls;
                         return fakeEndpoint (e.deviceName.toRawUTF8(), 48000.0, 48000.0, 24);
                     });
    // Headless: no device is open, so nothing is read.
    CHECK (calls == 0);
    CHECK (panel->getText().contains ("No audio device is open."));
    const auto latency = settings.getAudioLatencyPanelBounds();
    const auto block = settings.getAudioSignalPathBounds();
    CHECK (block.getY() >= latency.getBottom());
    CHECK (block.getHeight() == panel->getHeightForWidth (block.getWidth()));

    // The same entries: the 2 Hz refresh does not read them again (10 s).
    const int before = panel->getQueryCount();
    panel->refresh();
    panel->refresh();
    CHECK (panel->getQueryCount() == before);
    CHECK (latency == settings.getAudioLatencyPanelBounds()); // nothing above moved
}

TEST_CASE ("App: signal path of an unknown endpoint is not found, and nothing is read on systems without the query")
{
    const auto p = flub::platform::AudioEndpoints::querySignalPath ("No Such Endpoint (Flubsound test)", false);
    CHECK (! p.known);
    CHECK (! p.error.empty());
    std::cerr << "    " << (flub::platform::AudioEndpoints::canReadSignalPath() ? "reads" : "cannot read") << ": " << p.error << "\n";
    if (! flub::platform::AudioEndpoints::canReadSignalPath())
    {
        CHECK (p.error == "not available on this system");
        CHECK (flub::platform::AudioEndpoints::querySignalPaths (false).empty());
    }
    const auto byId = flub::platform::AudioEndpoints::querySignalPathById ("{0.0.0.00000000}.{00000000-0000-0000-0000-000000000000}");
    CHECK (! byId.known);
}

TEST_CASE ("App: signal path of this PC's endpoints (opt-in FLUB_TEST_REAL_ENDPOINTS=1, read only)")
{
    if (juce::SystemStats::getEnvironmentVariable ("FLUB_TEST_REAL_ENDPOINTS", {}) != "1")
    {
        std::cerr << "    skipped (set FLUB_TEST_REAL_ENDPOINTS=1 to print this PC's endpoints)\n";
        return;
    }
    for (const bool capture : { false, true })
        for (const auto& p : flub::platform::AudioEndpoints::querySignalPaths (capture))
        {
            ui::SignalPathPanel::Entry e;
            e.role = capture ? ui::SignalPathPanel::Entry::Role::DeviceInput : ui::SignalPathPanel::Entry::Role::Output;
            e.label = capture ? "Input" : "Output";
            e.deviceName = p.name;
            e.streamRate = 48000.0;
            std::cerr << "    " << ui::SignalPathPanel::describe (e, p, "Windows Audio").replace ("\n", "\n      ") << "\n";
            std::cerr << "      id " << p.id << "; mix " << p.mixRate << " Hz / " << p.mixBits << (p.mixFloat ? " float" : " int") << " / "
                      << p.mixChannels << " ch; device " << p.deviceRate << " Hz / " << p.deviceBits << " (" << p.deviceValidBits
                      << " valid) / " << p.deviceChannels << " ch; effects " << static_cast<int> (p.effects) << " '" << p.effectsName
                      << "'; spatial " << static_cast<int> (p.spatial) << "\n";
            CHECK (p.known);
        }
}
