// Flubsound Pro - a captured stream against the programme that was played
// (docs/13 S12: the capture soak).
//
// The capture soak's source program plays a programme that can be rendered
// again here, sample for sample. The comparer is given what the capture
// delivered, in order, and says exactly what happened to it on the way:
//   lost       programme frames that never arrived;
//   extra      frames that arrived and are not the programme's (silence the
//              source or Windows put in when somebody was late);
//   altered    frames that arrived in place of the programme's with other
//              values.
// It starts at the first frame that is not digital silence, which is the
// programme's first (the source plays silence until it is told to begin).
// From then on every frame must be the programme's next one. When one is not,
// that is a break: the comparer looks for the last kNeedle frames it got in
// the programme around the expected place (kBackSeconds before to
// kForwardSeconds after, plus the time already spent looking) and goes on
// from there. The programme must not repeat itself exactly (the soak's music
// does not: free-running oscillators and noise).
//
// Windows hands a captured stream over bit for bit (measured on the owner's
// PC), but its per-app volume is applied before the capture, so the gain is
// measured at the start and a frame matches within kTolerance of the
// programme times that gain.
//
// Message thread; allocates in prepare() only (and for the list of breaks).
#pragma once

#include <cstdint>
#include <functional>
#include <vector>

namespace flub::app
{
class ProgrammeComparer
{
public:
    static constexpr int kNeedle = 64;            // frames that must match to go on after a break
    static constexpr int kGainFrames = 4096;      // the start, for the gain
    static constexpr double kBackSeconds = 0.5, kForwardSeconds = 2.0;
    static constexpr double kGiveUpSeconds = 5.0; // no match for this long: the rest is not compared
    static constexpr float kTolerance = 2.0e-6f;  // -114 dBFS
    static constexpr size_t kMaxBreaks = 200;     // listed; the counts are complete

    /** Renders the programme's next `numFrames` frames, from its first on. */
    using Render = std::function<void (float* left, float* right, int numFrames)>;

    struct Break
    {
        int64_t frame = 0;          // the first frame that did not match (frames given since prepare)
        int64_t programmeFrame = 0; // the programme frame that was expected there
        int64_t lost = 0, extra = 0, altered = 0;
        int64_t silent = 0;         // of the extra and altered ones: digital silence
        bool resolved = false;      // false: never found again (or still looking at the end)
    };

    enum class State
    {
        Waiting, // only silence so far
        Gain,    // collecting the start
        Matching,
        Looking, // after a break
        Lost     // given up: what arrives is not the programme
    };

    void prepare (double sampleRate, Render renderProgramme);

    /** The next `numFrames` captured frames. */
    void process (const float* left, const float* right, int numFrames);
    /** `numFrames` captured frames the caller could not hand over: they are
        neither compared nor counted as lost. */
    void skip (int64_t numFrames);
    /** The end: a break still open is listed as unresolved. */
    void finish();

    State getState() const noexcept { return state; }
    bool hasStarted() const noexcept { return state != State::Waiting; }
    /** The captured frame that was the programme's first; -1 before it. */
    int64_t getStartFrame() const noexcept { return startFrame; }
    /** Frames that were the programme's. */
    int64_t getMatched() const noexcept { return matched; }
    int64_t getLost() const noexcept { return lost; }
    int64_t getExtra() const noexcept { return extra; }
    int64_t getAltered() const noexcept { return altered; }
    int64_t getSilent() const noexcept { return silent; }
    int64_t getNumBreaks() const noexcept { return numBreaks; }
    const std::vector<Break>& getBreaks() const noexcept { return breaks; }
    /** The source's volume as measured at the start (1 = untouched). */
    float getGain() const noexcept { return gain; }
    /** The largest difference of a frame that matched. */
    float getLargestDifference() const noexcept { return largestDifference; }

private:
    void take (float left, float right);
    void start();
    void compare (float left, float right);
    void openBreak (float left, float right);
    void look();
    void resolve (int64_t needleProgrammeFrame);
    void ensureRendered (int64_t endFrame);
    bool matches (float left, float right, int64_t programmeFrame) const noexcept;
    size_t slot (int64_t programmeFrame) const noexcept { return static_cast<size_t> (programmeFrame % static_cast<int64_t> (refLeft.size())); }

    double rate = 48000.0;
    Render render;
    State state = State::Waiting;
    std::vector<float> refLeft, refRight;   // the programme, a ring
    std::vector<float> scratchLeft, scratchRight;
    int64_t rendered = 0;                   // programme frames rendered so far
    std::vector<float> pendingLeft, pendingRight; // the start (Gain) or the frames since a break (Looking)
    int64_t lookedAt = 0;                   // pending frames look() has seen
    int64_t skippedInBreak = 0;             // frames of the open break the caller skipped

    int64_t given = 0, startFrame = -1, nextProgramme = 0;
    int64_t matched = 0, lost = 0, extra = 0, altered = 0, silent = 0, numBreaks = 0;
    float gain = 1.0f, largestDifference = 0.0f;
    Break open;
    std::vector<Break> breaks;
};
} // namespace flub::app
