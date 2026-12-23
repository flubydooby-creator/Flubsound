// Flubsound Pro - the words for the engine's dropout counts (docs/13 S12),
// shared by the header's tooltip, Settings and the diagnostics, so each
// figure is called what it is everywhere:
//   output underruns     the device ran out of sound and played a gap: what
//                        is heard (EngineStatus::outputUnderruns);
//   xruns                a device's own count, of what it calls one (ALSA,
//                        the PipeWire node, ASIO);
//   microphone glitches  gaps in the device's input stream, which is what
//                        JUCE's WASAPI xrun count is: nothing of the output.
#pragma once

#include "AudioEngineHost.h"

namespace flub::app::dropouts
{
inline juce::String counted (uint64_t n, const char* one, const char* many)
{
    return juce::String (static_cast<juce::int64> (n)) + " " + (n == 1 ? one : many);
}

/** The count behind the header's "N xr" is known: measured at the output, or
    the device's own (never the microphone's). */
inline bool isCounted (const EngineStatus& s) noexcept
{
    return s.outputUnderruns.measured || (s.xruns >= 0 && ! s.xrunsAreMicrophone);
}

inline uint64_t count (const EngineStatus& s) noexcept
{
    return s.outputUnderruns.measured ? s.outputUnderruns.count : static_cast<uint64_t> (std::max (0, s.xruns));
}

/** "2 output underruns (24.0 ms of sound lost)", "0 output underruns". */
inline juce::String describeOutputUnderruns (uint64_t underruns, double lostMs)
{
    auto t = counted (underruns, "output underrun", "output underruns");
    if (underruns > 0)
        t << " (" << juce::String (lostMs, 1) << " ms of sound lost)";
    return t;
}

/** "3 microphone glitches", empty when the device has no input or counts
    something else. */
inline juce::String describeMicrophone (const EngineStatus& s)
{
    return s.xrunsAreMicrophone && s.xruns >= 0 ? counted (static_cast<uint64_t> (s.xruns), "microphone glitch", "microphone glitches")
                                                : juce::String();
}

/** One line for Settings > Audio: what is counted since the device started,
    or that nothing is. Empty without a device. */
inline juce::String describeForSettings (const EngineStatus& s)
{
    if (! s.deviceOpen)
        return {};
    juce::String t;
    if (s.outputUnderruns.measured)
        t << "Dropouts since the device started: " << describeOutputUnderruns (s.outputUnderruns.count, s.outputUnderruns.lostMs) << ".";
    else if (isCounted (s))
        t << "Dropouts since the device started: " << counted (count (s), "xrun", "xruns") << " by the device's own count.";
    else
        t << "Dropouts: this device type does not say when the output ran dry.";
    if (const auto mic = describeMicrophone (s); mic.isNotEmpty())
        t << " " << mic << " (gaps in the input, not in what you hear).";
    return t;
}

/** The longest text describeForSettings() gives, for a line whose height
    must not change with the numbers. */
inline juce::String longestForSettings()
{
    EngineStatus s;
    s.deviceOpen = s.outputUnderruns.measured = s.xrunsAreMicrophone = true;
    s.outputUnderruns.count = 88888;
    s.outputUnderruns.lostMs = 888888.8;
    s.xruns = 88888;
    return describeForSettings (s);
}
} // namespace flub::app::dropouts
