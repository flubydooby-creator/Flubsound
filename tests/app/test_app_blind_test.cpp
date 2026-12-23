// App-level tests: the blind A/B/X test and the preset rating on a repeatable
// loop (docs/13 S14).
//
// * The rules (AbxTest, RatingTest): seeded, uniform hiding; the p-value, the
//   needed count and the power computed from the binomial distribution;
//   guessing gets 50 %, and passes as rarely as the p-value says.
// * The render (LoopRenderer): the seam is no louder than the programme, the
//   sides agree within 0.01 LU (target 0.1) on several programmes, identical
//   settings give identical samples.
// * The bench (ListeningBench) through the real host: what is heard is the
//   loop at the user's strip gain whatever comparison trims stand; the live
//   strip runs on underneath and is back bit for bit afterwards; nothing on
//   the audio thread allocates; a preset switch, an engine rebuild, a device
//   restart, silence and closing all end it with the live sound back.
// * The panel (AbxPanel): the whole run by keyboard, what a screen reader
//   hears never depends on X, the log file in the settings' own folder and
//   never when nothing is persisted.
#include "AppTestSupport.h"

#include "engine/EngineController.h"
#include "engine/ListeningBench.h"
#include "engine/TestSignalGenerator.h"
#include "ui/AbxPanel.h"
#include "ui/BlindTest.h"
#include "ui/Comparison.h"
#include "ui/MainComponent.h"

#include "flub/analysis/LoudnessMeter.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <functional>
#include <iostream>
#include <map>
#include <memory>
#include <vector>

using namespace flub::app;
using namespace flub::param;

namespace
{
using T = ui::AbxTest;
using Stage = ListeningBench::Stage;
using Page = ui::AbxPanel::Page;

EngineController::Options headlessOptions (const flubapptest::TempFolder& temp, bool persist = false)
{
    EngineController::Options o;
    o.openAudioDevice = false;
    o.restoreState = false;
    o.enableAppRouting = false;
    o.settingsFile = temp.file ("settings.xml");
    o.persistSettings = persist;
    o.foregroundAppFactory = [] { return std::unique_ptr<flub::platform::ForegroundApp>(); };
    return o;
}

/** A controller with one strip, a programme on it, and what is heard. */
struct Rig
{
    flubapptest::TempFolder temp;
    EngineController c;
    TestSignalGenerator source;
    std::vector<float> heard; // left channel of the output
    bool silent = false;

    struct Gate final : StripSignalSource
    {
        Rig& rig;
        explicit Gate (Rig& r) : rig (r) {}
        bool renderStrip (int strip, const flub::AudioBlock& block) override
        {
            const bool fed = rig.source.renderStrip (strip, block);
            if (rig.silent)
                block.clear();
            return fed;
        }
    } gate { *this };

    explicit Rig (const char* strip = "Music", int channels = 2, TestSignalGenerator::Programme programme = TestSignalGenerator::Programme::Music,
                  float gainDb = -6.0f, bool persist = false)
        : c (headlessOptions (temp, persist)), source (48000.0)
    {
        flub::StripConfig s;
        s.name = strip;
        s.inputChannels = channels;
        c.setStripLayout ({ s });
        c.setSelectedStrip (0);
        source.setProgramme (0, programme, gainDb);
    }

    const PresetInfo& preset (const char* name)
    {
        const auto* p = c.getPresetManager().findByName (name);
        REQUIRE (p != nullptr);
        return *p;
    }
    void load (const char* name)
    {
        juce::String error;
        REQUIRE (c.loadPreset (preset (name), 0, error));
    }
    /** Signature in both banks, Boost 0 in A and `boost` in B; A plays. */
    void boostBanks (float boost = 1.0f)
    {
        load ("Flubsound Signature");
        c.copyActiveToOtherBank (0);
        c.setActiveBank (Bank::A, 0);
        c.getParams (0).set (Bank::A, BoostIntensity, 0.0f);
        c.getParams (0).set (Bank::B, BoostIntensity, boost);
    }
    std::vector<LoopSide> bankSides()
    {
        return { { "A", ui::comparisonValues (c.getParams (0), Bank::A), false }, { "B", ui::comparisonValues (c.getParams (0), Bank::B), false } };
    }

    void play (int frames, int block = 480)
    {
        std::vector<float> l (static_cast<size_t> (block)), r (static_cast<size_t> (block));
        const std::array<float*, 2> out { l.data(), r.data() };
        for (int done = 0; done < frames; done += block)
        {
            const int n = std::min (block, frames - done);
            c.getHost().renderOffline (gate, n, out.data(), 2);
            heard.insert (heard.end(), l.begin(), l.begin() + n);
        }
    }
    /** Plays on and polls until the bench (or the panel's bench) is at `stage` or has ended. */
    bool runTo (ListeningBench& bench, Stage stage, const std::function<void()>& poll)
    {
        const auto deadline = juce::Time::getMillisecondCounter() + 20000;
        while (bench.getStage() != stage && bench.getStage() != Stage::Ended && juce::Time::getMillisecondCounter() < deadline)
        {
            play (4800);
            poll();
            if (bench.getStage() == Stage::Preparing)
                juce::Thread::sleep (2);
        }
        return bench.getStage() == stage;
    }
    bool runTo (ListeningBench& bench, Stage stage) { return runTo (bench, stage, [&bench] { bench.poll(); }); }
};

float loudness (const std::vector<float>& x, size_t from, size_t to)
{
    flub::LoudnessMeter meter;
    meter.prepare (48000.0, 2);
    std::vector<float> copy (x.begin() + static_cast<std::ptrdiff_t> (from), x.begin() + static_cast<std::ptrdiff_t> (to));
    const std::array<float*, 2> ch { copy.data(), copy.data() };
    for (size_t k = 0; k < copy.size(); k += 4096)
        meter.process (flub::AudioBlock (ch.data(), 2, static_cast<int> (std::min<size_t> (4096, copy.size() - k)), static_cast<int> (k)));
    return meter.getIntegratedLufs();
}

float largestStep (const std::vector<float>& x, size_t from, size_t to)
{
    float step = 0.0f;
    for (size_t k = std::max<size_t> (1, from); k < to; ++k)
        step = std::max (step, std::abs (x[k] - x[k - 1]));
    return step;
}

/** The whole answer key by sound: X is A or B, as the panel's current trial has it. */
void answerRight (ui::AbxPanel& panel, bool right = true)
{
    const bool hidesA = panel.getTest()->hidesA (panel.getTest()->getTrial());
    CHECK (panel.keyPressed (juce::KeyPress (hidesA == right ? '1' : '2')));
    CHECK (panel.keyPressed (juce::KeyPress (juce::KeyPress::returnKey)));
}
} // namespace

// =============================================================================
// The rules
// =============================================================================
TEST_CASE ("App blind test: the A/B/X test hides a random side behind X from its seed and scores the answers with the binomial p-value (S14)")
{
    CHECK (std::abs (T::pValue (10, 10) - 1.0 / 1024.0) < 1.0e-12);
    CHECK (std::abs (T::pValue (7, 10) - 176.0 / 1024.0) < 1.0e-12);
    CHECK (std::abs (T::pValue (9, 12) - 299.0 / 4096.0) < 1.0e-12);
    CHECK (T::pValue (0, 10) == 1.0);
    CHECK (T::pValue (3, 0) == 1.0);

    T a (12, 1234), b (12, 1234), other (12, 99);
    int differences = 0, as = 0;
    for (int i = 0; i < 12; ++i)
    {
        CHECK (a.hidesA (i) == b.hidesA (i)); // the seed decides
        differences += a.hidesA (i) != other.hidesA (i) ? 1 : 0;
        as += a.hidesA (i) ? 1 : 0;
    }
    CHECK (differences > 0);
    CHECK (as > 0 && as < 12);

    T test (10, 42);
    CHECK (! test.next()); // nothing marked
    for (int i = 0; i < 10; ++i)
    {
        CHECK (test.getTrial() == i);
        CHECK (test.sideFor (T::Choice::A) == 0);
        CHECK (test.sideFor (T::Choice::B) == 1);
        CHECK (test.sideFor (T::Choice::X) == (test.hidesA (i) ? 0 : 1));
        test.mark (! test.hidesA (i)); // a slip ...
        test.mark (test.hidesA (i));   // ... corrected before going on
        CHECK (test.getMarked() == test.hidesA (i));
        CHECK (test.next());
        CHECK (! test.getMarked().has_value());
    }
    CHECK (test.isFinished());
    CHECK (test.getCorrect() == 10);
    CHECK (test.describeResult().startsWith ("10 of 10 right. Guessing gets that many in less than 0.1 % of tests, so you can hear a difference"));
    test.mark (true); // after the end: ignored
    CHECK (! test.next());
    CHECK (test.getTrial() == 10);
}

