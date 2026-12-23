// The blind test's playback (docs/13 S14): LoopCapture records a strip's
// input without losing a frame, LoopPlayer plays one of several loops in the
// strip's place with the same envelope at every switch, and MixEngine puts it
// after the strip's chain so that the strip and every other strip run on
// untouched.
#include "TestFramework.h"

#include "flub/analysis/LoopCapture.h"
#include "flub/engine/LoopPlayer.h"
#include "flub/engine/MixEngine.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <limits>
#include <memory>
#include <string>
#include <utility>
#include <vector>

using namespace flub;

namespace
{
constexpr double kRate = 48000.0;
constexpr int kSwitch = 240;                // kSwitchMs at 48 kHz
constexpr int kLiveFade = 480, kGap = 1920; // kLiveFadeMs, kGapMs

/** Loops whose left channel is value(loop, frame) and whose right one is its negative. */
template <class Fn>
std::shared_ptr<const LoopSet> makeLoops (int count, int length, Fn value, double rate = kRate)
{
    auto set = std::make_shared<LoopSet>();
    set->length = length;
    set->sampleRate = rate;
    for (int i = 0; i < count; ++i)
    {
        AudioBuffer b (2, length);
        for (int k = 0; k < length; ++k)
        {
            b.channel (0)[k] = value (i, k);
            b.channel (1)[k] = -b.channel (0)[k];
        }
        set->loops.push_back (std::move (b));
    }
    return set;
}

/** Runs the player for `frames` in blocks of `block` and appends the left sound and the live gain. */
void run (LoopPlayer& player, int frames, int block, std::vector<float>& sound, std::vector<float>& live)
{
    for (int pos = 0; pos < frames; pos += block)
    {
        const int n = std::min (block, frames - pos);
        player.process (n);
        sound.insert (sound.end(), player.sound (0), player.sound (0) + n);
        live.insert (live.end(), player.liveGain(), player.liveGain() + n);
        for (int k = 0; k < n; ++k)
            CHECK (player.sound (1)[k] == -player.sound (0)[k] || (player.sound (0)[k] == 0.0f && player.sound (1)[k] == 0.0f));
    }
}

/** What a listener hears of one switch: play `from`, press `to`, and the 20 ms after the press. */
std::vector<float> heardSwitch (const std::shared_ptr<const LoopSet>& loops, int from, int to, int block)
{
    LoopPlayer p;
    REQUIRE (p.prepare (loops, block));
    std::vector<float> sound, live;
    p.select (from);
    run (p, kLiveFade + kGap + 4096, block, sound, live);
    const auto start = sound.size();
    p.select (to);
    run (p, 960, block, sound, live);
    CHECK (p.getPlaying() == to);
    CHECK (p.getSwitchCount() == 2);
    return { sound.begin() + static_cast<std::ptrdiff_t> (start), sound.end() };
}
} // namespace

TEST_CASE ("LoopCapture: keeps every frame of every channel in order, a missing input is silence and it stops when full")
{
    LoopCapture cap;
    CHECK (! cap.isComplete()); // not prepared
    cap.prepare (8, 1000);
    std::array<std::vector<float>, 8> in;
    std::array<const float*, 8> ptr {};
    for (size_t c = 0; c < 8; ++c)
    {
        in[c].resize (512);
        for (size_t k = 0; k < in[c].size(); ++k)
            in[c][k] = 0.001f * static_cast<float> (c + 1) + 0.0001f * static_cast<float> (k);
        ptr[c] = in[c].data();
    }
    cap.write (ptr.data(), 8, 512);
    CHECK (cap.framesWritten() == 512);
    CHECK (! cap.isComplete());
    cap.write (nullptr, 0, 88); // not fed
    in[1][3] = std::numeric_limits<float>::quiet_NaN();
    in[0][4] = std::numeric_limits<float>::infinity();
    in[0][5] = -0.75f;
    cap.write (ptr.data(), 2, 512); // stereo now, and 112 frames too many
    CHECK (cap.framesWritten() == 1000);
    CHECK (cap.isComplete());
    cap.write (ptr.data(), 8, 512); // ignored
    CHECK (cap.framesWritten() == 1000);

    const auto& a = cap.getAudio();
    REQUIRE (a.getNumChannels() == 8);
    CHECK (a.channel (7)[511] == in[7][511]);
    CHECK (a.channel (0)[512] == 0.0f);
    CHECK (a.channel (7)[599] == 0.0f);
    CHECK (a.channel (1)[600] == in[1][0]);
    CHECK (a.channel (1)[603] == 0.0f); // the NaN
    CHECK (a.channel (0)[604] == 0.0f); // the Inf
    CHECK (a.channel (0)[605] == -0.75f);
    CHECK (a.channel (2)[605] == 0.0f); // no such input channel
    CHECK (a.channel (1)[999] == in[1][399]);
    CHECK (cap.getPeak() == 0.75f);
}

