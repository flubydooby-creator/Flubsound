// App-level tests: the level change of a preset switch and its optional
// loudness match (docs/13 S02, ui::PresetSwitchLevel).
//
// * On a synthwave bar played at -14 and -24 LUFS (a limited master, and the
//   same quieter), the switches the roadmap measured (Signature -> Late
//   Night and -> Club Loud at -14 LUFS, -> Club Loud and -> Podcast & Voice
//   at -24 LUFS): the level change shown 1 s after the load (both presets
//   rendered on the strip's last 3 s of input) and once the meters refined
//   it is within 1 / 0.5 LU of the change measured on the output; with matching on, a louder preset plays within
//   1 LU of the level before the switch 1-3 s after the load and within
//   0.5 LU once refined; a quieter one is not raised (no trim). The output
//   is measured over whole bars of the loop (K-weighted power, BS.1770), so
//   any window of whole bars reads the same once the chain has settled: the
//   level before the switch is the bar just before it.
// * Switching back within a minute is shown from the meters' readings at
//   once; the arrows' next preset is estimated ahead (shown "about" at the
//   load, until its render arrives).
// * Every switch path shows the change under the preset box: the arrows,
//   the list, hotkeys, the tray, the control socket, an import and the
//   browser's Load. The readout has fixed bounds (nothing moves), is static
//   text for a screen reader and announces a new reading once.
// * The match: held through edits; ended by an A/B switch, the setting off,
//   the preset menu's "Play at its own level" and a layout change; quick
//   steps keep the level heard before them; off by default, set in Settings >
//   Processing and the preset menu.
#include "AppTestSupport.h"

#include "Ctl.h"
#include "engine/EngineController.h"
#include "shell/HotkeyManager.h"
#include "shell/RemoteControl.h"
#include "shell/TrayIcon.h"
#include "ui/HeaderBar.h"
#include "ui/PresetBrowser.h"
#include "ui/PresetSwitchLevel.h"
#include "ui/SettingsDialog.h"

#include "flub/analysis/LoudnessMeter.h"
#include "flub/dsp/Biquad.h"
#include "flub/engine/Parameters.h"

#include <array>
#include <cmath>
#include <cstdint>
#include <functional>
#include <iostream>
#include <memory>
#include <vector>

using namespace flub::app;
using namespace flub::param;
using Slot = EngineController::ComparisonSlot;
using Level = ui::PresetSwitchLevel;

