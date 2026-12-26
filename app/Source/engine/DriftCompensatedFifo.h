// Flubsound Pro - clock-drift compensating FIFO for captured audio streams.
//
// A per-application loopback capture (ProcessLoopbackCapture) runs on its own
// thread, paced by the *capture* clock, while the engine is paced by the
// *output device* clock. Even at the same nominal rate the two clocks differ
// by tens to hundreds of ppm, so a plain FIFO slowly drains (clicks from
// underruns) or fills (growing latency, then overflow). This class hides that:
//
//   capture thread --push()--> SpscRing (interleaved) --pull()--> audio thread
//                                                    |
//                          band-limited fractional resampler (Kernel), ratio =
//                          nominal (producerRate / consumerRate) * (1 + c)
//                                                    |
//               PI controller: c = Kp * e + Ki * integral(e),
//               e = smoothed fill level - target (in seconds)
//
// * Target fill = 2 device blocks (in producer frames), raised automatically
//   to "largest recent producer burst + 1 device block" because capture APIs
//   deliver in packets (e.g. 10 ms) that can be larger than a device block.
// * The loop is critically damped with a natural frequency of 0.15 rad/s and
//   the correction is clamped to +-0.5 % (kMaxCorrection: +-5000 ppm, at most
//   ~8.7 cents of pitch shift while a large fill error is pulled in). In
//   steady state the correction equals the clock drift: typical drifts
//   (< 500 ppm, i.e. < 0.9 cent, inaudible) are absorbed without any dropout
//   and the correction ripple stays in the tens of ppm.
// * Underrun (not enough data for a block): the block fades from the last
//   output value to silence (no DC step), is counted, and the FIFO re-primes
//   until the fill is back at target; playback then resumes with a 5 ms fade-in.
// * Overflow (fill above a high-water mark, e.g. after the device stalled):
//   the consumer drops the OLDEST frames down to the target and counts it. If
//   the ring is completely full the producer has no choice but to drop the
//   newest frames; both are reported in Stats::droppedFrames.
// * Sanitising (docs/11 E10): push() mutes every NaN / Inf sample and every
//   finite one beyond +24 dBFS (ProcessingChain::kSanitiseLimit) and counts
//   it (Stats::corruptSamples), so one bad sample from one application stays
//   one silent sample of that stream: it never reaches the resampler's
//   history or the other streams mixed into the same block, where the
//   chain's own guard would have to drop or mute the whole mix. A clean
//   same-layout push is still a straight copy (one scan to check it). On
//   Linux, applications are mixed inside PipeWire before Flubsound sees
//   them, so a NaN from one application reaches every capture of that mix;
//   this guard (and the chain's) then limits it to the samples it hit.
//
// Threading: exactly one producer thread and one consumer thread.
//   prepare()             non-RT, neither side running
//   setConsumerFormat()   non-RT, consumer (audio callback) not running; the
//                         producer may keep pushing
//   push()                producer thread, RT-safe (no locks, no allocation)
//   pull() / restart()    consumer thread, RT-safe
//   getStats()            any thread (relaxed atomics)
//
// Resampler (docs/11 E50 Phase A): a polyphase Kaiser-windowed sinc
// (Kernel: kTaps taps, kPhases phases, linear interpolation between adjacent
// phases), the same for every FIFO. Its passband is flat within 0.001 dB to
// 20 kHz at 48 kHz at every fractional phase and its images sit >= 100 dB
// down; the 4-point Catmull-Rom interpolator it replaces lost up to 8.4 dB at
// 20 kHz (phase 0.5) and, with a nominal ratio of 1, either held a random,
// session-dependent top-octave shelf or swept it slowly with the drift. The
// kernel delays the stream by fixedDelayFrames() (reported in
// Stats::resamplerDelayMs and the host's LatencyInfo::captureBufferMs). The
// kernel's history is kept apart from the ring, so the ring's fill target
// (and with it the drift loop's set-point) is unchanged.
//
// DELAY-LOCKED (docs/11 E42e): regulating the level the callback happens to
// find has a flaw when packets and blocks are the same size: whether a packet
// arrives just before or just after a callback moves the level by a whole
// packet, so the loop walks the two past each other for minutes (the delay
// wandered between 20.6 and 32.2 ms, with dropouts in 22 of 56 simulated
// hours). With the packets' arrival times and the callbacks' times
// (steady-clock nanoseconds given to push() and pull()) the FIFO regulates
// the delay itself:
//   * the arrivals run through a second-order loop (kClockHz), which knows
//     when each packet was due and how fast the producer's clock is;
//   * the regulated quantity is the frames produced up to the callback's own
//     time, less those consumed: smooth, whatever the order of events;
//   * its target is one block + one packet + a margin: kMarginMs (and
//     kShortPacketMargin of what a packet is shorter than a block: with more
//     packets an hour more of them are late), more after a callback that left
//     less than kNearMissMs (at most kMaxGrownMs, given back at
//     kGiveBackMsPerHour);
//   * the correction then only carries the two clocks' difference (a few ppm)
//     and any deliberate move of the delay (setExtraDelay), at most
//     kMaxSlew (1000 ppm, 1.7 cents).
// What the output did not take while it played a gap stays in here as a STEP
// of the delay. One is taken back at kMaxSlew, unheard; but a PC that stalls
// again and again adds steps faster than that (67 ms became 682 in two and a
// half minutes of 45 ms stalls every 2 s). So once the steps add up to more
// than kMaxStepMs (or kMaxStepBlocks) all of them are skipped at once
// (skipAhead: the old place fades into the new one over 5 ms), which is what
// the overflow limit did before. A surplus that no gap made (startAligned) is
// never cut.
//
// Running dry has two causes, told apart by the packets that come next
// (allowPauses): they bring all the sound of the time they were missing
// (LATE: an underrun, and the margin grows by 2 ms), or they do not (the
// source's stream ended and another began, or the capture lost packets: a
// PAUSE; a wider margin would not have helped). A long pause shows at once. A
// short one is harder: with every new stream of a player Windows goes on
// making packets, but 8 to 10 ms later than before (measured), which at first
// looks like a late packet. So the packets are watched for kWatchSeconds:
// late ones are followed by some on time, after a new stream none is (the
// rhythm has moved by more than kMovedMs). A near miss is judged like that too.
// Until the arrivals have been followed for kLockSeconds, and whenever no
// times are given (other platforms, tests), the level loop below runs as
// before; the change between the two moves nothing (the difference becomes
// extra delay and is taken back at kMaxSlew).
//
// Large nominal ratios (e.g. 96 kHz capture into a 48 kHz device) work, but
// the kernel's cutoff sits at the producer's Nyquist frequency, so a
// downward ratio is not band-limited to the consumer's; the host therefore requests
// captures at the device rate so the nominal ratio is 1, and when the device
// rate changes it restarts every running capture at the new rate (with a
// fresh prepare()) instead of calling setConsumerFormat() with a new rate
// (AudioEngineHost::restartCapturesAtDeviceRate).
#pragma once

