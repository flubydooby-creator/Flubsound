// Flubsound Pro - the blind test's way into the audio thread (docs/13 S14).
//
// One recording of one strip's input (flub::LoopCapture) and one loop player
// in one strip's place (flub::LoopPlayer) may be live at a time. The control
// (message) thread hands them over and takes them back; the audio thread
// reads one atomic pointer each per block, and that is all a closed test
// costs. A Capture / Playback object carries its strip with it, so the audio
// thread never sees a pointer with another object's strip.
//
// Ownership: the slot keeps what it handed over alive until the audio thread
// can no longer be using it. Taking something back clears the pointer, notes
// the host's callback counter and keeps the object on a list; collect() (the
// host's 5 Hz timer, and every hand-over) frees it once the counter moved or
// no callback runs. The control thread therefore never waits, and the audio
// thread never frees anything. The counter handshake is the host's
// (AudioEngineHost::waitForAudioThreadToPass): the counter increments at the
// end of every callback, all operations seq_cst.
//
//   startCapture -> record() fills it -> stopCapture (or it is full)
//   startPlayback -> render() replaces the strip -> stopPlayback: the player
//   fades the live strip back in, then collect() takes it back
//
// interrupt() (a device stop or start, on whatever thread the device layer
// calls from, while no callback runs) ends both at once: loops made for one
// device rate never play at another. The owner sees isPlaying() /
// isCapturing() turn false.
#pragma once

#include "flub/analysis/LoopCapture.h"
#include "flub/engine/LoopPlayer.h"
#include "flub/engine/MixEngine.h"

#include <atomic>
#include <cstdint>
#include <memory>
#include <utility>
#include <vector>

namespace flub::app
{
class ListeningSlot
{
public:
    /** The host's "a callback may run" flag and its callback counter. */
    ListeningSlot (const std::atomic<bool>& callbackRunning, const std::atomic<uint64_t>& callbackCounter) noexcept
        : running (callbackRunning), counter (callbackCounter)
    {
    }

    // ---- Control (message) thread --------------------------------------
    /** Records strip `strip`'s input into `recording` (prepared for the
        strip's channel count) from the next block on; ends an earlier recording. */
    void startCapture (int strip, std::shared_ptr<flub::LoopCapture> recording)
    {
        stopCapture();
        if (recording == nullptr || strip < 0)
            return;
        capture = std::make_unique<Capture> (Capture { strip, std::move (recording) });
        liveCapture.store (capture.get(), std::memory_order_seq_cst);
    }
    void stopCapture()
    {
        liveCapture.store (nullptr, std::memory_order_seq_cst);
        if (capture != nullptr)
            retired.push_back ({ std::move (capture), nullptr, counter.load (std::memory_order_seq_cst) });
        collect();
    }
    bool isCapturing() const noexcept { return liveCapture.load (std::memory_order_acquire) != nullptr; }

    /** Plays `player` (prepared for blocks of any size the host uses) in
        strip `strip`'s place; one that still plays ends at once. */
    void startPlayback (int strip, std::shared_ptr<flub::LoopPlayer> player)
    {
        dropPlayback();
        if (player == nullptr || strip < 0 || player->isFinished())
            return;
        playback = std::make_unique<Playback> (Playback { strip, std::move (player) });
        livePlayback.store (playback.get(), std::memory_order_seq_cst);
    }
    /** Fades the live strip back in; returns at once. */
    void stopPlayback() noexcept
    {
        if (playback != nullptr)
            playback->player->finish();
    }
    /** Loops are in the strip's place (its fades in and out included). */
    bool isPlaying() const noexcept { return livePlayback.load (std::memory_order_acquire) != nullptr && ! playback->player->isFinished(); }

    /** Takes a finished or interrupted player back and frees what the audio
        thread can no longer be using. */
    void collect()
    {
        if (playback != nullptr && (livePlayback.load (std::memory_order_acquire) == nullptr || playback->player->isFinished()))
            dropPlayback();
        const bool idle = ! running.load (std::memory_order_seq_cst);
        const auto now = counter.load (std::memory_order_seq_cst);
        std::erase_if (retired, [&] (const Retired& r) { return idle || r.counter != now; });
    }
    /** Nothing is live, and nothing waits to be freed (tests). */
    bool isEmpty() const noexcept { return capture == nullptr && playback == nullptr && retired.empty(); }

    // ---- The device layer, while no callback runs ------------------------
    void interrupt() noexcept
    {
        liveCapture.store (nullptr, std::memory_order_seq_cst);
        livePlayback.store (nullptr, std::memory_order_seq_cst);
    }

    // ---- Audio thread ------------------------------------------------------
    /** One strip's input as the engine is about to process it (nullptr: not fed). */
    void record (int strip, const flub::AudioBlock* input, int numSamples) noexcept
    {
        if (const auto* c = liveCapture.load (std::memory_order_seq_cst); c != nullptr && c->strip == strip)
            c->recording->write (input != nullptr ? input->ch.data() : nullptr, input != nullptr ? input->numChannels : 0, numSamples);
    }
    /** Renders the next block of the loops; strip -1 while none play. */
    flub::MixEngine::StripReplacement render (int numSamples) noexcept
    {
        const auto* p = livePlayback.load (std::memory_order_seq_cst);
        if (p == nullptr || p->player->isFinished())
            return {};
        p->player->process (numSamples);
        return { p->strip, p->player->sound (0), p->player->sound (1), p->player->liveGain() };
    }

private:
    struct Capture
    {
        int strip;
        std::shared_ptr<flub::LoopCapture> recording;
    };
    struct Playback
    {
        int strip;
        std::shared_ptr<flub::LoopPlayer> player;
    };
    struct Retired
    {
        std::unique_ptr<Capture> capture;
        std::unique_ptr<Playback> playback;
        uint64_t counter;
    };
    void dropPlayback()
    {
        livePlayback.store (nullptr, std::memory_order_seq_cst);
        if (playback != nullptr)
            retired.push_back ({ nullptr, std::move (playback), counter.load (std::memory_order_seq_cst) });
        std::erase_if (retired, [this] (const Retired&) { return ! running.load (std::memory_order_seq_cst); });
    }

    const std::atomic<bool>& running;
    const std::atomic<uint64_t>& counter;
    std::unique_ptr<Capture> capture;
    std::unique_ptr<Playback> playback;
    std::vector<Retired> retired;
    std::atomic<Capture*> liveCapture { nullptr };
    std::atomic<Playback*> livePlayback { nullptr };
};
} // namespace flub::app