TEST_CASE ("App blind test: the needed count and the power are computed, and the result says what a miss means (S14)")
{
    // docs/13 S14: 15 % at 10 trials, 45 % at 16, 51 % at 25 for a listener who is right 70 % of the time.
    const std::array<std::array<double, 4>, 4> expected { { { 10, 9, 0.0107, 0.1493 }, { 16, 12, 0.0384, 0.4499 }, { 20, 15, 0.0207, 0.4164 }, { 25, 18, 0.0216, 0.5118 } } };
    for (const auto& e : expected)
    {
        const int trials = static_cast<int> (e[0]), needed = T::neededCorrect (trials);
        CHECK (needed == static_cast<int> (e[1]));
        CHECK_NEAR (T::pValue (needed, trials), e[2], 0.0001);
        CHECK (T::pValue (needed - 1, trials) >= T::kLevel);
        CHECK_NEAR (T::power (trials), e[3], 0.0001);
        std::cerr << "    " << trials << " trials: " << needed << " needed, guessing " << 100.0 * T::pValue (needed, trials) << " %, right 70 % of the time: "
                  << 100.0 * T::power (trials) << " %\n";
    }
    CHECK (T::neededCorrect (4) == 5); // 4 of 4 is still 6 % by guessing: no result is possible
    CHECK (T::power (4) == 0.0);
    CHECK_NEAR (T::power (16, 0.5), T::pValue (12, 16), 1.0e-9); // someone who guesses
    CHECK (T::power (16, 0.95) > 0.99);

    CHECK (T::describePower (16)
           == "You need 12 of 16 right (guessing gets there in 3.8 % of tests). Someone who is right 70 % of the time passes in 45 % of tests.");
    const auto miss = T::describeResult (9, 16, 16);
    CHECK (miss.startsWith ("9 of 16 right. Guessing gets that many in 40 % of tests, so this shows no difference you can hear reliably."));
    CHECK (miss.contains ("does not prove that they sound the same"));
    CHECK (miss.contains ("only 45 % of such tests"));
    CHECK (T::describeResult (11, 16, 16).contains ("no difference you can hear reliably")); // p = 0.105
    CHECK (T::describeResult (12, 16, 16).contains ("you can hear a difference"));
    CHECK (T::describeResult (5, 6, 16) == "Stopped after 6 of 16 trials (5 right). A test that was stopped early is not a result.");
}

TEST_CASE ("App blind test: answers that do not depend on the sound get 50 % right and pass as rarely as the p-value says (S14)")
{
    // Identical sides: nothing to go by. Three listeners: a coin, "always A", "always the other one".
    juce::Random coin (20261223);
    for (const int listener : { 0, 1, 2 })
    {
        int right = 0, passed = 0;
        constexpr int kTests = 4000, kTrials = 16;
        for (int i = 0; i < kTests; ++i)
        {
            T test (kTrials, 1000003LL * i + listener);
            for (int t = 0; t < kTrials; ++t)
            {
                test.mark (listener == 0 ? coin.nextBool() : listener == 1 ? true : t % 2 == 0);
                test.next();
            }
            right += test.getCorrect();
            passed += T::pValue (test.getCorrect(), kTrials) < T::kLevel ? 1 : 0;
        }
        const double share = right / static_cast<double> (kTests * kTrials), passes = passed / static_cast<double> (kTests);
        std::cerr << "    listener " << listener << ": " << 100.0 * share << " % right, " << 100.0 * passes << " % of tests passed (expected 50 / 3.84)\n";
        CHECK_NEAR (share, 0.5, 4.0 * 0.5 / std::sqrt (static_cast<double> (kTests * kTrials)));
        CHECK_NEAR (passes, 0.0384, 4.0 * std::sqrt (0.0384 * 0.9616 / kTests));
    }
}

TEST_CASE ("App blind test: the rating hides the order, wants every sound heard and rated, and sorts the result (S14)")
{
    // Every order equally likely, and the same from the same seed.
    std::map<std::vector<int>, int> orders;
    for (int64_t seed = 0; seed < 6000; ++seed)
    {
        const ui::RatingTest r (3, seed), again (3, seed);
        std::vector<int> order;
        for (int i = 0; i < 3; ++i)
        {
            CHECK (r.sideAt (i) == again.sideAt (i));
            order.push_back (r.sideAt (i));
        }
        ++orders[order];
    }
    CHECK (orders.size() == 6);
    for (const auto& [order, count] : orders)
        CHECK (count > 1000 - 120 && count < 1000 + 120); // 4 standard deviations

    ui::RatingTest r (4, 5);
    for (int i = 0; i < 4; ++i)
    {
        CHECK (! r.isComplete());
        CHECK (! r.reveal());
        r.rate (i, i == 0 ? 150 : 30 + 10 * i); // clamped
        if (i != 2)
            r.notePlayed (i);
    }
    CHECK (! r.isComplete()); // sound 3 was never played
    r.notePlayed (2);
    CHECK (r.reveal());
    r.rate (1, 99); // too late
    const auto rows = r.getRows();
    REQUIRE (rows.size() == 4);
    CHECK (rows[0].rating == 100 && rows[0].position == 0 && rows[0].side == r.sideAt (0));
    CHECK (rows[1].rating == 60 && rows[2].rating == 50 && rows[3].rating == 40);
}