namespace
{
EngineController::Options headlessOptions (const flubapptest::TempFolder& temp)
{
    EngineController::Options o;
    o.openAudioDevice = false;
    o.restoreState = false;
    o.enableAppRouting = false;
    o.settingsFile = temp.file ("settings.xml");
    o.persistSettings = false;
    o.foregroundAppFactory = [] { return std::unique_ptr<flub::platform::ForegroundApp>(); };
    o.antiCheatServices = [] { return std::vector<std::string>(); };
    return o;
}

const PresetInfo& preset (EngineController& c, const char* name)
{
    const auto* p = c.getPresetManager().findByName (name);
    REQUIRE (p != nullptr);
    return *p;
}

/** One strip (a quicker render) named "Music". */
int singleStrip (EngineController& c)
{
    flub::StripConfig strip;
    strip.name = "Music";
    strip.inputChannels = 2;
    c.setStripLayout ({ strip });
    c.setSelectedStrip (0);
    return 0;
}

bool waitFor (const std::function<bool()>& done)
{
    return flubapptest::pumpMessagesUntil (done, 20000);
}

// ---- The programme ---------------------------------------------------------------------------
constexpr double kRate = 48000.0;
constexpr int kBarSamples = 96000; // one bar at 120 BPM: 2 s
constexpr float kBarLufs = -14.0f;
constexpr double kPi = 3.14159265358979323846;

/** BS.1770 power of a stereo buffer pair, K-weighted, over its whole length
    (the filters run over it twice, so the second pass starts settled). */
float barLoudness (const std::vector<float>& l, const std::vector<float>& r)
{
    flub::Biquad s1, s2;
    s1.setCoeffs (flub::LoudnessMeter::kWeightingStage1 (kRate));
    s2.setCoeffs (flub::LoudnessMeter::kWeightingStage2 (kRate));
    double energy = 0.0;
    for (int pass = 0; pass < 2; ++pass)
        for (size_t i = 0; i < l.size(); ++i)
            for (int ch = 0; ch < 2; ++ch)
            {
                const double y = s2.processSample (ch, s1.processSample (ch, static_cast<double> (ch == 0 ? l[i] : r[i])));
                if (pass == 1)
                    energy += y * y;
            }
    return static_cast<float> (-0.691 + 10.0 * std::log10 (energy / static_cast<double> (l.size())));
}

struct Bar
{
    std::vector<float> left, right;
};

/** One bar of synthwave, mastered to kBarLufs: a four-on-the-floor kick with
    a 50 Hz body, a snare on 2 and 4, 16th hats, an 8th-note octave bass, a
    detuned saw pad (Am, then F) pumped by the kick and a 16th square
    arpeggio, soft-limited (tanh at -1 dBFS) to -14 LUFS integrated. Every
    voice starts at a note boundary, so the bar loops without a seam. Not the
    estimator's reference music (the TestSignalGenerator's groove), so the
    estimates meet a programme they were not made on. */
const Bar& synthwaveBar()
{
    static const Bar bar = []
    {
        std::vector<double> l (static_cast<size_t> (kBarSamples)), r (static_cast<size_t> (kBarSamples));
        uint32_t seed = 0x2545f491u;
        const auto noise = [&seed]
        {
            seed = seed * 1664525u + 1013904223u;
            return static_cast<double> (static_cast<int32_t> (seed)) / 2147483648.0;
        };
        const auto frac = [] (double x) { return x - std::floor (x); };
        const std::array<std::array<double, 3>, 2> chords { { { 220.0, 261.63, 329.63 }, { 174.61, 220.0, 261.63 } } }; // Am, F
        const std::array<double, 2> roots { 55.0, 43.654 };
        double bassLp = 0.0, padLpL = 0.0, padLpR = 0.0, arpLp = 0.0, lastNoise = 0.0;
        const double bassA = 1.0 - std::exp (-2.0 * kPi * 500.0 / kRate), padA = 1.0 - std::exp (-2.0 * kPi * 3000.0 / kRate),
                     arpA = 1.0 - std::exp (-2.0 * kPi * 4000.0 / kRate);
        for (int n = 0; n < kBarSamples; ++n)
        {
            const double t = static_cast<double> (n) / kRate;
            const int beat = static_cast<int> (t / 0.5);
            const double tk = t - 0.5 * beat;
            const int half = t < 1.0 ? 0 : 1;

            // Kick: a sine falling from 160 to 50 Hz.
            const double kickPhase = 2.0 * kPi * (50.0 * tk + 110.0 * 0.03 * (1.0 - std::exp (-tk / 0.03)));
            const double kick = 0.95 * std::sin (kickPhase) * std::exp (-tk / 0.28);
            // Snare on 2 and 4.
            const double nz = noise();
            const double snare = (beat % 2 == 1) ? (0.5 * nz * std::exp (-tk / 0.11) + 0.35 * std::sin (2.0 * kPi * 185.0 * tk) * std::exp (-tk / 0.07)) : 0.0;
            // Hats: 16ths, first difference of the noise (bright), the off-beat 8ths louder.
            const int sixteenth = static_cast<int> (t / 0.125);
            const double th = t - 0.125 * sixteenth;
            const double hat = (nz - lastNoise) * std::exp (-th / 0.025) * (sixteenth % 2 == 1 ? 0.16 : 0.09);
            lastNoise = nz;
            // Bass: 8ths, root and octave, low-passed saw with a short gate.
            const int eighth = static_cast<int> (t / 0.25);
            const double tb = t - 0.25 * eighth;
            const double bassF = roots[static_cast<size_t> (half)] * (eighth % 2 == 1 ? 2.0 : 1.0);
            const double bassRaw = (2.0 * frac (bassF * tb) - 1.0) * (0.3 + 0.7 * std::exp (-tb / 0.12)) * std::min (1.0, (0.25 - tb) / 0.01);
            bassLp += bassA * (bassRaw - bassLp);
            // Pad: three notes, two saws each detuned apart in the two channels, pumped by the kick.
            const double tp = t - 1.0 * half;
            const double gate = std::min (1.0, tp / 0.02) * std::min (1.0, (1.0 - tp) / 0.02);
            const double pump = 1.0 - 0.65 * std::exp (-tk / 0.10);
            double padL = 0.0, padR = 0.0;
            for (const double f : chords[static_cast<size_t> (half)])
            {
                padL += (2.0 * frac (f * 1.004 * tp) - 1.0) + (2.0 * frac (f * 0.997 * tp) - 1.0);
                padR += (2.0 * frac (f * 0.996 * tp) - 1.0) + (2.0 * frac (f * 1.003 * tp) - 1.0);
            }
            padLpL += padA * (padL * gate * pump - padLpL);
            padLpR += padA * (padR * gate * pump - padLpR);
            // Arpeggio: 16ths over the chord an octave up, ping-pong.
            const auto& chord = chords[static_cast<size_t> (half)];
            static constexpr std::array<int, 4> pattern { 0, 1, 2, 1 };
            const double arpF = 2.0 * chord[static_cast<size_t> (pattern[static_cast<size_t> (sixteenth % 4)])] * (sixteenth % 8 >= 4 ? 2.0 : 1.0);
            const double square = frac (arpF * th) < 0.5 ? 1.0 : -1.0;
            arpLp += arpA * (square * std::exp (-th / 0.07) * std::min (1.0, (0.125 - th) / 0.005) - arpLp);
            const double arpPan = sixteenth % 2 == 0 ? 0.75 : 0.35;

            const double centre = kick + snare + 0.45 * bassLp;
            l[static_cast<size_t> (n)] = centre + hat * 0.8 + 0.055 * padLpL + 0.09 * arpLp * arpPan;
            r[static_cast<size_t> (n)] = centre + hat * 1.0 + 0.055 * padLpR + 0.09 * arpLp * (1.1 - arpPan);
        }

        // Mastered: a tanh limiter at -1 dBFS and the gain that lands on kBarLufs.
        Bar b;
        b.left.resize (static_cast<size_t> (kBarSamples));
        b.right.resize (static_cast<size_t> (kBarSamples));
        const double ceiling = 0.891;
        double gainDb = 0.0;
        for (int iteration = 0; iteration < 6; ++iteration)
        {
            const double g = std::pow (10.0, gainDb / 20.0);
            for (size_t i = 0; i < l.size(); ++i)
            {
                b.left[i] = static_cast<float> (ceiling * std::tanh (g * l[i] / ceiling));
                b.right[i] = static_cast<float> (ceiling * std::tanh (g * r[i] / ceiling));
            }
            gainDb += static_cast<double> (kBarLufs - barLoudness (b.left, b.right));
        }
        return b;
    }();
    return bar;
}

/** Plays the bar, looped, into strip 0 at `gainDb` (0: kBarLufs). */
class LoopSource final : public StripSignalSource
{
public:
    explicit LoopSource (float gainDb) : bar (synthwaveBar()), gain (std::pow (10.0f, gainDb / 20.0f)) {}

