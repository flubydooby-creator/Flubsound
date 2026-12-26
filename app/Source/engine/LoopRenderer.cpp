#include "LoopRenderer.h"

#include "EngineController.h"

#include "flub/analysis/LoudnessMeter.h"
#include "flub/common/Denormals.h"
#include "flub/common/Math.h"
#include "flub/neural/VoiceCleanupRunner.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <utility>

namespace flub::app
{
using namespace flub::param;

LoopChainState LoopChainState::of (EngineController& controller, int strip)
{
    LoopChainState s;
    if (strip < 0 || strip >= controller.getNumStrips())
        return s;
    const auto& chain = controller.getChain (strip);
    s.protection = chain.getProtectionStrength();
    s.listeningLevelDb = chain.getListeningLevelDb();
    s.onboardCap = chain.getOnboardEnhancementCap();
    s.headphones = chain.getHeadphonesConfirmed();
    s.safeSpeakerBassCapDb = chain.getSafeSpeakerBassCapDb();
    s.virtualiserHeldOff = controller.getHost().isSafeSpeakerProfileActive();
    s.personal = chain.getPersonalProfile();
    s.voiceCleanup = controller.getHost().hasNeuralModel (strip);
    return s;
}

int LoopRenderer::tailFrames (double sampleRate) noexcept { return static_cast<int> (std::lround (kLoopFadeMs * 0.001 * sampleRate)); }

flub::AudioBuffer LoopRenderer::makePeriodic (const flub::AudioBuffer& recording, int loopFrames, double sampleRate)
{
    flub::AudioBuffer out (recording.getNumChannels(), loopFrames);
    const int fade = std::min ({ tailFrames (sampleRate), recording.getNumSamples() - loopFrames, loopFrames });
    for (int c = 0; c < out.getNumChannels(); ++c)
    {
        const float* src = recording.channel (c);
        float* dst = out.channel (c);
        std::memcpy (dst, src, sizeof (float) * static_cast<size_t> (loopFrames));
        for (int k = 0; k < fade; ++k)
        {
            const double x = 0.5 * kPi * (static_cast<double> (k) + 0.5) / static_cast<double> (fade);
            dst[k] = static_cast<float> (std::sin (x) * static_cast<double> (src[k]) + std::cos (x) * static_cast<double> (src[loopFrames + k]));
        }
    }
    return out;
}

bool LoopRenderer::renderSide (const flub::AudioBuffer& periodic, const LoopSide& side, const LoopChainState& state, double sampleRate, int blockSize,
                               flub::AudioBuffer& out, juce::String& error, const std::atomic<bool>* abort, std::atomic<float>* progress,
                               float progressFrom, float progressTo)
{
    const int channels = periodic.getNumChannels(), length = periodic.getNumSamples();
    if (side.values.size() != static_cast<size_t> (kNumParams) || channels < 2 || length <= 0)
    {
        error = "The settings could not be read.";
        return false;
    }
    blockSize = std::clamp (blockSize, 16, 16384);

    auto store = std::make_unique<ParameterStore>();
    for (int id = 0; id < kNumParams; ++id)
        store->set (Bank::A, id, side.values[static_cast<size_t> (id)]);
    store->setActiveBank (Bank::A);

    auto chain = std::make_unique<flub::ProcessingChain> (*store);
    chain->setProtectionStrength (state.protection);
    chain->setSmartMacros (side.smart);
    chain->setListeningLevelDb (state.listeningLevelDb);
    chain->setOnboardEnhancementCap (state.onboardCap);
    chain->setHeadphonesConfirmed (state.headphones);
    chain->setSafeSpeakerBassCapDb (state.safeSpeakerBassCapDb);
    chain->setAuditionBypass (VirtualizerOn, state.virtualiserHeldOff);
    chain->setPersonalProfile (state.personal);
    if (state.voiceCleanup && sampleRate == flub::VoiceCleanupRunner::kSampleRate)
    {
        flub::NeuralSlotConfig neural;
        neural.context = flub::ModelContext::Offline; // inside process(): every frame gets its result
        chain->setNeuralModel (std::make_unique<flub::VoiceCleanupRunner>(), neural);
    }
    chain->prepare ({ sampleRate, blockSize, channels });

    flub::AudioBuffer io (channels, blockSize);
    flub::ScopedNoDenormals noDenormals;
    // One silent block delivers every parameter to the modules, then reset()
    // snaps their smoothers onto them (as the offline renderer does).
    chain->process (io.block());
    chain->reset();

    const int fade = std::min (tailFrames (sampleRate), length);
    const int warmUp = std::min (length, static_cast<int> (std::lround (kWarmUpSeconds * sampleRate)));
    const int skip = warmUp + chain->getLatencySamples(); // output before the loop's first frame
    const int total = skip + length + fade;
    out.setSize (2, length);
    int in = (length - warmUp) % length; // the next input frame
    for (int pos = 0; pos < total;)
    {
        if (abort != nullptr && abort->load (std::memory_order_relaxed))
            return false;
        const int n = std::min (blockSize, total - pos);
        for (int k = 0; k < n;)
        {
            const int part = std::min (n - k, length - in);
            for (int c = 0; c < channels; ++c)
                std::memcpy (io.channel (c) + k, periodic.channel (c) + in, sizeof (float) * static_cast<size_t> (part));
            in = in + part == length ? 0 : in + part;
            k += part;
        }
        chain->process (io.block (channels, n));
        for (int k = std::max (0, skip - pos); k < n; ++k)
        {
            const int t = pos + k - skip; // the loop's frame, or its second pass from `length` on
            for (int c = 0; c < 2; ++c)
            {
                if (t < length)
                {
                    out.channel (c)[t] = io.channel (c)[k];
                }
                else
                {
                    float& first = out.channel (c)[t - length];
                    const float w = static_cast<float> (0.5 - 0.5 * std::cos (kPi * (static_cast<double> (t - length) + 0.5) / static_cast<double> (fade)));
                    first = w * first + (1.0f - w) * io.channel (c)[k];
                }
            }
        }
        pos += n;
        if (progress != nullptr)
            progress->store (progressFrom + (progressTo - progressFrom) * static_cast<float> (pos) / static_cast<float> (total), std::memory_order_relaxed);
    }
    return true;
}

float LoopRenderer::loudness (flub::AudioBuffer& loop, double sampleRate)
{
    flub::LoudnessMeter meter;
    meter.prepare (sampleRate, 2);
    constexpr int kChunk = 4096;
    const auto turn = [&] (int frames)
    {
        for (int pos = 0; pos < frames; pos += kChunk)
            meter.process (loop.block().subBlock (pos, std::min (kChunk, frames - pos)));
    };
    // One turn, then the first 300 ms again: a 400 ms block starts every
    // 100 ms, so each place of the loop counts once, the seam included.
    turn (loop.getNumSamples());
    turn (std::min (loop.getNumSamples(), static_cast<int> (std::ceil (0.3 * sampleRate))));
    return meter.getIntegratedLufs();
}

float LoopRenderer::matchLoudness (std::vector<flub::AudioBuffer>& loops, double sampleRate, std::vector<LoopLevel>& levels)
{
    levels.assign (loops.size(), {});
    if (loops.empty())
        return -1.0f;
    for (size_t i = 0; i < loops.size(); ++i)
    {
        levels[i].lufs = levels[i].matchedLufs = loudness (loops[i], sampleRate);
        if (! std::isfinite (levels[i].lufs) || levels[i].lufs <= -70.0f)
            return -1.0f; // nothing passes the gate: there is no level to match
    }
    const auto quietest = [&levels]
    { return std::min_element (levels.begin(), levels.end(), [] (const auto& a, const auto& b) { return a.matchedLufs < b.matchedLufs; })->matchedLufs; };
    const auto spread = [&levels, &quietest]
    {
        float loudest = -100.0f;
        for (const auto& l : levels)
            loudest = std::max (loudest, l.matchedLufs);
        return loudest - quietest();
    };
    // One gain is enough unless a block sits at the absolute gate; the second
    // and third rounds correct that.
    for (int round = 0; round < 3 && spread() > 0.5f * kMatchToleranceLu; ++round)
    {
        const float target = quietest();
        for (size_t i = 0; i < loops.size(); ++i)
        {
            const float down = target - levels[i].matchedLufs;
            if (down >= -0.0005f)
                continue;
            loops[i].block().applyGain (dbToGain (down));
            levels[i].trimDb += down;
            levels[i].matchedLufs = loudness (loops[i], sampleRate);
        }
    }
    return spread();
}

LoopRenderer::Result LoopRenderer::run (const Job& job, const std::atomic<bool>* abort, std::atomic<float>* progress)
{
    Result result;
    if (job.recording == nullptr || ! job.recording->isComplete() || job.loopFrames <= 0
        || job.recording->getAudio().getNumSamples() < job.loopFrames + tailFrames (job.sampleRate) || job.sides.empty()
        || job.sides.size() > static_cast<size_t> (flub::LoopPlayer::kMaxLoops))
    {
        result.error = "The recording is not complete.";
        return result;
    }
    const auto periodic = makePeriodic (job.recording->getAudio(), job.loopFrames, job.sampleRate);
    auto set = std::make_shared<flub::LoopSet>();
    set->sampleRate = job.sampleRate;
    set->length = job.loopFrames;
    set->loops.resize (job.sides.size());
    const float share = 0.95f / static_cast<float> (job.sides.size()); // the rest is the measuring
    for (size_t i = 0; i < job.sides.size(); ++i)
        if (! renderSide (periodic, job.sides[i], job.chain, job.sampleRate, job.blockSize, set->loops[i], result.error, abort, progress,
                          share * static_cast<float> (i), share * static_cast<float> (i + 1)))
            return result;
    result.spreadLu = matchLoudness (set->loops, job.sampleRate, result.levels);
    if (result.spreadLu < 0.0f)
    {
        result.error = "One side of the recording is silent: nothing to compare.";
        return result;
    }
    if (progress != nullptr)
        progress->store (1.0f, std::memory_order_relaxed);
    result.loops = std::move (set);
    return result;
}

LoopRenderer::~LoopRenderer() { cancel(); }

void LoopRenderer::cancel()
{
    abort.store (true, std::memory_order_relaxed);
    if (worker.joinable())
        worker.join();
    finished = {};
    done.store (false, std::memory_order_relaxed);
}

void LoopRenderer::start (Job job)
{
    cancel();
    abort.store (false, std::memory_order_relaxed);
    progress.store (0.0f, std::memory_order_relaxed);
    worker = std::thread (
        [this, j = std::move (job)]
        {
            finished = run (j, &abort, &progress);
            done.store (true, std::memory_order_release);
        });
}

bool LoopRenderer::takeResult (Result& result)
{
    if (! done.load (std::memory_order_acquire))
        return false;
    worker.join();
    done.store (false, std::memory_order_relaxed);
    result = std::move (finished);
    finished = {};
    return true;
}
} // namespace flub::app
