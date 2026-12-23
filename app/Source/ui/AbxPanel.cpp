#include "AbxPanel.h"

#include "Comparison.h"
#include "PresetAudition.h"
#include "Theme.h"

#include <algorithm>
#include <cmath>

namespace flub::app::ui
{
using namespace flub::param;

namespace
{
constexpr int kTimerHz = 20;
constexpr int kRowH = 34;
const char* const kBypassName = "No processing (bypass)";

/** "A: Late Night (changed)" for the active bank, "B" for the other one (only the active one's preset is known). */
juce::String bankName (EngineController& controller, int strip, Bank bank)
{
    juce::String name = bank == Bank::A ? "A" : "B";
    if (controller.getActiveBank (strip) == bank)
        if (const auto preset = controller.getCurrentPresetName (strip); preset.isNotEmpty())
            name << ": " << preset << (controller.isPresetModified (strip) ? " (changed)" : "");
    return name;
}
} // namespace

// =============================================================================
// The preset list of the rating's set-up page: ticked rows are compared
// =============================================================================
class AbxPanel::PresetModel final : public juce::ListBoxModel
{
public:
    explicit PresetModel (AbxPanel& p) : owner (p) {}

    /** The presets of `stripMode` ("Music" / "Gaming") first, then the others,
        each part in the browser's order. */
    void update (const juce::String& stripMode)
    {
        ids.clear();
        const auto& all = owner.controller.getPresetManager().getPresets();
        for (const bool first : { true, false })
            for (const auto& p : all)
                if (p.mode.equalsIgnoreCase (stripMode) == first)
                    ids.add (p.id);
    }
    int rowOf (const juce::String& id) const { return ids.indexOf (id); }

    int getNumRows() override { return ids.size(); }
    const PresetInfo* presetAt (int row) const
    { return row >= 0 && row < ids.size() ? owner.controller.getPresetManager().findById (ids[row]) : nullptr; }

    void paintListBoxItem (int row, juce::Graphics& g, int width, int height, bool selected) override
    {
        const auto* p = presetAt (row);
        if (p == nullptr)
            return;
        const bool ticked = owner.chosen.contains (p->id);
        auto r = juce::Rectangle<int> (width, height).reduced (4, 1);
        if (selected)
        {
            g.setColour (Palette::tabOn);
            g.fillRoundedRectangle (r.toFloat(), Theme::kControlRadius);
        }
        auto box = r.removeFromLeft (28).toFloat().withSizeKeepingCentre (14.0f, 14.0f);
        g.setColour (ticked ? Theme::accent (owner) : Palette::borderStrong);
        g.drawRoundedRectangle (box, 3.0f, 1.2f);
        if (ticked)
            g.fillRoundedRectangle (box.reduced (3.0f), 1.5f);
        g.setColour (Palette::muted);
        g.setFont (Theme::font (11.5f));
        g.drawText (p->category, r.removeFromRight (150).withTrimmedRight (8), juce::Justification::centredRight, true);
        g.setColour (Palette::text);
        g.setFont (Theme::font (13.0f, ticked));
        g.drawText (p->name, r, juce::Justification::centredLeft, true);
    }

