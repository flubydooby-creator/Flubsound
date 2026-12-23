// App-level tests: docs/13 S12, the real glitch counts inside the app.
//   * AudioEngineHost on a fake device whose buffer is drained by a clock of
//     its own, as Windows' audio engine does: a callback held back for 45 ms
//     counts exactly one output underrun, as long as what the device lost;
//     the figures of a device that starts again start at 0; a device without
//     a probe measures nothing; the readings allocate and lock nothing.
//   * The words (engine/DropoutText.h) in the header's readout and tooltip,
//     Settings' CPU line and capture lines, the latency panel (a line of fixed
//     height) and the event log: output underruns, xruns and microphone
//     glitches are never mixed up.
//   * The overload watchdog and the buffer back-off react to the output's
//     underruns, not to the microphone's glitches or a late callback that
//     lost nothing.
//   * DriftCompensatedFifo's level range.
// The counting itself: tests/test_glitch_counters.cpp.
#include "AppTestSupport.h"

#include "diagnostics/DiagnosticsMonitor.h"
#include "engine/AudioEngineHost.h"
#include "engine/DriftCompensatedFifo.h"
#include "engine/DropoutText.h"
#include "engine/EngineController.h"
#include "shell/DeviceSoak.h"
#include "ui/HeaderBar.h"
#include "ui/LatencyPanel.h"
#include "ui/SettingsDialog.h"

#include <array>
#include <chrono>
#include <cmath>
#include <memory>
#include <thread>
#include <vector>

using namespace flub::app;

namespace
{
/** A shared-mode output in real time: the engine takes one period every
    period, and what it does not find is a gap. */
struct RealTimeBuffer
{
    static constexpr int kPeriod = 480, kFrames = 1056;
    static constexpr double kRate = 48000.0;
    using Clock = std::chrono::steady_clock;

    Clock::time_point start = Clock::now();
    int64_t passes = 0;
    int queued = 0;
    int64_t lost = 0;
    int gaps = 0;
    bool playing = false, inGap = false;

    int read()
    {
        const double t = std::chrono::duration<double> (Clock::now() - start).count();
        for (; static_cast<double> (passes + 1) * kPeriod / kRate <= t; ++passes)
        {
            const int taken = std::min (queued, kPeriod);
            queued -= taken;
            if (playing && taken < kPeriod)
            {
                lost += kPeriod - taken;
                gaps += inGap ? 0 : 1;
            }
            inGap = playing && taken < kPeriod;
            playing = playing || taken > 0;
        }
        return queued;
    }
};

struct BufferProbe final : flub::platform::OutputBufferProbe
{
    explicit BufferProbe (RealTimeBuffer& b) : buffer (b) {}
    int queuedFrames() noexcept override { return buffer.read(); }
    RealTimeBuffer& buffer;
};

struct StallingSource final : StripSignalSource
{
    int stallMs = 0;
    bool renderStrip (int, const flub::AudioBlock&) override
    {
        if (const int ms = std::exchange (stallMs, 0); ms > 0)
            std::this_thread::sleep_for (std::chrono::milliseconds (ms));
        return false;
    }
};

void openVirtualDevice (AudioEngineHost& host)
{
    host.getDeviceManager().addAudioDeviceType (std::make_unique<SoakVirtualDeviceType>());
    host.setDeviceWatcher (nullptr);
    host.setAutomaticBufferSize (false);
    juce::XmlElement saved ("DEVICESETUP");
    saved.setAttribute ("deviceType", SoakVirtualDeviceType::kTypeName);
    saved.setAttribute ("audioOutputDeviceName", SoakVirtualDeviceType::kOutputName);
    saved.setAttribute ("audioDeviceBufferSize", 480);
    host.openDevice (&saved, 0, 2);
}

EngineStatus runningStatus()
{
    EngineStatus st;
    st.deviceOpen = st.running = true;
    st.deviceName = "Speakers";
    st.deviceTypeName = "Windows Audio (Low Latency Mode)";
    st.cpuLoad = 0.2;
    return st;
}

/** Shared-mode WASAPI with the headset's microphone open. */
EngineStatus wasapiStatus (uint64_t underruns, double lostMs, int microphone)
{
    auto st = runningStatus();
    st.outputUnderruns.measured = true;
    st.outputUnderruns.count = st.outputUnderruns.total = underruns;
    st.outputUnderruns.lostMs = st.outputUnderruns.totalLostMs = lostMs;
    st.xruns = microphone;
    st.xrunsAreMicrophone = true;
    st.glitches = microphone;
    return st;
}

EngineController::Options headlessOptions (const flubapptest::TempFolder& temp)
{
    EngineController::Options o;
    o.openAudioDevice = false;
    o.restoreState = false;
    o.enableAppRouting = false;
    o.settingsFile = temp.file ("settings.xml");
    o.persistSettings = false;
    return o;
}
} // namespace

