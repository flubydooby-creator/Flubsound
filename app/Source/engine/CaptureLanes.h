// Flubsound Pro - one captured app over two ways out of Windows (docs/11 E42e).
//
// Windows' per-process loopback hands an app's sound over 32 to 47 ms after
// the app's own output device would have played it (measured; a new value with
// every start). The loopback of the output device itself is there within half
// a millisecond - but it carries everything that plays to that device. When
// the app is the only one there (Flubsound moved it to a silent output of its
// own) both are the same sound, sample for sample.
//
// So a capture has two lanes, each a DriftCompensatedFifo:
//   process    the per-process loopback: always right, always running;
//   endpoint   the device's loopback: used only while it is proven to be the
//              same sound.
// service() (a slow thread of the host's) keeps the last half second of both
// raw streams, finds the lag at which they are equal and compares every new
// piece at that lag. Two pieces in a row equal (kEqualDb, on every channel)
// make an offer; from then on a difference above kDifferentDb ends it.
//
// The audio thread changes lanes without a seam: on an offer the endpoint lane
// starts at the very sample the process lane is at (same phase of the
// resampler), a kFadeMs crossfade between two equal signals hides nothing, and
// the time won is then taken back at the FIFO's 1 ms a second. When an offer
// ends (another app plays to that device) the crossfade goes back to the
// process lane, which kept running: the sound repeats the lag's 40 ms once,
// and the other app was in it for kGraceMs + about 0.1 s at most.
//
// A pause (the app stops its stream) may change the lag. The endpoint lane
// then stays in use for up to kGraceMs of difference while the lag is looked
// for again; found, nothing changes.
//
// Threads. prepare(): nothing runs. pushProcess() / pushEndpoint(): each
// capture's own thread. pull() and the delay functions: the audio thread,
// wait-free. service(): one thread. enableEndpoint(), getState(): any thread.
#pragma once

#include "DriftCompensatedFifo.h"
#include "flub/dsp/Fft.h"

#include <atomic>
#include <cstdint>
#include <vector>

namespace flub::app
{
class CaptureLanes
{
public:
    static constexpr double kFadeMs = 20.0;
    static constexpr double kEqualDb = -40.0, kDifferentDb = -30.0;
    static constexpr double kGraceMs = 400.0;
    /** The lags looked at: the process lane this much later than the endpoint's. */
    static constexpr double kLeadMs = 20.0, kMostLagMs = 140.0;
    /** service() is called about this often. */
    static constexpr int kServiceMs = 40;
    /** After an offer ended because the sounds differed: not before this
        (doubled each time, at most kMaxRestSeconds). */
    static constexpr double kRestSeconds = 5.0, kMaxRestSeconds = 300.0;

    /** withEndpoint: a second lane may be used (its buffers are allocated). */
    void prepare (int channels, double producerRate, double consumerRate, int consumerBlock, bool withEndpoint);
    /** Another device format (no pull() runs; the captures may). Both lanes
        start over; a running offer is taken up again. Not while service() runs. */
    void setConsumerFormat (double consumerRate, int consumerBlock);
    /** As DriftCompensatedFifo's, for both lanes. Any thread. */
    void resetLevelRange() noexcept;
    double getProducerSampleRate() const noexcept { return process.getProducerSampleRate(); }

    DriftCompensatedFifo& getProcessLane() noexcept { return process; }
    const DriftCompensatedFifo& getProcessLane() const noexcept { return process; }
    int getNumChannels() const noexcept { return process.getNumChannels(); }
    bool canUseEndpoint() const noexcept { return dual; }

    // ---- Capture threads ---------------------------------------------------------
    void pushProcess (const float* interleaved, int frames, int channels, uint64_t arrivalNs) noexcept FLUB_NONBLOCKING;
    void pushEndpoint (const float* interleaved, int frames, int channels, uint64_t arrivalNs) noexcept FLUB_NONBLOCKING;

