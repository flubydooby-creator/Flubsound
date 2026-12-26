// App-level tests: docs/11 E42e, the short delay.
//   * AudioEngineHost with a held-back output, captures that lock their delay
//     and an app's own output device, in ONE simulated time: the device's
//     passes, the packets of both captures and the callbacks. The sound is
//     noise, so its real end-to-end delay is measured from what the device
//     took, and the readout is held against it.
//   * An underrun, a close call, a sustained overload: what grows, that the
//     sound goes on without a seam, and that a device keeps what it needed.
//   * The switch off and on while playing; a strip that reads the device input.
//   * platform::HoldingDevice / HoldingType / PacedDeviceManager by themselves.
//   * An input device nothing reads is not opened, and opens when a strip, the
//     user or a measurement needs it.
//   * AppRouting names the output device an app has to itself.
//   * The settings (a file from before them too) and the words.
// The parts: tests/test_output_pacer.cpp, test_drift_fifo_locked.cpp,
// test_capture_lanes.cpp.
#include "AppTestSupport.h"
#include "RoutingTestFakes.h"

#include "engine/AudioEngineHost.h"
#include "engine/EngineController.h"
#include "platform/PacedOutputDevice.h"
#include "settings/AppSettings.h"
#include "shell/DeviceSoak.h"
#include "ui/HeaderBar.h"
#include "ui/LatencyPanel.h"
#include "ui/SettingsDialog.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <deque>
#include <functional>
#include <map>
#include <memory>
#include <random>
#include <thread>
#include <vector>

using namespace flub::app;
using flub::platform::HoldingDevice;
using flub::platform::HoldingType;

namespace
{
constexpr int kPeriod = 480, kBuffer = 1056;
constexpr double kRate = 48000.0;
constexpr int64_t kPeriodNs = 10000000;

/** Windows, as far as the path needs it: the output takes a period every 10
    ms, the app's own output device hands its sound to the endpoint loopback
    in the same moment, the per-process loopback `processLate` frames later. */
struct World
{
    static World*& current()
    {
        static World* w = nullptr;
        return w;
    }
    static uint64_t clock() { return 1000000000000ull + static_cast<uint64_t> (current()->now); }

    int64_t now = 0, nextPass = kPeriodNs, nextPacket = 6000000, nextService = 1000000;
    double devicePpm = 0.0;
    double stallMs = 0.0; // the next callback takes this much longer

    // The output's shared buffer, full of silence at first as JUCE leaves it.
    int queued = kBuffer;
    int64_t taken = -kBuffer; // rendered frames the device has taken
    int gaps = 0;
    std::vector<float> rendered;         // left channel
    std::deque<std::pair<int64_t, int64_t>> passes; // rendered frame a pass started with, its time

    // The app
    std::vector<float> noise;
    int64_t packets = 0;
    int processLate = 1777; // 37 ms
    double typicalMs = 37.5;
    std::vector<std::pair<int64_t, int64_t>> played; // app frame a packet started with, its time
    flub::platform::ProcessLoopbackCapture::FrameCallback process, endpoint;
    juce::StringArray endpointsOpened;
    bool endpointFails = false;
    int endpointsDied = 0; // so many of the endpoint captures opened first have ended by themselves
    bool loops = false;    // Flubsound plays to the app's own output device too: its loopback carries both
    std::function<void()> service;

    World* const previous = current();

    World()
    {
        current() = this;
        std::mt19937 rng (7);
        std::normal_distribution<float> normal (0.0f, 0.1f);
        noise.resize (1 << 17);
        for (auto& v : noise)
            v = normal (rng);
    }
    ~World() { current() = previous; }

    float app (int64_t n) const { return n >= 0 ? noise[static_cast<size_t> (n) & (noise.size() - 1)] : 0.0f; }

    void send (const flub::platform::ProcessLoopbackCapture::FrameCallback& to, int64_t first)
    {
        std::array<float, 2 * kPeriod> packet;
        for (int i = 0; i < kPeriod; ++i)
            packet[static_cast<size_t> (2 * i)] = packet[static_cast<size_t> (2 * i + 1)] = app (first + i);
        to (packet.data(), kPeriod, 2);
    }
    /** The loopback of the app's own output device: all that is played there. */
    void sendDevice (int64_t first)
    {
        std::array<float, 2 * kPeriod> packet;
        for (int i = 0; i < kPeriod; ++i)
        {
            const int64_t own = taken - kPeriod + i;
            const float flubsound = loops && own >= 0 && own < static_cast<int64_t> (rendered.size()) ? rendered[static_cast<size_t> (own)] : 0.0f;
            packet[static_cast<size_t> (2 * i)] = packet[static_cast<size_t> (2 * i + 1)] = app (first + i) + flubsound;
        }
        endpoint (packet.data(), kPeriod, 2);
    }

    /** The whole PC stands still, then everything goes on where it was. */
    void freeze (double seconds)
    {
        const auto still = static_cast<int64_t> (1.0e9 * seconds);
        for (auto* t : { &now, &nextPass, &nextPacket, &nextService })
            *t += still;
    }

    void advanceTo (int64_t t)
    {
        while (std::min ({ nextPass, nextPacket, nextService }) <= t)
        {
            if (nextPass <= nextPacket && nextPass <= nextService)
            {
                now = std::max (now, nextPass);
                const int n = std::min (queued, kPeriod);
                passes.emplace_back (taken, nextPass);
                gaps += n < kPeriod && taken > 0 ? 1 : 0; // (the silence at the start runs out once)
                queued -= n;
                taken += n;
                nextPass += static_cast<int64_t> (static_cast<double> (kPeriodNs) * (1.0 + 1.0e-6 * devicePpm));
            }
            else if (nextPacket <= nextService)
            {
                now = std::max (now, nextPacket);
                played.emplace_back (packets * kPeriod, nextPacket);
                if (endpoint)
                    sendDevice (packets * kPeriod);
                if (process)
                    send (process, packets * kPeriod - processLate);
                ++packets;
                nextPacket += kPeriodNs;
            }
            else
            {
                now = std::max (now, nextService);
                if (service)
                    service();
                nextService += 1000000ll * CaptureLanes::kServiceMs;
            }
        }
        now = std::max (now, t);
    }
};

struct SimRoom final : flub::platform::OutputRoom
{
    int bufferFrames() noexcept override { return kBuffer; }
    int queuedFrames() noexcept override { return World::current()->queued; }
    void waitForPass (int) noexcept override { World::current()->advanceTo (World::current()->nextPass + 60000); } // woken 0.06 ms later
    void wake() noexcept override {}
    uint64_t nowNs() noexcept override { return World::clock(); }
};

/** The underrun meter's reading, made inside the callback: where a slow
    callback spends its time in these tests. */
struct SimProbe final : flub::platform::OutputBufferProbe
{
    int queuedFrames() noexcept override
    {
        auto& world = *World::current();
        const int queued = world.queued;
        if (const double ms = std::exchange (world.stallMs, 0.0); ms > 0.0)
            world.advanceTo (world.now + static_cast<int64_t> (1.0e6 * ms));
        return queued;
    }
};

struct SimCapture final : flub::platform::ProcessLoopbackCapture
{
    bool running = false;
    bool isSupported() const override { return true; }
    bool start (uint32_t, bool, double, int, FrameCallback callback, std::string&) override
    {
        World::current()->process = std::move (callback);
        return running = true;
    }
    void stop() override
    {
        running = false;
        World::current()->process = nullptr;
    }
    bool isRunning() const override { return running; }
    double getTypicalDelayMs() const override { return World::current()->typicalMs; }
};

struct SimEndpoint final : flub::platform::EndpointLoopbackCapture
{
    bool running = false;
    const int before = World::current()->endpointsOpened.size();
    bool start (const std::string& id, double, int, FrameCallback callback, std::string& error) override
    {
        World::current()->endpointsOpened.add (juce::String (id));
        if (World::current()->endpointFails)
        {
            error = "no such device";
            return false;
        }
        World::current()->endpoint = std::move (callback);
        return running = true;
    }
    void stop() override
    {
        if (running)
            World::current()->endpoint = nullptr;
        running = false;
    }
    bool isRunning() const override { return running && before >= World::current()->endpointsDied; }
};

struct HostRig
{
    static constexpr const char* kSecondOutput = "Digital Output";

    World world;
    AudioEngineHost host;
    int captureId = -1;

    explicit HostRig (bool shortDelay = true)
    {
        flub::StripConfig music;
        music.name = "Music";
        host.setStripLayout ({ music });
        host.setClock (&World::clock);
        host.setShortDelay (shortDelay);
        host.setDeviceWatcher (nullptr);
        host.setAutomaticBufferSize (false);
        host.setOutputBufferProbeFactory ([] (juce::AudioIODevice&) { return std::make_unique<SimProbe>(); });
        host.setCaptureFactory ([] { return std::make_unique<SimCapture>(); });
        host.setEndpointCaptureFactory ([] { return std::make_unique<SimEndpoint>(); });
        host.getDeviceManager().addAudioDeviceType (std::make_unique<HoldingType> (
            std::make_unique<SoakVirtualDeviceType> (juce::StringArray { SoakVirtualDeviceType::kOutputName, kSecondOutput }),
            [] (juce::AudioIODevice&) { return std::make_unique<SimRoom>(); }));
        world.service = [this] { host.serviceCaptures(); };
    }

    ~HostRig()
    {
        host.closeDevice();
        host.stopAllCaptures();
    }

    void open (const juce::String& output = SoakVirtualDeviceType::kOutputName)
    {
        juce::XmlElement saved ("DEVICESETUP");
        saved.setAttribute ("deviceType", SoakVirtualDeviceType::kTypeName);
        saved.setAttribute ("audioOutputDeviceName", output);
        saved.setAttribute ("audioDeviceBufferSize", kPeriod);
        host.openDevice (&saved, 0, 2);
        REQUIRE (device() != nullptr);
        CHECK (device()->getName() == output);
    }