TEST_CASE ("LoopPlayer: the live strip fades out, a gap, the loops from their first sample and back, at every block size")
{
    const auto loops = makeLoops (2, 5000, [] (int i, int k) { return (i == 0 ? 1.0f : 2.0f) + 0.0001f * static_cast<float> (k); });
    std::vector<float> first, firstLive;
    for (const int block : { 64, 480, 1000, 4096 })
    {
        LoopPlayer p;
        REQUIRE (p.prepare (loops, block));
        CHECK (! p.isFinished());
        std::vector<float> sound, live;
        p.select (0);
        run (p, 12000, block, sound, live);
        CHECK (p.getPlaying() == 0);

        // The live strip: a falling raised cosine, then exactly zero.
        CHECK (live[0] > 0.999f);
        for (size_t k = 1; k < static_cast<size_t> (kLiveFade); ++k)
            CHECK (live[k] < live[k - 1]);
        for (size_t k = static_cast<size_t> (kLiveFade); k < live.size(); ++k)
            CHECK (live[k] == 0.0f);
        // The gap, then loop 0 from its first sample, fading in over half a switch.
        for (size_t k = 0; k < static_cast<size_t> (kLiveFade + kGap); ++k)
            CHECK (sound[k] == 0.0f);
        const auto begin = static_cast<size_t> (kLiveFade + kGap);
        CHECK (sound[begin] > 0.0f && sound[begin] < 0.001f);
        const auto full = begin + static_cast<size_t> (kSwitch / 2);
        CHECK (sound[full] == loops->loops[0].channel (0)[kSwitch / 2]);
        CHECK (sound[begin + 4999] == loops->loops[0].channel (0)[4999]);
        CHECK (sound[begin + 5000] == loops->loops[0].channel (0)[0]); // round and round
        CHECK (sound[11999] == loops->loops[0].channel (0)[(12000 - 1 - kLiveFade - kGap) % 5000]);
        // The same at every block size.
        if (first.empty())
        {
            first = sound;
            firstLive = live;
        }
        CHECK (sound == first);
        CHECK (live == firstLive);

        // And back: the loop out, the gap, the live strip in, finished.
        p.finish();
        sound.clear();
        live.clear();
        run (p, 5 * block + 4096, block, sound, live);
        CHECK (p.isFinished());
        CHECK (p.getPlaying() == -1);
        for (size_t k = static_cast<size_t> (kSwitch / 2); k < sound.size(); ++k)
            CHECK (sound[k] == 0.0f);
        const auto back = static_cast<size_t> (kSwitch / 2 + kGap);
        CHECK (live[back - 1] == 0.0f);
        CHECK (live[back] > 0.0f && live[back] < 0.001f);
        CHECK (live[back + static_cast<size_t> (kLiveFade)] == 1.0f);
        CHECK (live.back() == 1.0f);
    }
}

