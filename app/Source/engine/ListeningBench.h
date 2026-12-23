// Flubsound Pro - the listening bench (docs/13 S14): one repeatable loop of a
// strip's own input, rendered once per side at one loudness, played from
// memory in the strip's place. The blind A/B/X test and the preset rating
// run on it (ui::AbxPanel).
//
//   Idle --start()--> Recording --> Preparing --> Playing --end()--> Ended
//                         |             |            |
//                         +-------------+------------+--> Ended (getMessage says why)
//
// Recording: ListeningSlot copies the strip's input; the live programme plays
// on. Preparing: LoopRenderer renders and matches the sides on a worker.
// Playing: the loops are in the strip's place; play (side) switches with the
// same 5 ms envelope every time (flub::LoopPlayer). The other strips are
// never touched. end() (and the destructor) fades the live strip back in and
// returns at once: the host keeps the player until its fade is done.
//
// Order among the comparisons (docs/06 §6.1b). While the loops play, the
// strip's comparison trims (the matched A/B, the module listen, the preset
// switch match) are held off (EngineController::setComparisonsHeld): the
// loops carry their own match and play at the user's own strip gain. The
// trims are kept, still updated by their owners, and are back before the live
// strip fades in. The bench never writes parameters, banks, presets or
// settings.
//
// It ends by itself, with a message, when the strip's preset changes, the
// engine is rebuilt (latency profile, strips, neural model) or the audio
// device restarts: what the loops were made from is then gone. Changes of
// single values, the other bank or the bypass do not end it: the loops keep
// the settings they were made with.
//
// Message thread only; the owner calls poll() from its timer.
#pragma once

#include "EngineController.h"
#include "LoopRenderer.h"

#include <juce_core/juce_core.h>

#include <memory>
#include <vector>

namespace flub::app
{
class ListeningBench final : private EngineController::Listener
{
public:
    enum class Stage
    {
        Idle,
        Recording,
        Preparing,
        Playing,
        Ended
    };
    static constexpr double kDefaultLoopSeconds = 15.0, kMinLoopSeconds = 1.0, kMaxLoopSeconds = 20.0;
    /** A recording that never exceeds this is silence. */
    static constexpr float kSilentDb = -60.0f;
    /** Nothing heard for this long: no use recording on. */
    static constexpr double kGiveUpSeconds = 4.0;
    /** The recording did not move for this long: no device is running. */
    static constexpr juce::uint32 kStallMs = 1500;

    ListeningBench (EngineController& controller, int strip);
    ~ListeningBench() override;

    int getStrip() const noexcept { return strip; }
    /** Records a loop and prepares it for `sides` (2..LoopPlayer::kMaxLoops). */
    void start (std::vector<LoopSide> sides, double loopSeconds = kDefaultLoopSeconds);
    /** Moves the stages on. True when the stage or the message changed. */
    bool poll();
    /** The live strip comes back (a short fade); any stage. */
    void end (const juce::String& why = {});

    Stage getStage() const noexcept { return stage; }
    /** Why it ended (empty: the owner ended it, or it has not). */
    juce::String getMessage() const { return message; }
    /** 0..1 within Recording and Preparing. */
    float getProgress() const noexcept;
    /** The input's peak so far while recording (dBFS). */
    float getInputPeakDb() const noexcept;
    double getLoopSeconds() const noexcept { return loopSeconds; }
    double getSampleRate() const noexcept { return sampleRate; }

    /** Playing: side `index` from the shared position on (ignored otherwise). */
    void play (int index);
    /** The side play() last asked for, -1 before the first. */
    int getPlaying() const noexcept { return playing; }

    const std::vector<LoopSide>& getSides() const noexcept { return sides; }
    /** Per side, from Playing on. */
    const std::vector<LoopLevel>& getLevels() const noexcept { return levels; }
    /** The loudness difference left between the sides (LU), from Playing on. */
    float getSpreadLu() const noexcept { return spreadLu; }
    /** Audio memory held (bytes): the recording and the loops. */
    size_t getMemoryBytes() const noexcept;

    /** Tests: the player while Playing. */
    const flub::LoopPlayer* getPlayer() const noexcept { return player.get(); }

private:
    void engineControllerChanged (EngineController::Change change) override;
    void setStage (Stage next);
    /** Ends a recording or a test whose slot a device stop or start cut off (ListeningSlot::interrupt). */
    bool endIfInterrupted();
    ListeningSlot& slot() { return controller.getHost().getListeningSlot(); }

    EngineController& controller;
    const int strip;
    Stage stage = Stage::Idle;
    juce::String message;
    bool changed = false, holding = false;

    std::vector<LoopSide> sides;
    std::vector<LoopLevel> levels;
    float spreadLu = 0.0f;
    double loopSeconds = kDefaultLoopSeconds, sampleRate = 48000.0;
    int loopFrames = 0, playing = -1;
    std::shared_ptr<flub::LoopCapture> recording;
    std::shared_ptr<flub::LoopPlayer> player;
    LoopRenderer renderer;

    juce::String presetAtStart;
    uint32_t structureAtStart = 0;
    int lastFrames = 0;
    juce::uint32 lastMoveMs = 0;
};
} // namespace flub::app
