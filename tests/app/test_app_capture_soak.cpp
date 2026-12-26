// App-level tests: docs/13 S12, the capture soak (shell/CaptureSoak.h,
// shell/ProgrammeComparer.h).
//   * the command line, and the arguments the soak starts its source with;
//   * the comparer: a stream that is the programme, one with frames lost,
//     silence put in, frames altered or repeated, another volume, a tap gap,
//     something else altogether;
//   * the source program's player on a virtual output: silence until "play",
//     then the programme from its first frame; "stop", a soak that went away,
//     an output that is not there;
//   * the whole soak on the virtual clock, with a source and a capture that
//     do what the test says: a clean run is clean, a loss in the capture is
//     found with its exact length, a source that dies ends the run.
// Nothing here opens a real device or starts a program.
#include "AppTestSupport.h"

#include "engine/TestSignalGenerator.h"
#include "shell/CaptureSoak.h"

#include <array>
#include <cmath>
#include <functional>
#include <memory>
#include <vector>

using namespace flub::app;

namespace
{
constexpr double kRate = 48000.0;

struct Stereo
{
    std::vector<float> left, right;

    size_t size() const { return left.size(); }
    void append (const Stereo& from, size_t begin, size_t end)
    {
        left.insert (left.end(), from.left.begin() + static_cast<std::ptrdiff_t> (begin), from.left.begin() + static_cast<std::ptrdiff_t> (end));
        right.insert (right.end(), from.right.begin() + static_cast<std::ptrdiff_t> (begin), from.right.begin() + static_cast<std::ptrdiff_t> (end));
    }
    void silence (size_t frames)
    {
        left.resize (left.size() + frames, 0.0f);
        right.resize (right.size() + frames, 0.0f);
    }
};

/** The soak's programme, from its first frame. */
struct Programme
{
    TestSignalGenerator generator { kRate };

    Programme() { generator.setProgramme (0, TestSignalGenerator::Programme::Music, SoakSourcePlayer::kGainDb); }

    void render (float* left, float* right, int numFrames)
    {
        std::array<float*, 2> ch { left, right };
        generator.renderStrip (0, flub::AudioBlock (ch.data(), 2, numFrames));
    }
};

Stereo programme (double seconds)
{
    Stereo s;
    s.silence (static_cast<size_t> (seconds * kRate));
    Programme p;
    p.render (s.left.data(), s.right.data(), static_cast<int> (s.size()));
    return s;
}

/** A comparer that has been given `captured` in chunks of `chunk`. */
std::unique_ptr<ProgrammeComparer> compare (const Stereo& captured, int chunk = 480)
{
    auto comparer = std::make_unique<ProgrammeComparer>();
    auto reference = std::make_shared<Programme>();
    comparer->prepare (kRate, [reference] (float* l, float* r, int n) { reference->render (l, r, n); });
    for (size_t from = 0; from < captured.size(); from += static_cast<size_t> (chunk))
        comparer->process (captured.left.data() + from, captured.right.data() + from, static_cast<int> (std::min (captured.size() - from, static_cast<size_t> (chunk))));
    comparer->finish();
    return comparer;
}

juce::String text (const juce::var& v, const char* key)
{
    return v.getProperty (key, {}).toString();
}

int number (const juce::var& v, const char* section, const char* key)
{
    return static_cast<int> (v.getProperty (section, {}).getProperty (key, -1));
}
} // namespace