    bool renderStrip (int strip, const flub::AudioBlock& block) override
    {
        if (strip != 0)
            return false;
        int p = position;
        for (int i = 0; i < block.numSamples; ++i)
        {
            const auto k = static_cast<size_t> (p);
            for (int ch = 0; ch < block.numChannels; ++ch)
                block.channel (ch)[i] = ch == 0 ? gain * bar.left[k] : (ch == 1 ? gain * bar.right[k] : 0.0f);
            p = (p + 1) % kBarSamples;
        }
        position = p;
        return true;
    }

private:
    const Bar& bar;
    const float gain;
    int position = 0;
};

/** The master output's K-weighted power between start() and stop() (LUFS,
    ungated: the programme never pauses). The filters run all the time. */
class KWindow
{
public:
    KWindow()
    {
        s1.setCoeffs (flub::LoudnessMeter::kWeightingStage1 (kRate));
        s2.setCoeffs (flub::LoudnessMeter::kWeightingStage2 (kRate));
    }
    void process (const float* l, const float* r, int n)
    {
        for (int i = 0; i < n; ++i)
            for (int ch = 0; ch < 2; ++ch)
            {
                const double y = s2.processSample (ch, s1.processSample (ch, static_cast<double> (ch == 0 ? l[i] : r[i])));
                if (on)
                    energy += y * y;
            }
        if (on)
            samples += n;
    }
    void start()
    {
        energy = 0.0;
        samples = 0;
        on = true;
    }
    float stop()
    {
        on = false;
        return static_cast<float> (-0.691 + 10.0 * std::log10 (std::max (1.0e-20, energy / static_cast<double> (std::max<int64_t> (1, samples)))));
    }

private:
    flub::Biquad s1, s2;
    double energy = 0.0;
    int64_t samples = 0;
    bool on = false;
};

/** A headless engine with one strip playing the loop, a PresetSwitchLevel
    on the rendered clock (polled every 0.1 s of audio; its own, or with
    `withHeader` the one of a HeaderBar 1280 x 56 in a parent, whose
    readout's announcements are collected) and the output's loudness meter.
    Renders in 10 ms blocks, so whole bars are whole blocks. */
struct Rig
{
    flubapptest::TempFolder temp;
    EngineController c { headlessOptions (temp) };
    int strip = 0;
    std::shared_ptr<ui::PresetLoudnessEstimator> estimator;
    std::unique_ptr<LoopSource> source;
    juce::Component parent;
    std::unique_ptr<ui::HeaderBar> header;
    std::unique_ptr<Level> own;
    Level* level = nullptr;
    juce::StringArray announced;
    KWindow window;
    double clock = 0.0;
    int ticks = 0;

    Rig (const char* firstPreset, float levelLufs, bool match, std::shared_ptr<ui::PresetLoudnessEstimator> shared, bool withHeader = false)
        : estimator (std::move (shared))
    {
        c.getSettings().setPresetSwitchMatched (match);
        c.getPresetManager().setUserPresetFolder (temp.file ("Presets"));
        strip = singleStrip (c);
        load (firstPreset);
        source = std::make_unique<LoopSource> (levelLufs - kBarLufs);
        if (withHeader)
        {
            parent.setSize (1280, 720);
            header = std::make_unique<ui::HeaderBar> (c);
            parent.addAndMakeVisible (*header);
            header->setBounds (0, 0, 1280, 56);
            header->getPresetLevelReadout().onAnnounce = [this] (const juce::String& text) { announced.add (text); };
            level = &header->getPresetSwitchLevel();
        }
        else
        {
            auto provider = estimator;
            own = std::make_unique<Level> (c, [provider] { return provider; });
            level = own.get();
        }
        level->setClock ([this] { return clock; });
    }

    void load (const char* name)
    {
        juce::String error;
        REQUIRE (c.loadPreset (preset (c, name), strip, error));
    }

    void render (double seconds)
    {
        constexpr int block = 480;
        std::array<float, block> l {}, r {};
        std::array<float*, 2> out { l.data(), r.data() };
        const int blocks = static_cast<int> (std::lround (seconds * kRate / block));
        for (int b = 0; b < blocks; ++b)
        {
            c.getHost().renderOffline (*source, block, out.data(), 2);
            window.process (l.data(), r.data(), block);
            clock += block / kRate;
            if (++ticks % 10 == 0)
                level->poll();
        }
    }

    /** Output loudness over the next `seconds`. */
    float measure (double seconds)
    {
        window.start();
        render (seconds);
        return window.stop();
    }

