// Flubsound Pro - a shared-mode Windows output that is not kept full
// (docs/11 E42e).
//
// JUCE's WASAPI device renders its next block as soon as the last one is
// written and then waits until it fits: Windows' shared buffer (about two
// periods) stays full, and every block waits in it for as long. This wrapper
// sits between JUCE's device and the application: it is the same device, with
// the same names, sizes and formats, but it holds each callback back until
// the engine/OutputPacer.h says the device has taken enough. What is played,
// opened, closed and reported stays JUCE's own.
//
// HoldingDevice    the wrapper (an AudioIODevice around an AudioIODevice)
// HoldingType      the wrapper of JUCE's device type: same type name, its
//                  devices are HoldingDevices
// OutputRoom       what the wrapper needs of the stream: how much is queued,
//                  and a wait for the device's next pass. On Windows the
//                  stream's own audio client and event (createOutputRoom);
//                  tests give a simulated one.
// PacedDeviceManager  juce::AudioDeviceManager with both shared-mode Windows
//                  Audio types wrapped. Everything else is JUCE's.
//
// Threads. The wait happens on JUCE's audio thread inside the device's
// callback, before the application's callback is entered (so no lock of
// juce::AudioDeviceManager is held, and its load measurement does not see
// it). JUCE holds the device's own start / stop lock meanwhile: stop() and
// close() therefore end the wait first. A wait always ends: after
// kMaxWaitPeriods periods + kWaitSlackMs without a pass (a device that hangs,
// or was removed) the callback runs anyway, as JUCE would have run it.
//
// Lifetime of the room. It holds the stream (on Windows a reference to its
// audio client), and Windows keeps a stream alive for as long as anyone does:
// JUCE's next open() of the same device with another buffer size then fails.
// So the room is gone as soon as JUCE's device has stopped, before JUCE closes
// the stream: innerStopped() lets no further callback in, waits for the one
// that runs, tells the application, and drops it. JUCE's loop may run one
// callback more after its stop() has returned; that one is silent and touches
// nothing here.
//
// When there is no room object (exclusive mode, a failed query, another kind
// of device) nothing is held back: the wrapper only forwards.
#pragma once

#include "engine/OutputPacer.h"

#include <juce_audio_devices/juce_audio_devices.h>

#include <atomic>
#include <functional>
#include <memory>

namespace flub::platform
{
class OutputRoom
{
public:
    virtual ~OutputRoom() = default;
    /** The stream's whole buffer, frames. */
    virtual int bufferFrames() noexcept = 0;
    /** Frames queued now; < 0 when the query failed. Audio thread. */
    virtual int queuedFrames() noexcept = 0;
    /** Waits for the device's next pass, at most `timeoutMs`. Audio thread. */
    virtual void waitForPass (int timeoutMs) noexcept = 0;
    /** Ends a wait at once. Any thread. */
    virtual void wake() noexcept = 0;
    /** The clock of the device's rhythm, ns (the steady clock; tests bring their own). */
    virtual uint64_t nowNs() noexcept;
};

using OutputRoomFactory = std::function<std::unique_ptr<OutputRoom> (juce::AudioIODevice&)>;

/** The room of an open shared-mode WASAPI output, else nullptr. */
std::unique_ptr<OutputRoom> createOutputRoom (juce::AudioIODevice& device);

/** The device JUCE opened: `device` itself, or what a HoldingDevice wraps. */
juce::AudioIODevice& unwrapDevice (juce::AudioIODevice& device) noexcept;

class HoldingDevice final : public juce::AudioIODevice
{
public:
    HoldingDevice (std::unique_ptr<juce::AudioIODevice> innerDevice, OutputRoomFactory roomFactory);
    ~HoldingDevice() override;

    juce::AudioIODevice& getInner() const noexcept { return *inner; }

    /** The pacer while the stream has room to hold a callback back, else
        nullptr. For the callback (from its audioDeviceAboutToStart to its
        audioDeviceStopped) and the thread that opens and closes the device. */
    flub::app::OutputPacer* getPacer() noexcept { return room != nullptr ? &pacer : nullptr; }

    static constexpr int kMaxWaitPeriods = 4;
    static constexpr double kWaitSlackMs = 100.0;