// =============================================================================
// The command line
// =============================================================================
TEST_CASE ("App: S12 capture soak: the command line - silent unless --audible, and its source's arguments read back")
{
    DeviceSoakOptions o;
    juce::String error;
    REQUIRE (parseDeviceSoakCommandLine ({ "--device-soak", "--capture-source", "Out A", "--device", "Out B", "--type", "T", "--minutes", "20", "--stall", "60:150" },
                                         o, error));
    CHECK (o.captureSource == "Out A");
    CHECK (o.device == "Out B");
    CHECK (o.silentDevice);
    CHECK (o.stallAtSeconds == 60.0);
    CHECK (o.stallMs == 150.0);

    DeviceSoakOptions loud;
    REQUIRE (parseDeviceSoakCommandLine ({ "--device-soak", "--capture-source", "Out A", "--device", "Out B", "--audible" }, loud, error));
    CHECK (! loud.silentDevice);

    // The device soak alone: heard as always, unless --silent-device.
    DeviceSoakOptions plain, silent;
    REQUIRE (parseDeviceSoakCommandLine ({ "--device-soak", "--device", "X" }, plain, error));
    CHECK (! plain.silentDevice);
    CHECK (plain.stallAtSeconds < 0.0);
    REQUIRE (parseDeviceSoakCommandLine ({ "--device-soak", "--device", "X", "--silent-device" }, silent, error));
    CHECK (silent.silentDevice);

    // docs/11 E42e: the short delay is on, as in the app.
    CHECK (! o.fullBuffers);
    CHECK (! o.captureEndpoint);
    DeviceSoakOptions before, shorter;
    REQUIRE (parseDeviceSoakCommandLine ({ "--device-soak", "--device", "X", "--full-buffers" }, before, error));
    CHECK (before.fullBuffers);
    REQUIRE (parseDeviceSoakCommandLine ({ "--device-soak", "--capture-source", "Out A", "--device", "Out A", "--capture-endpoint" }, shorter, error));
    CHECK (shorter.captureEndpoint);
    CHECK (shorter.silentDevice);

    for (const auto& bad : { juce::StringArray { "--device-soak", "--device", "X", "--audible" },                       // no capture soak
                             juce::StringArray { "--device-soak", "--device", "X", "--capture-endpoint" },              // no capture soak
                             juce::StringArray { "--device-soak", "--device", "X", "--capture-source", "A", "--audible", "--capture-endpoint" },
                             juce::StringArray { "--device-soak", "--device", "X", "--capture-source", "A", "--full-buffers", "--capture-endpoint" },
                             juce::StringArray { "--device-soak", "--device", "X", "--capture-source" },                 // no output
                             juce::StringArray { "--device-soak", "--capture-source", "A" },                             // no --device
                             juce::StringArray { "--device-soak", "--device", "X", "--capture-source", "A", "--audible", "--silent-device" },
                             juce::StringArray { "--device-soak", "--device", "X", "--capture-source", "A", "--dump", "1" },
                             juce::StringArray { "--device-soak", "--device", "X", "--soak-source" },                    // no files
                             juce::StringArray { "--device-soak", "--device", "X", "--stall", "60" },
                             juce::StringArray { "--device-soak", "--device", "X", "--stall", "60:0" },
                             juce::StringArray { "--device-soak", "--device", "X", "--stall", "60:5000" } })
    {
        DeviceSoakOptions x;
        juce::String e;
        CHECK (! parseDeviceSoakCommandLine (bad, x, e));
        CHECK (e.isNotEmpty());
    }

    // What the soak starts its source with is what the source understands.
    o.type = "Windows Audio (Low Latency Mode)";
    o.sampleRate = 48000.0;
    o.allowAudible = false;
    flubapptest::TempFolder folder;
    const auto args = SoakSourceProcess::makeArguments (o, folder.file ("c.txt"), folder.file ("s.json"));
    DeviceSoakOptions source;
    REQUIRE (parseDeviceSoakCommandLine (args, source, error));
    CHECK (source.soakSource);
    CHECK (source.device == "Out A"); // the source's output, not the soak's
    CHECK (source.type == o.type);
    CHECK (source.sampleRate == 48000.0);
    CHECK (source.controlFile == folder.file ("c.txt"));
    CHECK (source.statusFile == folder.file ("s.json"));
    CHECK (! source.allowAudible); // so the source refuses the default output as well
    CHECK (source.captureSource.isEmpty());
    CHECK (source.bufferSize == 0); // another output: its own default
    // Both on one output: Windows opens no second stream there with another period.
    o.device = o.captureSource;
    o.bufferSize = 128;
    DeviceSoakOptions same;
    REQUIRE (parseDeviceSoakCommandLine (SoakSourceProcess::makeArguments (o, folder.file ("c.txt"), folder.file ("s.json")), same, error));
    CHECK (same.bufferSize == 128);
}