    /** The output stops, and this one starts (its buffer full of silence). */
    void moveTo (const juce::String& output)
    {
        host.closeDevice();
        world.queued = kBuffer;
        world.taken = renderedFrames() - kBuffer;
        open (output);
    }

    /** RMS of what was rendered, dBFS. */
    double levelDb (int64_t from, int64_t to) const
    {
        double sum = 0.0;
        for (int64_t i = from; i < to; ++i)
            sum += static_cast<double> (world.rendered[static_cast<size_t> (i)]) * world.rendered[static_cast<size_t> (i)];
        return 10.0 * std::log10 (sum / static_cast<double> (std::max<int64_t> (1, to - from)) + 1.0e-20);
    }

    void capture()
    {
        juce::String error;
        captureId = host.startProcessCapture (0, 4321, error);
        REQUIRE (captureId >= 0);
    }

    SoakVirtualDevice* device()
    {
        auto* open = host.getDeviceManager().getCurrentAudioDevice();
        return open != nullptr ? dynamic_cast<SoakVirtualDevice*> (&flub::platform::unwrapDevice (*open)) : nullptr;
    }

    /** JUCE's loop: the callback, then the block goes into the buffer as soon as it fits. */
    void run (double seconds)
    {
        const int64_t end = world.now + static_cast<int64_t> (1.0e9 * seconds);
        auto* output = device();
        while (world.now < end)
        {
            world.advanceTo (world.now + 200000); // the engine's own time
            REQUIRE (output->process());
            while (world.queued + kPeriod > kBuffer)
                world.advanceTo (world.nextPass + 60000);
            world.queued += kPeriod;
            const auto* left = output->getOutput (0);
            world.rendered.insert (world.rendered.end(), left, left + kPeriod);
        }
    }

    /** The app frame that the rendered piece at `first` carries at its start,
        by correlation, near `about` (within `reach`). */
    int64_t appFrameOf (int64_t first, int64_t about, int reach) const
    {
        constexpr int kLength = 1024;
        double best = -1.0e9;
        int64_t found = about;
        for (int64_t n = about - reach; n <= about + reach; ++n)
        {
            double sum = 0.0;
            for (int i = 0; i < kLength; ++i)
                sum += static_cast<double> (world.rendered[static_cast<size_t> (first + i)]) * world.app (n + i);
            if (sum > best)
            {
                best = sum;
                found = n;
            }
        }
        return found;
    }

    /** From the moment the app's own device took a sample to the moment the output took it, now. */
    double delayMs() const
    {
        const auto timeOf = [] (const auto& list, int64_t frame)
        {
            const auto it = std::upper_bound (list.begin(), list.end(), frame, [] (int64_t f, const auto& e) { return f < e.first; });
            const auto& e = *std::prev (it);
            return static_cast<double> (e.second) + 1.0e9 * static_cast<double> (frame - e.first) / kRate;
        };
        const int64_t first = world.taken - 1024; // already taken
        const int64_t latest = world.packets * kPeriod;
        const auto frame = appFrameOf (first, latest - 3200, 3200);
        return 1.0e-6 * (timeOf (world.passes, first) - timeOf (world.played, frame));
    }

    /** The largest jump of the app's timeline in what was rendered from `first` on, frames per 2400. */
    int64_t worstSeam (int64_t first) const
    {
        const auto end = static_cast<int64_t> (world.rendered.size()) - 1024;
        int64_t about = appFrameOf (first, world.packets * kPeriod - (end - first) - 3200, 3200), worst = 0;
        for (int64_t f = first + 2400; f < end; f += 2400)
        {
            const auto n = appFrameOf (f, about + 2400, 40);
            worst = std::max (worst, std::abs (n - about - 2400));
            about = n;
        }
        return worst;
    }

    int64_t renderedFrames() const { return static_cast<int64_t> (world.rendered.size()); }
    DriftCompensatedFifo::Stats fifo() const { return host.getCaptures().front().stats; }
};
} // namespace

TEST_CASE ("App: E42e the path of a captured app in simulated time, every buffer kept full: 90 ms, and the readout says so")
{
    HostRig rig (false);
    rig.open();
    rig.capture();
    rig.run (4.0);
    const double before = rig.delayMs();
    const auto info = rig.host.getLatencyInfo();
    std::cout << "    " << before << " ms, readout " << info.readoutMs() << " ms\n";
    CHECK (before > 80.0);
    CHECK_NEAR (info.readoutMs(), before, 3.0); // the per-process capture's own delay is only typical, the level loop still moves
    CHECK (! info.outputHeldBack);
    CHECK_NEAR (info.osBufferMs, 22.0, 0.05);
    CHECK (! info.osBufferEstimated);
    rig.host.setCaptureEndpoint (rig.captureId, "silent");
    CHECK (rig.world.endpointsOpened.isEmpty()); // the switch covers it
}

TEST_CASE ("App: E42e the path of a captured app in simulated time with the short delay: shorter, and shorter again from its own output device, and the readout says so")
{
    HostRig rig;
    rig.world.processLate = 913; // 19 ms: the lag is won back at 1 ms a second (37 ms: tests/test_capture_lanes.cpp)
    rig.world.typicalMs = 19.5;
    rig.open();
    rig.capture();
    rig.run (4.0);
    const double own = rig.delayMs();
    auto info = rig.host.getLatencyInfo();
    REQUIRE (info.numPaths == 1);
    std::cout << "    short delay, Windows' app capture: " << own << " ms, readout " << info.readoutMs() << " ms\n";
    CHECK (own < 54.0);
    CHECK_NEAR (info.readoutMs(), own, 1.5);
    CHECK_NEAR (info.paths[0].routeMs, 19.5, 0.01); // typical, not measured yet
    CHECK (! info.paths[0].routeMeasured);
    CHECK (info.outputHeldBack);
    CHECK (info.osBufferMs < 0.05);

    // The app has the silent device to itself: read from there.
    const auto from = rig.renderedFrames();
    rig.host.setCaptureEndpoint (rig.captureId, "silent");
    rig.host.setCaptureEndpoint (rig.captureId, "silent"); // every routing pass says so
    CHECK (rig.world.endpointsOpened.joinIntoString (",") == "silent");
    rig.run (3.5); // 2 s to know its clock, then two equal pieces
    CHECK (rig.host.getCaptures().front().lanes.onEndpoint);
    rig.run (19.0); // the time won is taken back at 1 ms a second
    const double after = rig.delayMs();
    info = rig.host.getLatencyInfo();
    std::cout << "    from the app's own device: " << after << " ms, readout " << info.readoutMs() << " ms = FIFO " << info.paths[0].sourceMs << " + engine "
              << info.paths[0].engineMs << " + out " << info.paths[0].outputMs << " + " << info.paths[0].osBufferMs << "\n";
    CHECK (after < 32.0);
    CHECK_NEAR (info.readoutMs(), after, 0.7);
    CHECK (info.paths[0].routeDirect);
    CHECK (info.paths[0].routeMs == 0.0);
    CHECK_NEAR (rig.host.getCaptures().front().lanes.lagMs, 19.0, 0.1);
    CHECK (rig.worstSeam (from) <= 4); // 0.1 % of 2400 frames, and the search's own frame
    CHECK (rig.world.gaps == 0);
    CHECK (rig.host.getStatus().outputUnderruns.count == 0);
    CHECK (rig.fifo().underruns == 0);
    CHECK (rig.fifo().droppedFrames == 0);

    // Named no longer (another app came): back on the app's own capture, the device let go.
    rig.host.setCaptureEndpoint (rig.captureId, {});
    rig.run (0.5);
    CHECK (! rig.host.getCaptures().front().lanes.onEndpoint);
    CHECK (rig.world.endpoint == nullptr);
    CHECK (rig.fifo().underruns == 0);
}

TEST_CASE ("App: E42e an underrun adds a block at once, a close call without a gap, and the device keeps it")
{
    HostRig rig;
    int told = 0;
    rig.host.onBufferChoiceChanged = [&told] { ++told; };
    rig.open();
    rig.capture();
    rig.run (4.0);
    CHECK (rig.host.getOutputPacerState().spare == 0);
    const double lean = rig.host.getLatencyInfo().readoutMs();

    // The callback ends 13 ms after the pass it follows: the device had nothing.
    rig.world.stallMs = 13.0;
    rig.run (1.0);
    auto state = rig.host.getOutputPacerState();
    CHECK (rig.world.gaps == 1);
    CHECK (rig.host.getStatus().outputUnderruns.count == 1);
    CHECK (state.spare == 1);
    CHECK (state.misses == 1);
    CHECK (rig.fifo().underruns == 0); // the gap was the device's: the FIFO holds that block
    std::cout << "    " << lean << " ms, after an underrun " << rig.host.getLatencyInfo().readoutMs() << " ms\n";
    CHECK_NEAR (rig.host.getLatencyInfo().readoutMs(), lean + 10.0, 1.5);
    CHECK (rig.host.getLatencyInfo().outputSpare == 1);

    // Remembered (the host's 5 Hz poll), and the next start begins there.
    REQUIRE (flubapptest::pumpMessagesUntil ([&] { return told > 0; }));
    REQUIRE (rig.host.getOutputSpares().size() == 1);
    const auto spares = rig.host.getOutputSpares();
    CHECK (spares.begin()->first == juce::String (SoakVirtualDeviceType::kTypeName) + "|" + SoakVirtualDeviceType::kOutputName + "|480");
    CHECK (spares.begin()->second == 1);

    // Then a close call (17.8 of 20 ms): one more, but only once its sound is saved up.
    const auto from = rig.renderedFrames();
    rig.world.stallMs = 17.8;
    rig.run (1.0);
    CHECK (rig.host.getOutputPacerState().spare == 1);
    rig.run (12.0);
    state = rig.host.getOutputPacerState();
    CHECK (state.spare == 2);
    std::cout << "    near misses " << state.nearMisses << ", latest " << state.latestMs << " ms\n";
    CHECK (state.nearMisses == 1);
    CHECK (rig.world.gaps == 1);
    CHECK (rig.fifo().underruns == 0);
    CHECK (rig.fifo().droppedFrames == 0);
    CHECK (rig.worstSeam (from) <= 4);

    HostRig next;
    next.host.setOutputSpares (spares);
    next.open();
    next.run (0.5);
    CHECK (next.host.getOutputPacerState().spare == 1);

    // A sustained overload asks for one, without a restart of the device.
    CHECK (next.host.addOutputSpare());
    next.run (0.5);
    CHECK (next.host.getOutputPacerState().spare == 2);
    CHECK (! next.host.addOutputSpare()); // the whole buffer is in use: the next step is a larger one (E42c)
}