TEST_CASE ("App blind test: a run is saved as JSON, reads back, is never overwritten, and copies as text (S14)")
{
    const flubapptest::TempFolder temp;
    ui::ListeningRecord r;
    r.time = juce::Time (2026, 11, 23, 15, 30, 12);
    r.strip = "Music";
    r.loopSeconds = 15.0;
    r.sampleRate = 48000.0;
    r.spreadLu = 0.004f;
    std::vector<float> values (static_cast<size_t> (kNumParams), 0.25f);
    const auto hash = ui::valuesHash (values, false);
    CHECK (hash.length() == 16);
    CHECK (hash == ui::valuesHash (values, false));
    CHECK (hash != ui::valuesHash (values, true));
    values.back() = 0.2500001f;
    CHECK (hash != ui::valuesHash (values, false));
    r.sides = { { "A: Late Night (changed)", hash, -23.5f, 0.0f }, { "B", ui::valuesHash (values, false), -14.25f, -9.25f } };
    r.trials = 10;
    for (int i = 0; i < 10; ++i)
        r.answers.push_back ({ i % 3 == 0, i % 3 == 0 || i == 1 });

    const auto folder = temp.file ("Listening");
    juce::String error;
    const auto file = r.save (folder, error);
    CHECK (error.isEmpty());
    CHECK (file.getFileName() == "blind-test-2026-12-23-153012.json");
    const auto second = r.save (folder, error);
    CHECK (second.getFileName() == "blind-test-2026-12-23-153012-2.json");
    CHECK (folder.getNumberOfChildFiles (juce::File::findFiles) == 2);

    const auto back = ui::ListeningRecord::load (file);
    REQUIRE (back.has_value());
    CHECK (back->kind == r.kind);
    CHECK (back->time == r.time);
    CHECK (back->strip == "Music");
    CHECK (back->loopSeconds == 15.0);
    CHECK (back->sampleRate == 48000.0);
    CHECK_NEAR (back->spreadLu, 0.004f, 1.0e-6f);
    REQUIRE (back->sides.size() == 2);
    CHECK (back->sides[0].name == r.sides[0].name);
    CHECK (back->sides[1].hash == r.sides[1].hash);
    CHECK_NEAR (back->sides[1].trimDb, -9.25f, 1.0e-6f);
    CHECK (back->trials == 10);
    CHECK (back->getCorrect() == 9);
    CHECK (back->isComplete());
    CHECK (back->toText() == r.toText());
    const auto json = juce::JSON::parse (file.loadFileAsString());
    CHECK (static_cast<int> (json["correct"]) == 9);
    CHECK_NEAR (static_cast<double> (json["pValue"]), 11.0 / 1024.0, 1.0e-9);
    CHECK_NEAR (static_cast<double> (json["powerAt70Percent"]), 0.1493, 0.0001);

    const auto text = r.toText();
    CHECK (text.contains ("Music strip, 15 s loop"));
    CHECK (text.contains ("A: Late Night (changed) [" + hash + "], -23.5 LUFS, turned down 0.00 dB"));
    CHECK (text.contains ("Trials (X / answer): A/A B/A B/B"));
    CHECK (text.contains ("9 of 10 right. Guessing gets that many in 1.1 % of tests"));

    // Stopped early: no p-value.
    r.answers.resize (4);
    CHECK (! r.isComplete());
    CHECK (! r.toVar().hasProperty ("pValue"));
    CHECK (r.describe().contains ("not a result"));

    // A rating.
    ui::ListeningRecord rating;
    rating.kind = ui::ListeningRecord::Kind::Rating;
    rating.time = r.time;
    rating.strip = "Music";
    rating.sides = { { "Synthwave", "1", -12.0f, -1.0f }, { "Late Night", "2", -13.0f, 0.0f }, { "No processing (bypass)", "3", -13.0f, 0.0f } };
    rating.ratings = { { 0, 2, 80 }, { 2, 0, 50 }, { 1, 1, 50 } };
    CHECK (rating.describe().startsWith ("1 of 2 presets came out above the unprocessed sound.")); // a tie is not above
    CHECK (rating.describe().contains ("One listener, one loop"));
    const auto ratingFile = rating.save (folder, error);
    CHECK (ratingFile.getFileName().startsWith ("preset-rating-"));
    const auto ratingBack = ui::ListeningRecord::load (ratingFile);
    REQUIRE (ratingBack.has_value());
    CHECK (ratingBack->ratings.size() == 3);
    CHECK (ratingBack->ratings[0].position == 2 && ratingBack->ratings[0].rating == 80);
    CHECK (ratingBack->toText() == rating.toText());

    // Not a log, and no folder.
    const auto other = temp.file ("other.json");
    REQUIRE (other.replaceWithText ("{ \"format\": \"flubsound-preset\", \"version\": 1 }"));
    CHECK (! ui::ListeningRecord::load (other).has_value());
    CHECK (! ui::ListeningRecord::load (temp.file ("missing.json")).has_value());
    CHECK (r.save (juce::File(), error) == juce::File());
    CHECK (error.isNotEmpty());
}

// =============================================================================
// The render
// =============================================================================
namespace
{
/** `seconds` + the tail of a programme on `channels` channels, as the bench records it. */
std::shared_ptr<flub::LoopCapture> record (TestSignalGenerator::Programme programme, int channels, double seconds, double rate, float gainDb = -6.0f)
{
    TestSignalGenerator source (rate);
    source.setProgramme (0, programme, gainDb);
    auto cap = std::make_shared<flub::LoopCapture>();
    cap->prepare (channels, static_cast<int> (seconds * rate) + LoopRenderer::tailFrames (rate));
    flub::AudioBuffer block (channels, 512);
    while (! cap->isComplete())
    {
        source.renderStrip (0, block.block());
        cap->write (block.block().ch.data(), channels, 512);
    }
    return cap;
}

std::vector<float> presetValues (const char* name, float boost)
{
    const flubapptest::TempFolder temp;
    EngineController c (headlessOptions (temp));
    const auto* p = c.getPresetManager().findByName (name);
    REQUIRE (p != nullptr);
    juce::String error;
    REQUIRE (c.loadPreset (*p, 0, error));
    c.getParams (0).set (BoostIntensity, boost);
    return ui::comparisonValues (c.getParams (0), c.getParams (0).getActiveBank());
}

void checkMatch (const char* what, TestSignalGenerator::Programme programme, int channels, double rate, float gainDb, const char* first, float boostA,
                 const char* second, float boostB, double seconds = 2.0)
{
    LoopRenderer::Job job;
    job.recording = record (programme, channels, seconds, rate, gainDb);
    job.loopFrames = static_cast<int> (seconds * rate);
    job.sampleRate = rate;
    job.blockSize = 512;
    job.sides = { { "A", presetValues (first, boostA), false }, { "B", presetValues (second, boostB), false } };
    const auto start = std::chrono::steady_clock::now();
    const auto result = LoopRenderer::run (job);
    const auto took = std::chrono::duration<double> (std::chrono::steady_clock::now() - start).count();
    REQUIRE (result.loops != nullptr);
    REQUIRE (result.loops->loops.size() == 2);
    // Measured again here, as heard: ten turns of the loop, not the renderer's one.
    std::array<float, 2> lufs {};
    for (size_t i = 0; i < 2; ++i)
    {
        auto loop = result.loops->loops[i];
        CHECK (loop.getNumSamples() == job.loopFrames);
        flub::LoudnessMeter meter;
        meter.prepare (rate, 2);
        for (int round = 0; round < 10; ++round)
            meter.process (loop.block());
        lufs[i] = meter.getIntegratedLufs();
        CHECK (result.levels[i].trimDb <= 0.0f); // nothing is turned up
    }
    std::cerr << "    " << what << ": as rendered " << result.levels[0].lufs << " / " << result.levels[1].lufs << " LUFS, trims " << result.levels[0].trimDb
              << " / " << result.levels[1].trimDb << " dB, spread " << result.spreadLu << " LU, over ten turns " << std::abs (lufs[0] - lufs[1])
              << " LU; rendered in " << took << " s\n";
    CHECK (std::min (-result.levels[0].trimDb, -result.levels[1].trimDb) == 0.0f); // the quieter side as it is
    CHECK (result.spreadLu <= LoopRenderer::kMatchToleranceLu);
    CHECK (std::abs (lufs[0] - lufs[1]) <= 0.03f); // target 0.1 (aim 0.01, on the loop's own measure)
}
} // namespace

TEST_CASE ("App blind test: the sides are matched within 0.01 LU (S14) - Signature Boost 0 / 100, music")
{
    checkMatch ("music at -6 dB", TestSignalGenerator::Programme::Music, 2, 48000.0, -6.0f, "Flubsound Signature", 0.0f, "Flubsound Signature", 1.0f);
}
TEST_CASE ("App blind test: the sides are matched within 0.01 LU (S14) - Late Night / Club Loud, quiet music")
{
    checkMatch ("music at -24 dB", TestSignalGenerator::Programme::Music, 2, 48000.0, -24.0f, "Late Night Low Volume", 0.5f, "Club Loud", 1.0f);
}
TEST_CASE ("App blind test: the sides are matched within 0.01 LU (S14) - Competitive FPS / Night Mode Gaming, 7.1 game")
{
    checkMatch ("7.1 game scene at -3 dB", TestSignalGenerator::Programme::Game71, 8, 48000.0, -3.0f, "Competitive FPS", 0.6f, "Night Mode Gaming", 0.6f);
}
TEST_CASE ("App blind test: the sides are matched within 0.01 LU (S14) - 44.1 kHz music")
{
    checkMatch ("music at 44.1 kHz", TestSignalGenerator::Programme::Music, 2, 44100.0, -9.0f, "Synthwave", 0.6f, "Bass Head", 0.6f);
}
TEST_CASE ("App blind test: the sides are matched within 0.01 LU (S14) - 96 kHz music")
{
    checkMatch ("music at 96 kHz", TestSignalGenerator::Programme::Music, 2, 96000.0, -9.0f, "Flubsound Signature", 0.6f, "Wide Stage", 0.6f, 1.0);
}
TEST_CASE ("App blind test: the sides are matched within 0.01 LU (S14) - 192 kHz music")
{
    checkMatch ("music at 192 kHz", TestSignalGenerator::Programme::Music, 2, 192000.0, -9.0f, "Flubsound Signature", 0.6f, "Punchy Pop", 0.6f, 0.6);
}