// =============================================================================
// The comparer
// =============================================================================
TEST_CASE ("App: S12 comparer: the programme after a stretch of silence is found and matches bit for bit, whatever the chunks")
{
    Stereo captured;
    captured.silence (7001);
    captured.append (programme (1.5), 0, static_cast<size_t> (1.5 * kRate));
    for (const int chunk : { 64, 441, 4096 })
    {
        const auto c = compare (captured, chunk);
        CHECK (c->getState() == ProgrammeComparer::State::Matching);
        CHECK (c->getNumBreaks() == 0);
        CHECK (c->getLargestDifference() == 0.0f);
        CHECK (c->getGain() == 1.0f);
        // Every frame from the first that is not silent (within a few of 7001).
        CHECK (c->getStartFrame() >= 7001 && c->getStartFrame() < 7010);
        CHECK (c->getMatched() == static_cast<int64_t> (captured.size()) - c->getStartFrame());
    }
}

TEST_CASE ("App: S12 comparer: lost, extra, altered and repeated frames are each counted, exactly")
{
    const auto p = programme (2.0);
    struct Row
    {
        const char* name;
        std::function<void (Stereo&)> middle; // what arrives after the first second
        int64_t lost, extra, altered, silent;
        size_t goesOnAt; // the programme frame after it
    };
    const size_t s = 48000;
    const Row rows[] = {
        { "5760 frames lost", [] (Stereo&) {}, 5760, 0, 0, 0, s + 5760 },
        { "one frame lost", [] (Stereo&) {}, 1, 0, 0, 0, s + 1 },
        { "480 frames of silence put in", [] (Stereo& c) { c.silence (480); }, 0, 480, 0, 480, s },
        { "480 frames replaced by silence", [] (Stereo& c) { c.silence (480); }, 0, 0, 480, 480, s + 480 },
        { "960 of silence in the place of 1440", [] (Stereo& c) { c.silence (960); }, 480, 0, 960, 960, s + 1440 },
        { "one altered sample", [&] (Stereo& c) { c.append (p, s, s + 1); c.left.back() += 0.01f; }, 0, 0, 1, 0, s + 1 },
        { "a NaN", [&] (Stereo& c) { c.append (p, s, s + 1); c.right.back() = std::nanf (""); }, 0, 0, 1, 0, s + 1 },
        { "a packet of 480 twice", [] (Stereo&) {}, 0, 480, 0, 0, s - 480 },
    };
    for (const auto& row : rows)
    {
        Stereo captured;
        captured.append (p, 0, s);
        row.middle (captured);
        captured.append (p, row.goesOnAt, p.size());
        const auto c = compare (captured);
        std::cout << "    " << row.name << ": " << c->getNumBreaks() << " break(s), lost " << c->getLost() << ", extra " << c->getExtra() << ", altered "
                  << c->getAltered() << ", silent " << c->getSilent() << "\n";
        CHECK (c->getNumBreaks() == 1);
        CHECK (c->getLost() == row.lost);
        CHECK (c->getExtra() == row.extra);
        CHECK (c->getAltered() == row.altered);
        CHECK (c->getSilent() == row.silent);
        CHECK (c->getState() == ProgrammeComparer::State::Matching);
        REQUIRE (c->getBreaks().size() == 1);
        CHECK (c->getBreaks()[0].resolved);
        CHECK (c->getBreaks()[0].programmeFrame == static_cast<int64_t> (s));
        // Nothing else is unaccounted for.
        CHECK (c->getMatched() == static_cast<int64_t> (captured.size()) - c->getStartFrame() - row.extra - row.altered);
    }
}

