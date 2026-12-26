// The settled ("studio") rows of `flubsound-cli quality` (docs/13 S10;
// tools/flubsound-cli/SteadyQuality.h): the exact DFT against a direct one,
// every reading against artefacts injected into a pass-through render at
// known levels (meta-validation, as test_known_gaps.cpp does for the E59
// families), the per-stage readings' attribution, and the S10 targets
// "the plain path at -125 dB or lower and Signature at -107 dB in the new
// steady rows" against the E59 cold-start reading of the same setting.
#include "TestFramework.h"

#include "CliOptions.h"
#include "Commands.h"
#include "OfflineRenderer.h"
#include "SteadyQuality.h"

#include "flub/common/Math.h"
#include "flub/engine/Parameters.h"
#include "flub/io/WavFile.h"

#include <algorithm>
#include <cmath>
#include <complex>
#include <cstdio>
#include <iostream>
#include <string>
#include <vector>

using namespace flub;
using namespace flub::cli;

namespace
{
constexpr double kFs = 48000.0;

void measured (const std::string& name, double value, const char* unit = "dB")
{
    char buf[64];
    std::snprintf (buf, sizeof (buf), "%.2f", value);
    std::cout << "    measured " << name << " = " << buf << " " << unit << "\n";
}

std::vector<float> valuesFor (const std::vector<std::string>& args)
{
    std::vector<std::string> all { "quality" };
    all.insert (all.end(), args.begin(), args.end());
    CliOptions o;
    std::string error;
    const bool parsed = parseCommandLine (all, o, error);
    if (! parsed)
        std::cerr << "    " << error << "\n";
    REQUIRE (parsed);
    ResolvedParameters p;
    REQUIRE (buildParameters (o.render, p, error));
    return p.values;
}

/** Every module off: the plain path (bit-exact, docs/13 "Clean plumbing"). */
std::vector<float> passThrough()
{
    return valuesFor ({ "--set", "gate.on=off", "eq.on=off", "dyneq.on=off", "bass.on=off", "clarity.on=off", "sat.on=off", "spatial.on=off",
                        "virt.on=off", "comp.on=off", "max.on=off" });
}

SteadyReport steadyOf (const std::vector<float>& values, unsigned families,
                       std::function<void (std::vector<std::vector<float>>&)> inject = {})
{
    SteadyOptions o;
    o.families = families;
    o.inject = std::move (inject);
    SteadyReport r;
    std::string error;
    const bool ok = measureSteady (values, o, r, error);
    if (! ok)
        std::cerr << "    " << error << "\n";
    REQUIRE (ok);
    return r;
}

/** Adds a * sin (2 pi f t) to channel c (both for c < 0, the side for c == 2: +L, -R). */
void addTone (std::vector<std::vector<float>>& out, double hz, double amplitude, int c)
{
    for (size_t i = 0; i < out[0].size(); ++i)
    {
        const auto v = static_cast<float> (amplitude * std::sin (kTwoPi * hz * static_cast<double> (i) / kFs));
        if (c < 0 || c == 0 || c == 2)
            out[0][i] += v;
        if (c < 0 || c == 1)
            out[1][i] += v;
        if (c == 2)
            out[1][i] -= v;
    }
}
} // namespace

TEST_CASE ("Settled quality: the exact DFT matches a direct DFT at any length, mixed radix and Bluestein (power per bin within 1e-9 of the largest)")
{
    for (int n : { 360, 1000, 4801 }) // mixed radix 4 x 2 x 3 x 3 x 5 and 4 x 2 x 5^3; 4801 is prime (Bluestein)
    {
        FastRandom rng (static_cast<uint32_t> (n));
        std::vector<float> a (static_cast<size_t> (n)), b (static_cast<size_t> (n));
        for (auto& v : a)
            v = rng.nextBipolar();
        for (auto& v : b)
            v = rng.nextBipolar();
        ExactSpectrum dft (n);
        std::vector<double> pa, pb;
        dft.power (a.data(), b.data(), pa, pb);
        REQUIRE (pa.size() == static_cast<size_t> (n / 2 + 1));
        double worst = 0.0, largest = 0.0;
        for (int k = 0; k <= n / 2; ++k)
            for (int which = 0; which < 2; ++which)
            {
                const auto& x = which == 0 ? a : b;
                std::complex<double> s;
                for (int i = 0; i < n; ++i)
                    s += static_cast<double> (x[static_cast<size_t> (i)])
                         * std::polar (1.0, -kTwoPi * static_cast<double> ((static_cast<int64_t> (k) * i) % n) / n);
                const bool edge = k == 0 || (n % 2 == 0 && k == n / 2);
                const double direct = (edge ? 1.0 : 2.0) * std::norm (s) / (static_cast<double> (n) * n);
                const double got = (which == 0 ? pa : pb)[static_cast<size_t> (k)];
                worst = std::max (worst, std::abs (got - direct));
                largest = std::max (largest, direct);
            }
        CHECK (worst <= 1.0e-9 * largest);
    }
}

TEST_CASE ("Settled quality reads artefacts injected into a pass-through render at their injected values (meta-validation) - 997 Hz: THD and N in their own columns")
{
    // The plain path first: nothing but the stimulus' float rounding.
    const auto clean = steadyOf (passThrough(), kSteadySine);
    const auto* c = clean.find ("sine997");
    REQUIRE (c != nullptr);
    measured ("pass-through 997 Hz THD+N", c->worstDb);
    CHECK (c->worstDb <= -140.0);
    CHECK (c->sideDb <= -200.0);
    CHECK (c->settled);

    // A 3rd harmonic 80 dB under the tone and white noise 100 dB under it.
    const auto r = steadyOf (passThrough(), kSteadySine, [] (std::vector<std::vector<float>>& out) {
        addTone (out, 3.0 * 997.0, 0.5e-4, -1);
        FastRandom rng (77);
        const double a = std::sqrt (3.0) * 0.5 / std::sqrt (2.0) * 1.0e-5; // uniform: RMS = a / sqrt 3; the tone's RMS 0.5 / sqrt 2
        for (size_t i = 0; i < out[0].size(); ++i)
        {
            const auto v = static_cast<float> (a * rng.nextBipolar());
            out[0][i] += v;
            out[1][i] += v;
        }
    });
    const auto* s = r.find ("sine997");
    REQUIRE (s != nullptr);
    measured ("injected THD (H3 at -80 dB)", s->left.thdDb);
    measured ("injected N (white noise at -100 dB, 20 Hz - 20 kHz of 0 - 24 kHz)", s->left.noiseDb);
    CHECK_NEAR (s->left.thdDb, -80.0, 0.01);
    CHECK_NEAR (s->left.noiseDb, -100.0 + 10.0 * std::log10 (19980.0 / 24000.0), 0.3);
    CHECK_NEAR (s->left.residualDb, 10.0 * std::log10 (1.0e-8 + 1.0e-10 * 19980.0 / 24000.0), 0.05);
    CHECK (s->left.farDb > s->left.nearDb + 20.0); // a harmonic and broadband noise are far from the tone
}

