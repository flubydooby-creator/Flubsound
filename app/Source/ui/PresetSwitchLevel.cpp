#include "PresetSwitchLevel.h"

#include "Theme.h"

#include "flub/io/PresetIO.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <deque>
#include <mutex>

namespace flub::app::ui
{
using namespace flub::param;
using Slot = EngineController::ComparisonSlot;
using Source = PresetSwitchLevel::Source;

namespace
{
const juce::String kDot { juce::CharPointer_UTF8 (" \xc2\xb7 ") };
const juce::String kEllipsis { juce::CharPointer_UTF8 ("\xe2\x80\xa6") };

double wallSeconds()
{
    return juce::Time::getMillisecondCounterHiRes() * 0.001;
}

/** A whole number with its sign: "+7", "-10", "0". */
juce::String wholeSigned (float x)
{
    const int n = juce::roundToInt (x);
    return n == 0 ? juce::String ("0") : (n > 0 ? "+" : "-") + juce::String (std::abs (n));
}

/** "+6.6 LU" (measured) or "about +7 LU" (estimated). */
juce::String changeText (const PresetSwitchLevel::Reading& r)
{
    if (r.measured())
        return Theme::formatSignedDb (r.changeLu, 1) + " LU";
    return "about " + wholeSigned (r.changeLu) + " LU";
}

bool turnedDown (const PresetSwitchLevel::Reading& r) noexcept
{
    return r.matching && r.trimDb < -0.05f;
}

bool notRaised (const PresetSwitchLevel::Reading& r) noexcept
{
    return r.matching && ! turnedDown (r) && r.changeLu < -0.05f;
}
} // namespace

// =============================================================================
// Live
// =============================================================================
void PresetSwitchLevel::Live::add (float gainLu, float levelLufs) noexcept
{
    gain[static_cast<size_t> (next)] = gainLu;
    level[static_cast<size_t> (next)] = levelLufs;
    next = (next + 1) % kLiveWindowReadings;
    count = std::min (count + 1, kLiveWindowReadings);
}

float PresetSwitchLevel::Live::meanGain() const noexcept
{
    double sum = 0.0;
    for (int i = 0; i < count; ++i)
        sum += static_cast<double> (gain[static_cast<size_t> (i)]);
    return count > 0 ? static_cast<float> (sum / count) : 0.0f;
}

float PresetSwitchLevel::Live::meanLevel() const noexcept
{
    double sum = 0.0;
    for (int i = 0; i < count; ++i)
        sum += static_cast<double> (level[static_cast<size_t> (i)]);
    return count > 0 ? static_cast<float> (sum / count) : 0.0f;
}

// =============================================================================
// Renderer: both sides of a switch on the strip's own programme, one job at a
// time on a worker thread (a newer job for a strip replaces and aborts the
// older one). Results are collected by poll().
// =============================================================================
class PresetSwitchLevel::Renderer final : private juce::Thread
{
public:
    struct Job
    {
        int strip = 0;
        uint64_t serial = 0;
        flub::io::AudioFileData programme;
        std::vector<float> from, to;
    };

    Renderer() : juce::Thread ("Preset switch level") {}

    ~Renderer() override
    {
        {
            const std::lock_guard<std::mutex> lock (mutex);
            queue.clear();
        }
        signalThreadShouldExit();
        abortCurrent.store (true);
        notify();
        stopThread (10000);
    }

    void submit (Job job)
    {
        {
            const std::lock_guard<std::mutex> lock (mutex);
            cancelLocked (job.strip);
            queue.push_back (std::move (job));
        }
        if (! isThreadRunning())
            startThread (juce::Thread::Priority::normal);
        notify();
    }

    /** Drops the strip's queued job and aborts its running one. */
    void cancel (int strip)
    {
        const std::lock_guard<std::mutex> lock (mutex);
        cancelLocked (strip);
    }

    std::vector<Rendered> take()
    {
        const std::lock_guard<std::mutex> lock (mutex);
        std::vector<Rendered> out;
        out.swap (done);
        return out;
    }

private:
    void cancelLocked (int strip)
    {
        queue.erase (std::remove_if (queue.begin(), queue.end(), [strip] (const Job& j) { return j.strip == strip; }), queue.end());
        if (runningStrip == strip)
            abortCurrent.store (true);
    }

    void run() override
    {
        while (! threadShouldExit())
        {
            Job job;
            bool have = false;
            {
                const std::lock_guard<std::mutex> lock (mutex);
                if (! queue.empty())
                {
                    job = std::move (queue.front());
                    queue.pop_front();
                    runningStrip = job.strip;
                    abortCurrent.store (threadShouldExit());
                    have = true;
                }
            }
            if (! have)
            {
                wait (-1);
                continue;
            }
            Rendered r;
            r.strip = job.strip;
            r.serial = job.serial;
            r.to = PresetLoudnessEstimator::estimateGainLu (job.programme, job.to, &abortCurrent);
            if (! abortCurrent.load())
                r.from = PresetLoudnessEstimator::estimateGainLu (job.programme, job.from, &abortCurrent);
            const std::lock_guard<std::mutex> lock (mutex);
            runningStrip = -1;
            if (! abortCurrent.load())
                done.push_back (std::move (r));
        }
    }

