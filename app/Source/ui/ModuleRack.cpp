#include "ModuleRack.h"

#include "Theme.h"

#include <algorithm>
#include <cmath>

namespace flub::app::ui
{
using namespace flub::param;

ModuleRack::ModuleRack (EngineController& c)
    : controller (c),
      binder ([this] { return &controller.getSelectedParams(); },
              [this] { return &controller.getChain (controller.getSelectedStrip()); }),
      listenMatch (c, [this] { return estimatorProvider != nullptr ? estimatorProvider() : nullptr; })
{
    setTitle ("Module rack");
    setWantsKeyboardFocus (false);

    viewport.setViewedComponent (&content, false);
    viewport.setScrollBarsShown (false, true);
    viewport.setScrollBarThickness (10);
    viewport.getHorizontalScrollBar().addListener (this);
    addAndMakeVisible (viewport);

    for (const auto& d : ModuleDescriptor::all())
    {
        auto card = std::make_unique<ModuleCard> (d, binder);
        card->onExpandRequested = [this] (ModuleCard& which, bool shouldExpand) { expand (which, shouldExpand); };
        card->onListen = [this, enableId = d.enableId] (bool listen)
        {
            if (listen)
                listenStrip = controller.getSelectedStrip();
            controller.setAuditionBypass (listenStrip, enableId, listen);
            listenMatch.listen (listenStrip, enableId, listen);
        };
        card->onListenHover = [this, enableId = d.enableId] { listenMatch.prepare (controller.getSelectedStrip(), enableId); };
        // Δ: the module's own delta on the selected strip (docs/13 S08).
        card->onDelta = [this, enableId = d.enableId] (bool on)
        {
            if (on)
                deltaStrip = controller.getSelectedStrip();
            controller.setModuleDeltaListen (deltaStrip, enableId, on);
        };
        if (d.banding == ModuleDescriptor::Banding::Eq)
            card->onBandChanged = [this] (int band)
            {
                if (onEqBandSelected != nullptr)
                    onEqBandSelected (band);
            };
        content.addAndMakeVisible (*card);
        order.push_back (card.get());
        cards.push_back (std::move (card));
    }
}

std::vector<juce::String> ModuleRack::relevanceOrder (ModeValue mode, int stripChannels, bool quality)
{
    const bool surround = stripChannels > 2;
    std::vector<juce::String> ids;
    if (mode == ModeValue::Gaming)
    {
        if (surround)
            ids.push_back ("virt");
        for (const char* id : { "dyneq", "clarity", "spatial", "comp", "bass", "max", "eq", "sat" })
            ids.push_back (id);
    }
    else
    {
        ids.push_back ("eq");
        if (surround)
            ids.push_back ("virt");
        for (const char* id : { "bass", "clarity", "spatial", "sat", "comp", "max", "dyneq" })
            ids.push_back (id);
    }
    if (! surround)
        ids.push_back ("virt"); // nothing to render on a stereo strip
    if (quality)
        ids.push_back ("gate"); // only the Quality chain runs the gate
    return ids;
}

std::vector<ModuleCard*> ModuleRack::getShownCards() const
{
    if (expandedCard != nullptr)
        return { expandedCard };
    return order;
}

ModuleRack::~ModuleRack()
{
    viewport.getHorizontalScrollBar().removeListener (this);
    cards.clear(); // unbinds from the binder while it is still alive
}

void ModuleRack::updateFromEngine()
{
    auto& store = controller.getSelectedParams();
    const int strip = controller.getSelectedStrip();
    const auto& chain = controller.getChain (strip);
    const bool quality = static_cast<int> (std::lround (store.get (LatencyProfile))) == static_cast<int> (LatencyProfileValue::Quality);
    const bool surround = controller.getStripChannels (strip) > 2;

    // Relevance order and the cards the profile leaves out (docs/11 E39).
    const auto mode = store.get (Mode) >= 0.5f ? ModeValue::Gaming : ModeValue::Music;
    std::vector<ModuleCard*> wanted;
    for (const auto& id : relevanceOrder (mode, controller.getStripChannels (strip), quality))
        for (auto& card : cards)
            if (card->getDescriptor().id == id)
                wanted.push_back (card.get());
    if (wanted != order)
    {
        order = std::move (wanted);
        if (expandedCard != nullptr && std::find (order.begin(), order.end(), expandedCard) == order.end())
            collapse();
        for (auto& card : cards)
            card->setVisible (expandedCard == nullptr ? std::find (order.begin(), order.end(), card.get()) != order.end()
                                                      : card.get() == expandedCard);
        resized();
    }

    // The cards' readings (docs/11 E07 / E05 / E14): the Smoothness cut, the
    // named maximizer style, the Tube colour Warmth chose.
    const float smoothCut = chain.getSmoothnessCutDb();
    juce::String style;
    if (const int styleIndex = static_cast<int> (std::lround (store.get (MaxStyle))); styleIndex != static_cast<int> (MaxStyleValue::Custom))
    {
        const auto& choices = layout()[static_cast<size_t> (MaxStyle)].choices;
        style = juce::String (choices[static_cast<size_t> (juce::jlimit (0, static_cast<int> (choices.size()) - 1, styleIndex))]);
    }
    const bool tube = WarmthColour::of ([&store] (int id) { return store.get (id); }, [&chain] (int id) { return chain.effectiveValue (id); }).kind
                      == WarmthColour::Kind::Tube;

    const bool virtualiserIdle = isVirtualiserIdle != nullptr && isVirtualiserIdle(); // docs/13 S09
    for (auto& card : cards)
    {
        const int enableId = card->getDescriptor().enableId;
        ModuleCard::State s;
        s.baseOn = store.get (enableId) >= 0.5f;
        s.effectiveOn = chain.effectiveValue (enableId) >= 0.5f;
        s.gateInactiveProfile = ! quality;
        s.virtualizerNeedsSurround = ! surround;
        s.virtualizerIdle = virtualiserIdle;
        s.smoothnessCutDb = std::isfinite (smoothCut) ? juce::jmin (0.0f, smoothCut) : 0.0f;
        s.maxStyle = style;
        s.tubeByWarmth = tube;
        s.studioMonitors = controller.getStudioMonitorsState (strip);
        if (card->getDeltaButton().isListening())
        {
            const auto delta = controller.getDeltaReadout (deltaStrip);
            s.deltaReadout = formatDeltaReadout (delta.rmsDb, delta.peakDb);
        }
        card->setState (s);
    }
}

void ModuleRack::releaseListening()
{
    for (auto& card : cards)
    {
        card->stopListening();
        card->stopDelta();
    }
    listenMatch.reset(); // the session's trim goes with it
}

void ModuleRack::scrollToCard (const juce::String& id)
{
    for (auto* card : order)
        if (card->getDescriptor().id == id)
            viewport.setViewPosition (juce::jlimit (0, juce::jmax (0, content.getWidth() - viewport.getWidth()), card->getX() - 10), 0);
}

void ModuleRack::setSelectedEqBand (int band)
{
    if (band < 0)
        return;
    for (auto& card : cards)
        if (card->getDescriptor().banding == ModuleDescriptor::Banding::Eq)
            card->setBand (band);
}

void ModuleRack::expand (ModuleCard& card, bool shouldExpand)
{
    if (shouldExpand)
    {
        if (expandedCard != nullptr && expandedCard != &card)
            expandedCard->setExpanded (false);
        expandedCard = &card;
        card.setExpanded (true);
    }
    else
    {
        card.setExpanded (false);
        if (expandedCard == &card)
            expandedCard = nullptr;
    }

    for (auto& c : cards)
        c->setVisible (expandedCard == nullptr ? std::find (order.begin(), order.end(), c.get()) != order.end() : c.get() == expandedCard);
    viewport.setScrollBarsShown (false, expandedCard == nullptr);
    resized();
    if (onLayoutModeChanged != nullptr)
        onLayoutModeChanged();
}

void ModuleRack::collapse()
{
    if (expandedCard != nullptr)
        expand (*expandedCard, false);
}

bool ModuleRack::keyPressed (const juce::KeyPress& key)
{
    if (key == juce::KeyPress::escapeKey && expandedCard != nullptr)
    {
        collapse();
        return true;
    }
    return false;
}

void ModuleRack::paint (juce::Graphics&)
{
}

void ModuleRack::paintOverChildren (juce::Graphics& g)
{
    // Edge fades hint at cards scrolled out of view.
    if (expandedCard != nullptr || content.getWidth() <= viewport.getWidth())
        return;
    const float fade = 36.0f;
    const auto area = viewport.getBounds().toFloat().withTrimmedBottom (static_cast<float> (viewport.getScrollBarThickness()) + 2.0f);
    const int x = viewport.getViewPositionX();
    if (x > 0)
    {
        g.setGradientFill (juce::ColourGradient (Palette::background, area.getX(), 0.0f, Palette::background.withAlpha (0.0f), area.getX() + fade, 0.0f, false));
        g.fillRect (area.withWidth (fade));
    }
    if (x + viewport.getWidth() < content.getWidth())
    {
        g.setGradientFill (juce::ColourGradient (Palette::background.withAlpha (0.0f), area.getRight() - fade, 0.0f, Palette::background, area.getRight(), 0.0f,
                                                 false));
        g.fillRect (area.withLeft (area.getRight() - fade));
    }
}

void ModuleRack::resized()
{
    viewport.setBounds (getLocalBounds());

    if (expandedCard != nullptr)
    {
        content.setBounds (0, 0, viewport.getWidth(), viewport.getHeight());
        expandedCard->setBounds (content.getLocalBounds());
        viewport.setViewPosition (0, 0);
        return;
    }

    // Row of cards; the scrollbar sits under them when they do not fit.
    int total = 0;
    for (auto* c : order)
        total += c->getPreferredWidth() + 10;
    total -= 10;

    const bool fits = total <= viewport.getWidth();
    const int height = viewport.getHeight() - (fits ? 0 : viewport.getScrollBarThickness() + 4);
    // When everything fits, spread the spare width over the cards.
    const int n = static_cast<int> (order.size());
    const float stretch = fits && total > 0 ? static_cast<float> (viewport.getWidth() + 10 - n * 10) / static_cast<float> (total + 10 - n * 10) : 1.0f;
    int x = 0;
    for (auto* c : order)
    {
        const int w = juce::roundToInt (static_cast<float> (c->getPreferredWidth()) * stretch);
        c->setBounds (x, 0, w, height);
        x += w + 10;
    }
    content.setBounds (0, 0, juce::jmax (viewport.getWidth(), x - 10), height);
}
} // namespace flub::app::ui