TEST_CASE ("Settled quality reads artefacts injected into a pass-through render at their injected values (meta-validation) - a side-only artefact reads in S, L and R, not in M")
{
    // 1234 Hz in phase opposition, 60 dB under each channel's tone.
    const auto r = steadyOf (passThrough(), kSteadyTwoTones, [] (std::vector<std::vector<float>>& out) { addTone (out, 1234.0, 0.5e-3, 2); });
    const auto* t = r.find ("twoTones");
    REQUIRE (t != nullptr);
    measured ("two tones L", t->left.residualDb);
    measured ("two tones M", t->mid.residualDb);
    measured ("two tones S", t->side.residualDb);
    // L: (0.5e-3)^2 / (0.5^2 + 0.05^2); S = (L - R) / 2 carries 0.5e-3 against (0.45 / 2)^2 x 2 of tones.
    CHECK_NEAR (t->left.residualDb, 10.0 * std::log10 (0.25e-6 / (0.25 + 0.0025)), 0.02);
    CHECK_NEAR (t->side.residualDb, 10.0 * std::log10 (0.25e-6 / (0.25e-6 + 2.0 * 0.225 * 0.225)), 0.02);
    CHECK (t->mid.residualDb <= -140.0);
}

TEST_CASE ("Settled quality reads artefacts injected into a pass-through render at their injected values (meta-validation) - a 13 Hz gain ride on the bass interval reads as IMD, a 0.5 Hz one as near-tone wobble")
{
    constexpr double m = 0.02; // +-0.17 dB at 13 Hz
    const auto r = steadyOf (passThrough(), kSteadyBass, [] (std::vector<std::vector<float>>& out) {
        for (auto& ch : out)
            for (size_t i = 0; i < ch.size(); ++i)
                ch[i] *= static_cast<float> (1.0 + m * std::sin (kTwoPi * 13.0 * static_cast<double> (i) / kFs));
    });
    const auto* b = r.find ("bassInterval", -12.0);
    REQUIRE (b != nullptr);
    measured ("13 Hz gain ride (m = 0.02) IMD", b->imdDb);
    // Sidebands m / 2 at 37 and 76 Hz (50 + 13 and 63 - 13 fall on the tones).
    CHECK_NEAR (b->imdDb, 20.0 * std::log10 (m / 2.0), 0.2);

    const auto w = steadyOf (passThrough(), kSteadyChords, [] (std::vector<std::vector<float>>& out) {
        for (auto& ch : out)
            for (size_t i = 0; i < ch.size(); ++i)
                ch[i] *= static_cast<float> (1.0 + 0.01 * std::sin (kTwoPi * 0.5 * static_cast<double> (i) / kFs));
    });
    const auto* c = w.find ("chords", -18.0);
    REQUIRE (c != nullptr);
    measured ("0.5 Hz gain ride (m = 0.01) on the chords: near", c->left.nearDb);
    measured ("0.5 Hz gain ride (m = 0.01) on the chords: far", c->left.farDb);
    CHECK_NEAR (c->left.nearDb, 20.0 * std::log10 (0.01 / 2.0) + 10.0 * std::log10 (2.0), 0.1); // both sidebands of every tone
    CHECK (c->left.farDb <= -140.0);
}

TEST_CASE ("Settled quality reads artefacts injected into a pass-through render at their injected values (meta-validation) - a gain that settles at 3 s reads settleSeconds 3, the onset row its 1-3 s level")
{
    // -40 dB of 2nd harmonic for the first 3 s, then none.
    const auto r = steadyOf (passThrough(), kSteadySine, [] (std::vector<std::vector<float>>& out) {
        const auto end = static_cast<size_t> (3.0 * kFs);
        for (auto& ch : out)
            for (size_t i = 0; i < end; ++i)
                ch[i] += static_cast<float> (0.005 * std::sin (kTwoPi * 1994.0 * static_cast<double> (i) / kFs));
    });
    const auto* s = r.find ("sine997");
    REQUIRE (s != nullptr);
    measured ("settle time of a 3 s artefact", s->settleSeconds, "s");
    measured ("onset reading of a -40 dB H2 over 0-3 s", s->onsetDb);
    CHECK_NEAR (s->settleSeconds, 3.0, 1.0e-9);
    CHECK (s->settled);
    CHECK_NEAR (s->onsetDb, -40.0, 0.01);
    CHECK (s->worstDb <= -140.0);
}

// ---------------------------------------------------------------------------
// The audit's numbers (docs/13 S10 "Verified by: the new rows reproduce
// today's audit numbers") and the targets they miss. A KNOWN_GAP test pins
// today's value (CHECK_NEAR, 0.5 dB for the compilers) and names the docs/13
// target; the batch-2 fix that meets it flips the check to the target and
// drops the row's `recorded` value in tests/quality_targets.json.
// ---------------------------------------------------------------------------
namespace
{
std::vector<float> signature() { return valuesFor ({ "--preset", "Flubsound Signature" }); }
std::vector<float> synthwave() { return valuesFor ({ "--preset", "Synthwave" }); }

SteadyReport steadyWith (const std::vector<float>& values, unsigned families, std::vector<int> heldOff, bool curves,
                         std::vector<double> levels = {})
{
    SteadyOptions o;
    o.families = families;
    o.heldOff = std::move (heldOff);
    o.curves = curves;
    o.levels = std::move (levels);
    SteadyReport r;
    std::string error;
    const bool ok = measureSteady (values, o, r, error);
    if (! ok)
        std::cerr << "    " << error << "\n";
    REQUIRE (ok);
    return r;
}

const SteadyRow& rowOf (const SteadyReport& r, const char* id, double level = 0.0)
{
    const auto* row = r.find (id, level);
    REQUIRE (row != nullptr);
    return *row;
}

const StageReading& stageOf (const StageReport& r, const char* name)
{
    const StageReading* found = nullptr;
    for (const auto& s : r.stages)
        if (s.name == name)
            found = &s;
    REQUIRE (found != nullptr);
    return *found;
}
} // namespace

