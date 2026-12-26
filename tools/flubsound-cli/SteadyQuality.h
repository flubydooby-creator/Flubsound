// Flubsound Pro CLI - the settled ("studio") rows of `flubsound-cli quality`
// (docs/13 S10), measured the way a studio measures a converter or a
// processor: after every stage has settled, AES17-style, on left, right and
// side separately, with each stage's own reading on request.
//
// The E59 families of measureQuality (Commands.h) take their readings 1 s
// after a cold start (the 1..2 s window of a 2 s render) and on the mid
// only: they see a stage that is still settling (Signature's Tighten after a
// note starts: -54 dB at 1 kHz, -107 dB settled) and nothing that lives in
// the side (the width stage). These rows complement them; the E59 rows are
// unchanged and stay the "settling" view.
//
// Rendering: every stimulus is generated here (48 kHz, stereo, one period
// tiled, from a sine table of 2 fs entries, so it is identical on every
// compiler up to the table's float rounding) and rendered through the chain
// exactly as `process` renders a file (renderPass). A row's reading is taken
// over the last kMeasureSeconds of a kSettleSeconds + kMeasureSeconds render.
//
// Analysis: an exact rectangular-window DFT of the measurement window (any
// length: a double-precision mixed-radix Stockham FFT when the length has no
// prime factor above 5, as every window here, else Bluestein's algorithm over
// a radix-2 FFT). Every tone sits on
// a bin of the window (all stimuli are periodic in it), so a linear
// time-invariant chain leaves all its output in the tones' bins and the rest
// is the residual - harmonics, intermodulation, noise and gain modulation -
// with no window leakage (the measurement floor is the float rounding of
// the render, below -150 dB). Band: 20 Hz .. 20 kHz (AES17's band limit;
// DC and the 20 - 24 kHz band are not counted). Per channel c (L, R and,
// for a stereo stimulus, M = (L + R) / 2 and S = (L - R) / 2), dB re that
// channel's in-band power:
//   residualDb  everything but the stimulus' tones
//   nearDb      the part within 2 Hz of a tone (a slow gain ride: wobble)
//   farDb       the part more than 10 Hz from every tone (IMD, harmonics, noise)
//   thdDb       the 997 Hz sine only: harmonics 2..10 (to 20 kHz)
//   noiseDb     the 997 Hz sine only: residual less THD (AES17's N)
// worstDb is the worse of L and R; sideDb (mono stimuli) the side's power re
// the mid's (a mono source must stay mono: -inf on the plain path).
//
// Settling: the worse of the left and right residuals (so a stage that works
// on the side shows) in windows of one stimulus period (1 s; the pad's 2 s)
// every 0.5 s from the onset (curveDb). settleSeconds is the start
// of the first window from which every reading stays within kSettleToleranceDb
// of the last one (or both under kSettleFloorDb); a row whose settleSeconds is
// past kSettleSeconds was still moving when it was measured (`settled` false).
// onsetDb (997 Hz) is the worst THD+N of the windows that start 1..2 s after
// the note's onset (1-2, 1.5-2.5, 2-3 s): a stage still riding its gain just
// after a note starts.
//
// Rows (stimulus, peak or RMS level):
//   sine997      997 Hz, -6 dBFS peak, both channels (AES17's test frequency)
//   twoTones     300 Hz left and 470 Hz right, -6 dBFS peak each, each 20 dB
//                lower in the other channel (a partially hard-panned pair:
//                the width polarity guard works on it)
//   pad          a sustained wide pad: saws at 220 / 262 / 330 Hz (partials
//                to 15 kHz, 1/k, seeded phases) in the left channel, the same
//                0.5 Hz higher in the right (a chorus-wide chord), -18 dBFS
//                RMS, over a centred 55 Hz sine at -18 dBFS peak
//   bassInterval 50 + 63 Hz (a bass third), both channels, at -12 and -6 dBFS
//                peak (each tone 6 dB under); imdDb: the products m 50 +- k 63
//                (m, k >= 1, m + k <= 5) in band that are no tone's harmonic,
//                dB re the two tones
//   chords       dense chords: the E59 31-tone pink multitone (40 Hz .. 16 kHz,
//                integer Hz, seeded phases) at -24 / -18 / -12 dBFS RMS, both
//                channels; residualDb re the channel's power (MTND settled)
//
// Per-stage readings (measureStages(), `quality --stages`): each module of the
// chain that is on (gate, EQ, dynamic EQ, bass, Clarity, saturator,
// Smoothness, spatial, compressor, maximizer; the virtualiser renders only
// 5.1 / 7.1 input) on its own - every other module held off by the chain's
// audition bypass (the app's module ear, ProcessingChain::setAuditionBypass;
// latency and macros as in the full chain; Smoothness by its amount) - and
// the whole chain without it, on the same rows, plus the audible residual
// the protection loop measures (WeightedResidual, docs/11 E06 Phase 3) on
// pink noise at -18 dBFS RMS (steadyPink(): its 0.3 s readings power-
// averaged every 10 ms over 2..6 s of a 6 s render, input against the
// output's mid): the stage alone, the chain without it, every stage held
// off and the whole chain. The loop itself measures two spans (the bass
// engine; saturator .. maximizer) and turns every governed control down
// together; these readings say which stage its figure comes from.
#pragma once

#include "flub/engine/Protection.h"
#include "flub/io/Json.h"

#include <complex>
#include <cstdint>
#include <functional>
#include <string>
#include <vector>

