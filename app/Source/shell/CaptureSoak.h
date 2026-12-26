// Flubsound Pro - the capture soak (docs/13 S12): an app's sound through
// Flubsound, checked sample for sample.
//
//   FlubsoundPro --device-soak --capture-source "<output>" --device "<output>"
//                [--type "<device type>"] [--buffer <samples>|min] [--rate <Hz>]
//                [--minutes <m>] [--report <file.json>] [--profile ...]
//                [--audible] [--stall <seconds>:<ms>] [--allow-audible]
//                [--full-buffers] [--capture-endpoint]
//
// What is soaked is the way a game or a player takes: another program plays,
// Windows hands Flubsound a copy of that program's sound (process loopback),
// it crosses the drift-compensating FIFO onto the Music strip, the engine
// processes it and plays it on --device. The device soak (DeviceSoak.h) does
// without the first half: its programme is made inside the device callback.
//
// * The source is this executable again, started as a child without a window
//   (--device-soak --soak-source, SoakSourcePlayer below). It plays on
//   --capture-source only: that one device object is opened, so there is no
//   fallback to another output, and the system default output is refused
//   unless --allow-audible is given. It plays silence until it is told to
//   begin, then the known programme (TestSignalGenerator's music at -6 dB),
//   and counts its own output's underruns. The two talk through two small
//   files in the soak's temporary folder; a source that has not heard from
//   its soak for 15 s ends by itself.
// * --device is handed zeros only unless --audible is given (the engine runs
//   and is checked all the same), so nothing plays twice.
// * Checked:
//     Windows    the captured frames against the programme, rendered again
//                here (ProgrammeComparer.h): lost, extra and altered frames;
//                and what the packets' time stamps say (CaptureContinuity.h);
//     the FIFO   underruns, overflows, its level's range (the margin), the
//                drift correction, and the discontinuity detector on what it
//                hands the strip;
//     the engine the detector on its output;
//     the device output underruns, late callbacks, restarts, errors; the
//                source's own underruns (those are not Flubsound's).
//   The comparison is the referee: a click in the engine's output with no
//   break in the capture and none after the FIFO is the processing's.
// * --capture-endpoint (docs/11 E42e): what an app with an output to itself
//   gets - the capture may also read --capture-source itself, the shorter way.
//   Every 2 s it is checked that no other program plays there; the comparison
//   with the programme still judges the per-app capture, the detector what is
//   heard. The report's "lanes" says which way was heard.
// * One clock or two: with the source and --device on the same output both
//   ends follow one clock, so the drift correction has nothing to correct
//   and a fault that needs two clocks cannot show; the report says so.
// * --stall 60:150 keeps the capture thread from running for 150 ms a minute
//   in, to prove that a loss is seen (Windows then drops frames without its
//   flag).
// * No automation runs: every finding then belongs to the path.
// * Report: JSON ("flubsoundCaptureSoak") and a summary, exit codes as in
//   DeviceSoak.h: 0 clean, 1 findings, 2 arguments, 3 an output could not be
//   opened (or was refused), 4 aborted.
#pragma once

#include "DeviceSoak.h"
#include "ProgrammeComparer.h"

#include <atomic>
#include <functional>
#include <memory>

namespace flub::app
{
/** What the source program says about itself. */
struct SoakSourceStatus
{
    uint32_t processId = 0;
    bool ready = false;          // its output runs (silence until play())
    bool playing = false;        // the programme has begun
    double sampleRate = 0.0;
    int bufferSize = 0;
    int64_t framesPlayed = 0;    // of the programme
    bool underrunsMeasured = false;
    uint64_t underruns = 0;      // of its own output
    double lostMs = 0.0;
    juce::String error;          // non-empty: it gave up, and why
};

/** The program a capture soak captures (message thread). */
class SoakSource
{
public:
    virtual ~SoakSource() = default;
    /** Starts it, playing silence. */
    virtual bool launch (juce::String& error) = 0;
    /** Its state; called at every pass of the soak. */
    virtual SoakSourceStatus poll() = 0;
    /** The programme, from its first frame. */
    virtual void play() = 0;
    /** Ends it (waits a moment for it to go). */
    virtual void stop() = 0;
};

/** The real source: this executable with --soak-source, as a child process
    without a window. Its two files live in `folder`. */
class SoakSourceProcess final : public SoakSource
{
public:
    SoakSourceProcess (const DeviceSoakOptions& options, juce::File folder);
    ~SoakSourceProcess() override;

