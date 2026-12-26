// Flubsound Pro - "Studio Monitors" for headphones (see StudioMonitors.h).
//
//   M = (L + R) / 2 -> correction -> M',  S = (L - R) / 2,  L' = M' + S,  R' = M' - S
//   ear e:  full_e = a_n x_e + a_f z^-ITD x_o,  dark_e = (1 - a_n) x_e + (1 - a_f) z^-ITD x_o
//           (x_e the speaker on the ear's side, x_o the other one)
//           + Room * the twelve reflections at that ear, split the same way
//   out_e = makeup (Room) * (full_e + LP (dark_e) + Room * tail_e)
//
// Head shadow. Brown-Duda's H(s) = (1 + alpha s / 2 w0) / (1 + s / 2 w0) is
// alpha + (1 - alpha) LP(s) with one low-pass for every angle, so all paths
// into an ear share a single filter and a path costs two multiplications.
//
// Tail. Diffusers (two Schroeder all-passes per channel) feed 16 lines of
// 14.8 - 50 ms with mutually prime lengths; behind each line a one-pole
// absorption (RT60 0.3 s at DC, 0.2 s at 8 kHz) and a Schroeder all-pass of
// 1.2 - 4.4 ms, whose delay counts towards the line's; then the Hadamard
// matrix. The lengths and the four sign vectors are the best of 5000 seeded
// draws by the largest autocorrelation of the tail and its highest line over
// the 1/3-octave mean (0.10 / 11.7 dB; decaying Gaussian noise: 0.05 / 9.3).
// Outputs a = sum c_a y, b = sum c_b y give the ears a + b', a - b' with b'
// high-passed at 600 Hz: about the coherence of a diffuse field at two ears.
//
// CPU per stereo sample: 9 SVF ticks (4 correction, 4 room inputs), 7
// one-poles, 24 reflection taps, and for the tail 20 all-passes, 16 one-poles
// and the matrix (64 additions). The chunks are at most 32 samples, so the
// feed-forward parts and the matrix run over contiguous memory.
#include "flub/dsp/StudioMonitors.h"

#include "flub/common/Math.h"

#include <algorithm>
#include <cmath>
#include <complex>
#include <cstring>