TEST_CASE ("LoopPlayer: every switch has the same envelope, X on the playing side included")
{
    // Both loops hold 1: what is heard IS the envelope. Pressing the side
    // that plays (X = A) and the other one (X = B) must give the same
    // samples, at every block size and rate-independent of which was playing.
    const auto flat = makeLoops (3, 6000, [] (int, int) { return 1.0f; });
    const auto reference = heardSwitch (flat, 0, 0, 480);
    REQUIRE (reference.size() == 960);
    for (const int block : { 64, 480, 960 })
        for (const auto& [from, to] : { std::pair { 0, 0 }, std::pair { 0, 1 }, std::pair { 1, 0 }, std::pair { 1, 1 }, std::pair { 2, 1 }, std::pair { 0, 2 } })
            CHECK (heardSwitch (flat, from, to, block) == reference);

    // The envelope: out over 2.5 ms, in over 2.5 ms, symmetric, then exactly the loop.
    float sum = 0.0f;
    for (size_t k = 0; k < static_cast<size_t> (kSwitch); ++k)
    {
        CHECK (reference[k] >= 0.0f && reference[k] < 1.0f);
        CHECK (reference[k] == reference[static_cast<size_t> (kSwitch - 1) - k]);
        sum += reference[k];
    }
    CHECK_NEAR (sum, 0.5f * kSwitch, 0.01f); // a raised cosine's mean
    for (size_t k = static_cast<size_t> (kSwitch); k < reference.size(); ++k)
        CHECK (reference[k] == 1.0f);
}

TEST_CASE ("LoopPlayer: a switch is sample synchronous and plays each side at its own position only")
{
    // Different programmes: before the middle of the switch only the old
    // side is heard, after it only the new one, both on the shared position.
    const auto loops = makeLoops (2, 6000, [] (int i, int k) { return (i == 0 ? 1.0f : -3.0f) * (1.0f + 0.0001f * static_cast<float> (k)); });
    const auto flat = makeLoops (1, 6000, [] (int, int) { return 1.0f; });
    const auto envelope = heardSwitch (flat, 0, 0, 480);
    const int start = 4096; // the position at the press (heardSwitch)
    for (const int to : { 0, 1 })
    {
        const auto heard = heardSwitch (loops, 0, to, 480);
        for (int k = 0; k < 960; ++k)
        {
            const auto& side = loops->loops[static_cast<size_t> (k < kSwitch / 2 ? 0 : to)];
            const float expected = side.channel (0)[(start + k) % 6000];
            CHECK (heard[static_cast<size_t> (k)] == (k < kSwitch ? envelope[static_cast<size_t> (k)] * expected : expected));
        }
    }
}

TEST_CASE ("LoopPlayer: presses during a switch are taken in turn, the last one wins, and bad loops are refused")
{
    const auto loops = makeLoops (3, 6000, [] (int i, int) { return static_cast<float> (i + 1); });
    LoopPlayer p;
    REQUIRE (p.prepare (loops, 64));
    std::vector<float> sound, live;
    p.select (0);
    run (p, kLiveFade + kGap + 1024, 64, sound, live);
    CHECK (p.getPlaying() == 0);
    p.select (1); // both before the audio thread looks: one switch, to the last
    p.select (2);
    run (p, 640, 64, sound, live);
    CHECK (p.getPlaying() == 2);
    CHECK (p.getSwitchCount() == 2);
    p.select (1);
    run (p, 64, 64, sound, live); // half way into the fade-out
    p.select (0);                 // joins it
    run (p, 640, 64, sound, live);
    CHECK (p.getPlaying() == 0);
    CHECK (p.getSwitchCount() == 3);
    p.select (1);
    run (p, 192, 64, sound, live); // into the fade-in of 1
    p.select (2);                  // a switch of its own
    run (p, 640, 64, sound, live);
    CHECK (p.getPlaying() == 2);
    CHECK (p.getSwitchCount() == 5);
    CHECK (sound.back() == 3.0f);
    p.select (7); // no such loop
    p.select (-1);
    run (p, 640, 64, sound, live);
    CHECK (p.getPlaying() == 2);
    CHECK (p.getSwitchCount() == 5);

    CHECK (! p.prepare (nullptr, 64));
    CHECK (p.isFinished());
    CHECK (! p.prepare (makeLoops (0, 6000, [] (int, int) { return 0.0f; }), 64));
    CHECK (! p.prepare (makeLoops (9, 6000, [] (int, int) { return 0.0f; }), 64));
    CHECK (! p.prepare (makeLoops (1, 100, [] (int, int) { return 0.0f; }), 64)); // shorter than a switch
    CHECK (p.prepare (makeLoops (8, 6000, [] (int, int) { return 0.0f; }, 192000.0), 64));
}

