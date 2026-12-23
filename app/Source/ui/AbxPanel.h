// Flubsound Pro - the listening tests, over the whole window (docs/13 S14,
// docs/11 E37): the blind A/B/X test of a strip's two settings banks and the
// blind rating of two to six presets.
//
//   +--------------------------------------------------------------+
//   | Blind test - Music strip          [A / B / X] [Rate presets] |
//   | what it does (two or three lines)                            |
//   |                                                              |
//   |   set-up:  LOOP 10 / 15 / 20 s, TRIALS 10 / 16 / 20 / 25     |
//   |            what the number of trials can show                |
//   |   busy:    recording, then preparing (a bar)                 |
//   |   A/B/X:   [ A ] [ B ] [ X ]   [X is A] [X is B]   [Next]    |
//   |   rating:  [1] ----o----  40   (a row per sound)             |
//   |   result:  the sentence(s); for a rating the scores by name  |
//   |                                                              |
//   | status line (fixed height)                                   |
//   |                              [Copy result] [Start] [Close]   |
//   +--------------------------------------------------------------+
//
// Nothing is recorded until Start: then ListeningBench records the loop from
// the strip's own input, renders each side with its own settings, matches
// them and plays them in the strip's place; the live sound is back when the
// test ends, however it ends. The panel covers the header, whose A/B buttons
// and trim lines are about the live strip. Runs are saved in the Listening
// folder (ListeningRecord); a run that was stopped after an answer is saved
// as incomplete.
//
// Keys. A/B/X: A, B, X play; 1 / 2 answer "X is A" / "X is B" (may be
// changed); Enter or N takes the answer. Rating: 1-7 play a sound; the arrow
// keys move its rating (up / down by 5, left / right by 1); Enter shows the
// result once every sound is rated. Set-up: Enter starts. Escape closes.
// Trials and results are announced to screen readers; nothing that a screen
// reader says or the buttons show depends on what X is.
#pragma once

#include "BlindTest.h"
#include "Widgets.h"
#include "engine/ListeningBench.h"

#include <juce_gui_basics/juce_gui_basics.h>

#include <functional>
#include <memory>
#include <optional>
#include <vector>

namespace flub::app::ui
{
class AbxPanel final : public juce::Component, private juce::Timer
{
public:
    enum class Mode
    {
        Abx,
        Rating
    };
    enum class Page
    {
        SetUp,
        Busy,   // recording, preparing
        Running,
        Result
    };
    static constexpr double kLoopChoices[] = { 10.0, 15.0, 20.0 };

    AbxPanel (EngineController& controller, int strip, int64_t seed = juce::Random::getSystemRandom().nextInt64());
    ~AbxPanel() override;

    std::function<void()> onClose;

    Mode getMode() const noexcept { return mode; }
    Page getPage() const noexcept { return page; }
    /** The set-up page of the other test (ignored while one runs). */
    void setMode (Mode newMode);
    void setTrials (int trials);
    int getTrials() const noexcept { return trials; }
    void setLoopSeconds (double seconds);
    /** Rating: the presets to compare (2..6), in list order. */
    void setChosenPresets (const juce::StringArray& ids);
    juce::StringArray getChosenPresets() const { return chosen; }
    /** Records and prepares; the status line says why when it cannot. */
    void start();
    /** Moves the bench on (the panel's 20 Hz timer; tests call it). */
    void tick();

    ListeningBench& getBench() noexcept { return bench; }
    /** The running or finished test; nullptr before the first. */
    AbxTest* getTest() noexcept { return test.get(); }
    RatingTest* getRating() noexcept { return rating.get(); }
    /** The last run and the file it was saved in (File(): not saved). */
    const std::optional<ListeningRecord>& getRecord() const noexcept { return record; }
    juce::File getSavedFile() const { return savedFile; }

    juce::Button& getPlayButton (AbxTest::Choice choice) noexcept;
    juce::Button& getAnswerButton (bool xIsA) noexcept { return xIsA ? answerA : answerB; }
    juce::Button& getNextButton() noexcept { return nextButton; }
    juce::Button& getStartButton() noexcept { return startButton; }
    juce::Button& getCopyButton() noexcept { return copyButton; }
    juce::Button& getCloseButton() noexcept { return closeButton; }
    juce::Button& getSoundButton (int position) noexcept { return rows[static_cast<size_t> (position)]->play; }
    juce::Slider& getRatingSlider (int position) noexcept { return rows[static_cast<size_t> (position)]->slider; }
    juce::ListBox& getPresetList() noexcept { return list; }
    juce::String getStatusText() const { return status.getText(); }

    /** Tests: what is announced to a screen reader, and what Copy copies. */
    std::function<void (const juce::String&)> announce;
    std::function<void (const juce::String&)> copyText;
    /** Tests: whether the panel can be seen (a running test ends when the
        window is hidden or minimised). */
    std::function<bool()> onScreen;

    void paint (juce::Graphics& g) override;
    void resized() override;
    bool keyPressed (const juce::KeyPress& key) override;
    void parentSizeChanged() override;
    void mouseDown (const juce::MouseEvent& e) override;

    /** The card for a window of `area`. */
    static juce::Rectangle<int> cardBounds (juce::Rectangle<int> area);

private:
    class PresetModel;
    struct RatingRow
    {
        juce::TextButton play;
        juce::Slider slider;
    };

    void timerCallback() override { tick(); }
    void showPage (Page next);
    void refresh();
    void setStatus (const juce::String& text, bool warning = false);
    void close();
    bool collectSides (std::vector<LoopSide>& sides, juce::String& error);
    void beginRun();
    void finishRun();   // the result page
    void keepRecord();  // the run so far into `record` and the Listening folder
    void play (AbxTest::Choice choice);
    void mark (bool xIsA);
    void next();
    void playSound (int position);
    void rate (int position, int value);
    void toggleChosen (int row);
    juce::String introText() const;
    juce::String chosenText() const;

    EngineController& controller;
    const int strip;
    juce::Random random;
    ListeningBench bench;
    Mode mode = Mode::Abx;
    Page page = Page::SetUp;
    int trials = AbxTest::kDefaultTrials;
    double loopSeconds = ListeningBench::kDefaultLoopSeconds;
    juce::StringArray chosen;

    std::unique_ptr<AbxTest> test;
    std::unique_ptr<RatingTest> rating;
    AbxTest::Choice playing = AbxTest::Choice::A;
    int soundPlaying = -1;
    std::optional<ListeningRecord> record;
    juce::File savedFile;
    juce::String saveError;
    bool statusWarning = false, wasOnScreen = false;

    juce::TextButton abxTab { "A / B / X" }, ratingTab { "Rate presets" };
    std::vector<std::unique_ptr<juce::TextButton>> loopChips, trialChips;
    juce::TextButton playA { "A" }, playB { "B" }, playX { "X" };
    juce::TextButton answerA { "X is A" }, answerB { "X is B" }, nextButton { "Next trial" };
    std::vector<std::unique_ptr<RatingRow>> rows;
    std::unique_ptr<PresetModel> model;
    juce::ListBox list;
    juce::Label status;
    juce::TextButton copyButton { "Copy result" }, startButton { "Record and start" }, closeButton { "Close" };
    juce::Rectangle<int> card, titleArea, textArea, body, loopCaption, trialCaption, noteArea, progressArea, hintArea;
};
} // namespace flub::app::ui
