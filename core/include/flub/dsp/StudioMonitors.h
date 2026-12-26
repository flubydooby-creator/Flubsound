// Flubsound Pro - "Studio Monitors" for headphones (docs/13 S13, docs/03 §7.10).
//
// Plays a stereo mix as two loudspeakers at +-30 degrees in a treated
// control room, for headphones only. Three parts, no measured data:
//
//   1. Centre correction (on M = (L + R) / 2 only). A pair of speakers combs
//      a centred source at each ear: the far speaker arrives 0.26 ms late, so
//      the sum of the two paths is hollow around 1.3 - 1.6 kHz (7.3 dB down
//      in the deepest 1/3 octave, make-up included) and full in the bass.
//      The correction is a compromise, not an inverse: its target is the
//      power mean of what the pair does to a centre and what a single real
//      speaker in the middle would do (nothing), with the bass brought back
//      to about the input's. Four minimum-phase sections: low shelf 600 Hz,
//      bells 1.41 / 2.74 / 5.27 kHz. The deepest 1/3 octave is then 2.1 dB
//      down. The room fills part of the hollow too, so the 1.41 kHz bell
//      gives back 3 dB of its 7.2 as Room goes to 100 %.
//   2. The two speakers: the virtualiser's spherical head (Woodworth delay,
//      Brown-Duda shadow, a = 8.75 cm), delays referenced to the nearer ear
//      as in its Enhanced renderer: the near ear at 0, the far ear 0.26 ms
//      later. No pinna colour: both speakers sit at the same angle, so it
//      would only be a tone control, and a headphone correction already
//      holds the ear's own gain.
//   3. The room (scaled by Room, 0 = dry speakers): six early reflections per
//      speaker between 4 and 15 ms, each from its own direction through the
//      same head and each at least 10 dB under the direct sound (1 - 8 kHz),
//      then a diffuse tail: two all-pass diffusers and a 16-line feedback
//      delay network (Hadamard matrix, an all-pass inside every line) with
//      RT60 0.3 s (0.2 s at 8 kHz), the two ears decorrelated above 600 Hz
//      as in a diffuse field and coherent below. The room's input is
//      high-passed (tail 220 Hz, reflections 350 Hz), so it adds nothing to
//      the bass.
//
// Level: a make-up gain, a fixed function of Room, keeps the K-weighted level
// at the input's: a fit between pink noise and a music spectrum, within
// 0.3 LU on both at every Room. Mono sum: the sum of the ears has the
// centre's tone; nothing cancels (the tail's side part is the only thing a
// mono sum loses).
//
// Zero latency: the near ear's direct sound is not delayed.
// Off (and faded out) it costs nothing and the block is not touched.
// Real-time safe: all memory is taken in prepare(). The output does not
// depend on the host's block size.
#pragma once

#include "Processor.h"
#include "Svf.h"

#include <array>
#include <cstddef>
#include <vector>

namespace flub
{
struct StudioMonitorsParams
{
    bool on = false;
    float room = 0.5f; // 0 (dry speakers) .. 1

    bool operator== (const StudioMonitorsParams&) const = default;
};

class StudioMonitors final : public Processor
{
public:
    void prepare (const ProcessSpec& spec) override;
    void reset() noexcept FLUB_NONBLOCKING override;
    /** Stereo only: other channel counts pass through. */
    void process (const AudioBlock& block) noexcept FLUB_NONBLOCKING override;
    const char* name() const noexcept override { return "Studio Monitors"; }

    void setParams (const StudioMonitorsParams& p) noexcept FLUB_NONBLOCKING;
    const StudioMonitorsParams& getParams() const noexcept { return params; }
    /** On, or still fading out. */
    bool isRunning() const noexcept { return params.on || fade > 0.0f; }

