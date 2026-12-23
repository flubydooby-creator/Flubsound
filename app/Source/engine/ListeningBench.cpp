#include "ListeningBench.h"

#include "flub/common/Math.h"

#include <algorithm>
#include <cmath>
#include <utility>

namespace flub::app
{
namespace
{
/** The largest block the host ever processes (AudioEngineHost::configureEngine). */
constexpr int kLargestBlock = 16384;
} // namespace

ListeningBench::ListeningBench (EngineController& c, int s)
    : controller (c), strip (s)
{
    controller.addListener (this);
}

ListeningBench::~ListeningBench()
{
    controller.removeListener (this);
    end();
}

void ListeningBench::setStage (Stage next)
{
    stage = next;
    changed = true;
}

void ListeningBench::start (std::vector<LoopSide> newSides, double seconds)
{
    end();
    message = {};
    levels.clear();
    spreadLu = 0.0f;
    playing = -1;
    sides = std::move (newSides);
    if (strip < 0 || strip >= controller.getNumStrips() || sides.size() < 2 || sides.size() > static_cast<size_t> (flub::LoopPlayer::kMaxLoops))
    {
        end ("There is nothing to compare.");
        return;
    }
    auto& host = controller.getHost();
    sampleRate = host.getSampleRate();
    loopSeconds = std::clamp (seconds, kMinLoopSeconds, kMaxLoopSeconds);
    loopFrames = static_cast<int> (std::lround (loopSeconds * sampleRate));
    presetAtStart = controller.getCurrentPresetId (strip);
    structureAtStart = host.getStructureGeneration();

    recording = std::make_shared<flub::LoopCapture>();
    recording->prepare (host.getStripLayout()[static_cast<size_t> (strip)].inputChannels, loopFrames + LoopRenderer::tailFrames (sampleRate));
    lastFrames = 0;
    lastMoveMs = juce::Time::getMillisecondCounter();
    slot().startCapture (strip, recording);
    setStage (Stage::Recording);
}

void ListeningBench::end (const juce::String& why)
{
    if (stage == Stage::Recording)
        slot().stopCapture();
    renderer.cancel();
    if (player != nullptr)
        slot().stopPlayback(); // fades the live strip back in; the host lets the player go afterwards
    if (holding)
    {
        holding = false;
        controller.setComparisonsHeld (strip, false); // glides within the player's gap
    }
    player.reset();
    recording.reset();
    playing = -1;
    if (stage != Stage::Idle || why.isNotEmpty())
    {
        message = why;
        setStage (Stage::Ended);
    }
}

bool ListeningBench::poll()
{
    if (stage == Stage::Recording)
    {
        const int frames = recording->framesWritten();
        const auto now = juce::Time::getMillisecondCounter();
        if (frames != lastFrames)
        {
            lastFrames = frames;
            lastMoveMs = now;
        }
        const bool silent = getInputPeakDb() < kSilentDb;
        const auto name = controller.getStripName (strip);
        if (recording->isComplete() || (silent && frames >= static_cast<int> (kGiveUpSeconds * sampleRate)))
        {
            if (silent)
            {
                end ("Nothing is playing on the " + name + " strip. Start some sound, then record again.");
            }
            else
            {
                slot().stopCapture();
                LoopRenderer::Job job;
                job.recording = recording;
                job.loopFrames = loopFrames;
                job.sampleRate = sampleRate;
                job.blockSize = std::clamp (controller.getHost().getBlockSize(), 128, 4096);
                job.sides = sides;
                job.chain = LoopChainState::of (controller, strip);
                renderer.start (std::move (job));
                setStage (Stage::Preparing);
            }
        }
        else if (! endIfInterrupted() && now - lastMoveMs > kStallMs)
        {
            end ("No audio device is running, so nothing can be recorded.");
        }
    }
    else if (stage == Stage::Preparing)
    {
        LoopRenderer::Result result;
        if (renderer.takeResult (result))
        {
            auto next = std::make_shared<flub::LoopPlayer>();
            if (result.loops == nullptr || ! next->prepare (result.loops, kLargestBlock))
            {
                end (result.error.isNotEmpty() ? result.error : juce::String ("The loops could not be prepared."));
            }
            else
            {
                levels = std::move (result.levels);
                spreadLu = result.spreadLu;
                recording.reset(); // the loops are made: its memory goes back
                player = std::move (next);
                holding = true;
                controller.setComparisonsHeld (strip, true); // glides while the live strip fades out
                slot().startPlayback (strip, player);
                setStage (Stage::Playing);
            }
        }
    }
    else
    {
        endIfInterrupted();
    }
    return std::exchange (changed, false);
}

bool ListeningBench::endIfInterrupted()
{
    if (stage == Stage::Recording && ! slot().isCapturing())
        end ("The audio device restarted while recording. Record again.");
    else if (stage == Stage::Playing && ! slot().isPlaying())
        end ("The audio device restarted, so the test ended. The live sound is back.");
    else
        return false;
    return true;
}

float ListeningBench::getProgress() const noexcept
{
    if (stage == Stage::Recording && recording != nullptr && recording->getCapacity() > 0)
        return static_cast<float> (recording->framesWritten()) / static_cast<float> (recording->getCapacity());
    if (stage == Stage::Preparing)
        return renderer.getProgress();
    return stage == Stage::Playing ? 1.0f : 0.0f;
}

float ListeningBench::getInputPeakDb() const noexcept
{
    return recording != nullptr && recording->getPeak() > 0.0f ? gainToDb (recording->getPeak()) : -100.0f;
}

void ListeningBench::play (int index)
{
    if (stage != Stage::Playing || player == nullptr || index < 0 || index >= static_cast<int> (sides.size()))
        return;
    playing = index;
    player->select (index);
}

size_t ListeningBench::getMemoryBytes() const noexcept
{
    size_t frames = recording != nullptr ? static_cast<size_t> (recording->getAudio().getNumChannels()) * static_cast<size_t> (recording->getCapacity()) : 0;
    if (player != nullptr && player->getLoops() != nullptr)
        frames += 2 * player->getLoops()->loops.size() * static_cast<size_t> (player->getLoops()->length);
    return frames * sizeof (float);
}

void ListeningBench::engineControllerChanged (EngineController::Change change)
{
    if (stage != Stage::Recording && stage != Stage::Preparing && stage != Stage::Playing)
        return;
    // A device restart builds an engine too, and this notice may come before the next poll.
    if (change == EngineController::Change::Engine && controller.getHost().getStructureGeneration() != structureAtStart && ! endIfInterrupted())
        end ("The audio engine was rebuilt (a device, latency or strip change), so the test ended. The live sound is back.");
    else if (change == EngineController::Change::Preset && controller.getCurrentPresetId (strip) != presetAtStart)
        end ("The strip's preset was changed, so the test ended. The live sound is back.");
}
} // namespace flub::app