TEST_CASE ("App: E42e a level an output ran dry with is not tried again for four weeks, also when the device stops right after it")
{
    const auto key = juce::String (SoakVirtualDeviceType::kTypeName) + "|" + SoakVirtualDeviceType::kOutputName + "|480";
    HostRig first;
    first.open();
    first.run (1.0);
    first.world.stallMs = 13.0;
    first.run (0.1);
    CHECK (first.world.gaps == 1);
    CHECK (first.host.getOutputFailures().empty()); // no message has run: the host's timer did not see it yet
    first.host.closeDevice();
    REQUIRE (first.host.getOutputFailures().count (key) == 1);
    CHECK (first.host.getOutputFailures().at (key) == AudioEngineHost::packOutputFailures (1u, AudioEngineHost::today()));
    REQUIRE (first.host.getOutputSpares().count (key) == 1);
    CHECK (first.host.getOutputSpares().at (key) == 1);

    const auto startWith = [&key] (int daysAgo, std::map<juce::String, int> spares)
    {
        HostRig next;
        next.host.setOutputFailures ({ { key, AudioEngineHost::packOutputFailures (1u, AudioEngineHost::today() - daysAgo) }, { "Other|Speakers|480", 257 } });
        next.host.setOutputSpares (std::move (spares));
        next.open();
        next.run (0.5);
        CHECK (next.host.getOutputFailures().size() == (daysAgo > AudioEngineHost::kOutputFailureDays ? 1u : 2u));
        CHECK (next.world.gaps == 0);
        return next.host.getOutputPacerState();
    };
    auto state = startWith (0, {});
    CHECK (state.spare == 1); // the level below failed, whatever else is known
    CHECK (state.failedLevels == 1u);
    state = startWith (AudioEngineHost::kOutputFailureDays, { { key, 0 } });
    CHECK (state.spare == 1);
    state = startWith (AudioEngineHost::kOutputFailureDays + 1, { { key, 0 } });
    CHECK (state.spare == 0);
    CHECK (state.failedLevels == 0u);

    // Switched off and on again: everything may be tried anew, at once.
    first.host.setShortDelay (false);
    first.open();
    first.run (0.5);
    first.host.setShortDelay (true);
    CHECK (first.host.getOutputFailures().empty());
    first.run (0.5);
    CHECK (first.host.getOutputPacerState().spare == 0);
}

TEST_CASE ("App: E42e the switch while playing: off fills every buffer again, on starts over, and the sound never breaks")
{
    HostRig rig;
    rig.world.processLate = 480;
    rig.world.typicalMs = 10.0;
    rig.open();
    rig.capture();
    rig.run (3.0);
    rig.host.setCaptureEndpoint (rig.captureId, "silent");
    rig.run (3.5);
    REQUIRE (rig.host.getCaptures().front().lanes.onEndpoint);
    const auto from = rig.renderedFrames();
    rig.host.setShortDelay (false);
    CHECK (rig.world.endpoint == nullptr);
    rig.run (21.0);
    auto info = rig.host.getLatencyInfo();
    CHECK (! info.outputHeldBack);
    CHECK_NEAR (info.osBufferMs, 20.0, 0.05); // whole blocks; from its start JUCE's way holds 22
    CHECK (rig.host.getOutputSpares().empty()); // the whole buffer was asked for, not needed
    CHECK (rig.world.gaps == 0);
    const double whole = rig.delayMs();

    rig.host.setShortDelay (true);
    rig.run (3.0);
    CHECK (rig.host.getOutputPacerState().spare == 0);
    rig.run (8.0);
    info = rig.host.getLatencyInfo();
    const double lean = rig.delayMs();
    std::cout << "    off " << whole << " ms, on " << lean << " ms\n";
    CHECK (whole > lean + 8.0); // (the FIFO still gives back the last milliseconds, 1 a second)
    CHECK_NEAR (info.readoutMs(), lean, 1.5);
    CHECK (rig.world.gaps == 0);
    CHECK (rig.fifo().underruns == 0);
    // (One step of the lag, back to the app's own capture: the sound of 10 ms twice.)
    // Off, the level loop reads up to 0.5 % faster or slower (12 of 2400 frames), as before E42e.
    CHECK (rig.worstSeam (from + 48000) <= 13);
}

TEST_CASE ("App: E42e clocks 150 ppm apart and packets that move past the callbacks: no underrun, the same delay")
{
    HostRig rig;
    rig.world.devicePpm = 150.0;
    rig.open();
    rig.capture();
    rig.run (5.0);
    double least = 1000.0, most = 0.0;
    for (int i = 0; i < 6; ++i)
    {
        rig.run (4.0);
        const double d = rig.delayMs();
        least = std::min (least, d);
        most = std::max (most, d);
    }
    std::cout << "    " << least << " .. " << most << " ms over 24 s\n";
    CHECK (most - least < 1.0);
    CHECK (rig.world.gaps == 0);
    CHECK (rig.fifo().underruns == 0);
}

TEST_CASE ("App: E42e a device that cannot be captured is tried three times, not in every pass")
{
    HostRig rig;
    rig.world.endpointFails = true;
    rig.open();
    rig.capture();
    for (int i = 0; i < 5; ++i)
        rig.host.setCaptureEndpoint (rig.captureId, "gone");
    CHECK (rig.world.endpointsOpened.size() == 1);
    CHECK (rig.host.getCaptures().front().endpointError == "no such device");
    rig.world.endpointFails = false;
    rig.host.setCaptureEndpoint (rig.captureId, "other"); // another device: at once
    CHECK (rig.world.endpointsOpened.size() == 2);
    CHECK (rig.host.getCaptures().front().endpointError.isEmpty());
}

TEST_CASE ("App: E42e an app's own output that was captured for a minute is captured again whenever that ends; one that keeps ending soon is given up")
{
    // How often it was opened when it ends `seconds` after every start (the routing pass asks every 2 s).
    const auto opened = [] (double seconds, int starts)
    {
        HostRig rig;
        rig.open();
        rig.capture();
        for (int i = 0; i < starts; ++i)
        {
            for (double t = 0.0; t < seconds; t += 2.0)
            {
                rig.host.setCaptureEndpoint (rig.captureId, "silent");
                rig.world.freeze (2.0);
            }
            rig.world.endpointsDied = rig.world.endpointsOpened.size(); // the audio service restarted
        }
        return rig.world.endpointsOpened.size();
    };
    CHECK (opened (90.0, 8) == 8);
    CHECK (opened (32.0, 8) == AudioEngineHost::kMaxEndpointAttempts);
}

TEST_CASE ("App: E42e Flubsound's output changes to the one its captured app plays to: it does not hear itself")
{
    HostRig rig;
    rig.world.processLate = 480;
    rig.world.typicalMs = 10.0;
    rig.open();
    rig.capture();
    rig.run (3.0);
    rig.host.setCaptureEndpoint (rig.captureId, "digital");
    rig.run (3.5);
    REQUIRE (rig.host.getCaptures().front().lanes.onEndpoint);

    // The same output again (a re-plug, another buffer size): the app still has the other one to itself.
    rig.moveTo (SoakVirtualDeviceType::kOutputName);
    CHECK (rig.world.endpoint != nullptr);
    CHECK (rig.world.endpointsOpened.size() == 1);
    rig.run (3.5);
    REQUIRE (rig.host.getCaptures().front().lanes.onEndpoint);
    const double before = rig.levelDb (rig.renderedFrames() - 9600, rig.renderedFrames());

    // The headset is gone (or the user picks the other output): Flubsound now plays where the app does.
    rig.moveTo (HostRig::kSecondOutput);
    CHECK (rig.world.endpoint == nullptr); // before the first callback, not with the next routing pass
    rig.world.loops = true;
    const auto from = rig.renderedFrames();
    rig.run (1.5);
    double loudest = -200.0;
    for (int64_t f = from; f + 960 <= rig.renderedFrames(); f += 960)
        loudest = std::max (loudest, rig.levelDb (f, f + 960));
    std::cout << "    " << before << " dBFS before, loudest 20 ms after " << loudest << " dBFS\n";
    CHECK (loudest < before + 1.5);
    CHECK (! rig.host.getCaptures().front().lanes.onEndpoint);

    // Back: the next pass names the app's output again, and it is opened at once.
    rig.world.loops = false;
    rig.moveTo (SoakVirtualDeviceType::kOutputName);
    rig.host.setCaptureEndpoint (rig.captureId, "digital");
    CHECK (rig.world.endpoint != nullptr);
    CHECK (rig.world.endpointsOpened.size() == 2);
}