    /** What a centred source gets from the correction, the direct sound of
        the two speakers and the make-up, in dB re the module off (the
        automatic preamp's model). */
    static double centreGainDb (double freqHz, float room, double sampleRate) noexcept;
    /** Its factors: the centre correction, the pair's |near + far|^2 (each
        ear hears both speakers), the make-up (which holds the pair's -3 dB). */
    static std::array<SvfCoeffs, 4> centreCorrection (float room, double sampleRate) noexcept;
    static double speakerPairPower (double freqHz) noexcept;
    static double makeupDb (float room) noexcept;

    static constexpr int kReflections = 6;
    static constexpr int kLines = 16;
    static constexpr int kTick = 32; // control and state-hygiene interval, stream time

private:
    /** Circular buffer whose first kTick samples are repeated at its end, so
        a chunk of up to kTick samples is always contiguous. */
    struct Line
    {
        void allocate (int maxDelay);
        void clear() noexcept;
        const float* read (int delay) const noexcept { return data.data() + (pos >= delay ? pos - delay : pos - delay + size); }
        void write (const float* x, int n) noexcept;
        void advance (int n) noexcept { pos = pos + n >= size ? pos + n - size : pos + n; }

        std::vector<float> data;
        int size = kTick, pos = 0;
    };

    struct AllPass
    {
        Line line;
        int delay = 1;
        /** Schroeder section in place, v = x + g w, y = w - g v (n <= delay). */
        void process (float* x, int n) noexcept;
    };

    struct OnePole // bilinear first-order low-pass
    {
        float g = 0.0f, state = 0.0f;
        void design (double hz, double sampleRate) noexcept;
        float lowPass (float x) noexcept
        {
            const float v = (x - state) * g;
            const float y = v + state;
            state = y + v;
            return y;
        }
    };

    struct Tap // one reflection at one ear
    {
        int delay = 0;
        float direct = 0.0f, shadowed = 0.0f; // gain ahead of / into the ear's head-shadow low-pass
    };

    struct Ramp // linear over one tick
    {
        float value = 0.0f, step = 0.0f;
        float at (int i) const noexcept { return value + step * static_cast<float> (i); }
    };

    void clearState() noexcept;
    void setRoom (float r) noexcept;
    void startTick() noexcept;
    void endTick() noexcept;
    void render (const float* inL, const float* inR, const float* roomIn, float* outL, float* outR, int n) noexcept;
    void renderTail (float* left, float* right, int n) noexcept;

    StudioMonitorsParams params;
    ProcessSpec spec;
    bool prepared = false, clean = true;
    int maxChunk = kTick;
    int tickPos = 0;
    float fade = 0.0f, fadeStep = 1.0f; // 0 = off, 1 = on
    float room = 0.5f, roomSmooth = 0.0f; // the Room in use, one-pole towards params.room per tick
    float makeup = 0.0f, bell = 0.0f;     // for the Room in use
    Ramp roomRamp, makeupRamp, bellRamp;

    // Centre correction.
    SvfCoeffs eqShelf, eqBell, eqBell2, eqBell3;
    SvfState eqShelfState, eqBellState, eqBell2State, eqBell3State;
    // Direct sound: far-ear delay (3rd-order Lagrange), near / far shadow.
    std::array<Line, 2> directLine;
    int farBase = 0;
    std::array<float, 4> farTaps {};
    float nearAlpha = 1.0f, farAlpha = 1.0f;
    std::array<OnePole, 2> shadow; // per ear, shared by every path into it
    // Early reflections.
    struct Input
    {
        SvfState highPass;
        OnePole lowPass;
    };
    SvfCoeffs earlyHighPass, tailHighPass;
    std::array<Input, 2> earlyInput, tailInput;
    std::array<Line, 2> earlyLine;
    std::array<std::array<std::array<Tap, 2>, kReflections>, 2> taps; // [speaker][reflection][ear]
    // Tail.
    std::array<std::array<AllPass, 2>, 2> diffuser; // [channel][stage]
    std::array<Line, kLines> tailLine;
    std::array<int, kLines> tailDelay {};
    std::array<AllPass, kLines> tailAllPass;
    std::array<float, kLines> absorbGain {}, absorbPole {}, absorbState {};
    OnePole tailSide; // the difference of the ears is high-passed with it
};
} // namespace flub