TEST_CASE ("Settled quality reproduces the audit (docs/13 S10) - the plain path reads -125 dB or lower on every row, mono stays mono")
{
    const auto r = steadyWith (passThrough(), kSteadyAll, {}, false);
    REQUIRE (r.rows.size() == 8u);
    for (const auto& row : r.rows)
    {
        measured (row.id + " " + std::to_string (static_cast<int> (row.levelDbfs)) + " dBFS worst", row.worstDb);
        CHECK (row.worstDb <= -125.0);
        if (row.stereo)
            CHECK (std::max (row.mid.residualDb, row.side.residualDb) <= -125.0);
        else
            CHECK (row.sideDb <= -200.0); // identical channels (the spectrum's own rounding)
    }
    CHECK (rowOf (r, "bassInterval", -6.0).imdDb <= -160.0);
}

TEST_CASE ("Settled quality reproduces the audit (docs/13 S10) - Signature at 997 Hz: -125 dB or lower once settled, 1.5 s after a cold start (-107 dB before S18; docs/13 S06: 4.5 s and -54 dB after 1 s before)")
{
    const auto r = steadyWith (signature(), kSteadySine, {}, true);
    const auto& s = rowOf (r, "sine997");
    REQUIRE (s.curveDb.size() > 6u);
    measured ("Signature 997 Hz settled THD+N", s.worstDb);
    measured ("Signature 997 Hz THD", s.left.thdDb);
    measured ("Signature 997 Hz N", s.left.noiseDb);
    measured ("Signature 997 Hz, the 1-2 s window after the onset", s.curveDb[2]);
    measured ("Signature 997 Hz settle time", s.settleSeconds, "s");
    // docs/13: -107.0 dB settled; 1 s after a cold start (the E59 row's 1..2 s
    // window) -53.7 dB, until S06's Tighten left the note alone: settled
    // 1.5 instead of 4.5 s after the start. The -107 dB were Clarity's de-mud
    // and presence gains, still moving by thousandths of a dB; since S18 they
    // stand still.
    CHECK_LE (s.worstDb, -125.0);
    CHECK_LE (s.curveDb[2], -100.0);
    CHECK_LE (s.settleSeconds, 2.0);
    CHECK (s.settled);
    CHECK (s.sideDb <= -200.0);
}

TEST_CASE ("Settled quality reproduces the audit (docs/13 S10) - the matched bypass at 997 Hz: -76 dB 1 s after a cold start, -149.6 dB or lower settled")
{
    const auto r = steadyWith (valuesFor ({ "--set", "bypass=on" }), kSteadySine, {}, true);
    const auto& s = rowOf (r, "sine997");
    REQUIRE (s.curveDb.size() > 6u);
    measured ("matched bypass 997 Hz settled", s.worstDb);
    measured ("matched bypass 997 Hz, the 1-2 s window after the onset", s.curveDb[2]);
    measured ("matched bypass settle time", s.settleSeconds, "s");
    // The audit read -149.6 dB settled with a windowed analysis; the exact DFT
    // reads the render's own float rounding, as on the plain path.
    CHECK (s.worstDb <= -149.6);
    CHECK_NEAR (s.curveDb[2], -76.0, 1.0);
    CHECK (s.settleSeconds <= 2.0);
}

namespace
{
/** docs/13 S05's own target: a preset's width stage with every other module held off, on L, R and S. */
void checkWidthAlone (const char* name, const std::vector<float>& values)
{
    using namespace flub::param;
    const auto r = steadyWith (values, kSteadyTwoTones | kSteadyPad,
                               { GateOn, EqOn, DynEqOn, BassOn, ClarityOn, SaturationOn, VirtualizerOn, CompressorOn, MaximizerOn }, false);
    for (const auto& [family, target] : { std::pair { "twoTones", -80.0 }, std::pair { "pad", -60.0 } })
    {
        const auto& row = rowOf (r, family);
        for (const auto& [channel, c] : { std::pair { "L", &row.left }, std::pair { "R", &row.right }, std::pair { "S", &row.side } })
        {
            measured (std::string (name) + "'s width alone, " + family + ' ' + channel, c->residualDb);
            CHECK_LE (c->residualDb, target);
        }
    }
}
} // namespace

// Before S05 the width guard followed the waveform's peaks: Signature's width
// alone read -41.7 dB on the two tones and -35.9 dB on the pad, Synthwave's
// -119.6 and -42.4 dB.
TEST_CASE ("Settled quality (docs/13 S05): Signature's width alone leaves -80 dB or less on two panned tones and -60 dB or less on a wide pad")
{
    checkWidthAlone ("Signature", signature());
}

TEST_CASE ("Settled quality (docs/13 S05): Synthwave's width alone leaves -80 dB or less on two panned tones and -60 dB or less on a wide pad")
{
    checkWidthAlone ("Synthwave", synthwave());
}

TEST_CASE ("Settled quality (docs/13 S05): Signature leaves -80 dB or less on two panned tones, on L, R and S")
{
    const auto r = steadyWith (signature(), kSteadyTwoTones, {}, false);
    const auto& t = rowOf (r, "twoTones");
    measured ("Signature two tones L", t.left.residualDb);
    measured ("Signature two tones R", t.right.residualDb);
    measured ("Signature two tones M", t.mid.residualDb);
    measured ("Signature two tones S", t.side.residualDb);
    // Before S05: L -42.1, R -42.7, S -38.8 dB.
    CHECK_LE (t.worstDb, -80.0);
    CHECK_LE (t.side.residualDb, -80.0);
}