TEST_CASE ("App: S12 comparer: another volume is measured, frames nobody saw are not counted, and something else is given up on")
{
    const auto p = programme (2.0);
    {
        auto quieter = p;
        for (auto* ch : { &quieter.left, &quieter.right })
            for (auto& v : *ch)
                v *= 0.37f;
        const auto c = compare (quieter);
        CHECK (c->getNumBreaks() == 0);
        CHECK_NEAR (c->getGain(), 0.37f, 1.0e-6f);
        CHECK (c->getLargestDifference() < 1.0e-6f);
    }
    {
        ProgrammeComparer c;
        Programme reference;
        c.prepare (kRate, [&] (float* l, float* r, int n) { reference.render (l, r, n); });
        c.process (p.left.data(), p.right.data(), 20000);
        c.skip (3000); // a tap gap
        c.process (p.left.data() + 23000, p.right.data() + 23000, 20000);
        c.finish();
        CHECK (c.getNumBreaks() == 0);
        CHECK (c.getMatched() == 40000 - c.getStartFrame());
    }
    {
        // Not the programme: it says so, and does not search forever.
        Stereo other;
        other.silence (static_cast<size_t> (6.0 * kRate));
        for (size_t i = 0; i < other.size(); ++i)
            other.left[i] = other.right[i] = 0.25f * std::sin (0.02f * static_cast<float> (i % 31416));
        const auto c = compare (other);
        CHECK (c->getState() == ProgrammeComparer::State::Lost);
        CHECK (c->getNumBreaks() >= 1);
        REQUIRE (! c->getBreaks().empty());
        CHECK (! c->getBreaks().back().resolved);
    }
}

// =============================================================================
// The source program's player
// =============================================================================
namespace
{
DeviceSoakOptions sourceOptions (const flubapptest::TempFolder& folder)
{
    DeviceSoakOptions o;
    o.soakSource = true;
    o.device = SoakVirtualDeviceType::kOutputName;
    o.type = SoakVirtualDeviceType::kTypeName;
    o.sampleRate = kRate;
    o.controlFile = folder.file ("control.txt");
    o.statusFile = folder.file ("status.json");
    return o;
}
} // namespace

TEST_CASE ("App: S12 soak source: silence until it is told to play, then the programme from its first frame; stop ends it")
{
    flubapptest::TempFolder folder;
    const auto o = sourceOptions (folder);
    int exitCode = -1;
    SoakSourcePlayer player (o, [&] (int code, const juce::String&) { exitCode = code; });
    SoakVirtualDeviceType type;
    juce::String error;
    o.controlFile.replaceWithText ("wait 1");
    REQUIRE (player.start (type, error));
    auto* device = dynamic_cast<SoakVirtualDevice*> (player.getDevice());
    REQUIRE (device != nullptr);

    const auto play = [&] (int blocks)
    {
        Stereo s;
        for (int b = 0; b < blocks; ++b)
        {
            device->process();
            const auto n = static_cast<std::ptrdiff_t> (device->getCurrentBufferSizeSamples());
            s.left.insert (s.left.end(), device->getOutput (0), device->getOutput (0) + n);
            s.right.insert (s.right.end(), device->getOutput (1), device->getOutput (1) + n);
        }
        return s;
    };
    const auto status = [&] { return juce::JSON::parse (o.statusFile.loadFileAsString()); };

    double now = 1000.0;
    player.tick (now);
    CHECK (static_cast<bool> (status().getProperty ("ready", false)));
    CHECK (static_cast<int> (status().getProperty ("processId", 0)) > 0);
    CHECK (! static_cast<bool> (status().getProperty ("playing", true)));
    const auto before = play (20);
    CHECK (std::all_of (before.left.begin(), before.left.end(), [] (float v) { return v == 0.0f; }));

    o.controlFile.replaceWithText ("play 2");
    player.tick (now += 100.0);
    const auto heard = play (100);
    const auto expected = programme (1.0);
    CHECK (heard.left == expected.left);
    CHECK (heard.right == expected.right);

    o.controlFile.replaceWithText ("stop 3");
    player.tick (now += 100.0);
    CHECK (exitCode == 0);
    CHECK (! device->isPlaying());
    CHECK (text (status(), "error").isEmpty());
    CHECK (static_cast<int> (status().getProperty ("framesPlayed", 0)) == 48000);
}

