// Flubsound Pro - the MASTER meter (docs/13 S15). See MasterMeter.h.
#include "flub/analysis/MasterMeter.h"

#include <algorithm>
#include <cmath>

namespace flub
{
namespace
{
constexpr float kGateLufs = -70.0f; // BS.1770's absolute gate: no integrated reading at or below it
} // namespace

float MasterMeter::Readings::plrDb() const noexcept
{
    if (! (integratedLufs > kGateLufs) || ! (truePeakMaxDb > kNoReading) || ! std::isfinite (truePeakMaxDb))
        return kNoPlr;
    return truePeakMaxDb - integratedLufs;
}

MasterMeter::MasterMeter()
{
    prepare (48000.0);
}

bool MasterMeter::prepare (double sampleRate)
{
    const double wanted = std::isfinite (sampleRate) && sampleRate > 0.0 ? sampleRate : 48000.0;
    if (wanted == rate)
        return false; // same rate: keep measuring
    rate = wanted;
    loudness.prepare (rate, 2);
    truePeak.prepare (2);
    resetRequested.store (false, std::memory_order_relaxed);
    resetCount.fetch_add (1, std::memory_order_relaxed);
    publish (0);
    return true;
}

void MasterMeter::requestReset() noexcept FLUB_NONBLOCKING
{
    resetRequested.store (true, std::memory_order_release);
}

void MasterMeter::process (const float* const* channels, int numChannels, int numSamples) noexcept FLUB_NONBLOCKING
{
    if (resetRequested.exchange (false, std::memory_order_acq_rel))
    {
        loudness.resetIntegrated(); // the live momentary / short-term keep running
        truePeak.reset();
        resetCount.fetch_add (1, std::memory_order_relaxed);
        publish (0);
    }
    if (channels == nullptr || numSamples <= 0)
        return;

    // The device's first two channels (the engine's stereo mix; any further
    // device channels are silent), skipping channels the device left null.
    // The meters only read: the const_cast is for AudioBlock's pointer type.
    AudioBlock block;
    block.numSamples = numSamples;
    for (int c = 0; c < numChannels && block.numChannels < 2; ++c)
        if (channels[c] != nullptr)
            block.ch[static_cast<size_t> (block.numChannels++)] = const_cast<float*> (channels[c]);
    if (block.numChannels == 0)
        return;

    loudness.process (block);
    truePeak.process (block);
    publish (block.numChannels);
}

void MasterMeter::publish (int blockChannels) noexcept FLUB_NONBLOCKING
{
    constexpr auto rl = std::memory_order_relaxed;
    momentary.store (loudness.getMomentaryLufs(), rl);
    shortTerm.store (loudness.getShortTermLufs(), rl);
    integrated.store (loudness.getIntegratedLufs(), rl);
    range.store (loudness.getLoudnessRangeLu(), rl);
    maxMomentary.store (loudness.getMaxMomentaryLufs(), rl);
    maxShortTerm.store (loudness.getMaxShortTermLufs(), rl);
    // The last block's peak: only the channels it had (0 after a reset or a prepare).
    float blockPeak = kNoReading;
    for (int c = 0; c < blockChannels; ++c)
        blockPeak = std::max (blockPeak, truePeak.getBlockDb (c));
    peak.store (blockPeak, rl);
    peakMax.store (truePeak.getMaxDbAllChannels(), rl);
    seconds.store (loudness.getMeasuredSeconds(), rl);
}

MasterMeter::Readings MasterMeter::read() const noexcept
{
    constexpr auto rl = std::memory_order_relaxed;
    Readings r;
    r.momentaryLufs = momentary.load (rl);
    r.shortTermLufs = shortTerm.load (rl);
    r.integratedLufs = integrated.load (rl);
    r.loudnessRangeLu = range.load (rl);
    r.maxMomentaryLufs = maxMomentary.load (rl);
    r.maxShortTermLufs = maxShortTerm.load (rl);
    r.truePeakDb = peak.load (rl);
    r.truePeakMaxDb = peakMax.load (rl);
    r.measuredSeconds = seconds.load (rl);
    r.resets = resetCount.load (rl);
    return r;
}
} // namespace flub
