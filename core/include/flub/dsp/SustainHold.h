// Flubsound Pro - sustain hold: a control-rate level that stops following
// the beat of a sustained chord (docs/13 S11, docs/03 §4.3.3).
//
// Two sustained bass notes beat: 50 + 63 Hz peak 13 times a second, and a
// detector fast enough to catch a hit follows every beat. What it drives then
// moves with it, and a boost that moves 13 times a second is intermodulation.
//
// process() takes the detector's level (dB, one value per control tick) and
// returns a level that is never below it:
//   - until a peak comes back it IS the input, to the bit: a hit, a kick, a
//     single note with any decay and a slow swell keep the detector's timing;
//   - once the level has come back to the same peak (a local maximum within
//     kReachDb of the last one, or of the loudest one, at most kMaxSpacingMs
//     after it) the bass is sustained: the level holds for the spacing of
//     the peaks (the larger of the last two) + 1/8, so the next peak meets it
//     where it was. The first dip is followed, the second one is not;
//   - peaks that vary by a few tenths of a dB from beat to beat (the tones'
//     phases) do not move it: the held level settles on the recent peaks at
//     a rate that grows with the square of the distance (0.1 dB: 0.05 dB/s,
//     1 dB: 2.8 dB/s), so a chord that decays or changes takes it along;
//   - when no peak comes back in that time it settles on the input by the
//     same law, at most as fast as the detector's own release (the rate given
//     to prepare()): the recovery after a sustained chord is the detector's,
//     one peak spacing + 1/8 (and up to ~80 ms of the soft start) later;
//   - a peak more than kReachDb louder (a new note, a kick over the bass)
//     ends the hold and is followed as before.
//
// Beats from 1000 / kMaxSpacingMs = 3.3 Hz up are held. Events further apart
// (kicks up to 200 a minute) never hold each other's level.
#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>

namespace flub
{
class SustainHold
{
public:
    static constexpr float kReachDb = 1.5f;         // peaks this close are the same peak
    static constexpr double kMaxSpacingMs = 300.0;  // peaks further apart are separate events
    static constexpr double kSettleMs = 400.0;      // the held level towards the recent peaks
    static constexpr float kSettleLinearDb = 0.1f;  // below this distance the settling is exponential
    static constexpr float kReleasedDb = 0.1f;      // a hold that has come down to the level ends
    static constexpr float kHysteresisDb = 0.05f;   // a local maximum: the level has fallen this far

    /** `rate`: process() calls per second; `fallDbPerSecond`: the fall after
        a hold (the detector's own release). */
    void prepare (double rate, double fallDbPerSecond) noexcept
    {
        maxTicks = std::max (1, static_cast<int> (std::lround (kMaxSpacingMs * 0.001 * rate)));
        settleRate = static_cast<float> (1.0 / (kSettleMs * 0.001 * rate));
        fallPerTick = static_cast<float> (fallDbPerSecond / rate);
        reset();
    }

    void reset (float levelDb = -160.0f) noexcept
    {
        held = run = valley = levelDb;
        now = runAt = 0;
        last = loudest = Peak {};
        spacing = holdTicks = countdown = 0;
        rising = true;
    }

    /** The held level (dB): >= levelDb, and == levelDb while nothing holds. */
    float process (float levelDb) noexcept
    {
        ++now;
        if (rising)
        {
            if (levelDb >= run)
            {
                run = levelDb;
                runAt = now;
            }
            else if (levelDb < run - kHysteresisDb)
            {
                peak();
                rising = false;
                valley = levelDb;
            }
        }
        else
        {
            valley = std::min (valley, levelDb);
            if (levelDb > valley + kHysteresisDb)
            {
                rising = true;
                run = levelDb;
                runAt = now;
            }
        }

        if (holdTicks > 0 && rising && run > loudest.db + kReachDb)
            holdTicks = countdown = spacing = 0; // louder than what was held: followed as before

        if (levelDb >= held || holdTicks == 0)
        {
            held = levelDb;
        }
        else
        {
            // Settle on the last peak while the hold lasts, then on what has
            // arrived of a lower one, else on the level itself: slowly while
            // it is near, at the detector's release once it is well below.
            const float to = std::max (levelDb, countdown > 0 ? last.db : rising ? run : levelDb);
            countdown = std::max (0, countdown - 1);
            if (const float d = held - to; d > 0.0f)
                held -= std::min (fallPerTick, settleRate * d * (d + kSettleLinearDb));
            if (countdown == 0 && ! rising && held - levelDb < kReleasedDb)
                holdTicks = 0; // back on the level, no peak arriving: it follows again
        }
        return held;
    }

    bool isHolding() const noexcept { return holdTicks > 0; }

private:
    struct Peak
    {
        float db = -1000.0f;
        std::int64_t at = -(std::int64_t { 1 } << 40);
    };

    /** The level has turned down from `run`: a peak at runAt. */
    void peak() noexcept
    {
        const auto comesBackTo = [this] (const Peak& p) { return runAt - p.at <= maxTicks && std::abs (run - p.db) <= kReachDb; };
        const bool same = comesBackTo (last), sameAsLoudest = comesBackTo (loudest);
        const Peak current { run, runAt };
        if (same || sameAsLoudest)
        {
            const int ticks = static_cast<int> (runAt - (same ? last : loudest).at);
            const int recent = std::max (ticks, spacing); // the larger of the last two
            spacing = ticks;
            holdTicks = recent + recent / 8 + 1;
            countdown = std::max (countdown, holdTicks - static_cast<int> (now - runAt));
            last = current;
        }
        else if (countdown == 0 || run > loudest.db)
        {
            spacing = 0;
            last = current;
        }
        if (sameAsLoudest || run >= loudest.db || runAt - loudest.at > maxTicks)
            loudest = current;
    }

    int maxTicks = 900;
    float settleRate = 0.0f, fallPerTick = 0.0f;

    float held = -160.0f;
    float run = -160.0f, valley = -160.0f; // the current rise's maximum, the current fall's minimum
    std::int64_t now = 0, runAt = 0;
    bool rising = true;
    Peak last, loudest; // the last peak, the loudest one of the last kMaxSpacingMs
    int spacing = 0, holdTicks = 0, countdown = 0;
};
} // namespace flub