    Level::Reading reading() { return level->getReading (strip); }
    /** Waits (wall time, the audio stopped) until the switch was measured on the programme. */
    bool waitForProgramme()
    {
        return waitFor ([this] { return reading().source == Level::Source::Programme; });
    }
    /** ... on the programme or by the meters (switching back). */
    bool waitForMeasured()
    {
        return waitFor ([this] { return reading().measured(); });
    }
    bool estimated (const std::vector<float>& values)
    {
        return estimator->find (values, level->getEstimateLevel (strip), {}).has_value();
    }
    std::vector<float> playing() { return ui::comparisonValues (c.getParams (strip), c.getActiveBank (strip)); }
    float trim() { return c.getComparisonTrimDb (strip, Slot::PresetSwitch); }
};

struct SwitchRun
{
    float periodicity = 0.0f; // the previous sound's last two bars, apart (LU)
    float before = 0.0f;      // output loudness, the bar before the switch (LUFS)
    float early = 0.0f;       // 1-3 s after the switch
    float late = 0.0f;        // after the refinement ended (2 s)
    float trimEarly = 0.0f, trimLate = 0.0f;
    Level::Reading atLoad, atOne, refined;
    juce::String textAtLoad, textAtOne, textRefined;
    double renderMs = 0.0; // wall time from the switch until it was measured on the programme
    float unmatchedEarly() const { return early - trimEarly - before; }
    float unmatchedLate() const { return late - trimLate - before; }
};

/** `from` plays 6 s (three bars), then the list loads `to`; measured until
    2 s after the refinement ended. */
SwitchRun switchRun (const char* from, const char* to, float levelLufs, bool match)
{
    const auto shared = std::make_shared<ui::PresetLoudnessEstimator> (kRate);
    Rig rig (from, levelLufs, match, shared);
    SwitchRun r;
    rig.render (2.0);
    const float first = rig.measure (2.0);
    r.before = rig.measure (2.0);
    r.periodicity = r.before - first;

    rig.load (to);
    const double startMs = juce::Time::getMillisecondCounterHiRes();
    r.atLoad = rig.level->getReading (rig.strip);
    r.textAtLoad = Level::shortText (r.atLoad, false, false);
    // Both sides rendered on the strip's last 3 s of input (a worker thread).
    REQUIRE (rig.waitForProgramme());
    r.renderMs = juce::Time::getMillisecondCounterHiRes() - startMs;
    rig.render (1.0);
    r.atOne = rig.level->getReading (rig.strip);
    r.textAtOne = Level::shortText (r.atOne, false, false);
    r.trimEarly = rig.trim();
    r.early = rig.measure (2.0);
    rig.render (Level::kLiveSettleSeconds + Level::kRefineReadings / static_cast<double> (Level::kPollHz) + 0.1 - 3.0);
    r.refined = rig.level->getReading (rig.strip);
    r.textRefined = Level::shortText (r.refined, false, false);
    r.trimLate = rig.trim();
    r.late = rig.measure (2.0);
    CHECK (! rig.c.getHost().needsReprepare());

    std::cerr << "    " << from << " -> " << to << " at " << levelLufs << " LUFS: unmatched " << r.unmatchedEarly() << " LU at 1-3 s, "
              << r.unmatchedLate() << " LU late; shown \"" << r.textAtLoad << "\" at the load, \"" << r.textAtOne << "\" at 1 s ("
              << r.atOne.changeLu << ", rendered after " << juce::roundToInt (r.renderMs) << " ms), then \"" << r.textRefined << "\" ("
              << r.refined.changeLu << "); trims " << r.trimEarly << " / " << r.trimLate << " dB; heard vs before " << (r.early - r.before)
              << " / " << (r.late - r.before) << " LU; bars before " << r.periodicity << " LU apart\n";
    return r;
}

/** The checks for a switch to a louder preset with matching on. */
void checkLouderMatched (const SwitchRun& r, float atLeastLu)
{
    CHECK (std::abs (r.periodicity) < 0.05f); // the method: whole bars read the same
    CHECK (r.unmatchedLate() > atLeastLu);
    // Shown at 1 s: measured on the programme, within 1 LU of the change on the output.
    CHECK (r.atOne.known);
    CHECK (r.atOne.source == Level::Source::Programme);
    CHECK (r.textAtOne.startsWith ("+"));
    CHECK (r.textAtOne.contains ("turned down"));
    CHECK_NEAR (r.atOne.changeLu, r.unmatchedLate(), 1.0);
    // Matched within 1 LU 1-3 s after the load ...
    CHECK (r.trimEarly < -1.0f);
    CHECK_NEAR (r.early, r.before, 1.0);
    // ... and within 0.5 LU once the meters refined it.
    CHECK (r.refined.source == Level::Source::Live);
    CHECK (r.refined.final);
    CHECK_NEAR (r.refined.changeLu, r.unmatchedLate(), 0.5);
    CHECK_NEAR (r.late, r.before, 0.5);
    CHECK (r.textRefined.startsWith ("+"));
}
} // namespace

// =============================================================================
// The switches the roadmap measured (docs/13 S02), on the synthwave bar
// =============================================================================
TEST_CASE ("App UI: a preset switch shows its level change; a quieter preset is not raised (S02) - -14 LUFS Signature -> Late Night")
{
    const auto r = switchRun ("Flubsound Signature", "Late Night Low Volume", -14.0f, true);
    CHECK (std::abs (r.periodicity) < 0.05f);
    CHECK (r.unmatchedLate() < -5.0f);
    CHECK (r.atOne.known);
    CHECK (r.atOne.source == Level::Source::Programme);
    CHECK (r.textAtOne.startsWith ("-"));
    CHECK (r.textAtOne.contains ("not raised"));
    CHECK_NEAR (r.atOne.changeLu, r.unmatchedLate(), 1.0);
    CHECK (r.refined.source == Level::Source::Live);
    CHECK (r.refined.final);
    CHECK_NEAR (r.refined.changeLu, r.unmatchedLate(), 0.5);
    // Never raised: no trim at any time, so it plays at its own level.
    CHECK (r.trimEarly == 0.0f);
    CHECK (r.trimLate == 0.0f);
}

