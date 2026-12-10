// Flubsound Pro - the MASTER meter (docs/13 S15): EBU R128 loudness and true
// peak of the final mix as it leaves for the output device.
//
// The app's device callback runs it on the device buffer itself, after
// everything that changes the level: the strips' gains (with a comparison
// trim), the device correction, the master limiter, the hearing guard's cap,
// the loopback guard's fade and the safe-speaker trim (docs/06 §6.7). The
// strips' own meters (ProcessingChain's MeterBus) read before all of that.
//
//   momentary / short-term / integrated LUFS, LRA (LoudnessMeter: BS.1770 /
//   EBU Tech 3341 / 3342; the maxima every 10 ms), true peak (the 4x
//   TruePeakDetector's grid maximum, as TruePeakMeter reads it) of the last
//   block and since the reset, PLR = true-peak maximum - integrated loudness
//   (the peak-to-loudness ratio of the whole measurement, as EBU Tech 3343
//   uses it), and how long the measurement has run (LRA is provisional for
//   its first 60 s).
//
// A reset starts a new measurement without disturbing the filters: the
// loudness keeps its K-weighting state (LoudnessMeter::resetIntegrated) and
// the true-peak interpolator keeps its history. Cleared, the interpolator
// would see a step from 0 to the programme and ring: a -1.5 dBFS sine read
// up to -0.42 dBTP after a reset (5 kHz: -0.62). The interpolator's first
// TruePeakDetector::kDelay outputs after a reset describe audio from before
// it, so they stay out of the new hold (as LoudnessMeter's windows).
//
// Threading: prepare() is non-RT (allocates the first time). process() is
// the audio thread's (it only reads the samples and stores relaxed atomics).
// requestReset() and read() are for any thread; a reset is taken at the
// start of the next process(), so it never races the measurement.
#pragma once

#include "flub/analysis/LoudnessMeter.h"
#include "flub/common/Realtime.h"
#include "flub/dsp/TruePeakDetector.h"

#include <atomic>
#include <cstdint>

namespace flub
{
class MasterMeter
{
public:
    static constexpr float kNoReading = -160.0f; // kMinusInfDb: silence / no window yet
    static constexpr float kNoPlr = 1000.0f;     // PLR without both a peak and an integrated reading

    /** One consistent-enough copy of the published values (relaxed loads). */
    struct Readings
    {
        float momentaryLufs = kNoReading, shortTermLufs = kNoReading, integratedLufs = kNoReading;
        float loudnessRangeLu = 0.0f;
        float maxMomentaryLufs = kNoReading, maxShortTermLufs = kNoReading;
        float truePeakDb = kNoReading;    // the last block, louder channel (dBTP)
        float truePeakMaxDb = kNoReading; // since the reset (dBTP)
        double measuredSeconds = 0.0;     // programme since the reset
        uint64_t resets = 0;              // measurements started: resets taken and preparations at a new rate (1 after construction)

        /** true-peak maximum - integrated loudness, or kNoPlr while either
            is missing (integrated at or below -70 LUFS, no peak). */
        float plrDb() const noexcept;
        /** LRA is provisional for the first 60 s of a measurement. */
        bool isRangeProvisional() const noexcept { return LoudnessMeter::isRangeProvisional (measuredSeconds); }
    };

    /** Allocates: prepared at 48 kHz. */
    MasterMeter();

    /** Non-RT, never while process() may run. A new rate re-prepares and
        starts a new measurement (true); the same rate keeps the running
        measurement (false), so a device restart at the same rate does not
        reset what the meter has integrated. Nonsense rates fall back to
        48 kHz (LoudnessMeter::prepare). */
    bool prepare (double sampleRate);
    double getSampleRate() const noexcept { return rate; }

    /** Audio thread: the device's first one or two output channels (a mono
        device's one channel is read as one channel; null channels are
        skipped). Only reads the samples. */
    void process (const float* const* channels, int numChannels, int numSamples) noexcept FLUB_NONBLOCKING;

    /** Any thread: integrated, LRA, the maxima, the true-peak hold and the
        measured time start over at the next process(). */
    void requestReset() noexcept FLUB_NONBLOCKING;

    /** Any thread. */
    Readings read() const noexcept;

private:
    void publish() noexcept FLUB_NONBLOCKING;

    LoudnessMeter loudness;
    TruePeakDetector truePeak;     // 2 channels; its history is cleared only by prepare()
    float peakBlock = 0.0f;        // the last block's true peak (linear, louder channel)
    float peakHold = 0.0f;         // since the reset (linear)
    int peakSkip = 0;              // detector outputs still to leave out of the hold after a reset (audio from before it)
    double rate = 0.0;

    std::atomic<bool> resetRequested { false };
    std::atomic<float> momentary { kNoReading }, shortTerm { kNoReading }, integrated { kNoReading }, range { 0.0f };
    std::atomic<float> maxMomentary { kNoReading }, maxShortTerm { kNoReading }, peak { kNoReading }, peakMax { kNoReading };
    std::atomic<double> seconds { 0.0 };
    std::atomic<uint64_t> resetCount { 0 };
};
} // namespace flub