#include "flub/common/AudioBlock.h"
#include "flub/common/Realtime.h"
#include "flub/common/SpscRing.h"
#include "flub/dsp/Bs775Fold.h"

#include <array>
#include <atomic>
#include <cstdint>
#include <vector>

namespace flub::app
{
class DriftCompensatedFifo
{
public:
    struct Stats
    {
        uint64_t underruns = 0;         // blocks rendered as silence for lack of data (allowPauses: one that
                                        // proves to be a pause within half a second moves to `pauses`)
        uint64_t overflows = 0;         // times the oldest data was dropped (fill too high)
        uint64_t droppedFrames = 0;     // producer frames discarded (overflow + ring full)
        uint64_t framesPushed = 0;      // total producer frames received
        uint64_t corruptSamples = 0;    // NaN / Inf / beyond +24 dBFS samples muted by push()
        float fillMs = 0.0f;            // smoothed fill level
        float targetMs = 0.0f;          // current target fill level
        float correctionPpm = 0.0f;     // PI controller output (+ = consuming faster)
        float resamplerDelayMs = 0.0f;  // the resampler's fixed delay (fixedDelayFrames at the producer rate)
        bool streaming = false;         // false while priming / after an underrun
        // docs/13 S12: the real level, unsmoothed, since resetLevelRange()
        // (or prepare()): the least left in the ring after a block was taken
        // out - the margin before an underrun, 0 at one - and the most in it
        // before one was. Both 0 until a block has streamed.
        float lowestMs = 0.0f, highestMs = 0.0f;
        // docs/11 E42e (DELAY-LOCKED)
        bool locked = false;            // the delay is regulated, not the level
        float waitMs = 0.0f;            // how long a frame waits in here on average (the packet it came in is not in it)
        float marginMs = 0.0f;          // locked: what is left for late packets and callbacks
        float arrivalJitterMs = 0.0f;   // the largest recent distance of a packet from when it was due
        float producerPpm = 0.0f;       // the producer's clock against this PC's steady clock
        uint64_t pauses = 0;            // times the producer's stream broke off and went on (allowPauses)
        uint64_t skips = 0;             // times steps of the delay were skipped (kMaxStepMs); in overflows too
    };