TEST_CASE ("LoopPlayer: ending before a loop was heard brings the live strip back")
{
    const auto loops = makeLoops (1, 6000, [] (int, int) { return 1.0f; });
    LoopPlayer p;
    REQUIRE (p.prepare (loops, 480));
    std::vector<float> sound, live;
    run (p, 240, 240, sound, live); // half way into the live fade
    p.finish();
    run (p, 6000, 480, sound, live);
    CHECK (p.isFinished());
    CHECK (std::all_of (sound.begin(), sound.end(), [] (float x) { return x == 0.0f; }));
    CHECK (live.back() == 1.0f);
    for (size_t k = 1; k < live.size(); ++k)
        CHECK (std::abs (live[k] - live[k - 1]) < 0.004f); // no jump
}

// =============================================================================
// MixEngine::setStripReplacement
// =============================================================================
namespace
{
constexpr int kBlock = 256;

/** An engine with two music strips (Balanced chains, a few modules at work)
    fed by two sines; `silence` strips get zeros, `unfed` ones nullptr. */
struct Rig
{
    MixEngine engine;
    AudioBuffer a { 2, kBlock }, b { 2, kBlock }, out { 2, kBlock };
    std::vector<float> heard;
    int frame = 0;
    bool feedA = true;

    explicit Rig (const char* first = "Main")
    {
        std::vector<StripConfig> strips (2);
        strips[0].name = first;
        strips[1].name = "Other";
        engine.configure (strips, kRate, kBlock);
        for (int s = 0; s < 2; ++s)
            engine.params (s).set (param::BoostIntensity, 0.6f);
        engine.setIdleHoldSeconds (0.05);
    }
    void step (const MixEngine::StripReplacement& r = {}, float levelA = 0.2f)
    {
        for (int k = 0; k < kBlock; ++k, ++frame)
        {
            const float t = static_cast<float> (frame) / static_cast<float> (kRate);
            for (int c = 0; c < 2; ++c)
            {
                a.channel (c)[k] = levelA * std::sin (6.2831853f * 220.0f * t);
                b.channel (c)[k] = 0.1f * std::sin (6.2831853f * 1000.0f * t);
            }
        }
        const AudioBlock ba = a.block(), bb = b.block();
        const std::array<const AudioBlock*, 2> in { feedA ? &ba : nullptr, &bb };
        engine.setStripReplacement (r);
        engine.process (in.data(), out.block());
        heard.insert (heard.end(), out.channel (0), out.channel (0) + kBlock);
    }
};
const std::vector<float>& constant (float v)
{
    static std::vector<float> zero (kBlock, 0.0f), one (kBlock, 1.0f), quarter (kBlock, 0.25f);
    return v == 0.0f ? zero : v == 1.0f ? one : quarter;
}
} // namespace

TEST_CASE ("MixEngine: a strip replacement at unity live gain and silence changes nothing, and ends with its block")
{
    Rig plain, used;
    for (int i = 0; i < 60; ++i)
    {
        plain.step();
        used.step (i >= 20 && i < 30 ? MixEngine::StripReplacement { 0, constant (0.0f).data(), constant (0.0f).data(), constant (1.0f).data() }
                                     : MixEngine::StripReplacement {});
    }
    CHECK (plain.heard == used.heard);
    // Unknown strips and missing arrays: none.
    plain.step();
    used.step ({ 5, constant (0.25f).data(), constant (0.25f).data(), constant (0.0f).data() });
    plain.step();
    used.step ({ 0, constant (0.25f).data(), nullptr, constant (0.0f).data() });
    CHECK (plain.heard == used.heard);
}

