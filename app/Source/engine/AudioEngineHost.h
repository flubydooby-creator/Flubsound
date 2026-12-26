// Flubsound Pro - the audio engine host: device I/O + multi-strip mixer.
//
// Owns the juce::AudioDeviceManager and the flub::MixEngine and is the
// device's AudioIODeviceCallback.
//
//   device inputs (virtual cable / Flubsound endpoint capture side) --+
//                                                                    +--> strip buffers
//   per-app ProcessLoopbackCapture --> DriftCompensatedFifo (1/app) --+     (preallocated)
//                                                                              |
//                                                                  MixEngine::process
//                                                                              |
//                                                                  device outputs 0/1
//
// Strips (default layout, configurable): 0 "Game" (7.1, 8 ch), 1 "Music" (2),
// 2 "Chat" (2), 3 "System" (2). Each strip has its own ParameterStore
// (profile) and ProcessingChain inside the MixEngine.
//
// THREADING CONTRACT
//   * The audio callback is RT-safe: no allocation, locks, I/O or logging.
//     It reads parameters from the ParameterStores (atomics), strip gain /
//     mute / ceiling from atomics owned by this class, and captured audio from
//     SPSC rings. Telemetry goes out through each chain's MeterBus.
//   * The engine STRUCTURE (MixEngine::configure: strips, chains, buffers) is
//     never changed on the audio thread. A structural change builds a NEW
//     engine instance (MixEngine + this class's per-engine working set) on
//     the MESSAGE THREAD and never modifies one the audio thread can see:
//       - device (re)start (sample rate / buffer size / device change):
//         audioDeviceAboutToStart() runs on the message thread in practice
//         and replaces the engine synchronously - the device is stopped, so
//         nothing is processing. If a backend ever calls it from another
//         thread, the callback outputs silence and the configure is posted to
//         the message thread (AsyncUpdater). The first kSwapFadeMs of a
//         started device fade in (no step from silence).
//       - reconfigure() while the device runs (strip layout, latency profile,
//         neural model install / removal, anything MixEngine::needsReprepare()
//         reports): the CROSSFADED ENGINE SWAP. The new instance is configured with
//         MixEngine::configureFrom (it shares the running engine's
//         ParameterStores) while the old one keeps playing, and is handed to
//         the audio thread through one atomic pointer (pendingSwap). The
//         audio thread takes it at the start of a callback, runs both engines
//         on the same input while the new one pre-rolls (its latency +
//         kSwapSettleMs, so its delay lines hold real signal; a strip the new
//         layout removed gets silence in the old engine, so its tail decays
//         and fades out with it instead of being cut), then either
//           equal latency : crossfades old -> new over kSwapFadeMs with
//                           equal-GAIN raised-cosine curves (gOld + gNew = 1;
//                           both carry the same programme, so equal power
//                           would bump +3 dB and could pass the master
//                           limiter's ceiling; equal gain never exceeds
//                           max(|old|, |new|)), or
//           latency change: fades old out over kSwapFadeMs ending where the
//                           new one fades in over kSwapFadeMs (a 2 x 10 ms
//                           dip: overlapping two copies offset in time would
//                           comb-filter, and a sine could cancel; the
//                           programme jumps by the latency difference inside
//                           the dip, which no crossfade can avoid).
//         The old instance goes back through a second atomic (retiredSwap)
//         and is destroyed on the message thread (timer / next reconfigure):
//         the audio thread never allocates or frees. One swap runs at a time;
//         a newer request replaces a pending one that the audio thread has
//         not taken yet (disposed at once, it never ran).
//     Consequently message-thread code may use getMixEngine() / chain(i)
//     (meters, analyser taps) freely, but must RE-FETCH them after a
//     reconfiguration (getStructureGeneration() changes): the newest engine
//     has new ProcessingChain objects. The ParameterStore objects survive
//     reconfiguration (they only disappear if a strip is removed from the
//     layout).
//   * Per-app captures: each capture has its own DriftCompensatedFifo in a
//     fixed slot array (the capture thread is the producer, the audio thread
//     the consumer). Slots are only (re)allocated after the audio thread has
//     provably stopped reading them: releaseSlot() waits (bounded) for one
//     callback to finish; if the device callback is stalled past the bound,
//     the slot is QUARANTINED and no capture reuses it until a callback has
//     completed (see waitForAudioThreadToPass()). Captures run at the device
//     rate (FIFO nominal ratio 1): when the device rate changes, every
//     running capture is restarted at the new rate on the message thread
//     (restartCapturesAtDeviceRate()), keeping its capture id.
//
// DEVICE SAFETY (docs/11 E51 Phase A)
//   * Loopback-pair guard: at every device start the output and input device
//     names are checked (isLoopbackPair: CABLE Input <-> CABLE Output, the
//     same Voicemeeter bus, BlackHole / Soundflower / Loopback as both ends,
//     a sink and its ".monitor"). A pair whose input feeds a strip closes a
//     feedback loop through the engine (typical: a wireless headset drops, JUCE falls back to the
//     system default output, which in the cable setup IS CABLE Input). The
//     output is then held at silence from the first sample (or ramped down
//     over kSwapFadeMs if the guard trips while running) and the engine is
//     frozen, so no protection loop (governor, AutoLevel) accumulates
//     step-downs. A new device start builds a fresh engine anyway, so every
//     device change starts from clean protection state. allowLoopbackPair()
//     is the per-pair override for deliberate setups.
//   * getDeviceSafetyState() / onDeviceSafetyChanged: what a banner shows
//     (loopback pair, device error, device failed to open), cleared by the
//     next successful device start.
//   * getLatencyInfo().valid is false while no device runs (or the guard
//     holds the output): show "--", never a stale number.
//
// DEVICE SELECTION AND RECOVERY (docs/11 E51)
//   * Explicit selection: openDevice() opens the saved device without JUCE's
//     selectDefaultDeviceOnFailure. When the saved output is missing (or
//     fails to open, e.g. held in exclusive mode by another program), or JUCE
//     itself fell back after a hot-unplug, the host picks the output
//     (selectOutput): the chosen one, else the chosen one recognised under
//     another name or id (the same vendor / product and name without
//     Windows' "2- " instance number: a USB dongle re-plugged into another
//     port; the same endpoint id: a renamed device), else the system default
//     unless it is virtual (a cable, Voicemeeter, BlackHole, a Flubsound
//     endpoint) or the loopback partner of the input, else the first such
//     safe output, else none: the current device stays and the loopback
//     guard keeps it silent. With no choice saved, or while the user asks
//     to follow the system default (setFollowSystemDefault, Settings >
//     Audio), it follows the system default the same way: no fallback, no
//     safe profile; picking an output in Settings > Audio ends following
//     (onFollowSystemDefaultChanged). The choice is JUCE's explicit setup (what the
//     user picked in Settings > Audio, never a fallback) plus its identity
//     (platform::OutputEndpointIdentity: endpoint id and hardware id), which
//     createDeviceStateXml() adds to the saved device state.
//   * Events: platform::AudioDeviceWatcher reports hot-plug (device added,
//     removed, state changed, default output changed) and sleep / resume as
//     they happen (Windows: IMMNotificationClient and the power
//     notification); JUCE's own device-list change runs the selection too.
//     Every event re-selects at once and again kReselectSettleMs later (JUCE's
//     device list may lag behind the OS), so the chosen output is re-opened
//     as soon as it is back.
//   * Recovery: after a resume or a device error the host waits settleMs,
//     then re-opens the output unless callbacks have been running since;
//     an output that failed to open is skipped and retried with backoff
//     (firstRetryMs doubling to maxRetryMs, maxAttempts tries, then the
//     device error banner stays; the next device event tries again).
//   * Safe speaker profile: while an unplanned fallback plays to anything
//     not known to be headphones or a headset (by the platform's form
//     factor, a headphone word in the name, or a device profile match:
//     setHeadsetRecogniser), every strip's virtualiser is
//     bypassed (ProcessingChain::setAuditionBypass: its click-free bypass
//     fade, nothing stored), its bass lift (the bass engine's boost and the
//     preset's EQ low shelves and low bells together) is capped at
//     kSafeSpeakerBassCapDb (ProcessingChain::setSafeSpeakerBassCapDb; the
//     bass engine keeps running) and the output is trimmed by
//     kSafeSpeakerTrimDb (ramped over kTrimRampMs), so headphone voicing
//     never reaches laptop speakers at full level. It ends when the
//     chosen output plays again or the user chooses the fallback device.
//     DeviceSafetyState::outputFallback tells the banner.
//
// DEVICE CHANNEL ORDER (docs/11 E27 step 4)
//   The engine's 5.1 / 7.1 order is WAVEFORMATEXTENSIBLE's, FL FR FC LFE
//   [BL BR] SL SR (the Linux flubsound_game sink is created in it, and JACK /
//   PipeWire links its monitor ports in it). ALSA's own 5.1 / 7.1 order is
//   FL FR RL RR FC LFE [SL SR], and a JUCE "ALSA" device (the default,
//   pipewire or pulse PCM, which remap the sink by channel position) delivers
//   it: read as it comes, the centre (dialogue) lands in the rear-left
//   speaker and the rears in FC / LFE. So a 6- or 8-channel strip fed from
//   an ALSA device is permuted into the engine's order while it is gathered
//   (deviceInputOrder). Where the device says which speaker each input
//   channel carries, that wins and the strip is permuted generically
//   (orderFromPositions): the backend's channel map (Linux: the capture
//   chmap of an ALSA card PCM, platform::AudioChannelMaps) or, failing that,
//   the device's channel names (JACK / PipeWire-JACK ports such as
//   "monitor_FL"). The positions are read at each device start; a strip whose
//   channels do not form the engine's 2.0 / 5.1 / 7.1 layout keeps the
//   fallback above (EngineStatus::inputChannelMap says which applies).
//
// REAL-TIME AUDIO THREAD (docs/11 E44)
//   The first callback on each new device thread promotes it itself
//   (platform SystemTuning: MMCSS, time constraint, SCHED_FIFO within the
//   user's RLIMIT_RTPRIO; no allocation on Linux) and records its kernel
//   thread id. The message thread (serviceAudioThreadRealtime, on the 5 Hz
//   timer) reads that thread's scheduling and, on Linux when it is still
//   not real-time, asks RealtimeKit over the system D-Bus
//   (platform::RealtimeScheduling), which the audio thread cannot do. The
//   outcome is EngineStatus::audioThread ("real-time (RR 20 via rtkit)" or
//   "NOT real-time: ..." with the fix), read through
//   EngineController::getStatus().
//
// CALLBACK TIMING (docs/11 E45)
//   Every device callback records its duration (steady clock, start to end)
//   and its interval (the backend's host time when the context carries one,
//   else the steady clock at its start) into a flub::CallbackTiming: lock-free
//   histograms the message thread reads (getCallbackTiming(),
//   EngineStatus::callbackTiming). A device start or stop starts a new run of
//   intervals, so the gap is not counted as a late callback.
//
// REAL-DEVICE SOAK HOOKS (docs/11 E53; shell/DeviceSoak.h)
//   * Output pin: setOutputPin() names the only output the host may play
//     to. The host's own selection then asks for that output or none (never
//     the system default or a first safe output). JUCE may still open
//     another device by itself (its fallback when the pinned one fails or
//     disappears): such a device gets silence from its first callback
//     (isPinBlocked()) and is closed again on the message thread's next
//     pass, so audio reaches the pinned output only.
//   * Device signal source: setDeviceSignalSource() feeds the strips from a
//     StripSignalSource (the TestSignalGenerator) inside the running device
//     callback instead of the device inputs and captures. The source is
//     called on the audio thread and must be allocation- and lock-free.
//   * Output tap: setOutputTap() copies the engine's output as the callback
//     hands it to the device (after the loopback guard, the output trim and
//     a latency probe, silence included) into a flub::StreamTap every
//     callback; the soak analyses it on the message thread. What the device
//     does with it after that (an underrun after a late callback) is not
//     seen.
//   Clearing a source or a tap waits (bounded) for the callback in flight to
//   return and says whether it did; when it did not (a stalled callback),
//   close the device before destroying the source or the tap.
//
//   * Silent device: setDeviceSilent() makes every sample handed to the
//     device a zero, from the first callback on, whatever the engine renders
//     (docs/13 S12). It is the callback's last step, after the output tap,
//     the master meter and a latency probe, which still see the engine's
//     output.
//
// OUTPUT UNDERRUNS (docs/13 S12; OutputUnderrunMeter.h)
//   On shared-mode WASAPI the callback reads how many frames the device
//   buffer still holds, first and last thing (platform/OutputBufferProbe.h),
//   and counts the gaps the audio engine really played. JUCE's own xrun
//   count there is the microphone's (EngineStatus::xrunsAreMicrophone). The probe is
//   created at the device's start and released at its stop; the callback
//   only ever tries underrunBusy, so it never waits for the message thread.
//
// MASTER METER (docs/13 S15; flub/analysis/MasterMeter.h)
//   Every callback runs the master meter on the device buffer as the
//   callback hands it over (the same point as the output tap: after the
//   engine - strip gains with their comparison trims, the device correction,
//   the master limiter, the hearing guard's cap - the loopback guard, the
//   output trim and a latency probe; silence included). It is prepared at
//   each device start (audioDeviceAboutToStart, before the device's first
//   callback); a restart at the same rate keeps the measurement, a new rate
//   starts one. renderOffline() meters only when the caller hands in output
//   buffers (tests), so offline renders cost nothing extra.
//
// LISTENING TEST (docs/13 S14; ListeningSlot.h)
//   The blind test records one strip's input as the engine gets it (after
//   the device inputs, captures and a latency probe; silence while the strip
//   is not fed) and plays its matched loops in that strip's place, after the
//   strip's chain and before the duck, its gain and the sum
//   (MixEngine::setStripReplacement). Both engines of a swap get the same
//   loop. A device stop or start ends both at once (interrupt()).
//
// DEVICE BUFFER SIZE (docs/11 E42c; BufferPolicy.h)
//   While "Automatic buffer size" is on (setAutomaticBufferSize, default on)
//   the host asks the device for the latency profile's size
//   (setBufferProfile: Low Latency the smallest of at least 1.33 ms,
//   Balanced the nearest to 5 ms, Quality the device's default; never above
//   the default, never below the device's back-off floor) whenever the
//   device, its rate, the profile or the floor changes: applyBufferPolicy()
//   re-opens the same device at that size through the device manager
//   (treatAsChosenDevice = false: the saved device state keeps what the user
//   chose). Not for device types whose buffer is not the app's to choose:
//   plain "Windows Audio" (shared mode ignores it), ALSA, JACK and the
//   native PipeWire node (the graph quantum, docs/11 E48a). The user's own
//   pick in Settings > Audio's buffer list always wins: the page turns
//   Automatic off when the user picks a size there (EngineController::
//   setAutomaticBufferSize), and while it is off the host never touches the
//   size. raiseBufferOneStep() is the
//   back-off's step (EngineController drives buffer::Backoff from the
//   overload watchdog): the smallest available size of at least twice the
//   current one, at most the default, remembered as the device's floor
//   (getBufferFloors, persisted by the controller). Upgrading from a version
//   without the switch (setAutomaticBufferSizeFromSavedState): the first
//   device open decides it; a size other than the device's default that the
//   device opened at from the saved state was the user's pick (the app never
//   asked for one before), so Automatic starts off and keeps it.
//
// SHORT DELAY (docs/11 E42e; setShortDelay, default on)
//   Three things keep little sound waiting, each only as far as the PC keeps
//   up, and each falling back to what was before by itself:
//   * the output: a shared-mode Windows output is not kept full
//     (platform/PacedOutputDevice.h, OutputPacer.h). servicePacer(), at the
//     end of every callback, gives it one block more when a callback came too
//     close to its deadline - once the captures have saved that block up
//     (their FIFOs read up to 0.1 % slower for some seconds), so nothing is
//     lost - and takes one back after half an hour without one. An underrun
//     gives it one at once. The blocks a device needed are remembered
//     (getOutputSpares) and it starts with them; a level that ran dry is not
//     tried again for kOutputFailureDays (getOutputFailures). While a strip
//     reads the device input, or with the switch off, the output is kept full
//     as JUCE does.
//   * the captures' FIFOs regulate their delay instead of their level
//     (DriftCompensatedFifo's DELAY-LOCKED).
//   * an app that has a silent output device of its own is read from that
//     device instead of Windows' per-process capture, which is some 40 ms
//     later (CaptureLanes.h; AppRouting calls setCaptureEndpoint). A slow
//     thread (laneChecker) proves that both are the same sound.
//
// DEVICE INPUT (docs/11 E42e; setInputNeeded)
//   An input device that nothing reads is not opened: no microphone in use,
//   and the output's own buffer sizes instead of what both can do. It opens
//   when the hook says a strip reads it, when the user picks one in Settings
//   (remembered: flubInputPicked in the device state) and for a latency
//   measurement (borrowInput); never when the user picked none. What it would
//   be is getInputDeviceName() (flubInputDeviceName in the device state).
//   Without a hook, and for device types whose inputs are not a device of
//   their own (PipeWire, JACK, ASIO), the input opens with the output as
//   JUCE does it.
//
// LATENCY PROBE (docs/11 E42d; LatencyMeasurement.h)
//   startLatencyProbe() hands one or two latency::ProbeSessions (Both: device
//   only, then through Flubsound, chained) to the audio thread, one atomic
//   pointer per slot, published in order. Each callback plays the first
//   session that is still playing, so the second starts in the callback
//   after the first ends (no gap the message thread's poll could cause): it
//   calls its beginCallback(), on the Through path mixes the probe into its
//   strip and fades the other strips' inputs out (processBlock), and after
//   the engine (and the guard / trim) lets it replace, or gate and cap, the
//   outputs and record the inputs (ProbeSession::process). Once the first
//   session finished() the message thread takes it back (takeLatencyProbe:
//   its pointer is cleared and the host waits for one callback to pass, as
//   for a capture slot, seq_cst on both sides), so the audio thread never
//   frees one; the slots never move. While the loopback guard holds the
//   output, or the device is not the soak's pinned output (isPinBlocked),
//   the probe stays silent (it still advances and records, so the session
//   ends). LatencyMeasurer refuses to measure while an output pin or a
//   device signal source is set (a device soak).
#pragma once