TEST_CASE ("App UI: with matching on, a louder preset plays at the level before the switch (S02) - -14 LUFS Signature -> Club Loud")
{
    checkLouderMatched (switchRun ("Flubsound Signature", "Club Loud", -14.0f, true), 1.5f);
}

TEST_CASE ("App UI: with matching on, a louder preset plays at the level before the switch (S02) - -24 LUFS Signature -> Club Loud")
{
    checkLouderMatched (switchRun ("Flubsound Signature", "Club Loud", -24.0f, true), 4.0f);
}

TEST_CASE ("App UI: with matching on, a louder preset plays at the level before the switch (S02) - -24 LUFS Signature -> Podcast & Voice")
{
    checkLouderMatched (switchRun ("Flubsound Signature", "Podcast & Voice", -24.0f, true), 4.0f);
}

// =============================================================================
// Every switch path, the readout, the match's rules, the setting
// =============================================================================
namespace
{
/** Every component's bounds under `root` (relative to it), depth first. */
std::vector<juce::Rectangle<int>> allBounds (juce::Component& root)
{
    std::vector<juce::Rectangle<int>> out;
    std::function<void (juce::Component&)> walk = [&] (juce::Component& c)
    {
        for (auto* child : c.getChildren())
        {
            out.push_back (root.getLocalArea (&c, child->getBounds()));
            walk (*child);
        }
    };
    walk (root);
    return out;
}

template <typename T>
T* findChild (juce::Component& root, const std::function<bool (T&)>& match)
{
    for (auto* child : root.getChildren())
    {
        if (auto* t = dynamic_cast<T*> (child); t != nullptr && match (*t))
            return t;
        if (auto* found = findChild<T> (*child, match))
            return found;
    }
    return nullptr;
}

/** The tray menu's item called `text` (searched through the submenus). */
std::function<void()> trayAction (const juce::PopupMenu& menu, const juce::String& text)
{
    for (juce::PopupMenu::MenuItemIterator it (menu, true); it.next();)
        if (it.getItem().text == text && it.getItem().action != nullptr)
            return it.getItem().action;
    return nullptr;
}
} // namespace

TEST_CASE ("App UI: every way of switching a preset shows its level change under the preset box; nothing moves (S02)")
{
    Rig rig ("Flubsound Signature", -24.0f, false, nullptr, true);
    auto& header = *rig.header;
    auto& readout = header.getPresetLevelReadout();
    const auto layout = allBounds (header);
    const auto readoutBounds = readout.getBounds();
    CHECK (! readout.isVisible());
    CHECK (readoutBounds.getWidth() >= 150);
    CHECK (readoutBounds.getY() >= header.getPresetBox().getBottom());
    CHECK (readoutBounds.getBottom() <= header.getHeight());

    uint64_t last = 0;
    int checked = 0;
    const auto expectSwitch = [&] (const char* path)
    {
        const auto r = rig.reading();
        CHECK (r.serial > last);
        last = r.serial;
        CHECK (r.shown);
        CHECK (r.toName == rig.c.getCurrentPresetName (rig.strip));
        CHECK (readout.isVisible());
        CHECK (readout.getFullText().isNotEmpty());
        CHECK (readout.getSentence().contains ("to " + r.toName));
        CHECK (readout.getBounds() == readoutBounds);
        CHECK (allBounds (header) == layout);
        std::cerr << "    " << path << ": \"" << readout.getFullText() << "\"\n";
        ++checked;
    };

    // The list.
    auto& box = header.getPresetBox();
    int clubItem = 0;
    for (int i = 0; i < box.getNumItems(); ++i)
        if (box.getItemText (i) == "Club Loud")
            clubItem = box.getItemId (i);
    REQUIRE (clubItem > 0);
    box.setSelectedId (clubItem, juce::sendNotificationSync);
    CHECK (rig.c.getCurrentPresetName (rig.strip) == "Club Loud");
    expectSwitch ("list");

    // The arrows (a click is delivered as a message).
    for (const char* arrow : { "Next preset", "Previous preset" })
    {
        auto* button = findChild<juce::Button> (header, [arrow] (juce::Button& b) { return b.getTitle() == arrow; });
        REQUIRE (button != nullptr);
        button->triggerClick();
        REQUIRE (waitFor ([&] { return rig.reading().serial > last; }));
        expectSwitch (arrow);
    }

    // A hotkey (on the hotkey strip).
    rig.c.setHotkeyStripName ("Music");
    HotkeyManager hotkeys (rig.c, nullptr);
    hotkeys.perform (HotkeyAction::NextPreset);
    expectSwitch ("hotkey");

    // The tray's preset list.
    TrayIcon::Callbacks callbacks;
    const auto podcast = trayAction (TrayIcon::buildMenu (rig.c, callbacks, [] {}), "Podcast & Voice");
    REQUIRE (podcast != nullptr);
    podcast();
    CHECK (rig.c.getCurrentPresetName (rig.strip) == "Podcast & Voice");
    expectSwitch ("tray");

    // The control socket (`flubsound-cli ctl LoadPreset Music <uuid>`).
    RemoteControl remote (rig.c, hotkeys);
    const auto reply = remote.handle ({ "LoadPreset", "Music", preset (rig.c, "Synthwave").id.toStdString() });
    CHECK (reply.status == flub::cli::ctl::Status::Ok);
    expectSwitch ("ctl LoadPreset");

    // An imported preset (the preset menu's Import..., after its file chooser).
    const auto file = rig.temp.file ("late.flubpreset.json");
    juce::String error;
    REQUIRE (rig.c.getPresetManager().exportPreset (preset (rig.c, "Late Night Low Volume"), file, error));
    REQUIRE (file.loadFileAsString().contains ("flubsound-preset"));
    header.importPresetFrom (file);
    CHECK (rig.c.getCurrentPresetName (rig.strip).startsWith ("Late Night Low Volume"));
    expectSwitch ("import");
    const auto beforeBrowser = rig.c.getCurrentPresetName (rig.strip);
    // (Measured first: quicker steps than that are measured from the sound before the first.)
    REQUIRE (waitFor ([&] { return rig.reading().known; }));

    // The browser: a preview is not a switch; its Load is one, from the sound before the browser opened.
    header.showPresetBrowser();
    auto* browser = header.getPresetBrowser();
    REQUIRE (browser != nullptr);
    REQUIRE (browser->selectPreset (preset (rig.c, "Bass Head").id));
    rig.level->poll();
    CHECK (rig.reading().serial == last);
    REQUIRE (browser->selectPreset (preset (rig.c, "Club Loud").id));
    rig.level->poll();
    CHECK (rig.reading().serial == last);
    CHECK (browser->loadSelected());
    expectSwitch ("browser Load");
    CHECK (rig.reading().fromName == beforeBrowser);
    CHECK (rig.reading().toName == "Club Loud");
    CHECK (checked == 8);
}

