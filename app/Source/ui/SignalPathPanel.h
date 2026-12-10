// Flubsound Pro - Settings > Audio > SIGNAL PATH (docs/13 S15; docs/06 §6.11.1).
//
// Read only. For the output, the device input when a strip reads it, and the
// output endpoint of each app Flubsound captures, two lines each:
//
//   Output: Speakers (Stealth 600PC Gen 3)
//     Windows mixes at 48 kHz, 32-bit float, 2 ch; the device takes 48 kHz,
//     24-bit, 2 ch. Flubsound plays at 48 kHz: Windows does not resample.
//     Effects: allowed (Microsoft Audio Home Theater Effects). Spatial sound: off.
//
// The values come from platform::AudioEndpoints::querySignalPath (Windows:
// the endpoint's mix format, device format, FxProperties and spatial sound;
// macOS / Linux: "not available"). The panel never changes a setting; it
// says where Windows' own settings are. The Audio page refreshes it with the
// dialog's 2 Hz timer; the endpoints are read again when the device, its
// rate, the device input's use or the captured apps change, and every 10 s.
#pragma once

#include "engine/EngineController.h"
#include "platform/PlatformServices.h"

#include <juce_gui_basics/juce_gui_basics.h>

#include <functional>
#include <vector>

namespace flub::app::ui
{
class SignalPathPanel : public juce::Component, public juce::SettableTooltipClient
{
public:
    /** One endpoint to show. */
    struct Entry
    {
        enum class Role
        {
            Output,
            DeviceInput,
            AppCapture
        };
        Role role = Role::Output;
        juce::String label;        // "Output", "Device input", "Edge (Music strip)"
        juce::String deviceName;   // the audio layer's device name (Output / DeviceInput)
        juce::String endpointId;   // the OS endpoint id (AppCapture: where the app plays)
        double streamRate = 0.0;   // the rate Flubsound's stream / capture runs at
        bool operator== (const Entry&) const = default;
    };
    using Query = std::function<platform::EndpointSignalPath (const Entry&)>;

    explicit SignalPathPanel (EngineController& controller);

    /** Reads the endpoints again when the entries changed, `force`, or 10 s
        passed; relays out (getHeightForWidth) when the text changed. */
    void refresh (bool force = false);
    /** Replaces the platform query (tests: fake endpoints). */
    void setQuery (Query query);

    int getHeightForWidth (int width) const;
    const juce::String& getText() const noexcept { return text; }
    int getQueryCount() const noexcept { return queries; }

    /** The entries for the controller's current device, device input use and captures. */
    static std::vector<Entry> collectEntries (EngineController& controller);
    /** Two lines for one endpoint. deviceType: the audio layer's type name
        ("Windows Audio", "Windows Audio (Exclusive Mode)", "ASIO", ...). */
    static juce::String describe (const Entry& entry, const platform::EndpointSignalPath& path, const juce::String& deviceType);
    /** "48 kHz", "44.1 kHz". */
    static juce::String formatRate (double hz);

    void paint (juce::Graphics& g) override;
    void resized() override;

private:
    juce::TextLayout layoutText (const juce::String& t, int width) const;

    EngineController& controller;
    Query query;
    std::vector<Entry> shownEntries;
    juce::String shownType, text;
    double lastQuerySeconds = -1.0e9;
    int queries = 0;
    juce::Rectangle<int> titleArea, textArea;
    juce::TextLayout textLayout;
};
} // namespace flub::app::ui
