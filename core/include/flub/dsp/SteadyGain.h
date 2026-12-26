// Flubsound Pro - steady gain: a level-driven gain that stops riding on the
// beats of steady sound (docs/13 S17, docs/03 §3.3).
//
// A chord of synths is steady to the ear, but its partials beat: in one band
// the level moves by several dB, 5 to 30 times a second. A band whose
// threshold lies inside that movement cuts on every crest and lets go in
// every dip, and a gain that moves like that adds sidebands to every note.
//
// process() takes the band's detector level (dB) and the gain its attack and
// release have made of it (dB), one pair per control tick, and returns the
// gain to apply:
//   - from an event on it IS the gain it was given, to the bit, for at least
//     kFollowMs. An event is: the level kRiseDb over its own mean (a kick, a
//     new loud note, a sibilant), kFallDb under it (a note that ends, a kick
//     that dies away) or below kSilenceDb, or a gain that has moved
//     kGainOffDb away from the held one for about kRecentMs. A row of hits
//     is one event after another and is followed throughout;
//   - while the sound stays inside that window the output becomes the mean of
//     the gain it is given, over kMeanShare of the time since it began and
//     at most kMeanMaxMs. It is a mean of the same gain, so the average cut
//     (or lift) stays what it was, however long the sound lasts. The mean
//     waits while the gain is still on its way after the event, moving one
//     way only (kOneWay): a single note's gain settles as it did;
//   - an event ends the mean at once: what separated the held gain from the
//     one it was given just before fades with kReturnMs, on top of a gain
//     that already moves at the band's own attack or release (nothing did
//     when the band was at rest: its first hit is followed to the bit).
//
// The level is read with a release of at least kLevelReleaseMs, so a treble
// band's short peak hold does not make every gap between two crests an event.
// Beats slower than about 5 Hz with deep dips, and slow swells of more than
// the window, are followed as before: they are movement one can hear.
#pragma once

#include "flub/common/Realtime.h"

#include <algorithm>
#include <cmath>

namespace flub
{
class SteadyGain
{
public:
    static constexpr float kRiseDb = 5.0f;          // the peaks of steady chords, pads and noise reach 3 .. 4.5 dB over their mean
    static constexpr float kFallDb = 7.5f;          // the dips of a beating semitone 7 dB under it
    static constexpr float kSilenceDb = -100.0f;    // nothing to hold below this: the band goes to rest
    static constexpr float kGainOffDb = 1.0f;       // the held gain is never further than this from the gain's recent mean ...
    static constexpr double kRecentMs = 100.0;      // ... over this time constant
    static constexpr double kFollowMs = 200.0;      // after an event the gain is followed for this long
    static constexpr float kMeanShare = 0.35f;      // then averaged over this share of the time since then
    static constexpr double kMeanMaxMs = 2000.0;    // at most
    static constexpr double kMeanMinMs = 20.0;      // the level's own mean starts with this time constant
    static constexpr float kOneWay = 0.95f;         // still settling: this share of its recent movement has one sign
    static constexpr double kReturnMs = 3.0;        // back from the held gain
    static constexpr double kLevelReleaseMs = 25.0; // the level's release, at least

    /** `rate`: process() calls per second. */
    void prepare (double rate) noexcept
    {
        const auto ticks = [rate] (double ms) { return static_cast<float> (std::max (1.0, ms * 0.001 * rate)); };
        followTicks = ticks (kFollowMs);
        meanMaxTicks = ticks (kMeanMaxMs);
        meanMinTicks = ticks (kMeanMinMs);
        recentCoeff = static_cast<float> (1.0 - std::exp (-1000.0 / (kRecentMs * rate)));
        returnCoeff = static_cast<float> (std::exp (-1000.0 / (kReturnMs * rate)));
        fallPerTick = static_cast<float> (8.685889638 * 1000.0 / (kLevelReleaseMs * rate)); // 20 log10 (e)
        reset();
    }

    void reset() noexcept FLUB_NONBLOCKING
    {
        valid = averaging = false;
        offset = 0.0f;
    }

    /** The gain to apply (dB). `hold` false: the gain is followed as it is
        (from a held one within a few kReturnMs). */
    float process (float levelDb, float gainDb, bool hold = true) noexcept FLUB_NONBLOCKING
    {
        if (! std::isfinite (levelDb) || ! std::isfinite (gainDb))
        {
            reset();
            return gainDb;
        }
        if (! valid)
        {
            valid = true;
            level = levelDb;
            recent = out = given = gainDb;
            event();
        }
        level = std::max (levelDb, level - fallPerTick);
        age = std::min (age + 1.0f, meanMaxTicks);
        mean += (level - mean) / std::max (age, meanMinTicks);
        const float off = gainDb - recent;
        recent = std::abs (off) < kLanded ? gainDb : recent + off * recentCoeff;
        moves += (std::abs (off) - moves) * recentCoeff;
        drift += (off - drift) * recentCoeff;
        if (moves < kLanded)
            moves = drift = 0.0f;

        const float over = level - mean;
        if (! hold || over > kRiseDb || over < -kFallDb || level < kSilenceDb || (averaging && std::abs (recent - out) > kGainOffDb))
        {
            if (averaging)
                offset = out - given;
            averaging = false;
            recent = gainDb;
            event();
        }
        given = gainDb;

        if (averaging || (age >= followTicks && std::abs (drift) <= kOneWay * moves))
        {
            averaging = true;
            meanTicks = std::min (meanTicks + kMeanShare, meanMaxTicks);
            out += (gainDb - out) / std::max (1.0f, meanTicks);
            if (std::abs (gainDb - out) < kLanded)
                out = gainDb; // a gain that stands still is reached, not approached for ever
        }
        else
        {
            offset *= returnCoeff;
            if (std::abs (offset) < kLanded)
                offset = 0.0f;
            out = gainDb + offset;
        }
        return out;
    }

    /** Whether the output is the mean (false: the gain as it is given). */
    bool isHolding() const noexcept { return averaging; }

    /** Whether the output is the gain as it is given, to the bit. */
    bool isFollowing() const noexcept { return ! averaging && offset == 0.0f; }

private:
    static constexpr float kLanded = 1.0e-5f; // dB

    void event() noexcept
    {
        age = meanTicks = moves = drift = 0.0f;
        mean = level;
    }

    float followTicks = 600.0f, meanMaxTicks = 6000.0f, meanMinTicks = 60.0f;
    float recentCoeff = 0.0f, returnCoeff = 0.0f, fallPerTick = 0.0f;

    bool valid = false, averaging = false;
    float level = 0.0f, mean = 0.0f, age = 0.0f; // the level read, its mean and the ticks since the last event
    float recent = 0.0f, given = 0.0f;           // the gain's recent mean and its last value
    float moves = 0.0f, drift = 0.0f;            // its movement about that mean, without and with its sign
    float meanTicks = 0.0f;                      // what the output averages over
    float out = 0.0f, offset = 0.0f;
};
} // namespace flub