    // ---- Audio thread --------------------------------------------------------------
    /** As DriftCompensatedFifo::pull. */
    bool pull (float* const* dest, int destChannels, int frames, bool addToDest, uint64_t nowNs) noexcept FLUB_NONBLOCKING;
    void setExtraDelay (double frames) noexcept FLUB_NONBLOCKING;
    void shiftDelay (double frames) noexcept FLUB_NONBLOCKING;
    bool isSettled() const noexcept FLUB_NONBLOCKING { return onEndpoint ? endpoint.isSettled() : process.isSettled(); }
    bool isStreaming() const noexcept FLUB_NONBLOCKING { return onEndpoint ? endpoint.isStreaming() : process.isStreaming(); }

    // ---- Any thread -----------------------------------------------------------------
    /** The endpoint capture runs (true) or is about to stop (false: the audio
        thread leaves the lane with its next block). */
    void enableEndpoint (bool on) noexcept;

    struct State
    {
        bool enabled = false;     // an endpoint capture feeds the second lane
        bool offered = false;     // proven equal
        bool onEndpoint = false;  // what is heard comes from it
        float lagMs = -1.0f;      // the process lane is this much later; -1: not measured
        uint32_t offers = 0, ended = 0; // times proven equal; times that ended because they differed
        DriftCompensatedFifo::Stats stats; // of the lane that is heard
    };
    State getState() const noexcept;

    // ---- The checking thread -----------------------------------------------------
    /** Looks for the lag, or compares what is new. */
    void service (uint64_t nowNs);

private:
    /** The last frames of a raw stream, overwritten in place: one writer, and
        a reader that notices when what it read was overwritten meanwhile. */
    class History
    {
    public:
        void prepare (int numChannels, int minFrames);
        void write (const float* interleaved, int frames, int sourceChannels, uint64_t arrivalNs) noexcept;
        int64_t end() const noexcept { return written.load (std::memory_order_acquire); }
        uint64_t lastArrivalNs() const noexcept { return arrival.load (std::memory_order_acquire); }
        /** Frames [first, first + n) of every channel, planar into dest[c * n]. False: not (or no longer) held. */
        bool read (int64_t first, int n, float* dest) const noexcept;
        int64_t capacity() const noexcept { return mask + 1; }

    private:
        std::vector<std::atomic<float>> data;
        int channels = 0;
        int64_t mask = 0;
        std::atomic<int64_t> written { 0 };
        std::atomic<uint64_t> arrival { 0 };
    };

    enum class Verdict { Equal, Different, Nothing };
    /** The process frames [first, first + n) against the endpoint's at `difference`. */
    Verdict compare (int64_t first, int n, int64_t difference, double& residualDb);
    bool findDifference (uint64_t nowNs, int64_t& difference);
    void offer (int64_t difference) noexcept;
    void withdraw() noexcept;
    bool readOffer (int64_t& difference) const noexcept;
    void measureLag (int64_t difference) noexcept;
    double seconds (double frames) const noexcept { return frames / rate; }

    DriftCompensatedFifo process, endpoint;
    bool dual = false;
    double rate = 48000.0, consumerRate = 48000.0;
    History processPast, endpointPast;

    // Handed to the audio thread: process index - endpoint index of the same
    // frame. generation 0 or even: no offer.
    std::atomic<uint32_t> offerGeneration { 0 };
    std::atomic<int64_t> offerDifference { 0 };
    std::atomic<bool> enabled { false }, heardEndpoint { false };
    std::atomic<float> lagStat { -1.0f };
    std::atomic<uint32_t> offerCount { 0 }, endCount { 0 };

    // Audio thread
    bool onEndpoint = false;
    int fadeRemaining = 0, fadeFrames = 960;
    std::vector<float> scratch; // two lanes, planar
    int scratchFrames = 0;

    // The checking thread
    enum class Phase { Looking, Checking, Offered } phase = Phase::Looking;
    flub::Fft fft;
    int window = 8192, spread = 8192; // frames compared, lags looked at
    std::vector<flub::Fft::Complex> specA, specB;
    std::vector<float> readA, readB, mixA, mixB;
    std::vector<double> energyB;
    int64_t candidate = 0, comparedTo = 0;
    double differentSeconds = 0.0, restSeconds = kRestSeconds;
    uint64_t restUntilNs = 0, lastLookNs = 0, offeredSinceNs = 0;
};
} // namespace flub::app