TEST_CASE ("App blind test: the loop runs round without a break at the seam, and equal settings give equal samples (S14)")
{
    // A steady tone whose period does not fit the loop: without the blends the
    // seam would be a jump of up to twice its amplitude.
    constexpr int kFrames = 48000 + 77;
    const int tail = LoopRenderer::tailFrames (48000.0);
    flub::LoopCapture cap;
    cap.prepare (2, kFrames + tail);
    flub::AudioBuffer tone (2, kFrames + tail);
    for (int k = 0; k < tone.getNumSamples(); ++k)
        for (int c = 0; c < 2; ++c)
            tone.channel (c)[k] = 0.25f * std::sin (6.2831853f * 311.0f * static_cast<float> (k) / 48000.0f + static_cast<float> (c));
    cap.write (tone.block().ch.data(), 2, tone.getNumSamples());
    const auto period = LoopRenderer::makePeriodic (cap.getAudio(), kFrames, 48000.0);
    const float step = 0.25f * 6.2831853f * 311.0f / 48000.0f;
    CHECK (std::abs (period.channel (0)[0] - period.channel (0)[kFrames - 1]) <= 1.6f * step);
    CHECK (std::abs (tone.channel (1)[0] - tone.channel (1)[kFrames - 1]) > 10.0f * step); // the raw loop would jump
    CHECK (std::abs (period.channel (1)[0] - period.channel (1)[kFrames - 1]) <= 1.6f * step);

    for (const char* name : { "Flubsound Signature", "Late Night Low Volume" })
    {
        const LoopSide side { "A", presetValues (name, 0.6f), false };
        flub::AudioBuffer out, again;
        juce::String error;
        REQUIRE (LoopRenderer::renderSide (period, side, {}, 48000.0, 480, out, error));
        REQUIRE (LoopRenderer::renderSide (period, side, {}, 48000.0, 480, again, error));
        std::vector<float> twice (out.channel (0), out.channel (0) + kFrames);
        CHECK (std::equal (twice.begin(), twice.end(), again.channel (0)));
        twice.insert (twice.end(), out.channel (0), out.channel (0) + kFrames);
        const float within = largestStep (twice, 12000, 36000), seam = largestStep (twice, kFrames - 10, kFrames + 10);
        std::cerr << "    " << name << ": largest step in the loop " << within << ", at the seam " << seam << "\n";
        CHECK (seam <= 1.1f * within);
    }
}

TEST_CASE ("App blind test: the unprocessed side is the recording itself, sample for sample, whatever latency the strip has (S14)")
{
    // So all sides of a loop are on one time line, and the hidden bypass is honest.
    const auto cap = record (TestSignalGenerator::Programme::Music, 2, 1.0, 48000.0, -12.0f);
    const auto period = LoopRenderer::makePeriodic (cap->getAudio(), 48000, 48000.0);
    auto values = presetValues ("Flubsound Signature", 0.6f);
    values[static_cast<size_t> (BypassAll)] = 1.0f;
    for (const auto profile : { LatencyProfileValue::Quality, LatencyProfileValue::Balanced, LatencyProfileValue::LowLatency })
        for (const bool cleanup : { false, true })
        {
            values[static_cast<size_t> (LatencyProfile)] = static_cast<float> (static_cast<int> (profile));
            LoopChainState state;
            state.voiceCleanup = cleanup; // the Chat strip's neural voice cleanup: 20 ms more
            flub::AudioBuffer out;
            juce::String error;
            REQUIRE (LoopRenderer::renderSide (period, { "bypass", values, false }, state, 48000.0, 480, out, error));
            float worst = 0.0f;
            for (int c = 0; c < 2; ++c)
                for (int k = 0; k < 48000; ++k)
                    worst = std::max (worst, std::abs (out.channel (c)[k] - period.channel (c)[k]));
            std::cerr << "    profile " << static_cast<int> (profile) << (cleanup ? " with" : " without") << " voice cleanup: off by at most " << worst << "\n";
            CHECK (worst <= 1.0e-6f);
        }
}

/** The recording's loop fed to the running strip, over and over: its second
    turn is what the renderer makes of it (it runs in on the first). 4 s, not
    the bench's 10 to 20 s: long enough for the slowest stage to forget how it
    started (the width guard's 1.5 s averages, docs/13 S05). With 2 s it had
    not: -79 / -53 dB at Boost 50 / 100, -104 / -106 dB with the spatial stage
    held off. 4 s reads -108 / -107 dB, 10 s -111 / -109 dB. */
static void checkSideAgainstLiveStrip (float boost)
{
    constexpr int kFrames = 4 * 48000;
    const auto cap = record (TestSignalGenerator::Programme::Music, 2, 4.0, 48000.0, -9.0f);
    const auto period = LoopRenderer::makePeriodic (cap->getAudio(), kFrames, 48000.0);
    struct LoopSource final : StripSignalSource
    {
        const flub::AudioBuffer& loop;
        int pos = 0;
        explicit LoopSource (const flub::AudioBuffer& l) : loop (l) {}
        bool renderStrip (int, const flub::AudioBlock& block) override
        {
            for (int k = 0; k < block.numSamples; ++k, pos = (pos + 1) % loop.getNumSamples())
                for (int c = 0; c < 2; ++c)
                    block.channel (c)[k] = loop.channel (c)[pos];
            return true;
        }
    };
    // (Protection Off, the default. At Normal and Strict the protection loop
    // learns anew in the run-in and goes on for up to a minute, so the loop is
    // only near the live strip: measured -18 to -41 dB on 10 and 20 s loops at
    // Boost 50 and 100.)
    {
        Rig rig;
        rig.load ("Flubsound Signature");
        rig.c.getParams (0).set (BoostIntensity, boost);
        flub::PersonalProfile personal;
        personal.enabled = true;
        personal.bandDb[0][2] = 6.0f;
        rig.c.setPersonalProfile (personal);
        rig.c.getHost().prepareOffline (48000.0, 480); // fresh chains with all of it
        const auto state = LoopChainState::of (rig.c, 0);
        CHECK (state.protection == rig.c.getProtectionStrength());
        CHECK (state.personal.enabled);
        LoopSource source (period);
        std::vector<float> l (480), r (480);
        const std::array<float*, 2> out { l.data(), r.data() };
        for (int k = 0; k < 2 * kFrames + 4800; k += 480)
        {
            rig.c.getHost().renderOffline (source, 480, out.data(), 2);
            rig.heard.insert (rig.heard.end(), l.begin(), l.end());
        }
        flub::AudioBuffer side;
        juce::String error;
        REQUIRE (LoopRenderer::renderSide (period, { "A", ui::comparisonValues (rig.c.getParams (0), Bank::A), rig.c.getSmartMacros (0) }, state, 48000.0, 480, side, error));
        const auto latency = static_cast<size_t> (rig.c.getChain (0).getLatencySamples() + rig.c.getHost().getMixEngine().getMasterLatencySamples());
        double difference = 0.0, power = 0.0;
        for (size_t k = 4800; k < static_cast<size_t> (kFrames); ++k) // past the blend at the seam
        {
            const double live = rig.heard[static_cast<size_t> (kFrames) + latency + k], loop = side.channel (0)[k];
            difference += (live - loop) * (live - loop);
            power += live * live;
        }
        const double db = 10.0 * std::log10 (difference / power + 1.0e-20);
        std::cerr << "    Boost " << boost << ": the loop differs from the live strip by " << db << " dB re its level\n";
        CHECK (power > 1.0);
        CHECK (db < -90.0);
    }
}

TEST_CASE ("App blind test: a side sounds like the live strip with the same settings (S14) - Boost 50")
{
    checkSideAgainstLiveStrip (0.5f);
}

TEST_CASE ("App blind test: a side sounds like the live strip with the same settings (S14) - Boost 100")
{
    checkSideAgainstLiveStrip (1.0f);
}

