// The WASAPI half needs the stream JUCE opened, and JUCE's device class keeps
// it private. Rather than patch JUCE (it is fetched at configure time) this
// file includes JUCE's own WASAPI source again, the way juce_audio_devices.cpp
// does: every class in it is defined inline, so both copies are the same
// class, and the explicit template instantiation below names the private
// member (allowed for explicit instantiations, [temp.spec]). A JUCE update
// that renames it stops the build here; nothing fails silently.
#if defined(_WIN32)
    // The same switches as juce_audio_devices.cpp: they must come before any
    // JUCE header.
    #define JUCE_CORE_INCLUDE_COM_SMART_PTR 1
    #define JUCE_CORE_INCLUDE_NATIVE_HEADERS 1
    #define JUCE_EVENTS_INCLUDE_WIN32_MESSAGE_WINDOW 1
#endif
#include <juce_audio_devices/juce_audio_devices.h>

#include "OutputBufferProbe.h"
#include "PacedOutputDevice.h"

#if JUCE_WINDOWS && JUCE_WASAPI

#include <mmreg.h>

// The source ends with the definitions of SystemAudioVolume's functions,
// which juce_audio_devices.cpp already has: here they become another class's.
namespace juce
{
struct FlubUnusedSystemAudioVolume
{
    static float JUCE_CALLTYPE getGain();
    static bool JUCE_CALLTYPE setGain (float);
    static bool JUCE_CALLTYPE isMuted();
    static bool JUCE_CALLTYPE setMuted (bool);
};
} // namespace juce
#define SystemAudioVolume FlubUnusedSystemAudioVolume
#if defined(_MSC_VER)
    #pragma warning(push, 0)
    #pragma warning(disable : 4505) // unreferenced static functions
#endif
#include <juce_audio_devices/audio_io/juce_SampleRateHelpers.cpp>
#include <juce_audio_devices/native/juce_WASAPI_windows.cpp>
#if defined(_MSC_VER)
    #pragma warning(pop)
#endif
#undef SystemAudioVolume

namespace flub::platform
{
namespace
{
using WasapiDevice = juce::WasapiClasses::WASAPIAudioIODevice;
using WasapiOutput = juce::WasapiClasses::WASAPIOutputDevice;
using AudioClient = juce::IAudioClient; // JUCE's own declaration of the interface

struct OutputDeviceMember
{
    using Type = std::unique_ptr<WasapiOutput> WasapiDevice::*;
    friend Type privateMember (OutputDeviceMember);
};

template <typename Tag, typename Tag::Type member>
struct PrivateMember
{
    friend typename Tag::Type privateMember (Tag) { return member; }
};

template struct PrivateMember<OutputDeviceMember, &WasapiDevice::outputDevice>;

class WasapiProbe final : public OutputBufferProbe
{
public:
    explicit WasapiProbe (const juce::ComSmartPtr<AudioClient>& c) : client (c) {}

    int queuedFrames() noexcept override
    {
        UINT32 padding = 0;
        return SUCCEEDED (client->GetCurrentPadding (&padding)) ? static_cast<int> (padding) : -1;
    }

private:
    juce::ComSmartPtr<AudioClient> client;
};

// docs/11 E42e: the stream's own event is JUCE's too, but JUCE only waits on it
// while its block does not fit, on this same thread. An auto-reset event that
// was signalled twice tells of one pass: the pacer reads the queue after every
// wait, never the number of wake-ups.
class WasapiRoom final : public OutputRoom
{
public:
    WasapiRoom (const juce::ComSmartPtr<AudioClient>& c, HANDLE e, int frames) : client (c), event (e), buffer (frames) {}

    int bufferFrames() noexcept override { return buffer; }
    int queuedFrames() noexcept override
    {
        UINT32 padding = 0;
        return SUCCEEDED (client->GetCurrentPadding (&padding)) ? static_cast<int> (padding) : -1;
    }
    void waitForPass (int timeoutMs) noexcept override { WaitForSingleObject (event, static_cast<DWORD> (timeoutMs)); }
    void wake() noexcept override { SetEvent (event); }

private:
    juce::ComSmartPtr<AudioClient> client;
    HANDLE event; // the JUCE device's: the HoldingDevice around it goes first
    int buffer;
};

/** The shared-mode output stream of JUCE's device, or nullptr. */
WasapiOutput* sharedOutputOf (juce::AudioIODevice& device)
{
    auto* wasapi = dynamic_cast<WasapiDevice*> (&unwrapDevice (device));
    if (wasapi == nullptr)
        return nullptr;
    auto* output = (wasapi->*privateMember (OutputDeviceMember {})).get();
    return output != nullptr && output->client != nullptr && ! juce::WasapiClasses::isExclusiveMode (output->deviceMode) ? output : nullptr;
}
} // namespace

std::unique_ptr<OutputRoom> createOutputRoom (juce::AudioIODevice& device)
{
    auto* output = sharedOutputOf (device);
    if (output == nullptr || output->clientEvent == nullptr || output->numChannels <= 0)
        return nullptr;
    return std::make_unique<WasapiRoom> (output->client, output->clientEvent, static_cast<int> (output->actualBufferSize));
}

std::unique_ptr<OutputBufferProbe> createOutputBufferProbe (juce::AudioIODevice& device)
{
    auto* output = sharedOutputOf (device);
    if (output == nullptr)
        return nullptr;
    auto probe = std::make_unique<WasapiProbe> (output->client);
    return probe->queuedFrames() >= 0 ? std::move (probe) : nullptr;
}
} // namespace flub::platform

#else

namespace flub::platform
{
std::unique_ptr<OutputBufferProbe> createOutputBufferProbe (juce::AudioIODevice&) { return nullptr; }
std::unique_ptr<OutputRoom> createOutputRoom (juce::AudioIODevice&) { return nullptr; }
} // namespace flub::platform

#endif
