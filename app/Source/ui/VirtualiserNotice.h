// Flubsound Pro - "This game sends stereo: virtualiser idle" (docs/13 S09).
//
// A 5.1 / 7.1 strip (Game) captures eight channels, but most games play
// stereo unless they are set to surround: only the front pair has sound, the
// chain passes it through unchanged and the headphone virtualiser (Room,
// Renderer, Front / Back) has nothing to do. The strip says so.
//
// VirtualiserIdleTracker  decides, from the chain's meters, when to say it:
//   shown once the virtualiser is on (as applied: not held off by the
//   headset cap or a game's own HRTF, Input on Auto) and the strip has
//   received only stereo or mono for more than kShowAfterSeconds of sound
//   (MeterBus::stereoOnlySeconds: silence does not count), and is sounding
//   now; hidden at once when surround arrives or the virtualiser goes off,
//   and after kHideAfterSilenceSeconds without a sound, from when it takes
//   another kShowAfterSeconds of sound. A pause between a menu and the play
//   leaves it as it is, and so does an engine restart until its detection has
//   decided again. A game whose menu is stereo and whose play is 7.1 shows it
//   in the menu at most: confirmed surround stays confirmed (docs/11 E27).
// VirtualiserNotice  the line itself: muted text at a fixed place in the
//   strip's row (RoutingPanel keeps the space free, so nothing moves), a
//   shorter text where the full one does not fit, why and what would change
//   it in the tooltip, static text for a screen reader and one announcement
//   until surround has arrived in between.
#pragma once

#include <juce_gui_basics/juce_gui_basics.h>

#include <functional>
#include <memory>

namespace flub
{
class ProcessingChain;
}

namespace flub::app::ui
{
class VirtualiserIdleTracker
{
public:
    struct Input
    {
        bool possible = false;          // a surround strip with its virtualiser on and the input on Auto
        bool stereoFold = false;        // MeterBus::inputFold: the chain passes the stereo through
        bool surroundConfirmed = false; // MeterBus::surroundConfirmed
        double stereoOnlySeconds = 0.0; // MeterBus::stereoOnlySeconds
    };
    /** What the chain of a strip with `stripChannels` input channels says now. */
    static Input read (flub::ProcessingChain& chain, int stripChannels);

    static constexpr double kShowAfterSeconds = 10.0, kHideAfterSilenceSeconds = 10.0;
    /** The strip counts as sounding once the count has gone on for this long
        (so what played while the window was hidden is not taken for now). */
    static constexpr double kSoundingSeconds = 0.5;

    /** Per display frame, `dtSeconds` after the last call; true when
        isShowing() changed. */
    bool update (const Input& in, double dtSeconds);
    bool isShowing() const noexcept { return showing; }
    /** True once after the notice appeared for the first time since surround
        was last heard. */
    bool takeAnnouncement() noexcept;

private:
    bool showing = false, announced = false, announce = false;
    double lastCount = 0.0, countAtHide = 0.0; // stereo-only seconds
    double sounding = 0.0, quiet = 0.0;        // seconds of display time
};

class VirtualiserNotice final : public juce::Component, public juce::SettableTooltipClient
{
public:
    /** `stripName` "Game" speaks of the game, any other surround strip of
        the strip. */
    explicit VirtualiserNotice (const juce::String& stripName);

    static constexpr int kHeight = 16;

    void setShowing (bool shouldShow, bool shouldAnnounce);
    /** What paint() draws at the current width. */
    juce::String getDrawnText() const;
    const juce::String& getFullText() const noexcept { return full; }
    /** Why it is idle and what would change it (also the BoostPanel's chip). */
    static juce::String describe();

    /** A click (the row selects its strip). */
    std::function<void()> onClick;
    /** Posts an announcement (default: juce::AccessibilityHandler::postAnnouncement). */
    std::function<void (const juce::String&)> onAnnounce;

    void paint (juce::Graphics& g) override;
    void mouseUp (const juce::MouseEvent& e) override;

private:
    std::unique_ptr<juce::AccessibilityHandler> createAccessibilityHandler() override;

    juce::String full, compact;
};
} // namespace flub::app::ui
