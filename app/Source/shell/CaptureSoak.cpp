#include "CaptureSoak.h"

#include "diagnostics/ProcessStats.h"
#include "engine/AppRouting.h"
#include "engine/DropoutText.h"
#include "platform/PlatformBridge.h"

#include "flub/common/AudioBlock.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>

#if defined(_WIN32)
 #ifndef NOMINMAX
  #define NOMINMAX
 #endif
 #ifndef WIN32_LEAN_AND_MEAN
  #define WIN32_LEAN_AND_MEAN
 #endif
 #include <windows.h>
 #include <process.h>
#else
 #include <unistd.h>
#endif

namespace flub::app
{
namespace
{
constexpr int kReportVersion = 1;
constexpr double kTapSeconds = 4.0;
constexpr double kStallSeconds = 15.0;      // no frames for this long: aborted
constexpr double kStatusIntervalMs = 1000.0;
constexpr double kBeatMs = 1000.0;          // the control file is touched this often
constexpr double kChildStatusMs = 500.0;
constexpr int kVirtualBlocksPerStep = 32;
constexpr int kMaxListed = 60;              // events in the summary
constexpr double kFifoSpareMs = 1.0;        // kept when a smaller FIFO target is suggested

double nowMs() noexcept
{
    return juce::Time::getMillisecondCounterHiRes();
}

uint64_t steadyNs() noexcept
{
    return static_cast<uint64_t> (std::chrono::duration_cast<std::chrono::nanoseconds> (std::chrono::steady_clock::now().time_since_epoch()).count());
}

int ownProcessId() noexcept
{
   #if defined(_WIN32)
    return _getpid();
   #else
    return static_cast<int> (getpid());
   #endif
}

double round3 (double v) noexcept
{
    return std::round (v * 1000.0) / 1000.0;
}

juce::var v64 (int64_t value)
{
    return juce::var (static_cast<juce::int64> (value));
}

juce::var v64 (uint64_t value)
{
    return juce::var (static_cast<juce::int64> (value));
}

/** The programme both ends render: the source plays it, the soak compares
    with it. */
std::unique_ptr<TestSignalGenerator> makeProgramme (double sampleRate)
{
    auto generator = std::make_unique<TestSignalGenerator> (sampleRate);
    generator->setProgramme (0, TestSignalGenerator::Programme::Music, SoakSourcePlayer::kGainDb);
    return generator;
}

} // namespace

/** One stream of the path: its tap, and the detector on it. */
struct CaptureSoak::Stream
{
    flub::StreamTap tap;
    flub::DiscontinuitySettings settings;
    flub::DiscontinuityDetector detector;
    std::array<int64_t, flub::kNumDiscontinuityTypes> counts {};
    std::vector<flub::Discontinuity> events; // frames of this stream
    int64_t segmentStart = -1, expected = 0;
    static constexpr float kSoundLevel = 1.0e-4f; // -80 dBFS (the engine's output is not exactly 0 on silence)
    int64_t firstSound = -1; // the stream's first frame at that level: where the programme begins in it
    int64_t skipped = 0;     // frames the tap dropped (this thread fell behind)
    std::vector<float> left, right;

    void prepare (double rate, int block)
    {
        settings.blockSize = block;
        settings.maxReported = 500;
        detector.prepare (rate, 2, settings);
        left.resize (flub::StreamTap::kChunkFrames);
        right.resize (flub::StreamTap::kChunkFrames);
        tap.prepare (static_cast<int> (kTapSeconds * rate));
    }

    void closeSegment()
    {
        if (segmentStart < 0)
            return;
        detector.finish();
        for (int t = 0; t < flub::kNumDiscontinuityTypes; ++t)
            counts[static_cast<size_t> (t)] += detector.count (static_cast<flub::DiscontinuityType> (t));
        for (auto e : detector.events())
        {
            e.frame += segmentStart;
            events.push_back (e);
        }
        detector.reset();
        segmentStart = -1;
    }

    /** What the tap holds; `each` gets every chunk (frames missing before
        it, left, right, frames). */
    template <typename Each>
    void drain (Each&& each)
    {
        flub::StreamTap::Chunk chunk;
        while (tap.read (chunk))
        {
            const int64_t missing = chunk.frame - expected;
            if (missing > 0)
            {
                skipped += missing;
                closeSegment(); // the splice is not a click
            }
            if (segmentStart < 0)
                segmentStart = chunk.frame;
            expected = chunk.frame + chunk.numFrames;
            for (int i = 0; i < chunk.numFrames; ++i)
            {
                left[static_cast<size_t> (i)] = chunk.samples[2 * i];
                right[static_cast<size_t> (i)] = chunk.samples[2 * i + 1];
                if (firstSound < 0 && std::max (std::abs (chunk.samples[2 * i]), std::abs (chunk.samples[2 * i + 1])) >= kSoundLevel)
                    firstSound = chunk.frame + i;
            }
            const std::array<const float*, 2> ch { left.data(), right.data() };
            detector.process (ch.data(), chunk.numFrames);
            each (missing, left.data(), right.data(), chunk.numFrames);
        }
    }

    int64_t total() const noexcept
    {
        int64_t t = 0;
        for (const auto c : counts)
            t += c;
        return t;
    }

    juce::String describe() const
    {
        return juce::String (counts[0]) + " clicks, " + juce::String (counts[1]) + " dropouts, " + juce::String (counts[2]) + " non-finite, "
               + juce::String (counts[3]) + " DC steps" + (skipped > 0 ? " (" + juce::String (skipped) + " frames not seen)" : juce::String());
    }
};

/** The platform's capture with a copy of what it delivers on its way to the
    FIFO. */
class CaptureSoak::TeeCapture final : public flub::platform::ProcessLoopbackCapture
{
public:
    TeeCapture (CaptureSoak& soakToTell, std::unique_ptr<ProcessLoopbackCapture> wrapped)
        : soak (soakToTell), inner (std::move (wrapped)), tap (soak.captured->tap)
    {
        soak.tee = this;
    }

    ~TeeCapture() override
    {
        inner.reset(); // its thread first
        if (soak.tee == this)
            soak.tee = nullptr;
       #if defined(_WIN32)
        if (thread != nullptr)
            CloseHandle (thread);
       #endif
    }

