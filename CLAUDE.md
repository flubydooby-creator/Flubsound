# Flubsound Pro — notes for Claude Code

Flubsound Pro — Music & Gaming Edition: a real-time, system-wide audio enhancer.
It is written by **Flubes** (the owner) and **Claude**, co-authors (see AUTHORS.md).
The product is called **Flubsound**; never use any other name.

## Layout

- `core/` — `flub_core`, the C++20 DSP engine (no third-party dependencies, real-time safe).
- `app/` — the JUCE 9 desktop app "Flubsound Pro"; `plugin/` — "Flubsound FX" (VST3 / AU / Standalone).
- `tools/flubsound-cli/` — offline renders, `quality`, `analyze`, `demo` (before/after pairs), `latency-probe`.
- `tests/` — `flub_tests` (core) and `tests/app/` — `flub_app_tests`; golden files in `tests/golden/`.
- `docs/` — design docs; `docs/11-enhancement-report.md` is the roadmap (E01–E60, each with Status lines);
  `docs/13-studio-grade-roadmap.md` is the studio-grade roadmap (S01–S16, Status lines; owner go-ahead 2026-12-09);
  `docs/TRACEABILITY.md` maps requirements to code and tests.
- `installer/` — Windows Inno Setup script, macOS dmg script, Linux install script.

## Building on Windows (the owner's PC)

Requirements: Visual Studio 2022 or 2026 with "Desktop development with C++" (includes CMake and Ninja), Git.
The owner's PC has Visual Studio 2026 Community (MSVC 19.51). Run from the "x64 Native Tools Command Prompt"
(or call `VC\Auxiliary\Build\vcvars64.bat` first; MSVC must be on PATH; MinGW is not supported by JUCE 9):

```
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release -DFLUB_BUILD_APP=ON -DFLUB_BUILD_PLUGIN=ON -DFLUB_BUILD_TESTS=ON -DFLUB_BUILD_TOOLS=ON
cmake --build build --parallel
ctest --test-dir build --output-on-failure
```

