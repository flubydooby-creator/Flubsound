#include "PacedOutputDevice.h"

#include <chrono>
#include <cmath>

namespace flub::platform
{
uint64_t OutputRoom::nowNs() noexcept
{
    return static_cast<uint64_t> (
        std::chrono::duration_cast<std::chrono::nanoseconds> (std::chrono::steady_clock::now().time_since_epoch()).count());
}

juce::AudioIODevice& unwrapDevice (juce::AudioIODevice& device) noexcept
{
    auto* holding = dynamic_cast<HoldingDevice*> (&device);
    return holding != nullptr ? holding->getInner() : device;
}

// =============================================================================
HoldingDevice::HoldingDevice (std::unique_ptr<juce::AudioIODevice> innerDevice, OutputRoomFactory roomFactory)
    : juce::AudioIODevice (innerDevice->getName(), innerDevice->getTypeName()), inner (std::move (innerDevice)), makeRoom (std::move (roomFactory))
{
}

HoldingDevice::~HoldingDevice()
{
    release();
    inner->stop();
    inner->close();
    inner.reset(); // before the proxy it calls
}

juce::String HoldingDevice::open (const juce::BigInteger& inputs, const juce::BigInteger& outputs, double sampleRate, int bufferSize)
{
    release();
    return inner->open (inputs, outputs, sampleRate, bufferSize);
}

void HoldingDevice::close()
{
    release();
    inner->close();
}

void HoldingDevice::start (juce::AudioIODeviceCallback* callback)
{
    if (callback == nullptr)
        return;
    // JUCE calls start() once per stop(); the target only changes while no
    // callback runs.
    if (inner->isPlaying())
        stop();
    // Kept until the next start(), as JUCE's device keeps its callback.
    // isPlaying() may be false right after a start: Windows ended the stream
    // or changed its rate while the application prepared, and the device's
    // thread has left. JUCE closes the device then, or opens and starts it
    // again, by itself: the application has to hear of both.
    target = callback;
    inner->start (&proxy);
}

void HoldingDevice::stop()
{
    release();
    inner->stop(); // waits for the callback in flight, then audioDeviceStopped (innerStopped)
}

void HoldingDevice::release() noexcept
{
    released.store (true, std::memory_order_seq_cst);
    const juce::SpinLock::ScopedLockType sl (roomLock);
    if (room != nullptr)
        room->wake();
}

// JUCE's WASAPI device rebuilds its stream when the endpoint's rate changes
// and starts the same callback again: the room belongs to one start. No
// callback is admitted between innerStopped() and the end of this.
void HoldingDevice::innerAboutToStart()
{
    std::unique_ptr<OutputRoom> next = makeRoom != nullptr ? makeRoom (*inner) : nullptr;
    const int period = inner->getCurrentBufferSizeSamples();
    const double rate = inner->getCurrentSampleRate();
    if (next != nullptr && (period <= 0 || rate <= 0.0 || next->bufferFrames() < period || next->queuedFrames() < 0))
        next.reset();
    const int buffer = next != nullptr ? next->bufferFrames() : 0;
    {
        const juce::SpinLock::ScopedLockType sl (roomLock);
        room.swap (next);
    }
    periodMs = rate > 0.0 ? 1000.0 * period / rate : 10.0;
    if (room != nullptr)
    {
        const flub::app::OutputPacer::Format format { rate, period, buffer };
        pacer.start (format, flub::app::OutputPacer::defaultSpare (format));
    }
    if (auto* callback = target.load (std::memory_order_acquire))
        callback->audioDeviceAboutToStart (this);
    released.store (false, std::memory_order_seq_cst);
    admitted.store (true, std::memory_order_seq_cst);
}

void HoldingDevice::innerStopped()
{
    admitted.store (false, std::memory_order_seq_cst);
    release(); // stop() did; JUCE's own restart did not
    while (callbackBusy.load (std::memory_order_seq_cst))
        juce::Thread::yield();
    if (auto* callback = target.load (std::memory_order_acquire))
        callback->audioDeviceStopped(); // reads the pacer's last state
    pacer.stop();
    std::unique_ptr<OutputRoom> gone;
    {
        const juce::SpinLock::ScopedLockType sl (roomLock);
        room.swap (gone);
    }
    // `gone` lets go of the stream here, before JUCE closes it.
}

int HoldingDevice::holdBack (int numSamples) noexcept
{
    int queued = room->queuedFrames();
    if (queued < 0 || numSamples != pacer.period())
        return -1;
    double waitedMs = 0.0;
    const uint64_t begin = room->nowNs();
    while (! pacer.ready (queued) && ! released.load (std::memory_order_acquire)
           && waitedMs < kMaxWaitPeriods * periodMs + kWaitSlackMs)
    {
        room->waitForPass (static_cast<int> (std::ceil (2.0 * periodMs)));
        queued = room->queuedFrames();
        if (queued < 0)
            return -1;
        waitedMs = 1.0e-6 * static_cast<double> (room->nowNs() - begin);
    }
    // Stopping: this block comes before its time, which is no late callback.
    return released.load (std::memory_order_acquire) ? -1 : queued;
}

void HoldingDevice::Proxy::audioDeviceIOCallbackWithContext (const float* const* in, int numIn, float* const* out, int numOut, int numSamples,
                                                             const juce::AudioIODeviceCallbackContext& context)
{
    owner.callbackBusy.store (true, std::memory_order_seq_cst);
    auto* const callback = owner.admitted.load (std::memory_order_seq_cst) ? owner.target.load (std::memory_order_acquire) : nullptr;
    if (callback == nullptr)
    {
        for (int c = 0; c < numOut; ++c)
            if (out[c] != nullptr)
                juce::FloatVectorOperations::clear (out[c], numSamples);
        owner.callbackBusy.store (false, std::memory_order_release);
        return;
    }
    const int queued = owner.room != nullptr ? owner.holdBack (numSamples) : -1;
    if (queued >= 0)
        owner.pacer.callbackBegins (owner.room->nowNs(), queued);
    callback->audioDeviceIOCallbackWithContext (in, numIn, out, numOut, numSamples, context);
    if (queued >= 0)
        owner.pacer.callbackEnds (owner.room->nowNs());
    owner.callbackBusy.store (false, std::memory_order_release);
}

void HoldingDevice::Proxy::audioDeviceError (const juce::String& message)
{
    if (auto* callback = owner.target.load (std::memory_order_acquire))
        callback->audioDeviceError (message);
}

// =============================================================================
HoldingType::HoldingType (std::unique_ptr<juce::AudioIODeviceType> innerType, OutputRoomFactory roomFactory)
    : juce::AudioIODeviceType (innerType->getTypeName()), inner (std::move (innerType)), makeRoom (std::move (roomFactory))
{
    inner->addListener (this);
}

HoldingType::~HoldingType() { inner->removeListener (this); }

juce::AudioIODevice* HoldingType::createDevice (const juce::String& outputName, const juce::String& inputName)
{
    std::unique_ptr<juce::AudioIODevice> device (inner->createDevice (outputName, inputName));
    if (device == nullptr || outputName.isEmpty())
        return device.release(); // an input alone has nothing to hold back
    return new HoldingDevice (std::move (device), makeRoom);
}

// =============================================================================
bool PacedDeviceManager::isSharedWindowsType (const juce::String& typeName) noexcept
{
    return typeName == "Windows Audio" || typeName == "Windows Audio (Low Latency Mode)";
}

void PacedDeviceManager::createAudioDeviceTypes (juce::OwnedArray<juce::AudioIODeviceType>& types)
{
    juce::AudioDeviceManager::createAudioDeviceTypes (types);
   #if JUCE_WINDOWS && JUCE_WASAPI
    for (int i = 0; i < types.size(); ++i)
        if (isSharedWindowsType (types[i]->getTypeName()))
        {
            std::unique_ptr<juce::AudioIODeviceType> type (types[i]);
            types.set (i, new HoldingType (std::move (type), [] (juce::AudioIODevice& d) { return createOutputRoom (d); }), false);
        }
   #endif
}
} // namespace flub::platform