TEST_CASE ("KnownGap closed (docs/13 S05, S18) - Signature leaves -60 dB or less on a wide pad (-92.9 dB with S17; -48.3 dB before S18, -36.1 dB before S05)")
{
    const auto whole = steadyWith (signature(), kSteadyPad, {}, false);
    const auto noWidth = steadyWith (signature(), kSteadyPad, { param::SpatialOn }, false);
    const double worst = rowOf (whole, "pad").worstDb, without = rowOf (noWidth, "pad").worstDb;
    measured ("Signature pad worst", worst);
    measured ("Signature pad S", rowOf (whole, "pad").side.residualDb);
    measured ("Signature pad worst, the spatial stage held off", without);
    const double noClarity = rowOf (steadyWith (signature(), kSteadyPad, { param::ClarityOn }, false), "pad").worstDb;
    measured ("Signature pad worst, Clarity held off", noClarity);
    // Before S18 the rest was Clarity's: its air exciter multiplied the pad's
    // partials with each other (alone -48.4 dB), its two bells rode the pad's
    // beats (-60 to -68 dB). The dynamic EQ's share (-64.5 dB with S18 alone)
    // is gone with S17.
    CHECK_LE (worst, -60.0);
    CHECK_LE (worst, without + 0.5);
    CHECK_LE (noClarity, -60.0);
}

TEST_CASE ("KNOWN_GAP (docs/13 S05) - Synthwave leaves -76.3 dB on two panned tones (target -80 dB): the tape saturator's, -89 dB without it")
{
    const auto whole = steadyWith (synthwave(), kSteadyTwoTones, {}, false);
    const auto noTape = steadyWith (synthwave(), kSteadyTwoTones, { param::SaturationOn }, false);
    measured ("Synthwave two tones worst", rowOf (whole, "twoTones").worstDb);
    measured ("Synthwave two tones S", rowOf (whole, "twoTones").side.residualDb);
    measured ("Synthwave two tones worst, the saturator held off", rowOf (noTape, "twoTones").worstDb);
    // KNOWN_GAP: target <= -80 dB per docs/13 S05. The saturator's own
    // intermodulation, a colour the preset wants: the width is not in it.
    CHECK_NEAR (rowOf (whole, "twoTones").worstDb, -76.34, 0.5);
    CHECK_LE (rowOf (noTape, "twoTones").worstDb, -80.0);
}

TEST_CASE ("KnownGap closed (docs/13 S05, S18) - Synthwave leaves -60 dB or less on a wide pad (-76.5 dB; -45.9 dB before S18, -34.6 dB before S05)")
{
    const auto whole = steadyWith (synthwave(), kSteadyPad, {}, false);
    const auto noClarity = steadyWith (synthwave(), kSteadyPad, { param::ClarityOn }, false);
    measured ("Synthwave pad worst", rowOf (whole, "pad").worstDb);
    measured ("Synthwave pad S", rowOf (whole, "pad").side.residualDb);
    measured ("Synthwave pad worst, Clarity held off", rowOf (noClarity, "pad").worstDb);
    CHECK_LE (rowOf (whole, "pad").worstDb, -60.0);
    CHECK_LE (rowOf (noClarity, "pad").worstDb, -60.0);
}

TEST_CASE ("KnownGap closed (docs/13 S06) - Signature: a 50 + 63 Hz bass interval at -12 dBFS reads -50 dB or lower (-90.1 dB; -37.1 dB before)")
{
    const auto r = steadyWith (signature(), kSteadyBass, {}, false);
    measured ("Signature bass interval -12 dBFS IMD", rowOf (r, "bassInterval", -12.0).imdDb);
    measured ("Signature bass interval -6 dBFS IMD", rowOf (r, "bassInterval", -6.0).imdDb);
    // Every product m 50 +- k 63 up to order 5 in band. Before, Punch's onset
    // lift and Tighten read the interval's 13 Hz beat as a string of hits.
    // At -6 dBFS -33.3 dB before, -39.4 dB with S06 alone and -50.2 dB with
    // S11's steady protection too.
    CHECK_LE (rowOf (r, "bassInterval", -12.0).imdDb, -50.0);
}

TEST_CASE ("KnownGap closed (docs/13 S06) - Signature and Synthwave: dense chords at -24 dBFS read -45 dB or lower (-50.1 / -49.9 dB; -32.2 / -42.3 dB before)")
{
    const auto sig = steadyWith (signature(), kSteadyChords, {}, false, { -24.0 });
    const auto syn = steadyWith (synthwave(), kSteadyChords, {}, false, { -24.0 });
    measured ("Signature chords -24 dBFS", rowOf (sig, "chords", -24.0).worstDb);
    measured ("Synthwave chords -24 dBFS", rowOf (syn, "chords", -24.0).worstDb);
    CHECK_LE (rowOf (sig, "chords", -24.0).worstDb, -45.0);
    CHECK_LE (rowOf (syn, "chords", -24.0).worstDb, -45.0);
}

// The dense chords at -18 dBFS need both S17 (the dynamic EQ's de-boom band)
// and S18 (the bass protection): Signature reads -49.1 / -35.3 dB with one of
// them alone and -57.0 dB with both, Synthwave -44.9 / -36.7 and -61.4 dB.
// What is left is the band's own (alone -59.1 dB), so these cases ask for
// 10 dB more than docs/13 S06's target.
constexpr double kChords18Db = -55.0;

TEST_CASE ("KnownGap closed (docs/13 S06, S17, S18) - Signature: dense chords at -18 dBFS read -55 dB or lower (-57.0 dB; -35.2 dB before S17)")
{
    const auto whole = steadyWith (signature(), kSteadyChords, {}, false, { -18.0 });
    const auto held = steadyWith (signature(), kSteadyChords, { param::DynEqOn }, false, { -18.0 });
    measured ("Signature chords -18 dBFS", rowOf (whole, "chords", -18.0).worstDb);
    measured ("Signature chords -18 dBFS, the dynamic EQ held off", rowOf (held, "chords", -18.0).worstDb);
    // -30.26 dB before S06, whose stages meet the target; the rest was the
    // dynamic EQ's 120 Hz de-boom band, whose cut followed the chord's beats
    // (-35.19 dB). Since S17 it holds one gain on them.
    CHECK_LE (rowOf (whole, "chords", -18.0).worstDb, kChords18Db);
    CHECK_LE (rowOf (held, "chords", -18.0).worstDb, kChords18Db);
}