TEST_CASE ("App: S12 soak source: a soak that went away ends it, and an output that is not there is not replaced by another")
{
    flubapptest::TempFolder folder;
    {
        const auto o = sourceOptions (folder);
        int exitCode = -1;
        SoakSourcePlayer player (o, [&] (int code, const juce::String&) { exitCode = code; });
        SoakVirtualDeviceType type;
        juce::String error;
        o.controlFile.replaceWithText ("play 1");
        REQUIRE (player.start (type, error));
        player.tick (0.0);
        o.controlFile.replaceWithText ("play 2");
        player.tick (14000.0);                                 // a sign of life
        player.tick (14000.0 + SoakSourcePlayer::kAbandonedMs); // the last moment
        CHECK (exitCode == -1);
        player.tick (14001.0 + SoakSourcePlayer::kAbandonedMs);
        CHECK (exitCode == 4);
        CHECK (text (juce::JSON::parse (o.statusFile.loadFileAsString()), "error").contains ("stopped answering"));
        CHECK (! player.getDevice()->isPlaying());
    }
    {
        auto o = sourceOptions (folder);
        o.device = "Missing Output";
        SoakSourcePlayer player (o, {});
        SoakVirtualDeviceType type;
        juce::String error;
        CHECK (! player.start (type, error));
        CHECK (error.contains ("Missing Output"));
        CHECK (player.getDevice() == nullptr); // nothing else was opened
        CHECK (text (juce::JSON::parse (o.statusFile.loadFileAsString()), "error").contains ("Missing Output"));
    }
}

// =============================================================================
// The soak on the virtual clock
// =============================================================================
namespace
{
/** A program and Windows' capture of it, in step with the virtual device:
    packets of 480 frames, silence until play(), then the programme. */
struct FakePath
{
    struct Source final : SoakSource
    {
        explicit Source (FakePath& p) : path (p) {}
        bool launch (juce::String&) override { return true; }
        SoakSourceStatus poll() override
        {
            SoakSourceStatus s;
            s.processId = 4242;
            s.ready = true;
            s.playing = path.playing;
            s.sampleRate = path.sourceRate;
            s.bufferSize = 480;
            s.framesPlayed = path.played;
            s.error = path.sourceError;
            return s;
        }
        void play() override { path.playing = true; }
        void stop() override { path.stopped = true; }
        FakePath& path;
    };
    struct Capture final : flub::platform::ProcessLoopbackCapture
    {
        explicit Capture (FakePath& p) : path (p) { path.capture = this; }
        ~Capture() override { path.capture = nullptr; }
        bool isSupported() const override { return true; }
        bool start (uint32_t processId, bool, double, int numChannels, FrameCallback callback, std::string&) override
        {
            path.capturedProcess = processId;
            path.channels = numChannels;
            deliver = std::move (callback);
            return true;
        }
        void stop() override { deliver = nullptr; }
        bool isRunning() const override { return deliver != nullptr; }
        flub::platform::CaptureGaps getGaps() const override { return path.gaps; }
        FrameCallback deliver;
        FakePath& path;
    };

    /** Called for every packet with its first programme frame: false = Windows loses it. */
    std::function<bool (int64_t)> keep = [] (int64_t) { return true; };

    void advance (int numFrames)
    {
        for (due += numFrames; due >= 480; due -= 480)
        {
            std::array<float, 480> left {}, right {};
            const int64_t at = played;
            if (playing)
            {
                programme.render (left.data(), right.data(), 480);
                played += 480;
            }
            if (capture == nullptr || capture->deliver == nullptr || ! keep (at))
                continue;
            std::vector<float> interleaved (static_cast<size_t> (480 * channels), 0.0f);
            for (size_t i = 0; i < 480; ++i)
            {
                interleaved[i * static_cast<size_t> (channels)] = left[i];
                interleaved[i * static_cast<size_t> (channels) + 1] = right[i];
            }
            capture->deliver (interleaved.data(), 480, channels);
        }
    }

