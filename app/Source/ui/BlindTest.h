// Flubsound Pro - the rules of the two listening tests (docs/13 S14), without
// their sound (engine/ListeningBench) and their panel (AbxPanel):
//
// AbxTest: each trial hides A or B behind X, picked by an independent coin
// toss (seeded, so a test can be repeated in the unit tests). The listener
// marks an answer, may change it, and takes it with next(). Nothing says
// before the end how many were right. The result is the count and its
// one-sided binomial p-value: how often someone who only guesses gets at
// least as many.
//
// The power of a test is the chance that it catches a real difference. It is
// computed from the binomial distribution for a listener who is right in 70 %
// of the trials: with 10 trials 9 right are needed and such a listener gets
// them 15 % of the time, with 16 (12 needed) 45 %, with 20 (15) 42 %, with
// 25 (18) 51 %. (20 is a little behind 16 because its threshold is the
// stricter one: 2.1 % by guessing against 3.8 %.)
//
// RatingTest: two to six presets and a hidden bypass, in a random order,
// rated 0-100 without names. There is no right answer and no reference: it
// asks which one this listener prefers on this loop. The hidden bypass says
// whether the presets beat no processing at all.
//
// ListeningRecord: one finished (or stopped) run as it is saved in the
// Listening folder (EngineController::getListeningFolder), one JSON file per
// run, and as the text the Copy button puts on the clipboard.
//
// Message thread only.
#pragma once

#include <juce_core/juce_core.h>

#include <cstdint>
#include <optional>
#include <vector>

namespace flub::app::ui
{
class AbxTest
{
public:
    enum class Choice
    {
        A,
        B,
        X
    };
    struct Trial
    {
        bool xWasA = false, answeredA = false;
    };
    static constexpr double kLevel = 0.05;       // "reliable": less than 1 in 20 by guessing
    static constexpr double kListenerRate = 0.7; // the listener the power is computed for
    static constexpr int kTrialChoices[] = { 10, 16, 20, 25 };
    static constexpr int kDefaultTrials = 16;

    /** A test of `trials` trials; the hidden sides come from `seed`. */
    AbxTest (int trials, int64_t seed);

    int getTrials() const noexcept { return static_cast<int> (hiddenA.size()); }
    /** The trial being answered (0-based); == getTrials() when finished. */
    int getTrial() const noexcept { return static_cast<int> (taken.size()); }
    bool isFinished() const noexcept { return getTrial() >= getTrials(); }

    /** The side (0 = A, 1 = B) that plays for a choice in the current trial. */
    int sideFor (Choice choice) const noexcept;
    /** Marks the answer of the current trial: X is A (true) or B; may change until next(). */
    void mark (bool xIsA) noexcept;
    std::optional<bool> getMarked() const noexcept { return marked; }
    /** Takes the marked answer and moves on; false while nothing is marked. */
    bool next();

    int getCorrect() const noexcept;
    const std::vector<Trial>& getTaken() const noexcept { return taken; }
    /** Tests: whether trial `trial` hides A. */
    bool hidesA (int trial) const { return hiddenA[static_cast<size_t> (trial)]; }

    // ---- Statistics (a fair coin per trial while guessing) -----------------
    /** The chance of at least `correct` right out of `trials` by guessing. */
    static double pValue (int correct, int trials);
    /** The fewest right answers with pValue < level; trials + 1 when even all right are not enough. */
    static int neededCorrect (int trials, double level = kLevel);
    /** The chance that a listener who is right with probability `rate` per trial gets neededCorrect(). */
    static double power (int trials, double rate = kListenerRate, double level = kLevel);
    /** "You need 12 of 16 right. ..." for the set-up page. */
    static juce::String describePower (int trials);
    /** The result in plain words; says "stopped" for an unfinished test. */
    static juce::String describeResult (int correct, int answered, int trials);
    juce::String describeResult() const { return describeResult (getCorrect(), getTrial(), getTrials()); }

private:
    std::vector<bool> hiddenA;
    std::vector<Trial> taken;
    std::optional<bool> marked;
};

// =============================================================================
class RatingTest
{
public:
    static constexpr int kMinPresets = 2, kMaxPresets = 6;

    /** `sides` sounds (the presets and the bypass), in a random order from `seed`. */
    RatingTest (int sides, int64_t seed);

    int getCount() const noexcept { return static_cast<int> (order.size()); }
    /** The side behind the sound at `position` (0-based, as the panel numbers them). */
    int sideAt (int position) const noexcept { return order[static_cast<size_t> (position)]; }

    void rate (int position, int rating) noexcept; // clamped to 0..100; ignored once revealed
    std::optional<int> getRating (int position) const noexcept { return ratings[static_cast<size_t> (position)]; }
    void notePlayed (int position) noexcept { played[static_cast<size_t> (position)] = true; }
    bool wasPlayed (int position) const noexcept { return played[static_cast<size_t> (position)]; }
    /** Every sound was heard and rated. */
    bool isComplete() const noexcept;
    /** Ends the rating; false while it is not complete. */
    bool reveal() noexcept;
    bool isRevealed() const noexcept { return revealed; }

    struct Row
    {
        int side = 0, position = 0, rating = 0;
    };
    /** Best first (equal ratings: in the order they were numbered). */
    std::vector<Row> getRows() const;

private:
    std::vector<int> order;
    std::vector<std::optional<int>> ratings;
    std::vector<bool> played;
    bool revealed = false;
};

// =============================================================================
struct ListeningRecord
{
    enum class Kind
    {
        Abx,
        Rating
    };
    struct Side
    {
        juce::String name, hash; // valuesHash()
        float lufs = 0.0f;       // as rendered
        float trimDb = 0.0f;     // the match
    };

    Kind kind = Kind::Abx;
    juce::Time time;
    juce::String strip;
    double loopSeconds = 0.0, sampleRate = 0.0;
    float spreadLu = 0.0f; // the loudness difference left between the sides
    std::vector<Side> sides;
    // A/B/X
    int trials = 0;
    std::vector<AbxTest::Trial> answers;
    // Rating (sides holds the presets, then the bypass)
    std::vector<RatingTest::Row> ratings;

    int getCorrect() const noexcept;
    /** All trials answered / all sounds rated. */
    bool isComplete() const noexcept;
    /** The sentence(s) the panel shows. */
    juce::String describe() const;
    /** The whole run as text (the Copy button). */
    juce::String toText() const;

    juce::var toVar() const;
    static std::optional<ListeningRecord> fromVar (const juce::var& json);
    /** Writes a new file "blind-test-<date>-<time>.json" (or "preset-rating-...")
        into `folder`, creating it; an existing file is never overwritten.
        Returns the file, or File() with `error`. */
    juce::File save (const juce::File& folder, juce::String& error) const;
    static std::optional<ListeningRecord> load (const juce::File& file);
};

/** 16 hex digits that name a side's exact values and its Smart switch (FNV-1a). */
juce::String valuesHash (const std::vector<float>& values, bool smart);
} // namespace flub::app::ui