    // ---- juce::AudioIODevice ------------------------------------------------
    juce::StringArray getOutputChannelNames() override { return inner->getOutputChannelNames(); }
    juce::StringArray getInputChannelNames() override { return inner->getInputChannelNames(); }
    std::optional<juce::BigInteger> getDefaultOutputChannels() const override { return inner->getDefaultOutputChannels(); }
    std::optional<juce::BigInteger> getDefaultInputChannels() const override { return inner->getDefaultInputChannels(); }
    juce::Array<double> getAvailableSampleRates() override { return inner->getAvailableSampleRates(); }
    juce::Array<int> getAvailableBufferSizes() override { return inner->getAvailableBufferSizes(); }
    int getDefaultBufferSize() override { return inner->getDefaultBufferSize(); }
    juce::String open (const juce::BigInteger& inputs, const juce::BigInteger& outputs, double sampleRate, int bufferSize) override;
    void close() override;
    bool isOpen() override { return inner->isOpen(); }
    void start (juce::AudioIODeviceCallback* callback) override;
    void stop() override;
    bool isPlaying() override { return inner->isPlaying(); }
    juce::String getLastError() override { return inner->getLastError(); }
    int getCurrentBufferSizeSamples() override { return inner->getCurrentBufferSizeSamples(); }
    double getCurrentSampleRate() override { return inner->getCurrentSampleRate(); }
    int getCurrentBitDepth() override { return inner->getCurrentBitDepth(); }
    juce::BigInteger getActiveOutputChannels() const override { return inner->getActiveOutputChannels(); }
    juce::BigInteger getActiveInputChannels() const override { return inner->getActiveInputChannels(); }
    int getOutputLatencyInSamples() override { return inner->getOutputLatencyInSamples(); }
    int getInputLatencyInSamples() override { return inner->getInputLatencyInSamples(); }
    juce::AudioWorkgroup getWorkgroup() const override { return inner->getWorkgroup(); }
    bool hasControlPanel() const override { return inner->hasControlPanel(); }
    bool showControlPanel() override { return inner->showControlPanel(); }
    bool setAudioPreprocessingEnabled (bool on) override { return inner->setAudioPreprocessingEnabled (on); }
    int getXRunCount() const noexcept override { return inner->getXRunCount(); }

private:
    /** What JUCE's device calls. */
    struct Proxy final : juce::AudioIODeviceCallback
    {
        explicit Proxy (HoldingDevice& d) : owner (d) {}
        void audioDeviceIOCallbackWithContext (const float* const* in, int numIn, float* const* out, int numOut, int numSamples,
                                               const juce::AudioIODeviceCallbackContext& context) override;
        void audioDeviceAboutToStart (juce::AudioIODevice*) override { owner.innerAboutToStart(); }
        void audioDeviceStopped() override { owner.innerStopped(); }
        void audioDeviceError (const juce::String& message) override;
        HoldingDevice& owner;
    };

    void innerAboutToStart();
    void innerStopped();
    /** Audio thread: until the pacer lets the next callback run. -> frames
        queued; < 0 when the pacer is not to count this callback (the queue is
        not known, or the wait ended because the device stops). */
    int holdBack (int numSamples) noexcept;
    void release() noexcept;

    std::unique_ptr<juce::AudioIODevice> inner;
    const OutputRoomFactory makeRoom;
    Proxy proxy { *this };
    // Of the last start(), also after stop() (as JUCE's own device: see start()).
    std::atomic<juce::AudioIODeviceCallback*> target { nullptr };
    // A callback enters with callbackBusy set and leaves again unless it is
    // admitted; the stopping thread clears admitted and then waits for
    // callbackBusy (both seq_cst: one of the two sees the other).
    std::atomic<bool> admitted { false }, callbackBusy { false };
    std::unique_ptr<OutputRoom> room;              // from the inner device's start to its stop; the audio thread's while callbackBusy
    juce::SpinLock roomLock;                       // release() from another thread against a new room
    flub::app::OutputPacer pacer;
    double periodMs = 10.0;
    std::atomic<bool> released { true }; // no waiting (stopping)

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (HoldingDevice)
};

class HoldingType final : public juce::AudioIODeviceType, private juce::AudioIODeviceType::Listener
{
public:
    HoldingType (std::unique_ptr<juce::AudioIODeviceType> innerType, OutputRoomFactory roomFactory);
    ~HoldingType() override;

    void scanForDevices() override { inner->scanForDevices(); }
    juce::StringArray getDeviceNames (bool inputs) const override { return inner->getDeviceNames (inputs); }
    int getDefaultDeviceIndex (bool forInput) const override { return inner->getDefaultDeviceIndex (forInput); }
    int getIndexOfDevice (juce::AudioIODevice* device, bool asInput) const override
    {
        return inner->getIndexOfDevice (device != nullptr ? &unwrapDevice (*device) : nullptr, asInput);
    }
    bool hasSeparateInputsAndOutputs() const override { return inner->hasSeparateInputsAndOutputs(); }
    juce::AudioIODevice* createDevice (const juce::String& outputName, const juce::String& inputName) override;

private:
    void audioDeviceListChanged() override { callDeviceChangeListeners(); }

    std::unique_ptr<juce::AudioIODeviceType> inner;
    const OutputRoomFactory makeRoom;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (HoldingType)
};

/** Puts a HoldingType in the place of every shared-mode Windows Audio type. */
class PacedDeviceManager final : public juce::AudioDeviceManager
{
public:
    void createAudioDeviceTypes (juce::OwnedArray<juce::AudioIODeviceType>& types) override;
    /** "Windows Audio" or "Windows Audio (Low Latency Mode)". */
    static bool isSharedWindowsType (const juce::String& typeName) noexcept;
};
} // namespace flub::platform