TEST_CASE ("App: E42e the whole PC stands still for a moment: the dropout is shown, but no level fails for it")
{
    for (const double seconds : { 0.7, 3.0 })
    {
        HostRig rig;
        rig.open();
        rig.capture();
        rig.run (3.0);
        const double before = rig.host.getLatencyInfo().readoutMs();
        rig.world.freeze (seconds);
        rig.run (2.0);
        const auto state = rig.host.getOutputPacerState();
        std::cout << "    " << seconds << " s: " << before << " -> " << rig.host.getLatencyInfo().readoutMs() << " ms\n";
        CHECK (rig.host.getStatus().outputUnderruns.count == 1);
        CHECK (state.spare == 0);
        CHECK (state.misses == 0);
        CHECK (state.failedLevels == 0u);
        rig.host.closeDevice();
        CHECK (rig.host.getOutputFailures().empty());
        CHECK (rig.host.getOutputSpares().empty());
    }
}

// =============================================================================
// The device wrapper by itself
// =============================================================================
namespace
{
struct CountingCallback final : juce::AudioIODeviceCallback
{
    std::atomic<int> calls { 0 }, starts { 0 }, stops { 0 };
    juce::AudioIODevice* device = nullptr;
    void audioDeviceIOCallbackWithContext (const float* const*, int, float* const* out, int numOut, int n, const juce::AudioIODeviceCallbackContext&) override
    {
        ++calls;
        for (int c = 0; c < numOut; ++c)
            juce::FloatVectorOperations::fill (out[c], 0.5f, n);
    }
    void audioDeviceAboutToStart (juce::AudioIODevice* d) override
    {
        device = d;
        ++starts;
    }
    void audioDeviceStopped() override { ++stops; }
};

/** A device that hangs: its buffer never drains. */
struct StuckRoom final : flub::platform::OutputRoom
{
    juce::WaitableEvent event;
    int bufferFrames() noexcept override { return kBuffer; }
    int queuedFrames() noexcept override { return kBuffer; }
    void waitForPass (int timeoutMs) noexcept override { event.wait (timeoutMs); }
    void wake() noexcept override { event.signal(); }
};

std::unique_ptr<juce::AudioIODevice> soakDevice()
{
    SoakVirtualDeviceType type;
    std::unique_ptr<juce::AudioIODevice> device (type.createDevice (SoakVirtualDeviceType::kOutputName, {}));
    return device;
}
} // namespace

TEST_CASE ("App: E42e a held-back device: the same device to the outside, one that hangs still calls back, and stop ends a wait at once")
{
    auto inner = soakDevice();
    REQUIRE (inner != nullptr);
    auto* innerDevice = dynamic_cast<SoakVirtualDevice*> (inner.get());
    HoldingDevice device (std::move (inner), [] (juce::AudioIODevice&) { return std::make_unique<StuckRoom>(); });
    CHECK (device.getName() == SoakVirtualDeviceType::kOutputName);
    CHECK (device.getTypeName() == SoakVirtualDeviceType::kTypeName);
    CHECK (&flub::platform::unwrapDevice (device) == innerDevice);
    juce::BigInteger outs;
    outs.setRange (0, 2, true);
    REQUIRE (device.open ({}, outs, 48000.0, 480).isEmpty());
    CHECK (device.isOpen());
    CHECK (device.getCurrentBufferSizeSamples() == 480);
    CHECK (device.getPacer() == nullptr); // nothing runs
    CountingCallback callback;
    device.start (&callback);
    CHECK (device.isPlaying());
    CHECK (callback.device == &device); // the application sees the wrapper
    REQUIRE (device.getPacer() != nullptr);

    // Nothing drains: the callback runs anyway after 4 periods + 100 ms.
    auto t0 = juce::Time::getMillisecondCounterHiRes();
    CHECK (innerDevice->process());
    CHECK (callback.calls == 1);
    CHECK (juce::Time::getMillisecondCounterHiRes() - t0 >= 135.0);
    CHECK (innerDevice->getOutput (0)[17] == 0.5f);

    // Stopping while the audio thread waits: the wait ends, stop() returns.
    std::thread audio ([innerDevice] { innerDevice->process(); });
    std::this_thread::sleep_for (std::chrono::milliseconds (20));
    t0 = juce::Time::getMillisecondCounterHiRes();
    device.stop();
    const double tookMs = juce::Time::getMillisecondCounterHiRes() - t0;
    audio.join();
    CHECK (tookMs < 100.0);
    CHECK (callback.stops == 1);
    CHECK (! device.isPlaying());

    // Without a room (exclusive mode, another kind of device) it only forwards.
    HoldingDevice plain (soakDevice(), [] (juce::AudioIODevice&) { return std::unique_ptr<flub::platform::OutputRoom>(); });
    REQUIRE (plain.open ({}, outs, 48000.0, 480).isEmpty());
    plain.start (&callback);
    CHECK (plain.getPacer() == nullptr);
    CHECK (dynamic_cast<SoakVirtualDevice&> (plain.getInner()).process());
    CHECK (callback.calls >= 2);
    plain.close();
    CHECK (callback.stops == 2);
}

namespace
{
/** An output as Windows keeps it: its stream lives for as long as anyone
    holds the stream's client, and until then the device opens no other one.
    JUCE's order of calls (WASAPIAudioIODevice), its restart by itself after a
    change of rate, and the one callback its loop may run after stop(). */
class StreamDevice final : public juce::AudioIODevice
{
public:
    StreamDevice() : juce::AudioIODevice ("Stream", "Streams") {}
    ~StreamDevice() override { close(); }

    juce::StringArray getOutputChannelNames() override { return { "Left", "Right" }; }
    juce::StringArray getInputChannelNames() override { return {}; }
    juce::Array<double> getAvailableSampleRates() override { return { 44100.0, 48000.0 }; }
    juce::Array<int> getAvailableBufferSizes() override { return { 128, 256, 480 }; }
    int getDefaultBufferSize() override { return 480; }
    juce::String open (const juce::BigInteger&, const juce::BigInteger& outputs, double sampleRate, int bufferSize) override
    {
        close();
        if (! stream.expired())
            return error = "Couldn't open the output device!";
        error = {};
        threadRuns = true;
        client = std::make_shared<int> (0);
        stream = client;
        active = outputs;
        rate = sampleRate;
        block = bufferSize;
        return {};
    }
    void close() override
    {
        stop();
        threadRuns = false;
        client.reset();
    }
    bool isOpen() override { return client != nullptr && threadRuns; }
    void start (juce::AudioIODeviceCallback* c) override
    {
        if (c == nullptr || client == nullptr || playing || ! threadRuns)
            return;
        c->audioDeviceAboutToStart (this);
        if (std::exchange (endsDuringStart, false))
            threadRuns = false;
        callback = c;
        playing = true;
    }
    void stop() override
    {
        if (std::exchange (playing, false))
            callback->audioDeviceStopped();
    }
    bool isPlaying() override { return playing && threadRuns; }
    juce::String getLastError() override { return error; }
    int getCurrentBufferSizeSamples() override { return block; }
    double getCurrentSampleRate() override { return rate; }
    int getCurrentBitDepth() override { return 32; }
    juce::BigInteger getActiveOutputChannels() const override { return active; }
    juce::BigInteger getActiveInputChannels() const override { return {}; }
    int getOutputLatencyInSamples() override { return block; }
    int getInputLatencyInSamples() override { return 0; }

    /** Its endpoint now runs at another rate: past the wrapper's own open / close / stop. */
    void rateChanged (double newRate)
    {
        auto* const c = callback;
        close();
        if (open ({}, active, newRate, block).isEmpty())
            start (c);
    }
    /** One callback, also after stop(). */
    void process()
    {
        std::array<float*, 2> outs { left.data(), right.data() };
        left.fill (0.25f);
        right.fill (0.25f);
        callback->audioDeviceIOCallbackWithContext (nullptr, 0, outs.data(), 2, block, juce::AudioIODeviceCallbackContext {});
    }

    std::shared_ptr<int> client;
    std::weak_ptr<int> stream;
    std::array<float, 480> left {}, right {};
    /** Windows ends the stream or changes its rate while the application
        prepares: the device's thread leaves its loop, and what JUCE does about
        it (close() or rateChanged()) comes with a later message. */
    bool endsDuringStart = false;

private:
    juce::AudioIODeviceCallback* callback = nullptr;
    juce::BigInteger active;
    juce::String error;
    double rate = 48000.0;
    int block = 480;
    bool playing = false, threadRuns = false;
};

/** Holds the stream as the Windows room does; the device's time stands still unless a test moves it. */
struct StreamRoom final : flub::platform::OutputRoom
{
    explicit StreamRoom (StreamDevice& d) : client (d.client), period (d.getCurrentBufferSizeSamples()) {}
    int bufferFrames() noexcept override { return 2 * period + period / 5; }
    int queuedFrames() noexcept override { return queued.load(); }
    void waitForPass (int timeoutMs) noexcept override
    {
        waiting = true;
        event.wait (timeoutMs);
    }
    void wake() noexcept override { event.signal(); }
    uint64_t nowNs() noexcept override { return 1000000000ull + now.load(); }

