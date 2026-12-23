#include "ProgrammeComparer.h"

#include <algorithm>
#include <cmath>

namespace flub::app
{
namespace
{
constexpr int kRenderChunk = 512;
constexpr float kNeedleFloor = 1.0e-3f; // a needle must have some sound in it (-60 dBFS peak)
} // namespace

void ProgrammeComparer::prepare (double sampleRate, Render renderProgramme)
{
    rate = sampleRate > 0.0 ? sampleRate : 48000.0;
    render = std::move (renderProgramme);
    const auto seconds = [this] (double s) { return static_cast<size_t> (std::ceil (s * rate)); };
    // Everything look() may ask for: from kBackSeconds before the expected
    // frame to kGiveUpSeconds + kForwardSeconds after it.
    refLeft.assign (seconds (kBackSeconds + kGiveUpSeconds + kForwardSeconds + 0.5) + kRenderChunk, 0.0f);
    refRight.assign (refLeft.size(), 0.0f);
    scratchLeft.assign (kRenderChunk, 0.0f);
    scratchRight.assign (kRenderChunk, 0.0f);
    pendingLeft.clear();
    pendingRight.clear();
    pendingLeft.reserve (std::max<size_t> (seconds (kGiveUpSeconds + 0.5), kGainFrames));
    pendingRight.reserve (pendingLeft.capacity());
    breaks.clear();
    breaks.reserve (kMaxBreaks);
    open = {};
    state = State::Waiting;
    rendered = lookedAt = skippedInBreak = 0;
    given = nextProgramme = 0;
    startFrame = -1;
    matched = lost = extra = altered = silent = numBreaks = 0;
    gain = 1.0f;
    largestDifference = 0.0f;
}

void ProgrammeComparer::ensureRendered (int64_t endFrame)
{
    while (rendered < endFrame)
    {
        render (scratchLeft.data(), scratchRight.data(), kRenderChunk);
        for (size_t i = 0; i < static_cast<size_t> (kRenderChunk); ++i, ++rendered)
        {
            refLeft[slot (rendered)] = scratchLeft[i];
            refRight[slot (rendered)] = scratchRight[i];
        }
    }
}

bool ProgrammeComparer::matches (float left, float right, int64_t programmeFrame) const noexcept
{
    const size_t s = slot (programmeFrame);
    // Written so that a NaN does not match.
    return std::abs (left - gain * refLeft[s]) <= kTolerance && std::abs (right - gain * refRight[s]) <= kTolerance;
}

void ProgrammeComparer::process (const float* left, const float* right, int numFrames)
{
    constexpr int kStep = 128;
    for (int from = 0; from < numFrames; from += kStep)
    {
        for (int i = from; i < std::min (numFrames, from + kStep); ++i)
            take (left[i], right[i]);
        // The longer it looks, the more there is to look through and the
        // less often it does.
        const auto waiting = static_cast<int64_t> (pendingLeft.size());
        if (state == State::Looking && waiting - lookedAt > waiting / 16)
            look();
    }
}

void ProgrammeComparer::take (float left, float right)
{
    switch (state)
    {
        case State::Waiting:
            if (left == 0.0f && right == 0.0f)
                break;
            startFrame = given;
            state = State::Gain;
            [[fallthrough]];
        case State::Gain:
            pendingLeft.push_back (left);
            pendingRight.push_back (right);
            if (pendingLeft.size() == static_cast<size_t> (kGainFrames))
            {
                ++given;
                start();
                return;
            }
            break;
        case State::Matching: compare (left, right); break;
        case State::Looking:
            pendingLeft.push_back (left);
            pendingRight.push_back (right);
            break;
        case State::Lost: break;
    }
    ++given;
}

void ProgrammeComparer::start()
{
    // The programme's first frame that is not silence is the first one that
    // could be told from the silence before it.
    ensureRendered (kGainFrames + kRenderChunk);
    while (nextProgramme < kRenderChunk && refLeft[slot (nextProgramme)] == 0.0f && refRight[slot (nextProgramme)] == 0.0f)
        ++nextProgramme;

    // The source's volume: least squares over the start, and exactly 1 when
    // it is that close.
    double product = 0.0, energy = 0.0;
    for (size_t i = 0; i < pendingLeft.size(); ++i)
    {
        const size_t s = slot (nextProgramme + static_cast<int64_t> (i));
        product += static_cast<double> (pendingLeft[i]) * static_cast<double> (refLeft[s])
                   + static_cast<double> (pendingRight[i]) * static_cast<double> (refRight[s]);
        energy += static_cast<double> (refLeft[s]) * static_cast<double> (refLeft[s])
                  + static_cast<double> (refRight[s]) * static_cast<double> (refRight[s]);
    }
    const double g = energy > 0.0 ? product / energy : 1.0;
    gain = std::isfinite (g) && std::abs (g - 1.0) > 1.0e-5 && g > 0.01 && g < 4.0 ? static_cast<float> (g) : 1.0f;

    // The start itself, now that its gain is known.
    state = State::Matching;
    const auto startLeft = pendingLeft, startRight = pendingRight;
    pendingLeft.clear();
    pendingRight.clear();
    const int64_t now = given;
    given = startFrame;
    for (size_t i = 0; i < startLeft.size(); ++i)
    {
        if (state == State::Matching)
            compare (startLeft[i], startRight[i]);
        else
        {
            pendingLeft.push_back (startLeft[i]);
            pendingRight.push_back (startRight[i]);
        }
        ++given;
    }
    given = now;
}

void ProgrammeComparer::compare (float left, float right)
{
    ensureRendered (nextProgramme + 1);
    if (! matches (left, right, nextProgramme))
        return openBreak (left, right);
    const size_t s = slot (nextProgramme);
    largestDifference = std::max ({ largestDifference, std::abs (left - gain * refLeft[s]), std::abs (right - gain * refRight[s]) });
    ++matched;
    ++nextProgramme;
}

void ProgrammeComparer::openBreak (float left, float right)
{
    open = {};
    open.frame = given;
    open.programmeFrame = nextProgramme;
    ++numBreaks;
    state = State::Looking;
    lookedAt = 0;
    skippedInBreak = 0;
    pendingLeft.assign (1, left);
    pendingRight.assign (1, right);
}

void ProgrammeComparer::look()
{
    const auto count = static_cast<int64_t> (pendingLeft.size());
    lookedAt = count;
    if (count < kNeedle)
        return;
    const auto first = static_cast<size_t> (count - kNeedle);
    float peak = 0.0f;
    for (size_t i = first; i < static_cast<size_t> (count); ++i)
        peak = std::max ({ peak, std::abs (pendingLeft[i]), std::abs (pendingRight[i]) });

    if (peak >= kNeedleFloor * gain)
    {
        const auto found = [this, first] (int64_t at)
        {
            for (int i = 0; i < kNeedle; ++i)
                if (! matches (pendingLeft[first + static_cast<size_t> (i)], pendingRight[first + static_cast<size_t> (i)], at + i))
                    return false;
            return true;
        };
        const int64_t expected = open.programmeFrame + count + skippedInBreak - kNeedle; // nothing lost, nothing extra
        const int64_t from = std::max<int64_t> (0, open.programmeFrame - static_cast<int64_t> (kBackSeconds * rate));
        const int64_t to = expected + static_cast<int64_t> (kForwardSeconds * rate);
        ensureRendered (to + kNeedle);
        if (found (expected))
            return resolve (expected);
        for (int64_t at = from; at <= to; ++at)
            if (found (at))
                return resolve (at);
    }
    if (static_cast<double> (count + skippedInBreak) > kGiveUpSeconds * rate)
    {
        if (breaks.size() < kMaxBreaks)
            breaks.push_back (open);
        state = State::Lost;
    }
}

void ProgrammeComparer::resolve (int64_t needleProgrammeFrame)
{
    // Back from the needle: the first frame since the break that is the
    // programme's again.
    int64_t captured = static_cast<int64_t> (pendingLeft.size()) - kNeedle, programme = needleProgrammeFrame;
    while (captured > 0 && programme > 0
           && matches (pendingLeft[static_cast<size_t> (captured - 1)], pendingRight[static_cast<size_t> (captured - 1)], programme - 1))
    {
        --captured;
        --programme;
    }
    const int64_t strange = captured + skippedInBreak;          // frames that came in between
    const int64_t missed = programme - open.programmeFrame;     // programme frames passed over (negative: some came again)
    open.altered = std::max<int64_t> (0, std::min (strange, missed) - skippedInBreak);
    open.lost = std::max<int64_t> (0, missed - strange);
    open.extra = std::max<int64_t> (0, strange - missed);
    open.resolved = true;
    for (size_t i = 0; i < static_cast<size_t> (captured); ++i)
        if (pendingLeft[i] == 0.0f && pendingRight[i] == 0.0f)
            ++open.silent;

    lost += open.lost;
    extra += open.extra;
    altered += open.altered;
    silent += open.silent;
    if (breaks.size() < kMaxBreaks)
        breaks.push_back (open);
    // Frames that came a second time are extra ones, not matched again.
    matched += static_cast<int64_t> (pendingLeft.size()) - captured - std::max<int64_t> (0, -missed);
    nextProgramme = programme + static_cast<int64_t> (pendingLeft.size()) - captured;
    pendingLeft.clear();
    pendingRight.clear();
    state = State::Matching;
}

void ProgrammeComparer::skip (int64_t numFrames)
{
    if (numFrames <= 0)
        return;
    if (state == State::Gain)
        start();
    given += numFrames;
    if (state == State::Matching)
    {
        // Assume nothing happened to them; if something did, the next frame
        // is a break.
        nextProgramme += numFrames;
        ensureRendered (nextProgramme);
    }
    else if (state == State::Looking)
    {
        // The needle must be frames in a row.
        skippedInBreak += numFrames + static_cast<int64_t> (pendingLeft.size());
        pendingLeft.clear();
        pendingRight.clear();
        lookedAt = 0;
    }
}

void ProgrammeComparer::finish()
{
    if (state == State::Gain)
        start(); // a stream shorter than the start
    if (state == State::Looking)
        look();
    if (state == State::Looking && breaks.size() < kMaxBreaks)
        breaks.push_back (open);
}
} // namespace flub::app
