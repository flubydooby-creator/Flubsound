// Flubsound Pro - the level change of a preset switch, and its optional
// loudness match (docs/13 S02).
//
// Every way of switching a strip's preset - the header's < > arrows and list,
// the preset browser's Load, hotkeys, the tray, the control socket (`ctl
// LoadPreset`), an imported preset, an automatic profile, Reset strip -
// writes the preset into the strip's active bank and broadcasts
// Change::Preset. PresetSwitchLevel recognises a switch from the sound
// itself: on Change::Preset the active bank holds other values than the
// sound it tracked (a save, a rename or a re-load of an unmodified preset
// changes nothing and is no switch; a knob, Boost or mode change found by the
// poll is an edit, not a switch). A preset browser preview is the browser's
// own comparison: while one plays, the tracked sound stays the one from
// before it, so the browser's Load is measured against the sound you had
// before you opened the browser.
//
// The level change is the new sound's chain gain minus the previous sound's
// (LU, + = louder), from the best source there is (Reading::Source):
//   * Live: the strip's own meters. While a sound plays unchanged (from
//     kLiveSettleSeconds on), every poll reads its gain: the chain's
//     short-term output loudness minus the short-term loudness of the
//     strip's input as it arrives (AudioEngineHost::setStripInputTap, the
//     same 3 s window, before the input gain and Auto Level); the mean of the
//     last kLiveWindowReadings. Used at the switch when the new sound was
//     itself read on this strip within kLiveReuseSeconds (switching back and
//     forth), and from kLiveSettleSeconds after the switch, once the new
//     sound has kMinLiveReadings readings, on every poll until it has
//     kRefineReadings, then frozen.
//   * Programme: at the switch, both sides rendered (offline, on a worker
//     thread, about 0.1-0.2 s each) on the last kSnapshotSeconds of the
//     strip's own input, the programme being played (stereo strips).
//   * Estimate: PresetLoudnessEstimator, both sides rendered on its reference
//     music at the strip's input level (cached). While programme arrives
//     (its level read from the input tap), the sound playing and the presets
//     before and after it in the list are estimated ahead once the sound has
//     played kRequestAfterSeconds unchanged, so the arrows and the previous /
//     next hotkeys find theirs at once. The reference music is not the programme: on a limited synthwave
//     master the estimate was up to 2.5 LU off (docs/13 S02), so the
//     Programme render replaces it as soon as it arrives.
// Live and Programme are shown as "-10.4 LU", an Estimate as "about -10 LU".
// The header shows it under the preset box for kShowSeconds
// (PresetLevelReadout below) and, while a match holds, "level matched
// -6.6 dB" after that.
//
// Matching (AppSettings compare.presetSwitch, Settings > Processing and the
// preset menu, off by default: a leveller such as Late Night is meant to
// play quieter): a new sound that is louder than the level heard just before
// the switch is turned down to it; a quieter one plays at its own level
// (never raised: the rule of every comparison here). The trim is
// EngineController's PresetSwitch comparison slot (a gain in the mix after
// the chain, smoothed over 20 ms by the MixEngine, so it is click-free and
// the maximizer's loudness target never sees it): matchTrimDb (the trims
// heard on the previous sound, the change), applied as soon as the change is
// known and followed by every better reading. Steps through presets faster
// than their programme render (about 0.3 s; at most kQuickStepSeconds
// apart) are measured against the sound before the first of them. The match holds until the next switch (matched
// in turn to the level heard then: after a quieter preset, the presets that
// follow are matched to that quieter level), an A/B switch to a different
// sound (the header's A/B takes over with its own match), the preset menu's
// "Play at its own level", the setting switched off, or a strip layout
// change. Edits (Boost, macros, the strip fader) keep it, so an edit is
// heard at its own loudness and nothing jumps. It is per session: after a
// restart a preset plays at its own level.
//
// Message thread only (the renders run on a worker thread of this class).
// One per EngineController: it owns the strips' input taps (the HeaderBar's).
#pragma once

#include "Comparison.h"

#include "flub/analysis/LoudnessMeter.h"
#include "flub/analysis/StreamTap.h"

#include <juce_gui_basics/juce_gui_basics.h>

#include <array>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <vector>