    bool isSupported() const override { return inner->isSupported(); }
    bool start (uint32_t processId, bool includeProcessTree, double rate, int numChannels, FrameCallback callback, std::string& error) override
    {
        ++soak.captureStarts;
        deliver = std::move (callback);
        return inner->start (processId, includeProcessTree, rate, numChannels,
                             [this] (const float* samples, int numFrames, int channels)
                             {
                                 copy (samples, numFrames, channels);
                                 deliver (samples, numFrames, channels);
                             },
                             error);
    }
    void stop() override { inner->stop(); }
    bool isRunning() const override { return inner->isRunning(); }
    flub::platform::CaptureGaps getGaps() const override { return inner->getGaps(); }
    double getTypicalDelayMs() const override { return inner->getTypicalDelayMs(); }

    /** --stall (message thread): the capture thread does not run for `ms`, as
        when the PC is too busy to let it. On Windows it is suspended from
        outside, so it stops where a late thread does: waiting for the next
        packet. Holding it in its callback instead is not the same: it then
        still has a packet, Windows queued 150 ms behind that one without a
        loss, and after 400 ms handed over frames that were not the source's
        with time stamps that say nothing (measured, docs/13 S12). */
    void holdBack (int ms)
    {
       #if defined(_WIN32)
        if (const HANDLE t = thread.load(); t != nullptr && SuspendThread (t) != static_cast<DWORD> (-1))
        {
            Sleep (static_cast<DWORD> (ms)); // nothing else here: the thread may hold a lock
            ResumeThread (t);
        }
       #else
        holdMs.store (ms);
       #endif
    }

private:
    // Capture thread: no allocation, no lock.
    void copy (const float* samples, int numFrames, int channels)
    {
       #if defined(_WIN32)
        if (thread.load (std::memory_order_relaxed) == nullptr)
        {
            HANDLE own = nullptr;
            DuplicateHandle (GetCurrentProcess(), GetCurrentThread(), GetCurrentProcess(), &own, THREAD_SUSPEND_RESUME, FALSE, 0);
            thread.store (own);
        }
       #else
        if (const int ms = holdMs.exchange (0); ms > 0)
            juce::Thread::sleep (ms);
       #endif
        if (channels < 1)
            return;
        std::array<float*, 2> to { left.data(), right.data() };
        for (int from = 0; from < numFrames; from += kFrames)
        {
            const int n = std::min (kFrames, numFrames - from);
            for (int i = 0; i < n; ++i)
            {
                const float* frame = samples + static_cast<size_t> (from + i) * static_cast<size_t> (channels);
                left[static_cast<size_t> (i)] = frame[0];
                right[static_cast<size_t> (i)] = channels > 1 ? frame[1] : frame[0];
            }
            tap.write (to.data(), 2, n);
        }
    }