- App: `build\app\FlubsoundPro_artefacts\Release\Flubsound Pro.exe`
- Plug-in: `build\plugin\FlubsoundFX_artefacts\Release\VST3\`
- Installer (optional, needs Inno Setup 6): `bash tools/scripts/package-desktop.sh build dist windows` from Git Bash.
- The first configure downloads JUCE (FetchContent), so it needs internet.

## Testing on real hardware (what only the owner's PC can do)

The owner tests on Windows 11 with Turtle Beach headsets. Real-device behaviour has never been checked
anywhere else, so these are the highest-value checks (see docs/11 §5 "gated" items):

- Per-app capture (routing panel) and the double-audio fix: an app captured per process must have its
  own output moved to another device (Settings › System › Sound › Volume mixer), or it is heard twice.
  Confirmed working on the owner's PC; the amber "original also audible" badge should flag it.
- Headset profile matching: Settings › Audio / the headset panel should name the Turtle Beach series.
  Record the exact Windows endpoint names in `tests/data/endpoint-names-corpus.txt` if one is missed.
- Headset on-board enhancement cap (Superhuman Hearing on → Footsteps / Detail capped, virtualiser off).
- Dongle re-plug into another USB port, hot-plug, sleep/resume (E51), Tournament mode with anti-cheat (E55).
- Warmth (Music macro 5): 0 → 100 should sound warmer (more 200 Hz body, softer highs) at equal loudness.
- `flubsound-cli demo --out demo` renders loudness-matched before/after WAV pairs with an index.txt.

Report findings in `docs/11` Status lines (owner-verified, with the device name and connection).

## Conventions

- Real-time rules: no allocation, locks or I/O on the audio thread; new audio-thread entry points are
  `FLUB_NONBLOCKING` and listed in `tests/test_rtsan.cpp`.
- A sound change needs before → after numbers (KnownGap tests, `tools/scripts/preset-render-diff.py`);
  golden files in `tests/golden/` are re-recorded only deliberately, once per change set. There are two render files: besides
  the strict render diff, run `flub_tests "Golden renders"` with `FLUB_GOLDEN_REFERENCE=1` (without it the case passes unread,
  and only CI's gcc leg compares `factory-presets.json`; MSVC gives the same values).
- Every test case stays under 2 s; warnings are errors in CI (`-DFLUB_WARNINGS_AS_ERRORS=ON`).
- Development branch: `claude/optimistic-ride-wvaohl`. A cloud session may also be pushing to it; pull
  before working and prefer a separate branch (for example `local/<topic>`) for local changes.
- Every commit ends with these trailers:
  `Co-Authored-By: Flubes <flubydooby@gmail.com>` followed by the Claude co-author trailer.

## Hand-over from the cloud session (2026-09-30)

### Current state

- docs/11 Phases 0–2 are done. Phase 3 ran in five batches, and the cloud session stopped after batch 5 at the owner's request.
  Each E-item's Status line in `docs/11-enhancement-report.md` says what is done, what remains and what is gated.
- `docs/12-feature-guide.md` is the Feature & Listening Guide. For every control it says what it does to the sound and how
  to check it by ear; the checks use `flubsound-cli demo`, A/B and the module ear.

### What was verified where

- **CI (GitHub Actions) runs again; the repository is public.** Billing blocked every job up to run 36695058369 (the
  hand-over commit 8e5a11c). Jobs start again from run 36783725945 (2026-09-30), but core failed on Apple Clang (from
  2026-10-01 on gcc too), so the app jobs were skipped until c2d05e5: its run 37427019405 had every core leg and the
  Linux app job green (the Windows and macOS app jobs failed). The Windows app job went green after caccf81
  (37444883054), the macOS one after 51abe53. **First fully green run after the hand-over: 37572308549** (51abe53,
  2026-10-07, all 11 jobs).
  Six of the items merged on 2026-10-07 (R1.1, R1.5, R4.4, R4.5 / R4.6, R5.3, E56) first ran together in 37598813718
  (055e792); all seven, with R1.2, first ran together in 37615196405 (b9d9ab7: the macOS core leg failed the paced
  VoiceCleanup test, the app, `asio` and `pipewire` jobs were skipped). On this branch the first run in which all their jobs ran is
  37634884865 (70a2a98): 11 of 12 green, the non-blocking `pipewire` job failed on an idle xrun (docs/11 E48). The
  code at HEAD (unchanged since 3554497) ran all 12 jobs green, `asio` included, in 37649158870 on `wip/pipewire-xrun` (the `wip/mac-neural` iterations on top of b9d9ab7 had run all
  12 jobs from 37617044054 and were all green in 37624502399).
  The branch's own run on that commit, 37654557630, ended as a failure in its first attempt, a GitHub-side failure to
  create the dependent jobs: its 7 core, sanitizer, RTSan and fuzz jobs were all green, the app, `asio` and `pipewire`
  jobs were never created (no failed step or error); its re-run (attempt 2) ran all 12 jobs green.
- **Batches 3–5 are built and tested on CI:** MSVC (windows-2022), gcc and clang (ubuntu-24.04), Apple Clang
  (macos-14, arm64), RTSan, ASan + UBSan and the fuzzers; app, plug-in, `flub_app_tests` and pluginval on all three
  OSes; the gcc golden-render step; the `pipewire` job. Locally on MSVC 19.51 too (step 1 below). The former risky
  spots (`Ctl.cpp`'s Winsock AF_UNIX path, the OSD's WS_EX styles and fullscreen query, the Enhanced virtualiser's
  arm64 scalar path) build and pass there. Until then batches 3–5 had run only on Linux in the cloud container.
- **Real hardware (owner-verified, Windows 11, Turtle Beach Stealth 600PC Gen 3 on its USB dongle):** headset matching
  (E16); per-app capture (Edge onto the Music strip) with the double-audio fix; recovery after a dongle re-plug into
  another USB port, headset off / on and sleep / wake (E51); by ear on the Music strip: Warmth, Width, Clarity,
  Loudness, Late Night, Podcast & Voice, A/B, the contour following the Windows volume, the Punch ticks on speech
  at Boost ~70 % (E53); after the high-Boost fade, music (The Veldt) at Boost 100 + Punch 100 "sounds a little
  better" (E04). **Run by the local session on the owner's PC** (not owner-verified, not on the headset): the R1.5
  device soak (S/PDIF output), the R4.5 router check (build 26200) and the R4.4 hotkey probe.

### Local session progress (Windows, from 2026-09-30)

- **Step 1 done.** First MSVC build (Visual Studio 2026, warnings as errors): app, plug-in, tools and tests build;
  `ctest` passes. Only three test files needed fixes (`getenv` → `_dupenv_s`, one unused X11 guard).
- **E51 owner-verified (2026-10-06):** dongle moved to another USB port and the headset switched off / on during per-app
  capture, and sleep / wake: the sound came back by itself every time.
- **Owner listening (2026-10-06, Music strip via Edge):** Warmth (warmer, same loudness), Width, Clarity, Loudness,
  Late Night, Podcast & Voice, A/B and the contour's Windows-volume follow all work; Classical & Jazz stays as voiced.
- **E16 owner-verified:** the owner's headset is a **Turtle Beach Stealth 600PC Gen 3** on its USB dongle; Windows
  names it "Speakers (Stealth 600PC Gen 3)", which matched nothing until a `stealth 600pc` token was added.
- **E34 done:** a preset's `smart` flag is applied by the app, the plug-in and the CLI (see the docs/11 E34 Status).
- **The 2 s rule:** the Scenes matrix is one case per row and level (34 cases) and the factory hot-programme and
  full-macros checks one case per preset (registered like the intent cases). On Windows two more causes were found:
  the core runner slept at 15.6 ms (no JUCE, so no `timeBeginPeriod (1)`; TestMain now calls it — NeuralSlot 13 s →
  ~1 s per case) and Windows file I/O made the WAV fuzz 17 s (now `readWavMemory`, the same parser, < 0.5 s).
  The cases that were still 2.0–7 s alone on the owner's PC (MSVC) are now split, assertions unchanged, each new
  name the old one plus " - <row>" (so docs references still match by substring); the printed measurements are
  identical before and after. Core: governed macros at 64..4096-sample blocks (one case per block, 1.2–1.6 s, plus
  the spread check over their memo), step/bed contrast (Footsteps + bell and Competitive FPS per level, ≤ 1.5 s),
  DriftFifo settling (per drift × packet, ≤ 0.65 s), the Chain sample-rate sweep (per rate, ≤ 0.8 s), the quality
  suite's meta-validation (4 cases, ~0.7 s), the maximizer at 12 dB on the quality suite (clipper default / off,
  ~1.2 s), Scenes metric validation (bypass per level, bell + cut, pump; ≤ 1.0 s) and the harmonics policy (2 cases,
  ~1 s). App: Voice Chat at -35 / -12 LUFS (per level, 1.3 / 1.6 s, plus the within-3-LU check over their memo),
  First Run - Game pink beds (3 cases, ~0.75 s), and AppRouting's outdated-pass case (2.05 → 0.05 s: it now wakes
  the worker for one more pass, so the flickering session's parity no longer waits out the 2 s refresh).
  Caveats: the two memo comparison cases (governed spread, Voice Chat within 3 LU) take < 0.01 s in a full or
  prefix-filtered run but re-render everything (8.4 s / 3.0 s) when filtered on their own. The ~25 core cases
  that read 2.0–3.0 s in a full run were **Windows power throttling of the runner**, not slow cases (2026-10-08):
  Windows 11 stops honouring the 1 ms timer of a process with no visible window and may run it under EcoQoS. Both
  runners now opt out like the app does (`SetProcessInformation` in `tests/TestMain.cpp`, the app's
  `SystemTuning::disablePowerThrottling` in `tests/app/AppTestMain.cpp`; 09dc1a4). Throttled, 2 of 4 full core runs
  also failed the paced VoiceCleanup case (64 worker wake-ups per second = the 15.6 ms timer, 70 of 196 frames
  missed). After: full core run 1161 / 1161 in 257 s (386 s throttled), no case at 2 s (slowest 1.66 s); app suite
  378 / 378 in 38.9 s, slowest 1.26 s. Nothing needs a split. Time cases with the runner as is (per-case times:
  stream its `[ RUN ]` / `[ OK ]` lines with timestamps); a run from a background script is now representative.
- **Soak click triage:** the EQ's discrete-change crossfade is now a smoothstep (2 of the 12 clicks, a preset switch);
  the other 10 are explained in docs/11 E53.
- **E20 automatic preamp:** the preamp's model counts Gaming Impact's LF burst (Impact 100: preamp 0.00 → −6.22 dB;
  no factory preset turns the preamp on, so nothing in the renders or golden files moves).
  Smart's bass multiplier now scales the burst as well (no factory preset turns Smart on).
  The burst's harmonics are now reserved under `bass.protect` with the lift: the 7 Impact presets' kick renders
  move (cleaner; their rows in both golden files re-based from MSVC deltas, to be confirmed by a Linux gcc re-record).
- **E04 step 5:** Quality sets Clarity's 1 ms look-ahead (Quality 1352 → 1400 samples at 48 kHz; the plug-in's PDC
  follows). The six Quality presets' rows in `tests/golden/preset-render-baseline.json` were re-based from an MSVC
  before → after diff; a Linux gcc re-record should confirm them.
- **Synthwave preset (owner request 2026-10-06):** a new Music preset for synthwave / synth-pop / progressive house
  (30 → 31 presets; demo pair `preset-synthwave`, 61 → 62 pairs). Its golden entry and render-baseline rows are MSVC
  values; a Linux gcc golden run should confirm them. Not heard yet (docs/11 E14 Status).
- **Analyser optional views (owner request 2026-10-06):** the default Spectrum + EQ look is unchanged; a View menu adds
  a hover readout (note + cents, levels), Diff (out − in), Sharper lows (8 kHz-decimated long FFT below 300 Hz),
  Spectrogram, Stereo width (new `AnalyzerTaps::postSide` ring), Freeze and Piano keys, persisted in `ui.analyzer`
  (docs/06 §6.4.1, docs/12 §8, `tests/app/test_app_analyzer_views.cpp`). Not yet seen on the owner's screen.
- **Analyser visualisers (owner request 2026-10-06):** a framework (`app/Source/ui/vis/`: `Visualiser` interface,
  `VisualiserRegistry.cpp` list, `VisualiserHost`) for optional views in place of / beside the spectrum or as a strip,
  chosen in View › Visualiser and persisted in `ui.analyzer` (13 fields; older values still read). Six views:
  goniometer, stereo field by frequency, correlation strip, loudness history, waveform before / after, gain-reduction
  history. The post side tap became `AnalyzerTaps::postStereo` (aligned mid / side pairs). Adding a view = new files +
  one registry line (docs/06 §6.4.2, docs/12 §8, `tests/app/test_app_visualisers.cpp`, screenshot states `vis-<id>`).
  Not yet seen on the owner's screen.
- **Eye-candy visualisers (owner request 2026-10-06):** a 3D waterfall (`waterfall-3d`: 6 s of the output spectrum as a
  hidden-line landscape) and a radial spectrum (`radial-spectrum`: mirrored ring with a bass pulse and the momentary
  LUFS), plus a visualiser window (View › *Open in a window*: any main view or the spectrum / spectrogram, F11 / Esc
  borderless full screen, second monitor, persisted in `ui.visualiserWindow`, off in Tournament mode) (docs/06 §6.4.2,
  docs/12 §8, `tests/app/test_app_visualiser_window.cpp`). Not yet seen on the owner's screen or at 60 fps on real music.
- **Music-theory views (owner request 2026-10-06):** a multi-pitch estimator (`vis/PitchEstimator.*`: 16 kHz-decimated
  0.51 s Blackman FFT, harmonic summation over C1–C8 with iterative subtraction, one bass note below C3) and
  `vis/MusicTheory.*` (chord naming incl. slash chords, a steadying chord tracker, Krumhansl-Schmuckler key over a
  15 s window). Piano keys can light only the fundamentals (View › *Piano keys: fundamentals only*, persisted as
  keys field 2 / 3 in `ui.analyzer`); three visualisers: *Chord name* (`chord`, main / strip), *Chromagram*
  (`chromagram`, main / strip, 15 s history, key in the header) and *Song key* (`key`, strip) (docs/06 §6.4.2,
  docs/12 §8, `tests/app/test_app_music_views.cpp`). Checked only on synthetic tones and the app's own test music
  (Am-F-C-G with drums: Am, F, C read, A minor); not yet heard / seen on real songs on the owner's screen.
- **R1.1 review fixes (2026-10-07, merged):** with a programme playing, *Through Flubsound* fades the output out at its start and opens it as the first sweep arrives, so the programme's tail no longer sets the −18 dBFS cap (fake device, programme at −1.1 dBFS: cap −16.94 → 0.00 dB, sweeps −38.8 → −21.9 dBFS). *Both* hands both passes over at once, chained on the audio thread, so nothing plays between them (was 0–500 ms of programme). A Through cancel brings the programme back uncapped, and the probe pointers are loaded with seq_cst. The buffer follows the profile chosen by hand, stored as `device.bufferProfile`, so the overload response's step does not shrink it after a restart. On the first start with *Automatic buffer size*, a buffer size picked before keeps Automatic off. The back-off now doubles the size per step, with a 5 s hold. The Game strip measures 7 samples (0.15 ms) more than its reported engine latency because of the virtualiser, and the result says so. Tested with fake devices only (330/330 app tests; green on CI since run 37624502399, on this branch since 37634884865); not on the headset.
- **R4.5 review fixes (2026-10-07, merged):** measured here (build 26200, opt-in real check): Windows moves only streams an app opens after a per-app device change, in both directions. So an app that is playing when Flubsound puts it back (unassign / option off / quit) keeps playing to S/PDIF and, no longer captured, is not heard until it restarts its playback. Flubsound now says so (amber "Not heard" notice on the routing panel and in Settings › Routing; a log line at quit), and the texts no longer promise otherwise. Moves are now kept per executable path (two game.exe files, Discord's update folders). A crash during a re-point keeps the record ("from" in the journal). The automatic silent device skips outputs named Speakers / Headphones / Headset and any output an unassigned app plays to. The input-map line says when the device input is not processed. Return in the fix dialog is back on "Open sound settings". `canMoveAppOutput()` defaults to false (only Windows says true). Owner check still open: does Edge or a game play to the headset again after an unassign without a reload?
- **R4.4 review fixes (2026-10-07, merged):** clicking reset, the switch, Pick a free one or typed entry in Settings › Hotkeys now ends a recording first, and resuming always re-registers. Before, a chord recorded after clicking reset was saved but not registered while the page said all were registered. The recorder refuses system chords (Alt+F4, Alt+Space, Ctrl+Alt+Delete, F1-F12 alone) and, when recorded, one-modifier app chords such as Ctrl+C; typing one still takes it. Pick a free one offers only Ctrl+Alt+Shift alternatives (Ctrl+Alt+Shift+F1-F11 replace the Ctrl+Alt+letter ones, which AltGr types on); a probe on the owner's PC found them free. The row says "Could not register", the notice lists every hotkey still failing, Space / Shift+F10 / screen-reader actions reach the field, and Windows maps AZERTY and Cyrillic keys to their letter or digit key. MSVC: flub_tests pass; flub_app_tests 321 of 321 in a second ctest run (the first full run had one unrelated route-journal timing failure that then passed 5 of 5). Owner check: in the running app, click a chord, press Space and record one; click reset during a recording; check that Alt+F4 is refused.
- **R1.5 real-device soak (2026-10-07, docs/11 E53):** `Flubsound Pro --device-soak --device "<output>" [--type ...] [--buffer n|min] [--minutes m] [--report f.json] [--dump t,...] [--allow-audible]` (shell/DeviceSoak.*, docs/06 §11.1; rows: `tools/scripts/device-soak.py`, which redirects the output - the app is a windowed program) plays the full engine on one pinned output (the host only asks for that output; a device JUCE opens by itself is silenced and closed) with temporary settings (never created or written), generated game + music inside the callback and seeded automation (15 action kinds), and reports callback timing, xruns, CPU, restarts / errors, memory and the discontinuity detector's findings on the engine's output as handed to the device (device underruns are not visible; late callbacks are the proxy) with a triage class. It refuses the system default output without --allow-audible, closes its device before freeing its source and tap, and `--replay <report.json>` re-runs the session on a virtual device (a detection that comes back - same type within one block + 3 ms of the same frame - is the DSP's own; a damaged report exits 2). Soak only on "Digital Audio (S/PDIF) (High Definition Audio Device)" (silent), never the headset. Results on the owner's PC (busy with other builds; rows ran on earlier builds of the soak driver with the same real-time path): Low Latency 480 samples 10 + 30 min and shared 10 min: 0 late / over-budget callbacks, 0 dropouts in the engine's output, 0 NaN / restarts; 128 samples: 0.4 % overruns while builds ran beside it, 0.008 % in a quiet rerun; all 11 detections of rows 1-2 came back in the replay at the same frame (DC steps at the threshold on explosions, one click from the fold headroom's instant attack, E28a - owner decision), so none came from the real-time path. Review fixes (3cb3561): --dump near the start, damaged --replay reports and a stopped virtual device no longer crash or spin; the test loop gcc / clang reject is fixed. Built and tested in CI's three app jobs since run 37624502399 (on this branch since 37634884865).
- **R5.3 neural (2026-10-07, merged; green on CI since run 37624502399, on this branch since 37634884865, with the macOS worker fix 70a2a98):** an in-house inference runtime, TinyNet (`core/include/flub/neural/TinyNet.h`: Dense / causal Conv1D / GRU, the validated `.fnn` format with CRC and int8 rows, allocation-free `run()`), `ControlKind::BandGains` (an STFT band-gain renderer in `AsyncModelProcessor`, L = frame x (2 + safety); its circular-convolution wrap measured 56 dB under the output at worst, `tools/neural/renderer_aliasing.py`) and a first trained model, the experimental **neural voice cleanup** for the Chat strip (`VoiceCleanupRunner`, 51 k params, `presets/neural/voice-cleanup.fnn` embedded in `core/src/neural/VoiceCleanupModelData.cpp`), trained here with numpy only on 4 h of synthetic speech in noise (`tools/neural/`). Held-out synthetic set: +4.7 dB SNR and -19.9 dB between words (spectral gate +3.5 / -6.1 dB, Quality only), clean speech -0.24 dB (gate -0.04); 27 us per 5 ms frame. Off by default: Settings > Processing > Voice chat (`chat.neuralCleanup`) with a fixed-height Status line that names the fix when it cannot run; +960 samples on the Chat strip only at 48 kHz / 480 in Balanced or Quality (512-sample buffers: 25 ms, Quality only). The host resolves the safety frames for every engine it builds (`AudioEngineHost::NeuralSafety::OneDeviceBuffer`), and neural models follow their strip by name on a layout change. A paced real-time test misses 0 of 196 frames. CLI `--neural voice-cleanup`; demo pair `neural-voice-cleanup` (63 pairs; `demo --only neural-voice-cleanup`; the scene's noise sits 17.7 dB under the voice). Retrain with `python tools/neural/train_voice_cleanup.py all --work <dir> [--cli <flubsound-cli>]`; the .fnn, the embedded .cpp and `tests/neural_reference_data.h` change together. Docs: 03 §16, 09 §1.1, 11 E35 / E23, 12. Owner: listen to `neural-voice-cleanup`, then try the switch on real Discord audio.
- **E56 OSD on macOS and X11 (2026-10-07, CI-verified):** on macOS the OSD sits in its own non-activating `NSPanel` (`app/Source/ui/OsdNative_mac.mm`). It never becomes the key or main window, ignores the mouse and is set to show on every Space and over fullscreen apps. On X11 it has an empty input shape (`OsdNative_linux.cpp`): input rectangles 1 → 0, and the query is now error-checked, so a failed query reads -1, not 0. `test_app_osd.cpp` asserts the focus on all three OSes. On the macOS runner it first makes the test process the active app with a key window (`tests/app/AppTestSupport_mac.mm`); the CI line reads "this app active yes, key window the focus holder's, unchanged by the OSD". The CI Linux app job runs under Xvfb and every app job uses `ctest -V`. Runs 37580674924 (36e2c33), 37585159151 (3b27287, review fixes) and 37588059080 (ce1666e) on branch wip/macos-osd: all 11 jobs green. Not yet tried on a real Mac or a Linux desktop with a fullscreen game.
- **Merge of 2026-10-07:** the six branches above were merged with an independent audit; the device soak now turns
  *Automatic buffer size* off before its device opens (R1.5 x R1.1), the callback writes the soak tap after the latency
  probe, and the docs' stale "CI cannot run" statements are updated (commit 8fda1ff).
- **R1.2 audio backends (2026-10-07, merged after the six above; Linux code CI-verified only):** the native PipeWire device type opens `libpipewire-0.3.so.0` at run time (`pipewire/PipeWireLibrary.*`: dlopen and a dlsym table; the app links no libpipewire, CI checks there is no NEEDED entry and runs the app with the library hidden), so one binary starts without PipeWire and keeps ALSA / JACK. A first start prefers the node only when PipeWire plays the audio (a server answers and has an output sink that is not Flubsound's, `pipewire::serverPlaysAudio`), so a PulseAudio desktop keeps ALSA (pulse-alsa). The node counts its own xruns (`XrunCounter`: a cycle finished late or cycles missed; the first two cycles of a run, after a restart or a new driver are not judged, and the device takes its baseline at its first callback) for the header's `xr` and the overload watchdog, stamps each block with the driver's time for the E45 timing, reports a removed node or a lost server to the host's E51 recovery directly (JUCE 9.0.2 drops `audioDeviceError`; a test pins the gap) and drops a stale node error on close. Final CI run 37605340907 (branch wip/pipewire-backend, all 12 jobs green): no start-up xrun in 20 of 20 loops (before 4-9 of 20), wall clock 2.6664-2.6671 ms mean against 2.667 ms. ASIO is a build option: `-DFLUB_ASIO=ON` with `FLUB_ASIO_SDK_DIR` (an SDK you downloaded) or `FLUB_ASIO_FETCH` (the official SDK 2.3.4 archive, SHA-256 pinned, used under its GPLv3 option; `cmake/FlubAsio.cmake`), off by default; CI's non-blocking `asio` job builds and tests it and uploads nothing. Settings > Audio shows a **DEVICE TYPE** note for ASIO and Windows Audio (Exclusive Mode) (single client; the Windows way in for other apps: per-app capture with the app's own output moved, a virtual cable on exclusive mode's input, or a shared type) and for PipeWire, right under the device selector (so the selector never moves) and above R1.1's LATENCY panel (`tests/app/test_app_device_types.cpp` checks both places). Owner decision: the ASIO licence for a published build (docs/02 §6: Steinberg's proprietary licence with a signed agreement, or GPLv3 for the whole build). Not yet tried: a real ASIO driver, exclusive mode with the per-app way in, a Linux desktop or real sound card. MSVC here: flub_app_tests 378/378, full ctest passes.
- A build fails at the link step (LNK1104) while `Flubsound Pro.exe` is running; the tests still build and run.

### Merged 2026-10-07

The seven requirement items are merged into this branch: R1.1 latency measurement + automatic buffer, R1.2 PipeWire
native + ASIO option, R1.5 real-device soak, R4.4 hotkey conflicts, R4.5 move-away routing + R4.6 input map, R5.3
TinyNet + experimental neural voice cleanup, E56 macOS / X11 OSD (merge fixes 8fda1ff, 975afb9). After the merge:
the neural worker's macOS scheduling (70a2a98) and the PipeWire xrun case that attributes an idle xrun to a
scheduling stall (d4f05a5, 5e04bac, 3554497). The worktrees `.claude/worktrees/wf_ac6c1e42-cb8-1..7` are kept for
reference; nothing on them is left to merge. The temporary remote branches `wip/macos-osd`, `wip/pipewire-backend`,
`wip/pipewire-xrun`, `wip/mac-neural`, `wip/mac-neural-check`, `wip/mac-neural-diag` and `wip/mac-neural-diag2`
(CI iterations) were deleted on 2026-10-08 with the owner's OK.

### Merged 2026-10-08

Five open software items (workflow wf_7df3eb45-bb4: implement, independent review, fix; each had all 12 CI jobs
green on its own `wip/` branch) are merged as an implementation commit and a review-fix commit each (cd98552 ..
1835002), with no textual conflict. An independent audit found no code problem (the E22 numbers are unchanged on
the merged tree, though its bypassed chains now pass E53's smooth take-over) and stale or false docs statements
(CI state, the soak known gap, docs/12 §13), all fixed. Locally the full ctest passes (flub_tests 1161,
flub_app_tests 378) and the strict render diff reads 0 of 5121 with the merged CLI; **the merged code (1835002) ran
all 12 CI jobs green in run 37741568844**.

- **E59 render-diff baseline on CI.** CI's gcc `core` leg runs `tools/scripts/preset-render-diff.py --strict
  --largest 20 --print-moved` against `tests/golden/preset-render-baseline.json` ("Preset render diff (reference
  platform)", about 30 s, **blocking** like the golden renders). `--strict` fails a render when a value moves by more
  than 0.02 dB / LU or 0.02 points (governor scale 0.002), the latency changes, or a render is added or missing;
  without it the script keeps its 0.1 dB default for local diffs. A probe on every core leg (run 37722477794) read
  0 of 5121 values different on gcc 13.3, clang 18.1, MSVC 19.44 and Apple Clang 15 (arm64), MSVC 19.51 locally too,
  so the 48 MSVC-derived rows (E20 Impact, E04 step 5 Quality, Synthwave) were already the gcc values; nothing was
  re-based. **A change that moves a factory preset's render, even below the tolerance, re-records the baseline
  (`--update`; MSVC is fine) in the same change**; `--print-moved` prints every moved line in the CI log. The golden
  renders, the render diff and the demo pack run whenever the build succeeded.
- **E28 comb row met.** The Enhanced renderer references each speaker's delays to its nearer ear: comb 18.88 →
  9.38 dB (< 12); Classic is bit-identical (render diff 155/155 at 0 dB). A renderer switch relearns the level match
  (7.1 correlated pink: +2.96 dB in the first 0.5 s and still +1.00 dB 2.5 s later → within 0.34 dB from 0.5 s on).
  Trade: the far ear of a same-side pair combs deeper at 1.3 kHz (FL + SL right ear −25.1 → −37.8 dB, only 4-7 dB
  under the near ear); the ILD at 16 kHz is up to −3.25 dB off the analytic sphere (Classic −1.78 dB). Not heard.
- **E22 chat room inside the duck.** With *Duck game under voice chat* on, a gain after the Game strip's ceiling
  limiter leaves room for the chat under the master ceiling, never deeper than the floor
  (`ChatDucker::kDefaultRoomFloorDb` −6 dB, kept by the owner 2026-10-08; `MixEngine::setChatRoomFloorDb`, 0 dB = off; the app does
  not set it yet). A silent chat leaves the offset ceiling alone, exactly. A −14 LUFS teammate under −1 dBFS
  explosions: chat drop 0.82 → 0.45 / 0.18 / 0.15 dB at floors −6 / −9 / −12 dB (game peaks pulled down 4.7 / 7.4 /
  10.0 dB); 0 clicks with the Game strip at 0 to +12 dB; +7 to +11 ns per sample. The duck limiter's release no
  longer stalls at −0.0019 dB (the stage idles again). Synthetic signals only.
- **E53 soak follow-ups.** The bypass reference's limiter takes over smoothly (`LimiterEnvelope::smoothTakeover`,
  only the chain's `dryLimiter`): loud scene at +10 / +16 / +22 dB input gain 7 / 12 / 9 → 0 clicks; nothing moves
  with bypass off. The user-gaming 97.05 s "false positive" is real: a one-sample step from the positional-focus
  guard's instant attack (owner decision). The detector's broadband check is opt-in (`--band-check`; it would hide a
  break made ahead of an EQ high cut such as Lo-fi Chill's 10 kHz). The soak programme is now the same on every
  compiler (clang drew its random numbers in another order). `soak.py --minutes 2`: user rows 14 → 5 clicks, 0 while
  bypassed.
- **R5.3 / E35 neural worker woken by the audio thread.** `AsyncModelProcessor::process()` signals a `WakeEvent`
  (SetEvent / futex / Mach semaphore; that one OS call is a documented RTSan exemption) instead of the worker
  polling: wake-ups about 1 500 → 100 per second on macOS / Linux, about 500 → 100 on Windows; idle 7-10 per second;
  worker CPU on macOS 28-32 → 10-12 ms per second; `process()` up to about 20 µs higher. Polling stays as the
  fallback; its paced test twin prints its misses instead of bounding them. No sound change. Not yet on a real Mac.

The worktrees `.claude/worktrees/wf_7df3eb45-bb4-1..5` are kept for reference; nothing on them is left to merge.
New temporary remote branches: `wip/golden-gcc`, `wip/e22-room`, `wip/neural-wake`, `wip/neural-wake-print` (a
print-only CI step, never merged), `wip/e53-bypass-limiter`, `wip/e28-comb`; all deleted on 2026-10-08 with the owner's OK.

### Merged 2026-10-10: the 3D brain visualiser (owner request 2026-10-09)

Owner request: a 3D brain view of how the music travels through the brain, **based on real neurology**. The owner
approved a three.js browser mock-up after four rounds (a turning 3D point-cloud brain he loves; connected nerve
tracts; no orbs; landing spots that brighten and grow with intensity, dark when quiet). Built by workflow
wf_0f5beb3e-d6e (implement, two independent reviews - neuroscience / look and code -, fix, verification: approved)
and merged as f18dcf3 (implementation) and 5f74783 (review fixes); the owner said "commit when ready".

- `app/Source/ui/vis/BrainView` ("brain", main view and visualiser window; View › Visualiser › Brain), with
  `BrainAnatomy` (stations from approximate MNI coordinates, table and sources in docs/06 §6.4.2; 44 tracts, 12
  crossing the midline; Greenwood cochlea map, Heschl's gyrus tonotopy), `BrainListener` (32 bands per ear and
  onsets from the post tap; kick, snare, chord surprise against the key, build-up and drop heuristics) and
  `BrainActivity` (delayed readout along the pathway: ear → CN → olive → lateral lemniscus → IC → MGN → Heschl's
  gyrus at 2 / 3.5 / 4.5 / 5.5 / 9 / 15 ms shown 20× slower, crossing 65 / 35 above the olive; beat network,
  ERAN → right IFG, dopamine → caudate (build-up) / accumbens (drop)). CPU rendering, no OpenGL; caption: a model
  from published research, not a scan.
- Review fixes: it was drawn as the brain's mirror image (now tested at 21 angles / tilts); the olive is wired as in
  Grothe, Pecka and McAlpine 2010 (MSO both ears 0.5 / 0.5, LSO own ear less 0.5 × the other via the MNTB); pauses
  and track gaps no longer fake drops / build-ups, nor does a re-struck chord; NaN / inf input no longer latches the
  view; a still, dark brain is not re-rendered.
- Tests: `tests/app/test_app_brain_view.cpp`, 24 cases (each ≤ 1.15 s alone at ~50 % load); 8 of them failed on the
  first implementation, exactly the review bugs. CI on `wip/brain-view`: 37918984219, 37927298969, 38030655885 (all
  12 jobs green; 38030655885's `pipewire` job needed a re-run, docs/11 E48 2026-10-10).
- Measured: a left-ear tone lights the right Heschl's gyrus 0.50 vs 0.17; app test music 23 of 24 kicks, 0 false
  beats, 0 build-ups / drops; render 2.4-3.0 ms at 1280×720 and 4.0-5.1 ms at 1920×1080 on CI (aim ~4 ms; the owner keeps full screen sharp).
- Limits (docs/06, docs/12): heuristics checked only on the app's test music and synthetic signals. Not yet seen on
  the owner's screen.
- **Snare rule (owner decision 2026-10-10; 8f075e5 + review fixes 0c0dd7b; CI on `wip/brain-snare` 38043023987, all
  12 green):** a snare-like hit is a beat only when it repeats like a drum beat: its gap and the gap before are
  0.2-2.3 s and match within 8 %; or nothing snare-like came since the last counted snare and it lands 1 or 2 of
  that pattern's gaps later (one missed snare is bridged); or it is the next slot after three steady counted beats
  (`BrainListener::snareRepeats`, `getSnareHits()`). Other hits only light the hearing pathway. Before → after:
  irregular gunshots 9 → 0, automatic fire 10 → 0, 3-round bursts 21 → 0, 30 s random fire 35 → 1, irregular noise
  bursts 9 → 0; a 120 BPM backbeat 6 → 4 and a 60 BPM one 8 → 6 (from the third snare); test music unchanged.
  Limits: steady game sounds count from their third hit (a gun at its cycle rate, about half of human taps at
  ±10 %, steady footsteps); a gun at exactly 300 a minute flaps; the two snares after a fill or tempo change and
  most syncopated snares do not count; low-thud footsteps and explosion booms can read as kicks (kick rule
  unchanged, a follow-up). 36 brain cases; app suite 414 / 414.
- **Zoom (owner request 2026-10-13; d85dfc7, CI 38348675828 green):** the view starts 1.2× closer than the framing
  that fits the ear rings (`BrainView::kDefaultZoom`); the mouse wheel (~15 % a notch), a trackpad pinch and the
  menu's Zoom in / out go from 0.7 to 3×; *Reset view* restores it. 37 brain cases, app suite 415 / 415. The
  owner's app was running, so his copy is rebuilt only when he closes it.
- **Kick rule (2026-10-13 .. 10-25; merged 688981c + review fixes 5686540; CI on `wip/brain-kicks` 40079067050 and
  40173992719, all 12 green):** a kick-like hit is a beat only when it repeats like a drum beat (the snare rule's
  test, each kind with its own pattern: `BrainListener::repeatsLikeADrumBeat`, `HitPattern`, `getKickHits()`); a
  counted kick pattern carries over the kick-like hits between its beats (a rolling bass); the kick detector no
  longer misses kicks on the hop grid's phase (`kLateOnsetDb`). Before → after: irregular footsteps 20 → 1 of 20,
  explosion booms 3 → 0, four on the floor 16 → 14 beats (from the third kick), test music 23 → 21 of 24. Limits:
  a steady walk or run still counts; a steady walk over a song hides some kicks; syncopated kicks and double kicks
  faster than 5 a second do not count (their snares still do). 55 brain cases; app suite 433 / 433.
- The worktree `.claude/worktrees/wf_0f5beb3e-d6e-1` (branch `worktree-wf_0f5beb3e-d6e-1`, also `a8206a0` with the
  last test split) is kept for reference; the remote branch `wip/brain-view` was deleted on 2026-10-10 with the
  owner's OK. Full screen stays sharp (owner, 2026-10-10). The mock-ups (`brain3d_v4.html`, `brain3d_v5.html`) and screenshots (`brain-shots/`) are in the session
  scratchpad.

### Merged 2026-10-25

**Three software items** (workflow, each built, independently reviewed and fixed in its own worktree): (1) the brain
view's kick rule (688981c, 5686540), (2) the E28a fold headroom release (9c1ceca, d8e61f2: after an over the gain is
exactly 0 dB 10 ms + 150 ms × ln (depth / 1e-6) later at every rate from 8 to 384 kHz; before it stalled at
-0.0019 dB for the session; no factory render moved; CI on `wip/fold-release` 38357749878 .. 40174705305, all 12
green) and (3) the E48 PipeWire idle-xrun attribution (d7ea363, d502295, bc48bcc: a cycle's own work is its CPU
time less the hypervisor's measured share from each vCPU's Hyper-V run time, `tests/app/CallbackStallAttribution.h`,
root helper `tools/scripts/hv-vp-runtime.py` in CI; bounded with the vCPUs at its ends only when the thread's
migrations prove them; steal explains nothing; own work at or over the period fails on every path; CI on
`wip/pipewire-steal` 40173831647 (600 extra loops) and 40175830352, all 12 green; the 2026-10-10 failure is still
unreproduced).

**The preset audit** (owner request 2026-10-24: "make sure all presets are set up correctly; not sure why Late Night
sounds louder than Flubsound Signature; make sure all presets are set up to fully maximize their potential
benefits"; workflow wf_7f61caa4-71e: audit of all 31 presets, plan, implementation, independent review (approved,
seven minors, all fixed); merged as b91c8d6, 4b5fdba (render baseline, 16 presets, 69 renders) and 4538f3a; CI on
`wip/preset-audit` 40174174351 and 40179849176, all 12 green). Details, before → after numbers and costs: docs/11
E14 / E19 / E21 Status 2026-10-24 and the *Loudness policy* in `presets/README.md`. Not heard yet.
- **Why Late Night was louder:** it is a leveller (about -20 LUFS for any source) and Signature keeps its input's
  loudness, so on any source under about -20 LUFS (Edge or YouTube below full volume, quiet videos) Late Night won an
  unmatched switch. Now `comp.makeup` 11.8 → 8 dB: about -24 LUFS (Night Mode Gaming's level), bands identical.
- **Loudness policy:** Signature is the reference; presets that do not level play within about ±1.5 LU of it (Club
  Loud and Laptop Speakers excepted); gaming presets lift a quiet bed by about 1 dB at most (`max.bedLift` 1 in
  Horror, Cinematic, Racing, MOBA and 7.1); the levellers aim at a fixed level (night -24, speech -16 .. -20 LUFS).
  A plain preset switch is not loudness-matched: compare with the browser's preview or the header's A / B.
- **Other changes:** sub shelves that hold on -14 LUFS streams (`bass.protect` Signature -6, Synthwave and
  Electronic -4, R&B -6); mono bass removed from Punchy Pop, Rock, Wide Stage, R&B, Electronic and Synthwave (kick
  0-10 ms -5.1 .. -6.9 → +1.1 .. -2.0 dB); Club Loud LF-first limiting; Lo-Fi drive 6 → 3 dB, width 0.85 → 0.75;
  Audiophile Subtle without the Quality suggestion; Podcast's description. Cost: more limiting on dense -9 LUFS
  masters, and Signature's protection knee distortion now at the level of a -14 LUFS stream (multitone at -14 dBFS
  RMS -29.9 → -25.0 dB, below 100 Hz).
- **Owner decisions** from the audit: the list with the audit's recommendations is docs/11 E14's *Owner decisions*
  line (Late Night's level, Bass Head's mono bass and harmonics, Club Loud with Smart on, the Racing / MOBA /
  Cinematic / Horror re-voices, Voice Chat's level, Crystal Clarity Relative presence, Audiophile crossfeed, the
  hot-only preamp for Orchestral and Acoustic, accepting the hot-master cost, Signature -6 or -12, Orchestral's
  protect, the app keeping the contour across preset loads and showing the level change on a switch). Engine
  follow-ups named there: side-only mono bass and a smoother bass-protection gain first.

The worktrees `.claude/worktrees/wf_*` of these four items are kept for reference; their remote branches
`wip/brain-kicks`, `wip/fold-release`, `wip/pipewire-steal` and `wip/preset-audit` are still on GitHub (delete only
with the owner's OK). The owner's app is rebuilt only when the owner closes it.

### Merged 2026-12-25: the brain view's wiring

Owner request: "in the visualizer what if we seperated the wiring for the brain out more so its not just one tube from
ear to brain". Merged as f5f0438 (one feature commit) with two CI fixes from `wip/studio-batch1` (a02f43c macos-15
runners, dedc0e0 pluginval without `unzip`). CI on `wip/brain-wiring` 51824938777: all 12 jobs green (one re-run for a
cancelled job). Two agents reviewed the first draft's pictures; the code has had no independent review yet.
- 450 separate wires in 46 tracts (before: 44 single tubes). Each ear has 32 nerve wires sorted by pitch, each from its
  own place on the cochlea, splitting in two in the cochlear nucleus; the brainstem routes run apart; 32 wires fan out
  onto Heschl's gyrus; the beat, chord and reward lines are loose strands. The nuclei light at the note's place. The
  caption says that a wire stands for about a thousand fibres and that they are spread apart (docs/06 §6.4.2, docs/12).
- Render time old → new (medians on the owner's PC): 3.05 → 4.04 ms at 1280×720, 6.17 → 7.39 ms at 1920×1080.
  62 brain cases; app suite 447 / 447 on that branch.
- Limit: when an ear points straight at the viewer (6 of 48 views in a turn) its nerve is seen end-on as a small tuft.

**Built, not merged** (on their own branches; merge only on the owner's word):
- `wip/studio-batch2` (601f7ae): 13 studio-roadmap features (docs/13 there). CI 51399159309 green. The owner paused the
  independent review ("dont advance to review").
- `wip/low-delay` (be282b0, CI 51986508298 green, on top of studio-batch2): *Keep the delay short* as it was built;
  merged without the 13 features on 2026-12-26 (below). When the features are merged, take the main code's versions of
  its files (they have the second review's fixes).
- `wip/studio-batch3` (c49cb71, CI 52038817313 green, all 12 jobs; on top of `wip/low-delay`; made from `wip/studio3-*`): S17
  (calmer de-boom band), S18 (steady pads and bass chords) and the opt-in S13 (*Studio Monitors*, headphones only, off),
  combined and measured together (docs/13 there). By-products: Signature's wide pad -48 → -93 dB, chords at -18 dBFS -35 → -57
  (Synthwave -46 → -76, -36 → -61). Loudness moves by at most 0.09 LU, one third octave by at most 0.29 dB (Crystal Clarity
  at 8 kHz); no gaming preset moves in any digit. Known gaps: a soft kick over a chord keeps 0.2 to 0.3 dB more body (S17);
  Signature's chord in 2 of 8 phase sets stays at -42 / -44 dB (Punch's onset gate, S06). Not reviewed, not heard. It
  conflicts with this branch in 15 files: take this branch's delay code. The owner said "after this round stop"
  (2026-12-26): start nothing new on the roadmap until the owner asks.

### Merged 2026-12-26: a shorter delay for captured apps (docs/11 E42e)

Owner requests "also try to reduce MS delay", "46 ms rn", "now add the delay fix". Merged as b9cef93, 7a43620 (four
faults from an independent second review) and a140068 (a test gcc / clang rejected). CI on `wip/delay-fix` 52002049431:
all 12 jobs green. No preset sounds different (strict render diff 0 of 5123). 1211 core and 490 app cases.
- **Settings › Audio › *Keep the delay short*** (on by default): Windows' shared output is no longer kept full
  (`platform/PacedOutputDevice.*`, `engine/OutputPacer.h`: a block waits 10 ms instead of 32, and one block more is kept
  by itself after a dropout or a close call); the capture FIFO holds its delay (14.5 ms instead of 20.6 to 32.2); an app
  alone on a silent output is read from that output (`engine/CaptureLanes.*`) instead of Windows' app capture, which is
  about 39 ms late; the headset microphone is opened only when something reads it.
- **Measured** on S/PDIF, 480 samples, Balanced, one captured app: about 91 → 70 ms, or 29.8 ms alone on its own
  output. **The header goes up from 46 to about 69 ms** (or down to 29.9): the old number left out Windows' app
  capture and counted the unused microphone. The Stealth's figures are calculated only.
- **Came along from the studio features**, because the fix needs it: S12's count of real output dropouts (the header's
  `xr`, the overload warning and *Automatic buffer size* follow it now, no longer the microphone), the capture soak
  (`--capture-source`, `--capture-endpoint`), S15's latency line per path. Nothing else of those features.
- **Cost:** a stall of the PC of 25 ms or more can be heard as up to two short dropouts until the output has grown back.
- **Not done:** the headset, by ear or with *Measure latency*; a real re-plug, sleep and wake with this code; two real
  clocks (simulated only).

### Next steps for the local session, in priority order

1. **Build on Windows: done** (step 1 above; CI first fully green on all three OSes in run 37572308549; latest
   all-green code: 52002049431, the 2026-12-26 merge).
2. **Real-hardware checks still open** on the Stealth 600PC Gen 3 (rebuild the app from HEAD first; docs/12 §0).
   Put each result in the item's docs/11 Status line, as "owner-verified", with the device name and connection.
   - Games: Punch / Footsteps / Impact / Detail (re-voiced in batch 5), Night Mode, ChatMix and ducking, the on-board
     enhancement cap (Superhuman Hearing), the OSD over a fullscreen game with PresentMon, Tournament mode with an
     anti-cheat game (E55).
   - R1.1: Settings › Audio › *Measure latency* with the headset mic against an ear cup.
   - E42e (2026-12-26): Edge or a game captured on the headset for an evening: the header (~69 or 29.9 ms), dropouts
     (`xr`), a dongle re-plug and sleep / wake; if it drops out, *Keep the delay short* off.
   - The preset audit (2026-10-25): Late Night against Signature with A / B or the browser's preview on a quiet
     and a normal Edge video; Signature's and Synthwave's sub on a YouTube synthwave stream; a game in Horror /
     Cinematic / Racing / MOBA (quiet beds about 1 dB up at most).
   - Listening / looking: Synthwave (not heard yet), the analyser views and visualisers (not yet seen on the owner's
     screen; 60 fps on real music), the music-theory views on real songs.
   - R5.3: the `neural-voice-cleanup` demo pair, then the switch on real Discord / chat audio.
   - E28: the `enhanced-renderer` demo pair, then a 7.1 game's footsteps moving between side and front; in the app
     wait about a second after switching the renderer before comparing.
   - Brain view (View › Visualiser › Brain, best in the visualiser window): a tone panned left should light the right
     side more; a song with a build-up and drop (e.g. deadmau5) should light the caudate, then the accumbens.
     In a shooter on the Game strip, single shots, automatic fire and 3-round bursts should leave the purple beat
     network dark (steady fire and footsteps may pulse it). New wiring (2026-12-25): do the separate wires read well
     on the owner's screen, and does full screen stay smooth?
   - R4.5: the move-away with Edge: does Edge (or a game) play to the headset again after an unassign without a reload?
   - R4.4: record a chord, reset during a recording, check that Alt+F4 is refused.
3. **Owner decisions** (docs/11 §5.4, the batch 4 / 5 paragraphs, and the Status lines).
   - Decided 2026-10-06: Punch fades out from Boost 60 to 70 % (speech ticks at medium Boost accepted, E04 / E53);
     Classical & Jazz stays as voiced (−0.72 / −0.44 LU, E11); Boost's own maximizer ticks at full drive are left.
   - Decided 2026-10-08: **no Linux testing yet** - do not build or test Flubsound in the PC's WSL Ubuntu (it is
     installed, and another project builds in it) until the owner says so; Linux stays CI-only. The E22 room floor
     stays at −6 dB (the engine default, so the app needs no setting; −9 dB was the alternative). The `wip/*` CI
     branches are deleted (all 13, after checking that their work is on this branch).
   - Release notes: 21 presets sound different after the Punch / Footsteps / Impact / Detail remap; 25 → 31 presets
     (Synthwave added locally); Late Night and Podcast are re-voiced; the preset audit (2026-10-25) re-calibrates
     16 presets (Late Night 3.8 dB quieter, sub shelves, mono bass, gaming bed lift); *Automatic buffer size* is new and on by default,
     and a buffer size picked before keeps it off (E42c).
   - Should Enhanced become the default virtualiser renderer?
   - Night Mode attack: 3 → 1 ms?
   - Should Relative presence be the default?
   - The E19 flux key.
   - virt.lfe +10 dB on Music.
   - Smart Loudness level.
   - Bass headroom protect.
   - E33: a one-ear HF profile turns both ears down.
   - E24 positional focus: redesign or remove?
   - New (2026-10-07): the ASIO licence for a published build (Steinberg's proprietary licence with a signed
     agreement, or GPLv3 for the whole build; docs/02 §6); a real Linux test in WSL (not yet, see above); the buffer back-off's step (now at least double the size per step, 5 s hold, thresholds untuned; E42c);
     the E28a fold headroom's instant attack (one soak click on a full-scale 7.1 explosion; a soft attack or a short
     look-ahead would move only renders of such overs; E53); the neural voice cleanup model (experimental, off,
     trained on synthetic speech only): keep, retrain or hide?
   - New (2026-10-08): E22: should the room also hold the game's own excess with the Game fader up (extra limiting
     while the duck is in), and a loud-teammate-over-explosions demo pair to judge it by ear; E28: accept the far
     ear's deeper 1.3 kHz comb and the ~0.5 s settle after a renderer switch (listen to `enhanced-renderer` first),
     and should E28a's virt on / off overs row count as met only when the default renderer meets it (Classic
     −1.91 LU, Enhanced −0.56 LU)?; E53: soften the positional-focus guard's instant attack (the user-gaming 97.05 s
     step)?; E35: keep the polling twin of the paced VoiceCleanup test (about 1 s per run) or drop it?; E59: the strict
     render diff blocks CI and the golden renders / demo pack also run after an earlier failed step - OK?
   - Decided 2026-10-10 (brain view): full screen stays sharp (no smaller internal render); `wip/brain-view` deleted.
   - Decided 2026-10-10 (brain view): a snare-like hit counts as a beat only when it repeats like a drum beat (snare
     rule below; merged 8f075e5 + 0c0dd7b).
   - New (2026-10-25): the preset audit's decisions (docs/11 E14 *Owner decisions*, summarised under Merged
     2026-10-25 above).
4. **Known open items (software).**
   - Soak: R1.5 on a real device: captures, device inputs and the drift FIFO, a 128-sample run on an idle machine
     (on the merged code with the PC 93 % busy from another project's WSL builds: 48 late / 2 over budget of
     225 004 callbacks, 0 clicks / dropouts, docs/11 E53 2026-10-08; was 896 / 837 with builds, 16 / 19 at 78 %);
     the maximizer's full-drive clicks and the untriaged user-music 107.79 s / user-fps 44.56 s clicks (E53). (The
     bypass reference limiter and the detector item are done, 2026-10-08.)
   - E28: the comb row is met (9.38 dB, 2026-10-08); left: Enhanced's far-ear ILD at 16 kHz (a better far-ear
     interpolator, its own change).
   - Float release stall: fixed 2026-10-25 (9c1ceca + d8e61f2, docs/11 E28a): both fold headrooms now release to
     exactly 0 dB; no factory render moved.
   - E22: the room is done (2026-10-08); its floor stays at the engine default −6 dB (owner, 2026-10-08).
   - E07: the 2.00 dB row.
   - Golden: the MSVC-recorded rows pass CI's gcc golden-render step (±0.05 dB) since run 37427019405 and, since
     2026-10-08, the blocking strict render diff of `tests/golden/preset-render-baseline.json` (0 of 5123 values
     different on the merged tree of 2026-10-25; the preset audit re-recorded 69 renders, MSVC, confirmed by CI's gcc
     leg); nothing is left to re-record.
   - Tests that draw random numbers inside one argument list get other inputs per compiler (they pass everywhere):
     `tests/test_compressor.cpp` (~line 1434), `tests/test_parametric_eq.cpp` (~line 1021).
   - PipeWire on CI: the job is blocking since 2026-10-08; an idle xrun is tolerated only as an attributed
     scheduling stall; a desktop with real-time priority is not checked (E48). It failed once on 2026-10-10
     (38030655885 attempt 1) and once on 2026-10-13 (38357749878): idle callbacks with long own CPU time, not
     attributed. Since 2026-10-25 the case subtracts the hypervisor's measured share (Hyper-V vCPU run time,
     d7ea363 / d502295); no idle event since in 140 loops of the 20-loop step and 3 400 extra loops, so the cause
     is still unconfirmed.
5. **Gated items** (they need hardware, people or network, not code):
   - On the Windows PC: PresentMon with the OSD, the Win/mac volume reads for the hearing guard, E55 / E22 on
     hardware, and the E54 update check against a real release.
   - A real Mac: the OSD over a fullscreen game's Space (E56), the neural worker (os_workgroup, wake-up energy; E35).
   - Linux: the desktop distribution matrix, WirePlumber 0.5, the R1.2 node on a real desktop and sound card.
   - Listening panels for E24, E28, E34 and E60.
   - The AMT cross-check, which needs access to sofacoustics.org.

### CI

CI runs on every push. Billing blocked every job on 2026-09-29 / 30 ("recent account payments have failed or your
spending limit needs to be increased"); the repository is now public, where Actions is free. Record first green runs
in `docs/TRACEABILITY.md` (verification baseline), `docs/04` §7 and `docs/11` §5.4. The `asio` job (it depends on
Steinberg's server) is `continue-on-error`. The `pipewire` job was so until 20 runs in a row were green; it is
**blocking since 2026-10-08** (streak 37643504114 .. 37744936845, docs/11 E48). `fuzz` has a 20 min timeout (a slow
apt mirror took the old 10 min in the install alone in run 37744936845, which then needed a re-run).
Count on 2026-10-07: 27 green `pipewire` results (26 runs on all branches plus one re-run; 7 on this branch) and 5
failures (2 on WIP R1.2 code, a test-comment compile error on `wip/mac-neural`, the idle xruns of 70a2a98 and
d4f05a5); the longest green streak is 12 runs, the current one 3 (37643504114, 37649158870, 37654557630 attempt 2).
Count on 2026-10-08: 16 more green `pipewire` results and no failure (the five items' `wip/` runs, this branch's
37661923343, 37721890037 and the merge's 37741568844; cancelled or skipped jobs not counted), so 43 green and 5
failures in all, and the current streak is 19 (37643504114 .. 37741568844), the longest so far. Then 37744936845
(9cc4a7e) made it 20 (44 green), and the job became blocking.
**A `pluginval` segmentation fault on Linux at the end of *Fuzz parameters* can be the tool's own bug** (Tracktion/pluginval
issue 185: pluginval 1.0.4 is built on JUCE 8.0.3, whose VST3 run loop reads a freed map when the plug-in is released; fixed
in JUCE 9.0.2). It failed run 52026674206 once. Measured on 2026-12-26 (run 52038779097, branch `wip/pluginval-diag`): with
random seeds 6 crashes in 1653 runs, before and with batch 3 alike (2 of 828, 4 of 825); all 15 crash records read (of 29) end
in `RunLoop::Impl::registerEventHandler` inside pluginval, none in Flubsound, and AddressSanitizer found nothing in the plug-in
in 387 runs. With that run's seed (0x1c6982d) batch 3 crashed more often than the code before it (20 of 828 against 2 of
820); timing is the likely reason, not proven. Re-run the job; if it comes back often, get a core dump as that branch does.