namespace flub::app::ui
{
class PresetSwitchLevel final : private juce::Timer, private EngineController::Listener
{
public:
    static constexpr double kLiveSettleSeconds = BankComparison::kLiveSettleSeconds; // the 3 s short-term window, plus margin
    static constexpr double kShowSeconds = 6.0;
    static constexpr double kRequestAfterSeconds = 1.0;
    /** A sound's live reading is used for a switch back to it this long after it last played. */
    static constexpr double kLiveReuseSeconds = 60.0;
    static constexpr float kLiveLevelToleranceLu = BankComparison::kLiveLevelToleranceLu;
    /** The estimates' input level follows the programme's mean level in steps of at least this (LU). */
    static constexpr float kLevelStepLu = 1.0f;
    static constexpr int kPollHz = 10;
    static constexpr int kLiveWindowReadings = 100; // 10 s of polls
    /** The meters take over from this many readings of the new sound (1 s of polls)... */
    static constexpr int kMinLiveReadings = 10;
    /** ...and the refinement ends (the change is frozen) once it has this many. */
    static constexpr int kRefineReadings = 30;
    /** So the meters refine a switch from about this long after it (its first readings come at kLiveSettleSeconds)... */
    static constexpr double kRefineFromSeconds = kLiveSettleSeconds + (kMinLiveReadings - 1) / static_cast<double> (kPollHz);
    /** ...until about this long after it. */
    static constexpr double kRefineUntilSeconds = kLiveSettleSeconds + (kRefineReadings - 1) / static_cast<double> (kPollHz);
    static constexpr size_t kRememberedSounds = 16; // per strip
    /** The programme a switch is rendered on: the strip's last seconds of input. */
    static constexpr double kSnapshotSeconds = PresetLoudnessEstimator::kProgrammeSeconds;
    /** The input tap's ring (the message thread may stall this long without a gap). */
    static constexpr double kTapSeconds = 2.0;
    /** A switch while the last one, at most this long ago, is still being measured: the reference passes on. */
    static constexpr double kQuickStepSeconds = 2.0;
    /** No input for this long: the strip's programme has stopped (its readings start over). */
    static constexpr double kInputPauseSeconds = 0.5;

    PresetSwitchLevel (EngineController& controller, EstimatorProvider estimator);
    ~PresetSwitchLevel() override;

    /** compare.presetSwitch (written to AppSettings). Off releases every
        switch trim at once; on matches from the next switch. The poll
        follows the setting too, so Settings > Processing only writes it. */
    void setMatching (bool shouldMatch);
    bool isMatching() const noexcept { return matching; }
    /** The preset menu's "Play at its own level": ends the strip's match. */
    void releaseMatch (int strip);

    /** The seconds clock (default: wall time); tests pass rendered time.
        Starts the tracking over (the sounds playing now become the
        references); call it right after construction. */
    void setClock (std::function<double()> clock);

    /** One poll: drains the input taps, notices edits and A/B switches,
        reads the meters, refines, estimates ahead, ends the readout. The
        timer calls it at kPollHz; tests call it directly. */
    void poll();

    /** The trim a switch applies: the new sound plays at the level heard
        before it (the trims heard on the previous sound less the change)
        when it is louder, at its own level when it is quieter (never
        raised): min (0, previousTrimDb - changeLu), at least
        -kMaxComparisonTrimDb; 0 for a non-finite change. */
    static float matchTrimDb (float previousTrimDb, float changeLu) noexcept;

    enum class Source
    {
        None,      // not known (yet)
        Estimate,  // the reference music (about)
        Programme, // rendered on the strip's own last seconds of input
        Live       // the strip's meters on what is playing
    };