TEST_CASE ("App UI: the level readout is static text with the whole sentence, announced once per switch; the held match follows it (S02)")
{
    Rig rig ("Flubsound Signature", -24.0f, true, nullptr, true);
    auto& readout = rig.header->getPresetLevelReadout();
    const auto layout = allBounds (*rig.header);
    rig.render (3.2);
    rig.load ("Club Loud");
    // At once: measuring (nothing estimated ahead in 3 s here), not announced.
    CHECK (readout.isVisible());
    CHECK (readout.getFullText().startsWith ("level change: measuring"));
    CHECK (rig.announced.isEmpty());
    REQUIRE (rig.waitForProgramme());
    REQUIRE (rig.announced.size() == 1);
    const auto r = rig.reading();
    CHECK (r.trimDb < -5.0f);
    CHECK (readout.getFullText() == "+" + juce::String (r.changeLu, 1) + " LU vs Flubsound Signature" + juce::String (juce::CharPointer_UTF8 (" \xc2\xb7 "))
                                        + "turned down " + juce::String (-r.trimDb, 1) + " dB");
    CHECK (rig.announced[0] == readout.getSentence());
    CHECK (readout.getSentence().contains ("Club Loud is " + juce::String (r.changeLu, 1) + " LU louder than Flubsound Signature"));
    CHECK (readout.getSentence().contains ("Turned down"));
    CHECK (readout.getTooltip() == readout.getSentence());
    CHECK (readout.getTitle() == readout.getSentence()); // what a screen reader reads (static text: a window is needed to check the role)
    CHECK (readout.isAccessible());
    // The full text fits the header's band; a narrow one draws the compact text.
    CHECK (readout.getDrawnText() == readout.getFullText());
    CHECK (readout.getCompactText() == "+" + juce::String (r.changeLu, 1) + " LU" + juce::String (juce::CharPointer_UTF8 (" \xc2\xb7 "))
                                           + juce::String (r.trimDb, 1) + " dB");

    // The rest of the readout's time: no second announcement, nothing moves.
    rig.render (Level::kShowSeconds - 0.5);
    CHECK (rig.announced.size() == 1);
    CHECK (readout.isVisible());
    CHECK (! readout.isFaint());
    rig.render (1.0);
    // Then the held match, faint.
    CHECK (readout.isVisible());
    CHECK (readout.isFaint());
    CHECK (readout.getFullText().startsWith ("level matched -"));
    CHECK (readout.getSentence().contains ("Play at its own level"));
    CHECK (rig.announced.size() == 1);
    CHECK (allBounds (*rig.header) == layout);
    // The match released: nothing to show.
    rig.level->releaseMatch (rig.strip);
    CHECK (! readout.isVisible());
    CHECK (allBounds (*rig.header) == layout);
}

