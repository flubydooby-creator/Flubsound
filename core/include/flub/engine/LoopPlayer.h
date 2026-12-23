// Flubsound Pro - plays one of several equally long loops from memory in
// place of a live strip (docs/13 S14, the blind test and the preset rating).
//
// All loops share one play position, so changing between them is sample
// synchronous: loop B continues at the sample loop A would have played next.
// Every select() runs the same envelope over kSwitchMs, whatever is chosen:
// the playing loop fades out to silence over the first half, the chosen one
// fades in over the second (raised cosine). Selecting the loop that already
// plays does exactly that too. So a listener who presses X hears the same
// short dip whether X is the side that was playing or the other one: the
// change itself says nothing. (A plain crossfade would: a loop crossfaded
// with itself does not change at all, while two different loops partly
// cancel for its length.)
//
//   live strip  ----\                                      /----
//   gap              \____                            ____/
//   loop                  /----\/----\/---- ... -----\
//                       select  select  select     finish()
//
// The live strip fades out over kLiveFadeMs when the player starts, nothing
// plays for kGapMs (the host glides the strip's gain to the test's level
// there), then the chosen loop fades in at its first sample. finish() does
// the reverse and ends in isFinished(), after which the live strip passes
// untouched, bit for bit.
//
// Real-time rules: prepare() allocates (control thread, before the audio
// thread gets the player). select(), finish() and the readings are atomics,
// for any one control thread and any reader. process() runs on the audio
// thread, once per block, whatever the number of loops: it renders into its
// own buffers, which the mixer then puts in place of the strip's output
// (MixEngine::setStripReplacement). The loops are shared and read only.
#pragma once

#include "flub/common/AudioBlock.h"
#include "flub/common/Realtime.h"

#include <atomic>
#include <cstdint>
#include <memory>
#include <vector>

namespace flub
{
/** Stereo loops of one length and rate, played from memory (read only once built). */
struct LoopSet
{
    std::vector<AudioBuffer> loops; // each 2 channels x length
    int length = 0;                 // frames; the last sample is followed by the first
    double sampleRate = 48000.0;
};

class LoopPlayer
{
public:
    static constexpr int kMaxLoops = 8;
    static constexpr float kSwitchMs = 5.0f;    // out and in, half each
    static constexpr float kLiveFadeMs = 10.0f; // the live strip out / in
    static constexpr float kGapMs = 40.0f;      // silence between the live strip and the loops

    /** Non-RT, before the player reaches the audio thread. False (and the
        player stays finished) for an empty set, more than kMaxLoops loops, or
        loops that are not all stereo of `length` >= one switch. */
    bool prepare (std::shared_ptr<const LoopSet> set, int maxBlockSize);

    /** Control thread: play loop `index` (out of range: ignored). Every call
        is one full switch; calls closer together than the switch in progress
        are taken when it ends, the last one winning. */
    void select (int index) noexcept FLUB_NONBLOCKING;
    /** Control thread: fade the loop out and the live strip back in. Final. */
    void finish() noexcept FLUB_NONBLOCKING { finishRequest.store (true, std::memory_order_release); }

    /** Audio thread: renders the next `n` samples (<= maxBlockSize; more is
        cut) into sound() and liveGain(). Not to be called once finished. */
    void process (int n) noexcept FLUB_NONBLOCKING;
    /** What process() rendered: the loop, and the gain of the strip's own output. */
    const float* sound (int channel) const noexcept { return out.channel (channel); }
    const float* liveGain() const noexcept { return out.channel (2); }

    /** The live strip is back at unity and the loops are silent for good. */
    bool isFinished() const noexcept { return finished.load (std::memory_order_acquire); }
    /** The loop being heard (after its fade-in began), or -1. Any thread. */
    int getPlaying() const noexcept { return playing.load (std::memory_order_relaxed); }
    /** Switches begun since prepare(), the first fade-in included. Any thread. */
    uint32_t getSwitchCount() const noexcept { return switches.load (std::memory_order_relaxed); }
    /** The shared play position (frames). Any thread. */
    int getPosition() const noexcept { return position.load (std::memory_order_relaxed); }
    int getMaxBlockSize() const noexcept { return maxBlock; }
    const LoopSet* getLoops() const noexcept { return loops.get(); }

private:
    enum class Phase
    {
        LiveOut, // the live strip fades out
        Gap,     // silence, then the first loop (or, finishing, the live strip)
        Idle,    // silence, waiting for a select()
        Steady,  // a loop plays
        FadeOut, // first half of a switch (or the end of the last loop)
        FadeIn,  // second half
        LiveIn,  // the live strip fades back in
        Done
    };
    bool takeRequest() noexcept FLUB_NONBLOCKING;
    void begin (Phase next) noexcept FLUB_NONBLOCKING;

    std::shared_ptr<const LoopSet> loops;
    AudioBuffer out;                       // left, right, the live strip's gain
    std::vector<float> switchIn, liveIn;   // raised cosines, rising; their reverse falls
    int maxBlock = 0, gapSamples = 0;
    Phase phase = Phase::Done;
    int phasePos = 0, current = -1, target = -1, pos = 0;
    uint32_t taken = 0;                    // the last request the audio thread took

    std::atomic<uint32_t> request { 0 };   // count << 4 | (loop + 1)
    std::atomic<bool> finishRequest { false }, finished { true };
    std::atomic<int> playing { -1 }, position { 0 };
    std::atomic<uint32_t> switches { 0 };
};
} // namespace flub
