#include "VirtualiserNotice.h"

#include "Theme.h"

#include "flub/engine/ProcessingChain.h"

#include <cmath>

namespace flub::app::ui
{
// =============================================================================
// VirtualiserIdleTracker
// =============================================================================
VirtualiserIdleTracker::Input VirtualiserIdleTracker::read (flub::ProcessingChain& chain, int stripChannels)
{
    using namespace flub::param;
    const auto& m = chain.meters();
    Input in;
    // Effective: off as well while the headset's own enhancement holds it off.
    in.possible = stripChannels > 2 && chain.effectiveValue (VirtualizerOn) >= 0.5f && chain.effectiveValue (VirtOwnHrtf) < 0.5f
                  && static_cast<int> (std::lround (chain.effectiveValue (VirtInputMode))) == static_cast<int> (InputModeValue::Auto);
    in.stereoFold = m.inputFold.load (std::memory_order_relaxed) == 1;
    in.surroundConfirmed = m.surroundConfirmed.load (std::memory_order_relaxed);
    in.stereoOnlySeconds = m.stereoOnlySeconds.load (std::memory_order_relaxed);
    return in;
}

bool VirtualiserIdleTracker::update (const Input& in, double dtSeconds)
{
    const bool before = showing;
    const double dt = juce::jlimit (0.0, 1.0, dtSeconds);
    const double advance = in.stereoOnlySeconds - lastCount;
    lastCount = in.stereoOnlySeconds;

    if (advance < 0.0)
        countAtHide = 0.0; // the detection started over (a new engine, or surround)
    quiet = advance > 0.0 ? 0.0 : quiet + dt;
    // A pause, or more sound than fits in dt (the window was hidden): the
    // strip has to be heard from here on.
    sounding = quiet >= kSoundingSeconds || advance > dt + kSoundingSeconds ? 0.0 : sounding + dt;

    if (in.surroundConfirmed)
        announced = false;
    if (in.surroundConfirmed || ! in.possible)
        showing = false;
    else if (showing)
    {
        if (quiet >= kHideAfterSilenceSeconds)
        {
            showing = false;
            countAtHide = in.stereoOnlySeconds;
        }
    }
    else if (in.stereoFold && sounding >= kSoundingSeconds && in.stereoOnlySeconds - countAtHide > kShowAfterSeconds)
        showing = true;

    if (showing && ! before && ! announced)
        announced = announce = true;
    if (! showing)
        announce = false;
    return showing != before;
}

bool VirtualiserIdleTracker::takeAnnouncement() noexcept
{
    const bool result = announce;
    announce = false;
    return result;
}

// =============================================================================
// VirtualiserNotice
// =============================================================================
namespace
{
juce::Font noticeFont() { return Theme::font (11.0f); }
} // namespace

VirtualiserNotice::VirtualiserNotice (const juce::String& stripName)
{
    const bool game = stripName.equalsIgnoreCase ("Game");
    full = game ? "This game sends stereo: virtualiser idle" : "This strip gets stereo: virtualiser idle";
    compact = game ? "Stereo game: virtualiser idle" : "Stereo: virtualiser idle";
    setTitle (full);
    setDescription (describe());
    setTooltip (full + ". " + describe());
    setInterceptsMouseClicks (true, false); // for the tooltip
    setVisible (false);
    onAnnounce = [] (const juce::String& text)
    { juce::AccessibilityHandler::postAnnouncement (text, juce::AccessibilityHandler::AnnouncementPriority::medium); };
}

juce::String VirtualiserNotice::describe()
{
    return "Only the two front channels have sound, so there is nothing to place around you, and the headphone virtualiser "
           "passes the stereo through unchanged. For surround, set the game's audio to 7.1 or surround and restart it. "
#if JUCE_WINDOWS
           "The output the game plays to must be a 7.1 device in Windows, with Windows spatial sound off. "
#else
           "The output the game plays to must be a 7.1 device. "
#endif
           "If the game makes its own 3D headphone sound, stereo is right: nothing to do.";
}

void VirtualiserNotice::setShowing (bool shouldShow, bool shouldAnnounce)
{
    setVisible (shouldShow);
    if (shouldShow && shouldAnnounce && onAnnounce != nullptr)
        onAnnounce (full);
}

juce::String VirtualiserNotice::getDrawnText() const
{
    return juce::GlyphArrangement::getStringWidth (noticeFont(), full) <= static_cast<float> (getWidth()) ? full : compact;
}

void VirtualiserNotice::paint (juce::Graphics& g)
{
    g.setFont (noticeFont());
    g.setColour (Palette::muted);
    g.drawText (getDrawnText(), getLocalBounds(), juce::Justification::centredLeft, true);
}

void VirtualiserNotice::mouseUp (const juce::MouseEvent&)
{
    if (onClick != nullptr)
        onClick();
}

std::unique_ptr<juce::AccessibilityHandler> VirtualiserNotice::createAccessibilityHandler()
{
    return std::make_unique<juce::AccessibilityHandler> (*this, juce::AccessibilityRole::staticText);
}
} // namespace flub::app::ui
