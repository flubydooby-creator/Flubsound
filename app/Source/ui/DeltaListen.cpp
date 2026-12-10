#include "DeltaListen.h"

#include "Theme.h"

#include <cmath>

namespace flub::app::ui
{
namespace
{
const juce::String kDelta { juce::CharPointer_UTF8 ("\xce\x94") };
} // namespace

// =============================================================================
// Accessibility: a toggle button whose press latches; its value is the
// delta's level while it plays.
// =============================================================================
class DeltaButton::Accessibility final : public juce::AccessibilityHandler
{
public:
    explicit Accessibility (DeltaButton& b)
        : juce::AccessibilityHandler (b, juce::AccessibilityRole::toggleButton, actionsFor (b), Interfaces { std::make_unique<Value> (b) }),
          button (b)
    {
    }

    juce::AccessibleState getCurrentState() const override
    {
        auto state = juce::AccessibilityHandler::getCurrentState().withCheckable();
        return button.isListening() ? state.withChecked() : state;
    }

    juce::String getHelp() const override { return button.getTooltip(); }

private:
    class Value final : public juce::AccessibilityTextValueInterface
    {
    public:
        explicit Value (DeltaButton& b) : button (b) {}
        bool isReadOnly() const override { return true; }
        juce::String getCurrentValueAsString() const override
        {
            if (! button.isListening())
                return "Off";
            return button.getReadout().isEmpty() ? juce::String ("On") : "On, " + button.getReadout();
        }
        void setValueAsString (const juce::String&) override {}

    private:
        DeltaButton& button;
    };

    static juce::AccessibilityActions actionsFor (DeltaButton& b)
    {
        juce::AccessibilityActions actions;
        actions.addAction (juce::AccessibilityActionType::press, [&b] { b.toggleLatch(); });
        actions.addAction (juce::AccessibilityActionType::toggle, [&b] { b.toggleLatch(); });
        return actions;
    }

    DeltaButton& button;
};

// =============================================================================
DeltaButton::DeltaButton (const juce::String& accessibleTitle, IconButton::Style buttonStyle)
    : IconButton (accessibleTitle, icon(), buttonStyle)
{
    setAccentWhenOn (true); // lit while the delta plays (a hold or a latch)
}

DeltaButton::~DeltaButton()
{
    // Every start gets its end, even here; the owners stop the button in
    // their own destructors first, so this is only the last resort.
    stopTimer();
    if (listening)
    {
        listening = false;
        if (onDelta != nullptr)
            onDelta (false);
    }
}

Icon DeltaButton::icon()
{
    Icon i;
    i.stroke.startNewSubPath (12.0f, 4.5f);
    i.stroke.lineTo (20.0f, 19.0f);
    i.stroke.lineTo (4.0f, 19.0f);
    i.stroke.closeSubPath();
    return i;
}

void DeltaButton::setLit (bool on)
{
    // juce::Button::setToggleState calls buttonStateChanged() itself (with
    // dontSendNotification): that call must not start or end anything.
    const juce::ScopedValueSetter<bool> guard (updatingToggle, true);
    setToggleState (on, juce::dontSendNotification);
}

void DeltaButton::start()
{
    listening = true;
    startedInForeground = juce::Process::isForegroundProcess();
    setLit (true);
    if (onDelta != nullptr)
        onDelta (true);
    startTimerHz (10);
    if (auto* handler = getAccessibilityHandler())
        handler->notifyAccessibilityEvent (juce::AccessibilityEvent::valueChanged);
}

void DeltaButton::end()
{
    stopTimer();
    listening = keyHeld = latched = false;
    readout.clear();
    setLit (false);
    if (onDelta != nullptr)
        onDelta (false);
    if (auto* handler = getAccessibilityHandler())
        handler->notifyAccessibilityEvent (juce::AccessibilityEvent::valueChanged);
}

void DeltaButton::stop()
{
    // Ended during a mouse hold (a strip switch, the safety timer): the held
    // mouse must not start it again; only a new press does.
    if (isDown())
        ignoreHeldMouse = true;
    if (listening)
        end();
    keyHeld = latched = false;
}

void DeltaButton::toggleLatch()
{
    if (latched || listening)
    {
        stop();
        return;
    }
    if (! isEnabled())
        return;
    latched = true;
    start();
}

void DeltaButton::setReadout (const juce::String& newReadout)
{
    if (newReadout == readout)
        return;
    readout = newReadout;
    if (listening)
        if (auto* handler = getAccessibilityHandler())
            handler->notifyAccessibilityEvent (juce::AccessibilityEvent::valueChanged);
}

void DeltaButton::buttonStateChanged()
{
    IconButton::buttonStateChanged();
    if (updatingToggle)
        return;
    if (! isDown())
    {
        ignoreHeldMouse = false;
        if (listening && ! keyHeld && ! latched)
            end();
        return;
    }
    if (ignoreHeldMouse)
        return;
    // A mouse hold takes a latch over: its release ends it.
    latched = false;
    if (! listening)
        start();
}

bool DeltaButton::keyPressed (const juce::KeyPress& key)
{
    const bool trigger = (key.getKeyCode() == juce::KeyPress::spaceKey || key.getKeyCode() == juce::KeyPress::returnKey)
                         && ! key.getModifiers().isAnyModifierKeyDown();
    if (! trigger)
        return IconButton::keyPressed (key);
    if (! keyHeld && isEnabled())
    {
        // The key's auto-repeat arrives here too: only the first press starts.
        keyHeld = true;
        latched = false;
        if (! listening)
            start();
    }
    return true;
}

bool DeltaButton::keyStateChanged (bool anyKeyDown)
{
    if (keyHeld && ! anyKeyDown && ! juce::KeyPress::isKeyCurrentlyDown (juce::KeyPress::spaceKey)
        && ! juce::KeyPress::isKeyCurrentlyDown (juce::KeyPress::returnKey))
    {
        keyHeld = false;
        if (listening && ! isDown())
            end();
        return true;
    }
    return IconButton::keyStateChanged (anyKeyDown);
}

void DeltaButton::focusLost (FocusChangeType cause)
{
    if (keyHeld)
        stop();
    IconButton::focusLost (cause);
}

void DeltaButton::enablementChanged()
{
    if (! isEnabled())
        stop();
    IconButton::enablementChanged();
}

void DeltaButton::visibilityChanged()
{
    if (! isVisible())
        stop();
    IconButton::visibilityChanged();
}

void DeltaButton::timerCallback()
{
    // The safety net for releases the button may never see (the window lost
    // the focus mid-hold, a parent was hidden): the delta must never stick.
    const bool lostForeground = startedInForeground && ! juce::Process::isForegroundProcess();
    const bool held = isDown() || keyHeld || latched;
    if (! held || ! isShowing() || ! isEnabled() || lostForeground)
        stop();
}

std::unique_ptr<juce::AccessibilityHandler> DeltaButton::createAccessibilityHandler()
{
    return std::make_unique<Accessibility> (*this);
}

// =============================================================================
juce::String formatDeltaReadout (float rmsDb, float peakDb)
{
    if (! std::isfinite (peakDb) || peakDb <= kDeltaSilentDb)
        return kDelta + " below " + juce::String (static_cast<int> (kDeltaSilentDb)) + " dBFS";
    return kDelta + " " + Theme::formatDb (rmsDb, 1, kDeltaSilentDb) + " rms / " + Theme::formatDb (peakDb, 1, kDeltaSilentDb) + " pk dBFS";
}
} // namespace flub::app::ui