TEST_CASE ("App: S12 output underruns: a callback held back for 45 ms counts exactly one, as long as what the device lost")
{
    // Real time (0.5 s): a busy test machine may hold a callback back as
    // well. The simulated device knows, so the counts are held against it; a
    // run with exactly the one gap is asked for up to four times.
    bool sawExactlyOne = false;
    for (int attempt = 0; attempt < 4 && ! sawExactlyOne; ++attempt)
    {
        AudioEngineHost host;
        RealTimeBuffer buffer;
        host.setOutputBufferProbeFactory ([&] (juce::AudioIODevice&) { return std::make_unique<BufferProbe> (buffer); });
        openVirtualDevice (host);
        auto* device = dynamic_cast<SoakVirtualDevice*> (host.getDeviceManager().getCurrentAudioDevice());
        REQUIRE (device != nullptr);
        StallingSource source;
        host.setDeviceSignalSource (&source);
        const auto round = [&]
        {
            device->process();
            // Then the backend's loop: the block goes into the buffer as space appears.
            for (int left = 480; left > 0;)
            {
                const int n = std::min (left, RealTimeBuffer::kFrames - buffer.read());
                buffer.queued += n;
                left -= n;
                if (left > 0)
                    std::this_thread::sleep_for (std::chrono::milliseconds (1));
            }
        };
        for (int b = 0; b < 22; ++b)
            round();
        CHECK (host.getStatus().outputUnderruns.measured);
        source.stallMs = 45;
        for (int b = 0; b < 14; ++b)
            round();
        const auto counted = host.getStatus().outputUnderruns;
        const double lostMs = 1000.0 * static_cast<double> (buffer.lost) / RealTimeBuffer::kRate;
        std::cout << "    " << buffer.gaps << " gap(s) of " << lostMs << " ms in the device; counted " << counted.count << ", " << counted.lostMs << " ms\n";
        CHECK (counted.count >= 1);
        CHECK (counted.count <= static_cast<uint64_t> (buffer.gaps)); // gaps within 30 ms are one
        if (buffer.gaps == 1)
        {
            sawExactlyOne = true;
            CHECK (counted.count == 1);
            CHECK_NEAR (counted.lostMs, lostMs, 5.0); // this thread's wake-ups are in it here (exact: test_glitch_counters.cpp)
            CHECK (counted.total == 1);

            // The device starts again: its own count starts at 0, the session's stays.
            auto setup = host.getDeviceManager().getAudioDeviceSetup();
            setup.bufferSize = 512;
            host.getDeviceManager().setAudioDeviceSetup (setup, true);
            const auto after = host.getStatus().outputUnderruns;
            CHECK (after.measured);
            CHECK (after.count == 0);
            CHECK (after.lostMs == 0.0);
            CHECK (after.total == 1);
        }
        host.setDeviceSignalSource (nullptr);
        host.closeDevice();
        CHECK (! host.getStatus().outputUnderruns.measured);
    }
    CHECK (sawExactlyOne);
}