    /** docs/11 E50 Phase A: the fractional-delay kernel. Row p of the table
        (0 <= p <= kPhases) holds the kTaps coefficients for the fraction
        p / kPhases: a Kaiser-windowed sinc (cutoff at the producer's
        Nyquist frequency, beta kBeta) centred between window[kTaps/2 - 1]
        (fraction 0) and window[kTaps/2] (fraction 1), each row normalised to
        a DC gain of 1. Fraction 0 is the identity. */
    struct Kernel
    {
        static constexpr int kTaps = 48;
        static constexpr int kPhases = 512;
        static constexpr double kBeta = 11.0;

        /** The (kPhases + 1) x kTaps table, built on first use (thread-safe;
            prepare() builds it, never the audio thread). */
        static const float* table();

        /** The coefficients for `fraction` in [0, 1), linearly interpolated
            between the two nearest rows of `rows` (table()). RT-safe. */
        static void coefficients (const float* rows, float fraction, float* out) noexcept FLUB_NONBLOCKING;

        /** One output from kTaps input frames of one channel (oldest first):
            the sum of window[k] * coefficients[k]. RT-safe. */
        static float apply (const float* window, const float* coefficients) noexcept FLUB_NONBLOCKING
        {
            // Eight independent partial sums: the compiler can keep them in
            // vector registers (a single running sum would force the
            // additions into sequence).
            static_assert (kTaps % 8 == 0);
            std::array<float, 8> acc {};
            for (int k = 0; k < kTaps; k += 8)
                for (int j = 0; j < 8; ++j)
                    acc[static_cast<size_t> (j)] += window[k + j] * coefficients[k + j];
            return ((acc[0] + acc[4]) + (acc[1] + acc[5])) + ((acc[2] + acc[6]) + (acc[3] + acc[7]));
        }
    };

    /** The resampler's delay in producer frames: kTaps / 2 - fraction, i.e.
        this value +-0.5 frame. */
    static constexpr double fixedDelayFrames() noexcept { return Kernel::kTaps / 2 - 0.5; }

    DriftCompensatedFifo() = default;

    /** Non-RT. Allocates everything. numChannels 1..kMaxChannels. */
    void prepare (int numChannels, double producerSampleRate, double consumerSampleRate, int consumerMaxBlockSize,
                  double bufferSeconds = 1.0);

    /** Non-RT, consumer stopped (the producer may keep running). Adapts to a new
        output device rate / block size; buffered data is discarded. */
    void setConsumerFormat (double consumerSampleRate, int consumerMaxBlockSize);

    bool isPrepared() const noexcept { return channels > 0; }
    int getNumChannels() const noexcept { return channels; }
    double getProducerSampleRate() const noexcept { return producerRate; }