TEST_CASE ("KnownGap closed (docs/13 S06) - Synthwave: a 50 + 63 Hz bass interval at -12 dBFS reads -50 dB or lower (-81.5 dB with S11; -43.1 dB before)")
{
    const auto r = steadyWith (synthwave(), kSteadyBass, {}, false, { -12.0 });
    REQUIRE (r.rows.size() == 1u);
    measured ("Synthwave bass interval -12 dBFS IMD", rowOf (r, "bassInterval", -12.0).imdDb);
    CHECK_LE (rowOf (r, "bassInterval", -12.0).imdDb, -50.0);
}

TEST_CASE ("KnownGap closed (docs/13 S06, S17, S18) - Synthwave: dense chords at -18 dBFS read -55 dB or lower (-61.4 dB; -36.1 dB before S17, -44.9 dB with S17 alone)")
{
    const auto whole = steadyWith (synthwave(), kSteadyChords, {}, false, { -18.0 });
    const auto held = steadyWith (synthwave(), kSteadyChords, { param::DynEqOn }, false, { -18.0 });
    measured ("Synthwave chords -18 dBFS", rowOf (whole, "chords", -18.0).worstDb);
    measured ("Synthwave chords -18 dBFS, the dynamic EQ held off", rowOf (held, "chords", -18.0).worstDb);
    // -35.01 dB before S06, -36.10 dB with the de-boom band's ride (S17), of
    // which the bass protection kept a share until S18.
    CHECK_LE (rowOf (whole, "chords", -18.0).worstDb, kChords18Db);
    CHECK_LE (rowOf (held, "chords", -18.0).worstDb, kChords18Db);
}

// The other synth presets the de-boom band works in (docs/13 S17, S18).
static void checkChords18 (const std::string& preset)
{
    const auto values = valuesFor ({ "--preset", preset });
    const auto whole = steadyWith (values, kSteadyChords, {}, false, { -18.0 });
    const auto held = steadyWith (values, kSteadyChords, { param::DynEqOn }, false, { -18.0 });
    measured (preset + " chords -18 dBFS", rowOf (whole, "chords", -18.0).worstDb);
    measured (preset + " chords -18 dBFS, the dynamic EQ held off", rowOf (held, "chords", -18.0).worstDb);
    CHECK_LE (rowOf (whole, "chords", -18.0).worstDb, kChords18Db);
    CHECK_LE (rowOf (held, "chords", -18.0).worstDb, kChords18Db);
}

TEST_CASE ("KnownGap closed (docs/13 S17, S18) - Electronic & Ambient: dense chords at -18 dBFS read -55 dB or lower (-60.3 dB; -35.9 dB before)")
{
    checkChords18 ("Electronic & Ambient");
}

TEST_CASE ("KnownGap closed (docs/13 S17, S18) - Wide Stage: dense chords at -18 dBFS read -55 dB or lower (-59.3 dB; -35.3 dB before)")
{
    checkChords18 ("Wide Stage");
}

TEST_CASE ("KnownGap closed (docs/13 S17, S18) - R&B & Vocal: dense chords at -18 dBFS read -55 dB or lower (-58.6 dB; -35.7 dB before)")
{
    checkChords18 ("R&B & Vocal");
}

namespace
{
double worstWith (const std::vector<float>& values, unsigned family, double level, uint32_t seed, std::vector<int> heldOff)
{
    SteadyOptions o;
    o.families = family;
    o.heldOff = std::move (heldOff);
    o.curves = false;
    o.levels = { level };
    o.phaseSeed = seed;
    SteadyReport r;
    std::string error;
    REQUIRE (measureSteady (values, o, r, error));
    REQUIRE (r.rows.size() == 1u);
    return r.rows[0].worstDb;
}

/** docs/13 S18's pad target in other phase sets than the row's own: the chain
    with the dynamic EQ (S17) held off. */
void checkPadSeeds (const char* name, const std::vector<float>& values, uint32_t from, uint32_t to)
{
    for (uint32_t seed = from; seed <= to; ++seed)
    {
        const double held = worstWith (values, kSteadyPad, 0.0, seed, { param::DynEqOn });
        measured (std::string (name) + " pad, phases " + std::to_string (seed) + ", the dynamic EQ held off", held);
        CHECK_LE (held, -60.0);
    }
}

/** docs/13 S18's chord target in other phase sets: the chain with the dynamic
    EQ and the limiter held off (at -12 dBFS the limiter works on the crests of
    some of them, as it must). */
void checkChordSeeds (const char* name, const std::vector<float>& values, uint32_t from, uint32_t to)
{
    for (uint32_t seed = from; seed <= to; ++seed)
    {
        const double held = worstWith (values, kSteadyChords, -12.0, seed, { param::DynEqOn, param::MaximizerOn });
        measured (std::string (name) + " chords -12 dBFS, phases " + std::to_string (seed) + ", the dynamic EQ and the limiter held off", held);
        CHECK_LE (held, -44.0); // phases 4: the onset gate opens once (docs/13 S06); the others -50 dB or lower
    }
}

std::vector<float> electronic() { return valuesFor ({ "--preset", "Electronic & Ambient" }); }
} // namespace

TEST_CASE ("Steady pads (docs/13 S18): Signature leaves -60 dB or less on a wide pad in eight phase sets beside the dynamic EQ (about -48 dB before) - phases 1 and 2")
{
    checkPadSeeds ("Signature", signature(), 1, 2);
}

TEST_CASE ("Steady pads (docs/13 S18): Signature leaves -60 dB or less on a wide pad in eight phase sets beside the dynamic EQ (about -48 dB before) - phases 3 and 4")
{
    checkPadSeeds ("Signature", signature(), 3, 4);
}

TEST_CASE ("Steady pads (docs/13 S18): Signature leaves -60 dB or less on a wide pad in eight phase sets beside the dynamic EQ (about -48 dB before) - phases 5 and 6")
{
    checkPadSeeds ("Signature", signature(), 5, 6);
}