TEST_CASE ("App UI: a preset switch's match holds through edits and ends with Play at its own level or the setting off (S02)")
{
    Rig rig ("Flubsound Signature", -24.0f, true, nullptr, true);
    rig.render (Level::kLiveSettleSeconds + 1.1); // the meters read Signature from 3.5 s on
    rig.load ("Club Loud");
    REQUIRE (rig.waitForProgramme());
    CHECK (rig.trim() < -5.0f);
    CHECK (rig.reading().matching);
    // Play at its own level: released; the meters' refinement does not bring it back.
    rig.level->releaseMatch (rig.strip);
    CHECK (rig.trim() == 0.0f);
    rig.render (Level::kLiveSettleSeconds + 1.1);
    CHECK (rig.reading().source == Level::Source::Live);
    CHECK (rig.trim() == 0.0f);
    CHECK (! rig.reading().matching);

    // Quieter first (back: the meters' readings, not raised), then louder again: matched.
    rig.load ("Flubsound Signature");
    REQUIRE (rig.waitForMeasured());
    CHECK (rig.trim() == 0.0f);
    CHECK (Level::shortText (rig.reading(), false, false).contains ("not raised"));
    rig.load ("Club Loud");
    REQUIRE (rig.waitForProgramme());
    const float matched = rig.trim();
    CHECK (matched < -5.0f);

    // An edit (Boost) is heard at its own loudness: the match holds.
    rig.c.setBoost (0.8f, rig.strip);
    rig.render (0.5);
    CHECK (rig.trim() == matched);
    CHECK (rig.level->getHeldTrimDb (rig.strip) == matched);

    // The setting off releases it at once (the poll follows Settings).
    rig.c.getSettings().setPresetSwitchMatched (false);
    rig.render (0.2);
    CHECK (rig.trim() == 0.0f);
    CHECK (! rig.reading().matching);
    CHECK (! Level::shortText (rig.reading(), false, false).contains ("turned down"));
    // On again: from the next switch (this one stays unmatched).
    rig.c.getSettings().setPresetSwitchMatched (true);
    rig.render (0.2);
    CHECK (rig.trim() == 0.0f);
}

namespace
{
/** Signature, then Club Loud matched to it (-24 LUFS, matching on). */
struct MatchedClubLoud
{
    Rig rig { "Flubsound Signature", -24.0f, true, nullptr, true };
    float clubTrim = 0.0f;
    MatchedClubLoud()
    {
        rig.render (3.2);
        rig.load ("Club Loud");
        REQUIRE (rig.waitForProgramme());
        clubTrim = rig.trim();
        CHECK (clubTrim < -5.0f);
    }
};
} // namespace

TEST_CASE ("App UI: quick preset steps keep the level heard before them; an A/B switch and a layout change end the match (S02) - quick steps")
{
    MatchedClubLoud m;
    auto& rig = m.rig;
    // Two steps faster than a render: measured from Club Loud as heard (matched to Signature).
    rig.load ("Late Night Low Volume");
    rig.load ("Podcast & Voice");
    CHECK (rig.reading().fromName == "Club Loud");
    REQUIRE (rig.waitForProgramme());
    const auto r = rig.reading();
    CHECK (r.previousTrimDb == m.clubTrim);
    CHECK_NEAR (rig.trim(), Level::matchTrimDb (m.clubTrim, r.changeLu), 0.001);
    // Signature -> Podcast & Voice at -24 LUFS is +7.3 LU (the case above): Podcast plays at Signature's level.
    CHECK_NEAR (rig.trim(), -7.3, 1.0);
    std::cerr << "    quick steps: Club Loud trimmed " << m.clubTrim << " dB, then Podcast & Voice " << r.changeLu << " LU over it, trimmed "
              << rig.trim() << " dB\n";
}

TEST_CASE ("App UI: quick preset steps keep the level heard before them; an A/B switch and a layout change end the match (S02) - an A/B switch")
{
    MatchedClubLoud m;
    auto& rig = m.rig;
    // An A/B switch to a different sound: the header's A/B takes over.
    auto& store = rig.c.getParams (rig.strip);
    store.copyBank (Bank::A, Bank::B);
    store.set (Bank::B, BoostIntensity, 0.9f);
    rig.c.setActiveBank (Bank::B, rig.strip);
    CHECK (rig.trim() == 0.0f);
    CHECK (! rig.reading().shown);
    rig.c.setActiveBank (Bank::A, rig.strip);
    rig.render (0.3);
    CHECK (rig.trim() == 0.0f);
}

TEST_CASE ("App UI: quick preset steps keep the level heard before them; an A/B switch and a layout change end the match (S02) - a layout change")
{
    MatchedClubLoud m;
    auto& rig = m.rig;
    // A strip layout change clears the trims and starts over.
    flub::StripConfig music, game;
    music.name = "Music";
    music.inputChannels = 2;
    game.name = "Game";
    game.inputChannels = 2;
    rig.c.setStripLayout ({ music, game });
    rig.render (0.3);
    CHECK (rig.c.getComparisonTrimDb (rig.strip, Slot::PresetSwitch) == 0.0f);
    CHECK (rig.level->getHeldTrimDb (rig.strip) == 0.0f);
    CHECK (rig.reading().serial == 0);
}

