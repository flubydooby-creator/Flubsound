#include "flub/engine/LoopPlayer.h"

#include "flub/common/Math.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstring>

namespace flub
{
namespace
{
/** A raised cosine from 0 to 1 whose reverse is its complement. */
std::vector<float> raisedCosine (int length)
{
    std::vector<float> w (static_cast<size_t> (std::max (1, length)));
    for (size_t k = 0; k < w.size(); ++k)
        w[k] = static_cast<float> (0.5 - 0.5 * std::cos (kPi * (static_cast<double> (k) + 0.5) / static_cast<double> (w.size())));
    return w;
}
constexpr uint32_t kIndexBits = 4;
} // namespace

bool LoopPlayer::prepare (std::shared_ptr<const LoopSet> set, int maxBlockSize)
{
    phase = Phase::Done;
    finished.store (true, std::memory_order_release);
    loops.reset();
    if (set == nullptr || set->loops.empty() || set->loops.size() > static_cast<size_t> (kMaxLoops) || ! (set->sampleRate > 0.0) || maxBlockSize <= 0)
        return false;

    const auto samples = [rate = set->sampleRate] (float ms) { return static_cast<int> (std::lround (static_cast<double> (ms) * 0.001 * rate)); };
    const int half = std::max (1, samples (kSwitchMs) / 2);
    for (const auto& loop : set->loops)
        if (loop.getNumChannels() != 2 || loop.getNumSamples() != set->length || set->length < 2 * half)
            return false;

    loops = std::move (set);
    switchIn = raisedCosine (half);
    liveIn = raisedCosine (samples (kLiveFadeMs));
    gapSamples = std::max (1, samples (kGapMs));
    maxBlock = maxBlockSize;
    out.setSize (3, maxBlock);

    phase = Phase::LiveOut;
    phasePos = pos = 0;
    current = target = -1;
    taken = 0;
    request.store (0, std::memory_order_relaxed);
    finishRequest.store (false, std::memory_order_relaxed);
    playing.store (-1, std::memory_order_relaxed);
    position.store (0, std::memory_order_relaxed);
    switches.store (0, std::memory_order_relaxed);
    finished.store (false, std::memory_order_release);
    return true;
}

void LoopPlayer::select (int index) noexcept FLUB_NONBLOCKING
{
    if (loops == nullptr || index < 0 || index >= static_cast<int> (loops->loops.size()))
        return;
    // One control thread: a relaxed read of its own last request is enough.
    const uint32_t count = (request.load (std::memory_order_relaxed) >> kIndexBits) + 1;
    request.store ((count << kIndexBits) | static_cast<uint32_t> (index + 1), std::memory_order_release);
}

bool LoopPlayer::takeRequest() noexcept FLUB_NONBLOCKING
{
    const uint32_t r = request.load (std::memory_order_acquire);
    if (r == taken)
        return false;
    taken = r;
    target = static_cast<int> (r & ((1u << kIndexBits) - 1u)) - 1;
    return target >= 0;
}

void LoopPlayer::begin (Phase next) noexcept FLUB_NONBLOCKING
{
    phase = next;
    phasePos = 0;
    if (next == Phase::FadeIn)
    {
        current = target;
        playing.store (current, std::memory_order_relaxed);
    }
    else if (next == Phase::Gap)
    {
        current = -1;
        playing.store (-1, std::memory_order_relaxed);
    }
    else if (next == Phase::Done)
    {
        finished.store (true, std::memory_order_release);
    }
}

void LoopPlayer::process (int numSamples) noexcept FLUB_NONBLOCKING
{
    const int n = std::min (numSamples, maxBlock);
    float* const l = out.channel (0);
    float* const r = out.channel (1);
    float* const live = out.channel (2);
    const bool finishing = finishRequest.load (std::memory_order_acquire);
    const int half = static_cast<int> (switchIn.size()), liveFade = static_cast<int> (liveIn.size());

    for (int i = 0; i < n;)
    {
        // What the control thread asked for, at the points where it can be taken.
        if (phase == Phase::Steady)
        {
            if (finishing)
                begin (Phase::FadeOut);
            else if (takeRequest())
            {
                switches.fetch_add (1, std::memory_order_relaxed);
                begin (Phase::FadeOut);
            }
        }
        else if (phase == Phase::Idle)
        {
            if (finishing)
                begin (Phase::LiveIn);
            else if (takeRequest())
            {
                switches.fetch_add (1, std::memory_order_relaxed);
                begin (Phase::FadeIn);
            }
        }

        // The run of samples up to the end of the phase, the block or the loop.
        int run = n - i;
        switch (phase)
        {
            case Phase::LiveOut: case Phase::LiveIn: run = std::min (run, liveFade - phasePos); break;
            case Phase::Gap: run = std::min (run, gapSamples - phasePos); break;
            case Phase::FadeOut: case Phase::FadeIn: run = std::min (run, half - phasePos); break;
            case Phase::Idle: case Phase::Steady: case Phase::Done: break;
        }

        if (phase == Phase::Steady || phase == Phase::FadeOut || phase == Phase::FadeIn)
        {
            run = std::min (run, loops->length - pos);
            const auto& loop = loops->loops[static_cast<size_t> (current)];
            const float* srcL = loop.channel (0) + pos;
            const float* srcR = loop.channel (1) + pos;
            if (phase == Phase::Steady)
            {
                std::memcpy (l + i, srcL, sizeof (float) * static_cast<size_t> (run));
                std::memcpy (r + i, srcR, sizeof (float) * static_cast<size_t> (run));
            }
            else
            {
                for (int k = 0; k < run; ++k)
                {
                    const int at = phase == Phase::FadeIn ? phasePos + k : half - 1 - (phasePos + k);
                    const float g = switchIn[static_cast<size_t> (at)];
                    l[i + k] = g * srcL[k];
                    r[i + k] = g * srcR[k];
                }
            }
            std::fill (live + i, live + i + run, 0.0f);
            pos = pos + run == loops->length ? 0 : pos + run;
        }
        else
        {
            std::fill (l + i, l + i + run, 0.0f);
            std::fill (r + i, r + i + run, 0.0f);
            if (phase == Phase::LiveOut || phase == Phase::LiveIn)
                for (int k = 0; k < run; ++k)
                    live[i + k] = liveIn[static_cast<size_t> (phase == Phase::LiveIn ? phasePos + k : liveFade - 1 - (phasePos + k))];
            else
                std::fill (live + i, live + i + run, phase == Phase::Done ? 1.0f : 0.0f);
        }
        i += run;
        phasePos += run;

        switch (phase)
        {
            case Phase::LiveOut:
                if (phasePos == liveFade)
                    begin (Phase::Gap);
                break;
            case Phase::Gap:
                if (phasePos == gapSamples)
                    begin (Phase::Idle);
                break;
            case Phase::FadeOut:
                if (phasePos == half)
                {
                    if (finishRequest.load (std::memory_order_acquire))
                    {
                        begin (Phase::Gap);
                    }
                    else
                    {
                        // A press during the fade-out joins this switch: the last one wins.
                        takeRequest();
                        begin (Phase::FadeIn);
                    }
                }
                break;
            case Phase::FadeIn:
                if (phasePos == half)
                    begin (Phase::Steady);
                break;
            case Phase::LiveIn:
                if (phasePos == liveFade)
                    begin (Phase::Done);
                break;
            case Phase::Idle: case Phase::Steady: case Phase::Done: break;
        }
    }
    position.store (pos, std::memory_order_relaxed);
}
} // namespace flub
