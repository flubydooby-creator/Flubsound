#include "CaptureLanes.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>

namespace flub::app
{
namespace
{
constexpr double kQuietPower = 1.0e-7;  // -70 dBFS: under this there is nothing to compare
constexpr double kStrayPower = 1.0e-8;  // -80 dBFS: a difference under this is none
constexpr double kDeadNs = 100.0e6;     // a stream without a packet for this long has stopped

int powerOfTwoFor (double frames)
{
    int n = 1024;
    while (n < frames)
        n <<= 1;
    return n;
}
} // namespace

// =============================================================================
void CaptureLanes::History::prepare (int numChannels, int minFrames)
{
    channels = std::max (1, numChannels);
    const int n = powerOfTwoFor (minFrames);
    mask = n - 1;
    data = std::vector<std::atomic<float>> (static_cast<size_t> (n) * static_cast<size_t> (channels));
    written.store (0, std::memory_order_relaxed);
    arrival.store (0, std::memory_order_relaxed);
}

void CaptureLanes::History::write (const float* interleaved, int frames, int sourceChannels, uint64_t arrivalNs) noexcept
{
    if (data.empty() || frames <= 0 || interleaved == nullptr)
        return;
    const int64_t at = written.load (std::memory_order_relaxed);
    const int shared = std::min (channels, sourceChannels);
    for (int i = 0; i < frames; ++i)
    {
        auto* d = data.data() + static_cast<size_t> ((at + i) & mask) * static_cast<size_t> (channels);
        const float* s = interleaved + static_cast<size_t> (i) * static_cast<size_t> (sourceChannels);
        for (int c = 0; c < shared; ++c)
            d[c].store (s[c], std::memory_order_relaxed);
        for (int c = shared; c < channels; ++c)
            d[c].store (0.0f, std::memory_order_relaxed);
    }
    arrival.store (arrivalNs, std::memory_order_release);
    written.store (at + frames, std::memory_order_release);
}

bool CaptureLanes::History::read (int64_t first, int n, float* dest) const noexcept
{
    const int64_t newest = written.load (std::memory_order_acquire);
    if (first < 0 || first + n > newest || first < newest - capacity())
        return false;
    for (int i = 0; i < n; ++i)
    {
        const auto* s = data.data() + static_cast<size_t> ((first + i) & mask) * static_cast<size_t> (channels);
        for (int c = 0; c < channels; ++c)
            dest[static_cast<size_t> (c) * static_cast<size_t> (n) + static_cast<size_t> (i)] = s[c].load (std::memory_order_relaxed);
    }
    // One more packet may be being written over the oldest frames now.
    std::atomic_thread_fence (std::memory_order_acquire);
    return first >= written.load (std::memory_order_relaxed) - capacity() + capacity() / 8;
}

// =============================================================================
void CaptureLanes::prepare (int channels, double producerRate, double outputRate, int consumerBlock, bool withEndpoint)
{
    consumerRate = outputRate > 0.0 ? outputRate : 48000.0;
    process.prepare (channels, producerRate, consumerRate, consumerBlock);
    process.allowPauses (true);
    rate = process.getProducerSampleRate();
    dual = withEndpoint;
    enabled.store (false, std::memory_order_relaxed);
    heardEndpoint.store (false, std::memory_order_relaxed);
    offerGeneration.store (0, std::memory_order_relaxed);
    lagStat.store (-1.0f, std::memory_order_relaxed);
    offerCount.store (0, std::memory_order_relaxed);
    endCount.store (0, std::memory_order_relaxed);
    onEndpoint = false;
    fadeRemaining = 0;
    fadeFrames = std::max (16, static_cast<int> (std::lround (0.001 * kFadeMs * consumerRate)));
    phase = Phase::Looking;
    comparedTo = 0;
    differentSeconds = 0.0;
    restSeconds = kRestSeconds;
    restUntilNs = lastLookNs = offeredSinceNs = 0;
    if (! dual)
        return;

    const int numChannels = process.getNumChannels();
    endpoint.prepare (numChannels, producerRate, consumerRate, consumerBlock);
    endpoint.allowPauses (true);
    spread = powerOfTwoFor (0.001 * (kLeadMs + kMostLagMs) * rate);
    window = spread;
    processPast.prepare (numChannels, window + spread + static_cast<int> (0.15 * rate));
    endpointPast.prepare (numChannels, window + spread + static_cast<int> (0.15 * rate));
    fft.prepare (window + spread);
    specA.assign (static_cast<size_t> (window + spread), {});
    specB.assign (static_cast<size_t> (window + spread), {});
    const auto all = static_cast<size_t> (window + spread) * static_cast<size_t> (numChannels);
    readA.assign (all, 0.0f);
    readB.assign (all, 0.0f);
    mixA.assign (static_cast<size_t> (window + spread), 0.0f);
    mixB.assign (static_cast<size_t> (window + spread), 0.0f);
    energyB.assign (static_cast<size_t> (window + spread) + 1, 0.0);
    scratchFrames = std::max (1, consumerBlock);
    scratch.assign (static_cast<size_t> (scratchFrames) * static_cast<size_t> (numChannels) * 2, 0.0f);
}

void CaptureLanes::setConsumerFormat (double outputRate, int consumerBlock)
{
    consumerRate = outputRate > 0.0 ? outputRate : 48000.0;
    process.setConsumerFormat (consumerRate, consumerBlock);
    onEndpoint = false;
    fadeRemaining = 0;
    fadeFrames = std::max (16, static_cast<int> (std::lround (0.001 * kFadeMs * consumerRate)));
    heardEndpoint.store (false, std::memory_order_relaxed);
    if (! dual)
        return;
    endpoint.setConsumerFormat (consumerRate, consumerBlock);
    scratchFrames = std::max (1, consumerBlock);
    scratch.assign (static_cast<size_t> (scratchFrames) * static_cast<size_t> (process.getNumChannels()) * 2, 0.0f);
}

void CaptureLanes::resetLevelRange() noexcept
{
    process.resetLevelRange();
    if (dual)
        endpoint.resetLevelRange();
}

void CaptureLanes::enableEndpoint (bool on) noexcept
{
    enabled.store (on && dual, std::memory_order_seq_cst);
}

void CaptureLanes::pushProcess (const float* interleaved, int frames, int channels, uint64_t arrivalNs) noexcept FLUB_NONBLOCKING
{
    const int accepted = process.push (interleaved, frames, channels, arrivalNs);
    if (dual) // the same frames as the FIFO counts, whatever it had no room for
        processPast.write (interleaved, accepted, channels, arrivalNs);
}

void CaptureLanes::pushEndpoint (const float* interleaved, int frames, int channels, uint64_t arrivalNs) noexcept FLUB_NONBLOCKING
{
    if (! dual)
        return;
    const int accepted = endpoint.push (interleaved, frames, channels, arrivalNs);
    endpointPast.write (interleaved, accepted, channels, arrivalNs);
}

// =============================================================================
// Audio thread
// =============================================================================
void CaptureLanes::setExtraDelay (double frames) noexcept FLUB_NONBLOCKING
{
    process.setExtraDelay (frames);
    if (dual)
        endpoint.setExtraDelay (frames);
}

void CaptureLanes::shiftDelay (double frames) noexcept FLUB_NONBLOCKING
{
    process.shiftDelay (frames);
    if (onEndpoint)
        endpoint.shiftDelay (frames);
}

bool CaptureLanes::pull (float* const* dest, int destChannels, int frames, bool addToDest, uint64_t nowNs) noexcept FLUB_NONBLOCKING
{
    if (! dual)
        return process.pull (dest, destChannels, frames, addToDest, nowNs);

    const int channels = process.getNumChannels();
    destChannels = std::clamp (destChannels, 0, flub::kMaxChannels);
    if (frames > scratchFrames)
    {
        bool ok = true;
        std::array<float*, flub::kMaxChannels> offset {};
        for (int pos = 0; pos < frames; pos += scratchFrames)
        {
            for (int c = 0; c < destChannels; ++c)
                offset[static_cast<size_t> (c)] = dest[c] != nullptr ? dest[c] + pos : nullptr;
            ok = pull (offset.data(), destChannels, std::min (scratchFrames, frames - pos), addToDest,
                       nowNs != 0 ? nowNs + static_cast<uint64_t> (1.0e9 * pos / consumerRate) : 0) && ok;
        }
        return ok;
    }

    int64_t difference = 0;
    const bool wanted = enabled.load (std::memory_order_seq_cst) && readOffer (difference);
    if (wanted && ! onEndpoint && fadeRemaining <= 0 && process.isStreaming() && endpoint.startAligned (process, difference, nowNs))
    {
        onEndpoint = true;
        fadeRemaining = fadeFrames;
    }
    else if (! wanted && onEndpoint)
    {
        // The other way in the middle of a crossfade starts from where that one is.
        onEndpoint = false;
        fadeRemaining = fadeFrames - std::max (0, fadeRemaining);
        fadeRemaining = std::max (fadeRemaining, 1);
    }

    std::array<float*, flub::kMaxChannels> a {}, b {};
    for (int c = 0; c < channels; ++c)
    {
        a[static_cast<size_t> (c)] = scratch.data() + static_cast<size_t> (c) * static_cast<size_t> (scratchFrames);
        b[static_cast<size_t> (c)] = a[static_cast<size_t> (c)] + static_cast<size_t> (channels) * static_cast<size_t> (scratchFrames);
    }

    bool ok = false;
    if (fadeRemaining > 0)
    {
        const bool okProcess = process.pull (a.data(), channels, frames, false, nowNs);
        const bool okEndpoint = endpoint.pull (b.data(), channels, frames, false, nowNs);
        ok = onEndpoint ? okEndpoint : okProcess;
        const float step = 1.0f / static_cast<float> (fadeFrames);
        for (int c = 0; c < destChannels; ++c)
        {
            float* d = dest[c];
            if (d == nullptr)
                continue;
            if (c >= channels)
            {
                if (! addToDest)
                    std::memset (d, 0, sizeof (float) * static_cast<size_t> (frames));
                continue;
            }
            const float* p = a[static_cast<size_t> (c)];
            const float* e = b[static_cast<size_t> (c)];
            for (int i = 0; i < frames; ++i)
            {
                const float left = step * static_cast<float> (std::max (0, fadeRemaining - i)); // of the lane that goes
                const float g = onEndpoint ? 1.0f - left : left;                                // the endpoint's gain
                const float y = p[i] + g * (e[i] - p[i]);
                d[i] = addToDest ? d[i] + y : y;
            }
        }
        fadeRemaining -= frames;
        if (fadeRemaining <= 0 && ! onEndpoint)
            endpoint.restart();
    }
    else if (onEndpoint)
    {
        ok = endpoint.pull (dest, destChannels, frames, addToDest, nowNs);
        process.pull (a.data(), channels, frames, false, nowNs); // ready to take over
    }
    else
    {
        ok = process.pull (dest, destChannels, frames, addToDest, nowNs);
        endpoint.hold (static_cast<int> (0.001 * (kMostLagMs + 100.0) * rate));
    }
    heardEndpoint.store (onEndpoint, std::memory_order_relaxed);
    return ok;
}

CaptureLanes::State CaptureLanes::getState() const noexcept
{
    State s;
    s.enabled = enabled.load (std::memory_order_relaxed);
    s.offered = (offerGeneration.load (std::memory_order_relaxed) & 1u) != 0;
    s.onEndpoint = heardEndpoint.load (std::memory_order_relaxed);
    s.lagMs = lagStat.load (std::memory_order_relaxed);
    s.offers = offerCount.load (std::memory_order_relaxed);
    s.ended = endCount.load (std::memory_order_relaxed);
    s.stats = s.onEndpoint ? endpoint.getStats() : process.getStats();
    return s;
}

// =============================================================================
// The offer (one writer: the checking thread; the audio thread reads)
// =============================================================================
void CaptureLanes::offer (int64_t difference) noexcept
{
    const uint32_t g = offerGeneration.load (std::memory_order_relaxed);
    if ((g & 1u) != 0) // a new lag for a running offer: the lane that plays needs none
    {
        offerDifference.store (difference, std::memory_order_relaxed);
        return;
    }
    offerDifference.store (difference, std::memory_order_relaxed);
    offerGeneration.store (g + 1, std::memory_order_release);
    offerCount.fetch_add (1, std::memory_order_relaxed);
}

void CaptureLanes::withdraw() noexcept
{
    const uint32_t g = offerGeneration.load (std::memory_order_relaxed);
    if ((g & 1u) != 0)
        offerGeneration.store (g + 1, std::memory_order_release);
}

bool CaptureLanes::readOffer (int64_t& difference) const noexcept
{
    if ((offerGeneration.load (std::memory_order_acquire) & 1u) == 0)
        return false;
    difference = offerDifference.load (std::memory_order_relaxed);
    return true;
}

// =============================================================================
// The checking thread
// =============================================================================
void CaptureLanes::measureLag (int64_t difference) noexcept
{
    // When the process lane's newest frame came, against when the endpoint's
    // same frame did.
    const double process1 = static_cast<double> (processPast.lastArrivalNs()), endpoint1 = static_cast<double> (endpointPast.lastArrivalNs());
    const double ahead = seconds (static_cast<double> (processPast.end() - endpointPast.end() - difference));
    const auto lag = static_cast<float> (1.0e-6 * (process1 - endpoint1) - 1000.0 * ahead);
    const float before = lagStat.load (std::memory_order_relaxed);
    // (A packet in between makes one reading 10 ms off: averaged.)
    lagStat.store (before < 0.0f || std::abs (lag - before) > 15.0f ? std::max (0.0f, lag) : before + 0.05f * (lag - before),
                   std::memory_order_relaxed);
}

CaptureLanes::Verdict CaptureLanes::compare (int64_t first, int n, int64_t difference, double& residualDb)
{
    residualDb = 0.0;
    const int channels = process.getNumChannels();
    if (n <= 0 || ! processPast.read (first, n, readA.data()) || ! endpointPast.read (first - difference, n, readB.data()))
        return Verdict::Nothing;
    bool sound = false, different = false;
    double worst = 0.0;
    double powerAll = 0.0;
    for (int c = 0; c < channels; ++c)
    {
        double power = 0.0, off = 0.0;
        const float* a = readA.data() + static_cast<size_t> (c) * static_cast<size_t> (n);
        const float* b = readB.data() + static_cast<size_t> (c) * static_cast<size_t> (n);
        for (int i = 0; i < n; ++i)
        {
            const double x = a[i], y = b[i];
            power += x * x;
            off += (x - y) * (x - y);
        }
        power /= n;
        off /= n;
        powerAll = std::max (powerAll, power);
        worst = std::max (worst, off);
    }
    sound = powerAll > kQuietPower;
    residualDb = 10.0 * std::log10 (std::max (1.0e-20, worst) / std::max (powerAll, kQuietPower));
    different = worst > kStrayPower && residualDb > kDifferentDb;
    if (different)
        return Verdict::Different;
    return sound && (residualDb <= kEqualDb || worst <= kStrayPower) ? Verdict::Equal : Verdict::Nothing;
}

bool CaptureLanes::findDifference (uint64_t nowNs, int64_t& difference)
{
    const int channels = process.getNumChannels();
    const double processAt = static_cast<double> (processPast.lastArrivalNs()), endpointAt = static_cast<double> (endpointPast.lastArrivalNs());
    if (processAt <= 0.0 || endpointAt <= 0.0 || static_cast<double> (nowNs) - processAt > kDeadNs || static_cast<double> (nowNs) - endpointAt > kDeadNs)
        return false;

    // The process lane's window, a little back so that a lead still has data;
    // the endpoint's segment covers it at every lag.
    const int total = window + spread;
    const auto lead = static_cast<int64_t> (0.001 * kLeadMs * rate);
    const int64_t processEnd = processPast.end(), endpointEnd = endpointPast.end();
    const int64_t first = processEnd - window - 2 * lead;
    const auto sameTime = static_cast<int64_t> (std::llround (1.0e-9 * (processAt - endpointAt) * rate)) + endpointEnd - processEnd; // endpoint index - process index of frames that arrived together
    const int64_t segment = first + sameTime + lead - spread;
    if (! processPast.read (first, window, readA.data()) || ! endpointPast.read (segment, total, readB.data()))
        return false;

    double powerA = 0.0;
    for (int i = 0; i < total; ++i)
    {
        float a = 0.0f, b = 0.0f;
        for (int c = 0; c < channels; ++c)
        {
            const float weight = 1.0f - 0.07f * static_cast<float> (c); // no two channels cancel exactly
            if (i < window)
                a += weight * readA[static_cast<size_t> (c) * static_cast<size_t> (window) + static_cast<size_t> (i)];
            b += weight * readB[static_cast<size_t> (c) * static_cast<size_t> (total) + static_cast<size_t> (i)];
        }
        mixA[static_cast<size_t> (i)] = a;
        mixB[static_cast<size_t> (i)] = b;
        powerA += static_cast<double> (a) * a;
        energyB[static_cast<size_t> (i) + 1] = energyB[static_cast<size_t> (i)] + static_cast<double> (b) * b;
    }
    if (powerA / window < kQuietPower)
        return false;

    fft.forwardReal (mixA.data(), specA.data());
    fft.forwardReal (mixB.data(), specB.data());
    for (int k = 0; k <= total / 2; ++k)
        specB[static_cast<size_t> (k)] *= std::conj (specA[static_cast<size_t> (k)]);
    fft.inverseReal (specB.data(), mixB.data()); // mixB[k] = sum a[i] b[i + k]

    // The energy of a - b at every lag: zero where they are the same.
    int best = 0;
    double least = 1.0e30;
    const auto residual = [&] (int k) {
        const double eb = energyB[static_cast<size_t> (k + window)] - energyB[static_cast<size_t> (k)];
        return (powerA + eb - 2.0 * static_cast<double> (mixB[static_cast<size_t> (k)])) / powerA;
    };
    for (int k = 0; k <= spread; ++k)
        if (const double r = residual (k); r < least)
        {
            least = r;
            best = k;
        }
    if (least > 0.01)
        return false;

    // The exact sample, on every channel (the transform's own error hides it).
    int64_t exact = 0;
    double exactDb = 1.0e9, nextDb = 1.0e9;
    for (int k = std::max (0, best - 3); k <= std::min (spread, best + 3); ++k)
    {
        const int64_t d = first - (segment + k);
        double db = 0.0;
        if (compare (first, window, d, db) == Verdict::Nothing && db > kEqualDb)
            continue;
        if (db < exactDb)
        {
            nextDb = exactDb;
            exactDb = db;
            exact = d;
        }
        else
            nextDb = std::min (nextDb, db);
    }
    if (exactDb > kEqualDb || nextDb < exactDb + 10.0)
        return false;
    // A steady tone repeats itself: another lag that fits nearly as well means this one is a guess.
    const double another = std::max (0.003, 100.0 * std::pow (10.0, 0.1 * exactDb));
    for (int k = 0; k <= spread; ++k)
        if (std::abs (k - best) > 8 && residual (k) < another)
            return false;
    difference = exact;
    return true;
}

void CaptureLanes::service (uint64_t nowNs)
{
    if (! dual)
        return;
    if (! enabled.load (std::memory_order_acquire))
    {
        withdraw();
        phase = Phase::Looking;
        differentSeconds = 0.0;
        restSeconds = kRestSeconds;
        restUntilNs = 0;
        return;
    }

    const auto look = [&] (int64_t& found) {
        lastLookNs = nowNs;
        return findDifference (nowNs, found);
    };

    if (phase == Phase::Looking)
    {
        if (nowNs < restUntilNs || nowNs - lastLookNs < 200000000ull)
            return;
        if (look (candidate))
        {
            phase = Phase::Checking;
            comparedTo = processPast.end();
        }
        return;
    }

    // Both lanes' ages: how long ago the last packet came.
    const auto age = [nowNs] (const History& h) { return static_cast<double> (nowNs - std::min (nowNs, h.lastArrivalNs())); };
    const auto loud = [this] (const History& h, int n) {
        if (! h.read (h.end() - n, n, readB.data()))
            return false;
        double power = 0.0;
        for (size_t i = 0; i < static_cast<size_t> (n) * static_cast<size_t> (process.getNumChannels()); ++i)
            power = std::max (power, static_cast<double> (readB[i]) * readB[i]);
        return power > 100.0 * kStrayPower;
    };
    const auto giveUp = [&] {
        withdraw();
        endCount.fetch_add (1, std::memory_order_relaxed);
        phase = Phase::Looking;
        differentSeconds = 0.0;
        restUntilNs = nowNs + static_cast<uint64_t> (1.0e9 * restSeconds);
        restSeconds = std::min (kMaxRestSeconds, 2.0 * restSeconds);
    };

    // What is new in both: compared in one piece, at most the window's length.
    const int64_t end = std::min (processPast.end(), endpointPast.end() + candidate);
    const auto least = static_cast<int64_t> (0.03 * rate);
    if (end - comparedTo > window)
        comparedTo = end - window;
    double db = 0.0;
    Verdict verdict = Verdict::Nothing;
    int64_t length = 0;
    if (end - comparedTo >= least)
    {
        length = end - comparedTo;
        verdict = compare (comparedTo, static_cast<int> (length), candidate, db);
        comparedTo = end;
    }
    else if (phase == Phase::Offered && age (processPast) > kDeadNs && age (endpointPast) < kDeadNs)
    {
        // The app's own stream has stopped: what the device still plays is not the app's.
        if (loud (endpointPast, static_cast<int> (least)))
        {
            verdict = Verdict::Different;
            length = static_cast<int64_t> (0.001 * kServiceMs * rate);
        }
    }
    else if (phase == Phase::Offered && age (endpointPast) > kDeadNs + 1.0e6 * kMostLagMs && age (processPast) < 0.5 * kDeadNs
             && loud (processPast, static_cast<int> (least)))
    {
        giveUp(); // the device's capture has died while the app plays on
        return;
    }

    if (phase == Phase::Checking)
    {
        if (verdict == Verdict::Different)
        {
            phase = Phase::Looking;
        }
        else if (verdict == Verdict::Equal)
        {
            measureLag (candidate);
            differentSeconds = 0.0;
            offeredSinceNs = nowNs;
            phase = Phase::Offered;
            offer (candidate);
        }
        return;
    }

    // ---- Offered ------------------------------------------------------------
    if (verdict == Verdict::Equal)
    {
        measureLag (candidate);
        differentSeconds = 0.0;
        if (nowNs - offeredSinceNs > 60000000000ull)
            restSeconds = kRestSeconds; // a minute of the same sound: the next difference is a new matter
        return;
    }
    if (verdict != Verdict::Different)
        return;
    differentSeconds += seconds (static_cast<double> (length));
    if (int64_t found = 0; look (found))
    {
        if (found != candidate)
        {
            // The app went on after a pause with another lag: still the same sound.
            candidate = found;
            comparedTo = processPast.end();
            offer (candidate);
        }
        differentSeconds = 0.0;
        return;
    }
    if (differentSeconds >= 0.001 * kGraceMs)
        giveUp();
}
} // namespace flub::app