#include "BufferPolicy.h"
#include "CaptureLanes.h"
#include "DriftCompensatedFifo.h"
#include "LatencyMeasurement.h"
#include "ListeningSlot.h"
#include "OutputUnderrunMeter.h"
#include "flub/analysis/CallbackTiming.h"
#include "flub/analysis/MasterMeter.h"
#include "flub/analysis/StreamTap.h"
#include "flub/dsp/ActiveChannelDetector.h"
#include "flub/dsp/Bs775Fold.h"
#include "flub/engine/MixEngine.h"
#include "platform/OutputBufferProbe.h"
#include "platform/PacedOutputDevice.h"
#include "platform/PlatformServices.h"

#include <juce_audio_devices/juce_audio_devices.h>
#include <juce_events/juce_events.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <functional>
#include <map>
#include <memory>
#include <vector>

namespace flub::app
{
struct LatencyInfo
{
    /** One strip's output latency in the engine (docs/11 E42a; the
        MixEngine's getStripLatencySamples / getStripPaddingSamples):
        ownSamples is what the strip's own chain plus the master limiter
        needs, paddingSamples what aligning it with the slowest strip of its
        sync group adds (0 for a strip in no group, the default), and
        outputSamples the sum. engineSamples is the largest outputSamples. */
    struct Strip
    {
        int ownSamples = 0, paddingSamples = 0, outputSamples = 0;
        double ownMs = 0.0, paddingMs = 0.0, outputMs = 0.0;
    };

    /** False while no device runs (closed, stopped, failed, offline
        rendering) or the loopback guard holds the output at silence: the
        numbers below describe no audible path, so show "--". */
    bool valid = false;
    /** Always true today: device latencies are what the driver reports,
        Windows' shared buffer beyond them is estimated (osBufferMs), and
        wireless links and Bluetooth codec delay are not included. Nothing is
        measured end to end yet (docs/11 E42d). Label totals "estimated". */
    bool estimated = true;

    double sampleRate = 0.0;
    int blockSize = 0;
    int deviceInputSamples = 0, deviceOutputSamples = 0, engineSamples = 0;
    double deviceInputMs = 0.0, deviceOutputMs = 0.0, engineMs = 0.0;
    double graphQuantumMs = 0.0;  // a known audio-graph quantum above the device (setGraphQuantumMs), 0 if unknown
    double captureBufferMs = 0.0; // how long per-app captured sound waits in its FIFO, with the resampler's delay (max over captures)
    double totalMs = 0.0;         // device input + device output + engine + graph quantum
    int numStrips = 0;
    std::array<Strip, flub::MixEngine::kMaxStrips> strips {};