    std::mutex mutex;
    std::deque<Job> queue;
    std::vector<Rendered> done;
    int runningStrip = -1;
    std::atomic<bool> abortCurrent { false };
};

// =============================================================================
// PresetSwitchLevel
// =============================================================================
PresetSwitchLevel::PresetSwitchLevel (EngineController& c, EstimatorProvider provider)
    : controller (c), estimatorProvider (std::move (provider)), renderer (std::make_unique<Renderer>())
{
    clock = [] { return wallSeconds(); };
    matching = controller.getSettings().getPresetSwitchMatched();
    generation = controller.getEngineGeneration();
    numStrips = controller.getNumStrips();
    updateInputs();
    controller.addListener (this);
    poll(); // the sounds playing now are the references
    startTimerHz (kPollHz);
}

PresetSwitchLevel::~PresetSwitchLevel()
{
    stopTimer();
    controller.removeListener (this);
    if (listened != nullptr)
        listened->removeListener (listenerToken);
    renderer.reset();
    closeInputs();
}

void PresetSwitchLevel::setClock (std::function<double()> c)
{
    clock = c != nullptr ? std::move (c) : std::function<double()> ([] { return wallSeconds(); });
    const double t = now();
    for (auto& st : strips)
    {
        const float applied = st.appliedDb;
        st = {};
        st.appliedDb = applied;
    }
    for (auto& in : inputs)
        if (in != nullptr)
            in->lastFrameAt = t;
    poll();
}

double PresetSwitchLevel::now() const
{
    return clock();
}

void PresetSwitchLevel::changed()
{
    if (onChanged != nullptr)
        onChanged();
}

std::shared_ptr<PresetLoudnessEstimator> PresetSwitchLevel::estimator()
{
    auto e = estimatorProvider != nullptr ? estimatorProvider() : nullptr;
    if (e != listened)
    {
        if (listened != nullptr)
            listened->removeListener (listenerToken);
        listened = e;
        if (listened != nullptr)
            listenerToken = listened->addListener ([this]
                                                   {
                                                       bool any = false;
                                                       for (int s = 0; s < controller.getNumStrips(); ++s)
                                                           if (strips[static_cast<size_t> (s)].sw.estimatePending)
                                                               any = evaluate (s) || any;
                                                       if (any)
                                                           changed();
                                                   });
    }
    return e;
}

PresetLoudnessEstimator::Variant PresetSwitchLevel::variantOf (int strip) const
{
    PresetLoudnessEstimator::Variant v;
    v.channels = controller.getStripChannels (strip) == 8 ? 8 : 2;
    return v;
}

juce::String PresetSwitchLevel::soundName (int strip)
{
    const auto name = controller.getCurrentPresetName (strip);
    if (name.isEmpty())
        return "Default settings";
    return controller.isPresetModified (strip) ? name + " (edited)" : name;
}

float PresetSwitchLevel::matchTrimDb (float previousTrimDb, float changeLu) noexcept
{
    if (! std::isfinite (changeLu) || ! std::isfinite (previousTrimDb))
        return 0.0f;
    return std::clamp (previousTrimDb - changeLu, -EngineController::kMaxComparisonTrimDb, 0.0f);
}

void PresetSwitchLevel::setMatching (bool shouldMatch)
{
    if (controller.getSettings().getPresetSwitchMatched() != shouldMatch)
        controller.getSettings().setPresetSwitchMatched (shouldMatch);
    if (shouldMatch == matching)
        return;
    matching = shouldMatch;
    if (! matching)
        releaseAll();
    changed();
}

void PresetSwitchLevel::releaseMatch (int s)
{
    if (s < 0 || s >= controller.getNumStrips())
        return;
    auto& st = strips[static_cast<size_t> (s)];
    st.sw.matching = false; // this switch is no longer matched, nor refined into a match
    release (s);
    changed();
}

void PresetSwitchLevel::engineControllerChanged (EngineController::Change change)
{
    if (change == EngineController::Change::Engine && controller.getEngineGeneration() != generation)
    {
        generation = controller.getEngineGeneration();
        if (controller.getNumStrips() != numStrips)
        {
            // Another strip layout (its trims were cleared with it): start over.
            numStrips = controller.getNumStrips();
            for (int s = 0; s < AudioEngineHost::kMaxStrips; ++s)
            {
                renderer->cancel (s);
                strips[static_cast<size_t> (s)] = {};
            }
        }
        else
        {
            // Rebuilt chains (a device restart): the meters start over.
            for (auto& st : strips)
            {
                st.sound.live.clear();
                st.remembered.clear();
            }
        }
        updateInputs();
        changed();
        return;
    }
    if (change == EngineController::Change::Preset)
    {
        presetValues.clear(); // a save, rename, import or delete may have changed a preset
        const double t = now();
        bool any = false;
        for (int s = 0; s < controller.getNumStrips(); ++s)
            any = scanStrip (s, true, t) || any;
        if (any)
            changed();
        return;
    }
    if (change == EngineController::Change::Parameters)
    {
        // An A/B switch ends a match at once (the header's A/B takes over).
        const double t = now();
        bool any = false;
        for (int s = 0; s < controller.getNumStrips(); ++s)
            any = scanStrip (s, false, t) || any;
        if (any)
            changed();
        return;
    }
    if (change == EngineController::Change::SelectedStrip)
        changed();
}

void PresetSwitchLevel::startSound (StripState& st, int strip, std::vector<float> values, uint64_t key, double t)
{
    // Remember the readings of the sound that stops, for a switch back to it.
    if (st.sound.live.valid())
    {
        auto it = std::find_if (st.remembered.begin(), st.remembered.end(), [&st] (const Remembered& r) { return r.key == st.sound.key; });
        if (it == st.remembered.end())
        {
            if (st.remembered.size() >= kRememberedSounds)
                st.remembered.erase (std::min_element (st.remembered.begin(), st.remembered.end(),
                                                       [] (const Remembered& a, const Remembered& b) { return a.at < b.at; }));
            st.remembered.push_back ({});
            it = std::prev (st.remembered.end());
        }
        it->key = st.sound.key;
        it->live = st.sound.live;
        it->at = t;
    }
    st.sound.values = std::move (values);
    st.sound.key = key;
    st.sound.name = soundName (strip);
    st.sound.since = t;
    st.sound.live.clear();
}

bool PresetSwitchLevel::scanStrip (int s, bool presetBroadcast, double t)
{
    if (s < 0 || s >= controller.getNumStrips() || controller.isPreviewInProgress (s))
        return false; // a preview: the tracked sound stays the one before it
    auto& st = strips[static_cast<size_t> (s)];
    auto& store = controller.getParams (s);
    const auto bank = store.getActiveBank();
    auto values = comparisonValues (store, bank);
    const auto key = PresetLoudnessEstimator::keyOf (values, PresetLoudnessEstimator::kDefaultLevelLufs, variantOf (s));

    if (! st.known)
    {
        st.known = true;
        st.bank = bank;
        startSound (st, s, std::move (values), key, t);
        noteHeard (s);
        return false;
    }
    if (bank != st.bank)
    {
        st.bank = bank;
        if (key == st.sound.key)
            return false; // identical banks: nothing changes, a match holds
        // An A/B switch: the header's A/B takes over with its own match.
        startSound (st, s, std::move (values), key, t);
        renderer->cancel (s);
        bool any = release (s);
        noteHeard (s);
        if (st.sw.serial != 0 && ! st.sw.ended)
        {
            st.sw.ended = true;
            st.sw.estimatePending = st.sw.programmePending = false;
            any = true;
        }
        return any;
    }
    if (key == st.sound.key)
    {
        // A save as, a rename or a re-load of the same sound: no switch, but
        // the next switch names it as the preset box does now.
        if (presetBroadcast)
            st.sound.name = soundName (s);
        return false;
    }
    if (presetBroadcast)
    {
        switched (s, std::move (values), key, t);
        return true;
    }
    // An edit (a knob, Boost, the mode): heard at its own loudness, a match holds.
    startSound (st, s, std::move (values), key, t);
    return false;
}

void PresetSwitchLevel::switched (int s, std::vector<float> values, uint64_t key, double t)
{
    auto& st = strips[static_cast<size_t> (s)];
    Switch next;
    next.serial = ++serial;
    next.at = t;
    // Stepping on before the last switch was measured on the programme (its
    // render about 0.3 s, or the estimate when there is no render): the
    // reference passes on, the level heard before the first step.
    const auto& last = st.sw;
    const bool passOn = last.serial != 0 && ! last.ended && t - last.at <= kQuickStepSeconds
                        && (last.programmePending || (last.source == Source::None && last.estimatePending));
    if (passOn)
    {
        next.fromValues = last.fromValues;
        next.fromName = last.fromName;
        next.fromLive = last.fromLive;
        next.fromTrimDb = last.fromTrimDb;
    }
    else
    {
        next.fromValues = st.sound.values;
        next.fromName = st.sound.name;
        next.fromLive = st.sound.live;
        next.fromTrimDb = st.sound.heardTrimDb; // as heard just before the load (the A/B may have released its trim since)
    }
    next.levelLufs = st.estimateLevel;
    next.matching = matching;
    next.toValues = values;
    next.toKey = key;
    next.shown = true;
    startSound (st, s, std::move (values), key, t);
    next.toName = st.sound.name;
    // The previous switch's trim holds until this one's change is known.
    next.trimDb = st.appliedDb;
    st.sw = std::move (next);
    st.requestedFor = 0;
    renderer->cancel (s);

    // Switching back to a sound read on this strip a moment ago: both sides live, at once.
    auto& sw = st.sw;
    if (sw.fromLive.valid())
        for (const auto& r : st.remembered)
            if (r.key == sw.toKey && t - r.at <= kLiveReuseSeconds && r.live.valid()
                && std::abs (r.live.meanLevel() - sw.fromLive.meanLevel()) <= kLiveLevelToleranceLu)
            {
                sw.changeLu = r.live.meanGain() - sw.fromLive.meanGain();
                sw.known = true;
                sw.source = Source::Live;
                applyTrim (s);
                return;
            }

    // Both sides on the last seconds of what the strip is playing.
    if (auto programme = snapshot (s, t))
    {
        Renderer::Job job;
        job.strip = s;
        job.serial = sw.serial;
        job.programme = std::move (*programme);
        job.from = sw.fromValues;
        job.to = sw.toValues;
        renderer->submit (std::move (job));
        sw.programmePending = true;
    }
    // Meanwhile (or without programme) the reference estimate.
    sw.estimatePending = true;
    evaluate (s);
}

bool PresetSwitchLevel::evaluate (int s)
{
    auto& st = strips[static_cast<size_t> (s)];
    auto& sw = st.sw;
    if (sw.serial == 0 || ! sw.estimatePending || controller.isPreviewInProgress (s))
        return false;
    auto est = estimator();
    if (est == nullptr)
        return false;
    const auto variant = variantOf (s);
    const auto from = est->find (sw.fromValues, sw.levelLufs, variant);
    const auto to = est->find (sw.toValues, sw.levelLufs, variant);
    if (! from.has_value() || ! to.has_value())
    {
        // Not estimated yet (about 0.2 s each).
        est->request (sw.fromValues, sw.levelLufs, true, variant);
        est->request (sw.toValues, sw.levelLufs, true, variant);
        return false;
    }
    sw.estimatePending = false;
    if (sw.source != Source::None)
        return false; // measured already: the estimate is not needed
    if (! std::isfinite (*from) || ! std::isfinite (*to))
        return true; // cannot be estimated: unknown until measured, the trim stays
    sw.known = true;
    sw.source = Source::Estimate;
    sw.changeLu = *to - *from;
    applyTrim (s);
    return true;
}

void PresetSwitchLevel::rendered (const Rendered& r)
{
    if (r.strip < 0 || r.strip >= controller.getNumStrips())
        return;
    auto& sw = strips[static_cast<size_t> (r.strip)].sw;
    if (sw.serial != r.serial || ! sw.programmePending)
        return;
    sw.programmePending = false;
    if (sw.ended || sw.source == Source::Live)
        return;
    if (! r.from.has_value() || ! r.to.has_value() || ! std::isfinite (*r.from) || ! std::isfinite (*r.to))
        return; // silence: the estimate (if any) stays
    sw.changeLu = *r.to - *r.from;
    sw.known = true;
    sw.source = Source::Programme;
    applyTrim (r.strip);
}

bool PresetSwitchLevel::refine (int s, double t)
{
    auto& st = strips[static_cast<size_t> (s)];
    auto& sw = st.sw;
    if (sw.serial == 0 || sw.refined || sw.ended || t - sw.at < kLiveSettleSeconds)
        return false;
    // The new sound must still be the one switched to, and the previous one
    // must have had readings.
    if (st.sound.key != sw.toKey || st.sound.since > sw.at || ! sw.fromLive.valid())
    {
        sw.refined = true; // edited, previewed or nothing to compare with: the render / estimate stays
        return false;
    }
    if (st.sound.live.count < kMinLiveReadings)
        return false; // not enough yet (or silence, bypass): later
    if (std::abs (st.sound.live.meanLevel() - sw.fromLive.meanLevel()) > kLiveLevelToleranceLu)
    {
        sw.refined = true; // the programme's level moved too far between the two: the render / estimate stays
        return false;
    }
    // Every poll until the new sound has kRefineReadings readings, then
    // frozen (an edit after that is heard at its own loudness).
    const float change = st.sound.live.meanGain() - sw.fromLive.meanGain();
    if (st.sound.live.count >= kRefineReadings)
        sw.refined = true;
    const bool same = sw.source == Source::Live && std::abs (change - sw.changeLu) < 0.005f;
    sw.changeLu = change;
    sw.known = true;
    sw.source = Source::Live;
    sw.estimatePending = sw.programmePending = false;
    renderer->cancel (s);
    applyTrim (s);
    return ! same || sw.refined;
}

void PresetSwitchLevel::applyTrim (int s)
{
    auto& st = strips[static_cast<size_t> (s)];
    auto& sw = st.sw;
    if (! matching || ! sw.matching || ! sw.known || sw.ended || controller.isPreviewInProgress (s))
        return;
    // The level heard before the switch, less what the A/B still trims now
    // (a re-load of the strip's own preset leaves the A/B's trim in place).
    const float banks = controller.getComparisonTrimDb (s, Slot::Banks);
    const float target = matchTrimDb (sw.fromTrimDb, sw.changeLu);
    controller.setComparisonTrimDb (s, std::min (0.0f, target - banks), Slot::PresetSwitch);
    st.appliedDb = controller.getComparisonTrimDb (s, Slot::PresetSwitch);
    sw.trimDb = st.appliedDb;
    sw.banksAtApply = banks;
    noteHeard (s);
}

bool PresetSwitchLevel::release (int s)
{
    auto& st = strips[static_cast<size_t> (s)];
    st.sw.trimDb = 0.0f;
    if (controller.getComparisonTrimDb (s, Slot::PresetSwitch) == 0.0f && st.appliedDb == 0.0f)
        return false;
    controller.setComparisonTrimDb (s, 0.0f, Slot::PresetSwitch);
    st.appliedDb = 0.0f;
    noteHeard (s);
    return true;
}

void PresetSwitchLevel::releaseAll()
{
    for (int s = 0; s < controller.getNumStrips(); ++s)
    {
        strips[static_cast<size_t> (s)].sw.matching = false;
        release (s);
    }
}

void PresetSwitchLevel::noteHeard (int s)
{
    // The trims on the sound playing now: the reference of the next switch.
    if (! controller.isPreviewInProgress (s))
        strips[static_cast<size_t> (s)].sound.heardTrimDb =
            controller.getComparisonTrimDb (s, Slot::Banks) + controller.getComparisonTrimDb (s, Slot::PresetSwitch);
}

std::vector<float> PresetSwitchLevel::valuesOfPreset (const PresetInfo& preset, const std::vector<float>& base)
{
    auto it = presetValues.find (preset.id);
    if (it == presetValues.end())
    {
        flub::preset::Preset p;
        juce::String error;
        std::vector<float> values;
        if (controller.getPresetManager().readPreset (preset, p, error) && p.values.size() == static_cast<size_t> (kNumParams))
            values = p.values;
        it = presetValues.emplace (preset.id, std::move (values)).first;
    }
    if (it->second.empty() || base.size() != static_cast<size_t> (kNumParams))
        return {};
    // As a load writes it: the preset's sound, the bank's app state.
    auto values = base;
    for (int i = 0; i < kNumParams; ++i)
        if (! flub::preset::isAppState (i))
            values[static_cast<size_t> (i)] = it->second[static_cast<size_t> (i)];
    return values;
}

void PresetSwitchLevel::requestAhead (int s)
{
    auto est = estimator();
    auto& st = strips[static_cast<size_t> (s)];
    if (est == nullptr)
        return;
    const auto variant = variantOf (s);
    const auto stamp = PresetLoudnessEstimator::keyOf (st.sound.values, st.estimateLevel, variant);
    if (stamp == st.requestedFor)
        return;
    st.requestedFor = stamp;
    est->request (st.sound.values, st.estimateLevel, false, variant);
    // The presets the arrows and the previous / next hotkeys load next.
    const auto& list = controller.getPresetManager().getPresets();
    const auto n = static_cast<int> (list.size());
    if (n == 0)
        return;
    const auto current = controller.getCurrentPresetId (s);
    int index = -1;
    for (int i = 0; i < n; ++i)
        if (list[static_cast<size_t> (i)].id == current)
            index = i;
    for (const int step : { +1, -1 })
    {
        const int next = index < 0 ? (step > 0 ? 0 : n - 1) : ((index + step) % n + n) % n;
        const auto values = valuesOfPreset (list[static_cast<size_t> (next)], st.sound.values);
        if (! values.empty())
            est->request (values, st.estimateLevel, false, variant);
    }
}

// ---- The strips' input taps ---------------------------------------------------------------
void PresetSwitchLevel::updateInputs()
{
    auto& host = controller.getHost();
    const double rate = host.getSampleRate();
    const double t = now();
    for (int s = 0; s < AudioEngineHost::kMaxStrips; ++s)
    {
        auto& in = inputs[static_cast<size_t> (s)];
        const bool want = s < controller.getNumStrips() && rate > 0.0;
        if (in != nullptr && (! want || in->rate != rate))
        {
            if (! host.setStripInputTap (s, nullptr))
                (void) in.release(); // a stalled callback may still write into it: left allocated
            in.reset();
        }
        if (want && in == nullptr)
        {
            in = std::make_unique<Input>();
            in->rate = rate;
            in->tap.prepare (static_cast<int> (std::ceil (kTapSeconds * rate)));
            in->meter.prepare (rate, 2);
            const auto n = static_cast<size_t> (std::lround (kSnapshotSeconds * rate));
            in->left.assign (n, 0.0f);
            in->right.assign (n, 0.0f);
            in->lastFrameAt = t;
            in->registered = host.setStripInputTap (s, &in->tap);
        }
        else if (want)
        {
            // Another engine (a device restart or a strip layout): its input may be another one.
            in->contiguous = 0;
            in->meter.reset();
        }
    }
}

void PresetSwitchLevel::closeInputs()
{
    auto& host = controller.getHost();
    for (int s = 0; s < AudioEngineHost::kMaxStrips; ++s)
        if (auto& in = inputs[static_cast<size_t> (s)]; in != nullptr)
        {
            if (in->registered && ! host.setStripInputTap (s, nullptr))
                (void) in.release(); // a stalled callback may still write into it: left allocated
            in.reset();
        }
}

void PresetSwitchLevel::drainInput (int s, double t)
{
    auto* in = inputs[static_cast<size_t> (s)].get();
    if (in == nullptr)
        return;
    flub::StreamTap::Chunk chunk;
    bool any = false;
    const auto size = static_cast<int> (in->left.size());
    while (in->tap.read (chunk))
    {
        if (chunk.frame != in->nextFrame)
        {
            // A gap (the ring overflowed): the window starts over.
            in->contiguous = 0;
            in->meter.reset();
        }
        std::array<float, flub::StreamTap::kChunkFrames> l {}, r {};
        for (int i = 0; i < chunk.numFrames; ++i)
        {
            const auto k = static_cast<size_t> (i);
            l[k] = chunk.samples[2 * k];
            r[k] = chunk.samples[2 * k + 1];
            in->left[static_cast<size_t> (in->writeIndex)] = l[k];
            in->right[static_cast<size_t> (in->writeIndex)] = r[k];
            in->writeIndex = (in->writeIndex + 1) % size;
        }
        std::array<float*, 2> p { l.data(), r.data() };
        in->meter.process (flub::AudioBlock (p.data(), 2, chunk.numFrames));
        in->nextFrame = chunk.frame + chunk.numFrames;
        in->contiguous += chunk.numFrames;
        any = true;
    }
    if (any)
        in->lastFrameAt = t;
    else if (t - in->lastFrameAt > kInputPauseSeconds && in->contiguous > 0)
    {
        // The strip is not fed (its programme stopped): its readings start over.
        in->contiguous = 0;
        in->meter.reset();
    }
}

std::optional<float> PresetSwitchLevel::getInputLevel (int s) const
{
    if (s < 0 || s >= AudioEngineHost::kMaxStrips)
        return {};
    const auto* in = inputs[static_cast<size_t> (s)].get();
    if (in == nullptr || static_cast<double> (in->contiguous) < 3.0 * in->rate)
        return {};
    const float lufs = in->meter.getShortTermLufs();
    if (! std::isfinite (lufs) || lufs <= -70.0f)
        return {};
    return lufs;
}

std::optional<flub::io::AudioFileData> PresetSwitchLevel::snapshot (int s, double) const
{
    const auto* in = inputs[static_cast<size_t> (s)].get();
    if (in == nullptr || controller.getStripChannels (s) > 2)
        return {};
    const auto n = static_cast<int64_t> (in->left.size());
    if (n == 0 || in->contiguous < n)
        return {};
    flub::io::AudioFileData d;
    d.sampleRate = in->rate;
    d.numChannels = 2;
    d.channels.assign (2, std::vector<float> (static_cast<size_t> (n)));
    const auto first = static_cast<size_t> (in->writeIndex); // the oldest frame
    const auto tail = static_cast<size_t> (n) - first;
    for (int c = 0; c < 2; ++c)
    {
        const auto& src = c == 0 ? in->left : in->right;
        auto& dst = d.channels[static_cast<size_t> (c)];
        std::copy (src.begin() + static_cast<std::ptrdiff_t> (first), src.end(), dst.begin());
        std::copy (src.begin(), src.begin() + static_cast<std::ptrdiff_t> (first), dst.begin() + static_cast<std::ptrdiff_t> (tail));
    }
    return d;
}

// ---- The poll -------------------------------------------------------------------------------
void PresetSwitchLevel::poll()
{
    const double t = now();
    bool any = false;
    // Follow the setting (Settings > Processing writes it).
    if (const bool want = controller.getSettings().getPresetSwitchMatched(); want != matching)
    {
        matching = want;
        if (! matching)
            releaseAll();
        any = true;
    }

    // The device's rate changed without a new engine generation: new taps.
    if (const double rate = controller.getHost().getSampleRate(); rate > 0.0)
        for (int s = 0; s < controller.getNumStrips(); ++s)
            if (const auto* in = inputs[static_cast<size_t> (s)].get(); in == nullptr || in->rate != rate)
            {
                updateInputs();
                break;
            }
    for (int s = 0; s < controller.getNumStrips(); ++s)
        drainInput (s, t);
    for (const auto& r : renderer->take())
    {
        rendered (r);
        any = true;
    }

    for (int s = 0; s < controller.getNumStrips(); ++s)
    {
        any = scanStrip (s, false, t) || any;
        auto& st = strips[static_cast<size_t> (s)];
        if (! st.known)
            continue;
        const bool previewing = controller.isPreviewInProgress (s);

        // The trim cleared by someone else (a strip layout change): the match ends.
        if (const float slot = controller.getComparisonTrimDb (s, Slot::PresetSwitch); slot != st.appliedDb)
        {
            st.appliedDb = slot;
            st.sw.trimDb = slot;
            st.sw.matching = false;
            any = true;
        }

        // The programme's level (the strip's input as it arrives; without a
        // full window of it, the chain's own reading): the estimates' input
        // level follows its mean.
        const auto input = getInputLevel (s);
        if (input.has_value() != st.levelFromInput)
        {
            st.levels.clear(); // the tap's readings only, once it has them
            st.levelFromInput = input.has_value();
        }
        const auto level = input.has_value() ? input : programmeLevel (controller, s);
        if (level.has_value())
        {
            st.levels.add (0.0f, *level);
            const float mean = st.levels.meanLevel();
            if (! st.levelKnown || std::abs (mean - st.estimateLevel) >= kLevelStepLu)
            {
                st.estimateLevel = mean;
                st.levelKnown = true;
            }
            st.programmeAt = t;
        }

        if (previewing)
        {
            // The preview plays another sound in the bank: the tracked one
            // settles again after it (its earlier readings stay).
            st.sound.since = t;
        }
        else
        {
            // The playing sound's gain on the programme, once it has played
            // unchanged for the short-term window: the chain's short-term
            // output loudness less the strip input's, both over 3 s.
            const auto* in = inputs[static_cast<size_t> (s)].get();
            if (input.has_value() && in != nullptr && static_cast<double> (in->contiguous) >= kLiveSettleSeconds * in->rate
                && controller.isEnabled() && ! controller.isStripBypassed (s) && t - st.sound.since >= kLiveSettleSeconds)
            {
                const float out = controller.getChain (s).meters().shortTermLufs.load (std::memory_order_relaxed);
                if (std::isfinite (out) && out > -70.0f)
                    st.sound.live.add (out - *input, *input);
            }
            noteHeard (s);
        }

        if (st.sw.estimatePending)
            any = evaluate (s) || any;
        any = refine (s, t) || any;

        // The A/B's trim moved under a held match (its release on a load
        // came after this class's match): the match follows it.
        if (! previewing && matching && st.sw.matching && st.sw.known && ! st.sw.ended
            && controller.getComparisonTrimDb (s, Slot::Banks) != st.sw.banksAtApply)
        {
            applyTrim (s);
            any = true;
        }

        const bool shown = st.sw.serial != 0 && ! st.sw.ended && t - st.sw.at < kShowSeconds;
        if (shown != st.sw.shown)
        {
            st.sw.shown = shown;
            any = true;
        }

        // Estimates ahead, while programme arrives (its level steady: the tap's) and the sound has settled.
        if (! previewing && st.levelFromInput && st.levelKnown && t - st.programmeAt < 1.0 && t - st.sound.since >= kRequestAfterSeconds)
            requestAhead (s);
    }
    if (any)
        changed();
}

PresetSwitchLevel::Reading PresetSwitchLevel::getReading (int s) const
{
    Reading r;
    if (s < 0 || s >= controller.getNumStrips())
        return r;
    const auto& st = strips[static_cast<size_t> (s)];
    const auto& sw = st.sw;
    r.strip = s;
    r.stripName = controller.getStripName (s);
    r.serial = sw.serial;
    if (sw.serial == 0)
        return r;
    r.secondsAgo = now() - sw.at;
    r.shown = ! sw.ended && r.secondsAgo < kShowSeconds;
    r.known = sw.known;
    r.source = sw.known ? sw.source : Source::None;
    r.final = sw.source == Source::Live && sw.refined;
    r.pending = ! sw.known && ! sw.ended && (sw.estimatePending || sw.programmePending);
    r.improving = sw.known && ! sw.ended && sw.source == Source::Estimate && sw.programmePending;
    r.matching = matching && sw.matching;
    r.changeLu = sw.changeLu;
    r.trimDb = sw.trimDb;
    r.previousTrimDb = sw.fromTrimDb;
    r.levelLufs = sw.levelLufs;
    r.fromName = sw.fromName;
    r.toName = sw.toName;
    return r;
}

PresetSwitchLevel::Reading PresetSwitchLevel::getLatestShownReading() const
{
    Reading latest;
    for (int s = 0; s < controller.getNumStrips(); ++s)
        if (const auto r = getReading (s); r.shown && r.serial > latest.serial)
            latest = r;
    return latest;
}

float PresetSwitchLevel::getHeldTrimDb (int s) const
{
    return controller.getComparisonTrimDb (s, Slot::PresetSwitch);
}

float PresetSwitchLevel::getEstimateLevel (int s) const
{
    return s >= 0 && s < AudioEngineHost::kMaxStrips ? strips[static_cast<size_t> (s)].estimateLevel : PresetLoudnessEstimator::kDefaultLevelLufs;
}

// =============================================================================
// Texts
// =============================================================================
juce::String PresetSwitchLevel::shortText (const Reading& r, bool withStripName, bool compact)
{
    if (r.serial == 0)
        return {};
    juce::String t;
    if (withStripName)
        t << r.stripName << ": ";
    if (! r.known)
        return t + (r.pending ? "level change: measuring" + kEllipsis : juce::String ("level change unknown"));
    t << changeText (r);
    if (! compact)
        t << " vs " << r.fromName;
    if (turnedDown (r))
        t << kDot << (compact ? Theme::formatSignedDb (r.trimDb, 1) + " dB" : "turned down " + juce::String (-r.trimDb, 1) + " dB");
    else if (notRaised (r) && ! compact)
        t << kDot << "not raised";
    return t;
}

juce::String PresetSwitchLevel::describe (const Reading& r)
{
    if (r.serial == 0)
        return {};
    juce::String t;
    t << "Preset switch on the " << r.stripName << " strip, from " << r.fromName << " to " << r.toName << ": ";
    if (! r.known)
        return t + (r.pending ? juce::String ("measuring the level change...")
                              : juce::String ("the level change cannot be measured now (silence?)."));
    const auto amount = juce::String (std::abs (r.changeLu), 1);
    if (r.measured() ? std::abs (r.changeLu) < 0.05f : juce::roundToInt (std::abs (r.changeLu)) == 0)
        t << r.toName << " plays at about the same level as " << r.fromName;
    else
        t << r.toName << " is " << (r.measured() ? amount : "about " + juce::String (juce::roundToInt (std::abs (r.changeLu)))) << " LU "
          << (r.changeLu > 0.0f ? "louder" : "quieter") << " than " << r.fromName;
    if (r.source == Source::Live)
        t << " (measured by the strip's meters on what is playing).";
    else if (r.source == Source::Programme)
        t << " (measured on the last " << juce::String (juce::roundToInt (kSnapshotSeconds)) << " s of what is playing; the meters refine it from "
          << juce::String (kRefineFromSeconds, 1) << " s after the switch).";
    else
        t << " (estimated on reference music at the strip's input level, " << juce::String (juce::roundToInt (r.levelLufs))
          << " LUFS; measured on what is playing as soon as it can be).";
    if (turnedDown (r))
        t << " Turned down " << juce::String (-r.trimDb, 1)
          << " dB to the level heard before the switch; the match holds until the next preset switch, an A/B switch or the preset "
             "menu's Play at its own level.";
    else if (notRaised (r))
        t << " A quieter preset plays at its own level: it is never raised.";
    else if (! r.matching)
        t << " Not loudness matched: Settings > Processing > Match loudness on preset switch.";
    return t;
}

juce::String PresetSwitchLevel::holdText (float trimDb)
{
    if (! (trimDb < -0.05f))
        return {};
    return "level matched " + Theme::formatSignedDb (trimDb, 1) + " dB";
}

juce::String PresetSwitchLevel::describeHold (float trimDb, const juce::String& presetName)
{
    if (! (trimDb < -0.05f))
        return {};
    return (presetName.isNotEmpty() ? presetName : juce::String ("The strip")) + " plays " + juce::String (-trimDb, 1)
           + " dB down: matched to the level heard before the last preset switch (Settings > Processing > Match loudness on preset "
             "switch). The match holds until the next preset switch, an A/B switch or the preset menu's Play at its own level.";
}

// =============================================================================
// PresetLevelReadout
// =============================================================================
PresetLevelReadout::PresetLevelReadout()
{
    setTitle ("Preset level change");
    setInterceptsMouseClicks (true, false); // for the tooltip; a click does nothing
    setVisible (false);
    onAnnounce = [] (const juce::String& text)
    { juce::AccessibilityHandler::postAnnouncement (text, juce::AccessibilityHandler::AnnouncementPriority::medium); };
}

void PresetLevelReadout::show (const juce::String& fullText, const juce::String& compactText, const juce::String& sentenceText, bool isFaint,
                               bool announce)
{
    if (fullText.isEmpty())
    {
        clear();
        return;
    }
    if (fullText != full || compactText != compact || isFaint != faint)
    {
        full = fullText;
        compact = compactText;
        faint = isFaint;
        repaint();
    }
    if (sentenceText != sentence)
    {
        sentence = sentenceText;
        setTooltip (sentence);
        setTitle (sentence);
        if (auto* handler = getAccessibilityHandler())
            handler->notifyAccessibilityEvent (juce::AccessibilityEvent::titleChanged);
    }
    setVisible (true);
    if (announce && onAnnounce != nullptr)
        onAnnounce (sentence);
}

void PresetLevelReadout::clear()
{
    if (full.isEmpty() && ! isVisible())
        return;
    full = compact = sentence = {};
    faint = false;
    setTooltip ({});
    setTitle ("Preset level change");
    setVisible (false);
}

juce::Font PresetLevelReadout::textFont() const
{
    return Theme::font (9.5f, ! faint);
}

juce::String PresetLevelReadout::getDrawnText() const
{
    if (juce::GlyphArrangement::getStringWidth (textFont(), full) <= static_cast<float> (getWidth()))
        return full;
    return compact;
}

void PresetLevelReadout::paint (juce::Graphics& g)
{
    g.setFont (textFont());
    g.setColour (faint ? Palette::faint : Palette::muted);
    g.drawText (getDrawnText(), getLocalBounds(), juce::Justification::centred, true);
}

std::unique_ptr<juce::AccessibilityHandler> PresetLevelReadout::createAccessibilityHandler()
{
    return std::make_unique<juce::AccessibilityHandler> (*this, juce::AccessibilityRole::staticText);
}
} // namespace flub::app::ui