TEST_CASE ("App: S12 output underruns: a device without a probe measures nothing, and the readings allocate and lock nothing in the callback")
{
    {
        AudioEngineHost host;
        openVirtualDevice (host); // the platform's probe knows WASAPI devices only
        CHECK (host.getStatus().deviceOpen);
        CHECK (! host.getStatus().outputUnderruns.measured);
        CHECK (! host.getStatus().xrunsAreMicrophone);
    }
    AudioEngineHost host;
    RealTimeBuffer buffer;
    host.setOutputBufferProbeFactory ([&] (juce::AudioIODevice&) { return std::make_unique<BufferProbe> (buffer); });
    openVirtualDevice (host);
    CHECK (host.getStatus().outputUnderruns.measured);
    // The host's own callback: JUCE's device manager in front of it takes a lock.
    std::vector<float> left (480), right (480);
    const std::array<float*, 2> outs { left.data(), right.data() };
    const auto callback = [&] { host.audioDeviceIOCallbackWithContext (nullptr, 0, outs.data(), 2, 480, juce::AudioIODeviceCallbackContext {}); };
    for (int b = 0; b < 20; ++b)
        callback();
    flubapptest::RealtimeProbe probe;
    for (int b = 0; b < 200; ++b)
        callback();
    CHECK (probe.allocations() == 0);
    CHECK (probe.deallocations() == 0);
    if (flubapptest::lockCountingAvailable())
        CHECK (probe.locks() == 0);
}

TEST_CASE ("App: S12 the words: the header, its tooltip and Settings name output underruns, xruns and microphone glitches for what they are")
{
    const OverloadWatchdog::State calm;
    // Shared-mode WASAPI, headset microphone open: 3 of its glitches are not the output's.
    const auto quiet = wasapiStatus (0, 0.0, 3);
    CHECK (ui::HeaderBar::formatCpuReadout (quiet, calm).value.endsWith ("0 xr"));
    const auto tip = ui::HeaderBar::describeCpu (quiet, calm);
    CHECK (tip.contains ("0 output underruns since the device started"));
    CHECK (tip.contains ("3 microphone glitches (gaps in the input, not in what you hear)"));
    CHECK (! tip.contains ("xrun"));
    CHECK (ui::SettingsDialog::describeCpuLine (quiet, calm).contains ("0 output underruns"));

    const auto two = wasapiStatus (2, 24.04, 1);
    CHECK (ui::HeaderBar::formatCpuReadout (two, calm).value.endsWith ("2 xr"));
    CHECK (ui::HeaderBar::describeCpu (two, calm).contains ("2 output underruns (24.0 ms of sound lost) since the device started; 1 microphone glitch ("));
    CHECK (ui::SettingsDialog::describeCpuLine (two, calm).contains ("2 output underruns (24.0 ms of sound lost)"));
    CHECK (dropouts::describeForSettings (two)
           == "Dropouts since the device started: 2 output underruns (24.0 ms of sound lost). 1 microphone glitch (gaps in the input, not in what you hear).");

    // Exclusive mode (nothing to read) with a microphone: its count is not shown as the output's.
    auto exclusive = quiet;
    exclusive.outputUnderruns.measured = false;
    CHECK (! ui::HeaderBar::formatCpuReadout (exclusive, calm).value.contains ("xr"));
    CHECK (ui::HeaderBar::describeCpu (exclusive, calm).contains ("3 microphone glitches"));
    CHECK (dropouts::describeForSettings (exclusive).startsWith ("Dropouts: this device type does not say when the output ran dry."));

    // A backend that counts xruns itself (ALSA, the PipeWire node): as before.
    auto alsa = runningStatus();
    alsa.xruns = 1;
    alsa.glitches = 1;
    CHECK (ui::HeaderBar::formatCpuReadout (alsa, calm).value.endsWith ("1 xr"));
    CHECK (ui::HeaderBar::describeCpu (alsa, calm).contains ("1 xrun reported by the device since it started"));
    CHECK (dropouts::describeForSettings (alsa) == "Dropouts since the device started: 1 xrun by the device's own count.");
    CHECK (dropouts::describeForSettings ({}).isEmpty()); // no device

    // A capture's gaps: only where the OS tells.
    EngineController::CaptureStream stream;
    stream.appName = "Edge";
    stream.info.running = true;
    CHECK (! ui::SettingsDialog::describeCaptureStreams ({ stream }).contains ("gap"));
    stream.info.gaps.measured = true;
    CHECK (ui::SettingsDialog::describeCaptureStreams ({ stream }).contains ("0 underruns, 0 overflows, 0 gaps"));
    stream.info.gaps.gaps = 1;
    CHECK (ui::SettingsDialog::describeCaptureStreams ({ stream }).contains ("0 overflows, 1 gap"));
}