// =============================================================================
// The bench through the host
// =============================================================================
TEST_CASE ("App blind test: the loops play in the strip's place at the user's gain, X included, and the live sound is back bit for bit (S14)")
{
    Rig rig, plain; // plain: the same programme with no test
    for (auto* r : { &rig, &plain })
    {
        r->boostBanks();
        r->c.setStripGainDb (0, -6.0f);
        r->c.setComparisonTrimDb (0, -4.0f); // a matched A/B's trim stands
    }
    ListeningBench bench (rig.c, 0);
    CHECK (bench.getStage() == Stage::Idle);
    bench.start (rig.bankSides(), 1.0);
    CHECK (bench.getStage() == Stage::Recording);
    REQUIRE (rig.runTo (bench, Stage::Playing));
    CHECK (bench.getSpreadLu() <= 0.01f);
    CHECK (rig.c.areComparisonsHeld (0));
    CHECK (rig.c.getTotalComparisonTrimDb (0) == -4.0f); // kept, not applied
    const auto before = rig.heard.size(); // everything so far was the live programme
    plain.play (static_cast<int> (before));
    CHECK (rig.heard == plain.heard);

    // Loop 0 from its first sample, then a switch to the side "X" hides.
    const auto& loops = bench.getPlayer()->getLoops()->loops;
    bench.play (0);
    rig.play (48000);
    const int latency = rig.c.getHost().getMixEngine().getMasterLatencySamples();
    const auto gain = flub::dbToGain (-6.0f);
    const auto loopStart = before + 480 + 1920 + static_cast<size_t> (latency); // the live fade and the gap
    for (size_t k = 2000; k < 40000; k += 7)
        CHECK_NEAR (rig.heard[loopStart + k], gain * loops[0].channel (0)[k], 1.0e-5f);
    bench.play (1);
    // (A press is `latency` ahead of what is heard: the master limiter's look-ahead.)
    const auto press = rig.heard.size() - loopStart + static_cast<size_t> (latency), length = static_cast<size_t> (loops[1].getNumSamples());
    rig.play (4800);
    for (size_t k = 240; k < 4000; k += 3) // 5 ms on, the other side at the same place of the loop
        CHECK_NEAR (rig.heard[loopStart + press + k], gain * loops[1].channel (0)[(press + k) % length], 1.0e-5f);

    // The end: a fade out, the gap, the live strip as if nothing had been.
    CHECK (rig.c.getHost().getListeningSlot().isPlaying());
    bench.end();
    CHECK (! rig.c.areComparisonsHeld (0));
    const auto ended = rig.heard.size();
    rig.play (24000);
    plain.play (static_cast<int> (rig.heard.size() - plain.heard.size()));
    const auto settled = ended + 120 + 1920 + 480 + static_cast<size_t> (latency) + 2400;
    CHECK (std::equal (rig.heard.begin() + static_cast<std::ptrdiff_t> (settled), rig.heard.end(), plain.heard.begin() + static_cast<std::ptrdiff_t> (settled)));
    CHECK (largestStep (rig.heard, ended, settled) <= 1.5f * largestStep (plain.heard, ended - 24000, settled));
    rig.c.getHost().getListeningSlot().collect();
    CHECK (rig.c.getHost().getListeningSlot().isEmpty()); // nothing held once closed
}

namespace
{
/** The loops on strip 0 beside a live strip 1, at one device rate and block:
    what is heard is strip 1 as without a test plus the loop, sample for sample. */
void checkBeside (double rate, int block, const char* name, int channels, TestSignalGenerator::Programme programme)
{
    const flubapptest::TempFolder temp, tempPlain;
    EngineController c (headlessOptions (temp)), plain (headlessOptions (tempPlain));
    TestSignalGenerator source (rate), sourcePlain (rate);
    flub::StripConfig first, second;
    first.name = name;
    first.inputChannels = channels;
    second.name = "System";
    second.inputChannels = 2;
    for (auto* e : { &c, &plain })
    {
        e->setStripLayout ({ first, second });
        e->getHost().prepareOffline (rate, block);
    }
    for (auto* s : { &source, &sourcePlain })
    {
        s->setProgramme (0, programme, -12.0f);
        s->setProgramme (1, TestSignalGenerator::Programme::Music, -24.0f);
    }
    std::vector<float> heard, beside;
    const auto play = [block] (EngineController& e, TestSignalGenerator& s, std::vector<float>& to, int frames)
    {
        std::vector<float> l (static_cast<size_t> (block)), r (static_cast<size_t> (block));
        const std::array<float*, 2> out { l.data(), r.data() };
        for (int done = 0; done < frames; done += block)
        {
            e.getHost().renderOffline (s, block, out.data(), 2);
            to.insert (to.end(), l.begin(), l.end());
        }
    };
    auto a = ui::comparisonValues (c.getParams (0), Bank::A), b = a;
    b[static_cast<size_t> (BypassAll)] = 1.0f;
    ListeningBench bench (c, 0);
    bench.start ({ { "A", a, false }, { "B", b, false } }, 1.0);
    const auto deadline = juce::Time::getMillisecondCounter() + 20000;
    while (bench.getStage() != Stage::Playing && bench.getStage() != Stage::Ended && juce::Time::getMillisecondCounter() < deadline)
    {
        play (c, source, heard, bench.getStage() == Stage::Recording ? static_cast<int> (0.2 * rate) : block);
        bench.poll();
        if (bench.getStage() == Stage::Preparing)
            juce::Thread::sleep (5);
    }
    REQUIRE (bench.getStage() == Stage::Playing);
    const auto started = heard.size();
    bench.play (0);
    play (c, source, heard, static_cast<int> (0.25 * rate));

    // Without the test, with strip 0 muted.
    plain.setStripMuted (0, true);
    play (plain, sourcePlain, beside, static_cast<int> (heard.size()));
    const auto frames = [rate] (double ms) { return static_cast<size_t> (std::lround (ms * 0.001 * rate)); };
    const auto loopStart = started + frames (10.0) + frames (40.0) + static_cast<size_t> (c.getHost().getMixEngine().getMasterLatencySamples());
    const auto& loop = bench.getPlayer()->getLoops()->loops[0];
    float worst = 0.0f, loudest = 0.0f;
    for (size_t k = frames (5.0); loopStart + k < heard.size(); ++k)
    {
        loudest = std::max (loudest, std::abs (heard[loopStart + k]));
        worst = std::max (worst, std::abs (heard[loopStart + k] - beside[loopStart + k] - loop.channel (0)[k % static_cast<size_t> (loop.getNumSamples())]));
    }
    std::cerr << "    " << rate << " Hz, " << block << "-sample blocks, " << channels << " channels: peak " << flubapptest::gainToDb (loudest)
              << " dBFS, off by at most " << worst << "\n";
    CHECK (loudest > 0.02f);
    CHECK (loudest < 0.89f); // the master limiter stays out of the comparison
    CHECK (worst <= 1.0e-5f);
}
} // namespace

TEST_CASE ("App blind test: the other strips play on untouched beside the loop (S14) - 44.1 kHz, blocks of 64")
{
    checkBeside (44100.0, 64, "Music", 2, TestSignalGenerator::Programme::Music);
}
TEST_CASE ("App blind test: the other strips play on untouched beside the loop (S14) - 48 kHz, blocks of 480, 7.1")
{
    checkBeside (48000.0, 480, "Game", 8, TestSignalGenerator::Programme::Game71);
}
TEST_CASE ("App blind test: the other strips play on untouched beside the loop (S14) - 96 kHz, blocks of 4096")
{
    checkBeside (96000.0, 4096, "Music", 2, TestSignalGenerator::Programme::Music);
}