    const std::shared_ptr<int> client;
    const int period;
    std::atomic<int> queued { 0 };
    std::atomic<uint64_t> now { 0 };
    std::atomic<bool> waiting { false };
    juce::WaitableEvent event;
};

struct StreamType final : juce::AudioIODeviceType
{
    /** `firstEnds`: the first device's stream ends during its start (StreamDevice::endsDuringStart). */
    explicit StreamType (bool firstEnds = false) : juce::AudioIODeviceType ("Streams"), endsDuringStart (firstEnds) {}
    void scanForDevices() override {}
    juce::StringArray getDeviceNames (bool inputs) const override { return inputs ? juce::StringArray() : juce::StringArray { "Stream" }; }
    int getDefaultDeviceIndex (bool) const override { return 0; }
    int getIndexOfDevice (juce::AudioIODevice* d, bool asInput) const override { return d != nullptr && ! asInput ? 0 : -1; }
    bool hasSeparateInputsAndOutputs() const override { return true; }
    juce::AudioIODevice* createDevice (const juce::String& output, const juce::String&) override
    {
        if (output != "Stream")
            return nullptr;
        auto* device = new StreamDevice();
        device->endsDuringStart = std::exchange (endsDuringStart, false);
        return device;
    }
    bool endsDuringStart;
};

/** Reads the pacer where the host does: as the device stops. */
struct StopReader final : juce::AudioIODeviceCallback
{
    HoldingDevice* device = nullptr;
    OutputPacer::State atStop;
    int calls = 0, stops = 0;
    void audioDeviceIOCallbackWithContext (const float* const*, int, float* const* out, int numOut, int n, const juce::AudioIODeviceCallbackContext&) override
    {
        ++calls;
        for (int c = 0; c < numOut; ++c)
            juce::FloatVectorOperations::fill (out[c], 0.5f, n);
    }
    void audioDeviceAboutToStart (juce::AudioIODevice* d) override { device = dynamic_cast<HoldingDevice*> (d); }
    void audioDeviceStopped() override
    {
        ++stops;
        if (device != nullptr && device->getPacer() != nullptr)
            atStop = device->getPacer()->getState();
    }
};
} // namespace

TEST_CASE ("App: E42e a new buffer size while it plays, a new rate from Windows: the old stream is let go first, and a late callback is silent")
{
    auto inner = std::make_unique<StreamDevice>();
    auto& stream = *inner;
    HoldingDevice device (std::move (inner), [&stream] (juce::AudioIODevice&) { return std::make_unique<StreamRoom> (stream); });
    juce::BigInteger outs;
    outs.setRange (0, 2, true);
    StopReader reader;
    REQUIRE (device.open ({}, outs, 48000.0, 480).isEmpty());
    device.start (&reader);
    REQUIRE (device.getPacer() != nullptr);
    CHECK (stream.client.use_count() == 2); // the device's and the room's
    stream.process();
    CHECK (reader.calls == 1);
    CHECK (stream.left[7] == 0.5f);

    // As JUCE's device manager does it, and without its stop().
    for (const int size : { 128, 256, 480, 128 })
    {
        if (size != 480)
            device.stop();
        CHECK (device.open ({}, outs, 48000.0, size) == juce::String());
        CHECK (device.getPacer() == nullptr);
        CHECK (stream.client.use_count() == 1);
        device.start (&reader);
        REQUIRE (device.getPacer() != nullptr);
        CHECK (device.getPacer()->getState().period == size);
        stream.process();
        CHECK (stream.left[7] == 0.5f);
    }
    CHECK (reader.stops == 4);

    // Windows changes the rate: JUCE closes, opens and starts by itself.
    stream.rateChanged (44100.0);
    CHECK (stream.isPlaying());
    REQUIRE (device.getPacer() != nullptr);
    CHECK (device.getPacer()->getState().sampleRate == 44100.0);
    CHECK (reader.stops == 5);
    const int calls = reader.calls;
    stream.process();
    CHECK (reader.calls == calls + 1);

    // JUCE's loop may still run once after stop(): silence, and nobody is called.
    device.stop();
    stream.process();
    CHECK (reader.calls == calls + 1);
    CHECK (stream.left[7] == 0.0f);
    CHECK (stream.right[127] == 0.0f);
    device.close();
    CHECK (stream.stream.expired());

    // The same through JUCE's device manager.
    juce::AudioDeviceManager manager;
    manager.addAudioDeviceType (std::make_unique<HoldingType> (std::make_unique<StreamType>(), [] (juce::AudioIODevice& d)
                                                               { return std::make_unique<StreamRoom> (dynamic_cast<StreamDevice&> (d)); }));
    manager.setCurrentAudioDeviceType ("Streams", true);
    auto setup = manager.getAudioDeviceSetup();
    setup.outputDeviceName = "Stream";
    setup.sampleRate = 48000.0;
    CHECK (manager.initialise (0, 2, nullptr, false, {}, &setup).isEmpty());
    manager.addAudioCallback (&reader);
    for (const int size : { 480, 128, 256 })
    {
        setup = manager.getAudioDeviceSetup();
        setup.bufferSize = size;
        CHECK (manager.setAudioDeviceSetup (setup, true) == juce::String());
        REQUIRE (manager.getCurrentAudioDevice() != nullptr);
        CHECK (manager.getCurrentAudioDevice()->getCurrentBufferSizeSamples() == size);
        CHECK (manager.getCurrentAudioDevice()->isPlaying());
    }
    manager.removeAudioCallback (&reader);
    manager.closeAudioDevice();
}

TEST_CASE ("App: E42e Windows ends the stream or changes its rate while the application prepares: the wrapper keeps the application, as JUCE's device does")
{
    juce::BigInteger outs;
    outs.setRange (0, 2, true);
    for (const bool wrapped : { false, true })
    {
        StopReader reader;
        StreamDevice* stream = nullptr;
        const auto started = [&] (bool ends)
        {
            auto own = std::make_unique<StreamDevice>();
            stream = own.get();
            std::unique_ptr<juce::AudioIODevice> device = std::move (own);
            if (wrapped)
                device = std::make_unique<HoldingDevice> (std::move (device), [stream] (juce::AudioIODevice&) { return std::make_unique<StreamRoom> (*stream); });
            REQUIRE (device->open ({}, outs, 48000.0, 480).isEmpty());
            stream->endsDuringStart = ends;
            reader = {};
            device->start (&reader);
            CHECK (device->isPlaying() == ! ends);
            return device;
        };

        // Another rate: JUCE opens and starts the device again by itself.
        auto device = started (true);
        stream->rateChanged (44100.0);
        CHECK (device->isPlaying());
        CHECK (reader.stops == 1);
        stream->process();
        CHECK (reader.calls == 1);
        CHECK (stream->left[7] == 0.5f);
        device->stop();
        CHECK (reader.stops == 2);
        device = nullptr;
        CHECK (reader.stops == 2);

        // The stream is gone: JUCE closes the device, or it is deleted before that.
        device = started (true);
        stream->close();
        CHECK (reader.stops == 1);
        device = nullptr;
        CHECK (reader.stops == 1);
        device = started (true);
        device = nullptr;
        CHECK (reader.stops == 1);
    }

    // With the engine: it plays on, and keeps nothing of a device that has stopped.
    for (const bool rateChange : { true, false })
    {
        AudioEngineHost host;
        host.setDeviceWatcher (nullptr);
        host.setAutomaticBufferSize (false);
        host.setOutputBufferProbeFactory ([] (juce::AudioIODevice&) { return std::unique_ptr<flub::platform::OutputBufferProbe>(); });
        host.getDeviceManager().addAudioDeviceType (std::make_unique<HoldingType> (std::make_unique<StreamType> (true), [] (juce::AudioIODevice& d)
                                                                                  { return std::make_unique<StreamRoom> (dynamic_cast<StreamDevice&> (d)); }));
        juce::XmlElement saved ("DEVICESETUP");
        saved.setAttribute ("deviceType", "Streams");
        saved.setAttribute ("audioOutputDeviceName", "Stream");
        saved.setAttribute ("audioDeviceBufferSize", 480);
        host.openDevice (&saved, 0, 2);
        REQUIRE (host.getDeviceManager().getCurrentAudioDevice() != nullptr);
        auto& stream = dynamic_cast<StreamDevice&> (flub::platform::unwrapDevice (*host.getDeviceManager().getCurrentAudioDevice()));
        CHECK (host.getOutputPacerState().period == 480);
        if (rateChange)
        {
            stream.rateChanged (44100.0);
            const auto callbacks = host.getStatus().callbacks;
            stream.process();
            CHECK (host.getStatus().callbacks == callbacks + 1);
            CHECK (host.getOutputPacerState().sampleRate == 44100.0);
        }
        else
        {
            stream.close();
            CHECK (host.getOutputPacerState().period == 0); // the device's own: it goes with the device
            CHECK (! host.getLatencyInfo().valid);
        }
        host.closeDevice();
        CHECK (host.getOutputPacerState().period == 0);
    }
}

TEST_CASE ("App: E42e a device that is stopped while a callback is held back: that is no underrun, and no level fails for it")
{
    auto inner = std::make_unique<StreamDevice>();
    auto& stream = *inner;
    StreamRoom* room = nullptr;
    HoldingDevice device (std::move (inner), [&] (juce::AudioIODevice&)
                          {
                              auto r = std::make_unique<StreamRoom> (stream);
                              room = r.get();
                              return r;
                          });
    juce::BigInteger outs;
    outs.setRange (0, 2, true);
    StopReader reader;
    REQUIRE (device.open ({}, outs, 48000.0, 480).isEmpty());
    device.start (&reader);
    // Long enough that callbacks count (OutputPacer::kSettleSeconds).
    for (int i = 0; i < 100; ++i)
    {
        stream.process();
        room->now += 10000000;
    }
    CHECK (reader.calls == 100);
    room->queued = 480; // the block is still in the buffer: wait
    std::thread audio ([&stream] { stream.process(); });
    REQUIRE (flubapptest::pumpMessagesUntil ([room] { return room->waiting.load(); }));
    room->now += 35000000; // the stop comes late; the buffer has run out by then
    room->queued = 0;
    device.stop();
    audio.join();
    CHECK (reader.stops == 1);
    CHECK (reader.atStop.running);
    CHECK (reader.atStop.misses == 0);
    CHECK (reader.atStop.failedLevels == 0);
    CHECK (reader.atStop.spare == 0);
}