    /** docs/13 S15: one path from a source through a strip to the device,
        with its parts. A per-app capture path has no device input in it
        (the capture never passes through it); a device-input path has no
        capture buffer. */
    struct Path
    {
        enum class Source : uint8_t
        {
            DeviceInput, // the device input feeds the strip (a virtual cable, a loopback or microphone input)
            AppCapture   // per-app capture feeds the strip (its FIFO + resampler; the largest when several)
        };
        Source source = Source::DeviceInput;
        int strip = -1;
        double sourceMs = 0.0;   // device input (reported) or capture buffer (the FIFO's wait + resampler delay)
        double engineMs = 0.0;   // the strip's output latency in the engine (Strip::outputMs)
        double outputMs = 0.0;   // device output (reported)
        double graphMs = 0.0;    // the audio graph's quantum, when known (graphQuantumMs)
        double osBufferMs = 0.0; // the OS's own output buffering the driver does not report (osBufferMs)
        /** docs/11 E42e: how late the OS hands a captured app's sound over
            (AppCapture): Windows' per-app capture, measured against the
            app's own output device where that could be compared, else what is
            typical (ProcessLoopbackCapture::getTypicalDelayMs); 0 when it is
            read from that device. */
        double routeMs = 0.0;
        bool routeMeasured = false, routeDirect = false;
        bool osBufferMeasured = false; // LatencyInfo::osBufferEstimated == false
        double totalMs() const noexcept { return routeMs + sourceMs + engineMs + outputMs + graphMs + osBufferMs; }
    };
    std::array<Path, 2 * flub::MixEngine::kMaxStrips> paths {};
    int numPaths = 0; // device-input paths (strip order), then capture paths (strip order)
    /** A strip reads the device input (the host's device input map). When
        none does, an open device input (e.g. a headset microphone) is on no
        path, and deviceInputMs is left out of every figure but totalMs. */
    bool deviceInputUsed = false;
    /** docs/13 S15: what Windows' shared-mode output buffer holds beyond the
        one period the driver reports, for the shared "Windows Audio" types;
        0 for every other type (exclusive mode, ASIO, CoreAudio, ALSA, JACK,
        PipeWire report their own buffer). Read from the stream while it runs
        (docs/11 E42e: what was still queued as the last callback began);
        where that is not possible an estimate, kWasapiSharedBufferPeriods
        periods (osBufferEstimated). */
    double osBufferMs = 0.0;
    bool osBufferEstimated = false;
    /** docs/11 E42e: the output is not kept full (outputSpare blocks of
        outputFull wait beside the one that is taken next). */
    bool outputHeldBack = false;
    int outputSpare = 0, outputFull = 0;
    /** WASAPI's shared buffer in periods: 1056 frames for a 480-frame period
        on the owner's endpoints (read-only query, docs/11 E42 Status
        2026-10-07; docs/01 section 5). Kept full, all of it is still queued
        when a callback begins: a block waits for it and for the period it
        is part of (measured, docs/11 E42e). */
    static constexpr double kWasapiSharedBufferPeriods = 2.2;
    /** osBufferMs for a device of type `deviceType` with this period:
        kWasapiSharedBufferPeriods periods for "Windows Audio" and
        "Windows Audio (Low Latency Mode)", else 0. */
    static double estimateOsBufferMs (const juce::String& deviceType, int blockSize, double sampleRate) noexcept;

    /** The longest path, or nullptr when no source feeds a strip. */
    const Path* longestPath() const noexcept;
    /** What the header shows: the longest path's total or, with no path,
        the engine + device output + graph quantum + OS buffer. */
    double readoutMs() const noexcept;
};

/** What a device-error banner shows (docs/11 E51). Message thread. */
struct DeviceSafetyState
{
    enum class Kind
    {
        None,
        LoopbackPair, // the output is the loopback partner of the input: output held at silence
        DeviceError,  // the device reported an error, or no output device could be opened
    };

    Kind kind = Kind::None;
    juce::String message;                             // banner text, empty for None
    juce::String inputDeviceName, outputDeviceName;  // the pair (LoopbackPair) or the device (DeviceError)
    bool outputMuted = false;                         // the loopback guard holds the output at silence
    uint32_t generation = 0;                          // increments on every change

    // docs/11 E51 (DEVICE SELECTION): the chosen output is missing (or failed
    // to open) and another device plays instead. Independent of `kind`.
    bool outputFallback = false;
    bool safeSpeakerProfile = false;                  // the safe speaker profile is on (see DEVICE SELECTION)
    juce::String chosenOutputName, fallbackOutputName; // what the user chose, and what plays
    juce::String fallbackMessage;                     // banner text, empty without a fallback
};

/** Is the device callback's thread real-time? (docs/11 E44, REAL-TIME
    AUDIO THREAD) */
struct AudioThreadRealtime
{
    enum class State : uint8_t
    {
        Unknown,    // no callback yet, or the thread cannot be inspected here
        RealTime,
        NotRealTime // 'detail' says why and what to do
    };
    enum class Via : uint8_t
    {
        None,
        Backend,    // the audio server's own real-time thread (JACK / PipeWire-JACK)
        Promoted,   // the callback promoted its thread (MMCSS, time constraint, SCHED_FIFO)
        RealtimeKit // RealtimeKit granted it (Linux)
    };

    State state = State::Unknown;
    Via via = Via::None;
    juce::String policy;   // "FIFO", "RR", "MMCSS" ...; empty when unknown
    int priority = 0;      // the real-time priority, 0 when none applies
    juce::String detail;   // NotRealTime: the reason and the fix
    uint32_t rtkitRequests = 0; // RealtimeKit requests made so far (at most one per new device thread)

    /** The Settings status line: "real-time (RR 20 via rtkit)",
        "NOT real-time: <detail>" or "real-time status unknown". */
    juce::String describe() const;
};

/** Where the engine's device input channel order comes from (DEVICE CHANNEL
    ORDER). */
enum class InputChannelMap : uint8_t
{
    None,         // no positions: the identity, or ALSA's order for "ALSA" / "ALSA HW" 5.1 / 7.1 strips
    ChannelNames, // the device's channel names (JACK / PipeWire port names such as "monitor_FL")
    Backend       // the backend's channel map (an ALSA card PCM's capture chmap)
};

/** The output's real underruns (docs/13 S12, AudioEngineHost's OUTPUT
    UNDERRUNS): times the device ran out of sound and played a gap. */
struct OutputUnderruns
{
    bool measured = false;     // the running device's buffer can be read (shared-mode WASAPI)
    uint64_t count = 0;        // since the device started
    double lostMs = 0.0;       // ... and how long the gaps were together
    uint64_t total = 0;        // since the host was created (every device it measured)
    double totalLostMs = 0.0;
};

struct EngineStatus
{
    bool deviceOpen = false;
    bool running = false;          // callback attached and engine ready
    juce::String deviceName, deviceTypeName;
    int numInputChannels = 0, numOutputChannels = 0;
    double cpuLoad = 0.0;          // 0..1, JUCE's callback load measurement
    int xruns = -1;                // the device's own xrun count; -1 if it does not report them
    bool xrunsAreMicrophone = false; // docs/13 S12: JUCE's WASAPI device counts gaps in its input stream there, never the output's
    OutputUnderruns outputUnderruns; // docs/13 S12: what the output really lost (engine/DropoutText.h has the words)
    int glitches = 0;              // xruns (when reported) + callbacks that overran their buffer
                                   // period (juce::AudioDeviceManager::getXRunCount); 0 if no device
    uint64_t callbacks = 0;
    /** Every device callback's duration and interval since the host was
        created (docs/11 E45; AudioEngineHost::getCallbackTiming). A reader
        keeps its previous snapshot and takes since() for a window: p99.9 /
        peak load (loadAt), overBudget, late. */
    flub::CallbackTiming::Snapshot callbackTiming;
    /** The device thread's scheduling as the message thread last saw it
        (docs/11 E44). */
    AudioThreadRealtime audioThread;
    /** Where the running device's input channel order comes from (docs/11
        E27 step 4); None while no device runs. */
    InputChannelMap inputChannelMap = InputChannelMap::None;
};

/** Offline source of strip audio (headless rendering, screenshots, tests). */
class StripSignalSource
{
public:
    virtual ~StripSignalSource() = default;