TEST_CASE ("Steady pads (docs/13 S18): Signature leaves -60 dB or less on a wide pad in eight phase sets beside the dynamic EQ (about -48 dB before) - phases 7 and 8")
{
    checkPadSeeds ("Signature", signature(), 7, 8);
}

TEST_CASE ("Steady pads (docs/13 S18): Synthwave leaves -60 dB or less on a wide pad in eight phase sets beside the dynamic EQ (about -46 dB before) - phases 1 and 2")
{
    checkPadSeeds ("Synthwave", synthwave(), 1, 2);
}

TEST_CASE ("Steady pads (docs/13 S18): Synthwave leaves -60 dB or less on a wide pad in eight phase sets beside the dynamic EQ (about -46 dB before) - phases 3 and 4")
{
    checkPadSeeds ("Synthwave", synthwave(), 3, 4);
}

TEST_CASE ("Steady pads (docs/13 S18): Synthwave leaves -60 dB or less on a wide pad in eight phase sets beside the dynamic EQ (about -46 dB before) - phases 5 and 6")
{
    checkPadSeeds ("Synthwave", synthwave(), 5, 6);
}

TEST_CASE ("Steady pads (docs/13 S18): Synthwave leaves -60 dB or less on a wide pad in eight phase sets beside the dynamic EQ (about -46 dB before) - phases 7 and 8")
{
    checkPadSeeds ("Synthwave", synthwave(), 7, 8);
}

TEST_CASE ("Steady bass chords (docs/13 S18): Synthwave and Electronic & Ambient leave -45 dB or less on dense chords at -12 dBFS (-60.5 / -57.2 dB; -36.8 dB before)")
{
    for (const auto& [name, values] : { std::pair { "Synthwave", synthwave() }, std::pair { "Electronic & Ambient", electronic() } })
    {
        const double whole = worstWith (values, kSteadyChords, -12.0, 0, {});
        measured (std::string (name) + " chords -12 dBFS", whole);
        CHECK_LE (whole, -45.0);
    }
}

TEST_CASE ("Steady bass chords (docs/13 S18): Synthwave's dense chords at -12 dBFS in eight phase sets - 1 to 3")
{
    checkChordSeeds ("Synthwave", synthwave(), 1, 3);
}

TEST_CASE ("Steady bass chords (docs/13 S18): Synthwave's dense chords at -12 dBFS in eight phase sets - 4 to 6")
{
    checkChordSeeds ("Synthwave", synthwave(), 4, 6);
}

TEST_CASE ("Steady bass chords (docs/13 S18): Synthwave's dense chords at -12 dBFS in eight phase sets - 7 and 8")
{
    checkChordSeeds ("Synthwave", synthwave(), 7, 8);
}

TEST_CASE ("Steady bass chords (docs/13 S18): Electronic & Ambient's dense chords at -12 dBFS in eight phase sets - 1 to 3")
{
    checkChordSeeds ("Electronic & Ambient", electronic(), 1, 3);
}

TEST_CASE ("Steady bass chords (docs/13 S18): Electronic & Ambient's dense chords at -12 dBFS in eight phase sets - 4 to 6")
{
    checkChordSeeds ("Electronic & Ambient", electronic(), 4, 6);
}

TEST_CASE ("Steady bass chords (docs/13 S18): Electronic & Ambient's dense chords at -12 dBFS in eight phase sets - 7 and 8")
{
    checkChordSeeds ("Electronic & Ambient", electronic(), 7, 8);
}

// S17 and S18 together, the whole chain: nothing held off. The worst two of
// eight phase sets other than the rows' own (docs/13, build state of batch 3).
TEST_CASE ("Steady pads (docs/13 S17, S18): a wide pad through the whole chain in the worst two of eight phase sets - Synthwave reads -60.1 / -73.7 dB (-43.2 dB with S18 alone)")
{
    for (const uint32_t seed : { 5u, 8u })
    {
        const double whole = worstWith (synthwave(), kSteadyPad, 0.0, seed, {});
        measured ("Synthwave pad, phases " + std::to_string (seed) + ", the whole chain", whole);
        CHECK_LE (whole, -59.5);
    }
}

TEST_CASE ("KNOWN_GAP (docs/13 S05, S17) - Signature: a wide pad through the whole chain in the worst two of eight phase sets reads -57.6 / -66.1 dB (target -60 dB; -44.4 dB with S18 alone)")
{
    // Phases 5 are the dynamic EQ's: -62.8 dB with it held off.
    const double worst = worstWith (signature(), kSteadyPad, 0.0, 5, {}), second = worstWith (signature(), kSteadyPad, 0.0, 2, {});
    measured ("Signature pad, phases 5, the whole chain", worst);
    measured ("Signature pad, phases 2, the whole chain", second);
    CHECK_NEAR (worst, -57.6, 0.5);
    CHECK_LE (second, -60.0);
}

TEST_CASE ("Steady bass chords (docs/13 S17, S18): Synthwave's dense chords at -18 dBFS through the whole chain in the worst two of eight phase sets, -45 dB")
{
    for (const uint32_t seed : { 4u, 8u })
    {
        const double whole = worstWith (synthwave(), kSteadyChords, -18.0, seed, {});
        measured ("Synthwave chords -18 dBFS, phases " + std::to_string (seed) + ", the whole chain", whole);
        CHECK_LE (whole, -45.0);
    }
}

TEST_CASE ("KNOWN_GAP (docs/13 S06) - Signature: dense chords at -18 dBFS through the whole chain in the worst two of eight phase sets read -42.2 / -43.5 dB (target -45 dB): Punch's onset gate")
{
    // The gate opens on one of the chord's beats: -51.8 / -61.7 dB with Punch
    // at 0; the dynamic EQ and the limiter change nothing.
    for (const auto& [seed, today] : { std::pair { 3u, -42.2 }, std::pair { 5u, -43.5 } })
    {
        const double whole = worstWith (signature(), kSteadyChords, -18.0, seed, {});
        measured ("Signature chords -18 dBFS, phases " + std::to_string (seed) + ", the whole chain", whole);
        CHECK_NEAR (whole, today, 0.5);
    }
}