TEST_CASE ("App: E42e both shared Windows Audio types are wrapped, by their own names, and nothing else is")
{
    using Manager = flub::platform::PacedDeviceManager;
    CHECK (Manager::isSharedWindowsType ("Windows Audio"));
    CHECK (Manager::isSharedWindowsType ("Windows Audio (Low Latency Mode)"));
    CHECK (! Manager::isSharedWindowsType ("Windows Audio (Exclusive Mode)"));
    CHECK (! Manager::isSharedWindowsType ("ASIO"));

    juce::OwnedArray<juce::AudioIODeviceType> plain, paced;
    juce::AudioDeviceManager juceManager;
    juceManager.createAudioDeviceTypes (plain);
    Manager manager;
    manager.createAudioDeviceTypes (paced);
    REQUIRE (plain.size() == paced.size());
    for (int i = 0; i < plain.size(); ++i)
    {
        CHECK (plain[i]->getTypeName() == paced[i]->getTypeName());
        CHECK (plain[i]->hasSeparateInputsAndOutputs() == paced[i]->hasSeparateInputsAndOutputs());
       #if JUCE_WINDOWS
        CHECK ((dynamic_cast<HoldingType*> (paced[i]) != nullptr) == Manager::isSharedWindowsType (plain[i]->getTypeName()));
       #else
        CHECK (dynamic_cast<HoldingType*> (paced[i]) == nullptr);
       #endif
    }

    HoldingType type (std::make_unique<SoakVirtualDeviceType>(), [] (juce::AudioIODevice&) { return std::unique_ptr<flub::platform::OutputRoom>(); });
    CHECK (type.getDeviceNames (false).joinIntoString ("|") == SoakVirtualDeviceType::kOutputName);
    std::unique_ptr<juce::AudioIODevice> device (type.createDevice (SoakVirtualDeviceType::kOutputName, {}));
    REQUIRE (dynamic_cast<HoldingDevice*> (device.get()) != nullptr);
    CHECK (type.getIndexOfDevice (device.get(), false) == 0);
    CHECK (type.createDevice ("another", {}) == nullptr);
}

// =============================================================================
// The device input
// =============================================================================
namespace
{
constexpr const char* const kHeadset = "Headset";
constexpr const char* const kSpeakers = "Speakers";
constexpr const char* const kMic = "Headset Microphone";
constexpr const char* const kLine = "Line In";
constexpr const char* const kCable = "CABLE Output (VB-Audio Virtual Cable)";

class DuplexDevice final : public juce::AudioIODevice
{
public:
    /** `plays`: a thread of its own runs the callbacks, faster than real time. */
    DuplexDevice (const juce::String& output, bool input, bool plays) : juce::AudioIODevice (output, "DuplexBackend"), hasInput (input), threaded (plays) {}
    ~DuplexDevice() override { stop(); }
    juce::StringArray getOutputChannelNames() override { return { "Left", "Right" }; }
    juce::StringArray getInputChannelNames() override { return hasInput ? juce::StringArray { "Left", "Right" } : juce::StringArray(); }
    juce::Array<double> getAvailableSampleRates() override { return { 48000.0 }; }
    juce::Array<int> getAvailableBufferSizes() override { return { 480 }; }
    int getDefaultBufferSize() override { return 480; }
    juce::String open (const juce::BigInteger& ins, const juce::BigInteger& outs, double, int) override
    {
        activeIns = hasInput ? ins : juce::BigInteger();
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
            if (threaded)
            {
                stopping = false;
                audio = std::thread ([this] { process(); });
            }
        }
    }
    void stop() override
    {
        stopping = true;
        if (audio.joinable())
            audio.join();
        if (auto* cb = std::exchange (callback, nullptr))
            cb->audioDeviceStopped();
    }
    bool isPlaying() override { return callback != nullptr; }
    juce::String getLastError() override { return {}; }
    int getCurrentBufferSizeSamples() override { return 480; }
    double getCurrentSampleRate() override { return 48000.0; }
    int getCurrentBitDepth() override { return 32; }
    juce::BigInteger getActiveOutputChannels() const override { return activeOuts; }
    juce::BigInteger getActiveInputChannels() const override { return activeIns; }
    int getOutputLatencyInSamples() override { return 480; }
    int getInputLatencyInSamples() override { return hasInput ? 480 : 0; }

private:
    void process()
    {
        std::array<std::array<float, 480>, 4> buffers {};
        const std::array<const float*, 2> in { buffers[0].data(), buffers[1].data() };
        const std::array<float*, 2> out { buffers[2].data(), buffers[3].data() };
        while (! stopping)
        {
            callback->audioDeviceIOCallbackWithContext (in.data(), activeIns.countNumberOfSetBits(), out.data(), 2, 480, {});
            std::this_thread::sleep_for (std::chrono::milliseconds (1));
        }
    }

    juce::AudioIODeviceCallback* callback = nullptr;
    juce::BigInteger activeIns, activeOuts;
    bool hasInput, threaded, opened = false;
    std::atomic<bool> stopping { false };
    std::thread audio;
};

class DuplexBackend final : public juce::AudioIODeviceType
{
public:
    explicit DuplexBackend (std::vector<juce::String>& log, bool play = false) : juce::AudioIODeviceType ("DuplexBackend"), opened (log), plays (play) {}
    juce::StringArray inputs { kMic, kLine };
    void scanForDevices() override {}
    juce::StringArray getDeviceNames (bool wantInputs) const override { return wantInputs ? inputs : juce::StringArray { kHeadset, kSpeakers }; }
    int getDefaultDeviceIndex (bool) const override { return 0; }
    int getIndexOfDevice (juce::AudioIODevice* device, bool asInput) const override { return device != nullptr && ! asInput ? getDeviceNames (false).indexOf (device->getName()) : -1; }
    bool hasSeparateInputsAndOutputs() const override { return true; }
    juce::AudioIODevice* createDevice (const juce::String& output, const juce::String& input) override
    {
        if (! getDeviceNames (false).contains (output) || (input.isNotEmpty() && ! inputs.contains (input)))
            return nullptr;
        opened.push_back (input);
        return new DuplexDevice (output, input.isNotEmpty(), plays);
    }

private:
    std::vector<juce::String>& opened; // the input of every device made
    const bool plays;
};

struct InputRig
{
    std::vector<juce::String> opened;
    AudioEngineHost host;
    DuplexBackend* backend = nullptr;
    bool needed = false; // AppSettings::DeviceInputMode::On
    std::unique_ptr<juce::XmlElement> state;

    explicit InputRig (std::unique_ptr<juce::XmlElement> saved = nullptr) : state (std::move (saved))
    {
        auto b = std::make_unique<DuplexBackend> (opened);
        backend = b.get();
        host.getDeviceManager().addAudioDeviceType (std::move (b));
        host.setDeviceWatcher (nullptr);
        host.setAutomaticBufferSize (false);
        host.setInputNeeded ([this] (const juce::String& name) { return needed || EngineController::looksLikeLoopbackDevice (name); });
    }
    ~InputRig() { host.closeDevice(); }

    static std::unique_ptr<juce::XmlElement> savedWith (const juce::String& output, const juce::String& input)
    {
        auto xml = std::make_unique<juce::XmlElement> ("DEVICESETUP");
        xml->setAttribute ("deviceType", "DuplexBackend");
        xml->setAttribute ("audioOutputDeviceName", output);
        xml->setAttribute ("audioInputDeviceName", input);
        return xml;
    }
    void open() { host.openDevice (state.get(), 2, 2); }
    juce::String input() { return host.getDeviceManager().getAudioDeviceSetup().inputDeviceName; }
    /** What Settings > Audio's lists do. */
    void pick (const juce::String& output, const juce::String& inputName)
    {
        auto setup = host.getDeviceManager().getAudioDeviceSetup();
        setup.outputDeviceName = output;
        setup.inputDeviceName = inputName;
        setup.useDefaultInputChannels = true;
        host.getDeviceManager().setAudioDeviceSetup (setup, true);
        flubapptest::pumpMessagesUntil ([this] { return host.getStatus().deviceOpen; });
        juce::MessageManager::getInstance()->runDispatchLoopUntil (20);
    }
};
} // namespace