TEST_CASE ("App: S12 the latency panel's dropout line keeps its height whatever it says")
{
    flubapptest::TempFolder temp;
    EngineController controller (headlessOptions (temp));
    ui::LatencyPanel panel (controller);
    for (const int width : { 420, 640, 900 })
    {
        const int before = panel.getHeightForWidth (width);
        panel.setSize (width, before);
        panel.refresh();
        CHECK (panel.getDropoutText().isEmpty()); // no device
        const auto button = panel.getMeasureButton().getBounds();
        CHECK (button.getBottom() <= before);

        // The reserved room fits every text the line can show.
        auto worst = wasapiStatus (99999, 123456.7, 9999);
        CHECK (dropouts::describeForSettings (worst).length() <= dropouts::longestForSettings().length());
        for (const auto& st : { wasapiStatus (0, 0.0, 0), wasapiStatus (2, 24.0, 1), runningStatus() })
            CHECK (dropouts::describeForSettings (st).length() <= dropouts::longestForSettings().length());
        CHECK (panel.getHeightForWidth (width) == before);
        CHECK (panel.getMeasureButton().getBounds() == button);
    }
    controller.shutdown();

    // With a device whose buffer can be read: the line, also for a screen
    // reader, in the room it had.
    DeviceSoakOptions o;
    o.device = SoakVirtualDeviceType::kOutputName;
    o.bufferSize = 480;
    EngineController running (DeviceSoak::makeEngineOptions (o, DeviceSoak::Clock::Virtual, temp.file ("running.xml")));
    RealTimeBuffer buffer;
    running.getHost().setOutputBufferProbeFactory ([&] (juce::AudioIODevice&) { return std::make_unique<BufferProbe> (buffer); });
    ui::LatencyPanel live (running);
    live.setSize (640, live.getHeightForWidth (640));
    live.refresh();
    CHECK (live.getDropoutText() == "Dropouts: this device type does not say when the output ran dry."); // opened before the probe
    const int height = live.getHeightForWidth (640);
    auto setup = running.getDeviceManager().getAudioDeviceSetup();
    setup.bufferSize = 512;
    running.getDeviceManager().setAudioDeviceSetup (setup, true);
    live.refresh();
    CHECK (live.getDropoutText() == "Dropouts since the device started: 0 output underruns.");
    CHECK (live.getDescription() == live.getDropoutText());
    CHECK (live.getHeightForWidth (640) == height);
    running.shutdown();
}

TEST_CASE ("App: S12 the event log names the output's underruns and the microphone's glitches")
{
    diagnostics::EngineSnapshot s;
    s.deviceOpen = true;
    s.deviceType = "Windows Audio";
    diagnostics::EventLogBuilder log;
    juce::StringArray lines;
    juce::uint32 now = 1000;
    const auto poll = [&]
    {
        lines.addArray (log.update (s, now));
        now += 500;
    };
    poll();
    s.outputUnderruns = 2;
    s.outputLostMicros = 24000;
    s.microphoneGlitches = 1;
    poll();
    for (int i = 0; i < 200; ++i) // past the counter line's interval
        poll();
    const auto text = lines.joinIntoString ("\n");
    std::cout << "    " << text.replace ("\n", "\n    ") << "\n";
    CHECK (text.contains ("2 output underruns (24.0 ms of sound lost)"));
    CHECK (text.contains ("1 microphone glitch"));
    CHECK (! text.contains ("xrun"));
    // Once.
    CHECK (text.indexOf ("output underruns") == text.lastIndexOf ("output underruns"));
}

TEST_CASE ("App: S12 the watchdog and the buffer back-off count the output's underruns, not the microphone's or a late callback's")
{
    flubapptest::TempFolder temp;
    EngineController controller (headlessOptions (temp));
    // The microphone glitches three times a poll: nothing is wrong with the output.
    for (int i = 1; i <= 12; ++i)
        controller.updateOverloadWatchdog (wasapiStatus (0, 0.0, 3 * i));
    CHECK (! controller.getOverloadState().overloaded);
    CHECK (controller.getOverloadState().episodes == 0);

    // The same numbers as real underruns: repeated dropouts.
    for (int i = 1; i <= 12; ++i)
        controller.updateOverloadWatchdog (wasapiStatus (static_cast<uint64_t> (3 * i), 10.0 * i, 36));
    CHECK (controller.getOverloadState().overloaded);
    CHECK (controller.getOverloadState().episodes == 1);
    controller.shutdown();
}