namespace flub
{
namespace
{
constexpr double kHeadRadius = 0.0875, kSpeedOfSound = 343.0; // the virtualiser's head
constexpr double kHeadW0 = kSpeedOfSound / kHeadRadius;
constexpr double kSpeakerDeg = 30.0;
constexpr float kFadeMs = 30.0f;
constexpr double kRoomSmoothMs = 50.0;
constexpr float kStateFloor = 1.0e-15f; // -300 dB: tails end in exact zeros, never in subnormals

// Centre correction (frequency, Q, dB), fitted to the target in the header.
struct Section { double hz, q, db; };
constexpr Section kShelf { 600.0, 0.51, -2.8 };
constexpr Section kBell { 1410.0, 1.44, 7.2 };
constexpr Section kBell2 { 2740.0, 0.92, -1.9 };
constexpr Section kBell3 { 5270.0, 3.9, 2.0 };
constexpr double kBellRoomDb = -3.0; // the main bell's change at Room 100 %

// Early reflections: delay after the direct sound of the left / right
// speaker (a room is not quite symmetric), direction for the left speaker
// (azimuth + = right; the right speaker mirrors it), level at Room 100 %.
struct Reflection { double msLeft, msRight, azimuth, elevation, db; };
constexpr std::array<Reflection, StudioMonitors::kReflections> kReflectionTable { {
    { 3.95, 4.21, -30.0, -55.0, -10.4 },   // desk / floor
    { 5.53, 5.21, -13.0, 0.0, -11.0 },     // front wall
    { 7.13, 7.49, -30.0, 58.0, -11.0 },    // ceiling
    { 8.71, 9.26, -73.0, 0.0, -12.4 },     // near side wall
    { 12.67, 11.83, 77.0, 0.0, -13.4 },    // far side wall
    { 14.31, 14.83, -168.0, 0.0, -14.9 },  // rear wall
} };
constexpr double kEarlyHighPassHz = 350.0, kEarlyLowPassHz = 5000.0;

// Tail.
constexpr double kRt60 = 0.30, kRt60High = 0.20, kRt60HighHz = 8000.0;
constexpr double kTailHighPassHz = 220.0, kTailLowPassHz = 4000.0, kTailSideHz = 600.0;
constexpr float kTailGain = 3.3f;
constexpr float kAllPassG = 0.5f;
constexpr std::array<double, 2> kDiffuserMs { 1.356, 2.350 };
constexpr double kDiffuserRight = 1.07; // the right channel's, so a centre does not double an echo
constexpr std::array<double, StudioMonitors::kLines> kLineMs { 14.777, 16.224, 17.520, 19.592, 20.243, 21.889, 24.733, 25.786,
                                                              28.969, 29.484, 32.369, 35.751, 37.746, 42.438, 44.880, 49.855 };
constexpr std::array<double, StudioMonitors::kLines> kLineAllPassMs { 3.895, 2.583, 1.317, 4.376, 1.385, 1.239, 3.224, 4.496,
                                                                     1.639, 1.708, 2.806, 1.851, 2.280, 3.517, 2.077, 2.504 };
using Signs = std::array<float, StudioMonitors::kLines>;
constexpr Signs kInLeft   { 1, 1, 1, 1, 1, 1, -1, -1, -1, -1, -1, 1, 1, -1, -1, 1 };
constexpr Signs kInRight  { 1, 1, -1, -1, -1, 1, 1, 1, -1, 1, -1, -1, 1, -1, -1, 1 };
constexpr Signs kOutMid   { 1, 1, -1, 1, -1, 1, 1, 1, -1, 1, 1, 1, 1, -1, -1, -1 };
constexpr Signs kOutSide  { 1, 1, -1, -1, 1, 1, 1, -1, -1, -1, 1, 1, -1, -1, 1, 1 };

/** K-weighted power through direct sound, reflections and tail at Room r, re
    the input: between pink noise (centred and hard-panned) and a music
    spectrum (pink, -3 dB per octave more above 1 kHz, 3/4 centred). The
    first factor, 0.1 dB at Room 0, sets the level between pink noise and
    the test programmes, which read louder the drier the room is. */
double powerAtRoom (double r) noexcept { return (1.0 + 0.0233 * (1.0 - r)) * (0.9268 - 0.0519 * r + 0.3054 * r * r); }
double makeupAtRoom (double r) noexcept { return std::sqrt (0.5 / powerAtRoom (r)); }
/** Band-pass share of the main bell at Room r (its pole pair stays put). */
double bellAtRoom (double r, double k) noexcept { return k * (std::pow (10.0, 0.05 * (kBell.db + kBellRoomDb * r)) - 1.0); }

double radians (double degrees) noexcept { return degrees * kPi / 180.0; }
/** Angle (degrees) between a direction and an ear's axis; ear 0 = left. */
double earAngle (double azimuth, double elevation, int ear) noexcept
{
    const double right = std::sin (radians (azimuth)) * std::cos (radians (elevation));
    return std::acos (std::clamp (ear == 0 ? -right : right, -1.0, 1.0)) * 180.0 / kPi;
}
double woodworthSeconds (double degrees) noexcept
{
    const double t = radians (degrees);
    return kHeadRadius / kSpeedOfSound * (t < 0.5 * kPi ? 1.0 - std::cos (t) : 1.0 + t - 0.5 * kPi);
}
double shadowAlpha (double degrees) noexcept { return 1.05 + 0.95 * std::cos (radians (degrees * 180.0 / 150.0)); }

bool isPrime (int n) noexcept
{
    if (n < 4)
        return n > 1;
    if (n % 2 == 0)
        return false;
    for (int i = 3; i * i <= n; i += 2)
        if (n % i == 0)
            return false;
    return true;
}
/** The first prime from ms upwards that is not among used[0 .. count). */
int primeDelay (double ms, double sampleRate, const int* used, int count) noexcept
{
    int n = std::max (2, static_cast<int> (std::lround (ms * 0.001 * sampleRate)));
    while (! isPrime (n) || std::find (used, used + count, n) != used + count)
        ++n;
    return n;
}

float flushed (float v) noexcept { return std::abs (v) < kStateFloor ? 0.0f : v; }
void flush (SvfState& s) noexcept
{
    s.ic1 = flushed (s.ic1);
    s.ic2 = flushed (s.ic2);
}
} // namespace

//==============================================================================
void StudioMonitors::Line::allocate (int maxDelay)
{
    size = (maxDelay + kTick + kTick - 1) / kTick * kTick;
    data.assign (static_cast<size_t> (size + kTick), 0.0f);
    pos = 0;
}

void StudioMonitors::Line::clear() noexcept
{
    std::fill (data.begin(), data.end(), 0.0f);
    pos = 0;
}

void StudioMonitors::Line::write (const float* x, int n) noexcept
{
    std::memcpy (data.data() + pos, x, sizeof (float) * static_cast<size_t> (n));
    if (pos < kTick)
        std::memcpy (data.data() + size + pos, x, sizeof (float) * static_cast<size_t> (n));
}

void StudioMonitors::AllPass::process (float* x, int n) noexcept
{
    const float* w = line.read (delay);
    float v[kTick];
    for (int i = 0; i < n; ++i)
    {
        const float in = flushed (x[i] + kAllPassG * w[i]);
        x[i] = w[i] - kAllPassG * in;
        v[i] = in;
    }
    line.write (v, n);
    line.advance (n);
}

void StudioMonitors::OnePole::design (double hz, double sampleRate) noexcept
{
    const double t = std::tan (kPi * SvfCoeffs::clampFrequency (hz, sampleRate) / sampleRate);
    g = static_cast<float> (t / (1.0 + t));
}

//==============================================================================
void StudioMonitors::prepare (const ProcessSpec& newSpec)
{
    spec = newSpec;
    if (! (spec.sampleRate > 0.0))
        spec.sampleRate = 48000.0;
    const double sr = spec.sampleRate;
    const auto samples = [sr] (double seconds) { return static_cast<int> (std::lround (seconds * sr)); };

    fadeStep = static_cast<float> (1.0 / std::max (1.0, static_cast<double> (kFadeMs) * 0.001 * sr));
    roomSmooth = static_cast<float> (std::exp (-static_cast<double> (kTick) / (kRoomSmoothMs * 0.001 * sr)));

    const auto correction = centreCorrection (params.room, sr); // the main bell's gain follows Room (bellRamp)
    eqShelf = correction[0];
    eqBell = correction[1];
    eqBell2 = correction[2];
    eqBell3 = correction[3];

    // The two speakers.
    const double nearDeg = 90.0 - kSpeakerDeg, farDeg = 90.0 + kSpeakerDeg;
    nearAlpha = static_cast<float> (shadowAlpha (nearDeg));
    farAlpha = static_cast<float> (shadowAlpha (farDeg));
    const double itd = (woodworthSeconds (farDeg) - woodworthSeconds (nearDeg)) * sr;
    farBase = std::max (0, static_cast<int> (std::floor (itd)) - 1); // 3rd-order Lagrange, d in [1, 2)
    const double d = itd - farBase, d1 = d - 1.0, d2 = d - 2.0, d3 = d - 3.0;
    farTaps = { static_cast<float> (-d1 * d2 * d3 / 6.0), static_cast<float> (d * d2 * d3 / 2.0),
                static_cast<float> (-d * d1 * d3 / 2.0), static_cast<float> (d * d1 * d2 / 6.0) };
    for (auto& l : directLine)
        l.allocate (farBase + 3);
    for (auto& s : shadow)
        s.design (2.0 * kHeadW0 / kTwoPi, sr);

    // Early reflections.
    earlyHighPass = SvfCoeffs::make (FilterType::HighPass, kEarlyHighPassHz, 0.70710678, 0.0, sr);
    int longest = 0;
    for (size_t speaker = 0; speaker < 2; ++speaker)
        for (size_t r = 0; r < kReflectionTable.size(); ++r)
        {
            const auto& t = kReflectionTable[r];
            const double azimuth = speaker == 0 ? t.azimuth : -t.azimuth;
            const std::array<double, 2> angle { earAngle (azimuth, t.elevation, 0), earAngle (azimuth, t.elevation, 1) };
            const double nearer = std::min (woodworthSeconds (angle[0]), woodworthSeconds (angle[1]));
            const double gain = std::pow (10.0, 0.05 * t.db);
            for (size_t ear = 0; ear < 2; ++ear)
            {
                const double alpha = shadowAlpha (angle[ear]);
                Tap& tap = taps[speaker][r][ear];
                tap.delay = samples (0.001 * (speaker == 0 ? t.msLeft : t.msRight) + woodworthSeconds (angle[ear]) - nearer);
                tap.direct = static_cast<float> (gain * alpha);
                tap.shadowed = static_cast<float> (gain * (1.0 - alpha));
                longest = std::max (longest, tap.delay);
            }
        }
    for (auto& l : earlyLine)
        l.allocate (longest);
    for (auto& i : earlyInput)
        i.lowPass.design (kEarlyLowPassHz, sr);

    // Tail.
    tailHighPass = SvfCoeffs::make (FilterType::HighPass, kTailHighPassHz, 0.70710678, 0.0, sr);
    for (auto& i : tailInput)
        i.lowPass.design (kTailLowPassHz, sr);
    tailSide.design (kTailSideHz, sr);
    maxChunk = kTick;
    std::array<int, 4> diffuserDelays {};
    for (size_t channel = 0; channel < 2; ++channel)
        for (size_t stage = 0; stage < 2; ++stage)
        {
            AllPass& a = diffuser[channel][stage];
            const auto index = static_cast<int> (channel * 2 + stage);
            a.delay = primeDelay (kDiffuserMs[stage] * (channel == 0 ? 1.0 : kDiffuserRight), sr, diffuserDelays.data(), index);
            diffuserDelays[static_cast<size_t> (index)] = a.delay;
            a.line.allocate (a.delay);
            maxChunk = std::min (maxChunk, a.delay);
        }
    std::array<int, kLines> allPassDelays {};
    for (size_t i = 0; i < static_cast<size_t> (kLines); ++i)
    {
        tailDelay[i] = primeDelay (kLineMs[i], sr, tailDelay.data(), static_cast<int> (i));
        allPassDelays[i] = primeDelay (kLineAllPassMs[i], sr, allPassDelays.data(), static_cast<int> (i));
        tailLine[i].allocate (tailDelay[i]);
        tailAllPass[i].delay = allPassDelays[i];
        tailAllPass[i].line.allocate (allPassDelays[i]);
        maxChunk = std::min ({ maxChunk, tailDelay[i], allPassDelays[i] });

        // One-pole absorption b / (1 - p z^-1): g0 at DC, gHigh at 8 kHz
        // (at a quarter of a low output rate), the loop's decay per pass.
        const double loop = static_cast<double> (tailDelay[i] + allPassDelays[i]) / sr;
        const double g0 = std::pow (10.0, -3.0 * loop / kRt60), gHigh = std::pow (10.0, -3.0 * loop / kRt60High);
        const double ratio = (gHigh * gHigh) / (g0 * g0);
        const double b = (1.0 - ratio * std::cos (kTwoPi * std::min (kRt60HighHz, 0.25 * sr) / sr)) / (1.0 - ratio);
        const double p = b - std::sqrt (b * b - 1.0);
        absorbPole[i] = static_cast<float> (p);
        absorbGain[i] = static_cast<float> (g0 * (1.0 - p));
    }

    prepared = true;
    clean = false;
    reset();
}

void StudioMonitors::reset() noexcept FLUB_NONBLOCKING
{
    clearState();
    fade = params.on ? 1.0f : 0.0f; // the current settings with no glide
    setRoom (params.room);
}

void StudioMonitors::clearState() noexcept
{
    tickPos = 0;
    if (clean)
        return;
    eqShelfState.reset();
    eqBellState.reset();
    eqBell2State.reset();
    eqBell3State.reset();
    for (auto& s : shadow)
        s.state = 0.0f;
    for (size_t c = 0; c < 2; ++c)
    {
        directLine[c].clear();
        earlyLine[c].clear();
        for (auto* in : { &earlyInput[c], &tailInput[c] })
        {
            in->highPass.reset();
            in->lowPass.state = 0.0f;
        }
        for (auto& a : diffuser[c])
            a.line.clear();
    }
    for (size_t i = 0; i < static_cast<size_t> (kLines); ++i)
    {
        tailLine[i].clear();
        tailAllPass[i].line.clear();
        absorbState[i] = 0.0f;
    }
    tailSide.state = 0.0f;
    clean = true;
}

void StudioMonitors::setRoom (float r) noexcept
{
    room = r;
    makeup = static_cast<float> (makeupAtRoom (static_cast<double> (r)));
    bell = static_cast<float> (bellAtRoom (static_cast<double> (r), eqBell.k));
    roomRamp = { room, 0.0f };
    makeupRamp = { makeup, 0.0f };
    bellRamp = { bell, 0.0f };
}

void StudioMonitors::setParams (const StudioMonitorsParams& p) noexcept FLUB_NONBLOCKING
{
    params.on = p.on;
    if (! std::isnan (p.room))
        params.room = std::clamp (p.room, 0.0f, 1.0f);
}

void StudioMonitors::startTick() noexcept
{
    if (room == params.room)
    {
        roomRamp = { room, 0.0f };
        makeupRamp = { makeup, 0.0f };
        bellRamp = { bell, 0.0f };
        return;
    }
    const float r0 = room, m0 = makeup, b0 = bell;
    const float next = params.room + roomSmooth * (room - params.room);
    setRoom (std::abs (next - params.room) < 1.0e-4f ? params.room : next);
    constexpr float k = 1.0f / static_cast<float> (kTick);
    roomRamp = { r0, (room - r0) * k };
    makeupRamp = { m0, (makeup - m0) * k };
    bellRamp = { b0, (bell - b0) * k };
}

void StudioMonitors::endTick() noexcept
{
    // State hygiene in stream time, so the output does not depend on the
    // host's block size (the lines are flushed as they are written).
    for (auto* s : { &eqShelfState, &eqBellState, &eqBell2State, &eqBell3State, &earlyInput[0].highPass, &earlyInput[1].highPass,
                     &tailInput[0].highPass, &tailInput[1].highPass })
        flush (*s);
    for (auto* s : { &shadow[0], &shadow[1], &earlyInput[0].lowPass, &earlyInput[1].lowPass, &tailInput[0].lowPass, &tailInput[1].lowPass, &tailSide })
        s->state = flushed (s->state);
    for (auto& s : absorbState)
        s = flushed (s);
}

//==============================================================================
void StudioMonitors::process (const AudioBlock& block) noexcept FLUB_NONBLOCKING
{
    if (! prepared || block.numChannels != 2 || ! isRunning())
        return;

    if (fade <= 0.0f) // switched on from idle: a clean room, no Room glide
    {
        clearState();
        setRoom (params.room);
    }
    clean = false;

    float* left = block.channel (0);
    float* right = block.channel (1);
    int done = 0;
    while (done < block.numSamples)
    {
        if (tickPos == 0)
            startTick();
        const int n = std::min ({ block.numSamples - done, kTick - tickPos, maxChunk });
        float* l = left + done;
        float* r = right + done;
        done += n;

        // The gain of the module's own fade. It also scales what enters the
        // room, so the start (a programme cut in mid-note) is not reverberated.
        float gain[kTick];
        const bool fading = ! params.on || fade < 1.0f;
        for (int i = 0; i < n; ++i)
        {
            if (fading)
                fade = params.on ? std::min (1.0f, fade + fadeStep) : std::max (0.0f, fade - fadeStep);
            gain[i] = fade * fade * (3.0f - 2.0f * fade);
        }

        float wetL[kTick], wetR[kTick];
        render (l, r, gain, wetL, wetR, n);

        float sum = 0.0f;
        for (int i = 0; i < n; ++i)
            sum += std::abs (wetL[i]) + std::abs (wetR[i]);
        if (! std::isfinite (sum))
        {
            // A non-finite sample (normally caught by the chain's protection)
            // must not stay in the lines: this chunk passes dry.
            clean = false;
            clearState();
            clean = false;
            continue;
        }

        if (! fading)
        {
            std::memcpy (l, wetL, sizeof (float) * static_cast<size_t> (n));
            std::memcpy (r, wetR, sizeof (float) * static_cast<size_t> (n));
        }
        else
        {
            for (int i = 0; i < n; ++i)
            {
                l[i] = (1.0f - gain[i]) * l[i] + gain[i] * wetL[i]; // exact at both ends
                r[i] = (1.0f - gain[i]) * r[i] + gain[i] * wetR[i];
            }
            if (! isRunning())
                return; // faded out: the rest of the block is the input
        }

        tickPos += n;
        if (tickPos == kTick)
        {
            endTick();
            tickPos = 0;
        }
    }
}

void StudioMonitors::render (const float* inL, const float* inR, const float* roomIn, float* outL, float* outR, int n) noexcept
{
    // Centre correction.
    float x[2][kTick];
    for (int i = 0; i < n; ++i)
    {
        float m = 0.5f * (inL[i] + inR[i]);
        const float s = 0.5f * (inL[i] - inR[i]);
        m = svfTick (eqShelf, eqShelfState, m);
        float band = 0.0f, low = 0.0f;
        svfTickRaw (eqBell, eqBellState, m, band, low);
        m += bellRamp.at (tickPos + i) * band;
        m = svfTick (eqBell2, eqBell2State, m);
        m = svfTick (eqBell3, eqBell3State, m);
        x[0][i] = m + s;
        x[1][i] = m - s;
    }

    // Room input: reflections and tail.
    float early[2][kTick], tail[2][kTick];
    for (size_t c = 0; c < 2; ++c)
    {
        directLine[c].write (x[c], n);
        for (int i = 0; i < n; ++i)
        {
            const float in = roomIn[i] * x[c][i];
            early[c][i] = earlyInput[c].lowPass.lowPass (svfTick (earlyHighPass, earlyInput[c].highPass, in));
            tail[c][i] = tailInput[c].lowPass.lowPass (svfTick (tailHighPass, tailInput[c].highPass, in));
        }
        for (int i = 0; i < n; ++i)
            early[c][i] = flushed (early[c][i]);
        earlyLine[c].write (early[c], n);
    }

    // Every path into an ear: ahead of and into its head-shadow low-pass.
    float full[2][kTick], dark[2][kTick];
    float roomGain[kTick];
    for (int i = 0; i < n; ++i)
        roomGain[i] = roomRamp.at (tickPos + i);
    for (size_t ear = 0; ear < 2; ++ear)
    {
        float reflected[kTick] {}, reflectedDark[kTick] {};
        for (size_t speaker = 0; speaker < 2; ++speaker)
            for (const auto& reflection : taps[speaker])
            {
                const Tap& t = reflection[ear];
                const float* p = earlyLine[speaker].read (t.delay);
                for (int i = 0; i < n; ++i)
                {
                    reflected[i] += t.direct * p[i];
                    reflectedDark[i] += t.shadowed * p[i];
                }
            }

        const float* own = x[ear];
        const Line& other = directLine[1 - ear];
        const float* p0 = other.read (farBase);
        const float* p1 = other.read (farBase + 1);
        const float* p2 = other.read (farBase + 2);
        const float* p3 = other.read (farBase + 3);
        const float na = nearAlpha, fa = farAlpha, nd = 1.0f - nearAlpha, fd = 1.0f - farAlpha;
        for (int i = 0; i < n; ++i)
        {
            const float far = farTaps[0] * p0[i] + farTaps[1] * p1[i] + farTaps[2] * p2[i] + farTaps[3] * p3[i];
            full[ear][i] = na * own[i] + fa * far + roomGain[i] * reflected[i];
            dark[ear][i] = nd * own[i] + fd * far + roomGain[i] * reflectedDark[i];
        }
    }
    for (size_t c = 0; c < 2; ++c)
    {
        directLine[c].advance (n);
        earlyLine[c].advance (n);
    }

    renderTail (tail[0], tail[1], n);

    float* out[2] = { outL, outR };
    for (size_t ear = 0; ear < 2; ++ear)
        for (int i = 0; i < n; ++i)
            out[ear][i] = makeupRamp.at (tickPos + i) * (full[ear][i] + shadow[ear].lowPass (dark[ear][i]) + roomGain[i] * tail[ear][i]);
}

void StudioMonitors::renderTail (float* left, float* right, int n) noexcept
{
    for (auto& a : diffuser[0])
        a.process (left, n);
    for (auto& a : diffuser[1])
        a.process (right, n);

    // The lines, each through its absorption (four side by side: the
    // recursion is per line, so the four run in parallel).
    float y[kLines][kTick];
    for (size_t g = 0; g < static_cast<size_t> (kLines); g += 4)
    {
        const float* x0 = tailLine[g].read (tailDelay[g]);
        const float* x1 = tailLine[g + 1].read (tailDelay[g + 1]);
        const float* x2 = tailLine[g + 2].read (tailDelay[g + 2]);
        const float* x3 = tailLine[g + 3].read (tailDelay[g + 3]);
        const float b0 = absorbGain[g], b1 = absorbGain[g + 1], b2 = absorbGain[g + 2], b3 = absorbGain[g + 3];
        const float a0 = absorbPole[g], a1 = absorbPole[g + 1], a2 = absorbPole[g + 2], a3 = absorbPole[g + 3];
        float s0 = absorbState[g], s1 = absorbState[g + 1], s2 = absorbState[g + 2], s3 = absorbState[g + 3];
        for (int i = 0; i < n; ++i)
        {
            y[g][i] = s0 = b0 * x0[i] + a0 * s0;
            y[g + 1][i] = s1 = b1 * x1[i] + a1 * s1;
            y[g + 2][i] = s2 = b2 * x2[i] + a2 * s2;
            y[g + 3][i] = s3 = b3 * x3[i] + a3 * s3;
        }
        absorbState[g] = s0;
        absorbState[g + 1] = s1;
        absorbState[g + 2] = s2;
        absorbState[g + 3] = s3;
    }
    for (size_t l = 0; l < static_cast<size_t> (kLines); ++l)
        tailAllPass[l].process (y[l], n);

    // Outputs.
    float mid[kTick] {}, side[kTick] {};
    for (size_t l = 0; l < static_cast<size_t> (kLines); ++l)
    {
        const float m = kOutMid[l], s = kOutSide[l];
        for (int i = 0; i < n; ++i)
        {
            mid[i] += m * y[l][i];
            side[i] += s * y[l][i];
        }
    }

    // Hadamard matrix (/ 4) and the new input into the lines.
    for (size_t half = 1; half < static_cast<size_t> (kLines); half *= 2)
        for (size_t base = 0; base < static_cast<size_t> (kLines); base += 2 * half)
            for (size_t l = base; l < base + half; ++l)
            {
                float* a = y[l];
                float* b = y[l + half];
                for (int i = 0; i < n; ++i)
                {
                    const float u = a[i], v = b[i];
                    a[i] = u + v;
                    b[i] = u - v;
                }
            }
    for (size_t l = 0; l < static_cast<size_t> (kLines); ++l)
    {
        const float gl = kInLeft[l], gr = kInRight[l];
        for (int i = 0; i < n; ++i)
            y[l][i] = flushed (0.25f * (y[l][i] + gl * left[i] + gr * right[i]));
        tailLine[l].write (y[l], n);
        tailLine[l].advance (n);
    }

    for (int i = 0; i < n; ++i)
    {
        const float m = 0.25f * kTailGain * mid[i], s = 0.25f * kTailGain * side[i];
        const float high = s - tailSide.lowPass (s);
        left[i] = m + high;
        right[i] = m - high;
    }
}

//==============================================================================
std::array<SvfCoeffs, 4> StudioMonitors::centreCorrection (float roomAmount, double sampleRate) noexcept
{
    std::array<SvfCoeffs, 4> c { SvfCoeffs::make (FilterType::LowShelf, kShelf.hz, kShelf.q, kShelf.db, sampleRate),
                                 SvfCoeffs::make (FilterType::Bell, kBell.hz, kBell.q, kBell.db, sampleRate),
                                 SvfCoeffs::make (FilterType::Bell, kBell2.hz, kBell2.q, kBell2.db, sampleRate),
                                 SvfCoeffs::make (FilterType::Bell, kBell3.hz, kBell3.q, kBell3.db, sampleRate) };
    c[1].m1 = static_cast<float> (bellAtRoom (std::clamp (static_cast<double> (roomAmount), 0.0, 1.0), c[1].k));
    return c;
}

double StudioMonitors::speakerPairPower (double freqHz) noexcept
{
    const double w = kTwoPi * freqHz;
    const auto path = [w] (double degrees) {
        const std::complex<double> s (0.0, 0.5 * w / kHeadW0);
        return (1.0 + shadowAlpha (degrees) * s) / (1.0 + s) * std::polar (1.0, -w * woodworthSeconds (degrees));
    };
    return std::norm (path (90.0 - kSpeakerDeg) + path (90.0 + kSpeakerDeg));
}

double StudioMonitors::makeupDb (float roomAmount) noexcept
{
    return 20.0 * std::log10 (makeupAtRoom (std::clamp (static_cast<double> (roomAmount), 0.0, 1.0)));
}

double StudioMonitors::centreGainDb (double freqHz, float roomAmount, double sampleRate) noexcept
{
    double db = makeupDb (roomAmount) + 10.0 * std::log10 (std::max (1.0e-20, speakerPairPower (freqHz)));
    for (const SvfCoeffs& c : centreCorrection (roomAmount, sampleRate))
        db += c.magnitudeDb (freqHz, sampleRate);
    return db;
}
} // namespace flub