TEST_CASE ("App: E42e a microphone no strip reads is not opened; the policy, a pick and none are followed, also at the next start")
{
    // A state from before: JUCE had opened the headset's microphone by itself.
    InputRig rig (InputRig::savedWith (kHeadset, kMic));
    rig.open();
    CHECK (rig.input().isEmpty());
    CHECK (rig.host.getStatus().deviceOpen);
    CHECK (rig.host.getDeviceInputChannels() == 0);
    CHECK (rig.host.getInputDeviceName() == kMic);
    const auto made = rig.opened.size();

    // "Always process the device input", and back.
    rig.needed = true;
    rig.host.refreshInput (true);
    CHECK (rig.input() == kMic);
    CHECK (rig.host.getDeviceInputChannels() == 2);
    rig.host.refreshInput();
    CHECK (rig.opened.size() == made + 1); // once
    rig.needed = false;
    rig.host.refreshInput();
    CHECK (rig.input().isEmpty());
    CHECK (rig.host.getStatus().deviceOpen);

    // Another output picked: still none, and none is no choice of the user's.
    rig.pick (kSpeakers, {});
    CHECK (rig.input().isEmpty());
    auto saved = rig.host.createDeviceStateXml();
    REQUIRE (saved != nullptr);
    CHECK (saved->getStringAttribute ("audioOutputDeviceName") == kSpeakers);
    CHECK (saved->getStringAttribute ("flubInputDeviceName") == kMic);
    CHECK (! saved->hasAttribute ("flubInputPicked"));

    // An input picked in the list stays open, also at the next start.
    rig.pick (kSpeakers, kLine);
    CHECK (rig.input() == kLine);
    saved = rig.host.createDeviceStateXml();
    CHECK (saved->getBoolAttribute ("flubInputPicked"));
    {
        InputRig next (std::make_unique<juce::XmlElement> (*saved));
        next.open();
        CHECK (next.input() == kLine);
        // "None" picked: closed, and the policy does not bring it back ...
        next.pick (kSpeakers, {});
        CHECK (next.input().isEmpty());
        next.needed = true;
        next.host.refreshInput();
        CHECK (next.input().isEmpty());
        CHECK (! next.host.hasInputToBorrow());
        const auto none = next.host.createDeviceStateXml();
        CHECK (! none->hasAttribute ("flubInputDeviceName"));
        InputRig third (std::make_unique<juce::XmlElement> (*none));
        third.needed = true;
        third.open();
        CHECK (third.input().isEmpty());
        // ... until the user asks for the input.
        third.host.refreshInput (true);
        CHECK (third.input() == kMic); // the default input
    }

    // A virtual cable is read by itself.
    InputRig cable (InputRig::savedWith (kHeadset, kCable));
    cable.backend->inputs.add (kCable);
    cable.open();
    CHECK (cable.input() == kCable);
    CHECK (cable.opened.size() == 1);

    // Nothing saved yet: the default input is let go again.
    InputRig fresh;
    fresh.host.getDeviceManager().setCurrentAudioDeviceType ("DuplexBackend", false);
    fresh.state = std::make_unique<juce::XmlElement> ("DEVICESETUP");
    fresh.state->setAttribute ("deviceType", "DuplexBackend");
    fresh.open();
    CHECK (fresh.input().isEmpty());
}

TEST_CASE ("App: E42e a settings file from before the short delay: the switch is on, every setting and the chosen output stay, the microphone is remembered")
{
    // As the build before it (a21795f) writes the file: no device.shortDelay,
    // outputSpares or outputFailures, and in the device state the microphone
    // JUCE had opened by itself.
    const juce::String before = R"(<?xml version="1.0" encoding="UTF-8"?>

<PROPERTIES>
  <VALUE name="settings.schemaVersion" val="2"/>
  <VALUE name="device.autoBufferSize" val="1"/>
  <VALUE name="device.bufferFloors" val="DuplexBackend|Speakers&#9;480"/>
  <VALUE name="device.bufferProfile" val="0"/>
  <VALUE name="device.followSystemDefault" val="0"/>
  <VALUE name="device.preferredOutput" val="Speakers"/>
  <VALUE name="deviceInput.mode" val="auto"/>
  <VALUE name="engine.enabled" val="1"/>
  <VALUE name="engine.selectedStrip" val="1"/>
  <VALUE name="hotkeys.strip" val="Music"/>
  <VALUE name="presets.favourites" val="signature&#10;late-night"/>
  <VALUE name="routing.map">
    <APPROUTES>
      <ROUTE exe="msedge.exe" strip="Music"/>
    </APPROUTES>
  </VALUE>
  <VALUE name="routing.moveOriginalAway" val="1"/>
  <VALUE name="strip.Music.gain" val="-3"/>
  <VALUE name="strip.Music.smart" val="1"/>
  <VALUE name="ui.scalePercent" val="125"/>
  <VALUE name="device.state">
    <DEVICESETUP deviceType="DuplexBackend" audioOutputDeviceName="Speakers" audioInputDeviceName="Headset Microphone"
                 audioDeviceRate="48000.0" flubOutputEndpointId="{0.0.0.00000000}.{speakers}" flubOutputHardwareId="USB\VID_10F5"/>
  </VALUE>
</PROPERTIES>
)";
    const auto valuesOf = [] (const juce::File& file)
    {
        std::map<juce::String, juce::String> values;
        const auto xml = juce::parseXML (file);
        REQUIRE (xml != nullptr);
        for (auto* e : xml->getChildWithTagNameIterator ("VALUE"))
            if (e->getStringAttribute ("name") != "device.state")
                values[e->getStringAttribute ("name")] = e->getFirstChildElement() != nullptr ? e->getFirstChildElement()->toString() : e->getStringAttribute ("val");
        return values;
    };
    flubapptest::TempFolder temp;
    const auto file = temp.file ("settings.xml");
    REQUIRE (file.replaceWithText (before));
    const auto old = valuesOf (file);
    REQUIRE (old.size() == 16);

    for (int start = 0; start < 2; ++start) // the first start with this build, and the one after it
    {
        std::vector<juce::String> opened;
        EngineController::Options options;
        options.enableAppRouting = false;
        options.settingsFile = file;
        options.antiCheatServices = [] { return std::vector<std::string>(); };
        options.outputEndpoints = [] { return std::vector<flub::platform::OutputEndpointIdentity>(); };
        options.foregroundAppFactory = [] { return std::unique_ptr<flub::platform::ForegroundApp>(); };
        options.beforeDeviceOpen = [&opened] (AudioEngineHost& h)
        {
            h.setDeviceWatcher (nullptr);
            h.getDeviceManager().addAudioDeviceType (std::make_unique<DuplexBackend> (opened));
        };
        EngineController controller (options);
        auto& settings = controller.getSettings();
        CHECK (! settings.getRecovery().quarantined.existsAsFile()); // read as it is, not set aside
        CHECK (settings.getShortDelay());
        CHECK (controller.getShortDelay());
        CHECK (controller.getHost().getShortDelay());
        CHECK (settings.getAutoBufferSize());
        CHECK (controller.getAutomaticBufferSize());
        const auto floors = settings.getBufferFloors();
        REQUIRE (floors.size() == 1);
        CHECK (floors.at ("DuplexBackend|Speakers") == 480);

        const auto setup = controller.getHost().getDeviceManager().getAudioDeviceSetup();
        CHECK (controller.getHost().getStatus().deviceOpen);
        CHECK (controller.getHost().getDeviceManager().getCurrentAudioDeviceType() == "DuplexBackend");
        CHECK (setup.outputDeviceName == kSpeakers);
        CHECK (setup.inputDeviceName.isEmpty());
        CHECK (controller.getHost().getInputDeviceName() == kMic);
        for (const auto& input : opened)
            CHECK (input.isEmpty()); // never opened, not even for a moment
        controller.shutdown();

        const auto now = valuesOf (file);
        for (const auto& [name, value] : old)
        {
            const auto it = now.find (name);
            const bool same = it != now.end() && it->second == value;
            if (! same)
                std::cout << "    " << name << ": \"" << value << "\" -> " << (it != now.end() ? "\"" + it->second + "\"" : juce::String ("gone")) << "\n";
            CHECK (same);
        }
        const auto state = settings.getDeviceState();
        REQUIRE (state != nullptr);
        CHECK (state->getStringAttribute ("deviceType") == "DuplexBackend");
        CHECK (state->getStringAttribute ("audioOutputDeviceName") == kSpeakers);
        CHECK (state->getStringAttribute ("flubOutputEndpointId") == "{0.0.0.00000000}.{speakers}");
        CHECK (state->getStringAttribute ("flubOutputHardwareId") == "USB\\VID_10F5");
        CHECK (state->getStringAttribute ("flubInputDeviceName") == kMic);
        CHECK (! state->hasAttribute ("flubInputPicked"));
    }
}

TEST_CASE ("App: E42e Measure latency opens the microphone for the measurement and closes it after")
{
    flubapptest::TempFolder temp;
    std::vector<juce::String> opened;
    EngineController::Options options;
    options.restoreState = false;
    options.enableAppRouting = false;
    options.settingsFile = temp.file ("settings.xml");
    options.persistSettings = false;
    options.deviceState = std::shared_ptr<juce::XmlElement> (InputRig::savedWith (kHeadset, kMic).release());
    options.beforeDeviceOpen = [&opened] (AudioEngineHost& h)
    {
        h.setDeviceWatcher (nullptr);
        h.getDeviceManager().addAudioDeviceType (std::make_unique<DuplexBackend> (opened, true));
    };
    EngineController controller (options);
    auto& host = controller.getHost();
    const auto input = [&] { return host.getDeviceManager().getAudioDeviceSetup().inputDeviceName; };
    REQUIRE (host.getStatus().deviceOpen);
    CHECK (input().isEmpty());
    CHECK (controller.whyCannotMeasureLatency (EngineController::LatencyMode::DeviceOnly).isEmpty());
    CHECK (controller.startLatencyMeasurement (EngineController::LatencyMode::DeviceOnly).isEmpty());
    CHECK (input() == kMic);
    CHECK (controller.getLatencyMeasurement().phase == LatencyMeasurer::Phase::Running);
    controller.setDeviceInputMode (AppSettings::DeviceInputMode::Off); // the measurement still needs it
    CHECK (input() == kMic);
    controller.cancelLatencyMeasurement();
    REQUIRE (flubapptest::pumpMessagesUntil ([&] { return controller.getLatencyMeasurement().phase == LatencyMeasurer::Phase::Failed; }));
    juce::MessageManager::getInstance()->runDispatchLoopUntil (50);
    CHECK (input().isEmpty());

    // The strips' use of the input opens and closes it.
    controller.reopenDevice();
    CHECK (input().isEmpty());
    controller.setDeviceInputMode (AppSettings::DeviceInputMode::On);
    CHECK (input() == kMic);
    CHECK (controller.getDeviceInputStrip() >= 0);
    controller.setDeviceInputMode (AppSettings::DeviceInputMode::Automatic);
    CHECK (input().isEmpty());
    CHECK (controller.getDeviceInputStrip() < 0);
}