TEST_CASE ("App blind test: nothing on the audio thread allocates or locks while recording, playing, switching and ending (S14)")
{
    Rig rig;
    rig.boostBanks();
    std::array<float, 480> l {}, r {};
    const std::array<float*, 2> out { l.data(), r.data() };
    int64_t allocations = 0, locks = 0;
    const auto block = [&] (int count)
    {
        for (int i = 0; i < count; ++i)
        {
            const flubapptest::RealtimeProbe probe;
            rig.c.getHost().renderOffline (rig.source, 480, out.data(), 2);
            allocations += probe.allocations() + probe.deallocations();
            locks += probe.locks();
        }
    };
    ListeningBench bench (rig.c, 0);
    bench.start (rig.bankSides(), 1.0);
    const auto deadline = juce::Time::getMillisecondCounter() + 20000;
    while (bench.getStage() != Stage::Playing && juce::Time::getMillisecondCounter() < deadline)
    {
        block (10);
        bench.poll();
    }
    REQUIRE (bench.getStage() == Stage::Playing);
    for (const int side : { 0, 1, 1, 0 })
    {
        bench.play (side);
        block (20);
    }
    bench.end();
    block (20);
    CHECK (allocations == 0);
    CHECK (locks == 0);
}

namespace
{
/** Runs a test up to playing side B, then `how` must end it: the message, the
    live programme heard again, no jump louder than the programme's own, and
    nothing held. */
void checkEnds (const std::function<void (Rig&)>& how, const char* message)
{
    Rig rig;
    rig.boostBanks();
    ListeningBench bench (rig.c, 0);
    bench.start (rig.bankSides(), 1.0);
    REQUIRE (rig.runTo (bench, Stage::Playing));
    bench.play (0);
    rig.play (9600);
    bench.play (1);
    rig.play (9600);
    CHECK (rig.c.getHost().getListeningSlot().isPlaying());
    const auto at = rig.heard.size();
    how (rig);
    REQUIRE (flubapptest::pumpMessagesUntil (
        [&]
        {
            bench.poll();
            return bench.getStage() == Stage::Ended;
        },
        5000));
    std::cerr << "    " << bench.getMessage() << "\n";
    CHECK (bench.getMessage().contains (message));
    CHECK (! rig.c.areComparisonsHeld (0));
    rig.play (48000);
    CHECK (! rig.c.getHost().getListeningSlot().isPlaying());
    rig.c.getHost().getListeningSlot().collect();
    CHECK (rig.c.getHost().getListeningSlot().isEmpty());
    CHECK (loudness (rig.heard, at + 12000, at + 48000) > -40.0f); // the live programme
    CHECK (largestStep (rig.heard, at, at + 9600) <= 1.5f * largestStep (rig.heard, 24000, at + 48000));
    bench.play (0); // ignored
    CHECK (bench.getPlaying() == -1);
}
} // namespace

TEST_CASE ("App blind test: a preset switch ends the test and the live sound returns (S14)")
{
    checkEnds ([] (Rig& rig) { rig.load ("Synthwave"); }, "preset was changed");
}
TEST_CASE ("App blind test: an engine rebuild ends the test and the live sound returns (S14)")
{
    checkEnds (
        [] (Rig& rig)
        {
            rig.c.setLatencyProfile (LatencyProfileValue::LowLatency);
            const auto generation = rig.c.getHost().getStructureGeneration();
            REQUIRE (flubapptest::pumpMessagesUntil ([&] { return rig.c.getHost().getStructureGeneration() != generation; }, 5000)); // the host's timer
        },
        "engine was rebuilt");
}
TEST_CASE ("App blind test: a device restart ends the test at once and the live sound returns (S14)")
{
    checkEnds (
        [] (Rig& rig)
        {
            rig.c.getHost().prepareOffline (48000.0, 480); // the path of a device start
            CHECK (! rig.c.getHost().getListeningSlot().isPlaying()); // before anything polls: loops made for one device never play on another
        },
        "audio device restarted");
}
TEST_CASE ("App blind test: the reason names what happened, whether the bench's poll or the engine's notice comes first (S14)")
{
    // Which comes first depends on the message queue (macOS and Windows differ).
    for (const bool restart : { false, true })
        for (const bool pollFirst : { false, true })
        {
            Rig rig;
            rig.boostBanks();
            juce::MessageManager::getInstance()->runDispatchLoopUntil (20); // the notices of the set-up
            ListeningBench bench (rig.c, 0);
            bench.start (rig.bankSides(), 0.6);
            REQUIRE (rig.runTo (bench, Stage::Playing));
            if (restart)
                rig.c.getHost().prepareOffline (48000.0, 480);
            else
                rig.c.getHost().reconfigure();
            if (pollFirst)
                bench.poll();
            REQUIRE (flubapptest::pumpMessagesUntil ([&] { return bench.getStage() == Stage::Ended; }, 5000)); // no poll: the notice alone ends it
            CHECK (bench.getMessage().contains (restart ? "audio device restarted" : "engine was rebuilt"));
        }
}
TEST_CASE ("App blind test: a device that stops while recording, a silent strip and one that never runs end with their reason (S14)")
{
    Rig rig;
    rig.boostBanks();
    ListeningBench bench (rig.c, 0);
    bench.start (rig.bankSides(), 5.0);
    rig.play (4800);
    bench.poll();
    CHECK (bench.getStage() == Stage::Recording);
    CHECK (bench.getInputPeakDb() > -30.0f);
    CHECK_NEAR (bench.getProgress(), 0.1f / 5.1f, 0.001f);
    rig.c.getHost().audioDeviceStopped();
    bench.poll();
    CHECK (bench.getStage() == Stage::Ended);
    CHECK (bench.getMessage().contains ("restarted while recording"));

    rig.silent = true;
    bench.start (rig.bankSides(), 5.0);
    REQUIRE (! rig.runTo (bench, Stage::Preparing));
    CHECK (bench.getMessage() == "Nothing is playing on the Music strip. Start some sound, then record again.");
    CHECK (bench.getMemoryBytes() == 0);

    bench.start ({ rig.bankSides()[0] }, 5.0); // one side
    bench.poll();
    CHECK (bench.getStage() == Stage::Ended);
    CHECK (bench.getMessage() == "There is nothing to compare.");
}
TEST_CASE ("App blind test: without a running device the recording gives up after a moment (S14)")
{
    Rig rig;
    rig.boostBanks();
    ListeningBench bench (rig.c, 0);
    const auto start = juce::Time::getMillisecondCounter();
    bench.start (rig.bankSides(), 5.0);
    while (bench.getStage() == Stage::Recording && juce::Time::getMillisecondCounter() - start < 10000)
    {
        juce::Thread::sleep (20);
        bench.poll();
    }
    CHECK (bench.getMessage() == "No audio device is running, so nothing can be recorded.");
    CHECK (juce::Time::getMillisecondCounter() - start >= ListeningBench::kStallMs);
}

TEST_CASE ("App blind test: what an open and a playing test cost, and nothing when closed (S14)")
{
    Rig rig;
    rig.boostBanks();
    const auto nsPerFrame = [&rig]
    {
        // The best of several stretches: other processes only add time.
        double best = 1.0e9;
        for (int i = 0; i < 6; ++i)
        {
            const auto start = std::chrono::steady_clock::now();
            rig.play (9600);
            best = std::min (best, std::chrono::duration<double, std::nano> (std::chrono::steady_clock::now() - start).count() / 9600.0);
        }
        return best;
    };
    const double closed = nsPerFrame();
    CHECK (rig.c.getHost().getListeningSlot().isEmpty());
    ListeningBench bench (rig.c, 0);
    CHECK (bench.getMemoryBytes() == 0);
    bench.start (rig.bankSides(), 1.0);
    const auto recording = bench.getMemoryBytes();
    REQUIRE (rig.runTo (bench, Stage::Playing));
    bench.play (1);
    const double open = nsPerFrame();
    // Two channels: the recording with its tail, then the two loops.
    CHECK (recording == 2 * (48000 + 4800) * sizeof (float));
    CHECK (bench.getMemoryBytes() == 2 * 2 * 48000 * sizeof (float));
    // The player alone, on the bench's own loops.
    double player = 1.0e9;
    {
        flub::LoopPlayer p;
        p.prepare (std::make_shared<flub::LoopSet> (*bench.getPlayer()->getLoops()), 480);
        p.select (0);
        for (int i = 0; i < 20; ++i)
        {
            const auto start = std::chrono::steady_clock::now();
            for (int k = 0; k < 100; ++k)
                p.process (480);
            player = std::min (player, std::chrono::duration<double, std::nano> (std::chrono::steady_clock::now() - start).count() / 48000.0);
        }
    }
    bench.end();
    CHECK (bench.getMemoryBytes() == 0);
    rig.play (4800);
    rig.c.getHost().getListeningSlot().collect();
    CHECK (rig.c.getHost().getListeningSlot().isEmpty());
    const double after = nsPerFrame();
    std::cerr << "    engine per frame: closed " << closed << " ns, a test playing " << open << " ns, after it " << after << " ns; the player alone " << player
              << " ns; memory for 15 s stereo at 48 kHz: recording " << 2.0 * 15.1 * 48000.0 * 4.0 / 1.0e6 << " MB, two loops " << 2.0 * 2.0 * 15.0 * 48000.0 * 4.0 / 1.0e6
              << " MB\n";
}

