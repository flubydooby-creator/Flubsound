#include "SignalPathPanel.h"

#include "Theme.h"

#include <cmath>

namespace flub::app::ui
{
namespace
{
constexpr float kTextSize = 12.0f;
constexpr double kRequerySeconds = 10.0;

const char* const kIntroWindows = "What Windows does between Flubsound and each device. Read only: Windows' own settings are in Settings > "
                                  "System > Sound > (the device) > Properties (format, audio enhancements, spatial sound).";
const char* const kIntroOther = "What the system does between Flubsound and each device. Read only.";

juce::String formatBits (int bits, int validBits, bool isFloat)
{
    if (isFloat)
        return juce::String (bits) + "-bit float";
    if (validBits > 0 && validBits < bits)
        return juce::String (validBits) + "-bit (in " + juce::String (bits) + ")";
    return juce::String (bits) + "-bit";
}

juce::String formatMix (const platform::EndpointSignalPath& p)
{
    return SignalPathPanel::formatRate (p.mixRate) + ", " + formatBits (p.mixBits, p.mixBits, p.mixFloat) + ", " + juce::String (p.mixChannels) + " ch";
}

juce::String formatDevice (const platform::EndpointSignalPath& p)
{
    if (p.deviceRate <= 0.0)
        return "not readable";
    return SignalPathPanel::formatRate (p.deviceRate) + ", " + formatBits (p.deviceBits, p.deviceValidBits, p.deviceFloat) + ", "
           + juce::String (p.deviceChannels) + " ch";
}

bool sameRate (double a, double b) { return std::abs (a - b) < 0.5; }

juce::String effectsText (const platform::EndpointSignalPath& p)
{
    using E = platform::EndpointSignalPath::Effects;
    switch (p.effects)
    {
        case E::None: return "none installed";
        case E::Off: return "installed, switched off (Audio enhancements: Off)";
        case E::Allowed: return "allowed to run (" + juce::String (p.effectsName) + ")";
        case E::Unknown: break;
    }
    return "not readable";
}

juce::String spatialText (const platform::EndpointSignalPath& p)
{
    using S = platform::EndpointSignalPath::Spatial;
    switch (p.spatial)
    {
        case S::Off: return "off";
        case S::On: return "ON (a spatial sound format renders this output)";
        case S::Unknown: break;
    }
    return "not readable";
}
} // namespace

SignalPathPanel::SignalPathPanel (EngineController& c)
    : controller (c)
{
    setTitle ("Signal path");
    setTooltip ("Read only: what the operating system does between Flubsound and each device - its mix format, whether it resamples, "
                "and its own effects. Flubsound never changes these settings.");
    query = [] (const Entry& e)
    {
        if (e.role == Entry::Role::AppCapture)
            return platform::AudioEndpoints::querySignalPathById (e.endpointId.toStdString());
        return platform::AudioEndpoints::querySignalPath (e.deviceName.toStdString(), e.role == Entry::Role::DeviceInput);
    };
    refresh (true);
}

void SignalPathPanel::setQuery (Query q)
{
    query = std::move (q);
    refresh (true);
}

juce::String SignalPathPanel::formatRate (double hz)
{
    if (! (hz > 0.0))
        return "-";
    const double k = hz / 1000.0;
    if (std::abs (k - std::round (k)) < 0.0005)
        return juce::String (juce::roundToInt (k)) + " kHz";
    auto s = juce::String (k, 2);
    if (s.endsWithChar ('0'))
        s = s.dropLastCharacters (1);
    return s + " kHz";
}

std::vector<SignalPathPanel::Entry> SignalPathPanel::collectEntries (EngineController& controller)
{
    std::vector<Entry> entries;
    auto& manager = controller.getDeviceManager();
    auto* device = manager.getCurrentAudioDevice();
    if (device == nullptr)
        return entries;
    const auto setup = manager.getAudioDeviceSetup();
    const double rate = device->getCurrentSampleRate();

    Entry output;
    output.role = Entry::Role::Output;
    output.label = "Output";
    output.deviceName = setup.outputDeviceName.isNotEmpty() ? setup.outputDeviceName : device->getName();
    output.streamRate = rate;
    entries.push_back (output);

    // The device input only when a strip reads it (docs/13 S15 (d)).
    if (controller.getLatencyInfo().deviceInputUsed && setup.inputDeviceName.isNotEmpty())
    {
        Entry input;
        input.role = Entry::Role::DeviceInput;
        input.label = "Device input";
        input.deviceName = setup.inputDeviceName;
        input.streamRate = rate;
        entries.push_back (input);
    }

    for (const auto& stream : controller.getCaptureStreams())
    {
        if (stream.endpointId.isEmpty())
            continue;
        Entry capture;
        capture.role = Entry::Role::AppCapture;
        capture.label = (stream.appName.isNotEmpty() ? stream.appName : juce::String ("An app")) + " (" + stream.stripName + " strip)";
        capture.endpointId = stream.endpointId;
        capture.streamRate = stream.info.sampleRate;
        entries.push_back (capture);
    }
    return entries;
}

juce::String SignalPathPanel::describe (const Entry& entry, const platform::EndpointSignalPath& path, const juce::String& deviceType)
{
    const bool capture = entry.role == Entry::Role::AppCapture;
    const bool input = entry.role == Entry::Role::DeviceInput;
    const auto name = path.name.empty() ? (capture ? juce::String ("its output") : entry.deviceName) : juce::String (path.name);
    juce::String t = entry.label + (capture ? " plays to " : ": ") + name + "\n";

    if (! capture && deviceType == "ASIO")
        return t + "ASIO: the driver gets Flubsound's stream directly; Windows' mix, resampler and effects are not on this path.";
    if (! path.known)
        return t + "Not available: " + juce::String (path.error.empty() ? "the endpoint could not be read" : path.error) + ".";
    if (! capture && deviceType.contains ("Exclusive"))
        return t + "Exclusive mode: Flubsound's " + formatRate (entry.streamRate) + " stream goes straight to the device ("
               + formatDevice (path) + "); Windows' mix, resampler, effects and spatial sound are not on this path.";

    // Shared mode: Windows mixes at the mix format and converts between it
    // and each stream (AUTOCONVERTPCM) and the device.
    const bool resampled = entry.streamRate > 0.0 && ! sameRate (entry.streamRate, path.mixRate);
    if (input)
        t << "Windows captures at " << formatMix (path) << " (the device: " << formatDevice (path) << "). Flubsound records at "
          << formatRate (entry.streamRate) << ": ";
    else if (capture)
        t << "Windows mixes the app at " << formatMix (path) << " (the device: " << formatDevice (path) << "). Flubsound captures at "
          << formatRate (entry.streamRate) << ": ";
    else
        t << "Windows mixes at " << formatMix (path) << "; the device takes " << formatDevice (path) << ". Flubsound plays at "
          << formatRate (entry.streamRate) << ": ";
    if (entry.streamRate <= 0.0)
        t << "not running.";
    else if (! resampled)
        t << "Windows does not resample.";
    else if (entry.role == Entry::Role::Output)
        t << "Windows resamples " << formatRate (entry.streamRate) << " -> " << formatRate (path.mixRate) << ".";
    else
        t << "Windows resamples " << formatRate (path.mixRate) << " -> " << formatRate (entry.streamRate) << ".";
    if (path.deviceRate > 0.0 && ! sameRate (path.deviceRate, path.mixRate))
        t << " The mix is converted again to the device's " << formatRate (path.deviceRate) << ".";

    t << "\nEffects: " << effectsText (path);
    if (! path.capture)
        t << ". Spatial sound: " << spatialText (path);
    return t + ".";
}

void SignalPathPanel::refresh (bool force)
{
    auto entries = collectEntries (controller);
    juce::String type;
    if (auto* t = controller.getDeviceManager().getCurrentDeviceTypeObject())
        type = t->getTypeName();
    const double now = juce::Time::getMillisecondCounterHiRes() / 1000.0;
    if (! force && entries == shownEntries && type == shownType && now - lastQuerySeconds < kRequerySeconds)
        return;
    lastQuerySeconds = now;
    shownEntries = entries;
    shownType = type;

    juce::StringArray blocks;
    blocks.add (platform::AudioEndpoints::canReadSignalPath() ? kIntroWindows : kIntroOther);
    if (entries.empty())
        blocks.add ("No audio device is open.");
    for (const auto& e : entries)
    {
        ++queries;
        blocks.add (describe (e, query ? query (e) : platform::EndpointSignalPath {}, type));
    }
    const auto joined = blocks.joinIntoString ("\n\n");
    if (joined == text)
        return;
    text = joined;
    setDescription (text);
    resized();
    repaint();
}

juce::TextLayout SignalPathPanel::layoutText (const juce::String& t, int width) const
{
    // The intro faint; each block's first line (the endpoint) brighter than its details.
    juce::AttributedString s;
    s.setWordWrap (juce::AttributedString::byWord);
    juce::StringArray paragraphs;
    for (auto rest = t;;)
    {
        const int gap = rest.indexOf ("\n\n");
        if (gap < 0)
        {
            paragraphs.add (rest);
            break;
        }
        paragraphs.add (rest.substring (0, gap));
        rest = rest.substring (gap + 2);
    }
    for (int b = 0; b < paragraphs.size(); ++b)
    {
        if (b > 0)
            s.append ("\n\n", Theme::font (5.0f), Palette::text);
        const auto lines = juce::StringArray::fromLines (paragraphs[b]);
        for (int i = 0; i < lines.size(); ++i)
        {
            if (i > 0)
                s.append ("\n", Theme::font (kTextSize), Palette::text);
            const auto colour = b == 0 ? Palette::faint.brighter (0.2f) : i == 0 ? Palette::text.withAlpha (0.92f) : Palette::text.withAlpha (0.75f);
            s.append (lines[i], Theme::font (b == 0 ? 11.5f : kTextSize, b > 0 && i == 0), colour);
        }
    }
    juce::TextLayout layout;
    layout.createLayout (s, static_cast<float> (juce::jmax (80, width)));
    return layout;
}

int SignalPathPanel::getHeightForWidth (int width) const
{
    const int w = juce::jmax (80, width - 24);
    return 22 + 8 + static_cast<int> (std::ceil (layoutText (text, w).getHeight())) + 12;
}

void SignalPathPanel::resized()
{
    auto r = getLocalBounds();
    titleArea = r.removeFromTop (22);
    r.removeFromTop (8);
    textArea = r.reduced (12, 0);
    textLayout = layoutText (text, textArea.getWidth());
}

void SignalPathPanel::paint (juce::Graphics& g)
{
    Theme::drawCaption (g, "SIGNAL PATH", titleArea.withTrimmedLeft (10).toFloat(), Palette::muted);
    g.setColour (Palette::border);
    g.fillRect (titleArea.getX() + 10, titleArea.getBottom() - 1, titleArea.getWidth() - 10, 1);
    textLayout.draw (g, textArea.toFloat());
}
} // namespace flub::app::ui
