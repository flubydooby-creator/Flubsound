// Flubsound Pro - how many frames an open output device still has queued
// (docs/13 S12), for engine/OutputUnderrunMeter.h.
//
// JUCE counts no output underrun on Windows, and does not expose the stream's
// audio client. The probe reads IAudioClient::GetCurrentPadding of the very
// stream JUCE plays through, a call JUCE's own loop makes on the same thread
// for every block it writes (measured on the owner's PC while it was busy:
// 2.5 us, 99 % of 2000 calls under 6.3 us; docs/13 S12).
//
// Only shared-mode WASAPI ("Windows Audio" and "Windows Audio (Low Latency
// Mode)") has one: in exclusive mode the padding of an event-driven stream is
// the whole buffer by design, and the other device types either count their
// own underruns (ALSA, the PipeWire node) or report nothing.
#pragma once

#include <memory>

namespace juce
{
class AudioIODevice;
}

namespace flub::platform
{
class OutputBufferProbe
{
public:
    virtual ~OutputBufferProbe() = default;

    /** Frames queued in the output stream's buffer now, or < 0 when the query
        failed (the device was removed). Called on the audio thread. */
    virtual int queuedFrames() noexcept = 0;
};

/** A probe for `device` (open), or nullptr when its underruns cannot be read
    this way. The probe keeps the stream's audio client alive: release it when
    the device stops. Any thread but the audio thread. */
std::unique_ptr<OutputBufferProbe> createOutputBufferProbe (juce::AudioIODevice& device);
} // namespace flub::platform