// =============================================================================
// The panel
// =============================================================================
TEST_CASE ("App blind test: the panel runs a test by keyboard, announces nothing about X, saves the run and copies it (S14)")
{
    Rig rig ("Music", 2, TestSignalGenerator::Programme::Music, -6.0f, true);
    rig.boostBanks();
    ui::MainComponent main (rig.c);
    main.setSize (1100, 700);
    main.openBlindTest();
    auto* panel = main.getBlindTest();
    REQUIRE (panel != nullptr);
    CHECK (panel->getBounds() == main.getLocalBounds()); // the header's A/B and its trim line are covered
    juce::StringArray said;
    juce::String copied;
    panel->announce = [&said] (const juce::String& s) { said.add (s); };
    panel->copyText = [&copied] (const juce::String& s) { copied = s; };
    CHECK (panel->getPage() == Page::SetUp);
    CHECK (panel->getTrials() == 16);
    CHECK (! panel->getPlayButton (T::Choice::X).isVisible());
    panel->setTrials (10);
    panel->setLoopSeconds (1.0);

    CHECK (panel->keyPressed (juce::KeyPress (juce::KeyPress::returnKey))); // start
    CHECK (panel->getPage() == Page::Busy);
    CHECK (panel->getStatusText().startsWith ("Recording"));
    REQUIRE (rig.runTo (panel->getBench(), Stage::Playing, [panel] { panel->tick(); }));
    CHECK (panel->getPage() == Page::Running);
    CHECK (panel->getStatusText() == "Trial 1 of 10: which one is X?");
    REQUIRE (panel->getTest() != nullptr);
    CHECK (panel->getPlayButton (T::Choice::A).getToggleState()); // every trial starts on A
    CHECK (panel->getBench().getPlaying() == 0);
    CHECK (panel->keyPressed (juce::KeyPress ('b')));
    CHECK (panel->getBench().getPlaying() == 1);
    CHECK (panel->keyPressed (juce::KeyPress ('x')));
    CHECK (panel->getPlayButton (T::Choice::X).getToggleState());
    CHECK (! panel->getPlayButton (T::Choice::A).getToggleState());
    CHECK (panel->getBench().getPlaying() == (panel->getTest()->hidesA (0) ? 0 : 1));

    // Going on needs an answer, and the answer may be changed.
    CHECK (panel->keyPressed (juce::KeyPress (juce::KeyPress::returnKey)));
    CHECK (panel->getTest()->getTrial() == 0);
    CHECK (panel->getStatusText().startsWith ("Answer first"));
    CHECK (panel->keyPressed (juce::KeyPress ('1')));
    CHECK (panel->getAnswerButton (true).getToggleState());
    CHECK (panel->keyPressed (juce::KeyPress ('2')));
    CHECK (panel->getAnswerButton (false).getToggleState());
    CHECK (! panel->getAnswerButton (true).getToggleState());

    rig.play (4800); // past the live strip's fade and the gap
    for (int i = 0; i < 10; ++i)
    {
        // From A to X, whichever side X is: one switch each time (every switch
        // has the same envelope: tests/test_loop_player.cpp), no word about it,
        // and the same page.
        CHECK (panel->keyPressed (juce::KeyPress ('a')));
        rig.play (480);
        const auto switches = panel->getBench().getPlayer()->getSwitchCount();
        const auto status = panel->getStatusText();
        const int before = said.size();
        CHECK (panel->keyPressed (juce::KeyPress ('x')));
        rig.play (480);
        CHECK (panel->getBench().getPlayer()->getSwitchCount() == switches + 1);
        CHECK (said.size() == before);
        CHECK (panel->getStatusText() == status);
        CHECK (panel->getPlayButton (T::Choice::X).getToggleState());
        CHECK (! panel->getPlayButton (T::Choice::A).getToggleState());
        CHECK (! panel->getPlayButton (T::Choice::B).getToggleState());
        answerRight (*panel, i != 4);
        // "X is A" / "X is B" repeats the listener's own answer; then the trial's number.
        if (i < 9)
            CHECK (said[said.size() - 1] == "Trial " + juce::String (i + 2) + " of 10");
        rig.play (480);
    }
    CHECK (panel->getPage() == Page::Result);
    CHECK (panel->getTest()->getCorrect() == 9);
    CHECK (said[said.size() - 1].startsWith ("9 of 10 right. Guessing gets that many in 1.1 % of tests, so you can hear a difference"));
    CHECK (panel->getBench().getStage() == Stage::Ended); // the live sound is back at the result

    // The log, next to the settings file.
    const auto file = panel->getSavedFile();
    CHECK (file.getParentDirectory() == rig.temp.file ("Listening"));
    CHECK (panel->getStatusText() == "Saved in the Listening folder as " + file.getFileName() + ".");
    const auto log = ui::ListeningRecord::load (file);
    REQUIRE (log.has_value());
    CHECK (log->getCorrect() == 9);
    CHECK (log->trials == 10);
    CHECK (log->sides.size() == 2);
    CHECK (log->sides[0].name == "A: Flubsound Signature (changed)");
    CHECK (log->sides[1].name == "B");
    CHECK (log->sides[0].hash != log->sides[1].hash);
    CHECK (log->spreadLu <= 0.01f);
    panel->getCopyButton().onClick();
    CHECK (copied == log->toText());

    // Again, stopped after two answers by closing: saved as incomplete.
    panel->getStartButton().onClick(); // New test
    CHECK (panel->getPage() == Page::SetUp);
    CHECK (panel->getTrials() == 10); // the choices stay
    panel->start();
    REQUIRE (rig.runTo (panel->getBench(), Stage::Playing, [panel] { panel->tick(); }));
    answerRight (*panel);
    answerRight (*panel);
    CHECK (panel->keyPressed (juce::KeyPress (juce::KeyPress::escapeKey)));
    REQUIRE (flubapptest::pumpMessagesUntil ([&] { return main.getBlindTest() == nullptr; }, 2000));
    rig.play (4800);
    CHECK (! rig.c.getHost().getListeningSlot().isPlaying());
    int incomplete = 0;
    for (const auto& f : rig.temp.file ("Listening").findChildFiles (juce::File::findFiles, false, "*.json"))
        if (const auto r = ui::ListeningRecord::load (f); r.has_value() && ! r->isComplete())
        {
            ++incomplete;
            CHECK (r->answers.size() == 2);
            CHECK (r->trials == 10);
        }
    CHECK (incomplete == 1);
}