    // ---- Producer thread -------------------------------------------------------
    /** Pushes interleaved frames. numSourceChannels may differ from the FIFO's
        channel count: mono is duplicated, surround -> stereo is downmixed
        (ITU-R BS.775), otherwise channels are copied and the rest zeroed.
        Returns the number of frames accepted. */
    int push (const float* interleaved, int numFrames, int numSourceChannels) noexcept { return push (interleaved, numFrames, numSourceChannels, 0); }
    /** ... with the packet's arrival time (steady clock, ns; 0 = not known): see DELAY-LOCKED. */
    int push (const float* interleaved, int numFrames, int numSourceChannels, uint64_t arrivalNs) noexcept FLUB_NONBLOCKING;

    // ---- Consumer thread -------------------------------------------------------
    /** Renders exactly numFrames (<= consumerMaxBlockSize) planar frames into
        dest[0 .. numDestChannels-1]; adds to dest when addToDest is true,
        otherwise overwrites. Extra destination channels are left untouched when
        adding and zeroed otherwise. Returns false if the block was (partly)
        silence because the FIFO is priming or ran dry. */
    bool pull (float* const* dest, int numDestChannels, int numFrames, bool addToDest) noexcept { return pull (dest, numDestChannels, numFrames, addToDest, 0); }
    /** ... with the time the callback began (the clock of push()'s arrival times; 0 = not known). */
    bool pull (float* const* dest, int numDestChannels, int numFrames, bool addToDest, uint64_t nowNs) noexcept FLUB_NONBLOCKING;

    /** Extra delay on top of the target, in producer frames: reached by
        reading slightly slower or faster (at most kMaxSlew). Consumer thread. */
    void setExtraDelay (double frames) noexcept FLUB_NONBLOCKING { extraWanted = std::max (0.0, frames); }
    /** The level itself is about to change by `frames` (a callback more or
        less from the device's side): what is regulated follows at once, and
        returns to the wanted delay at kMaxSlew. Consumer thread. */
    void shiftDelay (double frames) noexcept FLUB_NONBLOCKING { offsetNow += frames; }
    /** The delay asked for is reached (or nothing streams). Consumer thread. */
    bool isSettled() const noexcept FLUB_NONBLOCKING;
    bool isStreaming() const noexcept FLUB_NONBLOCKING { return streamingState; }

    /** Consumer thread: discard buffered data and re-prime. */
    void restart() noexcept;

    // Consumer thread; for CaptureLanes.h, which changes from one FIFO to
    // another that holds the same sound.
    /** Nothing is read; at most the newest `frames` are kept. */
    void hold (int frames) noexcept FLUB_NONBLOCKING;
    /** Streams on from the very sample `leader` is at: the frame with index i
        there has index i - difference here (counted from prepare()). Phase and
        learned rate are the leader's, and what this holds beyond its own
        target is extra delay, taken back at kMaxSlew. False (nothing changed):
        the frames are not here, or the delay cannot be locked yet. */
    bool startAligned (const DriftCompensatedFifo& leader, int64_t difference, uint64_t nowNs) noexcept FLUB_NONBLOCKING;

    Stats getStats() const noexcept;
    /** The producer may stop for a while and go on (an endpoint nothing plays
        to delivers nothing; a player begins a new stream with every track):
        running dry then is a pause, not an underrun, and does not widen the
        margin. After a long one (kPauseMs + 3 packets) the audio starts
        without a fade. Before streaming. */
    void allowPauses (bool allowed) noexcept { pausesAllowed = allowed; }

    static constexpr double kMarginMs = 4.0, kNearMissMs = 1.5, kMaxGrownMs = 10.0, kGiveBackMsPerHour = 1.0;
    static constexpr double kShortPacketMargin = 0.4;
    static constexpr double kMaxStepMs = 24.0, kMaxStepBlocks = 2.4; // more than two whole blocks
    static constexpr double kPauseMs = 40.0;
    static constexpr double kMaxSlew = 0.001; // frames per frame
    static constexpr double kClockHz = 0.02, kLockSeconds = 2.0;