    struct Reading
    {
        bool shown = false;          // a switch within kShowSeconds (not ended by an A/B switch)
        bool known = false;          // its level change is known
        Source source = Source::None;
        bool final = false;          // Live and no longer refined
        bool pending = false;        // not known yet, being measured
        bool improving = false;      // known from the estimate, its measurement on the programme on its way
        bool matching = false;       // matching was on for this switch (and still is)
        float changeLu = 0.0f;       // the new sound's level minus the previous one's (LU)
        float trimDb = 0.0f;         // the switch trim the strip carries for it (<= 0)
        float previousTrimDb = 0.0f; // the comparison trims heard on the previous sound
        float levelLufs = 0.0f;      // the programme level the estimates were made at
        juce::String fromName, toName, stripName;
        uint64_t serial = 0; // counts the switches on every strip; 0 = none yet
        double secondsAgo = 0.0;
        int strip = -1;
        /** Measured on what is playing (Programme or Live): shown with one decimal. */
        bool measured() const noexcept { return source == Source::Programme || source == Source::Live; }
    };
    /** The latest switch on `strip` (serial 0: none since the tracking began). */
    Reading getReading (int strip) const;
    /** The most recent switch still shown on any strip (strip -1: none). */
    Reading getLatestShownReading() const;
    /** The switch trim the strip carries now (dB <= 0). */
    float getHeldTrimDb (int strip) const;
    /** The programme level the strip's estimates are made at (LUFS). */
    float getEstimateLevel (int strip) const;
    /** The short-term loudness of the strip's input as it arrives (LUFS), when
        its tap has a full window of it. */
    std::optional<float> getInputLevel (int strip) const;

    /** The readout: "about +7 LU vs Signature", "+6.6 LU vs Signature .
        turned down 6.6 dB", "-10.4 LU vs Signature . not raised" (middle
        dots), "level change: measuring...". `compact` leaves the previous
        preset's name out and shortens the rest; `withStripName` puts
        "Game: " first. */
    static juce::String shortText (const Reading& reading, bool withStripName, bool compact);
    /** The whole sentence (tooltip, screen reader). */
    static juce::String describe (const Reading& reading);
    /** After the readout, while a match holds: "level matched -6.6 dB" ("" without one). */
    static juce::String holdText (float trimDb);
    static juce::String describeHold (float trimDb, const juce::String& presetName);

    /** After anything a readout shows changed (a switch, an estimate, a
        render, the refinement, the end of the readout, a released trim). */
    std::function<void()> onChanged;

private:
    class Renderer;
    struct Rendered
    {
        int strip = 0;
        uint64_t serial = 0;
        std::optional<float> from, to;
    };

    /** Readings taken while a sound played unchanged: the last kLiveWindowReadings. */
    struct Live
    {
        std::array<float, kLiveWindowReadings> gain {}, level {};
        int count = 0, next = 0;
        void clear() noexcept { count = next = 0; }
        void add (float gainLu, float levelLufs) noexcept;
        bool valid() const noexcept { return count > 0; }
        float meanGain() const noexcept;
        float meanLevel() const noexcept;
    };
    struct Sound
    {
        std::vector<float> values;
        uint64_t key = 0;
        juce::String name;
        double since = 0.0;       // unchanged since
        Live live;                // its gain on the programme
        float heardTrimDb = 0.0f; // the Banks + PresetSwitch trims heard on it
    };
    /** A sound's readings, kept after it stopped playing (switching back). */
    struct Remembered
    {
        uint64_t key = 0;
        Live live;
        double at = 0.0; // when it stopped playing
    };
    struct Switch
    {
        uint64_t serial = 0;
        double at = 0.0;
        juce::String fromName, toName;
        std::vector<float> fromValues, toValues;
        uint64_t toKey = 0;
        Live fromLive;
        float fromTrimDb = 0.0f, levelLufs = 0.0f;
        Source source = Source::None;
        bool known = false, estimatePending = false, programmePending = false, refined = false, matching = false, ended = false, shown = false;
        float changeLu = 0.0f, trimDb = 0.0f;
        float banksAtApply = 0.0f; // the A/B's trim when the match was last applied
    };
    /** The strip's input as it arrives: its tap, its short-term loudness and
        its last kSnapshotSeconds (circular). */
    struct Input
    {
        flub::StreamTap tap;
        flub::LoudnessMeter meter;
        std::vector<float> left, right;
        int writeIndex = 0;
        int64_t contiguous = 0;     // frames since the last gap or pause
        int64_t nextFrame = 0;      // the stream position expected next
        double lastFrameAt = -1.0e9; // the clock when frames last arrived
        double rate = 0.0;
        bool registered = false;
    };
    struct StripState
    {
        bool known = false;
        flub::param::Bank bank = flub::param::Bank::A;
        Sound sound;
        Switch sw;
        float appliedDb = 0.0f; // the PresetSwitch slot as this class last set it
        Live levels;            // the programme's level (the estimates' input level)
        float estimateLevel = PresetLoudnessEstimator::kDefaultLevelLufs;
        bool levelKnown = false;
        bool levelFromInput = false; // the level is the input tap's (else the chain's, until the tap has 3 s)
        double programmeAt = -1.0e9; // the last poll that read a programme level
        uint64_t requestedFor = 0;   // the sound and level the ahead estimates were requested for
        std::vector<Remembered> remembered;
    };