    void listBoxItemClicked (int row, const juce::MouseEvent&) override { owner.toggleChosen (row); }
    juce::String getNameForRow (int row) override
    {
        const auto* p = presetAt (row);
        return p != nullptr ? p->name + ", " + p->category + (owner.chosen.contains (p->id) ? ", chosen" : ", not chosen") : juce::String();
    }
    juce::String getTooltipForRow (int row) override
    {
        const auto* p = presetAt (row);
        return p != nullptr ? p->description : juce::String();
    }

private:
    AbxPanel& owner;
    juce::StringArray ids; // the rows
};

// =============================================================================
AbxPanel::AbxPanel (EngineController& c, int s, int64_t seed)
    : controller (c), strip (s), random (seed), bench (c, s)
{
    setTitle ("Blind test");
    setOpaque (true);
    setWantsKeyboardFocus (true);
    setFocusContainerType (FocusContainerType::keyboardFocusContainer); // Tab stays in the panel

    announce = [] (const juce::String& text)
    { juce::AccessibilityHandler::postAnnouncement (text, juce::AccessibilityHandler::AnnouncementPriority::medium); };
    copyText = [] (const juce::String& text) { juce::SystemClipboard::copyTextToClipboard (text); };
    onScreen = [this] { return isShowing(); };

    for (auto* b : { &abxTab, &ratingTab })
    {
        Style::set (*b, "tab");
        addChildComponent (*b);
    }
    Style::describe (abxTab, "A / B / X test", "Can you hear the difference between settings A and B?");
    Style::describe (ratingTab, "Rate presets", "Which of two to six presets do you like best, without seeing their names?");
    abxTab.onClick = [this] { setMode (Mode::Abx); };
    ratingTab.onClick = [this] { setMode (Mode::Rating); };

    for (const double seconds : kLoopChoices)
    {
        auto b = std::make_unique<juce::TextButton> (juce::String (seconds, 0) + " s");
        Style::set (*b, "chip");
        Style::describe (*b, juce::String (seconds, 0) + " second loop", "How much of what plays now is recorded and repeated");
        b->onClick = [this, seconds] { setLoopSeconds (seconds); };
        addChildComponent (*b);
        loopChips.push_back (std::move (b));
    }
    for (const int n : AbxTest::kTrialChoices)
    {
        auto b = std::make_unique<juce::TextButton> (juce::String (n));
        Style::set (*b, "chip");
        Style::describe (*b, juce::String (n) + " trials", AbxTest::describePower (n));
        b->onClick = [this, n] { setTrials (n); };
        addChildComponent (*b);
        trialChips.push_back (std::move (b));
    }

    for (auto* b : { &playA, &playB, &playX })
        Style::set (*b, "tab");
    Style::describe (playA, "Play A", "Play settings A (key A)");
    Style::describe (playB, "Play B", "Play settings B (key B)");
    Style::describe (playX, "Play X, hidden", "Play X: A or B, hidden (key X)");
    playA.onClick = [this] { play (AbxTest::Choice::A); };
    playB.onClick = [this] { play (AbxTest::Choice::B); };
    playX.onClick = [this] { play (AbxTest::Choice::X); };
    Style::describe (answerA, "Answer: X is A", "X is A (key 1). You can change it until you go on.");
    Style::describe (answerB, "Answer: X is B", "X is B (key 2). You can change it until you go on.");
    answerA.onClick = [this] { mark (true); };
    answerB.onClick = [this] { mark (false); };
    Style::describe (nextButton, "Next trial", "Take the answer and go on (Enter or N)");
    nextButton.onClick = [this] { next(); };
    // The keyboard stays with the panel: a click on "X is A" must not turn Enter into another click on it.
    for (auto* b : { &playA, &playB, &playX, &answerA, &answerB, &nextButton })
    {
        b->setMouseClickGrabsKeyboardFocus (false);
        addChildComponent (*b);
    }

    model = std::make_unique<PresetModel> (*this);
    list.setModel (model.get());
    list.setTitle ("Presets to rate");
    list.setRowHeight (26);
    list.setColour (juce::ListBox::outlineColourId, Palette::border);
    list.setOutlineThickness (1);
    addChildComponent (list);
    if (const auto id = controller.getCurrentPresetId (strip); id.isNotEmpty() && controller.getPresetManager().findById (id) != nullptr)
        chosen.add (id);

    status.setTitle ("Status");
    status.setFont (Theme::font (13.0f));
    status.setJustificationType (juce::Justification::centredLeft);
    status.setMinimumHorizontalScale (1.0f);
    status.setBorderSize ({});
    status.setInterceptsMouseClicks (false, false);
    addAndMakeVisible (status);

    Style::describe (copyButton, "Copy result", "Copy the result as text");
    copyButton.onClick = [this]
    {
        if (record.has_value())
        {
            copyText (record->toText());
            setStatus ("Copied.");
        }
    };
    addChildComponent (copyButton);
    startButton.onClick = [this]
    {
        if (page == Page::SetUp)
            start();
        else if (page == Page::Result)
            showPage (Page::SetUp);
        else if (page == Page::Running && mode == Mode::Rating)
            next();
        else if (page == Page::Busy)
        {
            bench.end();
            showPage (Page::SetUp);
        }
    };
    addAndMakeVisible (startButton);
    Style::describe (closeButton, "Close", "End the test and go back to the live sound (Escape)");
    closeButton.onClick = [this] { close(); };
    addAndMakeVisible (closeButton);

    showPage (Page::SetUp);
}

AbxPanel::~AbxPanel()
{
    stopTimer();
    keepRecord(); // a run cut off by closing the window
    list.setModel (nullptr);
}

juce::Button& AbxPanel::getPlayButton (AbxTest::Choice choice) noexcept
{
    return choice == AbxTest::Choice::A ? static_cast<juce::Button&> (playA)
                                        : choice == AbxTest::Choice::B ? static_cast<juce::Button&> (playB) : static_cast<juce::Button&> (playX);
}

// =============================================================================
// Set-up
// =============================================================================
void AbxPanel::setMode (Mode newMode)
{
    if (page == Page::Busy || page == Page::Running)
        return;
    mode = newMode;
    showPage (Page::SetUp);
}

void AbxPanel::setTrials (int n)
{
    trials = juce::jlimit (1, 100, n);
    refresh();
}

void AbxPanel::setLoopSeconds (double seconds)
{
    loopSeconds = juce::jlimit (ListeningBench::kMinLoopSeconds, ListeningBench::kMaxLoopSeconds, seconds);
    refresh();
}

void AbxPanel::setChosenPresets (const juce::StringArray& ids)
{
    chosen.clear();
    for (const auto& id : ids)
        if (chosen.size() < RatingTest::kMaxPresets && controller.getPresetManager().findById (id) != nullptr)
            chosen.addIfNotAlreadyThere (id);
    if (page == Page::SetUp)
        showPage (Page::SetUp);
}

juce::String AbxPanel::chosenText() const { return juce::String (chosen.size()) + (chosen.size() == 1 ? " preset chosen." : " presets chosen."); }

void AbxPanel::toggleChosen (int row)
{
    const auto* p = model->presetAt (row);
    if (p == nullptr || page != Page::SetUp)
        return;
    if (chosen.contains (p->id))
        chosen.removeString (p->id);
    else if (chosen.size() < RatingTest::kMaxPresets)
        chosen.add (p->id);
    else
    {
        setStatus ("Six presets at most: take one off the list first.", true);
        return;
    }
    list.repaintRow (row);
    setStatus (chosenText());
    announce (p->name + (chosen.contains (p->id) ? " chosen. " : " taken off. ") + chosenText());
    refresh();
}

bool AbxPanel::collectSides (std::vector<LoopSide>& sides, juce::String& error)
{
    if (strip < 0 || strip >= controller.getNumStrips())
    {
        error = "The strip is gone.";
        return false;
    }
    if (controller.getHost().isStripMuted (strip))
    {
        error = "The " + controller.getStripName (strip) + " strip is muted. Unmute it first.";
        return false;
    }
    const auto& store = controller.getParams (strip);
    if (mode == Mode::Abx)
    {
        for (const auto bank : { Bank::A, Bank::B })
            sides.push_back ({ bankName (controller, strip, bank), comparisonValues (store, bank), controller.getSmartMacros (strip) });
        if (sides[0].values == sides[1].values)
        {
            error = "A and B hold the same sound: change or load something into one of them first.";
            return false;
        }
        return true;
    }

    if (chosen.size() < RatingTest::kMinPresets)
    {
        error = "Choose two to six presets first.";
        return false;
    }
    // Each preset as it would play here: the app's own state (latency profile
    // and so on) stays the strip's (docs/11 E40).
    const auto own = comparisonValues (store, store.getActiveBank());
    for (const auto& id : chosen)
    {
        const auto* info = controller.getPresetManager().findById (id);
        flub::preset::Preset p;
        if (info == nullptr || ! controller.getPresetManager().readPreset (*info, p, error) || p.values.size() != own.size())
        {
            error = "Could not read a preset" + (info != nullptr ? " (" + info->name + ")" : juce::String()) + ".";
            return false;
        }
        auto values = own;
        for (int i = 0; i < kNumParams; ++i)
            if (! flub::preset::isAppState (i))
                values[static_cast<size_t> (i)] = p.values[static_cast<size_t> (i)];
        sides.push_back ({ info->name, std::move (values), p.smart });
    }
    auto bypass = own;
    bypass[static_cast<size_t> (BypassAll)] = 1.0f;
    sides.push_back ({ kBypassName, std::move (bypass), false });
    return true;
}

void AbxPanel::start()
{
    if (page == Page::Busy || page == Page::Running)
        return;
    std::vector<LoopSide> sides;
    juce::String error;
    if (! collectSides (sides, error))
    {
        showPage (Page::SetUp);
        setStatus (error, true);
        announce (error);
        return;
    }
    test.reset();
    rating.reset();
    record.reset();
    savedFile = juce::File();
    saveError = {};
    bench.start (std::move (sides), loopSeconds);
    showPage (Page::Busy);
    tick();
    if (page == Page::Busy)
        startTimerHz (kTimerHz);
    announce ("Recording. Keep the sound playing.");
}

// =============================================================================
// Running
// =============================================================================
void AbxPanel::tick()
{
    // The window was closed to the tray or minimised: the loop must not play
    // on behind a panel nobody sees.
    const bool visible = onScreen();
    if (wasOnScreen && ! visible)
    {
        wasOnScreen = false;
        close();
        return;
    }
    wasOnScreen = visible;
    const bool changed = bench.poll();
    const auto stage = bench.getStage();
    if ((page == Page::Busy || page == Page::Running) && stage == ListeningBench::Stage::Ended)
    {
        const auto why = bench.getMessage();
        const bool ran = page == Page::Running;
        keepRecord();
        stopTimer();
        showPage (ran && record.has_value() ? Page::Result : Page::SetUp);
        setStatus (why, true);
        announce (why);
        return;
    }
    if (page == Page::Busy && stage == ListeningBench::Stage::Playing)
        beginRun();
    else if (page == Page::Busy)
        repaint (progressArea.expanded (2));
    if (changed && page == Page::Busy)
        refresh();
}

void AbxPanel::beginRun()
{
    if (mode == Mode::Abx)
    {
        test = std::make_unique<AbxTest> (trials, random.nextInt64());
        showPage (Page::Running);
        play (AbxTest::Choice::A);
        announce ("Ready. Trial 1 of " + juce::String (test->getTrials()) + ". A, B and X play, 1 and 2 answer X is A or X is B, Enter goes on.");
        return;
    }
    const int sounds = static_cast<int> (bench.getSides().size());
    rating = std::make_unique<RatingTest> (sounds, random.nextInt64());
    rows.clear(); // an earlier rating's (a destroyed component leaves its parent)
    for (int i = 0; i < sounds; ++i)
    {
        auto row = std::make_unique<RatingRow>();
        const auto number = juce::String (i + 1);
        row->play.setButtonText (number);
        Style::set (row->play, "tab");
        Style::describe (row->play, "Play sound " + number, "Play sound " + number + " (key " + number + ")");
        row->play.setMouseClickGrabsKeyboardFocus (false);
        row->play.onClick = [this, i] { playSound (i); };
        auto& s = row->slider;
        s.setSliderStyle (juce::Slider::LinearHorizontal);
        s.setTextBoxStyle (juce::Slider::TextBoxRight, true, 44, 22);
        s.setRange (0.0, 100.0, 1.0);
        s.setValue (50.0, juce::dontSendNotification);
        s.textFromValueFunction = [this, i] (double v)
        { return rating != nullptr && rating->getRating (i).has_value() ? juce::String (juce::roundToInt (v)) : juce::String ("--"); };
        s.setTitle ("Rating of sound " + number);
        s.setTooltip ("0: do not like it, 100: could not be better");
        s.setScrollWheelEnabled (false);
        s.setMouseClickGrabsKeyboardFocus (false);
        s.onValueChange = [this, i] { rate (i, juce::roundToInt (getRatingSlider (i).getValue())); };
        s.onDragEnd = s.onValueChange; // a click that leaves it at 50 is a rating too
        s.updateText();
        addAndMakeVisible (row->play);
        addAndMakeVisible (s);
        rows.push_back (std::move (row));
    }
    showPage (Page::Running);
    playSound (0);
    announce ("Ready. " + juce::String (sounds) + " sounds. The number keys play them, the arrow keys rate the one that plays, Enter shows the result.");
}

void AbxPanel::play (AbxTest::Choice choice)
{
    if (page != Page::Running || test == nullptr || test->isFinished())
        return;
    playing = choice;
    bench.play (test->sideFor (choice)); // every press runs the same switch, whatever plays
    refresh();
}

void AbxPanel::mark (bool xIsA)
{
    if (page != Page::Running || test == nullptr)
        return;
    test->mark (xIsA);
    announce (xIsA ? "X is A" : "X is B");
    refresh();
}

void AbxPanel::next()
{
    if (page != Page::Running)
        return;
    if (rating != nullptr)
    {
        if (rating->reveal())
            finishRun();
        else
            setStatus ("Play and rate every sound first.", true);
        return;
    }
    if (test == nullptr || ! test->next())
    {
        setStatus ("Answer first: X is A (key 1) or X is B (key 2).", true);
        return;
    }
    if (test->isFinished())
    {
        finishRun();
        return;
    }
    play (AbxTest::Choice::A); // every trial starts on A, with the switch every press makes
    announce ("Trial " + juce::String (test->getTrial() + 1) + " of " + juce::String (test->getTrials()));
}

void AbxPanel::playSound (int position)
{
    if (page != Page::Running || rating == nullptr || position < 0 || position >= rating->getCount())
        return;
    soundPlaying = position;
    rating->notePlayed (position);
    bench.play (rating->sideAt (position));
    refresh();
}

void AbxPanel::rate (int position, int value)
{
    if (page != Page::Running || rating == nullptr)
        return;
    rating->rate (position, value);
    rows[static_cast<size_t> (position)]->slider.updateText();
    refresh();
}

void AbxPanel::keepRecord()
{
    // One record per run: an A/B/X run with an answer, a rating that was finished.
    const bool answered = test != nullptr && ! test->getTaken().empty(), rated = rating != nullptr && rating->isRevealed();
    if (record.has_value() || ! (answered || rated))
        return;
    ListeningRecord r;
    r.kind = test != nullptr ? ListeningRecord::Kind::Abx : ListeningRecord::Kind::Rating;
    r.time = juce::Time::getCurrentTime();
    r.strip = controller.getStripName (strip);
    r.loopSeconds = bench.getLoopSeconds();
    r.sampleRate = bench.getSampleRate();
    r.spreadLu = bench.getSpreadLu();
    const auto& sides = bench.getSides();
    for (size_t i = 0; i < sides.size() && i < bench.getLevels().size(); ++i)
        r.sides.push_back ({ sides[i].name, valuesHash (sides[i].values, sides[i].smart), bench.getLevels()[i].lufs, bench.getLevels()[i].trimDb });
    if (test != nullptr)
    {
        r.trials = test->getTrials();
        r.answers = test->getTaken();
    }
    else
    {
        r.ratings = rating->getRows();
    }
    if (const auto folder = controller.getListeningFolder(); folder != juce::File())
        savedFile = r.save (folder, saveError);
    record = std::move (r);
}

void AbxPanel::finishRun()
{
    keepRecord();
    bench.end(); // the live sound is back while the result is read
    bench.poll();
    stopTimer();
    showPage (Page::Result);
    announce (record.has_value() ? record->describe() : juce::String());
}

void AbxPanel::close()
{
    keepRecord();
    bench.end();
    stopTimer();
    if (onClose != nullptr)
        onClose();
}

// =============================================================================
// View
// =============================================================================
void AbxPanel::setStatus (const juce::String& text, bool warning)
{
    statusWarning = warning;
    status.setColour (juce::Label::textColourId, warning ? Palette::amber : Palette::muted);
    status.setText (text, juce::dontSendNotification);
}

void AbxPanel::showPage (Page nextPage)
{
    page = nextPage;
    const bool setUp = page == Page::SetUp, running = page == Page::Running, abx = mode == Mode::Abx;
    abxTab.setVisible (setUp);
    ratingTab.setVisible (setUp);
    abxTab.setToggleState (abx, juce::dontSendNotification);
    ratingTab.setToggleState (! abx, juce::dontSendNotification);
    for (auto& b : loopChips)
        b->setVisible (setUp);
    for (auto& b : trialChips)
        b->setVisible (setUp && abx);
    list.setVisible (setUp && ! abx);
    for (juce::Component* b : { static_cast<juce::Component*> (&playA), static_cast<juce::Component*> (&playB), static_cast<juce::Component*> (&playX),
                                static_cast<juce::Component*> (&answerA), static_cast<juce::Component*> (&answerB), static_cast<juce::Component*> (&nextButton) })
        b->setVisible (running && abx);
    for (auto& row : rows)
    {
        row->play.setVisible (running && ! abx);
        row->slider.setVisible (running && ! abx);
    }
    copyButton.setVisible (page == Page::Result);
    startButton.setVisible (! (running && abx));
    if (! running)
        soundPlaying = -1;

    if (setUp)
    {
        startButton.setButtonText ("Record and start");
        Style::describe (startButton, "Record and start", "Record a loop of what plays now, then begin (Enter)");
        setStatus (abx ? "Play some music or a game on this strip, then start." : chosenText());
        if (! abx)
        {
            const auto& store = controller.getParams (strip);
            model->update (std::lround (store.get (store.getActiveBank(), param::Mode)) == static_cast<long> (ModeValue::Gaming) ? "Gaming" : "Music");
            list.updateContent();
            list.repaint();
        }
    }
    else if (page == Page::Busy)
    {
        startButton.setButtonText ("Cancel");
        Style::describe (startButton, "Cancel", "Stop and go back to the set-up");
    }
    else if (running)
    {
        startButton.setButtonText ("Show result");
        Style::describe (startButton, "Show result", "Show which sound was which (Enter), once every sound is rated");
    }
    else
    {
        startButton.setButtonText ("New test");
        Style::describe (startButton, "New test", "Back to the set-up");
        setStatus (saveError.isNotEmpty()        ? "The run was not saved: " + saveError
                   : savedFile != juce::File() ? "Saved in the Listening folder as " + savedFile.getFileName() + "."
                                                 : juce::String(),
                   saveError.isNotEmpty());
    }
    resized();
    if (setUp && ! abx && ! chosen.isEmpty())
        list.scrollToEnsureRowIsOnscreen (model->rowOf (chosen[0])); // (needs the list's size)
    refresh();
    if (isShowing())
        grabKeyboardFocus();
}

void AbxPanel::refresh()
{
    for (size_t i = 0; i < loopChips.size(); ++i)
        loopChips[i]->setToggleState (std::abs (loopSeconds - kLoopChoices[i]) < 0.01, juce::dontSendNotification);
    for (size_t i = 0; i < trialChips.size(); ++i)
        trialChips[i]->setToggleState (trials == AbxTest::kTrialChoices[i], juce::dontSendNotification);

    if (page == Page::Busy)
    {
        setStatus (bench.getStage() == ListeningBench::Stage::Preparing
                       ? "Preparing: each side plays the same loop with its own settings, all at one loudness."
                       : "Recording " + juce::String (loopSeconds, 0) + " s of the " + controller.getStripName (strip) + " strip. Keep the sound playing.");
    }
    else if (page == Page::Running && test != nullptr)
    {
        playA.setToggleState (playing == AbxTest::Choice::A, juce::dontSendNotification);
        playB.setToggleState (playing == AbxTest::Choice::B, juce::dontSendNotification);
        playX.setToggleState (playing == AbxTest::Choice::X, juce::dontSendNotification);
        const auto marked = test->getMarked();
        answerA.setToggleState (marked == true, juce::dontSendNotification);
        answerB.setToggleState (marked == false, juce::dontSendNotification);
        nextButton.setEnabled (marked.has_value());
        nextButton.setButtonText (test->getTrial() + 1 == test->getTrials() ? "Finish" : "Next trial");
        setStatus ("Trial " + juce::String (test->getTrial() + 1) + " of " + juce::String (test->getTrials()) + ": which one is X?");
    }
    else if (page == Page::Running && rating != nullptr)
    {
        int left = 0;
        for (int i = 0; i < rating->getCount(); ++i)
        {
            rows[static_cast<size_t> (i)]->play.setToggleState (i == soundPlaying, juce::dontSendNotification);
            rows[static_cast<size_t> (i)]->slider.setAlpha (rating->getRating (i).has_value() ? 1.0f : 0.45f); // faint: not rated yet
            left += rating->getRating (i).has_value() && rating->wasPlayed (i) ? 0 : 1;
        }
        startButton.setEnabled (left == 0);
        setStatus (left == 0 ? juce::String ("Every sound is rated. Change what you like, then show the result.")
                             : juce::String (left) + (left == 1 ? " sound" : " sounds") + " still to play and rate.");
    }
    if (! (page == Page::Running && rating != nullptr))
        startButton.setEnabled (true);
    repaint();
}

juce::String AbxPanel::introText() const
{
    if (page == Page::Result)
        return record.has_value() ? record->describe() : juce::String();
    if (mode == Mode::Abx)
    {
        if (page == Page::Running)
            return "X is A or B, picked at random for each trial. Listen to all three as often as you like, then say which one X is.";
        return "Can you hear the difference between A and B? A piece of what plays now is recorded and repeated, once with each side's settings, "
               "both at the same loudness. X is one of them, hidden.";
    }
    if (page == Page::Running)
        return "The same loop, once per preset and once without processing, in a random order and at one loudness. Rate each from 0 to 100.";
    return "Which preset do you like best when you cannot see its name? Choose two to six. The unprocessed sound is hidden among them.";
}

bool AbxPanel::keyPressed (const juce::KeyPress& key)
{
    if (key == juce::KeyPress::escapeKey)
    {
        close();
        return true;
    }
    if (key.getModifiers().isCommandDown() || key.getModifiers().isAltDown() || key.getModifiers().isCtrlDown())
        return false;
    if (key == juce::KeyPress::returnKey)
    {
        if (page == Page::SetUp)
            start();
        else if (page == Page::Running)
            next();
        return true;
    }
    auto c = key.getTextCharacter();
    if (c == 0)
        c = static_cast<juce::juce_wchar> (key.getKeyCode());
    c = juce::CharacterFunctions::toLowerCase (c);

    if (page == Page::SetUp && mode == Mode::Rating && key == juce::KeyPress::spaceKey)
    {
        toggleChosen (list.getSelectedRow());
        return true;
    }
    if (page != Page::Running)
        return false;
    if (rating != nullptr)
    {
        if (const int sound = static_cast<int> (c) - static_cast<int> ('1'); sound >= 0 && sound < rating->getCount())
        {
            playSound (sound);
            return true;
        }
        const int by = key == juce::KeyPress::upKey ? 5 : key == juce::KeyPress::downKey ? -5 : key == juce::KeyPress::rightKey ? 1 : key == juce::KeyPress::leftKey ? -1 : 0;
        if (by != 0 && soundPlaying >= 0)
        {
            auto& slider = getRatingSlider (soundPlaying);
            slider.setValue (slider.getValue() + by, juce::sendNotificationSync);
            announce (juce::String (juce::roundToInt (slider.getValue())));
            return true;
        }
        return false;
    }
    switch (c)
    {
        case 'a': play (AbxTest::Choice::A); return true;
        case 'b': play (AbxTest::Choice::B); return true;
        case 'x': play (AbxTest::Choice::X); return true;
        case '1': mark (true); return true;
        case '2': mark (false); return true;
        case 'n': next(); return true;
        default: return false;
    }
}

juce::Rectangle<int> AbxPanel::cardBounds (juce::Rectangle<int> area)
{
    const int w = juce::jmin (600, area.getWidth() - 32), h = juce::jmin (472, area.getHeight() - 32);
    return area.withSizeKeepingCentre (juce::jmax (0, w), juce::jmax (0, h));
}

void AbxPanel::parentSizeChanged()
{
    if (auto* parent = getParentComponent())
        setBounds (parent->getLocalBounds());
}

void AbxPanel::mouseDown (const juce::MouseEvent&)
{
    // Clicks on the backdrop do nothing: a test is not ended by accident.
}

void AbxPanel::paint (juce::Graphics& g)
{
    // Opaque: the header's A/B buttons and trim line must not show through.
    g.fillAll (Palette::background);
    Theme::drawPanel (g, card.toFloat());
    const auto accent = Theme::accent (*this);

    g.setColour (Palette::text);
    g.setFont (Theme::font (17.0f, true));
    g.drawText ((mode == Mode::Abx ? "Blind test - " : "Preset rating - ") + controller.getStripName (strip) + " strip", titleArea,
                juce::Justification::centredLeft, true);

    const bool result = page == Page::Result;
    g.setColour (result ? Palette::text : Palette::muted);
    g.setFont (Theme::font (result ? 13.5f : 12.5f, result));
    g.drawFittedText (introText(), textArea, juce::Justification::topLeft, 4, 1.0f);

    if (page == Page::SetUp)
    {
        Theme::drawCaption (g, "LOOP", loopCaption.toFloat());
        if (mode == Mode::Abx)
        {
            Theme::drawCaption (g, "TRIALS", trialCaption.toFloat());
            g.setColour (Palette::muted);
            g.setFont (Theme::font (12.5f));
            g.drawFittedText (AbxTest::describePower (trials), noteArea, juce::Justification::topLeft, 3, 1.0f);
        }
    }
    else if (page == Page::Busy)
    {
        const auto bar = progressArea.toFloat();
        g.setColour (Palette::track);
        g.fillRoundedRectangle (bar, bar.getHeight() * 0.5f);
        g.setColour (accent);
        g.fillRoundedRectangle (bar.withWidth (juce::jmax (bar.getHeight(), bar.getWidth() * juce::jlimit (0.0f, 1.0f, bench.getProgress()))), bar.getHeight() * 0.5f);
        Theme::drawCaption (g, bench.getStage() == ListeningBench::Stage::Preparing ? "PREPARING" : "RECORDING",
                            progressArea.translated (0, -22).withHeight (16).toFloat());
    }
    else if (page == Page::Running && test != nullptr)
    {
        // One dot per trial: taken ones filled (never how many were right), the current one a ring.
        const int n = test->getTrials();
        const float d = 9.0f, step = juce::jmin (15.0f, (static_cast<float> (progressArea.getWidth()) - d) / static_cast<float> (juce::jmax (1, n - 1)));
        const float left = progressArea.toFloat().getCentreX() - 0.5f * (step * static_cast<float> (n - 1) + d);
        for (int i = 0; i < n; ++i)
        {
            const auto dot = juce::Rectangle<float> (left + static_cast<float> (i) * step, progressArea.toFloat().getCentreY() - d * 0.5f, d, d);
            g.setColour (i < test->getTrial() ? accent.withAlpha (0.8f) : i == test->getTrial() ? accent : Palette::border);
            if (i < test->getTrial())
                g.fillEllipse (dot);
            else
                g.drawEllipse (dot.reduced (0.5f), 1.2f);
        }
        g.setColour (Palette::muted);
        g.setFont (Theme::font (11.5f));
        g.drawFittedText ("Keys: A, B, X play   1, 2 answer   Enter next", hintArea, juce::Justification::centred, 1, 1.0f);
    }
    else if (result && record.has_value() && record->kind == ListeningRecord::Kind::Rating)
    {
        auto r = body;
        for (const auto& row : record->ratings)
        {
            auto line = r.removeFromTop (kRowH - 4).toFloat();
            const auto& side = record->sides[static_cast<size_t> (row.side)];
            const bool bypass = row.side == static_cast<int> (record->sides.size()) - 1;
            g.setColour (bypass ? Palette::muted : Palette::text);
            g.setFont (Theme::font (13.0f, ! bypass));
            g.drawText (side.name, line.removeFromLeft (210.0f), juce::Justification::centredLeft, true);
            g.setFont (Theme::numeric (13.0f));
            g.drawText (juce::String (row.rating), line.removeFromRight (36.0f), juce::Justification::centredRight, false);
            const auto bar = line.reduced (8.0f, 0.0f).withSizeKeepingCentre (line.getWidth() - 16.0f, 6.0f);
            g.setColour (Palette::track);
            g.fillRoundedRectangle (bar, 3.0f);
            g.setColour (bypass ? Palette::faint : accent);
            if (row.rating > 0)
                g.fillRoundedRectangle (bar.withWidth (juce::jmax (6.0f, bar.getWidth() * static_cast<float> (row.rating) * 0.01f)), 3.0f);
        }
    }
    else if (result && record.has_value())
    {
        // What was compared: the names, their loudness and the match.
        auto r = body;
        g.setFont (Theme::font (12.5f));
        for (const auto& side : record->sides)
        {
            g.setColour (Palette::text);
            auto line = r.removeFromTop (24);
            g.drawText (juce::String (side.lufs, 1) + " LUFS, turned down " + juce::String (juce::jmax (0.0f, -side.trimDb), 1) + " dB",
                        line.removeFromRight (230), juce::Justification::centredRight, false);
            g.drawText (side.name, line, juce::Justification::centredLeft, true);
        }
    }
}

void AbxPanel::resized()
{
    card = cardBounds (getLocalBounds());
    auto r = card.reduced (20, 16);
    titleArea = r.removeFromTop (28);
    ratingTab.setBounds (titleArea.removeFromRight (112));
    titleArea.removeFromRight (6);
    abxTab.setBounds (titleArea.removeFromRight (96));
    titleArea.removeFromRight (10);
    if (page != Page::SetUp)
        titleArea.setRight (r.getRight());
    r.removeFromTop (8);
    textArea = r.removeFromTop (72);
    r.removeFromTop (6);

    auto bottom = r.removeFromBottom (32);
    closeButton.setBounds (bottom.removeFromRight (90));
    bottom.removeFromRight (8);
    startButton.setBounds (bottom.removeFromRight (136));
    bottom.removeFromRight (8);
    copyButton.setBounds (bottom.removeFromRight (112));
    r.removeFromBottom (8);
    status.setBounds (r.removeFromBottom (36));
    r.removeFromBottom (6);
    body = r;

    if (page == Page::SetUp)
    {
        const auto chipRow = [] (juce::Rectangle<int> row, juce::Rectangle<int>& caption, std::vector<std::unique_ptr<juce::TextButton>>& chips)
        {
            caption = row.removeFromLeft (70);
            for (auto& b : chips)
            {
                b->setBounds (row.removeFromLeft (56).withSizeKeepingCentre (56, 26));
                row.removeFromLeft (8);
            }
        };
        auto b = body;
        if (mode == Mode::Abx)
        {
            b.removeFromTop (6);
            chipRow (b.removeFromTop (30), loopCaption, loopChips);
            b.removeFromTop (10);
            chipRow (b.removeFromTop (30), trialCaption, trialChips);
            b.removeFromTop (12);
            noteArea = b.removeFromTop (56);
        }
        else
        {
            chipRow (b.removeFromBottom (30), loopCaption, loopChips);
            b.removeFromBottom (8);
            list.setBounds (b);
        }
        return;
    }
    if (page == Page::Busy)
    {
        progressArea = body.withSizeKeepingCentre (body.getWidth() - 40, 8);
        return;
    }
    if (page != Page::Running)
        return;
    if (mode == Mode::Abx)
    {
        auto b = body;
        b.removeFromTop (6);
        auto plays = b.removeFromTop (52);
        const int playW = juce::jmin (130, (plays.getWidth() - 24) / 3);
        auto row = plays.withSizeKeepingCentre (playW * 3 + 24, 52);
        for (auto* button : { &playA, &playB, &playX })
        {
            button->setBounds (row.removeFromLeft (playW));
            row.removeFromLeft (12);
        }
        b.removeFromTop (14);
        auto answers = b.removeFromTop (36).withSizeKeepingCentre (playW * 3 + 24, 36);
        for (auto* button : { &answerA, &answerB, &nextButton })
        {
            button->setBounds (answers.removeFromLeft (playW));
            answers.removeFromLeft (12);
        }
        b.removeFromTop (18);
        progressArea = b.removeFromTop (16);
        b.removeFromTop (10);
        hintArea = b.removeFromTop (18);
        return;
    }
    auto b = body;
    for (auto& row : rows)
    {
        auto line = b.removeFromTop (kRowH);
        row->play.setBounds (line.removeFromLeft (48).reduced (0, 3));
        line.removeFromLeft (10);
        row->slider.setBounds (line.reduced (0, 4));
    }
}
} // namespace flub::app::ui