    static constexpr int kFrames = 512;
    CaptureSoak& soak;
    std::unique_ptr<ProcessLoopbackCapture> inner;
    flub::StreamTap& tap;
    FrameCallback deliver;
    std::array<float, kFrames> left {}, right {};
   #if defined(_WIN32)
    std::atomic<HANDLE> thread { nullptr }; // the capture's (a restart may bring another: the first is kept)
   #else
    std::atomic<int> holdMs { 0 };
   #endif
};

// =============================================================================
// The source process (the soak's side)
// =============================================================================
SoakSourceProcess::SoakSourceProcess (const DeviceSoakOptions& o, juce::File where)
    : options (o), folder (std::move (where)), control (folder.getChildFile ("source-control.txt")), status (folder.getChildFile ("source-status.json"))
{
}

SoakSourceProcess::~SoakSourceProcess()
{
    stop();
}

juce::StringArray SoakSourceProcess::makeArguments (const DeviceSoakOptions& o, const juce::File& controlFile, const juce::File& statusFile)
{
    juce::StringArray args { "--device-soak", "--soak-source", "--device", o.captureSource, "--type", o.type, "--minutes", juce::String (o.minutes, 3),
                             "--control", controlFile.getFullPathName(), "--status", statusFile.getFullPathName() };
    if (o.sampleRate > 0.0)
        args.addArray ({ "--rate", juce::String (o.sampleRate, 0) });
    // On one output both streams need the same period (Windows opens no second one there).
    if (o.captureSource == o.device && o.bufferSize > 0)
        args.addArray ({ "--buffer", juce::String (o.bufferSize) });
    if (o.allowAudible)
        args.add ("--allow-audible");
    return args;
}

bool SoakSourceProcess::launch (juce::String& error)
{
    if (! folder.createDirectory())
    {
        error = "could not create " + folder.getFullPathName();
        return false;
    }
    status.deleteFile();
    writeControl();
    auto command = makeArguments (options, control, status);
    command.insert (0, juce::File::getSpecialLocation (juce::File::currentExecutableFile).getFullPathName());
    // JUCE starts it with CREATE_NO_WINDOW, and the source mode makes none.
    launched = process.start (command, 0);
    if (! launched)
        error = "could not start the source program";
    return launched;
}

void SoakSourceProcess::writeControl()
{
    control.replaceWithText (juce::String (word) + " " + juce::String (++beat));
    lastBeatMs = nowMs();
}

SoakSourceStatus SoakSourceProcess::poll()
{
    const double now = nowMs();
    if (! launched)
        return last;
    if (now - lastBeatMs >= kBeatMs)
        writeControl();
    if (now - lastReadMs < (last.ready ? kChildStatusMs : 100.0))
        return last;
    lastReadMs = now;
    // The program replaces the file as a whole; one that cannot be read right
    // now is read at the next pass.
    if (const auto json = juce::JSON::parse (status.loadFileAsString()); json.isObject())
    {
        const auto number = [&json] (const char* key) { return static_cast<double> (json.getProperty (key, 0.0)); };
        last.processId = static_cast<uint32_t> (static_cast<juce::int64> (json.getProperty ("processId", 0)));
        last.ready = static_cast<bool> (json.getProperty ("ready", false));
        last.playing = static_cast<bool> (json.getProperty ("playing", false));
        last.sampleRate = number ("sampleRate");
        last.bufferSize = static_cast<int> (number ("bufferSize"));
        last.framesPlayed = static_cast<juce::int64> (json.getProperty ("framesPlayed", 0));
        last.underrunsMeasured = static_cast<bool> (json.getProperty ("underrunsMeasured", false));
        last.underruns = static_cast<uint64_t> (static_cast<juce::int64> (json.getProperty ("underruns", 0)));
        last.lostMs = number ("lostMs");
        last.error = json.getProperty ("error", {}).toString();
    }
    if (last.error.isEmpty() && ! process.isRunning())
        last.error = "it ended by itself (exit code " + juce::String (process.getExitCode()) + ")";
    return last;
}

void SoakSourceProcess::play()
{
    word = "play";
    writeControl();
}

void SoakSourceProcess::stop()
{
    if (! launched)
        return;
    launched = false;
    word = "stop";
    writeControl();
    if (! process.waitForProcessToFinish (3000))
        process.kill(); // our own child, by its handle
    control.deleteFile();
    status.deleteFile();
}

// =============================================================================
// The source process (its own side)
// =============================================================================
SoakSourcePlayer::SoakSourcePlayer (DeviceSoakOptions o, Completion done)
    : options (std::move (o)), onFinished (std::move (done))
{
}

SoakSourcePlayer::~SoakSourcePlayer()
{
    stopTimer();
    if (device != nullptr)
        device->close(); // no callback after this; the probe goes later (it holds the stream's client)
}

bool SoakSourcePlayer::start (juce::AudioIODeviceType& type, juce::String& error)
{
    const auto fail = [this, &error] (const juce::String& why)
    {
        error = why;
        writeStatus (why);
        return false;
    };
    // This one output, or none: no device manager, so nothing falls back to
    // another.
    type.scanForDevices();
    if (! type.getDeviceNames (false).contains (options.device))
        return fail ("\"" + options.device + "\" is not an output of \"" + type.getTypeName() + "\"");
    device.reset (type.createDevice (options.device, {}));
    if (device == nullptr)
        return fail ("\"" + options.device + "\" could not be opened");
    double rate = 0.0;
    for (const auto r : device->getAvailableSampleRates())
    {
        if (options.sampleRate > 0.0 && std::abs (r - options.sampleRate) < 1.0)
        {
            rate = r;
            break;
        }
        if (r >= 44100.0 && (rate <= 0.0 || r < rate))
            rate = r;
    }
    juce::BigInteger outputs;
    outputs.setRange (0, 2, true);
    if (const auto problem = device->open ({}, outputs, rate, options.bufferSize > 0 ? options.bufferSize : device->getDefaultBufferSize()); problem.isNotEmpty())
        return fail (problem);
    device->start (this);
    if (! device->isPlaying())
        return fail ("\"" + options.device + "\" did not start");
    writeStatus ({});
    startTimerHz (10);
    return true;
}

void SoakSourcePlayer::audioDeviceAboutToStart (juce::AudioIODevice* d)
{
    // Before the stream's first callback (also when a device re-opens itself
    // at another rate: the programme then begins again, which the soak sees).
    const double rate = d->getCurrentSampleRate();
    generator = makeProgramme (rate);
    probe = flub::platform::createOutputBufferProbe (*d);
    underruns.start (rate);
}

void SoakSourcePlayer::audioDeviceIOCallbackWithContext (const float* const*, int, float* const* outputs, int numOutputs, int numSamples,
                                                         const juce::AudioIODeviceCallbackContext&)
{
    if (probe != nullptr)
        underruns.callbackBegins (steadyNs(), probe->queuedFrames());
    for (int c = 0; c < numOutputs; ++c)
        std::memset (outputs[c], 0, sizeof (float) * static_cast<size_t> (numSamples));
    if (playing.load (std::memory_order_acquire) && numOutputs > 0)
    {
        generator->renderStrip (0, flub::AudioBlock (outputs, std::min (numOutputs, 2), numSamples));
        framesPlayed.fetch_add (numSamples, std::memory_order_relaxed);
    }
    if (probe != nullptr)
        underruns.callbackEnds (steadyNs(), probe->queuedFrames(), numSamples);
}

void SoakSourcePlayer::audioDeviceError (const juce::String& message)
{
    std::fprintf (stderr, "Flubsound: soak source: %s\n", message.toRawUTF8());
    failed.store (true);
}

void SoakSourcePlayer::writeStatus (const juce::String& error)
{
    lastStatusMs = nowMs();
    if (options.statusFile == juce::File())
        return;
    auto* o = new juce::DynamicObject();
    const juce::var json (o);
    const auto counts = underruns.counts();
    o->setProperty ("processId", ownProcessId());
    o->setProperty ("ready", device != nullptr && device->isPlaying());
    o->setProperty ("playing", playing.load());
    o->setProperty ("sampleRate", device != nullptr ? device->getCurrentSampleRate() : 0.0);
    o->setProperty ("bufferSize", device != nullptr ? device->getCurrentBufferSizeSamples() : 0);
    o->setProperty ("framesPlayed", v64 (framesPlayed.load (std::memory_order_relaxed)));
    o->setProperty ("underrunsMeasured", probe != nullptr);
    o->setProperty ("underruns", v64 (counts.underruns));
    o->setProperty ("lostMs", counts.lostMs());
    o->setProperty ("error", error);
    options.statusFile.replaceWithText (juce::JSON::toString (json, true));
}

void SoakSourcePlayer::tick (double now)
{
    if (finished)
        return;
    const auto text = options.controlFile.loadFileAsString();
    if (lastControlMs < 0.0 || (text.isNotEmpty() && text != lastControl))
    {
        lastControl = text;
        lastControlMs = now;
    }
    if (text.startsWith ("stop"))
        return finish (0, {});
    if (text.startsWith ("play"))
        playing.store (true, std::memory_order_release);
    if (now - lastControlMs > kAbandonedMs)
        return finish (4, "the soak stopped answering");
    if (failed.load() || device == nullptr || ! device->isPlaying())
        return finish (4, "its output stopped");
    if (now - lastStatusMs >= kChildStatusMs)
        writeStatus ({});
}

void SoakSourcePlayer::finish (int exitCode, const juce::String& message)
{
    finished = true;
    stopTimer();
    writeStatus (message);
    if (device != nullptr)
        device->stop();
    if (onFinished)
        onFinished (exitCode, message);
}

// =============================================================================
// The soak
// =============================================================================
CaptureSoak::CaptureSoak (EngineController& c, DeviceSoakOptions o, Clock k, Parts p, Completion done)
    : controller (c), options (std::move (o)), clock (k), parts (std::move (p)), onFinished (std::move (done))
{
}

CaptureSoak::~CaptureSoak()
{
    stopTimer();
    cancelPendingUpdate();
    release();
}

void CaptureSoak::release()
{
    if (parts.source != nullptr)
        parts.source->stop();
    if (! hooksAttached)
        return;
    hooksAttached = false;
    auto& host = controller.getHost();
    // As in DeviceSoak::releaseHooks: the device first, so no callback can
    // still read a FIFO or write a tap; then the captures (their threads
    // write `captured`).
    host.closeDevice();
    host.stopAllCaptures();
    host.setCaptureFactory ({});
    host.setStripInputTap (strip, nullptr);
    host.setOutputTap (nullptr);
}

bool CaptureSoak::start (juce::String& error)
{
    auto& host = controller.getHost();
    auto* device = controller.getDeviceManager().getCurrentAudioDevice();
    if (device == nullptr || host.isPinBlocked())
    {
        error = "the output is not open" + (controller.getLastDeviceError().isNotEmpty() ? ": " + controller.getLastDeviceError() : juce::String());
        return false;
    }
    if (parts.source == nullptr)
    {
        error = "no source program";
        return false;
    }
    deviceName = device->getName();
    deviceType = device->getTypeName();
    sampleRate = device->getCurrentSampleRate() > 0.0 ? device->getCurrentSampleRate() : 48000.0;
    blockSize = device->getCurrentBufferSizeSamples();
    totalFrames = static_cast<int64_t> (options.minutes * 60.0 * sampleRate + 0.5);

    // The strip a player lands on, as it starts.
    strip = std::max (0, controller.findStrip ("Music"));
    controller.setLatencyProfile (options.profile);
    if (host.needsReprepare())
        host.reconfigure();
    juce::String ignored;
    if (const auto* preset = controller.getPresetManager().findByName ("Signature"))
        controller.loadPreset (*preset, strip, ignored);
    controller.setMode (flub::param::ModeValue::Music, strip);
    controller.setBoost (0.5f, strip);
    controller.setSelectedStrip (strip);
    controller.takePresetWarnings();
    controller.takeLatencySuggestion();

    for (auto* s : { &captured, &afterFifo, &output })
    {
        *s = std::make_unique<Stream>();
        (*s)->prepare (sampleRate, blockSize);
    }
    reference = makeProgramme (sampleRate);
    comparer.prepare (sampleRate, [this] (float* left, float* right, int numFrames)
                      {
                          std::array<float*, 2> ch { left, right };
                          reference->renderStrip (0, flub::AudioBlock (ch.data(), 2, numFrames));
                      });

    hooksAttached = true;
    host.setOutputTap (&output->tap);
    host.setStripInputTap (strip, &afterFifo->tap);
    host.setCaptureFactory (
        [this]() -> std::unique_ptr<flub::platform::ProcessLoopbackCapture>
        {
            auto inner = parts.captureFactory != nullptr ? parts.captureFactory() : platform_bridge::createProcessLoopbackCapture();
            if (inner == nullptr)
                return nullptr;
            return std::make_unique<TeeCapture> (*this, std::move (inner));
        });

    if (! parts.source->launch (error))
    {
        release();
        return false;
    }
    startedAt = juce::Time::getCurrentTime();
    phase = Phase::WaitingForSource;
    phaseStartMs = lastFramesMs = lastStatusMs = lastProgressMs = runStartMs = nowMs();
    if (clock == Clock::Device)
        startTimerHz (50);
    else
        triggerAsyncUpdate();
    return true;
}

void CaptureSoak::stop (const juce::String& reason)
{
    if (phase != Phase::Finished && phase != Phase::Idle)
        finish (reason);
}

void CaptureSoak::handleAsyncUpdate()
{
    if (phase == Phase::Finished || clock != Clock::Virtual)
        return;
    auto* device = dynamic_cast<SoakVirtualDevice*> (controller.getDeviceManager().getCurrentAudioDevice());
    if (device == nullptr)
        return finish ("aborted: the virtual device closed");
    for (int b = 0; b < kVirtualBlocksPerStep; ++b)
    {
        if (parts.beforeBlock)
            parts.beforeBlock (blockSize);
        if (! device->process())
            return finish ("aborted: the virtual device is not running");
    }
    service();
    if (phase != Phase::Finished)
        triggerAsyncUpdate();
}

void CaptureSoak::drain()
{
    captured->drain ([this] (int64_t missing, const float* left, const float* right, int numFrames)
                     {
                         if (! comparable)
                             return;
                         comparer.skip (missing);
                         comparer.process (left, right, numFrames);
                     });
    const auto nothing = [] (int64_t, const float*, const float*, int) {};
    afterFifo->drain (nothing);
    output->drain (nothing);
}

void CaptureSoak::service()
{
    if (phase == Phase::Finished || phase == Phase::Idle)
        return;
    drain();
    source = parts.source->poll();

    offerEndpoint();
    const double now = nowMs();
    const double waited = 0.001 * (now - phaseStartMs);
    if (source.error.isNotEmpty())
        return finish ("aborted: the source program: " + source.error);
    if (controller.getHost().getPinViolations() > 0)
        return finish ("aborted: a device other than the pinned output started (silenced and closed)");
    // Both ends must keep coming (the captured stream once it runs).
    const int64_t frames = std::min (output->expected, captureId >= 0 ? captured->expected : output->expected);
    if (frames != lastFrames)
    {
        lastFrames = frames;
        lastFramesMs = now;
    }
    if (now - lastFramesMs > kStallSeconds * 1000.0)
        return finish ("aborted: no " + juce::String (captureId >= 0 && captured->expected == frames ? "captured frames" : "device callbacks") + " for "
                       + juce::String (kStallSeconds, 0) + " s");

    switch (phase)
    {
        case Phase::WaitingForSource:
        {
            if (! source.ready || source.processId == 0)
            {
                if (waited > parts.timeoutSeconds)
                    finish ("aborted: the source program did not get ready");
                return;
            }
            comparable = std::abs (source.sampleRate - sampleRate) < 1.0;
            juce::String error;
            captureId = controller.getHost().startProcessCapture (strip, source.processId, error);
            if (captureId < 0)
                return finish ("aborted: the capture did not start: " + error);
            phase = Phase::WaitingForCapture;
            phaseStartMs = now;
            return;
        }
        case Phase::WaitingForCapture:
            // Silence streams through first, so the programme meets a primed FIFO.
            sampleStatus (true);
            if (fifo.streaming && secondsAt (captured->expected) >= std::min (1.0, options.warmupSeconds))
            {
                parts.source->play();
                phase = Phase::WaitingForSound;
                phaseStartMs = now;
            }
            else if (waited > parts.timeoutSeconds)
                finish ("aborted: the capture delivered nothing");
            return;
        case Phase::WaitingForSound:
            if (captured->firstSound >= 0)
                beginRun();
            else if (waited > parts.timeoutSeconds)
                finish ("aborted: the source plays, but only silence was captured");
            return;
        case Phase::Running: break;
        case Phase::Idle:
        case Phase::Finished: return;
    }

    sampleStatus (false);
    const int64_t position = captured->expected - captured->firstSound;
    if (position >= totalFrames)
        return finish ({});
    if (! stalled && options.stallAtSeconds >= 0.0 && secondsAt (position) >= options.stallAtSeconds)
    {
        stalled = true;
        if (tee != nullptr)
            tee->holdBack (juce::roundToInt (options.stallMs));
    }
    if (now - runStartMs > (options.minutes * 60.0 * 1.5 + 120.0) * 1000.0)
        return finish ("aborted: the run took 1.5 x its length");
    if (now - lastProgressMs >= 60000.0)
    {
        lastProgressMs = now;
        std::printf ("capture soak: %.0f / %.0f s, %lld breaks in the capture, %lld detections in the output\n", secondsAt (position), options.minutes * 60.0,
                     static_cast<long long> (comparer.getNumBreaks()), static_cast<long long> (output->total() + output->detector.count (flub::DiscontinuityType::Click)));
        std::fflush (stdout);
    }
}

void CaptureSoak::beginRun()
{
    // Everything from here on belongs to the run: the counts of the way here
    // are taken off.
    phase = Phase::Running;
    sampleStatus (true);
    auto& host = controller.getHost();
    const auto status = controller.getStatus();
    timing0 = status.callbackTiming;
    underruns0 = status.outputUnderruns;
    starts0 = host.getDeviceStartCount();
    errors0 = host.getDeviceErrorCount();
    captureStarts0 = captureStarts;
    fifo0 = fifo;
    gaps0 = gaps;
    source0 = source;
    const auto stats = diagnostics::readProcessStats();
    busy0 = stats.systemBusySeconds;
    total0 = stats.systemTotalSeconds;
    cpu0 = stats.cpuSeconds;
    private0 = stats.privateBytes;
    runStartMs = phaseStartMs = lastProgressMs = nowMs();
}

void CaptureSoak::offerEndpoint()
{
    // As AppRouting::soloEndpointOf(), but on --device's own output too: it
    // is handed zeros, so nothing comes back (and this process's own session
    // is not "another program").
    if (! options.captureEndpoint || captureId < 0 || nowMs() - lastSoloMs < 2000.0)
        return;
    lastSoloMs = nowMs();
    if (parts.soloEndpoint == nullptr)
        parts.soloEndpoint = [this] (uint32_t process) -> std::string
        {
            if (sessions == nullptr)
                sessions = platform_bridge::createAppAudioRouter();
            if (sessions == nullptr || ! sessions->canList())
                return {};
            const auto id = sessions->findOutputEndpointId (options.captureSource.toStdString());
            for (const auto& s : sessions->enumerateSessions())
                if (s.isActive && s.processId != process && static_cast<int> (s.processId) != ownProcessId() && AppRouting::playsToEndpoint (s, id))
                    return {};
            return id;
        };
    const auto id = parts.soloEndpoint (source.processId);
    if (id.empty() && ! endpointGiven.empty())
        endpointError = "another program played on \"" + options.captureSource + "\"";
    endpointGiven = id;
    controller.getHost().setCaptureEndpoint (captureId, id);
}

void CaptureSoak::sampleStatus (bool force)
{
    const double now = nowMs();
    if (! force && clock == Clock::Device && now - lastStatusMs < kStatusIntervalMs)
        return;
    lastStatusMs = now;

    auto& host = controller.getHost();
    captureRunning = false;
    for (const auto& info : host.getCaptures())
        if (info.id == captureId)
        {
            fifo = info.stats;
            lanes = info.lanes;
            if (info.endpointError.isNotEmpty())
                endpointError = info.endpointError;
            gaps = info.gaps;
            captureRunning = info.running;
            if (info.restartError.isNotEmpty() && ! captureErrors.contains (info.restartError))
                captureErrors.add (info.restartError);
        }
    if (phase != Phase::Running)
        return;

    const double at = secondsAt (captured->expected - captured->firstSound);
    if (! settled && at >= std::min (kSettleSeconds, options.minutes * 6.0))
    {
        settled = true;
        host.resetCaptureLevelRanges();
    }
    else if (settled)
    {
        const double ppm = static_cast<double> (fifo.correctionPpm);
        ppmMin = ppmCount == 0 ? ppm : std::min (ppmMin, ppm);
        ppmMax = ppmCount == 0 ? ppm : std::max (ppmMax, ppm);
        ppmSum += ppm;
        ++ppmCount;
    }
}

void CaptureSoak::finish (const juce::String& reason)
{
    const bool ran = phase == Phase::Running;
    stopTimer();
    cancelPendingUpdate();
    // The figures first, then the source: its end is not part of the run.
    drain();
    sampleStatus (true);
    phase = Phase::Finished;
    comparer.finish();
    for (auto* s : { captured.get(), afterFifo.get(), output.get() })
        s->closeSegment();
    buildReport (reason.isEmpty() && ! ran ? juce::String ("aborted: the run did not begin") : reason);
    if (options.report != juce::File())
    {
        options.report.getParentDirectory().createDirectory();
        options.report.replaceWithText (juce::JSON::toString (report, false));
        options.report.withFileExtension ("txt").replaceWithText (summary);
    }
    release();
    if (onFinished)
        onFinished (exitCode, summary);
}

void CaptureSoak::buildReport (const juce::String& reason)
{
    const auto obj = [] { return new juce::DynamicObject(); };
    auto* root = obj();
    report = juce::var (root);
    const bool aborted = reason.isNotEmpty();
    auto& host = controller.getHost();
    const auto status = controller.getStatus();
    const auto timing = status.callbackTiming.since (timing0);
    const double seconds = captured->firstSound >= 0 ? secondsAt (captured->expected - captured->firstSound) : 0.0;
    const bool sharedClock = options.captureSource == deviceName;
    const auto stats = diagnostics::readProcessStats();
    const auto percent = [] (double part, double whole) { return whole > 0.0 && part >= 0.0 ? round3 (100.0 * part / whole) : -1.0; };
    const double systemCpu = busy0 >= 0.0 ? percent (stats.systemBusySeconds - busy0, stats.systemTotalSeconds - total0) : -1.0;
    const double processCpu = cpu0 >= 0.0 ? percent (stats.cpuSeconds - cpu0, 0.001 * (nowMs() - runStartMs)) : -1.0;

    root->setProperty ("flubsoundCaptureSoak", kReportVersion);
    root->setProperty ("clock", clock == Clock::Device ? "device" : "virtual");
    root->setProperty ("started", startedAt.toISO8601 (true));
    root->setProperty ("ended", juce::Time::getCurrentTime().toISO8601 (true));
    root->setProperty ("result", aborted ? "aborted" : "completed");
    root->setProperty ("reason", reason);
    root->setProperty ("minutes", options.minutes);
    root->setProperty ("seconds", round3 (seconds));
    root->setProperty ("programme", "TestSignalGenerator: Music at " + juce::String (SoakSourcePlayer::kGainDb, 0) + " dB");
    if (options.stallAtSeconds >= 0.0)
        root->setProperty ("stall", juce::Array<juce::var> { options.stallAtSeconds, options.stallMs });

    // The two ends
    const uint64_t sourceUnderruns = source.underruns - std::min (source.underruns, source0.underruns);
    auto* from = obj();
    from->setProperty ("output", options.captureSource);
    from->setProperty ("processId", static_cast<juce::int64> (source.processId));
    from->setProperty ("sampleRate", source.sampleRate);
    from->setProperty ("bufferSize", source.bufferSize);
    from->setProperty ("framesPlayed", v64 (source.framesPlayed));
    from->setProperty ("underrunsMeasured", source.underrunsMeasured);
    from->setProperty ("underruns", v64 (sourceUnderruns));
    from->setProperty ("lostMs", round3 (source.lostMs - source0.lostMs));
    root->setProperty ("source", juce::var (from));

    const uint32_t starts = host.getDeviceStartCount() - starts0, errors = host.getDeviceErrorCount() - errors0;
    const uint64_t lateOut = status.outputUnderruns.total - underruns0.total;
    const double lateOutMs = status.outputUnderruns.totalLostMs - underruns0.totalLostMs;
    auto* dev = obj();
    dev->setProperty ("name", deviceName);
    dev->setProperty ("type", deviceType);
    dev->setProperty ("sampleRate", sampleRate);
    dev->setProperty ("bufferSize", blockSize);
    dev->setProperty ("silent", host.isDeviceSilent());
    dev->setProperty ("restarts", static_cast<int> (starts));
    dev->setProperty ("errors", static_cast<int> (errors));
    dev->setProperty ("underrunsMeasured", status.outputUnderruns.measured);
    dev->setProperty ("underruns", v64 (lateOut));
    dev->setProperty ("lostMs", round3 (lateOutMs));
    dev->setProperty ("callbacks", v64 (timing.callbacks));
    dev->setProperty ("late", v64 (timing.late));
    dev->setProperty ("overBudget", v64 (timing.overBudget));
    dev->setProperty ("durationMaxMs", round3 (static_cast<double> (timing.duration.maxNs) * 1.0e-6));
    dev->setProperty ("intervalMaxMs", round3 (static_cast<double> (timing.interval.maxNs) * 1.0e-6));
    dev->setProperty ("systemCpuPercent", systemCpu);
    dev->setProperty ("processCpuPercent", processCpu);
    root->setProperty ("device", juce::var (dev));
    root->setProperty ("sharedClock", sharedClock);

    // What Windows delivered
    const uint32_t captureRestarts = captureStarts - captureStarts0;
    const auto framesToMs = [this] (int64_t frames) { return round3 (1000.0 * secondsAt (frames)); };
    auto* cmp = obj();
    cmp->setProperty ("compared", comparable);
    cmp->setProperty ("volume", static_cast<double> (comparer.getGain())); // Windows' per-app volume of the source
    cmp->setProperty ("matchedFrames", v64 (comparer.getMatched()));
    cmp->setProperty ("largestDifference", static_cast<double> (comparer.getLargestDifference()));
    cmp->setProperty ("breaks", v64 (comparer.getNumBreaks()));
    cmp->setProperty ("lostFrames", v64 (comparer.getLost()));
    cmp->setProperty ("extraFrames", v64 (comparer.getExtra()));
    cmp->setProperty ("alteredFrames", v64 (comparer.getAltered()));
    cmp->setProperty ("silentFrames", v64 (comparer.getSilent())); // of the extra and altered ones: digital silence
    cmp->setProperty ("gaveUp", comparer.getState() == ProgrammeComparer::State::Lost);
    juce::Array<juce::var> breakList;
    juce::String breakText;
    for (const auto& b : comparer.getBreaks())
    {
        const double at = secondsAt (b.frame - comparer.getStartFrame());
        auto* e = obj();
        e->setProperty ("seconds", round3 (at));
        e->setProperty ("lost", v64 (b.lost));
        e->setProperty ("extra", v64 (b.extra));
        e->setProperty ("altered", v64 (b.altered));
        e->setProperty ("silent", v64 (b.silent));
        e->setProperty ("resolved", b.resolved);
        breakList.add (juce::var (e));
        if (breakList.size() <= kMaxListed)
            breakText << "    " << juce::String (at, 3).paddedLeft (' ', 9) << " s  capture: "
                      << (b.resolved ? juce::String (b.lost) + " frames lost, " + juce::String (b.extra) + " extra, " + juce::String (b.altered) + " altered ("
                                       + juce::String (b.silent) + " of these silence)"
                                     : juce::String ("the programme was not found again"))
                      << "\n";
    }
    cmp->setProperty ("list", breakList);
    root->setProperty ("comparison", juce::var (cmp));

    auto* cap = obj();
    cap->setProperty ("gapsMeasured", gaps.measured);
    cap->setProperty ("gaps", v64 (gaps.gaps - gaps0.gaps));
    cap->setProperty ("gapFramesAtLeast", v64 (gaps.lostFrames - gaps0.lostFrames));
    cap->setProperty ("silentGaps", v64 (gaps.silentGaps - gaps0.silentGaps));
    cap->setProperty ("longestGapMs", round3 (gaps.longestMs));
    cap->setProperty ("restarts", static_cast<int> (captureRestarts));
    cap->setProperty ("running", captureRunning);
    cap->setProperty ("errors", captureErrors.joinIntoString ("; "));
    root->setProperty ("capture", juce::var (cap));

    // The FIFO (its counts start again when a capture restarts)
    const auto since = [] (uint64_t now, uint64_t before) { return now - std::min (now, before); };
    const uint64_t underrunsF = since (fifo.underruns, fifo0.underruns), overflowsF = since (fifo.overflows, fifo0.overflows),
                   droppedF = since (fifo.droppedFrames, fifo0.droppedFrames), corruptF = since (fifo.corruptSamples, fifo0.corruptSamples);
    const double lowest = static_cast<double> (fifo.lowestMs), highest = static_cast<double> (fifo.highestMs), target = static_cast<double> (fifo.targetMs);
    // On one clock the packets keep their place between the callbacks, so what
    // is left says nothing about two: there the level falls by up to a packet
    // more each time one slides past a callback (docs/13 S12).
    // Delay-locked (docs/11 E42e) the wait has its own margin.
    const double saving = sharedClock || fifo.locked ? 0.0 : std::max (0.0, lowest - kFifoSpareMs);
    const double ppmMean = ppmCount > 0 ? ppmSum / static_cast<double> (ppmCount) : 0.0;
    auto* f = obj();
    f->setProperty ("underruns", v64 (underrunsF));
    f->setProperty ("overflows", v64 (overflowsF));
    f->setProperty ("droppedFrames", v64 (droppedF));
    f->setProperty ("mutedSamples", v64 (corruptF));
    f->setProperty ("settled", settled); // the range and the correction are from the settled part on
    f->setProperty ("targetMs", round3 (target));
    f->setProperty ("lowestMs", round3 (lowest));
    f->setProperty ("highestMs", round3 (highest));
    f->setProperty ("resamplerDelayMs", round3 (static_cast<double> (fifo.resamplerDelayMs)));
    f->setProperty ("correctionMinPpm", round3 (ppmMin));
    f->setProperty ("correctionMeanPpm", round3 (ppmMean));
    f->setProperty ("correctionMaxPpm", round3 (ppmMax));
    f->setProperty ("couldBeLowerByMs", round3 (saving)); // docs/11 E42b, for this run
    f->setProperty ("locked", fifo.locked);
    f->setProperty ("waitMs", round3 (static_cast<double> (fifo.waitMs)));
    f->setProperty ("marginMs", round3 (static_cast<double> (fifo.marginMs)));
    f->setProperty ("arrivalJitterMs", round3 (static_cast<double> (fifo.arrivalJitterMs)));
    root->setProperty ("fifo", juce::var (f));

    const auto delay = describeSoakDelay (controller);
    root->setProperty ("delay", delay.report);
    auto* l = obj();
    l->setProperty ("asked", options.captureEndpoint);
    l->setProperty ("onEndpoint", lanes.onEndpoint);
    l->setProperty ("processLagMs", round3 (static_cast<double> (lanes.lagMs))); // -1: not measured
    l->setProperty ("provenEqual", static_cast<int> (lanes.offers));
    l->setProperty ("endedDifferent", static_cast<int> (lanes.ended));
    l->setProperty ("error", endpointError);
    root->setProperty ("lanes", juce::var (l));

    // The detector on the three streams
    juce::String eventText;
    const auto streamToVar = [&] (const Stream& s, const char* name)
    {
        auto* d = obj();
        for (int k = 0; k < flub::kNumDiscontinuityTypes; ++k)
            d->setProperty (juce::String (flub::discontinuityName (static_cast<flub::DiscontinuityType> (k))), v64 (s.counts[static_cast<size_t> (k)]));
        d->setProperty ("framesNotSeen", v64 (s.skipped));
        juce::Array<juce::var> list;
        for (const auto& e : s.events)
        {
            const double at = secondsAt (e.frame - std::max<int64_t> (0, s.firstSound));
            auto* v = obj();
            v->setProperty ("seconds", round3 (at));
            v->setProperty ("type", juce::String (flub::discontinuityName (e.type)));
            v->setProperty ("channel", e.channel);
            v->setProperty ("levelDb", round3 (static_cast<double> (e.levelDb)));
            list.add (juce::var (v));
            if (list.size() <= kMaxListed)
                eventText << "    " << juce::String (at, 3).paddedLeft (' ', 9) << " s  " << name << ": " << flub::discontinuityName (e.type) << " ch" << e.channel
                          << "  " << juce::String (e.levelDb, 1) << " dBFS\n";
        }
        d->setProperty ("events", list);
        return juce::var (d);
    };
    auto* dis = obj();
    dis->setProperty ("captured", streamToVar (*captured, "captured"));
    dis->setProperty ("afterFifo", streamToVar (*afterFifo, "after the FIFO"));
    dis->setProperty ("engineOutput", streamToVar (*output, "engine output"));
    root->setProperty ("discontinuities", juce::var (dis));

    auto* mem = obj();
    mem->setProperty ("privateStartMB", round3 (private0 / 1048576.0));
    mem->setProperty ("privateEndMB", round3 (stats.privateBytes / 1048576.0));
    root->setProperty ("memory", juce::var (mem));

    // Verdict
    const bool captureFindings = comparer.getNumBreaks() > 0 || gaps.gaps > gaps0.gaps || captureRestarts > 0 || ! captureErrors.isEmpty() || captured->skipped > 0;
    const bool fifoFindings = underrunsF > 0 || overflowsF > 0 || droppedF > 0 || corruptF > 0;
    const bool soundFindings = afterFifo->total() > 0 || output->total() > 0 || afterFifo->skipped > 0 || output->skipped > 0;
    const bool deviceFindings = starts > 0 || errors > 0 || lateOut > 0 || sourceUnderruns > 0
                                || (clock == Clock::Device && (timing.late > 0 || timing.overBudget > 0)); // the virtual clock is not real time
    const bool findings = captureFindings || fifoFindings || soundFindings || deviceFindings;
    exitCode = aborted ? 4 : (findings ? 1 : 0);
    root->setProperty ("verdict", aborted ? "aborted" : (findings ? "findings" : "clean"));
    root->setProperty ("exitCode", exitCode);

    const auto n = [] (auto count, const char* one, const char* many) { return dropouts::counted (static_cast<uint64_t> (count), one, many); };
    juce::String s;
    s << "Flubsound capture soak (" << (clock == Clock::Device ? "real devices" : "virtual device") << ")\n";
    s << "  source    process " << static_cast<int> (source.processId) << " on \"" << options.captureSource << "\", " << juce::String (source.sampleRate, 0) << " Hz, "
      << source.bufferSize << " samples: "
      << (source.underrunsMeasured ? dropouts::describeOutputUnderruns (sourceUnderruns, source.lostMs - source0.lostMs) : juce::String ("its underruns are not measured"))
      << "\n";
    s << "  output    \"" << deviceName << "\" [" << deviceType << "], " << juce::String (sampleRate, 0) << " Hz, " << blockSize << " samples"
      << (host.isDeviceSilent() ? "; SILENT: it was handed zeros only" : "") << "\n";
    s << "  clocks    "
      << (sharedClock ? "both ends play on the same output, on ONE clock: nothing here shows how two clocks drifting apart are handled"
                      : "two outputs, each on its own clock")
      << "\n";
    s << "  ran       " << juce::String (seconds, 1) << " s of " << juce::String (options.minutes * 60.0, 1) << " s: " << (aborted ? reason : juce::String ("completed"))
      << "\n";
    if (comparable)
        s << "  compared  " << comparer.getMatched() << " captured frames were the programme's (largest difference " << juce::String (comparer.getLargestDifference(), 9)
          << ", volume " << juce::String (comparer.getGain(), 6) << "); " << n (comparer.getNumBreaks(), "break", "breaks") << ": " << comparer.getLost() << " frames lost ("
          << framesToMs (comparer.getLost()) << " ms), " << comparer.getExtra() << " extra, " << comparer.getAltered() << " altered (" << comparer.getSilent() << " of these silence)"
          << (comparer.getState() == ProgrammeComparer::State::Lost ? "; GAVE UP: the rest was not compared" : "") << "\n";
    else
        s << "  compared  no: the source runs at " << juce::String (source.sampleRate, 0) << " Hz and Windows converts it\n";
    s << "  capture   "
      << (gaps.measured ? n (gaps.gaps - gaps0.gaps, "gap", "gaps") + " by the packets' time stamps (at least "
                              + juce::String (framesToMs (static_cast<int64_t> (gaps.lostFrames - gaps0.lostFrames))) + " ms)"
                        : juce::String ("no packet times here"))
      << ", " << n (captureRestarts, "restart", "restarts") << "\n";
    s << "  FIFO      " << n (underrunsF, "underrun", "underruns") << ", " << n (overflowsF, "overflow", "overflows") << ", "
      << n (droppedF, "frame", "frames") << " dropped, " << n (corruptF, "sample", "samples") << " muted; target " << juce::String (target, 2) << " ms\n";
    s << "            level " << juce::String (lowest, 2) << " ms (least left after a block) to " << juce::String (highest, 2)
      << " ms (most before one); drift correction " << juce::String (ppmMin, 1) << " to " << juce::String (ppmMax, 1) << " ppm, mean " << juce::String (ppmMean, 1)
      << " ppm" << (settled ? "" : " (not settled yet)") << "\n";
    if (fifo.locked)
        s << "            a frame waits " << juce::String (fifo.waitMs, 2) << " ms, " << juce::String (fifo.marginMs, 2) << " ms of it for late packets and callbacks (latest packet "
          << juce::String (fifo.arrivalJitterMs, 2) << " ms off)\n";
    if (settled && saving > 0.0 && ! captureFindings && ! fifoFindings)
        s << "            a target " << juce::String (saving, 2) << " ms lower would still have kept " << juce::String (kFifoSpareMs, 0)
          << " ms in this run (docs/11 E42b)\n";
    else if (sharedClock)
        s << "            on two clocks up to one packet less is left: this run cannot show what a smaller target would keep (docs/11 E42b)\n";
    s << delay.summary;
    if (options.captureEndpoint || lanes.lagMs >= 0.0f)
        s << "  way in    " << (lanes.onEndpoint ? "heard from the source's own output" : "heard from the per-app capture")
          << (lanes.lagMs >= 0.0f ? ", which is " + juce::String (lanes.lagMs, 2) + " ms later" : juce::String()) << "; proven equal " << static_cast<int> (lanes.offers)
          << " times, ended as different " << static_cast<int> (lanes.ended) << " times" << (endpointError.isNotEmpty() ? "; " + endpointError : juce::String()) << "\n";
    s << "  detector  captured: " << captured->describe() << "\n            after the FIFO: " << afterFifo->describe() << "\n            engine output: "
      << output->describe() << "\n";
    s << "  device    "
      << (status.outputUnderruns.measured ? dropouts::describeOutputUnderruns (lateOut, lateOutMs) : juce::String ("output underruns not measured on this device type")) << ", "
      << n (starts, "restart", "restarts") << ", " << n (errors, "error", "errors") << "\n";
    if (clock == Clock::Device)
        s << "  callbacks " << static_cast<juce::int64> (timing.callbacks) << ": " << static_cast<juce::int64> (timing.late) << " late, "
          << static_cast<juce::int64> (timing.overBudget) << " over budget, longest " << juce::String (static_cast<double> (timing.duration.maxNs) * 1.0e-6, 2)
          << " ms, longest interval " << juce::String (static_cast<double> (timing.interval.maxNs) * 1.0e-6, 2) << " ms\n";
    s << "  CPU       system " << juce::String (systemCpu, 1) << " %, this process " << juce::String (processCpu, 1) << " % of one core; memory "
      << juce::String (private0 / 1048576.0, 1) << " -> " << juce::String (stats.privateBytes / 1048576.0, 1) << " MB\n";
    s << "  verdict   " << (aborted ? "ABORTED" : (findings ? "FINDINGS" : "CLEAN")) << " (exit " << exitCode << ")\n";
    if (breakText.isNotEmpty() || eventText.isNotEmpty())
        s << "  found (seconds of the programme, each stream's own):\n" << breakText << eventText;
    summary = s;
}
} // namespace flub::app
