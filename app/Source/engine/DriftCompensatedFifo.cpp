#include "DriftCompensatedFifo.h"

#include "flub/engine/ProcessingChain.h"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace flub::app
{
namespace
{
constexpr uint64_t kPhaseOne = 1ull << 32; // 32.32 fixed point
constexpr float kInvPhaseOne = 1.0f / 4294967296.0f;
constexpr float kMinus3dB = 0.70710678f;
// Same limit as the chain's input sanitiser (+24 dBFS).
constexpr float kSanitiseLimit = flub::ProcessingChain::kSanitiseLimit;

/** False for NaN, +-Inf and finite values beyond +24 dBFS. */
inline bool isSane (float v) noexcept
{
    return std::abs (v) <= kSanitiseLimit;
}

/** Modified Bessel function of the first kind, order 0 (Kaiser window). */
double besselI0 (double x) noexcept
{
    double sum = 1.0, term = 1.0;
    const double q = 0.25 * x * x;
    for (int k = 1; k < 64 && term > 1.0e-17 * sum; ++k)
    {
        term *= q / (static_cast<double> (k) * static_cast<double> (k));
        sum += term;
    }
    return sum;
}

std::vector<float> buildKernelTable()
{
    using K = DriftCompensatedFifo::Kernel;
    constexpr double half = 0.5 * K::kTaps;
    const double norm = 1.0 / besselI0 (K::kBeta);
    std::vector<float> table (static_cast<size_t> ((K::kPhases + 1) * K::kTaps));
    std::vector<double> row (static_cast<size_t> (K::kTaps));
    for (int p = 0; p <= K::kPhases; ++p)
    {
        const double fraction = static_cast<double> (p) / K::kPhases;
        double sum = 0.0;
        for (int k = 0; k < K::kTaps; ++k)
        {
            // Distance of tap k from the output position (between taps
            // kTaps/2 - 1 and kTaps/2, `fraction` of the way).
            const double x = static_cast<double> (k) - (half - 1.0) - fraction;
            const double sinc = std::abs (x) < 1.0e-12 ? 1.0 : std::sin (flub::kPi * x) / (flub::kPi * x);
            const double r = x / half;
            const double window = std::abs (r) >= 1.0 ? 0.0 : besselI0 (K::kBeta * std::sqrt (1.0 - r * r)) * norm;
            row[static_cast<size_t> (k)] = sinc * window;
            sum += row[static_cast<size_t> (k)];
        }
        for (int k = 0; k < K::kTaps; ++k)
            table[static_cast<size_t> (p * K::kTaps + k)] = static_cast<float> (row[static_cast<size_t> (k)] / sum);
    }
    return table;
}
} // namespace

// =============================================================================
// Kernel (docs/11 E50 Phase A)
// =============================================================================
const float* DriftCompensatedFifo::Kernel::table()
{
    static const std::vector<float> t = buildKernelTable();
    return t.data();
}

void DriftCompensatedFifo::Kernel::coefficients (const float* rows, float fraction, float* out) noexcept FLUB_NONBLOCKING
{
    const float position = std::clamp (fraction, 0.0f, 1.0f) * static_cast<float> (kPhases);
    const int p = std::min (static_cast<int> (position), kPhases - 1);
    const float mix = position - static_cast<float> (p);
    const float* a = rows + static_cast<size_t> (p) * kTaps;
    const float* b = a + kTaps;
    for (int k = 0; k < kTaps; ++k)
        out[k] = a[k] + mix * (b[k] - a[k]);
}

// =============================================================================
// Setup (non-RT)
// =============================================================================
void DriftCompensatedFifo::prepare (int numChannels, double producerSampleRate, double consumerSampleRate,
                                    int consumerMaxBlockSize, double bufferSeconds)
{
    channels = std::clamp (numChannels, 1, kMaxChannels);
    producerRate = producerSampleRate > 0.0 ? producerSampleRate : 48000.0;
    kernelRows = Kernel::table(); // built here, off the audio thread

    const double seconds = std::max (0.1, bufferSeconds);
    const auto capacityFrames = static_cast<size_t> (std::max (8192.0, std::ceil (producerRate * seconds)));
    ring.allocate (capacityFrames * static_cast<size_t> (channels));
    producerScratch.assign (static_cast<size_t> (kChunkFrames) * static_cast<size_t> (channels), 0.0f);
    // The surround downmix folds the LFE as the chain does (docs/11 E01), at
    // virt.lfe's default: this FIFO does not know its strip. The host folds
    // an 8-channel capture itself, at the strip's own level.
    const auto& lfeLevel = param::layout()[static_cast<size_t> (param::VirtLfeGainDb)];
    lfeFold.prepare (producerRate, LfeFold::gainFor (true, lfeLevel.defaultValue));

    burstEstimate.store (0.0f, std::memory_order_relaxed);
    framesPushed.store (0, std::memory_order_relaxed);
    ringFullDrops.store (0, std::memory_order_relaxed);
    corruptSamples.store (0, std::memory_order_relaxed);
    underruns.store (0, std::memory_order_relaxed);
    overflows.store (0, std::memory_order_relaxed);
    overflowDrops.store (0, std::memory_order_relaxed);
    lowestMsStat.store (0.0f, std::memory_order_relaxed);
    highestMsStat.store (0.0f, std::memory_order_relaxed);
    resetLevelRange();

    arrivals = {};
    seenClock = {};
    acceptedFrames = 0;
    lastArrivalNs = 0.0;
    farPackets = 0;
    clockSeconds.store (0.0, std::memory_order_relaxed);
    clockJitter.store (0.0, std::memory_order_relaxed);
    clockLastArrival.store (0.0, std::memory_order_relaxed);
    clockFrames.store (0, std::memory_order_relaxed);
    clockNsPerFrame.store (0.0, std::memory_order_relaxed);
    pausesStat.store (0, std::memory_order_relaxed);
    skipsStat.store (0, std::memory_order_relaxed);
    undecidedStat.store (0, std::memory_order_relaxed);
    watching = false;
    consumedFrames = 0;

    setConsumerFormat (consumerSampleRate, consumerMaxBlockSize);
}

void DriftCompensatedFifo::setConsumerFormat (double consumerSampleRate, int consumerMaxBlockSize)
{
    consumerRate = consumerSampleRate > 0.0 ? consumerSampleRate : 48000.0;
    consumerBlock = std::max (1, consumerMaxBlockSize);
    nominalRatio = producerRate / consumerRate;
    fadeLength = std::max (16, static_cast<int> (std::lround (0.005 * consumerRate)));

    // Worst case frames consumed by one block: ceil(block * maxRatio) + 1
    // (window shifts), plus a little slack.
    const double maxRatio = nominalRatio * (1.0 + kMaxCorrection);
    const auto maxFrames = static_cast<size_t> (std::ceil (consumerBlock * maxRatio)) + 4;
    staging.assign (maxFrames * static_cast<size_t> (std::max (1, channels)), 0.0f);
    spliceTail.assign (static_cast<size_t> (fadeLength) * static_cast<size_t> (std::max (1, channels)), 0.0f);
    spliceFrames = 0;
    lastStep = static_cast<uint64_t> (std::llround (nominalRatio * static_cast<double> (kPhaseUnit)));

    // Data buffered for the previous format is stale (and the target changes):
    // start over. Skipping is a consumer-side operation and the consumer is
    // stopped, so this is safe while the producer keeps pushing.
    if (channels > 0)
        consumedFrames += static_cast<int64_t> (ring.skip (ring.available()) / static_cast<size_t> (channels));

    phase = 0;
    for (auto& h : history)
        h.fill (0.0f);
    historyPos = 0;
    lastOut.fill (0.0f);
    smoothedFill = 0.0;
    integral = 0.0;
    lockedState = dryAwaitingVerdict = resumeWithoutFade = false;
    lockedError = lockedIntegral = lockedSeconds = 0.0;
    extraWanted = offsetNow = grownFrames = steppedFrames = stepSeconds = 0.0;
    leaveWatch();
    numRecent = nextRecent = 0;
    lockedStat.store (false, std::memory_order_relaxed);
    waitMsStat.store (static_cast<float> (toMs (computeTargetFrames())), std::memory_order_relaxed);
    marginMsStat.store (0.0f, std::memory_order_relaxed);
    fadeInRemaining = 0;
    streamingState = false;
    streamingStat.store (false, std::memory_order_relaxed);
    correctionPpmStat.store (0.0f, std::memory_order_relaxed);
    targetMsStat.store (static_cast<float> (1000.0 * computeTargetFrames() / producerRate), std::memory_order_relaxed);
}

// =============================================================================
// Producer
// =============================================================================
int DriftCompensatedFifo::convertChunk (const float* src, int numFrames, int srcChannels) noexcept
{
    const auto ch = static_cast<size_t> (channels);
    const auto sch = static_cast<size_t> (srcChannels);
    float* out = producerScratch.data();

    // Every source sample that is used passes the sanitiser: a bad one is
    // muted (and counted) before it can reach a downmix sum.
    int muted = 0;
    const auto clean = [&muted] (float v) noexcept {
        if (isSane (v))
            return v;
        ++muted;
        return 0.0f;
    };

    for (int i = 0; i < numFrames; ++i)
    {
        const float* s = src + static_cast<size_t> (i) * sch;
        float* d = out + static_cast<size_t> (i) * ch;

        if (srcChannels == 1)
        {
            const float v = clean (s[0]);
            for (size_t c = 0; c < ch; ++c)
                d[c] = v;
        }
        else if (channels == 2 && srcChannels >= 3)
        {
            // ITU-R BS.775 downmix, -3 dB overall, the LFE through the
            // chain's LfeFold (Bs775Fold.h, docs/11 E01; the same law as the
            // chain). Order: FL FR FC LFE [BL BR] [SL SR].
            const float centre = kMinus3dB * clean (s[2]);
            const float lfe = sch > 3 ? lfeFold.next (clean (s[3])) : 0.0f;
            float l = clean (s[0]) + lfe + centre;
            float r = clean (s[1]) + lfe + centre;
            for (size_t p = 4; p + 1 < sch; p += 2)
            {
                l += kMinus3dB * clean (s[p]);
                r += kMinus3dB * clean (s[p + 1]);
            }
            d[0] = kMinus3dB * l;
            d[1] = kMinus3dB * r;
        }
        else
        {
            const size_t n = std::min (ch, sch);
            for (size_t c = 0; c < n; ++c)
                d[c] = clean (s[c]);
            for (size_t c = n; c < ch; ++c)
                d[c] = 0.0f;
        }
    }
    return muted;
}

void DriftCompensatedFifo::noteArrival (uint64_t arrivalNs, int numFrames) noexcept
{
    const auto now = static_cast<double> (arrivalNs);
    const double nominalNs = 1.0e9 / producerRate;
    const double packetNs = nominalNs * numFrames;
    const double sinceLast = now - lastArrivalNs;
    if (arrivals.nsPerFrame <= 0.0 || lastArrivalNs <= 0.0 || sinceLast < 0.0 || sinceLast > 3.0 * packetNs + 40.0e6)
    {
        // The first packet, or one after a pause: a new phase (the rate
        // learned before still holds).
        if (arrivals.nsPerFrame <= 0.0)
            arrivals.nsPerFrame = nominalNs;
        arrivals.predictedNs = now;
        arrivals.seconds = 0.0;
        arrivals.jitterNs = 0.0;
        farPackets = 0;
    }
    else
    {
        // A delay-locked loop, wide at first and kClockHz from ten seconds on.
        const double dt = 1.0e-9 * packetNs;
        arrivals.predictedNs += arrivals.nsPerFrame * numFrames;
        double error = now - arrivals.predictedNs;
        // Two packets in a row far from when they were due: the capture lost
        // some, or the rhythm changed. That is a new phase, no clock error.
        farPackets = std::abs (error) > kFarPacketNs ? farPackets + 1 : 0;
        if (farPackets >= 2)
        {
            arrivals.predictedNs = now;
            farPackets = 0;
            error = 0.0;
        }
        error = std::clamp (error, -kFarPacketNs, kFarPacketNs);
        const double w = 2.0 * flub::kPi * std::max (kClockHz, 0.2 / (0.4 + arrivals.seconds)) * dt;
        arrivals.predictedNs += 1.41421356 * w * error;
        arrivals.nsPerFrame = std::clamp (arrivals.nsPerFrame + w * w * error / numFrames, 0.99 * nominalNs, 1.01 * nominalNs);
        arrivals.jitterNs = std::max (std::abs (error), arrivals.jitterNs * (1.0 - dt / 60.0));
        arrivals.seconds += dt;
    }
    lastArrivalNs = now;
    arrivals.frames = acceptedFrames;

    const uint32_t s = clockSequence.load (std::memory_order_relaxed);
    clockSequence.store (s + 1, std::memory_order_relaxed);
    std::atomic_thread_fence (std::memory_order_release);
    clockPredicted.store (arrivals.predictedNs, std::memory_order_relaxed);
    clockNsPerFrame.store (arrivals.nsPerFrame, std::memory_order_relaxed);
    clockSeconds.store (arrivals.seconds, std::memory_order_relaxed);
    clockJitter.store (arrivals.jitterNs, std::memory_order_relaxed);
    clockFrames.store (arrivals.frames, std::memory_order_relaxed);
    clockLastArrival.store (now, std::memory_order_relaxed);
    clockSequence.store (s + 2, std::memory_order_release);
}

int DriftCompensatedFifo::push (const float* interleaved, int numFrames, int numSourceChannels, uint64_t arrivalNs) noexcept FLUB_NONBLOCKING
{
    if (channels <= 0 || interleaved == nullptr || numFrames <= 0 || numSourceChannels <= 0)
        return 0;

    // Decaying peak of the producer's packet size: it sets the minimum target
    // fill so that packetised delivery never underruns the consumer.
    const float previousBurst = burstEstimate.load (std::memory_order_relaxed);
    burstEstimate.store (std::max (static_cast<float> (numFrames), previousBurst * 0.995f), std::memory_order_relaxed);
    framesPushed.fetch_add (static_cast<uint64_t> (numFrames), std::memory_order_relaxed);

    const auto ch = static_cast<size_t> (channels);
    int accepted = 0, muted = 0;

    // One scan decides whether a same-layout push can be copied as it is.
    bool sane = numSourceChannels == channels;
    if (sane)
    {
        const size_t count = static_cast<size_t> (numFrames) * ch;
        for (size_t i = 0; i < count && sane; ++i)
            sane = isSane (interleaved[i]);
    }

    if (sane)
    {
        const size_t freeFrames = (ring.capacity() - ring.available()) / ch;
        const size_t n = std::min (static_cast<size_t> (numFrames), freeFrames);
        ring.push (interleaved, n * ch);
        accepted = static_cast<int> (n);
    }
    else
    {
        for (int pos = 0; pos < numFrames; pos += kChunkFrames)
        {
            const int chunk = std::min (kChunkFrames, numFrames - pos);
            muted += convertChunk (interleaved + static_cast<size_t> (pos) * static_cast<size_t> (numSourceChannels), chunk,
                                   numSourceChannels);
            const size_t freeFrames = (ring.capacity() - ring.available()) / ch;
            const size_t n = std::min (static_cast<size_t> (chunk), freeFrames);
            ring.push (producerScratch.data(), n * ch);
            accepted += static_cast<int> (n);
            if (n < static_cast<size_t> (chunk))
                break;
        }
    }

    if (muted > 0)
        corruptSamples.fetch_add (static_cast<uint64_t> (muted), std::memory_order_relaxed);

    // Ring completely full (consumer stalled): the newest frames are lost.
    if (accepted < numFrames)
        ringFullDrops.fetch_add (static_cast<uint64_t> (numFrames - accepted), std::memory_order_relaxed);

    acceptedFrames += accepted;
    if (arrivalNs != 0)
        noteArrival (arrivalNs, numFrames);

    return accepted;
}

// =============================================================================
// Consumer
// =============================================================================
double DriftCompensatedFifo::computeTargetFrames() const noexcept
{
    const double block = static_cast<double> (consumerBlock) * nominalRatio;
    const double burst = static_cast<double> (burstEstimate.load (std::memory_order_relaxed));
    const double target = std::max (2.0 * block, burst + block) + 4.0; // +4: interpolation window
    const double limit = channels > 0 ? 0.5 * static_cast<double> (ring.capacity() / static_cast<size_t> (channels)) : target;
    return std::min (target, limit);
}

// ---- DELAY-LOCKED (docs/11 E42e) --------------------------------------------
bool DriftCompensatedFifo::readClock (ArrivalClock& clock) const noexcept
{
    const uint32_t s = clockSequence.load (std::memory_order_acquire);
    if ((s & 1u) != 0)
        return false;
    ArrivalClock c;
    c.predictedNs = clockPredicted.load (std::memory_order_relaxed);
    c.arrivalNs = clockLastArrival.load (std::memory_order_relaxed);
    c.nsPerFrame = clockNsPerFrame.load (std::memory_order_relaxed);
    c.seconds = clockSeconds.load (std::memory_order_relaxed);
    c.jitterNs = clockJitter.load (std::memory_order_relaxed);
    c.frames = clockFrames.load (std::memory_order_relaxed);
    std::atomic_thread_fence (std::memory_order_acquire);
    if (clockSequence.load (std::memory_order_relaxed) != s)
        return false;
    clock = c;
    return true;
}

double DriftCompensatedFifo::marginFrames() const noexcept
{
    const double block = static_cast<double> (consumerBlock) * nominalRatio;
    const double packet = static_cast<double> (burstEstimate.load (std::memory_order_relaxed));
    return 0.001 * kMarginMs * producerRate + kShortPacketMargin * std::max (0.0, block - packet);
}

double DriftCompensatedFifo::lockedTargetFrames() const noexcept
{
    const double block = static_cast<double> (consumerBlock) * nominalRatio;
    const double packet = static_cast<double> (burstEstimate.load (std::memory_order_relaxed));
    return block + packet + marginFrames();
}

bool DriftCompensatedFifo::continuousLevel (uint64_t nowNs, double& frames) noexcept
{
    if (nowNs == 0)
        return false;
    readClock (seenClock); // a copy one packet old does as well: it is extrapolated
    if (seenClock.nsPerFrame <= 0.0 || seenClock.seconds < kLockSeconds)
        return false;
    const double since = (static_cast<double> (nowNs) - seenClock.predictedNs) / seenClock.nsPerFrame;
    // Long without a packet: the producer has stopped, nothing to extrapolate.
    if (since > 3.0 * static_cast<double> (burstEstimate.load (std::memory_order_relaxed)) + 0.04 * producerRate)
        return false;
    frames = static_cast<double> (seenClock.frames - consumedFrames) + since;
    return true;
}

double DriftCompensatedFifo::slewOffset (int numFrames) noexcept
{
    const double most = kMaxSlew * numFrames * nominalRatio;
    const double move = std::clamp (extraWanted + grownFrames - offsetNow, -most, most);
    offsetNow += move;
    steppedFrames = std::max (0.0, steppedFrames + std::min (0.0, move)); // the steps go first
    return -move / (numFrames * nominalRatio); // more delay: read slower
}

double DriftCompensatedFifo::maxStepFrames() const noexcept
{
    return std::max (0.001 * kMaxStepMs * producerRate, kMaxStepBlocks * consumerBlock * nominalRatio);
}

void DriftCompensatedFifo::addStep (double frames) noexcept
{
    offsetNow += frames;
    steppedFrames = std::clamp (steppedFrames + frames, 0.0, std::max (0.0, offsetNow - extraWanted - grownFrames));
}

double DriftCompensatedFifo::regulateLocked (double level, int numFrames) noexcept
{
    const double dt = static_cast<double> (numFrames) / consumerRate;
    const double ahead = slewOffset (numFrames);
    double error = (level - (lockedTargetFrames() + offsetNow)) / producerRate;
    // A step that stays (the output played a gap, the capture lost a packet)
    // is not the clocks': it becomes offset, taken back at kMaxSlew, and the
    // learned correction is left alone. One late callback is no step.
    if (std::abs (error - lockedError) > kStepSeconds)
    {
        stepSeconds += dt;
        if (stepSeconds >= kStepHoldSeconds)
        {
            addStep ((error - lockedError) * producerRate);
            error = lockedError;
            stepSeconds = 0.0;
        }
        else
            error = lockedError;
    }
    else
        stepSeconds = 0.0;
    lockedError += (1.0 - std::exp (-dt)) * (error - lockedError); // 1 s
    // Critically damped: 0.25 rad/s at first, 0.03 from forty seconds on.
    const double w = std::max (0.03, 1.25 / (5.0 + lockedSeconds));
    lockedSeconds += dt;
    lockedIntegral = std::clamp (lockedIntegral + w * w * lockedError * dt, -kMaxCorrection, kMaxCorrection);
    return std::clamp (2.0 * w * lockedError + lockedIntegral + ahead, -kMaxCorrection, kMaxCorrection);
}

bool DriftCompensatedFifo::isSettled() const noexcept FLUB_NONBLOCKING
{
    if (! streamingState)
        return true;
    const double error = lockedState ? lockedError : (smoothedFill - computeTargetFrames() - offsetNow) / producerRate;
    return std::abs (extraWanted + grownFrames - offsetNow) < 1.0 && error > -0.002;
}

void DriftCompensatedFifo::startStreaming (double fillFrames) noexcept
{
    // The integral (learned clock drift) is deliberately kept across re-primes.
    streamingState = true;
    steppedFrames = 0.0;
    smoothedFill = fillFrames;
    phase = 0;
    for (auto& h : history)
        h.fill (0.0f);
    historyPos = 0;
    fadeInRemaining = resumeWithoutFade ? 0 : fadeLength;
    resumeWithoutFade = false;
    streamingStat.store (true, std::memory_order_relaxed);
}

void DriftCompensatedFifo::noteLevels (double before, double after) noexcept
{
    const auto highest = static_cast<float> (1000.0 * before / producerRate);
    const auto lowest = static_cast<float> (1000.0 * after / producerRate);
    if (levelRangeReset.exchange (false, std::memory_order_relaxed))
    {
        highestMsStat.store (highest, std::memory_order_relaxed);
        lowestMsStat.store (lowest, std::memory_order_relaxed);
        return;
    }
    if (highest > highestMsStat.load (std::memory_order_relaxed))
        highestMsStat.store (highest, std::memory_order_relaxed);
    if (lowest < lowestMsStat.load (std::memory_order_relaxed))
        lowestMsStat.store (lowest, std::memory_order_relaxed);
}

void DriftCompensatedFifo::renderFadeToSilence (float* const* dest, int numDestChannels, int numFrames, bool addToDest) noexcept
{
    const float fadeStep = 1.0f / static_cast<float> (fadeLength);
    const float endGain = std::max (0.0f, 1.0f - fadeStep * static_cast<float> (numFrames));

    for (int c = 0; c < numDestChannels; ++c)
    {
        float* d = dest[c];
        if (d == nullptr)
            continue;
        const float v = c < channels ? lastOut[static_cast<size_t> (c)] : 0.0f;

        if (v == 0.0f)
        {
            if (! addToDest)
                std::memset (d, 0, sizeof (float) * static_cast<size_t> (numFrames));
            continue;
        }

        float g = 1.0f;
        for (int i = 0; i < numFrames; ++i)
        {
            g = std::max (0.0f, g - fadeStep);
            if (addToDest)
                d[i] += v * g;
            else
                d[i] = v * g;
        }
    }

    for (int c = 0; c < channels; ++c)
        lastOut[static_cast<size_t> (c)] *= endGain;
}

void DriftCompensatedFifo::restart() noexcept
{
    if (channels > 0)
        consumedFrames += static_cast<int64_t> (ring.skip (ring.available()) / static_cast<size_t> (channels));
    streamingState = false;
    leaveWatch();
    lockedState = false;
    lockedStat.store (false, std::memory_order_relaxed);
    streamingStat.store (false, std::memory_order_relaxed);
    lastOut.fill (0.0f);
}

void DriftCompensatedFifo::hold (int frames) noexcept FLUB_NONBLOCKING
{
    if (channels <= 0)
        return;
    const auto ch = static_cast<size_t> (channels);
    const size_t avail = ring.available() / ch, keep = static_cast<size_t> (std::max (0, frames));
    if (avail > keep)
        consumedFrames += static_cast<int64_t> (ring.skip ((avail - keep) * ch) / ch);
}

bool DriftCompensatedFifo::startAligned (const DriftCompensatedFifo& leader, int64_t difference, uint64_t nowNs) noexcept FLUB_NONBLOCKING
{
    double level = 0.0;
    if (channels <= 0 || leader.channels != channels || ! leader.streamingState || leader.nominalRatio != nominalRatio || ! continuousLevel (nowNs, level))
        return false;
    const auto ch = static_cast<size_t> (channels);
    const int64_t next = leader.consumedFrames - difference; // the first frame still to be read
    const int64_t first = next - Kernel::kTaps;              // ... and the resampler's window before it
    const auto avail = static_cast<int64_t> (ring.available() / ch);
    if (first < consumedFrames || next + static_cast<int64_t> (std::ceil (consumerBlock * nominalRatio * (1.0 + kMaxCorrection))) + 1 > consumedFrames + avail
        || staging.size() < ch)
        return false;
    ring.skip (static_cast<size_t> (first - consumedFrames) * ch);
    loadWindow();
    level -= static_cast<double> (next - consumedFrames);
    consumedFrames = next;
    phase = leader.phase;
    lastStep = leader.lastStep;
    lockedIntegral = leader.lockedState ? leader.lockedIntegral : std::clamp (kKi * leader.integral, -kMaxCorrection, kMaxCorrection);
    integral = lockedIntegral / kKi;
    lastOut = leader.lastOut;
    fadeInRemaining = 0;
    leaveWatch();
    dryAwaitingVerdict = resumeWithoutFade = false;
    streamingState = true;
    // Locked from its first block: the surplus is extra delay that no gap made.
    lockedState = true;
    offsetNow = level - lockedTargetFrames();
    steppedFrames = stepSeconds = lockedError = lockedSeconds = 0.0;
    lockedStat.store (true, std::memory_order_relaxed);
    smoothedFill = static_cast<double> (ring.available() / ch);
    streamingStat.store (true, std::memory_order_relaxed);
    levelRangeReset.store (true, std::memory_order_relaxed);
    return true;
}

void DriftCompensatedFifo::loadWindow() noexcept
{
    const auto ch = static_cast<size_t> (channels);
    for (int k = 0; k < Kernel::kTaps; ++k)
    {
        ring.pop (staging.data(), ch);
        for (size_t c = 0; c < ch; ++c)
            history[c][static_cast<size_t> (k)] = history[c][static_cast<size_t> (k + Kernel::kTaps)] = staging[c];
    }
    historyPos = 0;
}

template <typename Sink>
void DriftCompensatedFifo::interpolate (const float* in, int numFrames, uint64_t step, Sink&& sink) noexcept
{
    const auto ch = static_cast<size_t> (channels);
    size_t consumed = 0;
    for (int i = 0; i < numFrames; ++i)
    {
        Kernel::coefficients (kernelRows, static_cast<float> (phase & (kPhaseOne - 1)) * kInvPhaseOne, kernelScratch.data());
        sink.beginFrame (i);
        for (int c = 0; c < channels; ++c)
            sink.sample (i, c, Kernel::apply (history[static_cast<size_t> (c)].data() + historyPos, kernelScratch.data()));

        phase += step;
        while (phase >= kPhaseOne)
        {
            phase -= kPhaseOne;
            const float* frame = in + consumed * ch;
            const auto at = static_cast<size_t> (historyPos);
            for (size_t c = 0; c < ch; ++c)
            {
                auto& h = history[c];
                h[at] = frame[c];
                h[at + static_cast<size_t> (Kernel::kTaps)] = frame[c];
            }
            historyPos = historyPos + 1 == Kernel::kTaps ? 0 : historyPos + 1;
            ++consumed;
        }
    }
}

bool DriftCompensatedFifo::skipAhead (size_t frames, int numFrames) noexcept
{
    const auto ch = static_cast<size_t> (channels);
    // What the tail reads must lie before the window of the new place.
    constexpr auto taps = static_cast<size_t> (Kernel::kTaps);
    int tail = std::min (numFrames, fadeLength);
    if (frames < taps + 16)
        return false;
    tail = std::min (tail, static_cast<int> (static_cast<double> (frames - taps - 2) / (nominalRatio * (1.0 + kMaxCorrection))));
    const uint64_t before = phase;
    const auto tailFrames = static_cast<size_t> ((phase + lastStep * static_cast<uint64_t> (std::max (0, tail))) >> 32);
    if (tail < 16 || tailFrames + taps > frames || tailFrames * ch > staging.size() || ring.available() / ch < frames)
        return false;

    struct Tail
    {
        float* planes;
        int stride;
        void beginFrame (int) noexcept {}
        void sample (int i, int c, float y) noexcept { planes[static_cast<size_t> (c) * static_cast<size_t> (stride) + static_cast<size_t> (i)] = y; }
    };
    ring.pop (staging.data(), tailFrames * ch);
    interpolate (staging.data(), tail, lastStep, Tail { spliceTail.data(), fadeLength });
    ring.skip ((frames - tailFrames - taps) * ch);
    loadWindow();
    phase = before;
    spliceFrames = tail;
    return true;
}

void DriftCompensatedFifo::takeVerdict (double packet) noexcept
{
    if (! dryAwaitingVerdict)
        return;
    dryAwaitingVerdict = false;
    // Up to the newest packet: did they bring as much sound as time has
    // passed? (That one may itself be late by almost another one: then the
    // watch tells.)
    const double missing = 1.0e-9 * (seenClock.arrivalNs - dryArrivalNs) * producerRate - static_cast<double> (seenClock.frames - dryFrames);
    if (missing > std::min (packet, 0.01 * producerRate) + 0.004 * producerRate)
    {
        pausesStat.fetch_add (1 + (watching ? watchedDry : 0), std::memory_order_relaxed);
        resumeWithoutFade = afterDryNs - dryArrivalNs > 3.0e9 * packet / producerRate + 1.0e6 * kPauseMs;
        watching = false;
        undecidedStat.store (0, std::memory_order_relaxed);
        numRecent = nextRecent = 0; // another rhythm from here on
    }
    else
        watchRhythm (true, dryWanted);
}

void DriftCompensatedFifo::followArrivals() noexcept
{
    const Arrival now { seenClock.arrivalNs, seenClock.frames };
    const auto size = recentArrivals.size();
    if (now.ns <= 0.0 || (numRecent > 0 && recentArrivals[(nextRecent + size - 1) % size].ns == now.ns))
        return; // nothing new
    recentArrivals[nextRecent] = now;
    nextRecent = (nextRecent + 1) % size;
    numRecent = std::min (numRecent + 1, size);
    if (! watching)
        return;
    const double rhythm = now.ns - watchFrom.ns - static_cast<double> (now.frames - watchFrom.frames) * seenClock.nsPerFrame;
    rhythmInWatch = std::min (rhythmInWatch, rhythm);
    rhythmSince = std::min (rhythmSince, rhythm);
    if (now.ns - lastEventNs >= 1.0e9 * kWatchSeconds)
        endWatch (rhythmSince);
}

void DriftCompensatedFifo::watchRhythm (bool dry, double wanted) noexcept
{
    // One break can do this twice within a few packets: that is one watch, but
    // an earlier one that has been followed for a while is judged by itself.
    // (Near misses without a pause are too: at half a second.)
    const double now = seenClock.arrivalNs;
    if (watching && now - lastEventNs > 0.2e9 * kWatchSeconds)
        endWatch (rhythmSince);
    else if (watching && now - watchBeganNs > 1.0e9 * kWatchSeconds)
        endWatch (rhythmInWatch);
    if (! watching)
    {
        watching = true;
        rhythmInWatch = 1.0e18;
        watchBeganNs = now;
        watchFrom = { now, seenClock.frames };
        watchedDry = 0;
        watchedGrowth = 0.0;
        rhythmBefore = 0.0;
        for (size_t i = 0; i < numRecent; ++i)
            rhythmBefore = std::min (rhythmBefore, recentArrivals[i].ns - now - static_cast<double> (recentArrivals[i].frames - watchFrom.frames) * seenClock.nsPerFrame);
    }
    rhythmSince = 1.0e18;
    lastEventNs = now;
    watchedDry += dry ? 1u : 0u;
    watchedGrowth = std::max (watchedGrowth, wanted);
    undecidedStat.store (watchedDry, std::memory_order_relaxed);
}

void DriftCompensatedFifo::leaveWatch() noexcept
{
    if (watching)
        underruns.fetch_add (watchedDry, std::memory_order_relaxed);
    watching = false;
    undecidedStat.store (0, std::memory_order_relaxed);
}

void DriftCompensatedFifo::endWatch (double rhythm) noexcept
{
    if (rhythm - rhythmBefore > 1.0e6 * kMovedMs)
    {
        pausesStat.fetch_add (watchedDry, std::memory_order_relaxed);
        watching = false;
        undecidedStat.store (0, std::memory_order_relaxed);
        return;
    }
    leaveWatch();
    grownFrames = std::min (0.001 * kMaxGrownMs * producerRate, std::max (grownFrames, watchedGrowth));
}

bool DriftCompensatedFifo::pull (float* const* dest, int numDestChannels, int numFrames, bool addToDest, uint64_t nowNs) noexcept FLUB_NONBLOCKING
{
    if (numFrames <= 0)
        return true;

    numDestChannels = std::clamp (numDestChannels, 0, kMaxChannels);

    if (channels <= 0)
    {
        if (! addToDest)
            for (int c = 0; c < numDestChannels; ++c)
                if (dest[c] != nullptr)
                    std::memset (dest[c], 0, sizeof (float) * static_cast<size_t> (numFrames));
        return false;
    }

    // Blocks larger than the prepared size are rendered in slices.
    if (numFrames > consumerBlock)
    {
        bool ok = true;
        std::array<float*, kMaxChannels> offset {};
        for (int pos = 0; pos < numFrames; pos += consumerBlock)
        {
            for (int c = 0; c < numDestChannels; ++c)
                offset[static_cast<size_t> (c)] = dest[c] != nullptr ? dest[c] + pos : nullptr;
            ok = pull (offset.data(), numDestChannels, std::min (consumerBlock, numFrames - pos), addToDest,
                       nowNs != 0 ? nowNs + static_cast<uint64_t> (1.0e9 * pos / consumerRate) : 0) && ok;
        }
        return ok;
    }

    const auto ch = static_cast<size_t> (channels);
    double avail = static_cast<double> (ring.available() / ch);
    const double levelTarget = computeTargetFrames();
    const double packet = static_cast<double> (burstEstimate.load (std::memory_order_relaxed));

    // ---- 0. The delay regulated, or the level (DELAY-LOCKED) ----------------
    double continuous = 0.0;
    const bool lockable = continuousLevel (nowNs, continuous);
    if (pausesAllowed)
        followArrivals();
    if (lockable != lockedState)
    {
        // Bumpless: what the new target would change becomes extra delay
        // (locked, what is more than before counts as a step).
        if (streamingState && lockable)
            addStep (continuous - lockedTargetFrames() - offsetNow);
        else if (streamingState)
            offsetNow = avail - levelTarget;
        lockedState = lockable;
        lockedError = lockedSeconds = stepSeconds = 0.0;
        smoothedFill = avail;
        integral = lockable ? integral : std::clamp (lockedIntegral, -kMaxCorrection, kMaxCorrection) / kKi;
        lockedStat.store (lockable, std::memory_order_relaxed);
    }
    // The level the ring needs at a callback: locked, the regulated level
    // less what the current packet still brings.
    const double target = std::max (static_cast<double> (numFrames) * nominalRatio, (lockedState ? lockedTargetFrames() - 0.5 * packet : levelTarget) + offsetNow);
    targetMsStat.store (static_cast<float> (toMs (lockedState ? lockedTargetFrames() + offsetNow : target)), std::memory_order_relaxed);
    waitMsStat.store (static_cast<float> (toMs (lockedState ? lockedTargetFrames() + offsetNow - packet : std::max (0.0, target - 0.5 * packet))),
                      std::memory_order_relaxed);
    marginMsStat.store (static_cast<float> (lockedState ? toMs (marginFrames() + grownFrames) : 0.0), std::memory_order_relaxed);
    spliceFrames = 0;

    // ---- 1. Overflow: drop the OLDEST frames back down to the target --------
    {
        const double burst = static_cast<double> (burstEstimate.load (std::memory_order_relaxed));
        const double block = static_cast<double> (consumerBlock) * nominalRatio;
        const double ringFrames = static_cast<double> (ring.capacity() / ch);
        const double highWater = std::max (target + block, std::min (target + std::max (4.0 * block, 2.0 * burst), 0.75 * ringFrames));
        if (avail > highWater)
        {
            const auto drop = static_cast<size_t> (
                lockedState ? std::clamp (continuous - (lockedTargetFrames() + offsetNow), 0.0, std::max (0.0, avail - block)) : avail - target);
            if (! (lockedState && streamingState && skipAhead (drop, numFrames)))
                ring.skip (drop * ch);
            consumedFrames += static_cast<int64_t> (drop);
            continuous -= static_cast<double> (drop);
            if (drop > 0) // (locked, a burst of packets that were late is no surplus)
            {
                overflows.fetch_add (1, std::memory_order_relaxed);
                overflowDrops.fetch_add (drop, std::memory_order_relaxed);
            }
            avail -= static_cast<double> (drop);
            smoothedFill = avail;
        }
    }

    // ---- 2. Priming: wait until the fill reaches the target -----------------
    // The producer may pause (allowPauses): what comes after tells a pause
    // from packets that came too late (takeVerdict, once there is enough of it).
    if (dryAwaitingVerdict && afterDryNs <= 0.0 && seenClock.arrivalNs > dryArrivalNs)
        afterDryNs = seenClock.arrivalNs;
    if (! streamingState && lockedState)
    {
        // Primed once the delay is reached; what is above it goes (the
        // stream starts from silence).
        double wanted = lockedTargetFrames() + grownFrames + extraWanted;
        const double margin = marginFrames();
        // (Right after lost packets the arrivals' rhythm is not known again
        // yet: never more than one packet beyond what is really here.)
        continuous = std::min (continuous, avail + packet);
        if (avail < static_cast<double> (numFrames) * nominalRatio + margin || continuous < wanted)
        {
            renderFadeToSilence (dest, numDestChannels, numFrames, addToDest);
            fillMsStat.store (static_cast<float> (toMs (avail)), std::memory_order_relaxed);
            return false;
        }
        takeVerdict (packet); // may widen the margin: what is missing for that is won at kMaxSlew
        wanted = lockedTargetFrames() + grownFrames + extraWanted;
        const auto excess = static_cast<size_t> (std::max (0.0, continuous - wanted));
        ring.skip (excess * ch);
        consumedFrames += static_cast<int64_t> (excess);
        avail -= static_cast<double> (excess);
        continuous -= static_cast<double> (excess);
        offsetNow = std::min (grownFrames + extraWanted, continuous - lockedTargetFrames());
        lockedError = 0.0;
        startStreaming (avail);
    }
    if (! streamingState)
    {
        if (avail < target)
        {
            renderFadeToSilence (dest, numDestChannels, numFrames, addToDest);
            fillMsStat.store (static_cast<float> (1000.0 * avail / producerRate), std::memory_order_relaxed);
            return false;
        }
        takeVerdict (packet);

        // Packetised delivery: priming completes right after a producer packet
        // arrived, i.e. at the PEAK of the fill sawtooth, overshooting the
        // target by up to one packet. The loop regulates the AVERAGE fill
        // (~ peak - burst / 2), so:
        //  * drop the oldest frames above target + burst / 2 (the stream fades
        //    in from silence here, so this is inaudible and trims latency);
        //  * seed the fill smoother with the average, not the peak.
        // Seeding with the peak made every (re)prime start with a positive
        // error that the 1.5 s smoother never saw drain away, so a producer
        // slower than the correction range wound the integrator up in the
        // WRONG direction (consume faster) and underran ~4x more often.
        const double halfBurst = 0.5 * static_cast<double> (burstEstimate.load (std::memory_order_relaxed));
        if (const double excessFrames = avail - (target + halfBurst); excessFrames >= 1.0)
        {
            const auto excess = static_cast<size_t> (excessFrames);
            ring.skip (excess * ch);
            consumedFrames += static_cast<int64_t> (excess);
            avail -= static_cast<double> (excess);
        }
        startStreaming (std::max (0.0, avail - halfBurst));
    }

    // ---- 3. PI controller on the smoothed fill level ------------------------
    const double dt = static_cast<double> (numFrames) / consumerRate;
    const double alpha = 1.0 - std::exp (-dt / kFillSmoothingSeconds);
    smoothedFill += alpha * (avail - smoothedFill);
    double correction = 0.0;
    if (lockedState)
    {
        correction = regulateLocked (continuous, numFrames);
        // STEP: too much of it is skipped (never what this block and the margin need).
        const double most = avail - static_cast<double> (numFrames) * nominalRatio * (1.0 + kMaxCorrection) - marginFrames();
        const auto cut = static_cast<size_t> (std::max (0.0, std::min (steppedFrames, most)));
        if (steppedFrames > maxStepFrames() && spliceFrames == 0 && skipAhead (cut, numFrames))
        {
            const auto frames = static_cast<double> (cut);
            consumedFrames += static_cast<int64_t> (cut);
            avail -= frames;
            smoothedFill -= frames;
            offsetNow -= frames;
            steppedFrames -= frames;
            overflows.fetch_add (1, std::memory_order_relaxed);
            overflowDrops.fetch_add (cut, std::memory_order_relaxed);
            skipsStat.fetch_add (1, std::memory_order_relaxed);
        }
    }
    else
    {
        const double ahead = slewOffset (numFrames);
        const double errorSeconds = (smoothedFill - (levelTarget + offsetNow)) / producerRate;
        integral = std::clamp (integral + errorSeconds * dt, -kMaxCorrection / kKi, kMaxCorrection / kKi);
        correction = std::clamp (kKp * errorSeconds + kKi * integral + ahead, -kMaxCorrection, kMaxCorrection);
    }
    const auto step = static_cast<uint64_t> (std::llround (nominalRatio * (1.0 + correction) * static_cast<double> (kPhaseOne)));

    fillMsStat.store (static_cast<float> (1000.0 * smoothedFill / producerRate), std::memory_order_relaxed);
    correctionPpmStat.store (static_cast<float> (correction * 1.0e6), std::memory_order_relaxed);

    // ---- 4. Exactly how many producer frames this block consumes ------------
    const uint64_t endPhase = phase + step * static_cast<uint64_t> (numFrames);
    const auto needed = static_cast<size_t> (endPhase >> 32);

    if (static_cast<double> (needed) > avail || needed * ch > staging.size())
    {
        noteLevels (avail, 0.0);
        spliceFrames = 0;
        // Underrun: fade out from the last output value, then re-prime.
        renderFadeToSilence (dest, numDestChannels, numFrames, addToDest);
        if (pausesAllowed && nowNs != 0)
        {
            dryAwaitingVerdict = true;
            dryArrivalNs = seenClock.arrivalNs;
            dryFrames = seenClock.frames;
            afterDryNs = 0.0;
            // 2 ms more than there was. Less than the margin is there while
            // the delay still comes back after a pause: that asks for nothing.
            dryWanted = std::min (grownFrames, offsetNow - extraWanted) + 0.002 * producerRate;
        }
        else
        {
            underruns.fetch_add (1, std::memory_order_relaxed);
            if (lockedState)
                grownFrames = std::min (0.001 * kMaxGrownMs * producerRate, grownFrames + 0.002 * producerRate);
        }
        streamingState = false;
        offsetNow = extraWanted + grownFrames;
        streamingStat.store (false, std::memory_order_relaxed);
        return false;
    }

    const double left = avail - static_cast<double> (needed);
    noteLevels (avail, left);
    ring.pop (staging.data(), needed * ch);
    consumedFrames += static_cast<int64_t> (needed);
    if (lockedState)
    {
        // A near miss widens the margin by what was missing; an hour gives a millisecond back.
        const double nearMiss = 0.001 * kNearMissMs * producerRate;
        const double wanted = std::min (0.001 * kMaxGrownMs * producerRate, offsetNow - extraWanted + (nearMiss - left));
        if (left < nearMiss && lockedSeconds > 1.0)
        {
            if (! pausesAllowed)
                grownFrames = std::max (grownFrames, wanted);
            else if (wanted > grownFrames)
                watchRhythm (false, wanted);
        }
        else
            grownFrames = std::max (0.0, grownFrames - 0.001 * kGiveBackMsPerHour * producerRate * dt / 3600.0);
    }

    // ---- 5. Band-limited interpolation (Kernel, docs/11 E50) ----------------
    struct Output
    {
        DriftCompensatedFifo& fifo;
        float* const* dest;
        int numDestChannels;
        bool add;
        float fadeStep;
        float gain = 1.0f, tailGain = 0.0f;

        void beginFrame (int i) noexcept
        {
            gain = 1.0f;
            tailGain = 0.0f;
            if (fifo.fadeInRemaining > 0)
            {
                gain = 1.0f - static_cast<float> (fifo.fadeInRemaining) * fadeStep;
                --fifo.fadeInRemaining;
            }
            if (i < fifo.spliceFrames) // skipAhead(): two places in the sound, at equal power
            {
                const float x = 0.5f * static_cast<float> (flub::kPi) * (static_cast<float> (i) + 0.5f) / static_cast<float> (fifo.spliceFrames);
                gain *= std::sin (x);
                tailGain = std::cos (x);
            }
        }
        void sample (int i, int c, float y) noexcept
        {
            const auto channel = static_cast<size_t> (c);
            y *= gain;
            if (tailGain != 0.0f)
                y += tailGain * fifo.spliceTail[channel * static_cast<size_t> (fifo.fadeLength) + static_cast<size_t> (i)];
            fifo.lastOut[channel] = y;
            if (c < numDestChannels && dest[c] != nullptr)
            {
                if (add)
                    dest[c][i] += y;
                else
                    dest[c][i] = y;
            }
        }
    };
    interpolate (staging.data(), numFrames, step, Output { *this, dest, numDestChannels, addToDest, 1.0f / static_cast<float> (fadeLength) });
    spliceFrames = 0;
    lastStep = step;

    if (! addToDest)
        for (int c = channels; c < numDestChannels; ++c)
            if (dest[c] != nullptr)
                std::memset (dest[c], 0, sizeof (float) * static_cast<size_t> (numFrames));

    return true;
}

DriftCompensatedFifo::Stats DriftCompensatedFifo::getStats() const noexcept
{
    Stats s;
    s.underruns = underruns.load (std::memory_order_relaxed) + undecidedStat.load (std::memory_order_relaxed);
    s.overflows = overflows.load (std::memory_order_relaxed);
    s.droppedFrames = overflowDrops.load (std::memory_order_relaxed) + ringFullDrops.load (std::memory_order_relaxed);
    s.framesPushed = framesPushed.load (std::memory_order_relaxed);
    s.corruptSamples = corruptSamples.load (std::memory_order_relaxed);
    s.fillMs = fillMsStat.load (std::memory_order_relaxed);
    s.targetMs = targetMsStat.load (std::memory_order_relaxed);
    s.correctionPpm = correctionPpmStat.load (std::memory_order_relaxed);
    s.resamplerDelayMs = static_cast<float> (1000.0 * fixedDelayFrames() / producerRate);
    s.streaming = streamingStat.load (std::memory_order_relaxed);
    s.lowestMs = lowestMsStat.load (std::memory_order_relaxed);
    s.highestMs = highestMsStat.load (std::memory_order_relaxed);
    s.locked = lockedStat.load (std::memory_order_relaxed);
    s.waitMs = waitMsStat.load (std::memory_order_relaxed);
    s.marginMs = marginMsStat.load (std::memory_order_relaxed);
    s.arrivalJitterMs = static_cast<float> (1.0e-6 * clockJitter.load (std::memory_order_relaxed));
    if (const double ns = clockNsPerFrame.load (std::memory_order_relaxed); ns > 0.0)
        s.producerPpm = static_cast<float> (1.0e6 * (1.0e9 / (producerRate * ns) - 1.0));
    s.pauses = pausesStat.load (std::memory_order_relaxed);
    s.skips = skipsStat.load (std::memory_order_relaxed);
    return s;
}
} // namespace flub::app