TEST_CASE ("App blind test: the panel says why a test cannot start, and writes nothing in a session that saves nothing (S14)")
{
    Rig rig;
    rig.load ("Flubsound Signature");
    rig.c.copyActiveToOtherBank (0);
    ui::AbxPanel panel (rig.c, 0, 1);
    panel.announce = [] (const juce::String&) {};
    panel.setSize (800, 560);
    CHECK (panel.getLocalBounds().contains (ui::AbxPanel::cardBounds (panel.getLocalBounds())));
    panel.start();
    CHECK (panel.getPage() == Page::SetUp);
    CHECK (panel.getStatusText().startsWith ("A and B hold the same sound"));
    rig.c.getParams (0).set (Bank::B, BoostIntensity, 1.0f);
    rig.c.setStripMuted (0, true);
    panel.start();
    CHECK (panel.getStatusText() == "The Music strip is muted. Unmute it first.");
    rig.c.setStripMuted (0, false);

    panel.setLoopSeconds (1.0);
    panel.setTrials (3);
    panel.start();
    REQUIRE (rig.runTo (panel.getBench(), Stage::Playing, [&panel] { panel.tick(); }));
    // A preset switch from a hotkey: the panel goes back to its set-up and says so.
    rig.load ("Synthwave");
    panel.tick();
    CHECK (panel.getPage() == Page::SetUp);
    CHECK (panel.getStatusText().contains ("preset was changed"));
    CHECK (! panel.getRecord().has_value()); // nothing was answered

    panel.start();
    REQUIRE (rig.runTo (panel.getBench(), Stage::Playing, [&panel] { panel.tick(); }));
    for (int i = 0; i < 3; ++i)
        answerRight (panel);
    CHECK (panel.getPage() == Page::Result);
    CHECK (panel.getRecord().has_value());
    CHECK (panel.getSavedFile() == juce::File());
    CHECK (! rig.temp.file ("Listening").exists());
}

TEST_CASE ("App blind test: rating presets - a hidden bypass, unnamed sounds, keys and sliders, and the names only at the end (S14)")
{
    Rig rig ("Music", 2, TestSignalGenerator::Programme::Music, -6.0f, true);
    rig.load ("Flubsound Signature");
    ui::AbxPanel panel (rig.c, 0, 7);
    juce::StringArray said;
    panel.announce = [&said] (const juce::String& s) { said.add (s); };
    panel.setSize (1100, 700);
    panel.setMode (ui::AbxPanel::Mode::Rating);
    CHECK (panel.getChosenPresets().size() == 1); // what is loaded
    panel.start();
    CHECK (panel.getStatusText() == "Choose two to six presets first.");
    panel.setChosenPresets ({ rig.preset ("Flubsound Signature").id, rig.preset ("Late Night Low Volume").id });
    panel.setLoopSeconds (1.0);
    const auto valuesBefore = ui::comparisonValues (rig.c.getParams (0), Bank::A);
    panel.start();
    REQUIRE (rig.runTo (panel.getBench(), Stage::Playing, [&panel] { panel.tick(); }));
    REQUIRE (panel.getRating() != nullptr);
    CHECK (panel.getRating()->getCount() == 3); // the two and the bypass
    CHECK (panel.getBench().getSpreadLu() <= 0.01f);
    CHECK (panel.getBench().getSides()[2].values[static_cast<size_t> (BypassAll)] == 1.0f);
    CHECK (panel.getBench().getPlaying() == panel.getRating()->sideAt (0));

    // Nothing on the page names a preset.
    for (int i = 0; i < 3; ++i)
    {
        const auto shown = panel.getSoundButton (i).getButtonText() + panel.getSoundButton (i).getTitle() + panel.getSoundButton (i).getTooltip()
                           + panel.getRatingSlider (i).getTitle() + panel.getRatingSlider (i).getTooltip();
        for (const char* name : { "Signature", "Late Night", "ypass" })
            CHECK (! shown.contains (name));
        CHECK (panel.getRatingSlider (i).getTextFromValue (50.0) == "--"); // not rated yet
    }
    CHECK (panel.keyPressed (juce::KeyPress (juce::KeyPress::returnKey)));
    CHECK (panel.getPage() == Page::Running); // not yet
    CHECK (! panel.getStartButton().isEnabled());
    CHECK (panel.keyPressed (juce::KeyPress ('3')));
    CHECK (panel.getBench().getPlaying() == panel.getRating()->sideAt (2));
    CHECK (panel.keyPressed (juce::KeyPress (juce::KeyPress::upKey)));
    CHECK (panel.keyPressed (juce::KeyPress (juce::KeyPress::rightKey)));
    CHECK (panel.getRating()->getRating (2) == 56);
    CHECK (panel.getRatingSlider (2).getTextFromValue (56.0) == "56");
    CHECK (panel.keyPressed (juce::KeyPress ('2')));
    panel.getRatingSlider (1).setValue (80.0, juce::sendNotificationSync);
    panel.getRatingSlider (0).setValue (20.0, juce::sendNotificationSync);
    CHECK (panel.getStatusText().startsWith ("Every sound is rated"));
    for (const auto& s : said)
        CHECK (! s.contains ("Late Night"));
    CHECK (panel.keyPressed (juce::KeyPress (juce::KeyPress::returnKey)));
    CHECK (panel.getPage() == Page::Result);
    REQUIRE (panel.getRecord().has_value());
    const auto& r = *panel.getRecord();
    REQUIRE (r.ratings.size() == 3);
    CHECK (r.ratings[0].rating == 80 && r.ratings[1].rating == 56 && r.ratings[2].rating == 20);
    CHECK (r.ratings[0].side == panel.getRating()->sideAt (1));
    CHECK (r.sides[2].name == "No processing (bypass)");
    const auto log = ui::ListeningRecord::load (panel.getSavedFile());
    REQUIRE (log.has_value());
    CHECK (log->toText() == r.toText());
    // The list: this strip's mode first, and what is chosen says so.
    panel.getStartButton().onClick(); // New test
    auto& rows = *panel.getPresetList().getListBoxModel();
    CHECK (rows.getNumRows() == static_cast<int> (rig.c.getPresetManager().getPresets().size()));
    int chosenRows = 0, gamingBeforeMusic = 0;
    bool gaming = false;
    for (int i = 0; i < rows.getNumRows(); ++i)
    {
        const auto name = rows.getNameForRow (i);
        chosenRows += name.endsWith (", chosen") ? 1 : 0;
        const auto* p = rig.c.getPresetManager().findByName (name.upToFirstOccurrenceOf (", ", false, false));
        REQUIRE (p != nullptr);
        gamingBeforeMusic += gaming && p->mode == "Music" ? 1 : 0;
        gaming = gaming || p->mode == "Gaming";
    }
    CHECK (chosenRows == 2);
    CHECK (gaming);
    CHECK (gamingBeforeMusic == 0);
    CHECK (panel.getStatusText() == "2 presets chosen.");
    // The strip was never touched.
    CHECK (ui::comparisonValues (rig.c.getParams (0), Bank::A) == valuesBefore);
    CHECK (rig.c.getCurrentPresetName (0) == "Flubsound Signature");
}

TEST_CASE ("App blind test: hiding or minimising the window ends a running test and the live sound returns (S14)")
{
    Rig rig;
    rig.boostBanks();
    ui::AbxPanel panel (rig.c, 0, 1);
    panel.announce = [] (const juce::String&) {};
    bool visible = true, closed = false;
    panel.onScreen = [&visible] { return visible; };
    panel.onClose = [&closed] { closed = true; };
    panel.setSize (800, 560);
    panel.setLoopSeconds (1.0);
    panel.start();
    REQUIRE (rig.runTo (panel.getBench(), Stage::Playing, [&panel] { panel.tick(); }));
    answerRight (panel);
    rig.play (4800);
    panel.tick();
    CHECK (! closed);
    CHECK (rig.c.getHost().getListeningSlot().isPlaying());
    visible = false;
    panel.tick();
    CHECK (closed);
    rig.play (9600);
    CHECK (! rig.c.getHost().getListeningSlot().isPlaying());
    CHECK (panel.getRecord().has_value()); // the answer is kept, as an incomplete run
    CHECK (! panel.getRecord()->isComplete());
}

TEST_CASE ("App blind test: opening the test ends the preset preview and the delta listen (S14)")
{
    Rig rig;
    rig.boostBanks();
    ui::MainComponent main (rig.c);
    main.setSize (1100, 700);
    main.getHeader().showPresetBrowser();
    CHECK (main.getHeader().getPresetBrowser() != nullptr);
    main.openBlindTest();
    REQUIRE (main.getBlindTest() != nullptr);
    CHECK (main.getHeader().getPresetBrowser() == nullptr);
    CHECK (! rig.c.isPreviewInProgress (0));
    main.closeBlindTest();
}