    void timerCallback() override { poll(); }
    void engineControllerChanged (EngineController::Change change) override;
    /** Edits, A/B switches and (`presetBroadcast`: a Change::Preset is
        being broadcast) preset switches of one strip. True when a readout
        changed. */
    bool scanStrip (int strip, bool presetBroadcast, double t);
    /** The playing sound is replaced: its readings are remembered. */
    void startSound (StripState& st, int strip, std::vector<float> values, uint64_t key, double t);
    void switched (int strip, std::vector<float> values, uint64_t key, double t);
    /** The change from the reference estimates; applies the match. True when it changed. */
    bool evaluate (int strip);
    void rendered (const Rendered& result);
    bool refine (int strip, double t);
    void applyTrim (int strip);
    /** The strip's switch trim back to 0 dB; true when it was not. */
    bool release (int strip);
    void releaseAll();
    void noteHeard (int strip);
    void requestAhead (int strip);
    std::vector<float> valuesOfPreset (const PresetInfo& preset, const std::vector<float>& base);
    std::shared_ptr<PresetLoudnessEstimator> estimator();
    PresetLoudnessEstimator::Variant variantOf (int strip) const;
    juce::String soundName (int strip);
    double now() const;
    void changed();

    // The strips' input taps (one per strip index, registered while it exists).
    void updateInputs();
    void closeInputs();
    void drainInput (int strip, double t);
    /** The last kSnapshotSeconds of the strip's input, when it has them (stereo strips). */
    std::optional<flub::io::AudioFileData> snapshot (int strip, double t) const;

    EngineController& controller;
    EstimatorProvider estimatorProvider;
    std::shared_ptr<PresetLoudnessEstimator> listened;
    int listenerToken = 0;
    std::function<double()> clock;
    std::array<StripState, AudioEngineHost::kMaxStrips> strips {};
    std::array<std::unique_ptr<Input>, AudioEngineHost::kMaxStrips> inputs;
    std::unique_ptr<Renderer> renderer;
    std::map<juce::String, std::vector<float>> presetValues; // preset id -> its values (kNumParams); cleared on Change::Preset
    bool matching = false;
    uint32_t generation = 0;
    int numStrips = 0;
    uint64_t serial = 0;

    JUCE_DECLARE_NON_COPYABLE (PresetSwitchLevel)
};

// =============================================================================
/** The header's line under the preset box: the level change of the latest
    switch (PresetSwitchLevel::shortText, the strip name first when another
    strip switched), then the held match. Fixed bounds (the owner lays it out
    once; showing or changing the text never moves anything); hidden while
    empty. A screen reader reads it as static text (its title is the whole
    sentence) and hears a new reading announced (onAnnounce). */
class PresetLevelReadout final : public juce::Component, public juce::SettableTooltipClient
{
public:
    PresetLevelReadout();

    /** `full` is drawn when it fits, else `compact`; `sentence` is the tooltip
        and the accessible title; `faint` for the held match. `announce`: a
        new reading a screen reader should hear. */
    void show (const juce::String& full, const juce::String& compact, const juce::String& sentence, bool faint, bool announce);
    void clear();

    const juce::String& getFullText() const noexcept { return full; }
    const juce::String& getCompactText() const noexcept { return compact; }
    const juce::String& getSentence() const noexcept { return sentence; }
    bool isFaint() const noexcept { return faint; }
    /** The text paint() draws at the current width. */
    juce::String getDrawnText() const;

    /** Posts an announcement (default: juce::AccessibilityHandler::postAnnouncement). */
    std::function<void (const juce::String&)> onAnnounce;

    void paint (juce::Graphics& g) override;

private:
    std::unique_ptr<juce::AccessibilityHandler> createAccessibilityHandler() override;
    juce::Font textFont() const;
    juce::String full, compact, sentence;
    bool faint = false;
};
} // namespace flub::app::ui