TEST_CASE ("MixEngine: a replaced strip runs on: afterwards the output is what it would have been, bit for bit")
{
    Rig plain, used;
    for (int i = 0; i < 120; ++i)
    {
        plain.step();
        // Strip 0 silenced and the sound equal to silence: only strip 1 is heard.
        used.step (i >= 20 && i < 60 ? MixEngine::StripReplacement { 0, constant (0.0f).data(), constant (0.0f).data(), constant (0.0f).data() }
                                     : MixEngine::StripReplacement {});
    }
    const auto from = static_cast<size_t> (30 * kBlock), to = static_cast<size_t> (50 * kBlock);
    CHECK (! std::equal (plain.heard.begin() + static_cast<std::ptrdiff_t> (from), plain.heard.begin() + static_cast<std::ptrdiff_t> (to),
                         used.heard.begin() + static_cast<std::ptrdiff_t> (from)));
    // The master limiter's envelope is idle at these levels: from its latency on the same samples.
    const auto after = static_cast<size_t> (62 * kBlock);
    CHECK (std::equal (plain.heard.begin() + static_cast<std::ptrdiff_t> (after), plain.heard.end(), used.heard.begin() + static_cast<std::ptrdiff_t> (after)));
}

TEST_CASE ("MixEngine: the replacement takes the strip's gain and mute, and plays for a strip that is not fed or frozen")
{
    const MixEngine::StripReplacement tone { 0, constant (0.25f).data(), constant (0.25f).data(), constant (0.0f).data() };
    // Strip 1 muted: only the replacement is heard.
    const auto level = [&] (bool fed, float input, float gainDb, bool muted)
    {
        Rig r;
        r.engine.setStripMuted (1, true);
        r.engine.setStripGainDb (0, gainDb);
        r.engine.setStripMuted (0, muted);
        r.feedA = fed;
        for (int i = 0; i < 40; ++i)
            r.step ({}, input);
        CHECK (r.engine.isStripFrozen (0) == (fed && input == 0.0f));
        const float before = r.heard.back();
        for (int i = 0; i < 40; ++i)
            r.step (tone, input);
        const float during = r.heard.back();
        for (int i = 0; i < 40; ++i)
            r.step ({}, input);
        if (! fed || input == 0.0f)
        {
            CHECK_NEAR (before, 0.0f, 1.0e-6f);
            CHECK_NEAR (r.heard.back(), 0.0f, 1.0e-6f);
        }
        return during;
    };
    CHECK_NEAR (level (true, 0.2f, 0.0f, false), 0.25f, 1.0e-5f);
    CHECK_NEAR (level (true, 0.2f, -6.0206f, false), 0.125f, 1.0e-5f);
    CHECK_NEAR (level (true, 0.2f, 0.0f, true), 0.0f, 1.0e-6f);
    CHECK_NEAR (level (false, 0.2f, 0.0f, false), 0.25f, 1.0e-5f);
    CHECK_NEAR (level (false, 0.2f, -6.0206f, false), 0.125f, 1.0e-5f);
    CHECK_NEAR (level (true, 0.0f, 0.0f, false), 0.25f, 1.0e-5f);     // frozen
    CHECK_NEAR (level (true, 0.0f, -6.0206f, false), 0.125f, 1.0e-5f);
}

TEST_CASE ("MixEngine: a replaced Game or Chat strip runs with the chat duck and its room, fed or not")
{
    for (const bool chat : { false, true })
        for (const bool fed : { true, false })
        {
            Rig r (chat ? "Chat" : "Game");
            r.engine.setChatDuck (true);
            r.feedA = fed;
            const MixEngine::StripReplacement tone { 0, constant (0.25f).data(), constant (0.25f).data(), constant (0.0f).data() };
            for (int i = 0; i < 60; ++i)
                r.step (i > 10 ? tone : MixEngine::StripReplacement {});
            for (const float x : r.heard)
                CHECK (std::isfinite (x) && std::abs (x) <= 1.0f);
            // 0.25 plus strip 1's sine (0.1 times its chain's gain).
            const auto last = std::max_element (r.heard.end() - 2 * kBlock, r.heard.end());
            CHECK (*last > 0.25f);
        }
}