    /** Fill `block` (the strip's channel count) for `strip`. Return false if the
        strip has no signal (the host then treats it like an unfed strip). */
    virtual bool renderStrip (int strip, const flub::AudioBlock& block) = 0;
};

class AudioEngineHost final : public juce::AudioIODeviceCallback,
                              private juce::AsyncUpdater,
                              private juce::Timer,
                              private juce::ChangeListener
{
public:
    static constexpr int kMaxCaptures = 16;
    static constexpr int kMaxStrips = flub::MixEngine::kMaxStrips;

    /** Game (7.1), Music, Chat, System. */
    static std::vector<flub::StripConfig> defaultStripLayout();

    AudioEngineHost();
    ~AudioEngineHost() override;

    // =========================================================================
    // Device (message thread)
    // =========================================================================
    juce::AudioDeviceManager& getDeviceManager() noexcept { return deviceManager; }

    /** Opens the device (saved XML state or system default; without saved
        state Windows prefers the "Windows Audio (Low Latency Mode)" type and
        Linux the native PipeWire node, docs/11 E48, when a server answers)
        and attaches the engine. Also adds the "PipeWire" device type in a
        build with libpipewire. Returns an error message, empty on success. */
    juce::String openDevice (const juce::XmlElement* savedState, int maxInputChannels = 8, int maxOutputChannels = 2);

    /** Detaches the engine and closes the device. */
    void closeDevice();

    // =========================================================================
    // Engine structure (message thread)
    // =========================================================================
    /** Replaces the strip layout (1..kMaxStrips strips) and reconfigures.
        Neural models follow their strips by name (setNeuralModel). */
    void setStripLayout (std::vector<flub::StripConfig> newLayout);
    /** Current layout, including the live strip gain / mute values. */
    std::vector<flub::StripConfig> getStripLayout() const;
    int getNumStrips() const noexcept { return latest->engine.getNumStrips(); }

    /** Re-creates the engine for the current device format. While the device
        runs, the new engine replaces the old one through the crossfaded swap
        (see THREADING CONTRACT; no dropout); otherwise at once. */
    void reconfigure();

    /** Swap timing (see THREADING CONTRACT). A swap lasts the new engine's
        latency + kSwapSettleMs + kSwapFadeMs (equal latency) or the same
        plus another kSwapFadeMs of fade-in (latency change), during which
        both engines run. */
    static constexpr double kSwapFadeMs = 10.0, kSwapSettleMs = 10.0;

    /** True from reconfigure() publishing a new engine until the audio thread
        has finished crossfading to it (message thread). */
    bool isSwapInProgress() const noexcept;
    /** Engine swaps the audio thread has completed (any thread). */
    uint32_t getCompletedSwaps() const noexcept { return swapsCompleted.load (std::memory_order_acquire); }

    /** A structural parameter changed (latency profile): reconfigure() needed.
        Polled by this class at 5 Hz on the message thread, which then calls
        reconfigure() by itself. */
    bool needsReprepare() const noexcept { return latest->engine.needsReprepare(); }

    /** Neural model for strip `strip`'s neural slot (docs/09 §1.1; message
        thread). Installing, replacing or clearing (nullptr) a model is a
        structural change and goes through reconfigure(): the crossfaded swap
        while the device runs (the model's latency moves the output, so the
        swap takes the latency-change path), at once otherwise. `factory`
        makes a fresh runner for every engine built from now on (swaps,
        device restarts): the engine a swap fades out keeps running its own
        model, so one runner is never in two engines, and a model installed
        directly with ProcessingChain::setNeuralModel() would not carry over.
        Whether the model joins the chain (latency profile, sample rate,
        block size) is getMixEngine().chain (strip).getNeuralStatus().
        A model belongs to its strip: setStripLayout() carries it to the
        index of the strip with the same name (in the same reconfigure(), so
        no other strip ever runs it) and drops it when no strip has that
        name any more. */
    using NeuralModelFactory = std::function<std::unique_ptr<flub::ModelRunner>()>;
    /** How the safety frames (AsyncModelConfig::safetyFrames) are chosen. */
    enum class NeuralSafety
    {
        AsConfigured,   // config.processor.safetyFrames as given
        OneDeviceBuffer // resolved for every engine built, from the device buffer it is built for:
                        // safetyFramesForBuffer (buffer, the model's frame), so a device restart with
                        // another buffer gets the matching latency in that same engine (no second swap)
    };
    void setNeuralModel (int strip, NeuralModelFactory factory, const flub::NeuralSlotConfig& config = {},
                         NeuralSafety safetyRule = NeuralSafety::AsConfigured);
    void clearNeuralModel (int strip) { setNeuralModel (strip, nullptr); }
    bool hasNeuralModel (int strip) const noexcept;
    /** The fewest safety frames that cover one device buffer: ceil (blockSize /
        frameSize), 1 .. AsyncModelConfig::kMaxSafetyFrames. A result can only
        be picked up by a later callback than the one that completed its frame
        (AsyncModelProcessor.h, "Latency"), so fewer would make frames miss. */
    static int safetyFramesForBuffer (int blockSize, int frameSize) noexcept;

    /** Increments after every MixEngine::configure (chains were re-created). */
    uint32_t getStructureGeneration() const noexcept { return structureGeneration.load (std::memory_order_acquire); }

    /** Direct access to the newest engine (the one a swap in progress fades
        to). params()/chain() are message-thread safe; do not call
        configure()/process()/setStrip*() on it - use this class. */
    flub::MixEngine& getMixEngine() noexcept { return latest->engine; }

    /** Called (asynchronously) on the message thread after every
        (re)configuration. */
    std::function<void()> onEngineConfigured;

    /** Called on the message thread when the device reports an error. */
    std::function<void (const juce::String&)> onDeviceError;
    juce::String getLastDeviceError() const;

    // =========================================================================
    // Device safety (message thread; see DEVICE SAFETY above)
    // =========================================================================
    /** True when capturing `inputDeviceName` while playing to
        `outputDeviceName` closes a loop: the output is the loopback partner
        of the input (exact partner pairs, not vendor tokens). Pure. */
    static bool isLoopbackPair (const juce::String& inputDeviceName, const juce::String& outputDeviceName);

    /** Re-checks a device pair now (called at every device start with the
        device manager's names; UI code may call it after changing devices
        itself). A pair trips the guard, anything else releases it. */
    void checkLoopbackPair (const juce::String& inputDeviceName, const juce::String& outputDeviceName);

    /** Per-pair override for deliberate setups (e.g. monitoring through a
        cable on purpose). Re-checks the current pair. Not persisted here. */
    void allowLoopbackPair (const juce::String& inputDeviceName, const juce::String& outputDeviceName);
    void clearAllowedLoopbackPairs();

    DeviceSafetyState getDeviceSafetyState() const { return safety; }
    /** Called on the message thread whenever getDeviceSafetyState() changes. */
    std::function<void()> onDeviceSafetyChanged;
    /** Dismisses a device error (e.g. after the user pressed Retry and the
        device reopened, or chose to ignore it). A tripped loopback guard
        stays until the pair changes or is allowed. */
    void clearDeviceError();
    /** True while the loopback guard holds the output at silence: the pair
        is a loopback pair (not allowed) AND the device input feeds a strip
        (a pair whose input nothing uses is not a loop). */
    bool isOutputMutedByGuard() const noexcept
    {
        return loopbackPair.load (std::memory_order_acquire) && deviceInputFeedsStrip();
    }

    // =========================================================================
    // Output selection and recovery (message thread; see DEVICE SELECTION)
    // =========================================================================
    /** The output the user chose and what recognises it again. */
    struct OutputChoice
    {
        juce::String deviceName;             // the output device name it was chosen under
        juce::String endpointId, hardwareId; // its platform::OutputEndpointIdentity; empty when unknown

        bool operator== (const OutputChoice&) const = default;
    };

    enum class OutputReason : uint8_t
    {
        None,
        Chosen,        // the chosen output, under its own name
        Recognised,    // the chosen output under another name (another port, a rename)
        SystemDefault, // the system default (the chosen one is missing, or none was chosen)
        FirstSafe,     // the default is virtual or loops: the first output that is neither
        NoSafeOutput   // nothing safe: the current device stays (the guard keeps a loop silent)
    };

    struct OutputSelection
    {
        juce::String deviceName;             // the output to play to; empty for NoSafeOutput
        OutputReason reason = OutputReason::None;
        bool fallback = false;               // an output was chosen and another plays instead
        bool safeSpeakerProfile = false;     // fallback to a device not known to be headphones / a headset
        bool chosenUnavailable = false;      // the chosen output is there but failed to open (e.g. busy in exclusive mode)

        bool operator== (const OutputSelection&) const = default;
    };

    /** Which output to open (DEVICE SELECTION). `outputs`: the device type's
        output names in its order; `defaultIndex`: the system default among
        them (-1 unknown); `endpoints`: the platform's identities (matched to
        the names like AppAudioRouter::matchOutputDeviceName; empty = names
        only); `unavailable`: outputs that just failed to open. Pure. */
    static OutputSelection selectOutput (const OutputChoice& chosen, const juce::StringArray& outputs, int defaultIndex,
                                         const std::vector<flub::platform::OutputEndpointIdentity>& endpoints,
                                         const juce::String& inputDeviceName, bool inputFeedsStrip,
                                         const juce::StringArray& unavailable = {},
                                         const std::function<bool (const juce::String&)>& knownHeadset = {});

    /** docs/13 (correction-6): tells whether an output name is a known
        headset (EngineController: it matches a device profile, every one of
        which is a headset). A fallback onto one keeps the headphone voicing
        whatever the platform's form factor says: the Turtle Beach Stealth
        600PC Gen 3's dongle reports Speakers ("Speakers (Stealth 600PC Gen
        3)"). Message thread; empty = form factor and name only. */
    void setHeadsetRecogniser (std::function<bool (const juce::String& outputName)> recogniser);
    bool isRecognisedHeadset (const juce::String& outputName) const { return headsetRecogniser && headsetRecogniser (outputName); }

    /** A virtual output (cable, Voicemeeter, BlackHole, Soundflower, a
        Flubsound endpoint, or the platform says so): never a fallback. Pure. */
    static bool isVirtualOutput (const juce::String& name, const flub::platform::OutputEndpointIdentity* identity = nullptr);

    const OutputChoice& getChosenOutput() const noexcept { return chosen; }
    const OutputSelection& getOutputSelection() const noexcept { return selection; }
    bool isSafeSpeakerProfileActive() const noexcept { return safeProfileActive; }
    static constexpr float kSafeSpeakerTrimDb = -6.0f;
    static constexpr float kSafeSpeakerBassCapDb = 3.0f;
    static constexpr double kTrimRampMs = 50.0;

    /** "Follow the system default output" (Settings > Audio): the output
        is the system default (never a virtual or looping one, see
        selectOutput) whatever was chosen; the choice is kept for when
        following ends. Message thread; before openDevice() it only sets the
        mode, afterwards it re-selects at once. Picking an output in Settings
        > Audio while following ends following and calls
        onFollowSystemDefaultChanged (message thread). */
    void setFollowSystemDefault (bool follow);
    bool getFollowSystemDefault() const noexcept { return followDefault; }
    std::function<void()> onFollowSystemDefaultChanged;

    /** JUCE's device state (AudioDeviceManager::createStateXml) plus the
        chosen output's identity (flubOutputEndpointId, flubOutputHardwareId),
        which openDevice() reads back. nullptr while nothing was chosen, like
        createStateXml. */
    std::unique_ptr<juce::XmlElement> createDeviceStateXml() const;

    /** Device and power events. Default: the platform's
        (platform::AudioDeviceWatcher), created and started by openDevice();
        tests inject a fake before openDevice(). nullptr = none. */
    void setDeviceWatcher (std::unique_ptr<flub::platform::AudioDeviceWatcher> watcher);
    /** Queues an event and handles it on the message thread (any thread: the
        watcher's listener). */
    void postDeviceEvent (const flub::platform::AudioDeviceEvent& event);

    struct RecoveryTiming
    {
        int settleMs = 1500;     // after a resume or a device error, before checking the device
        int firstRetryMs = 1000; // first retry of an output that failed to open; doubles ...
        int maxRetryMs = 16000;  // ... up to this
        int maxAttempts = 8;     // then the device error stays until the next device event
    };
    void setRecoveryTiming (const RecoveryTiming& timing) { recoveryTiming = timing; }

    /** Runs the selection now and opens its output when it differs from the
        current one (message thread; also runs on every device change, device
        event and recovery step, after openDevice()). */
    void reselectOutput();
    /** One recovery step when one is due (the timer calls it; public for tests). */
    void serviceDeviceRecovery();
    bool isRecoveryPending() const noexcept { return recoveryPending; }
    int getRecoveryAttempts() const noexcept { return recoveryAttempts; }
    /** Device events handled so far (message thread). */
    uint32_t getDeviceEventsHandled() const noexcept { return deviceEventsHandled; }

    // =========================================================================
    // Real-device soak hooks (docs/11 E53; see REAL-DEVICE SOAK HOOKS)
    // =========================================================================
    /** The only output device this host may play to; empty (the default)
        lifts the pin. Message thread, before openDevice(). */
    void setOutputPin (const juce::String& outputDeviceName);
    const juce::String& getOutputPin() const noexcept { return outputPin; }
    /** True while the device that started is not the pinned output: the
        callback writes silence and the timer closes it. Any thread. */
    bool isPinBlocked() const noexcept { return pinBlocked.load (std::memory_order_acquire); }
    /** Devices started under another name than the pin (each was silenced
        and closed). Message thread. */
    uint32_t getPinViolations() const noexcept { return pinViolations; }

    /** Strip audio from `source` (any strip it renders; the others are
        unfed) in place of the device inputs and captures while a device runs;
        nullptr ends it. Message thread. Ending it waits (bounded,
        kAudioThreadPassTimeoutMs) for a callback in flight to return: true
        when none can still be using the old source, false when the wait gave
        up on a stalled callback - then close the device (closeDevice()
        removes the callback, which waits for the one in flight) before the
        old source is destroyed. */
    bool setDeviceSignalSource (StripSignalSource* source);
    /** True while a device signal source is set. Any thread. */
    bool hasDeviceSignalSource() const noexcept { return deviceSignalSource.load (std::memory_order_acquire) != nullptr; }
    /** A copy of every callback's output as handed to the device (see
        REAL-DEVICE SOAK HOOKS); nullptr ends it. Message thread. Returns as
        setDeviceSignalSource does (false: a stalled callback may still write
        into the old tap). */
    bool setOutputTap (flub::StreamTap* tap);

    /** Every sample handed to the device is 0, from the next callback on
        (see REAL-DEVICE SOAK HOOKS). Set it before openDevice() for a device
        that never plays anything; there is no fade. Any thread. */
    void setDeviceSilent (bool silent) noexcept { deviceSilent.store (silent, std::memory_order_seq_cst); }
    bool isDeviceSilent() const noexcept { return deviceSilent.load (std::memory_order_acquire); }

    /** Where the output underrun count reads the device's buffer (OUTPUT
        UNDERRUNS); defaults to platform::createOutputBufferProbe. Tests give
        a fake device a probe. Message thread, before openDevice(). */
    using OutputBufferProbeFactory = std::function<std::unique_ptr<flub::platform::OutputBufferProbe> (juce::AudioIODevice&)>;
    void setOutputBufferProbeFactory (OutputBufferProbeFactory factory);

    /** docs/13 S02: a copy of a strip's input as it arrives (the device
        input, captures or an offline source; before the strip's input gain
        and Auto Level, its first two channels; only while the strip is fed,
        its hang-over silence included), for the preset switch's level
        change (ui::PresetSwitchLevel). nullptr ends it. Message thread.
        Returns as setOutputTap does. */
    bool setStripInputTap (int strip, flub::StreamTap* tap);

    /** The blind test's recording and loops (see LISTENING TEST). Message thread. */
    ListeningSlot& getListeningSlot() noexcept { return listening; }

    /** The MASTER meter (see MASTER METER): read() and requestReset() from
        any thread. */
    const flub::MasterMeter& getMasterMeter() const noexcept { return masterMeter; }
    void resetMasterMeter() noexcept { masterMeter.requestReset(); }

    /** "The output is headphones" (docs/13 S13) for every strip's chain
        (ProcessingChain::setHeadphonesConfirmed). Every device start takes
        it back before the device's first callback, so nothing meant for
        headphones reaches an output nobody has confirmed, however short;
        the controller gives it again once it has read which output that is.
        Message thread. */
    void setHeadphonesConfirmed (bool confirmed) noexcept;

    /** Device starts (audioDeviceAboutToStart) and device errors
        (audioDeviceError) since the host was created. Any thread. */
    uint32_t getDeviceStartCount() const noexcept { return deviceStarts.load (std::memory_order_acquire); }
    uint32_t getDeviceErrorCount() const noexcept { return deviceErrors.load (std::memory_order_acquire); }

    // =========================================================================
    // Strip mix controls (any thread; applied click-free on the audio thread)
    // =========================================================================
    void setStripGainDb (int strip, float gainDb) noexcept;
    float getStripGainDb (int strip) const noexcept;
    void setStripMuted (int strip, bool muted) noexcept;
    bool isStripMuted (int strip) const noexcept;
    void setMasterCeilingDb (float db) noexcept;
    float getMasterCeilingDb() const noexcept { return masterCeilingDb.load (std::memory_order_relaxed); }

    // =========================================================================
    // Device correction (message thread; docs/11 E15)
    // =========================================================================
    /** The output endpoint's correction curve, run on the stereo sum before
        the master limiter (MixEngine::getDeviceCorrection). While the device
        runs it reaches the audio thread through the DeviceCorrection's SPSC
        hand-off and crossfades in over DeviceCorrection::kCrossfadeMs (an
        endpoint change swaps curves without a click); otherwise it applies
        at once. Every engine built later (swaps, device restarts) starts on
        it. Not a parameter: presets, A/B banks and automatic profiles never
        touch it (EngineController keys it to the output endpoint). */
    void setDeviceCorrection (const flub::DeviceCorrectionSettings& settings);
    const flub::DeviceCorrectionSettings& getDeviceCorrection() const noexcept { return deviceCorrection; }
    /** The automatic preamp of the current curve (dB, <= 0) and the
        predicted maximum boost it came from (docs/11 E11). */
    float getDeviceCorrectionPreampDb() const noexcept { return latest->engine.getDeviceCorrection().getPreampDb(); }
    flub::headroom::Prediction getDeviceCorrectionPrediction() const noexcept
    {
        return latest->engine.getDeviceCorrection().getPrediction();
    }
    /** docs/13 S03: Compare's trim to the corrected side's estimated
        loudness at the ear, and the correction's estimated level change at
        the ear (dB; 0 while off; DeviceCorrection::getCompareTrimDb /
        getEarLevelDb). */
    float getDeviceCorrectionCompareTrimDb() const noexcept { return latest->engine.getDeviceCorrection().getCompareTrimDb(); }
    float getDeviceCorrectionEarLevelDb() const noexcept { return latest->engine.getDeviceCorrection().getEarLevelDb(); }

    /** True while the strip receives audio (device input, a capture, or the
        silence hang-over that lets tails decay after a source stops). */
    bool isStripActive (int strip) const noexcept;

    // =========================================================================
    // Sources
    // =========================================================================
    /** Device input -> strip mapping. firstChannels[strip] >= 0 feeds the strip
        from device inputs [first, first + stripChannels) (missing channels are
        silent); -1 = the strip is not fed by the device. Typical setups:
          Windows / macOS MVP : one virtual cable -> {0, -1, -1, -1}
          Linux (JACK / PipeWire monitors): {0, 8, 10, 12}
        Any thread (atomics, applied at the next block). */
    void setDeviceInputMap (const std::array<int, kMaxStrips>& firstChannels) noexcept;
    std::array<int, kMaxStrips> getDeviceInputMap() const noexcept;

    /** Convenience: only `strip` is fed, from `firstDeviceChannel`; -1 = none. */
    void setDeviceInputRouting (int strip, int firstDeviceChannel = 0) noexcept;
    /** First strip fed by the device inputs, -1 if none. */
    int getDeviceInputStrip() const noexcept;

    /** Where the engine's channel c of a `stripChannels`-channel strip comes
        from, as an offset from the strip's first device input, for a device
        of JUCE type `deviceTypeName` (see DEVICE CHANNEL ORDER): ALSA's order
        for "ALSA" / "ALSA HW" 5.1 and 7.1 strips, the identity otherwise.
        Pure. */
    static std::array<int, flub::kMaxChannels> deviceInputOrder (const juce::String& deviceTypeName, int stripChannels) noexcept;

    /** The generic form (DEVICE CHANNEL ORDER): `positions` are the speaker
        positions of the strip's `stripChannels` device channels, in device
        order. True, with `order` as in deviceInputOrder, when they are
        exactly the engine's layout for that channel count in some order:
        FL FR; FL FR FC LFE + SL SR (or RL RR); FL FR FC LFE RL RR SL SR.
        False otherwise (unknown, missing or repeated positions, another
        channel count). Pure. */
    static bool orderFromPositions (const flub::platform::SpeakerPosition* positions, int stripChannels,
                                    std::array<int, flub::kMaxChannels>& order) noexcept;

    /** The speaker position a device channel's name spells: the part after
        the last ':' (JACK "client:port"), without a "monitor_", "capture_",
        "playback_", "input_" or "output_" prefix, as a PipeWire / PulseAudio
        short name (FL, FR, FC, LFE, RL, RR, SL, SR, BL, BR) or long name
        ("front-left", "rear right", "side_left", "center", ...), in any
        case. Unknown otherwise ("channel 1", "in_3", "AUX0"). Pure. */
    static flub::platform::SpeakerPosition positionFromChannelName (const juce::String& name);

    /** Reads the backend's channel map of the device's inputs at each device
        start (DEVICE CHANNEL ORDER). Defaults to the platform
        (platform::AudioChannelMaps); tests inject their own; nullptr = the
        channel names only. Message thread, before a device starts. */
    using ChannelMapQuery = std::function<std::vector<flub::platform::SpeakerPosition> (const juce::String& deviceTypeName,
                                                                                        const juce::String& inputDeviceName, int channels)>;
    void setChannelMapQuery (ChannelMapQuery query) { channelMapQuery = std::move (query); }

    // =========================================================================
    // Real-time audio thread (docs/11 E44; message thread)
    // =========================================================================
    /** How the message thread reads a thread's scheduling and asks for real
        time. Default: platform::RealtimeScheduling (Linux; RealtimeKit is
        asked only while a device this host opened is running). Tests inject
        their own (then RealtimeKit's stand-in is asked for any thread but the
        message thread). */
    struct RealtimeHooks
    {
        std::function<flub::platform::ThreadScheduling (uint64_t threadId)> query;
        std::function<flub::platform::RealtimeKitResult (uint64_t threadId, int wantedPriority)> request;
    };
    void setRealtimeHooks (RealtimeHooks hooks);

    /** Handles a new device thread seen by the callback: reads its
        scheduling and, when it is not real-time, asks RealtimeKit once.
        Runs on the timer; public for tests. */
    void serviceAudioThreadRealtime();
    AudioThreadRealtime getAudioThreadRealtime() const { return audioThreadRealtime; }
    /** The priority asked of RealtimeKit (capped at its MaxRealtimePriority):
        the one promoteAudioThread uses, below PipeWire's own data thread. */
    static constexpr int kRealtimeKitPriority = 20;

    /** Factory for per-process capture objects. Defaults to the platform
        implementation (platform_bridge); tests / alternative capture sources
        can inject their own. Message thread, before starting captures. */
    using CaptureFactory = std::function<std::unique_ptr<flub::platform::ProcessLoopbackCapture>()>;
    void setCaptureFactory (CaptureFactory factory);

    /** docs/11 E42e: the second way to a captured app's sound (CaptureLanes.h).
        Defaults to the platform's (Windows only); tests inject their own;
        a factory that returns nullptr = none. Before starting captures. */
    using EndpointCaptureFactory = std::function<std::unique_ptr<flub::platform::EndpointLoopbackCapture>()>;
    void setEndpointCaptureFactory (EndpointCaptureFactory factory);
    /** A clock of the test's own (ns) for the callbacks, the packets and the
        pacer's rhythm, before the device opens. The capture check then runs
        only when serviceCaptures() is called (every CaptureLanes::kServiceMs
        of that clock). */
    void setClock (uint64_t (*now)());
    void serviceCaptures();
    /** The output device that capture's app has to itself (empty: none), as
        AppRouting sees it: with setShortDelay on, its sound is read from
        there as soon as both are proven equal. Message thread; cheap when
        nothing changed. An endpoint that cannot be captured is tried again
        after kEndpointRetryMs, kMaxEndpointAttempts times. */
    void setCaptureEndpoint (int captureId, const juce::String& endpointId);
    static constexpr juce::uint32 kEndpointRetryMs = 30000;
    static constexpr int kMaxEndpointAttempts = 3;

    /** Starts capturing a process (tree) into a strip. Message thread. Returns
        a capture id >= 0, or -1 with `error` set. */
    int startProcessCapture (int strip, uint32_t processId, juce::String& error);
    void stopProcessCapture (int captureId);
    void stopAllCaptures();
    /** Moves a running capture to another strip (message thread). */
    void setCaptureStrip (int captureId, int strip);

    struct CaptureInfo
    {
        int id = -1;
        int strip = -1;
        uint32_t processId = 0;
        bool running = false;
        double sampleRate = 0.0;   // the rate the capture delivers (the device rate, see restartCapturesAtDeviceRate)
        juce::String restartError; // non-empty while a restart at a new device rate is failing
        DriftCompensatedFifo::Stats stats; // of the lane that is heard
        flub::platform::CaptureGaps gaps; // docs/13 S12: lost by the OS before the FIFO
        CaptureLanes::State lanes;        // docs/11 E42e
        juce::String endpointError;       // why the app's own device cannot be read
    };
    std::vector<CaptureInfo> getCaptures() const;
    /** Starts a new window for the FIFO level range of every capture
        (DriftCompensatedFifo::Stats::lowestMs / highestMs). Any thread. */
    void resetCaptureLevelRanges() noexcept;

    /** Restarts every capture whose rate differs from the device rate at the
        device rate (same id, same strip, FIFO re-primed). Runs by itself
        (asynchronously, then retried at 1 Hz for kMaxCaptureRestartAttempts)
        after a device rate change; public for tests. Message thread. */
    void restartCapturesAtDeviceRate();
    static constexpr int kMaxCaptureRestartAttempts = 3;

    // =========================================================================
    // Offline rendering (message thread, no device open)
    // =========================================================================
    /** Configures the engine without a device. Used at start-up (so strips and
        parameter stores exist before any device opens) and for headless
        rendering. */
    void prepareOffline (double sampleRate, int blockSize);

    /** Runs numSamples through the engine with strip inputs from `source`.
        outputs (optional) receives the stereo master output. */
    void renderOffline (StripSignalSource& source, int numSamples, float* const* outputs = nullptr, int numOutputs = 0);

    // =========================================================================
    // Telemetry (message thread)
    // =========================================================================
    LatencyInfo getLatencyInfo() const;
    /** "12.3 ms" style total of the longest path (LatencyInfo::readoutMs,
        docs/13 S15) with "est." when estimated, or "--" when !valid. */
    static juce::String formatTotalLatency (const LatencyInfo& info);
    /** A known audio-graph quantum that sits above the device and is not in
        the device's reported latency (e.g. the PipeWire quantum when JUCE
        talks ALSA to PipeWire's pcm plug-in); 0 = none / unknown. Added to
        LatencyInfo::totalMs. Message thread. */
    void setGraphQuantumMs (double ms) noexcept { graphQuantumMs = std::max (0.0, ms); }
    EngineStatus getStatus() const;
    /** docs/11 E48: the native PipeWire device's links, output sink, graph
        quantum and problems (pipewire::getDeviceStatus); running == false
        while another device type (or none) is open. Message thread. */
    flub::platform::NativeAudioNodeStatus getNativeNodeStatus() const;
    /** The open device is the native PipeWire node (the "PipeWire" type). */
    bool isNativeNodeDevice() const;
    /** The device callback's timing histograms (see CALLBACK TIMING). Any thread. */
    flub::CallbackTiming::Snapshot getCallbackTiming() const noexcept { return callbackTiming.snapshot(); }
    double getSampleRate() const noexcept { return currentSampleRate; }
    int getBlockSize() const noexcept { return currentBlockSize; }
    /** The device latencies the running device reported at its start
        (juce::AudioIODevice::getInput / getOutputLatencyInSamples), whether or
        not the device manager owns it (tests drive the callback directly). */
    int getReportedInputLatency() const noexcept { return deviceInputLatency; }
    int getReportedOutputLatency() const noexcept { return deviceOutputLatency; }
    /** Device inputs the running device delivers (its active input channels at start). */
    int getDeviceInputChannels() const noexcept { return deviceInputChannels.load (std::memory_order_relaxed); }

    // =========================================================================
    // Device buffer size (message thread; see DEVICE BUFFER SIZE)
    // =========================================================================
    struct BufferInfo
    {
        bool deviceOpen = false;
        bool managed = false;   // the device type's buffer is the app's to choose (managesBufferSize)
        bool automatic = true;  // Settings > Audio "Automatic buffer size"
        flub::param::LatencyProfileValue profile = flub::param::LatencyProfileValue::Balanced;
        juce::String deviceTypeName, outputDeviceName;
        double sampleRate = 0.0;
        int current = 0;        // the device's buffer now
        int target = 0;         // what Automatic asks for (current while not managed)
        int deviceDefault = 0, smallest = 0, largest = 0;
        int floor = 0;          // this device's back-off floor (0 = none)
        std::vector<int> available; // sorted
        buffer::Reason reason = buffer::Reason::DeviceDefault;
    };
    BufferInfo getBufferInfo() const;

    /** On (the default): the profile's size, applied now. Off: the size stays
        as it is, and Settings > Audio's buffer list sets it. Turning it on
        forgets the current device's back-off floor. */
    void setAutomaticBufferSize (bool automatic);
    bool getAutomaticBufferSize() const noexcept { return autoBuffer; }

    /** The latency profile the automatic size follows (the user's choice:
        EngineController never passes a profile the overload response stepped
        to). Applied now while automatic. */
    void setBufferProfile (flub::param::LatencyProfileValue profile);
    flub::param::LatencyProfileValue getBufferProfile() const noexcept { return bufferProfile; }

    /** Re-opens the device at the automatic size when it differs (once per
        device, rate and target, so a device that opens at another size is not
        re-opened again and again). True when it changed the buffer. Runs by
        itself on device changes; public for tests. */
    bool applyBufferPolicy();

    /** Upgrading from a version without "Automatic buffer size" (the setting
        is not stored yet): the next device open decides it. A buffer size
        other than the device's default that the device opened at from the
        saved state was the user's pick in Settings > Audio (the app never
        asked for a size before docs/11 E42c), so Automatic starts off and
        keeps it; otherwise on (and the profile's size applies at once).
        onBufferChoiceChanged reports the decision. */
    void setAutomaticBufferSizeFromSavedState();
    /** True until that decision is made. */
    bool isAutomaticBufferSizePending() const noexcept { return autoBufferPending; }

    /** The back-off's step: the smallest available size of at least twice
        the current one (at most the device's default) becomes the device's
        floor and is applied. False at the top, while not automatic or not
        managed. */
    bool raiseBufferOneStep();

    /** The back-off floors by device (bufferDeviceKey), for persistence. */
    const std::map<juce::String, int>& getBufferFloors() const noexcept { return bufferFloors; }
    void setBufferFloors (std::map<juce::String, int> floors);
    /** "<device type>|<output device>". */
    static juce::String bufferDeviceKey (const juce::String& deviceTypeName, const juce::String& outputDeviceName);
    /** False for the types whose buffer the host leaves alone (see DEVICE BUFFER SIZE). */
    static bool managesBufferSize (const juce::String& deviceTypeName);

    // =========================================================================
    // Short delay and device input (message thread; see SHORT DELAY, DEVICE INPUT)
    // =========================================================================
    /** Settings > Audio "Keep the delay short". Applied while playing. */
    void setShortDelay (bool on);
    bool getShortDelay() const noexcept { return shortDelay.load (std::memory_order_relaxed); }
    /** The spare blocks each output needed, "<type>|<output>|<buffer>" ->
        blocks, for persistence (onBufferChoiceChanged says when). */
    const std::map<juce::String, int>& getOutputSpares() const noexcept { return outputSpares; }
    void setOutputSpares (std::map<juce::String, int> spares) { outputSpares = std::move (spares); }
    /** The levels each output ran dry with, by the same key, for persistence:
        packOutputFailures (OutputPacer::State::failedLevels, the day of the
        latest). A device starts without them kOutputFailureDays later. */
    const std::map<juce::String, int>& getOutputFailures() const noexcept { return outputFailures; }
    void setOutputFailures (std::map<juce::String, int> failures) { outputFailures = std::move (failures); }
    static constexpr int kOutputFailureDays = 28;
    static int today() noexcept { return static_cast<int> (juce::Time::currentTimeMillis() / 86400000); } // since 1970
    static int packOutputFailures (uint32_t levels, int day) noexcept { return (day << 8) | static_cast<int> (levels & 0xffu); }
    /** The pacer's state; running == false without one. */
    OutputPacer::State getOutputPacerState() const noexcept;
    /** One more block for the output, as the first step of the overload
        back-off: true when there was one to give. */
    bool addOutputSpare();
    /** How long an input block waits for the callback that gets it because
        the output is held back (frames): a latency measurement's, never the
        listener's. */
    int getHeldInputSamples() const noexcept;

    /** Says whether anything reads the input device `inputName` (see DEVICE
        INPUT). Before openDevice(); refreshInput() when its answer may have
        changed (`asked`: by the user's wish for the input, which takes back a
        "none" in the input list). nullptr: the input always opens. */
    void setInputNeeded (std::function<bool (const juce::String& inputName)> needed);
    void refreshInput (bool asked = false);
    /** The input device that is open, or would be. */
    juce::String getInputDeviceName() const;
    bool isInputOpen() const;
    /** Opens the input for a measurement (true: it is open now), or lets it
        go again. Re-opens the device when that changes it. */
    bool borrowInput (bool borrow);
    /** An input could be opened (borrowInput). */
    bool hasInputToBorrow() const;

    /** Called on the message thread when raiseBufferOneStep() changed a
        floor, or when setAutomaticBufferSizeFromSavedState() was decided. */
    std::function<void()> onBufferChoiceChanged;

    // =========================================================================
    // Latency probe (message thread; see LATENCY PROBE)
    // =========================================================================
    static constexpr int kMaxProbeSessions = 2;
    /** Plays and records `sessions` (1 or 2) one after the other from the
        next device callback on; the second starts in the callback after the
        first ends (chain them with ProbeSession::chainTo). False (nothing is
        taken) while sessions are handed over or no device runs. */
    bool startLatencyProbe (std::vector<std::unique_ptr<latency::ProbeSession>>& sessions);
    /** One session (taken, `session` left empty, on success). */
    bool startLatencyProbe (std::unique_ptr<latency::ProbeSession>& session);
    /** The first session still handed over (nullptr when none): progress and
        finished(). */
    const latency::ProbeSession* getLatencyProbe() const noexcept;
    /** False once the device stopped or closed under that session (it no
        longer advances; takeLatencyProbe hands it back unfinished). */
    bool isLatencyProbeLive() const noexcept;
    /** Asks every session handed over to fade out and finish (one that has
        not played yet ends at once). */
    void cancelLatencyProbe() noexcept;
    /** Takes the first session back once it finished (or the device
        stopped): after the audio thread has provably let go of it. nullptr
        while it still runs. The next one (if any) is then the first. */
    std::unique_ptr<latency::ProbeSession> takeLatencyProbe();

    // =========================================================================
    // juce::AudioIODeviceCallback
    // =========================================================================
    void audioDeviceIOCallbackWithContext (const float* const* inputChannelData, int numInputChannels,
                                           float* const* outputChannelData, int numOutputChannels, int numSamples,
                                           const juce::AudioIODeviceCallbackContext& context) override;
    void audioDeviceAboutToStart (juce::AudioIODevice* device) override;
    void audioDeviceStopped() override;
    void audioDeviceError (const juce::String& errorMessage) override;

private:
    struct CaptureSlot
    {
        CaptureLanes lanes;
        std::unique_ptr<flub::platform::ProcessLoopbackCapture> capture;
        std::atomic<int> strip { -1 };
        std::atomic<bool> live { false }; // audio thread may read the FIFO
        uint32_t processId = 0;
        // Message thread only:
        int channels = 2;
        bool restartPending = false;       // stopped; to be restarted at the device rate
        int restartAttempts = 0;
        juce::String restartError;
        bool quarantined = false;          // released while a callback was stalled (see waitForAudioThreadToPass)
        uint64_t quarantineCounter = 0;    // callbackCounter when it was released
        // docs/11 E42e: the app's own output device (guarded by laneLock where laneChecker looks).
        std::unique_ptr<flub::platform::EndpointLoopbackCapture> endpointCapture;
        juce::String endpointId, endpointError;
        int endpointAttempts = 0;
        juce::uint32 endpointTriedMs = 0;
        bool checked = false;              // laneChecker services it
        // A 5.1 / 7.1 capture read by a stereo strip (moved there with
        // setCaptureStrip, or the layout changed under it) is folded here as
        // the chain folds its own 5.1 / 7.1 input (docs/11 E01, E27), not cut
        // to FL / FR: the BS.775 matrix and LFE path, at the surround fold's
        // -3 dB or, for FL / FR-only content (the detector, or the strip's
        // virt.input / virt.ownHrtf), at unity, ramped over 400 ms. Sized for
        // the FIFO's channels and the device block on the message thread
        // while the slot is not live (prepareCaptureFold).
        flub::AudioBuffer foldScratch;
        flub::Bs775Fold fold;
        flub::ActiveChannelDetector detector;
        flub::LinearSmoothedValue foldGain;
    };

    /** One complete engine: the MixEngine plus the audio thread's working set
        for it. Built and destroyed on the message thread only. */
    struct EngineInstance
    {
        flub::MixEngine engine;
        std::array<flub::AudioBuffer, kMaxStrips> stripBuffers;
        std::array<flub::AudioBlock, kMaxStrips> stripBlocks {};
        std::array<const flub::AudioBlock*, kMaxStrips> stripInputs {};
        std::array<float, kMaxStrips> appliedGainDb {};
        std::array<bool, kMaxStrips> appliedMuted {};
        float appliedCeilingDb = -1.0f;
        flub::AudioBuffer mixOutput;
        int numStrips = 0, maxBlock = 512, latencySamples = 0;
        int prerollSamples = 0;     // audible only after this many samples (latency + settle)
        std::vector<float> fadeIn;  // raised-cosine 0 -> 1 over kSwapFadeMs (its fade-out is 1 - fadeIn)
    };

    void handleAsyncUpdate() override;
    void timerCallback() override;
    void configureEngine (double sampleRate, int blockSize, bool fadeIn);
    std::unique_ptr<EngineInstance> buildEngine();
    void replaceEngineNow (std::unique_ptr<EngineInstance> next, bool fadeIn);
    void afterStructureChange();
    void collectRetired();
    void clearRemovedStrips() noexcept;
    void dispose (EngineInstance* instance);
    void processBlock (const float* const* inputs, int numInputs, float* const* outputs, int numOutputs, int numSamples,
                       StripSignalSource* offlineSource, uint64_t captureNowNs = 0) noexcept;
    void beginPendingSwap() noexcept;
    void mixSwap (const flub::AudioBlock& mix, int numSamples) noexcept;
    void applyPendingMixSettings (EngineInstance& instance) noexcept;
    /** Waits (at most kAudioThreadPassTimeoutMs) until a callback that may
        have read the old state has returned. False if it timed out while a
        callback was stalled; `startCounter` receives the counter it waited on. */
    bool waitForAudioThreadToPass (uint64_t& startCounter);
    static constexpr juce::uint32 kAudioThreadPassTimeoutMs = 250;
    void releaseSlot (CaptureSlot& slot);
    bool isSlotQuarantined (CaptureSlot& slot) noexcept;
    bool startCaptureInSlot (CaptureSlot& slot, flub::platform::ProcessLoopbackCapture& capture, uint32_t processId, std::string& error);
    void prepareCaptureFold (CaptureSlot& slot);
    void pullCapture (CaptureSlot& slot, int strip, const flub::AudioBlock& block, bool addToBlock, uint64_t nowNs) noexcept;
    void applyDeviceStartSafety (juce::AudioIODevice* device);
    void setSafetyState (DeviceSafetyState next);
    void applyGuardToOutput (float* const* outputs, int numOutputs, int numSamples, bool muted) noexcept;
    void applyOutputTrim (float* const* outputs, int numOutputs, int numSamples) noexcept;
    bool deviceInputFeedsStrip() const noexcept;
    void changeListenerCallback (juce::ChangeBroadcaster* source) override;
    void handleDeviceEvents();
    void noteExplicitOutput();
    std::vector<flub::platform::OutputEndpointIdentity> listEndpoints();
    void applySafeSpeakerProfile (bool on);
    void updateFallbackState();
    void scheduleRecovery (const juce::String& reason, int delayMs, bool checkHealth);

    flub::platform::PacedDeviceManager deviceManager; // JUCE's, its shared Windows outputs held back (SHORT DELAY)
    std::vector<flub::StripConfig> layout;

    // ---- Engine instances ---------------------------------------------------------
    // `instances` owns every live instance (message thread). `latest` is the
    // newest (message thread; getMixEngine). The audio thread (or the message
    // thread while no callback can run) uses `active`, plus `fading` - the old
    // engine - during a swap; pendingSwap / retiredSwap hand instances between
    // the two threads.
    std::vector<std::unique_ptr<EngineInstance>> instances;
    EngineInstance* latest = nullptr;
    EngineInstance* active = nullptr;
    EngineInstance* fading = nullptr;
    std::atomic<EngineInstance*> pendingSwap { nullptr }, retiredSwap { nullptr };
    std::atomic<uint32_t> swapsCompleted { 0 };

    // ---- Audio-thread working set (host level; per-engine state is in EngineInstance)
    std::array<int, kMaxStrips> hangoverRemaining {};
    int hangoverSamples = 24000;
    // A swap (or the fade-in after a device start, which has no old engine)
    // in samples since it began: the old engine's gain falls from
    // swapFadeOutStart, the new one's rises from swapFadeInStart, the old one
    // is retired at swapOldEnd and the transition ends at swapEnd.
    bool swapRunning = false, swapCounts = false;
    int swapPos = 0, swapFadeInStart = 0, swapFadeOutStart = 0, swapOldEnd = 0, swapEnd = 0;
    juce::Thread::ThreadID promotedThread = nullptr; // audio thread; reset while no callback runs
    void* promotionHandle = nullptr;
    bool lastStampFromHost = false; // the previous callback's interval clock (host time or steady clock)

    // ---- Cross-thread state ---------------------------------------------------------
    std::array<std::atomic<float>, kMaxStrips> stripGainDb {};
    std::array<std::atomic<bool>, kMaxStrips> stripMuted {};
    std::array<std::atomic<bool>, kMaxStrips> stripActive {};
    std::atomic<float> masterCeilingDb { -1.0f };
    std::array<std::atomic<int>, kMaxStrips> deviceInputFirst {};
    std::atomic<bool> alsaChannelOrder { false }; // the running device delivers ALSA's order (DEVICE CHANNEL ORDER)
    // The speaker position of each device input the callback receives
    // (flub::platform::SpeakerPosition; set at device start).
    static constexpr int kMaxDeviceInputs = 64;
    std::array<std::atomic<uint8_t>, kMaxDeviceInputs> deviceInputPositions {};
    // The device thread as the callback last saw it (REAL-TIME AUDIO THREAD):
    // audio thread -> message thread, published by the generation (release).
    std::atomic<uint64_t> audioThreadId { 0 };
    std::atomic<bool> audioThreadPromoted { false };
    std::atomic<uint32_t> audioThreadGeneration { 0 };
    std::atomic<double> deviceSampleRate { 0.0 }; // the running device's rate, for the callback period
    flub::CallbackTiming callbackTiming;          // written by the device callback only
    std::atomic<bool> engineReady { false }, callbackRunning { false };
    std::atomic<bool> configurePending { false }, notifyPending { false }, errorPending { false };
    std::atomic<bool> loopbackPair { false };  // loopback guard: the current pair loops (message -> audio thread)
    std::atomic<bool> safetyNotifyPending { false };
    float guardGain = 1.0f;                    // audio thread (or message thread before the callback starts)
    std::atomic<float> outputTrimTarget { 1.0f }; // safe speaker profile trim (linear), message -> audio thread
    float outputTrimGain = 1.0f;                  // audio thread: the trim as applied (ramps to the target)
    std::atomic<bool> deviceEventsPending { false };
    std::atomic<uint64_t> callbackCounter { 0 };
    std::atomic<uint32_t> structureGeneration { 0 };
    std::array<CaptureSlot, kMaxCaptures> captureSlots;

    // ---- Message-thread state ----------------------------------------------------------
    CaptureFactory captureFactory;
    struct NeuralModelSetup
    {
        NeuralModelFactory factory;
        flub::NeuralSlotConfig config;
        NeuralSafety safetyRule = NeuralSafety::AsConfigured;
    };
    std::array<NeuralModelSetup, kMaxStrips> neuralModels; // per strip index (setStripLayout moves them by name)
    flub::DeviceCorrectionSettings deviceCorrection; // every new engine starts on it
    double currentSampleRate = 48000.0;
    int currentBlockSize = 512;
    int deviceInputLatency = 0, deviceOutputLatency = 0;
    double pendingSampleRate = 0.0;
    int pendingBlockSize = 0, pendingInputLatency = 0, pendingOutputLatency = 0;
    bool callbackAttached = false;
    uint32_t swapsRequested = 0; // swaps published that the audio thread will complete
    juce::CriticalSection errorLock;
    juce::String lastDeviceError;
    DeviceSafetyState safety;
    std::vector<std::pair<juce::String, juce::String>> allowedLoopbackPairs; // (input, output)
    juce::String guardInputName, guardOutputName; // the pair last checked
    bool captureRestartNeeded = false;
    bool lastWaitTimedOut = false;      // waitForAudioThreadToPass gave up ...
    uint64_t lastTimedOutCounter = 0;   // ... while the counter stood here
    juce::uint32 lastCaptureRestartMs = 0;
    double graphQuantumMs = 0.0;
    ChannelMapQuery channelMapQuery;
    InputChannelMap inputChannelMap = InputChannelMap::None;
    RealtimeHooks realtimeHooks;
    bool realtimeHooksInjected = false;
    uint32_t realtimeGenerationSeen = 0;
    uint64_t realtimeThreadId = 0; // the thread audioThreadRealtime describes
    AudioThreadRealtime audioThreadRealtime;

    // Device selection and recovery (DEVICE SELECTION)
    std::unique_ptr<flub::platform::AudioDeviceWatcher> deviceWatcher;
    bool deviceWatcherInjected = false, deviceWatcherStarted = false;
    bool managingDevice = false;  // openDevice() ran: selection and recovery manage the device
    bool selecting = false;       // inside reselectOutput (its own device changes)
    OutputChoice chosen;
    OutputSelection selection;
    bool followDefault = false;   // setFollowSystemDefault
    juce::String lastExplicitOutput; // JUCE's explicit output as last seen: a change is the user's choice
    std::vector<flub::platform::OutputEndpointIdentity> endpointCache;
    juce::StringArray unavailableOutputs; // failed to open; skipped until the next retry or device event
    std::function<bool (const juce::String&)> headsetRecogniser; // setHeadsetRecogniser (docs/13, correction-6)
    juce::CriticalSection eventLock;
    std::vector<flub::platform::AudioDeviceEvent> pendingEvents; // guarded by eventLock
    uint32_t deviceEventsHandled = 0;
    RecoveryTiming recoveryTiming;
    bool recoveryPending = false, recoveryCheckHealth = false, suspended = false;
    juce::uint32 recoveryDueMs = 0;
    int recoveryAttempts = 0;
    uint64_t recoveryCallbackMark = 0;
    juce::String recoveryReason;
    bool safeProfileActive = false;
    bool reselectPending = false;       // a device event's second look, once the device type caught up
    juce::uint32 reselectDueMs = 0;
    static constexpr juce::uint32 kReselectSettleMs = 500;

    // Real-device soak hooks (REAL-DEVICE SOAK HOOKS)
    juce::String outputPin;                                  // message thread; read by audioDeviceAboutToStart
    std::atomic<bool> pinBlocked { false };                  // the started device is not the pin: silence
    uint32_t pinViolations = 0;
    std::atomic<StripSignalSource*> deviceSignalSource { nullptr };
    std::atomic<flub::StreamTap*> outputTap { nullptr };
    std::atomic<bool> deviceSilent { false };
    std::array<std::atomic<flub::StreamTap*>, kMaxStrips> stripInputTaps {}; // docs/13 S02 (setStripInputTap)
    ListeningSlot listening { callbackRunning, callbackCounter }; // LISTENING TEST (docs/13 S14)
    flub::MasterMeter masterMeter; // MASTER METER: process() on the audio thread, prepare() before a device's first callback
    std::atomic<uint32_t> deviceStarts { 0 }, deviceErrors { 0 };
    void enforceOutputPin();

    // Output underruns (OUTPUT UNDERRUNS). The probe and the meter's start()
    // belong to whoever holds underrunBusy: the message thread waits for it
    // (the callback holds it for one read), the callback skips its reading.
    OutputBufferProbeFactory outputProbeFactory;
    std::atomic<bool> underrunBusy { false };
    std::unique_ptr<flub::platform::OutputBufferProbe> outputProbe;
    OutputUnderrunMeter underrunMeter;
    std::atomic<bool> underrunsMeasured { false };
    OutputUnderrunMeter::Counts underrunsAtStart; // message thread: the counts when the device started
    void setOutputProbe (std::unique_ptr<flub::platform::OutputBufferProbe> probe, double sampleRate, double minLossSeconds);

    // SHORT DELAY
    std::atomic<bool> shortDelay { true };
    std::atomic<OutputPacer*> outputPacer { nullptr }; // the running device's, from its start to its stop
    std::map<juce::String, int> outputSpares;
    std::map<juce::String, int> outputFailures;
    juce::String outputSpareKey;        // of the running device, empty when its output is kept full
    bool outputChoiceUnreported = false; // onBufferChoiceChanged is due
    int growthWaitBlocks = 0;    // audio thread: callbacks a growth has waited for the captures
    void servicePacer (OutputPacer& pacer) noexcept;
    void rememberOutputSpare();
    void noteOutputSpare(); // the maps only; the device may be stopping

    EndpointCaptureFactory endpointCaptureFactory;
    bool endpointCaptureInjected = false;
    juce::CriticalSection laneLock; // laneChecker against the message thread's changes of a slot
    struct LaneChecker final : juce::Thread
    {
        explicit LaneChecker (AudioEngineHost& h) : juce::Thread ("Flubsound capture check"), host (h) {}
        void run() override;
        AudioEngineHost& host;
    };
    LaneChecker laneChecker { *this };
    std::atomic<uint64_t (*)()> clock { nullptr }; // nullptr: the steady clock
    uint64_t nowNs() const noexcept;
    void closeEndpoint (CaptureSlot& slot);
    void leaveEndpoint (CaptureSlot& slot); // its lane is not used from now on, and nothing known about it holds

    // DEVICE INPUT
    std::function<bool (const juce::String&)> inputNeeded;
    juce::String rememberedInput, lastExplicitInput;
    bool inputPicked = false, inputDeclined = false; // the user chose this one / "none"
    bool inputBorrowed = false, inputOpenedByPolicy = false;
    bool inputSeenOpen = false; // at the last look: who changed it since?
    bool wantsInput() const;
    /** The type's input devices are devices of their own. */
    static bool inputIsSeparate (const juce::AudioIODeviceType* type);
    bool inputIsSeparate() const;

    void readDeviceChannelMap (juce::AudioIODevice& device);
    std::array<int, flub::kMaxChannels> stripInputOrder (int firstInput, int stripChannels, bool alsaOrder) const noexcept;

    // Device buffer size (DEVICE BUFFER SIZE), message thread.
    bool autoBuffer = true, autoBufferPending = false;
    void decidePendingAutomaticBuffer();
    flub::param::LatencyProfileValue bufferProfile = flub::param::LatencyProfileValue::Balanced;
    std::map<juce::String, int> bufferFloors;
    juce::String lastBufferAttempt; // device|rate|target last asked for (not again)
    bool applyingBuffer = false;
    std::atomic<int> deviceInputChannels { 0 }; // set at device start (any thread)

    // Latency probe (LATENCY PROBE): owned here, read by the audio thread
    // through `probeLive` while handed over (slot i holds the i-th session;
    // the slots never move).
    std::array<std::unique_ptr<latency::ProbeSession>, kMaxProbeSessions> probeOwned;
    std::array<std::atomic<latency::ProbeSession*>, kMaxProbeSessions> probeLive {};
    int probeFront() const noexcept; // the first slot still owned, -1 when none
    void unpublishLatencyProbes() noexcept;
    latency::ProbeSession* probeInBlock = nullptr; // audio thread: the session processBlock mixes into the strips

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (AudioEngineHost)
};
} // namespace flub::app