    Programme programme;
    Capture* capture = nullptr;
    uint32_t capturedProcess = 0;
    int channels = 2, due = 0;
    int64_t played = 0;
    double sourceRate = kRate;
    bool playing = false, stopped = false;
    juce::String sourceError;
    flub::platform::CaptureGaps gaps;
};

struct VirtualCaptureSoak
{
    flubapptest::TempFolder folder;
    FakePath path;
    std::unique_ptr<EngineController> controller;
    std::unique_ptr<CaptureSoak> soak;
    int exitCode = -1;
    bool everySampleZero = true; // what the device was handed
    int blocks = 0;

    juce::var run (double minutes, bool silent = true)
    {
        DeviceSoakOptions o;
        o.device = SoakVirtualDeviceType::kOutputName;
        o.captureSource = "Another Output";
        o.minutes = minutes;
        o.bufferSize = 480;
        o.sampleRate = kRate;
        o.warmupSeconds = 0.2;
        o.silentDevice = silent;
        o.report = folder.file ("report.json");
        controller = std::make_unique<EngineController> (DeviceSoak::makeEngineOptions (o, CaptureSoak::Clock::Virtual, folder.file ("settings.xml")));
        CaptureSoak::Parts parts;
        parts.source = std::make_unique<FakePath::Source> (path);
        parts.captureFactory = [this] { return std::make_unique<FakePath::Capture> (path); };
        parts.beforeBlock = [this] (int n)
        {
            if (auto* device = dynamic_cast<SoakVirtualDevice*> (controller->getDeviceManager().getCurrentAudioDevice()); device != nullptr && blocks++ > 0)
                for (int c = 0; c < 2; ++c)
                    for (int i = 0; i < n; ++i)
                        everySampleZero = everySampleZero && device->getOutput (c)[i] == 0.0f;
            path.advance (n);
        };
        soak = std::make_unique<CaptureSoak> (*controller, o, CaptureSoak::Clock::Virtual, std::move (parts), [this] (int code, const juce::String&) { exitCode = code; });
        juce::String error;
        if (! soak->start (error))
        {
            std::cerr << "    soak did not start: " << error << "\n";
            return {};
        }
        flubapptest::pumpMessagesUntil ([this] { return soak->isFinished(); }, 20000);
        return soak->getReport();
    }

    ~VirtualCaptureSoak()
    {
        soak.reset();
        if (controller != nullptr)
            controller->shutdown();
    }
};
} // namespace

TEST_CASE ("App: S12 capture soak: a clean path reads clean, the device is handed zeros while the engine's output is checked")
{
    VirtualCaptureSoak s;
    const auto r = s.run (0.05);
    std::cout << s.soak->getSummary().toStdString();
    CHECK (s.exitCode == 0);
    CHECK (text (r, "verdict") == "clean");
    CHECK (s.path.capturedProcess == 4242u);
    CHECK (s.path.stopped);
    CHECK (s.everySampleZero);
    CHECK (s.blocks > 300);
    CHECK (static_cast<bool> (r.getProperty ("device", {}).getProperty ("silent", false)));
    CHECK (! static_cast<bool> (r.getProperty ("sharedClock", true)));
    CHECK (static_cast<double> (r.getProperty ("seconds", 0.0)) >= 3.0);
    CHECK (number (r, "comparison", "breaks") == 0);
    CHECK (number (r, "comparison", "matchedFrames") >= 144000 - 10);
    CHECK (static_cast<double> (r.getProperty ("comparison", {}).getProperty ("largestDifference", 1.0)) == 0.0);
    CHECK (number (r, "fifo", "underruns") == 0);
    CHECK (number (r, "fifo", "overflows") == 0);
    CHECK (number (r, "capture", "restarts") == 0);
    const auto fifo = r.getProperty ("fifo", {});
    CHECK (static_cast<bool> (fifo.getProperty ("settled", false)));
    const double lowest = static_cast<double> (fifo.getProperty ("lowestMs", -1.0)), highest = static_cast<double> (fifo.getProperty ("highestMs", -1.0));
    CHECK (lowest > 0.0);
    CHECK (highest > lowest);
    CHECK (fifo.hasProperty ("waitMs"));
    const auto delay = r.getProperty ("delay", {}); // docs/11 E42e: a type of its own, never held back
    CHECK (static_cast<bool> (delay.getProperty ("shortDelay", false)));
    CHECK (static_cast<double> (delay.getProperty ("readoutMs", 0.0)) > 10.0);
    CHECK (! static_cast<bool> (delay.getProperty ("output", {}).getProperty ("paced", true)));
    CHECK (! static_cast<bool> (r.getProperty ("lanes", {}).getProperty ("onEndpoint", true)));
    // The engine really played: its output was heard by the detector.
    CHECK (number (r.getProperty ("discontinuities", {}), "engineOutput", "click") == 0);
    CHECK (s.folder.file ("report.txt").existsAsFile());
    // Afterwards the host captures nothing and its device is closed.
    CHECK (s.controller->getHost().getCaptures().empty());
    CHECK (s.controller->getDeviceManager().getCurrentAudioDevice() == nullptr);
}