TEST_CASE ("KnownGap closed (docs/13 S06) - Signature just after a note starts: -90 dB or lower in the worst 1 s window starting 1 .. 2 s after the onset (-103.0 dB; -45.3 dB before: Tighten)")
{
    const auto r = steadyWith (signature(), kSteadySine, {}, true);
    const auto& s = rowOf (r, "sine997");
    measured ("Signature 997 Hz onset (1-3 s)", s.onsetDb);
    // Before, the settling sustain pair of Tighten moved a one-pole low shelf
    // whose skirt reached 1 kHz; the 1.5-2.5 s window read -45.3 dB.
    CHECK_LE (s.onsetDb, -90.0);

    // The bass stage alone (every other module held off): Tighten adds nothing.
    const auto b = steadyWith (signature(), kSteadySine,
                               { param::GateOn, param::EqOn, param::DynEqOn, param::ClarityOn, param::SaturationOn, param::SpatialOn,
                                 param::CompressorOn, param::MaximizerOn },
                               true);
    measured ("Signature's bass stage alone: settle time", rowOf (b, "sine997").settleSeconds, "s");
    measured ("Signature's bass stage alone: onset", rowOf (b, "sine997").onsetDb);
    CHECK_LE (rowOf (b, "sine997").onsetDb, -120.0);
}

TEST_CASE ("Bass protection (docs/13 S11) - a 5.5 dB bass shelf at 55 Hz with its protection: a bass interval at -6 dBFS reads the aim of -55 dB or lower (was -37.3 dB), at -12 dBFS too (was -73.7 dB)")
{
    const auto r = steadyWith (valuesFor ({ "--mode", "music", "--set", "bass.boost=5.5", "bass.freq=55", "bass.protect=-4" }), kSteadyBass, {}, false);
    measured ("shelf, bass interval -6 dBFS IMD", rowOf (r, "bassInterval", -6.0).imdDb);
    measured ("shelf, bass interval -12 dBFS IMD", rowOf (r, "bassInterval", -12.0).imdDb);
    // The target is -45 dB, the aim -55 dB; the protection's gain followed the
    // 13 Hz beat until its level was held (SustainHold): -96.7 / -120.7 dB.
    CHECK_LE (rowOf (r, "bassInterval", -6.0).imdDb, -55.0);
    CHECK_LE (rowOf (r, "bassInterval", -12.0).imdDb, -73.7);
}

TEST_CASE ("Per-stage readings attribute a residual to the stage that makes it: the saturator at 12 dB drive alone reads it, the EQ alone and the chain without the saturator do not")
{
    const auto values = valuesFor ({ "--set", "gate.on=off", "dyneq.on=off", "bass.on=off", "clarity.on=off", "spatial.on=off", "virt.on=off",
                                     "comp.on=off", "max.on=off", "eq.on=on", "sat.on=on", "sat.drive=12" });
    SteadyOptions o;
    o.families = kSteadySine;
    o.stagePink = false;
    StageReport st;
    std::string error;
    REQUIRE (measureStages (values, o, st, error));
    REQUIRE (st.stages.size() == 10u);
    const auto& eq = stageOf (st, "eq");
    const auto& mx = stageOf (st, "saturator");
    CHECK (eq.active);
    CHECK (mx.active);
    for (const auto& s : st.stages)
        if (s.name != "eq" && s.name != "saturator")
            CHECK (! s.active);
    const double whole = rowOf (eq.without, "sine997").worstDb;
    measured ("every stage held off", rowOf (st.none, "sine997").worstDb);
    measured ("the EQ alone", rowOf (eq.solo, "sine997").worstDb);
    measured ("the saturator alone", rowOf (mx.solo, "sine997").worstDb);
    measured ("the chain without the EQ", whole);
    measured ("the chain without the saturator", rowOf (mx.without, "sine997").worstDb);
    CHECK (rowOf (st.none, "sine997").worstDb <= -140.0);
    CHECK (rowOf (eq.solo, "sine997").worstDb <= -120.0);
    CHECK (rowOf (mx.without, "sine997").worstDb <= -120.0);
    CHECK (rowOf (mx.solo, "sine997").worstDb >= -60.0);
    CHECK_NEAR (rowOf (mx.solo, "sine997").worstDb, whole, 1.0);
}

// ---------------------------------------------------------------------------
// The protection loop at Normal on Signature (docs/13 S10: "the loop keeps at
// least 80 % at Signature's settings, or the offending stage is fixed"), on
// the per-stage readings' pink (steadyPink, -18 dBFS RMS).
// ---------------------------------------------------------------------------
namespace
{
RenderStats governedOnSignal (const std::vector<float>& values, const std::vector<float>& x, const std::vector<int>& heldOff = {})
{
    io::AudioFileData in;
    in.sampleRate = kFs;
    in.numChannels = 2;
    in.channels = { x, x };
    RenderStats st;
    std::vector<std::vector<float>> out;
    int latency = 0;
    std::string error;
    const bool ok = renderPassHolding (in, values, 512, heldOff, out, latency, error, &st, ProtectionStrength::Normal);
    if (! ok)
        std::cerr << "    " << error << "\n";
    REQUIRE (ok);
    return st;
}

RenderStats governedOn (const std::vector<float>& values, double seconds, const std::vector<int>& heldOff = {})
{
    return governedOnSignal (values, steadyPink (seconds), heldOff);
}

/** 120 bpm: a 45 Hz chirp kick on every beat and a bass note per beat (A1
    F1 C2 G1 by bar), peak `peakDb` (tests/test_scenes.cpp makeMusic's kick
    and bass). */
std::vector<float> kickAndBass (double seconds, float peakDb)
{
    const int n = static_cast<int> (seconds * kFs);
    std::vector<float> x (static_cast<size_t> (n));
    const double roots[4] = { 55.0, 43.65, 65.41, 49.0 };
    float peak = 0.0f;
    for (int i = 0; i < n; ++i)
    {
        const double at = static_cast<double> (i) / kFs;
        const int beat = static_cast<int> (at / 0.5);
        const double t = at - 0.5 * beat, root = roots[(beat / 4) % 4];
        const double v = 0.9 * std::exp (-t / 0.12) * std::sin (kTwoPi * (45.0 * t + 0.3 * (1.0 - std::exp (-t / 0.03))))
                         + 0.35 * std::exp (-t / 0.3) * (std::sin (kTwoPi * root * at) + 0.3 * std::sin (kTwoPi * 2.0 * root * at));
        x[static_cast<size_t> (i)] = static_cast<float> (v);
        peak = std::max (peak, std::abs (static_cast<float> (v)));
    }
    for (auto& v : x)
        v *= std::pow (10.0f, peakDb / 20.0f) / peak;
    return x;
}
} // namespace

