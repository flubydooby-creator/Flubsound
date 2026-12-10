#include "DeviceAdviceBanner.h"

#include "FlubLookAndFeel.h"
#include "Theme.h"

namespace flub::app::ui
{
namespace
{
const juce::String kDot { juce::CharPointer_UTF8 (" \xc2\xb7 ") };

/** Simple headphone glyph (headband arc + two ear cups). */
void drawHeadphones (juce::Graphics& g, juce::Rectangle<float> r, juce::Colour colour)
{
    const auto s = juce::jmin (r.getWidth(), r.getHeight());
    const auto b = r.withSizeKeepingCentre (s, s);
    juce::Path band;
    band.addCentredArc (b.getCentreX(), b.getCentreY() + s * 0.08f, s * 0.38f, s * 0.36f, 0.0f,
                        -juce::MathConstants<float>::halfPi, juce::MathConstants<float>::halfPi, true);
    g.setColour (colour);
    g.strokePath (band, juce::PathStrokeType (s * 0.09f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
    const float cupW = s * 0.2f, cupH = s * 0.34f, cupY = b.getCentreY() + s * 0.02f;
    g.fillRoundedRectangle (b.getX() + s * 0.08f, cupY, cupW, cupH, cupW * 0.4f);
    g.fillRoundedRectangle (b.getRight() - s * 0.08f - cupW, cupY, cupW, cupH, cupW * 0.4f);
}
} // namespace

juce::String DeviceAdviceBanner::connectionText (flub::device::Connection c)
{
    using flub::device::Connection;
    switch (c)
    {
        case Connection::Analog: return "wired";
        case Connection::Usb: return "USB / wireless dongle";
        case Connection::Bluetooth: return "Bluetooth";
        case Connection::BluetoothHandsFree: return "Bluetooth hands-free";
        case Connection::Unknown: break;
    }
    return {};
}

DeviceAdviceBanner::DeviceAdviceBanner (EngineController& c) : controller (c)
{
    setTitle ("Output device advice");
    setDescription ("Headset profile, safety ceiling and setup advice for the current output device");

    presetButton.onClick = [this] { applySuggestedPreset(); };
    detailsButton.setTooltip ("All guidance for this device (Settings > Audio)");
    detailsButton.onClick = [this] {
        if (onDetailsRequested)
            onDetailsRequested();
    };
    dismissButton.setButtonText (juce::String (juce::CharPointer_UTF8 ("\xc3\x97"))); // multiplication sign
    dismissButton.setTooltip ("Hide the advice for this output device for the rest of the session");
    dismissButton.setTitle ("Dismiss device advice");
    dismissButton.onClick = [this] {
        dismissedFor = deviceName;
        if (refresh() && getParentComponent() != nullptr)
            getParentComponent()->resized();
    };
    // docs/11 E16: is the headset's own enhancement on? (asked once per endpoint)
    enhancementOnButton.setTooltip ("The headset (or its app) applies Superhuman Hearing, its own EQ or surround: Flubsound caps "
                                    "Footsteps and Detail at 30 % and turns its virtual surround off on this output, so the two "
                                    "do not stack. Change it any time in Settings > Audio.");
    enhancementOnButton.onClick = [this] { answerEnhancement (true); };
    enhancementOffButton.setTooltip ("The headset plays flat: Flubsound's macros play in full on this output. Change it any time in "
                                     "Settings > Audio.");
    enhancementOffButton.onClick = [this] { answerEnhancement (false); };
    // docs/13 S01: the published correction for this headset (a pointer).
    correctionButton.setTooltip ("Where the published correction for this headset is and how to import it (Settings > Correction)");
    correctionButton.onClick = [this] {
        if (onCorrectionRequested)
            onCorrectionRequested();
    };
    for (auto* b : { &presetButton, &detailsButton, &dismissButton })
        addAndMakeVisible (b);
    for (auto* b : { &enhancementOnButton, &enhancementOffButton, &correctionButton })
        addChildComponent (b);
    setVisible (false);
}

bool DeviceAdviceBanner::refresh()
{
    using flub::device::Connection;
    const auto& adv = controller.getDeviceAdvice();
    const auto profile = controller.getDeviceProfileName();
    const auto connection = controller.getDeviceConnection();
    const bool bluetooth = connection == Connection::Bluetooth || connection == Connection::BluetoothHandsFree;

    deviceName = controller.getOutputDeviceName();
    const auto onboard = controller.getOnboardEnhancement();
    askingEnhancement = onboard.offered && ! onboard.answered;
    // docs/13 S01: a published correction for this model, while the output has none.
    const auto* published = controller.getPublishedCorrection();
    const bool want = deviceName.isNotEmpty() && (profile.isNotEmpty() || bluetooth)
                      && (! adv.messages.empty() || askingEnhancement || published != nullptr) && deviceName != dismissedFor;

    headline = profile.isNotEmpty() ? profile : deviceName;
    if (const auto ct = connectionText (connection); ct.isNotEmpty())
        headline << kDot << ct;
    headline << kDot << "ceiling " << juce::String (adv.ceilingDbTp, 1) << " dBTP";
    advice = adv.messages.empty() ? juce::String() : juce::String::fromUTF8 (adv.messages.front().c_str());
    if (askingEnhancement)
        advice = "Is the headset's own enhancement on (Superhuman Hearing, on-board EQ or surround)?";
    else if (onboard.on)
        advice = "Headset enhancement is ON: Footsteps and Detail capped at 30 %, virtual surround off (Settings > Audio).";
    else if (published != nullptr)
        advice = "Published correction for the " + juce::String::fromUTF8 (published->model.c_str())
                 + ": see Settings > Correction."; // short: the button and the tooltip say the rest

    juce::String tip;
    for (const auto& m : adv.messages)
        tip << (tip.isEmpty() ? "" : "\n") << juce::String::fromUTF8 (m.c_str());
    if (published != nullptr)
        tip << (tip.isEmpty() ? "" : "\n") << EngineController::describePublishedCorrection (*published);
    setTooltip (tip);
    setDescription (headline + ". " + tip);

    // Offer the suggested preset only when it exists and is not already loaded.
    suggestedPreset = juce::String::fromUTF8 (adv.suggestedPreset.c_str());
    const bool offerPreset = ! askingEnhancement && suggestedPreset.isNotEmpty()
                             && controller.getPresetManager().findByName (suggestedPreset) != nullptr
                             && controller.getCurrentPresetName() != suggestedPreset;
    presetButton.setVisible (offerPreset);
    if (offerPreset)
    {
        presetButton.setButtonText ("Use " + suggestedPreset);
        presetButton.setTooltip ("Load the preset suggested for this device into the selected strip");
    }
    enhancementOnButton.setVisible (askingEnhancement);
    enhancementOffButton.setVisible (askingEnhancement);
    correctionButton.setVisible (published != nullptr && ! askingEnhancement);

    const bool changed = want != showing;
    showing = want;
    setVisible (want);
    resized();
    repaint();
    return changed;
}

void DeviceAdviceBanner::applySuggestedPreset()
{
    if (const auto* info = controller.getPresetManager().findByName (suggestedPreset))
    {
        juce::String error;
        if (! controller.loadPreset (*info, controller.getSelectedStrip(), error))
            juce::AlertWindow::showMessageBoxAsync (juce::MessageBoxIconType::WarningIcon, "Preset", error);
    }
    refresh();
}

void DeviceAdviceBanner::answerEnhancement (bool on)
{
    controller.setOnboardEnhancement (on); // broadcasts Change::Device: the owner refreshes the banner too
    if (refresh() && getParentComponent() != nullptr)
        getParentComponent()->resized();
}

void DeviceAdviceBanner::resized()
{
    auto r = getLocalBounds().reduced (6, 4);
    dismissButton.setBounds (r.removeFromRight (r.getHeight()));
    r.removeFromRight (6);
    detailsButton.setBounds (r.removeFromRight (74));
    if (enhancementOnButton.isVisible())
    {
        r.removeFromRight (6);
        enhancementOffButton.setBounds (r.removeFromRight (52));
        r.removeFromRight (6);
        enhancementOnButton.setBounds (r.removeFromRight (112));
    }
    if (correctionButton.isVisible())
    {
        r.removeFromRight (6);
        correctionButton.setBounds (r.removeFromRight (100));
    }
    if (presetButton.isVisible())
    {
        r.removeFromRight (6);
        const int w = juce::jlimit (90, 240, juce::roundToInt (juce::GlyphArrangement::getStringWidth (Theme::font (13.0f), presetButton.getButtonText())) + 28);
        presetButton.setBounds (r.removeFromRight (w));
    }
}

void DeviceAdviceBanner::paint (juce::Graphics& g)
{
    const auto bounds = getLocalBounds().toFloat().reduced (0.5f);
    const auto accent = Palette::amber;
    g.setColour (Palette::panelRaised);
    g.fillRoundedRectangle (bounds, Theme::kControlRadius);
    g.setColour (accent.withAlpha (0.45f));
    g.drawRoundedRectangle (bounds, Theme::kControlRadius, 1.0f);
    g.setColour (accent);
    g.fillRoundedRectangle (bounds.withWidth (4.0f), 2.0f);

    auto r = getLocalBounds().reduced (10, 0);
    drawHeadphones (g, r.removeFromLeft (22).toFloat().reduced (0.0f, 7.0f), accent);
    r.removeFromLeft (8);

    // Text stops before the leftmost visible button.
    int textRight = dismissButton.getX();
    for (auto* b : { &detailsButton, &presetButton, &enhancementOnButton, &enhancementOffButton, &correctionButton })
        if (b->isVisible())
            textRight = juce::jmin (textRight, b->getX());
    r.setRight (textRight - 10);

    const auto headFont = Theme::font (13.0f, true);
    const int headW = juce::jmin (r.getWidth(), juce::roundToInt (juce::GlyphArrangement::getStringWidth (headFont, headline)) + 2);
    g.setFont (headFont);
    g.setColour (Palette::text);
    g.drawText (headline, r.removeFromLeft (headW), juce::Justification::centredLeft, true);
    if (advice.isNotEmpty() && r.getWidth() > 60)
    {
        r.removeFromLeft (12);
        g.setFont (Theme::font (13.0f));
        g.setColour (Palette::muted);
        g.drawText (advice, r, juce::Justification::centredLeft, true);
    }
}
} // namespace flub::app::ui