TEST_CASE ("App: S12 capture soak: 5760 frames Windows lost are found, with their exact length, and what the FIFO made of it")
{
    VirtualCaptureSoak s;
    s.path.gaps.measured = true;
    s.path.keep = [&] (int64_t frame)
    {
        const bool lost = frame >= 96000 && frame < 96000 + 5760;
        if (frame == 96000)
        {
            s.path.gaps.gaps = 1; // what its time stamps say
            s.path.gaps.lostFrames = 5760;
        }
        return ! lost;
    };
    const auto r = s.run (0.05);
    std::cout << s.soak->getSummary().toStdString();
    CHECK (s.exitCode == 1);
    CHECK (text (r, "verdict") == "findings");
    CHECK (number (r, "comparison", "breaks") == 1);
    CHECK (number (r, "comparison", "lostFrames") == 5760);
    CHECK (number (r, "comparison", "extraFrames") == 0);
    CHECK (number (r, "comparison", "alteredFrames") == 0);
    CHECK (number (r, "capture", "gaps") == 1);
    CHECK (number (r, "capture", "gapFramesAtLeast") == 5760);
    CHECK (number (r, "fifo", "underruns") == 1); // 120 ms without a packet: longer than its 20 ms
    CHECK (static_cast<double> (r.getProperty ("fifo", {}).getProperty ("lowestMs", -1.0)) == 0.0);
    const auto* breaks = r.getProperty ("comparison", {}).getProperty ("list", {}).getArray();
    REQUIRE (breaks != nullptr && breaks->size() == 1);
    CHECK_NEAR (static_cast<double> ((*breaks)[0].getProperty ("seconds", 0.0)), 2.0, 0.001);
}

TEST_CASE ("App: S12 capture soak: a source that ends ends the run (aborted), and a source at another rate is not compared")
{
    {
        VirtualCaptureSoak s;
        s.path.keep = [&] (int64_t frame)
        {
            if (frame >= 24000)
                s.path.sourceError = "it ended by itself (exit code 1)";
            return true;
        };
        const auto r = s.run (0.05);
        CHECK (s.exitCode == 4);
        CHECK (text (r, "result") == "aborted");
        CHECK (text (r, "reason").contains ("it ended by itself"));
        CHECK (s.controller->getHost().getCaptures().empty());
    }
    {
        VirtualCaptureSoak s;
        s.path.sourceRate = 44100.0; // Windows would convert it
        const auto r = s.run (0.02);
        CHECK (s.exitCode == 0);
        CHECK (! static_cast<bool> (r.getProperty ("comparison", {}).getProperty ("compared", true)));
        CHECK (s.soak->getSummary().contains ("Windows converts it"));
    }
}

TEST_CASE ("App: S12 capture soak: --audible hands the captured sound to the device")
{
    VirtualCaptureSoak s;
    const auto r = s.run (0.02, false);
    CHECK (s.exitCode == 0);
    CHECK (! s.everySampleZero);
    CHECK (! static_cast<bool> (r.getProperty ("device", {}).getProperty ("silent", true)));
}
