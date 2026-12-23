#include "flub/analysis/LoopCapture.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstring>

namespace flub
{
void LoopCapture::prepare (int channels, int frames)
{
    capacity = std::max (0, frames);
    audio.setSize (std::clamp (channels, 1, kMaxChannels), capacity);
    peak.store (0.0f, std::memory_order_relaxed);
    written.store (0, std::memory_order_release);
}

void LoopCapture::write (const float* const* channels, int numChannels, int numFrames) noexcept FLUB_NONBLOCKING
{
    // Single writer: a relaxed load and a release store are enough.
    const int start = written.load (std::memory_order_relaxed);
    const int n = std::min (numFrames, capacity - start);
    if (n <= 0)
        return;

    float highest = peak.load (std::memory_order_relaxed);
    for (int c = 0; c < audio.getNumChannels(); ++c)
    {
        const float* src = channels != nullptr && c < numChannels ? channels[c] : nullptr;
        if (src == nullptr)
            continue; // the buffer is zeroed by prepare()
        float* dst = audio.channel (c) + start;
        std::memcpy (dst, src, sizeof (float) * static_cast<size_t> (n));
        for (int k = 0; k < n; ++k)
        {
            // A NaN or Inf would live on in every pass of the loop.
            if (! std::isfinite (dst[k]))
                dst[k] = 0.0f;
            highest = std::max (highest, std::abs (dst[k]));
        }
    }
    peak.store (highest, std::memory_order_relaxed);
    written.store (start + n, std::memory_order_release);
}
} // namespace flub