TEST_CASE ("App UI: switching back is shown from the meters at once, the next preset is estimated ahead; matching off leaves the level alone (S02) - the next preset")
{
    const auto shared = std::make_shared<ui::PresetLoudnessEstimator> (kRate);
    Rig rig ("Flubsound Signature", -24.0f, false, shared);
    rig.render (3.2); // the input's level is known
    // The arrows' next preset, as a load writes it, is estimated ahead.
    const auto& list = rig.c.getPresetManager().getPresets();
    const auto current = rig.c.getCurrentPresetId (rig.strip);
    size_t index = 0;
    for (size_t i = 0; i < list.size(); ++i)
        if (list[i].id == current)
            index = i;
    const auto& next = list[(index + 1) % list.size()];
    flub::preset::Preset values;
    juce::String error;
    REQUIRE (rig.c.getPresetManager().readPreset (next, values, error));
    auto expected = rig.playing();
    for (int i = 0; i < kNumParams; ++i)
        if (! flub::preset::isAppState (i))
            expected[static_cast<size_t> (i)] = values.values[static_cast<size_t> (i)];
    REQUIRE (waitFor ([&] { return rig.estimated (expected); }));

    REQUIRE (rig.c.nextPreset (rig.strip));
    const auto atLoad = rig.reading();
    CHECK (atLoad.toName == next.name);
    CHECK (atLoad.source == Level::Source::Estimate);
    CHECK (atLoad.improving); // its measurement on the programme is on its way
    CHECK (Level::shortText (atLoad, false, false).startsWith ("about "));
    CHECK (Level::describe (atLoad).contains ("estimated on reference music"));
    CHECK (Level::describe (atLoad).contains ("Not loudness matched"));
    REQUIRE (rig.waitForProgramme());
    std::cerr << "    Signature -> " << next.name << ": estimated " << atLoad.changeLu << " LU, measured on the programme "
              << rig.reading().changeLu << " LU\n";
    CHECK (rig.trim() == 0.0f);
}

TEST_CASE ("App UI: switching back is shown from the meters at once, the next preset is estimated ahead; matching off leaves the level alone (S02) - switching back")
{
    Rig rig ("Flubsound Signature", -24.0f, false, nullptr);
    rig.render (Level::kLiveSettleSeconds + 1.1); // the meters read Signature from 3.5 s on
    rig.load ("Club Loud");
    // The meters refine the change from about kRefineFromSeconds after the switch until about kRefineUntilSeconds.
    rig.render (Level::kRefineFromSeconds - 0.15);
    CHECK (rig.reading().source != Level::Source::Live);
    rig.render (0.3);
    CHECK (rig.reading().source == Level::Source::Live);
    CHECK (! rig.reading().final);
    rig.render (Level::kRefineUntilSeconds - Level::kRefineFromSeconds);
    const auto refined = rig.reading();
    CHECK (refined.source == Level::Source::Live);
    CHECK (refined.final);
    CHECK (rig.trim() == 0.0f);

    // Back to Signature: both sides read by the meters a moment ago, shown at once.
    rig.load ("Flubsound Signature");
    const auto back = rig.reading();
    CHECK (back.known);
    CHECK (back.source == Level::Source::Live);
    CHECK_NEAR (back.changeLu, -refined.changeLu, 0.3);
    CHECK (Level::shortText (back, false, false).startsWith ("-"));
    CHECK (Level::describe (back).contains ("measured by the strip's meters"));
    CHECK (rig.trim() == 0.0f);
    std::cerr << "    Signature -> Club Loud: " << refined.changeLu << " LU from the meters; back " << back.changeLu << " LU at once\n";
}

TEST_CASE ("App UI: an edit and a save are no preset switch; the next switch names the sound as saved (S02)")
{
    Rig rig ("Flubsound Signature", -24.0f, false, nullptr);
    rig.c.setBoost (0.8f, rig.strip);
    rig.render (0.2); // the poll notices the edit
    CHECK (rig.reading().serial == 0);
    juce::String error;
    REQUIRE (rig.c.saveUserPreset ("My Signature", "User", "", rig.strip, error).isNotEmpty());
    CHECK (rig.c.getCurrentPresetName (rig.strip) == "My Signature");
    CHECK (rig.reading().serial == 0);
    rig.load ("Club Loud");
    const auto r = rig.reading();
    CHECK (r.serial == 1);
    CHECK (r.fromName == "My Signature"); // not "Flubsound Signature (edited)"
    CHECK (r.toName == "Club Loud");
}

TEST_CASE ("App UI: Match loudness on preset switch is off by default and set in Settings > Processing (S02)")
{
    const flubapptest::TempFolder temp;
    EngineController c (headlessOptions (temp));
    CHECK (! c.getSettings().getPresetSwitchMatched());
    ui::HeaderBar header (c);
    header.setSize (1280, 56);
    CHECK (! header.getPresetSwitchLevel().isMatching());

    ui::HotkeyHooks hooks;
    hooks.isSupported = [] { return false; };
    hooks.getFailures = [] { return juce::StringArray(); };
    ui::SettingsDialog settings (c, hooks, [] (ui::MeterPalette) {}, ui::MeterPalette::Standard);
    settings.setSize (ui::SettingsDialog::kMinWidth, ui::SettingsDialog::kMinHeight);
    settings.showPage (ui::SettingsDialog::Page::Processing);
    auto* toggle = findChild<juce::ToggleButton> (settings, [] (juce::ToggleButton& b) { return b.getButtonText() == "Match loudness on preset switch"; });
    REQUIRE (toggle != nullptr);
    CHECK (toggle->getTitle() == "Match loudness on preset switch");
    CHECK (! toggle->getToggleState());
    toggle->triggerClick();
    REQUIRE (waitFor ([&] { return c.getSettings().getPresetSwitchMatched(); }));
    header.getPresetSwitchLevel().poll();
    CHECK (header.getPresetSwitchLevel().isMatching());
    // The preset menu's item writes the same setting.
    header.getPresetSwitchLevel().setMatching (false);
    CHECK (! c.getSettings().getPresetSwitchMatched());
}