    bool launch (juce::String& error) override;
    SoakSourceStatus poll() override;
    void play() override;
    void stop() override;

    /** The child's arguments (without the executable). */
    static juce::StringArray makeArguments (const DeviceSoakOptions& options, const juce::File& control, const juce::File& status);

private:
    void writeControl();

    DeviceSoakOptions options;
    juce::File folder, control, status;
    juce::ChildProcess process;
    bool launched = false;
    const char* word = "wait";
    int beat = 0;
    double lastBeatMs = 0.0, lastReadMs = 0.0;
    SoakSourceStatus last;
};

/** The child's side: plays the programme on one output, as the control file
    says, and writes its status. */
class SoakSourcePlayer final : private juce::AudioIODeviceCallback, private juce::Timer
{
public:
    using Completion = std::function<void (int exitCode, const juce::String& message)>;

    SoakSourcePlayer (DeviceSoakOptions options, Completion onFinished);
    ~SoakSourcePlayer() override;

    /** Opens options.device of `type` and plays silence. False with `error`
        (also written to the status file) when that output cannot be opened;
        no other one is tried. */
    bool start (juce::AudioIODeviceType& type, juce::String& error);
    /** Nothing is opened: the soak reads `why` in the status file. */
    void refuse (const juce::String& why) { writeStatus (why); }
    /** One pass: reads the control file, writes the status (the timer's, 10 Hz). */
    void tick (double nowMs);
    juce::AudioIODevice* getDevice() const noexcept { return device.get(); }

    /** A source that saw no change of the control file for this long ends. */
    static constexpr double kAbandonedMs = 15000.0;
    static constexpr float kGainDb = -6.0f;

private:
    void timerCallback() override { tick (juce::Time::getMillisecondCounterHiRes()); }
    void audioDeviceIOCallbackWithContext (const float* const*, int, float* const* outputs, int numOutputs, int numSamples,
                                           const juce::AudioIODeviceCallbackContext&) override;
    void audioDeviceAboutToStart (juce::AudioIODevice*) override;
    void audioDeviceStopped() override {}
    void audioDeviceError (const juce::String& message) override;
    void writeStatus (const juce::String& error);
    void finish (int exitCode, const juce::String& message);

    DeviceSoakOptions options;
    Completion onFinished;
    std::unique_ptr<juce::AudioIODevice> device;
    std::unique_ptr<TestSignalGenerator> generator;
    std::unique_ptr<flub::platform::OutputBufferProbe> probe;
    OutputUnderrunMeter underruns;
    std::atomic<bool> playing { false }, failed { false };
    std::atomic<int64_t> framesPlayed { 0 };
    juce::String lastControl;
    double lastControlMs = -1.0, lastStatusMs = -1.0e9;
    bool finished = false;
};

class CaptureSoak final : private juce::Timer, private juce::AsyncUpdater
{
public:
    using Clock = DeviceSoak::Clock;
    using Completion = DeviceSoak::Completion;

    struct Parts
    {
        std::unique_ptr<SoakSource> source;             // the program to capture
        AudioEngineHost::CaptureFactory captureFactory; // empty: the platform's
        /** Clock::Virtual: called before every block of the virtual device,
            for the source's and the capture's own progress. */
        std::function<void (int numFrames)> beforeBlock;
        /** --capture-endpoint: the id of --capture-source while only the
            source plays there, else empty; empty function: the platform's. */
        std::function<std::string (uint32_t sourceProcess)> soloEndpoint;
        double timeoutSeconds = 20.0;                   // for the source, the capture and the first sound, each
    };

