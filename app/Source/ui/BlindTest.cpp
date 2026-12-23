#include "BlindTest.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <numeric>
#include <random>
#include <utility>

namespace flub::app::ui
{
namespace
{
constexpr const char* kFormat = "flubsound-listening-log";

/** "3.8 %", "0.4 %", "less than 0.1 %", "45 %" from a probability. */
juce::String percent (double p)
{
    if (p > 0.0 && p < 0.001)
        return "less than 0.1 %";
    if (p >= 1.0)
        return "100 %";
    // Never rounded up to 100 %.
    return p < 0.0995 ? juce::String (100.0 * p, 1) + " %" : juce::String (juce::jmin (99, juce::roundToInt (100.0 * p))) + " %";
}

/** P (at least k of n) for a chance `rate` per trial. */
double upperTail (int k, int n, double rate)
{
    if (n <= 0 || k <= 0)
        return 1.0;
    if (k > n)
        return 0.0;
    double sum = 0.0;
    for (int i = k; i <= n; ++i)
        sum += std::exp (std::lgamma (n + 1.0) - std::lgamma (i + 1.0) - std::lgamma (n - i + 1.0) + i * std::log (rate) + (n - i) * std::log1p (-rate));
    return juce::jlimit (0.0, 1.0, sum);
}

juce::String letter (bool isA) { return isA ? "A" : "B"; }
} // namespace

// =============================================================================
// AbxTest
// =============================================================================
AbxTest::AbxTest (int trials, int64_t seed)
{
    // (mt19937_64 mixes its seed: juce::Random's first numbers after seeds
    // that follow each other are nearly the same.)
    std::mt19937_64 random (static_cast<uint64_t> (seed));
    for (int i = 0; i < juce::jmax (1, trials); ++i)
        hiddenA.push_back ((random() >> 63) != 0);
}

int AbxTest::sideFor (Choice choice) const noexcept
{
    if (choice != Choice::X)
        return choice == Choice::A ? 0 : 1;
    return hiddenA[static_cast<size_t> (juce::jmin (getTrial(), getTrials() - 1))] ? 0 : 1;
}

void AbxTest::mark (bool xIsA) noexcept
{
    if (! isFinished())
        marked = xIsA;
}

bool AbxTest::next()
{
    if (isFinished() || ! marked.has_value())
        return false;
    taken.push_back ({ hiddenA[taken.size()], *marked });
    marked.reset();
    return true;
}

int AbxTest::getCorrect() const noexcept
{
    return static_cast<int> (std::count_if (taken.begin(), taken.end(), [] (const Trial& t) { return t.xWasA == t.answeredA; }));
}

double AbxTest::pValue (int correct, int trials) { return upperTail (juce::jmin (correct, trials), trials, 0.5); }

int AbxTest::neededCorrect (int trials, double level)
{
    for (int k = 0; k <= trials; ++k)
        if (pValue (k, trials) < level)
            return k;
    return trials + 1;
}

double AbxTest::power (int trials, double rate, double level) { return upperTail (neededCorrect (trials, level), trials, rate); }

juce::String AbxTest::describePower (int trials)
{
    const int needed = neededCorrect (trials);
    juce::String t;
    t << "You need " << needed << " of " << trials << " right (guessing gets there in " << percent (pValue (needed, trials)) << " of tests). "
      << "Someone who is right " << juce::roundToInt (100.0 * kListenerRate) << " % of the time passes in " << percent (power (trials)) << " of tests.";
    return t;
}

juce::String AbxTest::describeResult (int correct, int answered, int trials)
{
    juce::String t;
    if (answered < trials)
        return t << "Stopped after " << answered << " of " << trials << " trials (" << correct << " right). A test that was stopped early is not a result.";
    const double p = pValue (correct, trials);
    t << correct << " of " << trials << " right. Guessing gets that many in " << percent (p) << " of tests";
    if (p < kLevel)
        t << ", so you can hear a difference between A and B at the same loudness. Which one is better is up to you.";
    else
        t << ", so this shows no difference you can hear reliably. It does not prove that they sound the same: someone who is right "
          << juce::roundToInt (100.0 * kListenerRate) << " % of the time would pass only " << percent (power (trials)) << " of such tests.";
    return t;
}

// =============================================================================
// RatingTest
// =============================================================================
RatingTest::RatingTest (int sides, int64_t seed)
{
    order.resize (static_cast<size_t> (juce::jmax (1, sides)));
    std::iota (order.begin(), order.end(), 0);
    std::mt19937_64 random (static_cast<uint64_t> (seed));
    for (size_t i = order.size() - 1; i > 0; --i) // Fisher-Yates: every order equally likely
        std::swap (order[i], order[static_cast<size_t> (random() % (i + 1))]);
    ratings.resize (order.size());
    played.resize (order.size(), false);
}

void RatingTest::rate (int position, int rating) noexcept
{
    if (! revealed && position >= 0 && position < getCount())
        ratings[static_cast<size_t> (position)] = juce::jlimit (0, 100, rating);
}

bool RatingTest::isComplete() const noexcept
{
    return std::all_of (ratings.begin(), ratings.end(), [] (const auto& r) { return r.has_value(); })
           && std::all_of (played.begin(), played.end(), [] (bool p) { return p; });
}

bool RatingTest::reveal() noexcept
{
    revealed = revealed || isComplete();
    return revealed;
}

std::vector<RatingTest::Row> RatingTest::getRows() const
{
    std::vector<Row> rows;
    for (int i = 0; i < getCount(); ++i)
        if (const auto r = getRating (i))
            rows.push_back ({ sideAt (i), i, *r });
    std::stable_sort (rows.begin(), rows.end(), [] (const Row& a, const Row& b) { return a.rating > b.rating; });
    return rows;
}

// =============================================================================
// ListeningRecord
// =============================================================================
int ListeningRecord::getCorrect() const noexcept
{
    return static_cast<int> (std::count_if (answers.begin(), answers.end(), [] (const AbxTest::Trial& t) { return t.xWasA == t.answeredA; }));
}

bool ListeningRecord::isComplete() const noexcept
{
    return kind == Kind::Abx ? trials > 0 && static_cast<int> (answers.size()) == trials : ! sides.empty() && ratings.size() == sides.size();
}

juce::String ListeningRecord::describe() const
{
    if (kind == Kind::Abx)
        return AbxTest::describeResult (getCorrect(), static_cast<int> (answers.size()), trials);

    juce::String t;
    const int presets = static_cast<int> (sides.size()) - 1; // the bypass is the last side
    int bypassRating = 101, above = 0;
    for (const auto& r : ratings)
        if (r.side == presets)
            bypassRating = r.rating;
    for (const auto& r : ratings)
        above += r.rating > bypassRating ? 1 : 0; // an equal score is not above
    if (above == 0)
        t << "None of the presets came out above the unprocessed sound.";
    else if (above == presets)
        t << "Every preset came out above the unprocessed sound.";
    else
        t << above << " of " << presets << " presets came out above the unprocessed sound.";
    return t << " One listener, one loop: this is your taste here, not a measurement. Close scores can swap when you repeat it.";
}

juce::String ListeningRecord::toText() const
{
    juce::String t;
    t << (kind == Kind::Abx ? "Flubsound blind test (A/B/X)" : "Flubsound preset rating (blind)") << "\n"
      << time.formatted ("%Y-%m-%d %H:%M") << ", " << strip << " strip, " << juce::String (loopSeconds, 0) << " s loop, sides within "
      << juce::String (spreadLu, 2) << " LU\n";
    const auto describeSide = [] (const Side& s)
    { return s.name + " [" + s.hash + "], " + juce::String (s.lufs, 1) + " LUFS, turned down " + juce::String (juce::jmax (0.0f, -s.trimDb), 2) + " dB"; };
    if (kind == Kind::Abx)
    {
        for (const auto& s : sides)
            t << describeSide (s) << "\n";
        if (! answers.empty())
        {
            t << "Trials (X / answer):";
            for (const auto& a : answers)
                t << " " << letter (a.xWasA) << "/" << letter (a.answeredA);
            t << "\n";
        }
    }
    else
    {
        for (const auto& r : ratings)
            if (r.side >= 0 && r.side < static_cast<int> (sides.size()))
                t << juce::String (r.rating).paddedLeft (' ', 3) << "  " << describeSide (sides[static_cast<size_t> (r.side)]) << " (sound " << r.position + 1 << ")\n";
    }
    return t << describe() << "\n";
}

juce::var ListeningRecord::toVar() const
{
    auto* root = new juce::DynamicObject();
    juce::var result (root);
    root->setProperty ("format", kFormat);
    root->setProperty ("version", 1);
    root->setProperty ("kind", kind == Kind::Abx ? "abx" : "rating");
    root->setProperty ("time", time.toISO8601 (true));
    root->setProperty ("strip", strip);
    root->setProperty ("loopSeconds", loopSeconds);
    root->setProperty ("sampleRate", sampleRate);
    root->setProperty ("loudnessSpreadLu", static_cast<double> (spreadLu));
    juce::Array<juce::var> list;
    for (const auto& s : sides)
    {
        auto* o = new juce::DynamicObject();
        list.add (juce::var (o));
        o->setProperty ("name", s.name);
        o->setProperty ("hash", s.hash);
        o->setProperty ("lufs", static_cast<double> (s.lufs));
        o->setProperty ("trimDb", static_cast<double> (s.trimDb));
    }
    root->setProperty ("sides", list);
    root->setProperty ("complete", isComplete());
    if (kind == Kind::Abx)
    {
        juce::Array<juce::var> given;
        for (const auto& a : answers)
        {
            auto* o = new juce::DynamicObject();
            given.add (juce::var (o));
            o->setProperty ("x", letter (a.xWasA));
            o->setProperty ("answer", letter (a.answeredA));
        }
        root->setProperty ("trials", trials);
        root->setProperty ("answers", given);
        root->setProperty ("correct", getCorrect());
        if (isComplete()) // a test stopped early has no p-value
            root->setProperty ("pValue", AbxTest::pValue (getCorrect(), trials));
        root->setProperty ("neededCorrect", AbxTest::neededCorrect (trials));
        root->setProperty ("powerAt70Percent", AbxTest::power (trials));
    }
    else
    {
        juce::Array<juce::var> given;
        for (const auto& r : ratings)
        {
            auto* o = new juce::DynamicObject();
            given.add (juce::var (o));
            o->setProperty ("side", r.side);
            o->setProperty ("position", r.position + 1);
            o->setProperty ("rating", r.rating);
        }
        root->setProperty ("ratings", given);
        root->setProperty ("bypassSide", static_cast<int> (sides.size()) - 1);
    }
    return result;
}

std::optional<ListeningRecord> ListeningRecord::fromVar (const juce::var& json)
{
    if (json["format"].toString() != kFormat || static_cast<int> (json["version"]) != 1)
        return std::nullopt;
    ListeningRecord r;
    const auto kindName = json["kind"].toString();
    if (kindName != "abx" && kindName != "rating")
        return std::nullopt;
    r.kind = kindName == "abx" ? Kind::Abx : Kind::Rating;
    r.time = juce::Time::fromISO8601 (json["time"].toString());
    r.strip = json["strip"].toString();
    r.loopSeconds = json["loopSeconds"];
    r.sampleRate = json["sampleRate"];
    r.spreadLu = static_cast<float> (static_cast<double> (json["loudnessSpreadLu"]));
    if (const auto* list = json["sides"].getArray())
        for (const auto& s : *list)
            r.sides.push_back ({ s["name"].toString(), s["hash"].toString(), static_cast<float> (static_cast<double> (s["lufs"])),
                                 static_cast<float> (static_cast<double> (s["trimDb"])) });
    r.trials = json["trials"];
    if (const auto* list = json["answers"].getArray())
        for (const auto& a : *list)
            r.answers.push_back ({ a["x"].toString() == "A", a["answer"].toString() == "A" });
    if (const auto* list = json["ratings"].getArray())
        for (const auto& a : *list)
            r.ratings.push_back ({ static_cast<int> (a["side"]), static_cast<int> (a["position"]) - 1, static_cast<int> (a["rating"]) });
    return r;
}

juce::File ListeningRecord::save (const juce::File& folder, juce::String& error) const
{
    if (folder == juce::File())
    {
        error = "This session saves nothing.";
        return {};
    }
    if (const auto made = folder.createDirectory(); made.failed())
    {
        error = made.getErrorMessage();
        return {};
    }
    const auto name = juce::String (kind == Kind::Abx ? "blind-test-" : "preset-rating-") + time.formatted ("%Y-%m-%d-%H%M%S");
    auto file = folder.getChildFile (name + ".json");
    for (int i = 2; file.exists(); ++i)
        file = folder.getChildFile (name + "-" + juce::String (i) + ".json");
    if (! file.replaceWithText (juce::JSON::toString (toVar()) + "\n", false, false, "\n"))
    {
        error = "The file could not be written.";
        return {};
    }
    return file;
}

std::optional<ListeningRecord> ListeningRecord::load (const juce::File& file)
{
    juce::var json;
    if (! file.existsAsFile() || juce::JSON::parse (file.loadFileAsString(), json).failed())
        return std::nullopt;
    return fromVar (json);
}

juce::String valuesHash (const std::vector<float>& values, bool smart)
{
    uint64_t h = 0xcbf29ce484222325ull;
    const auto add = [&h] (uint32_t word)
    {
        for (int i = 0; i < 4; ++i)
        {
            h ^= (word >> (8 * i)) & 0xffu;
            h *= 0x100000001b3ull;
        }
    };
    for (const float v : values)
    {
        uint32_t bits = 0;
        std::memcpy (&bits, &v, sizeof (bits));
        add (bits == 0x80000000u ? 0u : bits); // -0 is 0
    }
    add (smart ? 1u : 0u);
    return juce::String::toHexString (static_cast<juce::int64> (h)).paddedLeft ('0', 16);
}
} // namespace flub::app::ui