    /** Starts a new window for Stats::lowestMs / highestMs with the next
        block. Any thread. */
    void resetLevelRange() noexcept { levelRangeReset.store (true, std::memory_order_relaxed); }

private:
    static constexpr int kChunkFrames = 1024; // producer conversion chunk
    static constexpr double kMaxCorrection = 0.005;
    // Loop: de/dt = drift - c, c = Kp e + Ki int(e)  ->  omega_n = sqrt(Ki),
    // zeta = Kp / (2 sqrt(Ki)). Critically damped at 0.15 rad/s; the 1.5 s
    // fill smoothing (pole at 0.67 rad/s) suppresses the packet/block beat
    // pattern in the fill measurement.
    static constexpr double kKp = 0.3;        // 1/s
    static constexpr double kKi = 0.0225;     // 1/s^2
    static constexpr double kFillSmoothingSeconds = 1.5;

    /** Converts (and sanitises) into producerScratch; returns the number of samples muted. */
    int convertChunk (const float* src, int numFrames, int srcChannels) noexcept;
    double computeTargetFrames() const noexcept;
    void renderFadeToSilence (float* const* dest, int numDestChannels, int numFrames, bool addToDest) noexcept;
    void startStreaming (double fillFrames) noexcept;
    void noteLevels (double before, double after) noexcept;
    double toMs (double frames) const noexcept { return 1000.0 * frames / producerRate; }

    // ---- DELAY-LOCKED -----------------------------------------------------------
    /** What the producer knows about its packets, handed over as one piece. */
    struct ArrivalClock
    {
        double predictedNs = 0.0; // when the last packet was due
        double arrivalNs = 0.0;   // ... and when it came
        double nsPerFrame = 0.0;
        int64_t frames = 0;       // frames in the ring's history up to that packet
        double seconds = 0.0;     // followed for this long without a break
        double jitterNs = 0.0;
    };
    void noteArrival (uint64_t arrivalNs, int numFrames) noexcept; // producer
    bool readClock (ArrivalClock& clock) const noexcept;           // consumer: false while it is being written
    double lockedTargetFrames() const noexcept;
    double marginFrames() const noexcept; // of it: for late packets and callbacks
    void takeVerdict (double packet) noexcept; // after running dry, once primed again: a pause, or a watch
    void followArrivals() noexcept;            // each packet as it is seen: the rhythm, and the end of a watch
    /** Something was too late (`dry`), or nearly; `wanted` frames of margin
        beyond kMarginMs would have done. Late packets, or a pause? */
    void watchRhythm (bool dry, double wanted) noexcept;
    void endWatch (double rhythm) noexcept;
    void leaveWatch() noexcept; // undecided: what ran dry stays an underrun
    /** The frames produced by `nowNs` and not consumed; false while not locked. */
    bool continuousLevel (uint64_t nowNs, double& frames) noexcept;
    double regulateLocked (double level, int numFrames) noexcept; // -> the correction
    double slewOffset (int numFrames) noexcept;                   // -> its part of the correction
    void addStep (double frames) noexcept;
    /** The next block begins `frames` further on; where it would have gone on
        fades out into it (spliceFrames, in step 5 of pull()). False, nothing
        done: too short a way to fade over. */
    bool skipAhead (size_t frames, int numFrames) noexcept;
    void loadWindow() noexcept; // the resampler's window from the next Kernel::kTaps frames of the ring
    template <typename Sink>
    void interpolate (const float* in, int numFrames, uint64_t step, Sink&& sink) noexcept;

    // Shared
    SpscRing<float> ring;
    int channels = 0;
    double producerRate = 48000.0;

    // Producer side
    std::vector<float> producerScratch;
    flub::LfeFold lfeFold; // the surround downmix's LFE path (docs/11 E01, at virt.lfe's default)
    std::atomic<float> burstEstimate { 0.0f };  // decaying peak of push sizes (frames)
    std::atomic<uint64_t> framesPushed { 0 }, ringFullDrops { 0 }, corruptSamples { 0 };

