// Flubsound Pro - chord hold: one level for a sustained bass whose beats are
// all different (docs/13 S18, docs/03 §4.3.3).
//
// SustainHold (docs/13 S11) holds a level that keeps coming back to the same
// peak: an interval, a repeated note. The low end of a dense chord does not:
// its tones line up differently at every beat, the peaks lie 1.5 to 4 dB
// apart, and a detector that follows them moves the bass boost with them
// (Synthwave's shelf on dense chords at -12 dBFS: -25 to -45 dB of
// intermodulation, depending on the tones' phases).
//
// What such a chord does keep is its power, and it never stops beating.
// process() takes the detector's level, the band's mean square over the
// control tick and what SustainHold made of the level, and returns a level
// that is never below the latter. The hold starts when for kWindowMs
//   - the power (kPowerMs, twice) has stayed within kSteadyDb (100 phase
//     sets of the audit's chord: 0.92 dB at most; kicks over a chord as loud
//     as they are 2.1 dB, pink noise 3 dB, a wide reese 6 dB),
//   - the level has peaked at least every kBeatMs (99 of those 100 chords;
//     kicks over one loud note, 60 to 175 a minute: 343 ms or more),
//   - and no `hit` came (the caller's: BassEngine's peak-held bass jumps
//     ahead of its 10 ms follower).
// The level then moves to the loudest one of the last kWindowMs in kSettleMs
// and stays there until the power leaves its range or a hit comes; it comes
// down at the detector's own release to SustainHold's level, which it is, to
// the bit, at all other times. It is never more than kReachDb over the
// detector's, so a sound that ends or drops takes it along.
#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>

namespace flub
{
class ChordHold
{
public:
    static constexpr double kPowerMs = 50.0;    // the power's two one-poles
    static constexpr double kWindowMs = 1200.0; // steady, beating and without a hit for this long; the loudest level of this long
    static constexpr double kBeatMs = 335.0;    // the longest time from peak to peak
    static constexpr double kSettleMs = 300.0;  // one-pole towards the loudest level
    static constexpr float kSteadyDb = 1.25f;   // the power's range over the window
    static constexpr float kTurnDb = 0.05f;     // a peak: the level has fallen this far
    static constexpr float kReachDb = 4.5f;     // the most the held level stands over the detector's

    /** `rate`: process() calls per second; `fallDbPerSecond`: the fall after
        the hold (the detector's own release). */
    void prepare (double rate, double fallDbPerSecond) noexcept
    {
        const auto ticks = [rate] (double ms) { return std::max (1, static_cast<int> (std::lround (ms * 0.001 * rate))); };
        const auto pole = [rate] (double ms) { return static_cast<float> (std::exp (-1.0 / (ms * 0.001 * rate))); };
        windowTicks = ticks (kWindowMs);
        bucketTicks = std::max (1, windowTicks / static_cast<int> (kBuckets));
        beatTicks = ticks (kBeatMs);
        smooth = pole (kPowerMs);
        settle = pole (kSettleMs);
        fallPerTick = static_cast<float> (fallDbPerSecond / rate);
        reset();
    }

    void reset() noexcept
    {
        holding = false;
        held = kNone;
        power = { 0.0f, 0.0f };
        sinceHit = beating = 0;
        sincePeak = beatTicks;
        rising = true;
        turn = kNone;
        closed.fill ({});
        current = window = {};
        countdown = bucketTicks;
        oldest = filled = 0;
    }

    /** The level to use (dB): >= sustainedDb, and == sustainedDb while nothing holds. */
    float process (float levelDb, float meanSquare, float sustainedDb, bool hit) noexcept
    {
        if (! std::isfinite (meanSquare + power[0] + power[1]))
        {
            reset();
            return sustainedDb;
        }
        power[0] = meanSquare + smooth * (power[0] - meanSquare) + kTiny;
        power[1] = power[0] + smooth * (power[1] - power[0]);
        sinceHit = hit ? 0 : std::min (sinceHit + 1, windowTicks);
        followBeats (levelDb);
        followWindow (levelDb);

        const bool steady = sinceHit >= windowTicks && filled == closed.size() && isSteady();
        holding = steady && (holding || beating >= windowTicks);
        if (holding)
        {
            const float loudest = std::max (current.loudest, window.loudest);
            held = std::max (held, sustainedDb); // from where the level is
            held = loudest + settle * (held - loudest);
            held = std::min (held, levelDb + kReachDb);
        }
        else
        {
            held = std::max (kNone, held - fallPerTick);
        }

        if (held > sustainedDb)
            return held;
        held = kNone;
        return sustainedDb;
    }

    bool isHolding() const noexcept { return holding; }

private:
    static constexpr float kNone = -1000.0f;
    static constexpr float kTiny = 1.0e-20f; // no denormals, and a power that is never 0
    static constexpr std::size_t kBuckets = 8;

    /** The loudest level and the power's range over a stretch of time. */
    struct Stretch
    {
        void add (float levelDb, float p) noexcept
        {
            loudest = std::max (loudest, levelDb);
            least = std::min (least, p);
            most = std::max (most, p);
        }
        void add (const Stretch& s) noexcept
        {
            loudest = std::max (loudest, s.loudest);
            least = std::min (least, s.least);
            most = std::max (most, s.most);
        }
        float loudest = kNone, least = 1.0e30f, most = 0.0f;
    };

    bool isSteady() const noexcept
    {
        constexpr float ratio = 1.3335214f; // 10^(kSteadyDb / 10)
        return std::max (current.most, window.most) <= ratio * std::min (current.least, window.least);
    }

    /** Ticks since the level's last peak, and since they last lay too far apart. */
    void followBeats (float levelDb) noexcept
    {
        sincePeak = std::min (sincePeak + 1, beatTicks);
        if (rising)
        {
            turn = std::max (turn, levelDb);
            if (levelDb < turn - kTurnDb)
            {
                rising = false;
                turn = levelDb;
                sincePeak = 0;
            }
        }
        else
        {
            turn = std::min (turn, levelDb);
            if (levelDb > turn + kTurnDb)
            {
                rising = true;
                turn = levelDb;
            }
        }
        beating = sincePeak >= beatTicks ? 0 : std::min (beating + 1, windowTicks);
    }

    void followWindow (float levelDb) noexcept
    {
        current.add (levelDb, power[1]);
        if (--countdown > 0)
            return;
        closed[oldest] = current;
        oldest = oldest + 1 == closed.size() ? 0 : oldest + 1;
        filled = std::min (filled + 1, closed.size());
        window = {};
        for (const auto& bucket : closed)
            window.add (bucket);
        current = {};
        countdown = bucketTicks;
    }

    int windowTicks = 3600, bucketTicks = 450, beatTicks = 1140;
    float smooth = 0.0f, settle = 0.0f, fallPerTick = 0.0f;

    bool holding = false;
    float held = kNone;
    std::array<float, 2> power {};
    int sinceHit = 0;
    bool rising = true;
    float turn = kNone; // the peak or the valley so far
    int sincePeak = 1140, beating = 0;
    std::array<Stretch, kBuckets - 1> closed {};
    Stretch current, window; // the open bucket; the closed ones together
    int countdown = 450;
    std::size_t oldest = 0, filled = 0;
};
} // namespace flub