TEST_CASE ("App: S12 capture FIFO: the level's range since its reset is the real margin, and an underrun takes it to 0")
{
    DriftCompensatedFifo fifo;
    fifo.prepare (2, 48000.0, 48000.0, 128);
    std::vector<float> packet (2 * 480, 0.1f);
    std::array<std::vector<float>, 2> out { std::vector<float> (128), std::vector<float> (128) };
    const std::array<float*, 2> outs { out[0].data(), out[1].data() };
    int due = 0;
    // Packets of 480 frames every 480 frames; `drop` leaves that many out.
    const auto run = [&] (int blocks, int drop)
    {
        for (int b = 0; b < blocks; ++b)
        {
            for (due += 128; due >= 480; due -= 480)
            {
                if (drop > 0)
                    --drop;
                else
                    fifo.push (packet.data(), 480, 2);
            }
            fifo.pull (outs.data(), 2, 128, false);
        }
    };
    CHECK (fifo.getStats().lowestMs == 0.0f); // nothing streamed yet
    run (4000, 0);
    fifo.resetLevelRange();
    run (4000, 0);
    const auto steady = fifo.getStats();
    std::cout << "    480-frame packets, 128-frame blocks: target " << steady.targetMs << " ms, level " << steady.lowestMs << " .. " << steady.highestMs << " ms\n";
    CHECK (steady.underruns == 0);
    CHECK (steady.lowestMs > 0.0f);
    CHECK (steady.lowestMs < steady.targetMs);
    // One packet and one block apart: that is the swing.
    CHECK_NEAR (steady.highestMs - steady.lowestMs, 1000.0f * 608.0f / 48000.0f, 3.0f);

    run (400, 3); // 30 ms without a packet: more than it holds
    const auto after = fifo.getStats();
    CHECK (after.underruns == 1);
    CHECK (after.lowestMs == 0.0f);
    fifo.resetLevelRange();
    run (4000, 0);
    CHECK (fifo.getStats().lowestMs > 0.0f);
    CHECK (fifo.getStats().underruns == 1); // the counts are not the range's
}

TEST_CASE ("App: S12 capture FIFO: on two clocks the level falls a packet lower than on one, so one clock says nothing about a smaller buffer")
{
    // 480-frame packets and blocks, as Windows' capture and the headset's
    // device have them; the packets come 4 ms after a callback. On clocks
    // 50 ppm apart they slide past the callbacks once in 200 s.
    const auto lowest = [] (double ppm)
    {
        DriftCompensatedFifo fifo;
        fifo.prepare (2, 48000.0, 48000.0, 480);
        std::vector<float> packet (2 * 480, 0.1f), left (480), right (480);
        const std::array<float*, 2> outs { left.data(), right.data() };
        const double packetSeconds = 0.01 / (1.0 + 1.0e-6 * ppm);
        int64_t packets = 0;
        for (int64_t b = 0; b < 42000; ++b) // 420 s
        {
            for (; 0.004 + static_cast<double> (packets) * packetSeconds <= 0.01 * static_cast<double> (b); ++packets)
                fifo.push (packet.data(), 480, 2);
            fifo.pull (outs.data(), 2, 480, false);
            if (b == 6000)
                fifo.resetLevelRange();
        }
        const auto s = fifo.getStats();
        std::cout << "    " << ppm << " ppm apart: target " << s.targetMs << " ms, level " << s.lowestMs << " .. " << s.highestMs << " ms, " << s.underruns << " underruns\n";
        CHECK (s.underruns == 0);
        return s.lowestMs;
    };
    CHECK_NEAR (lowest (0.0), 10.06f, 0.1f); // the capture soak on S/PDIF read the same
    CHECK (lowest (-50.0) < 0.5f);
}