namespace flub::cli
{
/** The one-sided power spectrum of x[0, n) over exactly n samples (any n >= 2):
    p[k] for k = 0 .. n / 2 is the mean square of the component at k fs / n
    (A^2 / 2 for a sine on bin k; DC: its square). A mixed-radix FFT when n
    has no prime factor above 5, else Bluestein's algorithm. Non-RT, allocates. */
class ExactSpectrum
{
public:
    explicit ExactSpectrum (int n);
    int size() const noexcept { return n; }
    /** The spectra of two signals at once (b may be nullptr). */
    void power (const float* a, const float* b, std::vector<double>& pa, std::vector<double>& pb);

private:
    int n = 0, m = 0;
    std::vector<int> radices; // the mixed-radix path's factors (empty: Bluestein)
    std::vector<std::complex<double>> chirp, kernel, table, twiddles, work, scratch;
    void fft (std::vector<std::complex<double>>& a, bool inverse) const;
    void stockham();
};

struct SteadyChannel
{
    double residualDb = -300.0, nearDb = -300.0, farDb = -300.0;
    double thdDb = -300.0, noiseDb = -300.0; // the 997 Hz row only
    double powerDbfs = -300.0;               // in-band power of the channel, dB re a full-scale sine (AES17's 0 dBFS)
};

struct SteadyRow
{
    std::string id;           // sine997, twoTones, pad, bassInterval, chords
    double levelDbfs = 0.0;   // the stimulus level (peak; chords and pad: RMS)
    bool stereo = false;      // M and S measured (stereo stimuli)
    SteadyChannel left, right, mid, side;
    double worstDb = -300.0;  // max (left, right) residualDb
    double sideDb = -300.0;   // mono stimuli: side power re mid power
    double imdDb = -300.0;    // bassInterval only
    double onsetDb = -300.0;  // sine997 only
    double windowSeconds = 1.0;
    std::vector<double> curveDb; // the worse of L and R's residual per window, every 0.5 s from the onset
    double settleSeconds = 0.0;
    bool settled = true;
};

enum SteadyFamily : unsigned
{
    kSteadySine = 1u,
    kSteadyTwoTones = 2u,
    kSteadyPad = 4u,
    kSteadyBass = 8u,
    kSteadyChords = 16u,
    kSteadyAll = 31u
};

struct SteadyOptions
{
    unsigned families = kSteadyAll;
    std::vector<double> levels; // only these stimulus levels (dBFS) of the bass and chord rows (empty: all)
    std::uint32_t phaseSeed = 0; // the pad's and the chords' tone phases (0: the rows' own, 5205 and 20590)
    int blockSize = 512;
    ProtectionStrength protection = ProtectionStrength::Off;
    bool smartMacros = false;
    std::vector<int> heldOff; // enable parameter ids the audition bypass holds off
    bool curves = true;       // the settling curves (and settleSeconds, onsetDb)
    bool stagePink = true;    // measureStages: the pink readings (two 6 s renders per stage)
    /** Called on every render (2 planar channels) before it is measured:
        tests inject known artefacts into a pass-through render to check
        that each reading reads them (meta-validation), as measureQuality's
        QualityInjector. */
    std::function<void (std::vector<std::vector<float>>&)> inject;
};

struct SteadyReport
{
    static constexpr double kSettleSeconds = 8.0, kMeasureSeconds = 4.0;
    static constexpr double kSettleToleranceDb = 1.0, kSettleFloorDb = -120.0;
    std::vector<SteadyRow> rows;
    /** The row with this id (and level, for the families with several), or nullptr. */
    const SteadyRow* find (const std::string& id, double levelDbfs = 0.0) const noexcept;
    /** The largest settleSeconds over the rows (the chain's settling time on these stimuli). */
    double settleSeconds() const noexcept;
};

/** Renders and measures the selected families with `values` (param::kNumParams
    base values). Non-RT, allocates; 12 s of audio per row. */
bool measureSteady (const std::vector<float>& values, const SteadyOptions& options, SteadyReport& report, std::string& error);

/** The pink noise of the per-stage readings and of measureQuality's loudness
    family: Kellet's filter on FastRandom (seed 5959), 6 s (or `seconds`) at
    48 kHz, -18 dBFS RMS. */
std::vector<float> steadyPink (double seconds = 6.0);

/** One stage of the chain for the per-stage readings. */
struct StageReading
{
    std::string name;  // gate, eq, dynamic-eq, bass, clarity, saturator, smoothness, spatial, compressor, maximizer
    bool active = false; // on in the effective values (after the macros)
    SteadyReport solo, without;
    double pinkAudibleDb = -300.0;        // the stage alone: WeightedResidual::getWeightedDb on pink, -18 dBFS RMS
    double pinkResidualDb = -300.0;       // ... getResidualDb (K-weighted, before masking)
    double pinkWithoutAudibleDb = -300.0; // the chain without the stage: getWeightedDb
};

struct StageReport
{
    SteadyReport none;               // every stage held off (the plain path with the macros' non-module stages)
    std::vector<StageReading> stages; // in chain order; inactive stages are listed but not measured
    double pinkAudibleNoneDb = -300.0; // every stage held off, on the same pink
    double pinkAudibleAllDb = -300.0;  // the whole chain on the same pink
};

/** The per-stage readings (see the header comment): families as in options. */
bool measureStages (const std::vector<float>& values, const SteadyOptions& options, StageReport& report, std::string& error);

/** The `quality.steady` object of `quality --json` (dB rounded to 0.01, null under -299 dB). */
json::Value steadyToJson (const SteadyReport& report);
/** The `quality.stages` object of `quality --stages --json`. */
json::Value stagesToJson (const StageReport& report);
/** "Settled : ..." lines. */
std::string formatSteady (const SteadyReport& report);
/** "Stages  : ..." lines. */
std::string formatStages (const StageReport& report);
} // namespace flub::cli