TEST_CASE ("Protection Normal keeps Signature at 100 % on a kick and bass line: the bass engine's subsonic high-pass is no longer read as distortion (docs/13 S10; was 34 %, -31.2 dB)")
{
    // The subsonic high-pass (20 Hz, 24 dB/oct) is linear, but on kicks its
    // long impulse response does not fit the bass span's 85 ms frames; the
    // engine now passes the span's reference through it, sample by sample
    // (BassEngine::setLinearReference). The line peaks at -12 dBFS, under
    // the maximizer's limiting (at -1 dBFS its gain riding on the kicks is
    // real IMD and the loop backs off for it).
    const auto all = governedOnSignal (signature(), kickAndBass (8.0, -12.0f));
    measured ("Signature on a kick and bass line, Normal: governor min", 100.0 * all.governorScaleMin, "%");
    measured ("Signature on a kick and bass line, Normal: audible residual max", all.governorDriveResidualMaxDb);
    CHECK (all.governorScaleMin >= 0.999f);              // was 0.340
    CHECK (all.governorDistortionReasonPercent <= 0.0f); // was most of the render
    CHECK_LE (all.governorDriveResidualMaxDb, -40.0f);   // was -31.2 dB (budget -35 dB); now -45.7 dB
}

TEST_CASE ("Protection Normal keeps Signature at 100 % on 6 s of pink: the maximizer's idle band stage is no longer read as distortion (docs/13 S10; was 44 %, -34.9 dB)")
{
    // The per-stage readings found the loop's figure in the maximizer stage,
    // whose steady rows read -123 dB (chords) to -135 dB (997 Hz) alone: its
    // glue's splitter all-pass (armed, at unity band gains on this pink) read
    // -35 dB in the loop's 85 ms frames, at glue 0.001 and 1 alike. The drive
    // span's reference now passes the same all-pass.
    const auto all = governedOn (signature(), 6.0);
    const auto noMax = governedOn (signature(), 6.0, { param::MaximizerOn });
    measured ("Signature, Normal: governor min", 100.0 * all.governorScaleMin, "%");
    measured ("Signature, Normal: audible residual max", all.governorDriveResidualMaxDb);
    measured ("Signature, Normal, the maximizer held off: governor min", 100.0 * noMax.governorScaleMin, "%");
    measured ("Signature, Normal, the maximizer held off: audible residual max", noMax.governorDriveResidualMaxDb);
    CHECK (all.governorScaleMin >= 0.999f);                  // was 0.443
    CHECK (all.governorDistortionReasonPercent <= 0.0f);     // was 94 %
    CHECK_LE (all.governorDriveResidualMaxDb, -44.0f);       // was -34.9 dB: now the bass engine's share (budget -35 dB)
    CHECK_NEAR (all.governorDriveResidualMaxDb, noMax.governorDriveResidualMaxDb, 1.0);
}

TEST_CASE ("KNOWN_GAP (docs/13 S10) - at Protection Normal steady pink sits at the dynamics budget's set point though no governed stage takes its PLR - Signature keeps 80 % or more (100 % after 12 s, 89 % after 30 and 60 s; 84 / 75 / 67 % before docs/13 S18)")
{
    const auto st = governedOn (signature(), 12.0);
    measured ("Signature, Normal, 12 s: governor min", 100.0 * st.governorScaleMin, "%");
    measured ("Signature, Normal, 12 s: dynamics reason", st.governorDynamicsReasonPercent, "%");
    measured ("Signature, Normal, 12 s: output PLR min", st.governorPlrMinDb);
    measured ("Signature, Normal, 12 s: audible residual max", st.governorDriveResidualMaxDb);
    // The distortion budget no longer acts (above); the dynamics budget
    // (PLR >= 8 dB, set point 8.5 dB or the input's PLR less 1 dB) steps the
    // scale down 1 dB per probe. The PLR sits at the set point (8.39 dB, 8.50
    // since docs/13 S06, 8.52 since S18), so which steps fire turns on
    // hundredths of a dB. docs/13 S10's target, 80 % or more, is met since
    // S18; the gap stays named as one because its cause is there (the next
    // case: with nothing left to govern the scale still falls to 75 % in 60 s).
    CHECK (st.governorScaleMin >= 0.80f);
    CHECK (st.governorDistortionReasonPercent <= 0.0f);
    CHECK_NEAR (st.governorPlrMinDb, 8.50, 0.2);
}

TEST_CASE ("KNOWN_GAP (docs/13 S10) - at Protection Normal steady pink sits at the dynamics budget's set point though no governed stage takes its PLR - with Boost and the macros at 0 the PLR is the same")
{
    // Nothing is left for the scale to govern (Boost and the three macros at
    // 0; Signature's base drives and bass harmonics are 0), so the scale
    // cannot raise the PLR: the output's PLR comes from ungoverned stages.
    const auto st = governedOn (valuesFor ({ "--preset", "Flubsound Signature", "--boost", "0", "--macro", "1=0", "2=0", "3=0" }), 12.0);
    measured ("Signature with Boost and the macros at 0, Normal, 12 s: governor min", 100.0 * st.governorScaleMin, "%");
    measured ("Signature with Boost and the macros at 0, Normal, 12 s: output PLR min", st.governorPlrMinDb);
    // docs/13 S06: the PLR stops 0.01 dB above the set point in these 12 s, so
    // the scale stays at 100 % (71.9 % before; after 30 s 63.5 -> 88.2 %). The
    // scale is printed, not pinned: the finding is the PLR.
    CHECK (st.governorDistortionReasonPercent <= 0.0f);
    CHECK_NEAR (st.governorPlrMinDb, 8.50, 0.2);
}