    // Consumer side (only touched by the consumer or while it is stopped)
    double consumerRate = 48000.0, nominalRatio = 1.0;
    int consumerBlock = 512, fadeLength = 240;
    std::vector<float> staging; // interleaved frames popped for one block
    // The last Kernel::kTaps frames of each channel, written twice (at i and
    // i + kTaps) so that [historyPos, historyPos + kTaps) is always the
    // window, oldest first.
    std::array<std::array<float, 2 * Kernel::kTaps>, kMaxChannels> history {};
    std::array<float, Kernel::kTaps> kernelScratch {}; // the coefficients of the current output frame
    const float* kernelRows = nullptr;                  // Kernel::table(), fetched by prepare()
    int historyPos = 0;
    std::array<float, kMaxChannels> lastOut {};
    uint64_t phase = 0;         // 32.32 fixed-point position inside the window
    double smoothedFill = 0.0, integral = 0.0;
    int fadeInRemaining = 0;
    bool streamingState = false;

    // Telemetry (consumer writes, anyone reads)
    std::atomic<uint64_t> underruns { 0 }, overflows { 0 }, overflowDrops { 0 };
    std::atomic<float> fillMsStat { 0.0f }, targetMsStat { 0.0f }, correctionPpmStat { 0.0f };
    std::atomic<bool> streamingStat { false };
    std::atomic<bool> levelRangeReset { true };
    std::atomic<float> lowestMsStat { 0.0f }, highestMsStat { 0.0f };

    // DELAY-LOCKED. Producer side:
    ArrivalClock arrivals;
    int64_t acceptedFrames = 0;
    double lastArrivalNs = 0.0;
    int farPackets = 0;
    static constexpr double kFarPacketNs = 5.0e6;
    // ... handed over (a sequence lock: one writer, the reader keeps its last copy when it meets a write)
    std::atomic<uint32_t> clockSequence { 0 };
    std::atomic<double> clockPredicted { 0.0 }, clockNsPerFrame { 0.0 }, clockSeconds { 0.0 }, clockJitter { 0.0 }, clockLastArrival { 0.0 };
    std::atomic<int64_t> clockFrames { 0 };
    // Consumer side:
    ArrivalClock seenClock;
    bool lockedState = false, pausesAllowed = false, dryAwaitingVerdict = false, resumeWithoutFade = false;
    int64_t consumedFrames = 0;
    double lockedError = 0.0, lockedIntegral = 0.0, lockedSeconds = 0.0; // smoothed error (s), learned correction, since locked
    double extraWanted = 0.0, offsetNow = 0.0, grownFrames = 0.0;       // frames
    double stepSeconds = 0.0;                                           // how long the level has been a step away
    double steppedFrames = 0.0;                                         // the part of offsetNow that steps made
    static constexpr double kStepSeconds = 0.003, kStepHoldSeconds = 0.1;
    struct Arrival { double ns = 0.0; int64_t frames = 0; };
    std::array<Arrival, 32> recentArrivals {}; // the last packets seen
    size_t numRecent = 0, nextRecent = 0;
    bool watching = false;
    Arrival watchFrom;                              // times below count from here, less what the frames since then last
    double rhythmBefore = 0.0;                      // the earliest packet before (ns) ...
    double rhythmInWatch = 0.0, rhythmSince = 0.0;  // ... in the watch, and since the last event
    double watchBeganNs = 0.0, lastEventNs = 0.0;
    uint64_t watchedDry = 0;                        // times it ran dry in the watch
    double watchedGrowth = 0.0;                     // the margin these asked for
    static constexpr double kWatchSeconds = 0.5, kMovedMs = 2.0;
    double dryArrivalNs = 0.0;  // the last arrival when the ring ran dry
    int64_t dryFrames = 0;      // ... the frames that had come by then
    double afterDryNs = 0.0;    // ... the first arrival after it (0: none yet)
    double dryWanted = 0.0;     // ... and the margin that is due then if packets were late
    double maxStepFrames() const noexcept;
    uint64_t lastStep = kPhaseUnit; // of the block before
    std::vector<float> spliceTail;  // planar, fadeLength per channel
    int spliceFrames = 0;           // of it, in the block being rendered
    static constexpr uint64_t kPhaseUnit = 1ull << 32;
    std::atomic<bool> lockedStat { false };
    std::atomic<float> waitMsStat { 0.0f }, marginMsStat { 0.0f };
    std::atomic<uint64_t> pausesStat { 0 }, skipsStat { 0 }, undecidedStat { 0 }; // (the last: watchedDry)
};
} // namespace flub::app
