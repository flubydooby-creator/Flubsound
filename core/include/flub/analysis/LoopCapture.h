// Flubsound Pro - a fixed-length recording of a real-time stream, for
// comparisons on a repeatable loop (docs/13 S14).
//
// The audio thread write()s each block of one strip's input as it arrives;
// a control thread waits for isComplete() and then reads the recording. Every
// frame is kept, in order, from the first write() after prepare(): the memory
// is allocated by prepare() for the whole length (unlike StreamTap, whose
// ring drops chunks when its reader stalls, and which carries two channels
// only: this one keeps a 7.1 strip's eight). A block with no channels
// (nullptr: the strip is not fed) is recorded as silence, so the recording's
// time always runs with the device's.
//
// Threads: prepare() and getAudio() on the control thread, never while a
// write() may run / before isComplete(); write() on one audio thread;
// framesWritten(), isComplete() and getPeak() from any thread.
#pragma once

#include "flub/common/AudioBlock.h"
#include "flub/common/Realtime.h"

#include <atomic>

namespace flub
{
class LoopCapture
{
public:
    /** Non-RT. Allocates `frames` frames of `channels` channels (1..kMaxChannels) and starts empty. */
    void prepare (int channels, int frames);

    /** Audio thread. Appends the block until the recording is full (what does
        not fit is ignored). `channels` nullptr, or a missing channel: silence. */
    void write (const float* const* channels, int numChannels, int numFrames) noexcept FLUB_NONBLOCKING;

    int getCapacity() const noexcept { return capacity; }
    int framesWritten() const noexcept { return written.load (std::memory_order_acquire); }
    /** Full: the audio thread writes nothing more, the recording may be read. */
    bool isComplete() const noexcept { return capacity > 0 && framesWritten() >= capacity; }
    /** The largest sample so far (absolute, linear): 0 while nothing plays. */
    float getPeak() const noexcept { return peak.load (std::memory_order_relaxed); }

    /** The recording, once isComplete(). */
    const AudioBuffer& getAudio() const noexcept { return audio; }

private:
    AudioBuffer audio;
    int capacity = 0;
    std::atomic<int> written { 0 };
    std::atomic<float> peak { 0.0f };
};
} // namespace flub