// =============================================================================
// Routing, settings, words
// =============================================================================
TEST_CASE ("App: E42e routing names the output device an app has to itself, and the host opens it")
{
    using namespace flubapptest;
    using Endpoint = flub::platform::AppAudioRouter::OutputEndpoint;
    const std::vector<Endpoint> endpoints { { "default", "Headset" }, { "out", "Speakers" }, { "spdif", "Digital Audio (S/PDIF)" } };
    const auto solo = [&] (const std::vector<flub::platform::AudioSessionInfo>& sessions, const std::string& output = "out")
    { return AppRouting::soloEndpointOf (10, sessions, output, endpoints); };
    CHECK (solo ({ makeSession (10, "edge.exe", "spdif") }) == "spdif");
    CHECK (solo ({ makeSession (10, "edge.exe", "spdif"), makeSession (11, "game.exe", "out"), makeSession (12, "idle.exe", "spdif", 0, false) }) == "spdif");
    CHECK (solo ({ makeSession (10, "edge.exe", "spdif"), makeSession (11, "game.exe", "spdif") }).empty());                  // shared
    CHECK (solo ({ makeSession (10, "edge.exe", "spdif"), makeSession (10, "edge.exe", "default") }).empty());                // on two
    CHECK (solo ({ makeSession (10, "edge.exe", "default") }).empty());                                                       // the system's
    CHECK (solo ({ makeSession (10, "edge.exe", "out") }).empty());                                                           // Flubsound's own output
    CHECK (solo ({ makeSession (10, "edge.exe", "spdif") }, "").empty());                                                     // not known
    CHECK (solo ({ makeSession (10, "edge.exe", "elsewhere") }).empty());
    CHECK (AppRouting::soloEndpointOf (10, { makeSession (10, "edge.exe", "spdif") }, "out", {}).empty());

    // Through the worker and the host: opened, closed when another app plays there, opened again.
    struct Listening final : flub::platform::EndpointLoopbackCapture
    {
        explicit Listening (juce::StringArray& o) : open (o) {}
        ~Listening() override { stop(); }
        bool start (const std::string& id, double, int, FrameCallback, std::string&) override
        {
            open.add (name = juce::String (id));
            return true;
        }
        void stop() override
        {
            open.removeString (name);
            name = {};
        }
        bool isRunning() const override { return name.isNotEmpty(); }
        juce::StringArray& open;
        juce::String name;
    };
    TempFolder temp;
    juce::StringArray open;
    AppSettings settings (temp.file ("settings.xml"), false);
    settings.setRoutingMethod (AppSettings::RoutingMethod::ProcessCapture);
    AudioEngineHost host;
    const auto starts = useCountingCaptures (host);
    host.setEndpointCaptureFactory ([&open] { return std::make_unique<Listening> (open); });
    AudioServiceScript script;
    script.movable = false;
    script.outputMovable = true;
    script.endpoints = endpoints;
    script.setSessions ({ makeSession (10, "edge.exe", "spdif") });
    AppRouting routing (host, settings, std::make_unique<ScriptedRouter> (script), true);
    routing.setOutputDeviceSource ([] { return juce::String ("Speakers"); });
    routing.setInputDeviceSource ([] { return juce::String(); });
    routing.setRoute ("edge.exe", "Music");
    routing.start();
    REQUIRE (pumpMessagesUntil ([&] { return open.joinIntoString (",") == "spdif"; }));
    const auto pass = [&]
    {
        routing.refresh();
        const int seen = script.getEnumerations();
        pumpMessagesUntil ([&] { return script.getEnumerations() > seen; });
        juce::MessageManager::getInstance()->runDispatchLoopUntil (30);
    };
    script.setSessions ({ makeSession (10, "edge.exe", "spdif", 0, false) }); // paused: kept
    pass();
    CHECK (open.size() == 1);
    script.setSessions ({ makeSession (10, "edge.exe", "spdif"), makeSession (11, "game.exe", "spdif") });
    routing.refresh();
    CHECK (pumpMessagesUntil ([&] { return open.isEmpty(); }));
    CHECK (findRoutedApp (routing, 10)->captureId >= 0); // its own capture goes on
    script.setSessions ({ makeSession (10, "edge.exe", "spdif") });
    routing.refresh();
    CHECK (pumpMessagesUntil ([&] { return open.size() == 1; }));
    host.setShortDelay (false);
    CHECK (open.isEmpty());
    host.setShortDelay (true);
    pass();
    CHECK (open.size() == 1);
    routing.shutdown();
    CHECK (open.isEmpty());
    CHECK ((*starts)[10] == 1);
}

TEST_CASE ("App: E42e the switch and what each output needed are stored, and the panel and the readout name the parts")
{
    flubapptest::TempFolder temp;
    {
        AppSettings settings (temp.file ("settings.xml"), true);
        CHECK (settings.getShortDelay()); // on by default
        CHECK (settings.getOutputSpares().empty());
        settings.setShortDelay (false);
        settings.setOutputSpares ({ { "Windows Audio|Headset|480", 1 }, { "Windows Audio|Speakers|128", 0 } });
        CHECK (settings.getOutputFailures().empty());
        settings.setOutputFailures ({ { "Windows Audio|Headset|480", AudioEngineHost::packOutputFailures (5u, 20812) } });
        settings.setBufferFloors ({ { "Windows Audio|Headset", 960 } });
        settings.save();
    }
    AppSettings settings (temp.file ("settings.xml"), true);
    CHECK (! settings.getShortDelay());
    const auto spares = settings.getOutputSpares();
    REQUIRE (spares.size() == 2);
    CHECK (spares.at ("Windows Audio|Headset|480") == 1);
    CHECK (spares.at ("Windows Audio|Speakers|128") == 0);
    CHECK (settings.getBufferFloors().size() == 1);
    const auto failures = settings.getOutputFailures();
    REQUIRE (failures.size() == 1);
    CHECK ((failures.at ("Windows Audio|Headset|480") & 0xff) == 5);
    CHECK ((failures.at ("Windows Audio|Headset|480") >> 8) == 20812);

    EngineController::Options options;
    options.openAudioDevice = false;
    options.restoreState = false;
    options.enableAppRouting = false;
    options.settingsFile = temp.file ("other.xml");
    options.persistSettings = false;
    EngineController controller (options);
    ui::LatencyPanel panel (controller);
    panel.setSize (620, panel.getHeightForWidth (620));
    CHECK (panel.getShortDelayToggle().getToggleState());
    CHECK (panel.getShortDelayToggle().getY() >= panel.getAutomaticToggle().getBottom());
    CHECK (panel.getModeBox().getY() > panel.getShortDelayToggle().getBottom());
    panel.getShortDelayToggle().setToggleState (false, juce::dontSendNotification);
    panel.getShortDelayToggle().onClick();
    CHECK (! controller.getShortDelay());
    CHECK (! controller.getSettings().getShortDelay());

    LatencyInfo info;
    info.valid = info.estimated = true;
    info.deviceOutputMs = 10.0;
    info.osBufferMs = 0.3;
    info.outputHeldBack = true;
    info.outputSpare = 1;
    info.engineMs = 5.4;
    info.numPaths = 2;
    info.paths[0] = { LatencyInfo::Path::Source::AppCapture, 1, 12.0, 5.4, 10.0, 0.0, 0.3, 37.5, false, false, true };
    info.paths[1] = { LatencyInfo::Path::Source::AppCapture, 0, 11.0, 5.4, 10.0, 0.0, 0.0, 0.0, false, true, true };
    CHECK (ui::HeaderBar::describeLatencyPath (info.paths[0], "Music")
           == "Music from app capture: Windows' app capture ~37.5 + capture buffer 12.0 + engine 5.4 + device out 10.0 + Windows' buffer 0.3 = 65.2 ms");
    CHECK (ui::HeaderBar::describeLatencyPath (info.paths[1], "Game")
           == "Game from the app's own output device: capture buffer 11.0 + engine 5.4 + device out 10.0 = 26.4 ms");
    // The longest path holds a delay that is only typical: whole milliseconds there; measured, or without it, a decimal.
    CHECK (ui::HeaderBar::formatLatencyReadout (info) == "~65 ms");
    auto exact = info;
    exact.paths[0].routeMeasured = true;
    CHECK (ui::HeaderBar::formatLatencyReadout (exact) == "~65.2 ms");
    exact.paths[0] = info.paths[1];
    exact.numPaths = 1;
    CHECK (ui::HeaderBar::formatLatencyReadout (exact) == "~26.4 ms");
    CHECK (! ui::HeaderBar::describeLatency (exact, { "Game", "Music" }).contains ("another amount at every start"));
    const auto tip = ui::HeaderBar::describeLatency (info, { "Game", "Music" });
    CHECK (tip.contains ("another amount at every start"));
    CHECK (tip.contains ("Windows' buffer beyond them is read while it runs"));
    CHECK (! tip.contains ("is estimated"));
    CHECK (ui::SettingsDialog::describeLatencyPaths (info, { "Game", "Music" })
           == "Music (app capture) 65.2 ms = Windows' app capture ~37.5 + capture 12.0 + engine 5.4 + out 10.0 + Windows 0.3 (estimated)\n"
              "Game (the app's own output device) 26.4 ms = capture 11.0 + engine 5.4 + out 10.0 (estimated)");
    AudioEngineHost::BufferInfo buffer;
    buffer.deviceOpen = buffer.managed = buffer.automatic = true;
    buffer.deviceTypeName = "Windows Audio (Low Latency Mode)";
    buffer.sampleRate = 48000.0;
    buffer.current = buffer.target = buffer.smallest = buffer.largest = 480;
    buffer.reason = buffer::Reason::OnlyOne;
    const auto text = ui::LatencyPanel::describeBuffer (buffer, info, 0);
    std::cout << "    " << text << "\n";
    CHECK (text.contains ("sound waits 10.3 ms in the output (read while it runs; a full buffer is about 32 ms), 1 spare block of it for this PC + engine 5.4 ms."));
}