    /** The controller comes from DeviceSoak::makeEngineOptions, like the
        device soak's. */
    CaptureSoak (EngineController& controller, DeviceSoakOptions options, Clock clock, Parts parts, Completion onFinished);
    ~CaptureSoak() override;

    /** False with `error` when the output is not open or the source does not start. */
    bool start (juce::String& error);
    void stop (const juce::String& reason);

    bool isStarted() const noexcept { return phase != Phase::Idle; }
    bool isFinished() const noexcept { return phase == Phase::Finished; }
    int getExitCode() const noexcept { return exitCode; }
    const juce::var& getReport() const noexcept { return report; }
    juce::String getSummary() const { return summary; }

    /** The FIFO's level range and correction are read from here on (at most a
        tenth of the run in): it starts at its target and settles. */
    static constexpr double kSettleSeconds = 60.0;

private:
    enum class Phase
    {
        Idle,
        WaitingForSource,  // until it is ready
        WaitingForCapture, // until captured frames (silence) stream through the FIFO
        WaitingForSound,   // told to play: until the programme's first frame
        Running,
        Finished
    };
    struct Stream; // a tap with its detector
    class TeeCapture; // the platform's capture, copied on its way to the FIFO

    void timerCallback() override { service(); }
    void handleAsyncUpdate() override;
    void service();
    void beginRun();
    void drain();
    void sampleStatus (bool force);
    void offerEndpoint();
    void release();
    void finish (const juce::String& reason);
    void buildReport (const juce::String& reason);
    double secondsAt (int64_t frames) const noexcept { return static_cast<double> (frames) / sampleRate; }

    EngineController& controller;
    DeviceSoakOptions options;
    Clock clock;
    Parts parts;
    Completion onFinished;
    Phase phase = Phase::Idle;
    double phaseStartMs = 0.0;

    double sampleRate = 48000.0;
    int blockSize = 0, strip = 0, captureId = -1;
    int64_t totalFrames = 0;
    juce::String deviceName, deviceType;
    SoakSourceStatus source, source0; // now, and when the programme began
    TeeCapture* tee = nullptr;           // the capture's (it belongs to the host)
    uint32_t captureStarts = 0;          // counted by it
    bool stalled = false;

    // What Windows delivered (its tap is written by the capture thread), what
    // the FIFO hands the strip, what the engine plays.
    std::unique_ptr<Stream> captured, afterFifo, output;
    std::unique_ptr<TestSignalGenerator> reference;
    ProgrammeComparer comparer;
    bool comparable = false; // the source runs at the engine's rate
    bool hooksAttached = false;

    // The FIFO and the packets
    DriftCompensatedFifo::Stats fifo, fifo0;
    CaptureLanes::State lanes;                                // docs/11 E42e
    std::unique_ptr<flub::platform::AppAudioRouter> sessions; // --capture-endpoint: read only
    double lastSoloMs = -1.0e9;
    std::string endpointGiven;
    juce::String endpointError;
    flub::platform::CaptureGaps gaps, gaps0;
    bool settled = false, captureRunning = true;
    double ppmMin = 0.0, ppmMax = 0.0, ppmSum = 0.0;
    int64_t ppmCount = 0;
    juce::StringArray captureErrors;

    // The output device
    flub::CallbackTiming::Snapshot timing0;
    OutputUnderruns underruns0;
    uint32_t starts0 = 0, errors0 = 0, captureStarts0 = 0;
    int64_t lastFrames = 0;
    double lastFramesMs = 0.0, lastStatusMs = 0.0, lastProgressMs = 0.0, runStartMs = 0.0;
    double busy0 = -1.0, total0 = -1.0, cpu0 = -1.0, private0 = -1.0;
    juce::Time startedAt;

    int exitCode = 0;
    juce::var report;
    juce::String summary;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (CaptureSoak)
};
} // namespace flub::app
