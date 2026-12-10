# 13 · Studio-grade roadmap (S01–S16)

This roadmap answers the owner's question of 2026-11-04, "how can we make this studio level", and his go-ahead of
2026-12-09 ("continue with the build to make this better than studio quality"). It was produced by six audits of HEAD
b655fcb (fidelity, headphone correction, spatial, mastering, delivery, workflow), each re-run by an independent
verifier and then critiqued (23 corrections applied). The text below is addressed to the owner ("you"). The roadmap
items in section 3 are numbered S01–S16; "item N" in the text means SNN, and "Free today #N" means entry N of section 2.
Each item has a Status line like docs/11's E-items: update it in the change that moves the item.

**Provisional decisions for the first build batch (2026-12-09; the owner can change any of them, section 5):**
- S01: pointer only. No correction data is shipped; the curve's location is shown as plain, selectable text (no
  clickable links until the owner allows third-party links).
- S02: every preset switch shows its level change. Matching is an opt-in setting, off by default (a leveller such as
  Late Night is meant to play quieter); when on, a louder new preset is turned down, a quieter one is not raised.
- S04: the Studio Reference preset is added (the owner can retune it by ear).
- S05: Boost keeps adding width; the width guard is fixed instead. S06: Punch keeps its kick bite (within 0.2 dB).
- S12: code only; soaks run on the silent S/PDIF output, never on the headset, until the owner allows it.
- S13 and S16 wait for the owner (question 5).

*How this was made: six audits of your build (HEAD b655fcb), one for each meaning of "studio level". An independent reviewer re-ran each audit and corrected it, and wherever the reviewer corrected an auditor this report uses the corrected figure. Most numbers come from renders, test runs or code reads on your PC. Some are published third-party data: the Rtings / AutoEq measurement of your headset, SoundGuys, the EBU, and listening studies such as Lindau's. A few are estimates (CPU shares, engineer-weeks, how much fit moves the bass), and each one is marked as an estimate.*

## 1. The short answer

"Studio level" can mean six things for Flubsound:
1. a signal path that adds nothing you did not ask for;
2. accurate, corrected headphone playback;
3. headphones that sound like studio monitors in a room;
4. mastering-grade processing and meters;
5. robust, bit-accurate delivery to the headset;
6. a pro workflow where every comparison is level-matched and can be checked.

**In short:** the engine, the meters and the test tooling are already studio grade. Four things stand between you and studio-like listening:
- **The headset's own tone.** Flubsound can already correct it, but it does not point you to the correction.
- **Comparisons that are not always level-matched.**
- **By-products on sustained synths.** The width and dynamics stages of the music presets add them. Tests measure them clearly and they are likely audible on dense synth music, but nobody has confirmed that by ear yet.
- **No "studio monitors" mode for music yet.**

**What to expect on this headset.** Fixing all four still leaves the limits of a closed wireless headset: bass that changes with fit, a top octave that rolls off, and virtual speakers built on a generic head (details below). On the Stealth, the realistic goal is **studio-like and verifiably fair**: the right tone at your ear, clean processing, and comparisons you can trust. Only wired reference headphones (section 4) go further than that.

**How to read the numbers.**
- **Distortion and leftovers (dB):** more negative is cleaner. At -40 dB the unwanted part is 1 % of the music's level, at -60 dB it is 0.1 %, and at -100 dB 0.001 %.
- **LU** measures loudness: 1 LU is about 1 dB louder or quieter. In a side-by-side comparison even a few tenths of a dB can tip the verdict toward the louder side, so studios match levels within 0.1-0.2 dB. Flubsound's header A/B gets to within about 0.7 LU today.
- **dBTP:** the true-peak level, i.e. the highest point of the real waveform, including between samples. 0 dBTP is full scale; -1 dBTP leaves 1 dB of safety.
- **dB rms off target:** the average tonal error across the frequency range, measured against a reference curve. Under 1 dB is very close; 3.5 dB is clearly coloured.
- **Far ear:** for a sound panned hard left, the right ear (and the other way round).
- **Width guard:** a safety stage inside the width control. It stops extra width from putting a polarity-inverted copy of a sound into the far ear.

### Already studio grade
- **Clean plumbing.** With the modules off, the output equals the input bit for bit. That holds at 44.1, 48, 96 and 192 kHz and in all three latency profiles. At 48 kHz the engine's own noise and rounding floor is -125 to -157 dB. For comparison, a studio converter such as the RME ADI-2 FS is specified at about -110 dB.
- **Your Edge path.**
  - The per-app capture resampler is flat within 0.0001 dB up to 20 kHz. Its distortion is -115 dB at 1 and 15 kHz, against the project's own target of -100 dB.
  - Your headset and the S/PDIF output both run at 48 kHz, so Windows does not resample. YouTube's usual Opus stream is also 48 kHz. YouTube sometimes serves a 44.1 kHz AAC stream instead; Edge then resamples it itself, before Flubsound receives it, and Flubsound cannot see that step.
- **Warmth.** Its saturator is properly oversampled: by-products stay at -109 dB even at Warmth 100.
- **Headphone correction engine.**
  - Through the whole engine, its filters match an independent reference within 0.02 dB.
  - It sets its own headroom, so a curve cannot clip, and it adds no latency.
  - It stays tied to the headset. That is CI-tested only, so check it once on your PC (Free today #1).
  - Its features are simpler than a product like Sonarworks SoundID: parametric filters only (up to 16 per channel), no GraphicEQ / FIR import, no choice of target curve and no calibration of your individual unit. It is exact, but not SoundID-class.
- **Meters.**
  - Loudness (momentary, short-term, integrated, LRA) and true peak pass the EBU Tech 3341 / 3342 test cases.
  - They agree with an independent BS.1770 meter within 0.01 LU.
  - One exception: max momentary can read up to 0.46 LU low. Only the CLI's `analyze` shows that value; the app does not.
  - Note: the app's loudness panel measures each strip before strip gain, the comparison trim, the correction and the master limiter. It does not show what actually reaches the headset (item 15).
- **Final limiter.** It holds the -1 dBTP ceiling on band-limited music such as YouTube (-1.04 dBTP on a 16x check).
- **Verification.**
  - Offline renders are byte-identical across runs and block sizes.
  - CI blocks any factory-preset render that moves by more than 0.02 dB.
- **Robustness.**
  - **Soak (long stress test):** 30 minutes on a real device at 480 samples gave 0 late callbacks and 0 glitches detected in Flubsound's output. It ran on the silent S/PDIF output, not yet on the Stealth. Real output underruns are not counted yet (item 12).
  - **Recovery:** you verified it on the Stealth (re-plug into another USB port, headset off / on, sleep / wake).
  - **Clicks:** about 1,100 automated control changes produced no clicks. One marginal, unexplained click remains in a 2-minute stress test, at -44 dBFS under loud music.

### Not yet studio grade on your setup
- **The headset's own tone is the biggest error at your ear.** Against the AutoEq target it is +5.5 dB at 100-130 Hz, -5.1 dB at 400 Hz and +6.1 dB at 6 kHz. Flubsound can fix this today; it just does not point you to the curve.
- **Comparisons are not always fair.**
  - **Preset switch:** a plain switch is not level-matched. On a -14 LUFS stream Late Night plays 10-11 LU under Signature; at -24 LUFS Club Loud plays 6.6 LU over it.
  - **Correction Compare:** for your headset's curve, it plays the uncorrected side 1.1-1.6 LU louder at your ear, which favours that side.
- **Measurable by-products on sustained synths** (likely audible on dense synth music, not yet confirmed by ear).
  - **Width:** in Signature the width stage leaves a -42 dB leftover on steady stereo tones and -37 dB on a wide pad.
  - **Dynamics:** Punch / Boost's transient shaper, Tighten and the bass protection leave about -28 to -38 dB in Signature on bass intervals and dense chords, and -27 to -44 dB across Signature and Synthwave. On a plain two-note bass interval this is only a ±0.16 dB wobble, 13 times a second. On dense supersaws and wide pads it is larger.
  - The plain path reads -125 dB or better, so these sit far above the rest of the digital path. Whether they also rise above the headset's own distortion is unknown, because nobody has measured that (Rtings' figures are paywalled).
- **No "studio monitors" sound for music.** The virtualiser never touches stereo strips: a render with it on is identical to one with it off. Its room also dies out in about 20 ms, where a control room rings for 0.2-0.4 s.

### What the headset itself sets (software cannot change this)
The Stealth 600PC Gen 3 is a good wireless gaming headset. These are limits of its design, not of Flubsound:
- **The radio link.** After Flubsound the sound crosses a 2.4 GHz link. Turtle Beach does not publish its codec, bit depth or latency; Windows only sees a 48 kHz / 24-bit USB device.
- **The headset's own hardware.** Its amplifier, its 50 mm drivers and its on-board DSP (EQ presets, Superhuman Hearing) all come after Flubsound. Software cannot lower the drivers' distortion at high volume (SoundGuys notes distortion at higher volumes).
- **Fit-dependent bass.**
  - Rtings rates its consistency as poor: head size, hair and glasses change the bass.
  - It barely isolates below 100 Hz.
  - So on your head any correction is accurate to about ±2-3 dB in the bass. That figure is an estimate from the published consistency rating, not a measurement.
- **The top octave rolls off.** At 19 kHz it is about 9.5 dB under the target. Lifting it costs headroom and raises hiss.
- **Buffers.** In Windows' shared mode it offers only 10 ms buffers. Exclusive mode allows 3 ms, but it locks every other app out of the headset.
- **Generic head, no head tracker.** Virtual speakers use a generic head, not your ears, and the headset has no head tracker, so sounds meant to be in front can seem to sit inside your head.
- **Your source.** YouTube is lossy (Opus at about 140 kbps) before Flubsound ever receives it.

None of Flubsound's own digital floors are audible through this headset: -107 dB for a single tone in Signature, -125 dB or better on the plain path. The things worth fixing are listed below.

## 2. Free today

**Do these first:** #1 (import the correction), #2 (raise the volume), #16 (headset on its default EQ, Superhuman Hearing off), #4 (judge only with matched comparisons).

**In Flubsound**
1. **Import the correction for your exact headset.**
   - Download "Turtle Beach Stealth 600 Gen 3 ParametricEQ.txt" yourself from github.com/jaakkopasanen/AutoEq, in results / Rtings / Bruel & Kjaer 5128 over-ear / Turtle Beach Stealth 600 Gen 3. You can also make one at autoeq.app (Harman over-ear target, 48000 Hz).
   - Then use Settings › Correction › Import, with the headset as the output.
   - The status line should then read "preamp 0.0 dB (max boost -0.1 dB at 395 Hz)".
   - Re-plug the dongle once and check that Settings › Correction still shows the curve. This part has only been tested in CI so far.
   - Why: this is the biggest tonal improvement available. On Rtings' unit the error from 20 Hz to 10 kHz drops from about 3.5 to about 0.7 dB rms: less boom around 125 Hz, more body near 400 Hz, a softer 6-9 kHz edge.
2. **Raise the volume after importing.**
   - The correction makes everything 6.5-7 LU quieter at your ear, so raise the Windows volume by about 6 dB, if the Windows slider has that much room left.
   - If the loudness contour is on with "Follow the system volume", raise its Reference volume by the same amount. The contour does not see the correction's level drop, and would otherwise give about 2.6 dB less bass lift at low volume.
   - If the slider is already near its maximum, you cannot get all 6 dB back there. Making it up on the headset dial restores loudness, but the contour cannot see the dial.
3. **Judge the correction by tone, over a whole chorus.** Its Compare button is not level-matched: for this curve the uncorrected side plays about 1.1-1.6 LU louder at your ear (item 3 fixes this).
4. **Compare presets with the header A/B.**
   - Put the two presets in A and B, and play each for at least 4 s once without editing. From then on every flip is matched at once, from live readings on what is playing (to within about 0.7 LU).
   - The preset browser's Preview with Match loudness is fine for a quick look, but it relies on an estimate made on test music. That estimate is 0.6-1.3 LU off, and a preset's level difference moves by up to about 1.4 LU between songs.
   - Do not judge with the ‹ › arrows, the list or hotkeys: those switches are not matched at all.
   - Late Night is a leveller aimed at about -24 LUFS, so it is meant to be quieter on loud streams.
5. **Keep the headset dial and the Windows volume fixed during any comparison.** If the contour's "Follow the system volume" is on, change your listening level with the Windows volume, not the headset dial, because the contour cannot see the dial.
6. **Hear the built-in before / after pairs on your own music.** `flubsound-cli demo --input <a WAV you own> --out demo` renders the 64 built-in pairs on your track. Each pair is loudness-matched within 0.01 LU, and an index.txt explains it. Add `--only <name>` for a single pair, and play the files in any player.
7. **Use Signature as your tone reference once the correction is in.**
   - With the correction, Signature is the preset closest to target: 0.69 dB rms at your ear; its own voicing is only 0.53-0.57 dB rms.
   - Synthwave departs from the target on purpose: 1.48 dB rms at the ear with the correction, with +3.7 dB at 30 Hz and +2.5 dB at 3 kHz.
   - Audiophile Subtle is the cleanest preset in distortion: bass interval -76 dB, steady 1 kHz -116.9 dB. Use it to check for by-products. Its tone against the target was not measured, and it adds a little crossfeed.
8. **For cleaner wide synths in Signature, set Stereo & Space › Width to 77 %.**
   - At Signature's Boost 35 %, Boost adds +14 % width and the Width macro +9 %. Width 77 % then makes exactly 100 %, and the width guard never acts.
   - At Boost 50 % or more, Boost adds +20 %, so use Width 71 % instead. Re-check after changing Boost or the Width macro (see #12 if you run Boost high).
   - Measured: two hard-panned tones go from -42.1 to -86.8 dB, a wide pad from -36.6 to -50.7 dB.
   - The trade is slightly less extra width above 180 Hz. Save it as your own preset.
9. **Optional, a speaker-like "reference" preset: now the *Studio Reference* factory preset (item 4, 2026-12-09).**
   - It sets Headphone Crossfeed 100 % Bs2b, Boost and macros 0, Width 100 %, the virtualiser off and the limiter only, plus an EQ that undoes what the crossfeed does to the centre.
   - What it does: the far ear 4.69 / 5.20 / 6.82 dB down at 125 / 250 / 500 Hz (1/3 octave, `analyze --spatial`), with a speaker-like 0.27 ms delay between the ears. The centre stays within ±0.32 dB; hard-panned parts get up to 2.7 dB less bass and 2.9 dB more near 1.2 kHz.
   - By hand, without the EQ: Headphone Crossfeed 50-100 % with type Bs2b (Meier is subtler), Boost 0 (Boost also widens), Width 100 %, Width macro 0. Expect fuller centre bass, +1.9 dB at 50 % and +2.7 dB at 100 % at low frequencies.
   - Listen to the `preset-studio-reference`, `crossfeed`, `crossfeed-meier` and `crossfeed-mono-safe` demo pairs first (#6). The `crossfeed` pair's description used to say "The centre does not change"; since 2026-12-09 it says that Bs2b raises centred bass. Only `crossfeed-mono-safe` leaves the centre unchanged.
10. **Optional, for sustained pads: set Punch (Music macro 1) and Tighten to 0 together.** Either one alone changes nothing; together, a bass interval goes from -37.8 to -47.3 dB. The effect on a whole pad is small (-41.9 to -43.3 dB), and you trade some kick bite.
11. **For loud, unnormalised local files, turn on Automatic preamp and its "... also on hot programme" option.**
    - On a -8.3 LUFS master, limiting deeper than 1 dB went from 6 % to 0 % of the time, and the worst distortion from -54.9 to -94.5 dB.
    - Leave it off for YouTube: YouTube is already at about -14 LUFS, and the option would make it about 2 LU quieter.
    - Both switches are saved with the preset, so check them again after loading another preset.
12. **Optional: keep Boost at or below about 70 % for the cleanest result.** The maximizer's rare ticks at full drive start at 75 % in loud game scenes and at 92 % on music. You already chose to keep them, and you found Boost 100 + Punch 100 "a little better", so this is an option, not a fix.
13. **Leave the Music strip on Balanced for YouTube videos.** Quality adds about 25 ms of delay, and Edge does not compensate for it.
14. **Measure the real latency once.** Use Settings › Audio › Measure latency… › Both, with the volume down and the headset mic held against an ear cup. It is the only way to learn how much the wireless link adds.
15. **Games: check the Game strip during play.** If it does not show the "Virtualizer" chip, the game is sending stereo. Stereo is passed through untouched after about 2.5 s, so Room, Renderer and Front/Back then do nothing (item 9).

**On the headset**

16. **For music, use its default EQ and turn Superhuman Hearing off.** In Swarm II, choose the default EQ preset (Signature Sound, with any custom EQ flat), and answer Flubsound's "headset enhancement" banner to match. Why: the on-board DSP runs after Flubsound and would stack on top of the correction.
17. **Wear it the same way each time, and stay on the 2.4 GHz dongle.** Keep the pads sealed; glasses arms break the seal. Bluetooth adds latency and a lossy codec.

**In Windows and your source**

18. **Nothing to fix in Windows.** Both endpoints already run at 48 kHz: the headset at 24-bit, the S/PDIF output (where Edge plays) at 16-bit.
    - Optional: set S/PDIF to 24-bit / 48 kHz. Edge's music passes through that endpoint, and it is not known whether Windows' per-app capture taps it before or after the 16-bit conversion. 24-bit rules out a possible 16-bit step on your captured music.
    - Audio enhancements Off and Spatial sound Off are harmless precautions. Only Microsoft's pass-through effects are installed, and none is switched on.
    - Stay on shared "Low Latency Mode". Exclusive mode would lock every app you do not capture out of the headset.
19. **For the best fidelity, play a lossless source.** Use local FLAC or a lossless service's desktop app, captured onto the Music strip. YouTube is Opus at about 140 kbps, or AAC with the highs cut just under 16 kHz. The gain on this headset is probably small, but it is the only free fidelity step left.

## 3. Roadmap

Ranked by how much you would hear it, or how much better you could judge what you hear, on your setup (Stealth, Edge music, games), for the effort. Effort: S = small, M = medium, L = large, XL = very large.

### A. Biggest wins on your setup

#### S01 · One-click headset correction for the Stealth 600 Gen 3 (effort S)

Status (2026-12-09): not started.

- **What:** when Flubsound recognises your headset, Settings › Correction and the headset banner name the public AutoEq correction and explain how to import it. They also show "set the headset to its default EQ, Superhuman Hearing off". The first step is a pointer only, with no data shipped. Bundling the curve waits for a licence review of the Rtings-derived data.
- **Why:** the headset's tone is the largest error at your ear, and Flubsound already applies corrections exactly.
- **Numbers:**
  - Signature at your ear, from 20 Hz to 10 kHz: 3.5 dB rms off target today, about 0.7 dB rms with the curve (on Rtings' unit).
  - The headset alone: 3.4-4.1 dB rms before, 0.5-0.9 dB rms after, depending on smoothing.
  - The curve's biggest moves: about -6.4 dB at 125 Hz, +5.3 dB near 400 Hz, -5.1 dB at 6.9 kHz.
- **Changes preset sound:** no. It is per device and only applies when you import it.
- **You:** import it now (Free today #1) and listen. Decide pointer-only or bundled, and whether the app may show third-party links.
- **Verified by:**
  - the status line ("preamp 0.0 dB, max boost -0.1 dB at 395 Hz");
  - an engine sweep within 0.1 dB of an independent model (needs item 7);
  - an app test that "Speakers (Stealth 600PC Gen 3)" shows the pointer;
  - your A/B, which is fair once item 3 is done.
- **Caveats:** the curve comes from one measured unit, and fit moves the bass by an estimated ±2-3 dB. Rtings updated its test bench on 23 June 2026, so the curve gets re-checked before any bundling.

#### S02 · Level-matched preset switching (effort M)

Status (2026-12-09): not started.

- **What:** every preset switch shows its level change in LU for a few seconds, and can optionally match it.
- **Why:** unmatched switching is exactly why Late Night sounded louder than Signature to you.
- **Numbers:**
  - Today, on synthwave loops, switching from Signature at a -14 LUFS input:
    - Late Night: -9.9 to -11.2 LU
    - Club Loud: +2.7 to +2.9 LU
  - At -24 LUFS:
    - Club Loud: +6.6 LU
    - Podcast: +6.1 to +6.7 LU
  - Spread across all presets: 9-14 LU. Most of it is by design (the levellers, plus the documented exceptions Club Loud and Laptop). The other presets stay within about ±1.3 LU of Signature.
  - Target: matched within 1 LU 1 s after the load, and within 0.5 LU once the meters have refined the match.
  - Limitation: today's comparison trim can only turn a side down, so a switch to a quieter preset needs a rule from you (question 2).
- **Changes preset sound:** no.
- **You:**
  - decide (the question is still open in docs/11 E14): match automatically or only show the change, and how long a match holds;
  - then compare Late Night with Signature on a quiet and a normal Edge video.
- **Verified by:** app tests on the -14 / -24 LUFS loops; the strict render diff moves 0 values.

#### S03 · A fair Compare for the correction, and a contour that counts it (effort S to M)

Status (2026-12-09): not started.

- **What:**
  - Correction › Compare plays both sides at the same estimated loudness at your ear, using one stored target curve, and shows the trim.
  - The loudness contour also counts the correction's level drop.
- **Why:**
  - Today whichever side is louder wins Compare. This item is what lets you judge item 1 fairly.
  - Matching on the raw signal would get it wrong for your headset: there the corrected side is +1.06 LU louder, while at your ear it is 1.1-1.6 LU quieter.
- **Numbers:**
  - Compare today: off by 1.1-1.6 LU at the ear. Target: within ±0.3 LU. An estimate based on the target curve's shape lands within 0.04 LU of the at-ear figure; a flat estimate misses by 0.4-0.7 LU.
  - Contour today: when you sit 15 dB below your reference volume and raise the volume to make up for the correction, the 50 Hz lift falls about 2.6 dB short. Target: within 1 dB of the ISO 226 curve.
- **Changes preset sound:** no.
- **You:** a listening check: does the correction still win when matched? Also tell us whether the contour is on (question 1).
- **Verified by:**
  - a unit test (matched within 0.3 LU);
  - an app test: import a curve with a -6 dB preamp and raise the volume 6 dB; the contour's 50 Hz gain must stay within 0.5 dB of its earlier value.

#### S04 · A "Studio Reference (headphones)" preset (effort S)

Status (2026-12-09, local, Windows): built and tested here, not heard yet. Locally (MSVC 19.51) flub_tests 1183 / 1183 and flub_app_tests 440 / 440. CI run 48522785315 on `wip/studio-reference` (8d306df): core gcc / clang / MSVC, sanitizers, RTSan and fuzz green; on gcc the golden renders pass and the strict render diff reads 0 of 5287 values different in 160 renders, so the MSVC-recorded rows are the gcc values. GitHub cancelled the macOS core leg at once ("The configuration 'macos-14-arm64-us-default' is not supported", as in the base commit's run 48473858760), so the app, `asio` and `pipewire` jobs were skipped: the preset browser's counts ran only locally.
- **The preset:** *Studio Reference* (`presets/factory/music-studio-reference.json`, Music; 31 → 32 factory presets, 20 Music). Boost and the five macros 0; Width exactly 100 % (the width guard acts only above 100 %); dynamic EQ, Bass Engine (its 20 Hz subsonic too) and Clarity off; contour, Warmth, Smoothness, saturation, compressor and Auto Level at their defaults (off); the virtualiser off; the maximizer only as its −1 dBTP limiter (no clipper, drive, glue or AutoDrive); Balanced latency. Its sound: **Bs2b at 100 %** and four EQ bands that undo the crossfeed's centre (band 5 low shelf 476 Hz −2.73 dB Q 0.58; bells 1171 Hz +3.43 dB Q 0.86, 3043 Hz −1.59 dB Q 0.89, 4850 Hz +0.92 dB Q 2).
- **Candidates** (48 kHz, everything else off; the far ear dB down at 125 / 250 / 500 / 1k / 4k Hz; the ITD of a hard-left click; the centre's mono sum, max / min from 20 Hz to 20 kHz):

  | Crossfeed | Far ear | ITD | Centre |
  |---|---|---|---|
  | Bs2b 50 % | 10.67 / 11.09 / 12.44 / 15.61 / 26.35 | 0.268 ms | +1.89 / −1.37 dB |
  | Bs2b 60 % | 9.09 / 9.52 / 10.91 / 14.13 / 24.92 | 0.268 ms | +2.13 / −1.67 dB |
  | Bs2b 70 % | 7.76 / 8.20 / 9.63 / 12.91 / 23.75 | 0.268 ms | +2.33 / −1.97 dB |
  | Bs2b 80 % | 6.60 / 7.07 / 8.55 / 11.89 / 22.78 | 0.268 ms | +2.49 / −2.26 dB |
  | Bs2b 90 % | 5.59 / 6.08 / 7.61 / 11.02 / 21.96 | 0.269 ms | +2.63 / −2.56 dB |
  | Bs2b 100 % | 4.68 / 5.19 / 6.78 / 10.26 / 21.26 | 0.269 ms | +2.74 / −2.85 dB |
  | Meier 50 % | 15.68 / 16.14 / 17.58 / 20.88 / 31.74 | | +1.22 / −0.71 dB |
  | Meier 75 % | 12.17 / 12.63 / 14.12 / 17.47 / 28.36 | | +1.68 / −1.09 dB |
  | Meier 100 % | 9.67 / 10.16 / 11.69 / 15.11 / 26.05 | 0.269 ms | +2.04 / −1.48 dB |
  | Mono-safe 50 % | 15.25 / 15.77 / 17.38 / 20.90 / 31.90 | 0.028 ms | ±0.00 dB |
  | Mono-safe 75 % | 10.97 / 11.58 / 13.41 / 17.18 / 28.37 | 0.028 ms | ±0.00 dB |
  | Mono-safe 100 % | 7.63 / 8.36 / 10.46 / 14.50 / 25.85 | 0.028 ms | ±0.00 dB |

  Exact DFTs of rendered clicks through the CLI; an analytic model of the crossfeed matches them within 0.01 dB. Only Bs2b at about 97–100 % puts 125–500 Hz inside 4.7–7 dB (95 %: 7.18 dB at 500 Hz, model). Meier keeps too much separation, and Mono-safe has no interaural delay (0.028 ms) and too much separation. Mono-safe's centre is exact, but a hard-panned part loses power (−1.28 / −1.86 / −2.36 dB at 20 Hz at 50 / 75 / 100 %). So Bs2b 100 % with the EQ. EQ fits of its centre curve (+2.74 dB at 20 Hz, +2.30 at 200 Hz, −2.85 at 1.17 kHz, +0.83 at 3.2 kHz, −0.52 at 5 kHz): 2 bands ±0.70 dB, 3 bands ±0.47, 4 bands ±0.32 (chosen: one band per feature of the comb), 5 bands ±0.24; an unconstrained 4-band fit reached ±0.25 dB only with +10.5 / −5.5 dB bells fighting each other.
- **Result** (`tests/test_studio_reference.cpp`; far ear and ITD as `analyze --spatial` reads them): far ear 4.69 / 5.20 / 6.82 / 10.30 / 21.29 dB down at 125 / 250 / 500 / 1k / 4k Hz, ITD 0.271 ms at 48 kHz (`analyze --spatial` on the CLI render: 0.271 ms, the hard-right click −0.271 ms, IACC early 0.371); 44.1 kHz 4.69 / 5.20 / 6.81 dB, 0.272 ms; 96 kHz 4.69 / 5.21 / 6.82 dB, 0.250 ms. The centre's mono sum within ±0.32 dB from 20 Hz to 20 kHz at 48 kHz (±0.31 at 44.1 kHz, +0.35 / −0.37 dB at 96 kHz); without the EQ +2.74 dB at 20 Hz / −2.85 dB at 1177 Hz. The 100 % far ear at 125 Hz reads 4.69 dB: the item's 4.7 is that value rounded.
- **The trade:** the EQ is true to the centre, so a hard-panned or uncorrelated part gets the EQ itself: its power in both ears +2.88 dB at 1177 Hz and −2.73 dB at 20 Hz (with Bs2b alone within 0.01 dB). The alternatives, an EQ true to the sides (the centre then +2.7 / −2.9 dB) or halfway, are an owner call by ear.
- **A 5.1 / 7.1 source:** with the virtualiser on, the chain turns the crossfeed off when it renders a surround source (the binaural policy, docs/11 E24 / E27), so the EQ was left alone on the sound. On the FL / FC of a 7.1 input the far ear read −0.03 / 0.29 / 1.53 dB at 125 / 250 / 500 Hz and the centre +3.84 / −5.05 dB. With the virtualiser off the surround fold (ITU-R BS.775) feeds the same crossfeed: the far ear and the centre read exactly as on stereo. On the render diff's 7.1 scene: −20.89 → −18.82 LUFS, the level the scene has with the virtualiser and neither crossfeed nor EQ (−18.82 LUFS). Gaming mode and *Game renders its own HRTF* also turn the crossfeed off; the description says the EQ matches this crossfeed only.
- **Loudness:** pink and music 0.0 LU re the input, and every octave band 0.0 dB (the intent block; LRA 6.656 → 6.655 LU, THD+N −160 dB). The render diff's stereo programmes 0.00 … +0.02 LU re the input; without the EQ the crossfeed alone would be +2.24 LU on the music programme. Against Signature on a synth loop (112 BPM; a centred kick, clap and saw bass, a wide pad, an arpeggio panned 70 % left / right, hats): −0.76 / −0.42 / +0.15 / −0.36 LU at −30 / −21 / −14 / −9 LUFS (Signature +0.75 / +0.40 / −0.90 / −3.27 LU re the input). On the render diff's programmes: −0.67 (music), −0.64 (tone under kicks), −0.96 (quiet game bed), −1.38 (7.1 scene), −1.52 LU (ambush, where Signature is itself +1.52 LU over its input).
- **Render diff and golden files:** before the change, `preset-render-diff.py --strict` read 0 of 5123 values different in 155 renders. After `--update`: 160 renders, the five new ones added, and the strict diff reads 0 of 5287 values different. `tests/golden/factory-presets.json` has one new entry (golden render −17.21 LUFS); every other entry is byte-identical. Recorded on MSVC; CI's gcc golden step and strict render diff are the reference-platform check.
- **Demo pack:** the new pair `preset-studio-reference` (63 → 64 pairs; the defaults → the preset on the pack's music, matched): every octave band +0.1 … +0.2 dB, the defaults turned down 0.11 dB. The `crossfeed` pair's text no longer says the centre does not change: Bs2b at 50 % sums centred bass about +1.9 dB fuller with a 1.4 dB dip near 1.2 kHz (in the pack, matched, 31.5 Hz +0.4 dB against 8 kHz −1.5 dB).
- **Tests:** `tests/test_studio_reference.cpp` (new, 9 cases). The first seven failed before the preset existed (it did not load); the 7.1 case and the neutral-stages case failed against the first version, which had the virtualiser on; the −9 LUFS case came last. The intent, hot-programme and full-macros cases are registered from the folder; `test_cli_demo.cpp` checks the 64 pairs and the crossfeed text; the preset browser's counts go 31 → 32. Docs: `presets/README.md`, docs/12 (*Studio Reference: the headphone reference*, checklist row 69), docs/04, docs/TRACEABILITY.md.
- **Open:** your ear (amount and type, and an EQ true to the centre or to the sides), and your approval of the new factory preset.

- **What:** a one-click preset or toggle with:
  - Boost and macros at 0;
  - stereo width exactly 100 %;
  - flat tone;
  - Bs2b crossfeed at about 60-100 %;
  - the limiter only as a -1 dBTP safety.
- **Why:**
  - Signature leaves a hard-panned part completely silent in the far ear, which is wider than any speaker pair.
  - The existing crossfeed presets keep 15-22 dB of separation, which is nearly inaudible.
  - Combined with item 1, this is the closest thing to a flat studio reference.
- **Numbers:**
  - Far ear today: silent (Signature) or 15-22 dB down. Target: 4.7-7 dB down at 125-500 Hz, with a 0.27 ms delay between the ears, like a ±30° speaker pair.
  - Known cost: centred bass and kick come up about +2.2 to +2.7 dB.
- **Changes preset sound:** it adds one preset; all others stay unchanged.
- **You:** choose the amount and type by ear (listen to the demo pairs first), and approve a new factory preset.
- **Verified by:**
  - `analyze --spatial` on a hard-left click (0.27 ms, 4.7-7 dB);
  - the render diff adds only the new preset's renders;
  - your matched A/B.

### B. Cleaner sound on dense synth music (measured, not yet confirmed by ear)

Tests measure the problems behind these two items clearly. Whether you hear the difference on your headset still needs a listening check, so build them together with item 10's measurements and judge them blind.

#### S05 · Clean width on real stereo music (effort M)

Status (2026-12-09): not started.

- **What:** make the width guard react smoothly instead of wobbling with every waveform cycle, and let it judge each frequency range on its own. It would then stop writing a polarity-inverted copy of a hard-panned part into the far ear while a louder centre plays.
- **Why:** this is one of the largest by-products in your default preset, and measurements in mono cannot see it.
- **Numbers:**
  - Signature runs at about 123 % width.
    - Two hard-panned tones leave -42.1 dB.
    - A wide pad leaves -36.6 dB (Synthwave -33.0 dB).
    - Without the extra width they read -91.1 dB.
    - The effect does not depend on level.
  - The inverted copy in the far ear, under a louder centre, is -19 dB in Signature and -14 dB at Synthwave-like width.
  - Targets:
    - -80 dB or lower on the two tones;
    - -60 dB or lower on the pad;
    - the inverted copy at -20 dB or lower in every octave;
    - the mono sum unchanged.
- **Changes preset sound:** yes, for every preset whose width goes above 100 %. That includes most music presets, through Boost. The render baseline is re-recorded.
- **You:**
  - listen on wide supersaw pads; today, Width 77 % (Free today #8) is a stand-in for the fix;
  - decide whether Boost should keep adding width.
- **Verified by:**
  - stereo test signals measured on left, right and the stereo difference, before and after (item 10);
  - the existing far-ear guard tests;
  - the strict render diff with a re-record;
  - your blind A/B.

#### S06 · Punch, Boost and Tighten leave sustained synths alone (effort M)

Status (2026-12-09): not started.

- **What:**
  - **Transient shaper:** count a hit only when it rises clearly above the recent background, in all its frequency bands. A beating bass chord or a dense supersaw would then no longer be treated as a string of drum hits.
  - **Tighten:** apply its cut through a steeper filter, so it does not wobble the mids just after a note starts.
- **Why:** these stages add "wobble" by-products on exactly your kind of music: pads, reese and rolling basslines.
- **Numbers:**
  - Signature, a 50 + 63 Hz bass interval at -12 dBFS:
    - today: -37.8 dB (a ±0.16 dB wobble, small on its own);
    - Punch 0 or Tighten 0 alone: no change;
    - both at 0: -47.3 dB;
    - Boost 0 as well: -90.5 dB.
  - Dense chords: Signature reads -32 / -30 / -29 dB at -24 / -18 / -12 dBFS. In a stripped-down Signature, Boost 35's +1 dB attack alone takes them from -55.8 to -41.7 dB.
  - Tighten: -53.7 dB in the first 1-3 s after a note starts, settling to -107 dB after about 5 s. This part is housekeeping rather than an audible fix.
  - Targets:
    - bass interval -50 dB or lower;
    - dense chords -45 dB or lower at -24 / -18 dBFS;
    - Tighten -90 dB or lower right after a note starts;
    - Punch's kick bite unchanged within 0.2 dB.
- **Changes preset sound:** yes: presets with Punch, with Boost at 10 % or more, or with Tighten. The render baseline is re-recorded.
- **You:** listen on synthwave pads and a deadmau5 build-up, and decide how much bite Punch may lose on rolling basslines.
- **Verified by:**
  - steady bass-interval, pad and chord test signals before and after (item 10);
  - the quality suite's kick rows;
  - the known-gap tests;
  - your blind A/B.

### C. Fair judging and studio-grade polish

#### S07 · Matched before / after files of any two settings on your own songs, including your correction (effort S)

Status (2026-12-09): not started.

- **What:**
  - A new CLI command: `flubsound-cli demo --input song.wav --a "<settings>" --b "<settings>" [--blind]`.
  - A new option, `--correction <file>`, on process and demo.
  - You could then hear Signature vs Synthwave, or your headset curve on and off, on a track you own, blind, in any player.
- **Numbers:**
  - Today `demo` renders only its 64 fixed pairs. It can render them on any WAV via `--input`, but it refuses `--preset` / `--set`.
  - No command except `demo`, with its fixed example curve, can apply a correction.
  - Targets:
    - the two files matched within 0.01 LU (the demo pairs already reach this);
    - the correction's response within 0.1 dB of an independent model.
- **Changes preset sound:** no (off by default).
- **You:** supply a WAV of a track you own. Pick an ABX player; foobar2000's ABX comparator would be your own download decision. Then run one session of 16 or more trials.
- **Verified by:** a unit test (0.01 LU, and the same file on a re-run), plus your ABX log noted in docs/11.

#### S08 · Delta listen: hear only what Flubsound adds (effort S)

Status (2026-12-09): not started.

- **What:** a hold-to-listen Δ button. It plays the processed sound minus the time-aligned original, with a level readout, so you can hear the limiter, the clipper or Warmth on their own.
- **Numbers:**
  - The aligned original already cancels against the input to -154 dB, so the delta would hold only what the processing adds.
  - Targets: with all processing off, the delta stays at or below -140 dBFS; a +6 dB EQ bell gives exactly the bell's difference, within 0.1 dB.
- **Changes preset sound:** no (it is momentary).
- **You:** hold Δ at Boost 100, Punch 100 and Warmth 100 on a synthwave track.
- **Verified by:** unit tests, block-size invariance and the real-time safety tests.

#### S09 · Make the Game strip's virtualiser actually run (effort M)

Status (2026-12-09): not started.

- **What:**
  - When a game is captured, Flubsound prefers a silent device that can take 6 or more channels, so the game can output 7.1.
  - When it cannot, the strip says "this game renders stereo: virtualiser idle".
- **Numbers:**
  - Today a stereo game arrives as two channels inside the 8-channel capture. After about 2.5 s it is passed through untouched (measured: identical to the input), so Room, Renderer and Front/Back do nothing.
  - Target: the Virtualizer chip shows during a 7.1 game, or the notice explains why not.
- **Changes preset sound:** no.
- **You:**
  - check the chip during a game (Free today #15);
  - decide whether to route the game's output to a device set to 7.1, which may need a virtual cable.
- **Verified by:** a CLI render (two channels in an 8-channel file vs a real 7.1 bed), an app test for the device choice, and the chip on your screen.
- **Note:** fixing the Enhanced renderer's tone only matters once this works.

#### S10 · Measure the sound the way a studio does (effort S to M)

Status (2026-12-09): not started.

- **What:**
  - Measure after the processing has settled, as studios do, not 1 s after a cold start.
  - Measure the left, right and stereo-difference channels separately.
  - Report distortion and background noise in separate columns.
  - Give each processing stage its own reading.
  - Add sustained-pad, bass-interval and wide-stereo test signals, with recorded targets for Signature and Synthwave.
- **Why:** this is the yardstick for items 5, 6 and 11, so build it together with them.
- **Numbers:**
  - Signature reads -54 dB measured 1 s after a cold start, but -107 dB once settled (matched bypass: -76 vs -149.6 dB).
  - Every test signal today is mono, so the -42 dB width leftover is invisible to the suite.
  - No factory preset has a target row.
  - At Normal, the protection loop holds Signature at -34.9 dB against its -35 dB budget by turning controls down to 44 %, including controls that do not reduce what it measures.
  - Targets:
    - the plain path at -125 dB or lower and Signature at -107 dB in the new steady rows;
    - per-stage figures printed;
    - the loop keeps at least 80 % at Signature's settings, or the offending stage is fixed.
- **Changes preset sound:** no, as long as Protection strength stays at its default, Off.
- **You:** later, decide whether Protection Normal should become the default.
- **Verified by:** the new rows reproduce today's audit numbers.

#### S11 · Bass protection with a steady gain on steady bass (effort M)

Status (2026-12-09): not started.

- **What:** while a loud bass chord is sustained, the protection on the bass boost holds a steady amount instead of following the beat between the two notes. It still catches a single loud hit within 10 ms. This is already the first engine follow-up named after the preset audit.
- **Numbers:**
  - A Synthwave-type shelf (5.5 dB at 55 Hz) on a loud bass interval at -6 dBFS: -37.3 dB today. At -12 dBFS it reads -73.7 dB, so only loud bass is affected.
  - In the shipped presets the protection accounts for about 4 dB of the figure.
  - The existing "split" protection option is worse: -33.7 dB.
  - Target: -45 dB or lower from the protection stage, with its 0.5 dB overshoot cap kept.
  - The 2-3 dB "swing" on a slowly swelling sub is the protection doing its job, not a fault.
- **Changes preset sound:** yes, for presets with a bass shelf and protection. The baseline is re-recorded.
- **You:** listen to loud synthwave / EDM bass at full Edge volume.
- **Verified by:** the bass-interval test before and after, the quality suite's kick rows and the render diff.

#### S12 · Prove it glitch-free on your actual path (effort M to L)

Status (2026-12-09): not started.

- **What:**
  - **Silent soak on your headset:** a `--silent-device` option, so that the full engine stress test can run on the Stealth endpoint while writing silence to it.
  - **Edge-like capture soak:** the source plays to S/PDIF and the output goes to a second device, so the test really exercises the two clocks of your path.
  - **Counters:** count Windows' capture discontinuities and real output underruns. Today's "xruns" figure counts headset-mic glitches.
  - **Triage** of the one remaining stress-test click.
- **Numbers:**
  - Today's 0-glitch soak ran on S/PDIF. Neither the Stealth's USB driver nor the capture path has ever been soaked.
  - One marginal click remains: at 107.79 s, -43.95 dBFS, just 0.4 dB over the detector's threshold. It still reproduces on the current code.
  - Targets:
    - a 30-minute Stealth soak with 0 late callbacks and 0 detections;
    - a 1-hour capture soak with 0 clicks, dropouts and discontinuities while music plays;
    - output underruns reading 0.
- **Changes preset sound:** no.
- **You:**
  - permission to run the soaks while you are away. Nothing is audible, but keep the headset off your head for the first run;
  - after a long session, read the "App capture" line in the header tooltip.
- **Verified by:** soak reports, and a unit test that a stalled callback counts exactly one underrun.

### D. Pro features

#### S13 · A "Studio Monitors" mode for music (effort L, built in steps M + M + L)

Status (2026-12-09): not started; needs the owner's yes (question 5).

- **What:** an opt-in mode that renders the Music strip as two virtual speakers at ±30°. It has three parts:
  - the speaker rendering itself;
  - a centre-voice EQ applied before the rendering;
  - a control-room model: early reflections from the right directions, plus a tail of about 0.3 s.
- **What else comes with it:**
  - a manual "output is headphones" lock, so the mode can never reach speakers;
  - in this mode, the item 1 correction switches its target from Harman to a diffuse-field target. Harman already contains a room-like bass shelf and ear gain, so without the switch the room would be counted twice.
- **Numbers:**
  - Today the virtualiser changes nothing on the Music strip.
  - Its room decays by 60 dB within 20-23 ms. A reference control room (EBU Tech 3276) takes 0.2-0.4 s, so today's room is effectively dead.
  - A ±30° pair through today's head model hollows a centred voice by about 10 dB at 1.4 kHz.
  - Targets:
    - on vs off within 0.3 LU;
    - the centre dip corrected toward a compromise target;
    - reverberation of 0.2-0.4 s, with reflections in the first 15 ms at least 10 dB down;
    - about 1.2 % of a CPU core for the room (an estimate).
- **Changes preset sound:** no (it is opt-in). The new setting still re-records the parameter golden files.
- **You:** listening checks, and the room size.
- **Expectations:** with a generic head, sounds meant to be in front may still seem close to or inside your head. Earlier design notes call this step uncertain until people have listened to it.

#### S14 · A blind test bench in the app (effort L)

Status (2026-12-09): not started.

- **What:**
  - **Blind A/B/X on a repeatable loop:** the test runs on a captured 10-20 s loop of the strip's own input. Both sides are rendered and matched within 0.1 LU, with identical 5 ms crossfades on every switch.
  - **Configurable and saved:** choose 10 / 16 / 20 / 25 trials, with the test's power (its chance of catching a real difference) shown, and save a log of each run.
  - **Live matching** of both sides at once, for the preset preview and the module ear.
  - **Preset rating:** rate several presets against each other, with a hidden bypass.
- **Numbers:**
  - Today the test uses 10 fixed trials and needs 9 right. A listener who is right 70 % of the time passes only 15 % of the time; 16 trials raise that to 45 %, 25 trials to 51 %.
  - It switches live music, so every trial hears different music.
  - It has a tell: pressing X when X is already the playing bank changes nothing, while the other bank audibly ramps.
  - Results are not saved.
- **Changes preset sound:** no.
- **You:**
  - choose a loop length and a trial count;
  - accept extra CPU (about double the strip's) while a comparison is open;
  - run one session.

#### S15 · Studio metering and an honest signal-path display (effort S + M)

Status (2026-12-09): not started.

- **What:**
  - **A MASTER meter:** integrated, short-term and momentary loudness, true peak and LRA of what actually leaves for the headset.
  - **Loudness panel:** peak-to-loudness ratio always shown; LRA marked "provisional" for the first 60 s; max momentary measured in finer steps (every 10 ms).
  - **A "Signal path" block in Settings › Audio:** each endpoint's format, whether Windows resamples, and whether endpoint effects are on.
  - **Latency:** a readout per path that leaves out the unused headset mic, and a capture buffer sized from the measured timing jitter (saves 2-4 ms).
- **Numbers:**
  - No loudness or true-peak meter shows the final mix. The hearing guard does measure the A-weighted level after the limiter, but only once a headset sensitivity is set.
  - The app's loudness panel reads before the strip gain, the comparison trim, the correction and the master limiter.
  - The latency readout adds 10 ms of mic input that the capture path never uses.
  - The Edge-to-headset path is already about 48 ms before the radio link: capture buffer 20.6 + engine 5.4 + device 10 + about 12 ms of Windows' buffer. "Under 40 ms" is therefore not reachable on this headset; a measured figure is the realistic target.
  - Both endpoints run at 48 kHz, so the new display would show "no resampling" today.
- **Changes preset sound:** no.
- **You:** run Measure latency once (Free today #14).

### E. Later: needs data or hardware

#### S16 · Measured studio rooms, then head tracking (effort L for step 1, XL for the full convolver)

Status (2026-12-09): not started; needs the owner's OK to download a dataset (question 5).

- **What:**
  - **Step 1:** load measured control-room or head responses into the existing renderer. A 21 ms head part costs about 4.7 % of a CPU core for a speaker pair (an estimate); item 13 supplies the tail.
  - **Step 2:** a zero-latency long convolver (the engine that applies long measured responses) for full measured rooms. Estimated at about 1.7 % of a core and 16-22 engineer-weeks in the roadmap.
  - **Later:** webcam head tracking through OpenTrack, with a target delay under 60 ms. The most sensitive listener in Lindau's study noticed about 52 ms.
- **Data:** licence-clean candidates are the WDR broadcast control rooms (CC BY 4.0, measured in 1° steps) and SADIE II (Apache 2.0).
- **Changes preset sound:** no (opt-in).
- **You:** permission to download and evaluate a dataset, and a licence decision for shipping it.

### Measured, but not worth doing first

These issues are real and measured. On a 48 kHz wireless headset with YouTube as the source they are inaudible or already handled:
- **Air exciter aliasing:** at most -72 dB on a 10 kHz tone, about -100 dBFS in real music.
- **Clipper aliasing:** -60 to -67 dB when it clips, which happens only at high Boost or Loudness.
- **True-peak overs on full-band files:** +0.6-0.9 dB over the ceiling, still under 0 dBTP. YouTube's band-limited audio holds the ceiling.
- **Float rounding** in low-frequency filters at 192 / 384 kHz.
- **EQ shape above 16 kHz.**
- **The capture resampler** at -130 dB instead of -115 dB.
- **Dither** on 16-bit exclusive / ASIO devices.
- **A bit-exact bypass:** today's leftover is at -152 dB. For a loud master, max.ceiling 0 dB already leaves the reference untouched.
- **The 20 Hz subsonic filter's slope:** switching to 12 dB/oct moves Signature's kick timing only from 5.7 to 4.1 ms.
- **The maximizer's ticks at full drive:** you decided on 2026-10-06 to leave them.
- **The Enhanced renderer's tone:** it waits for item 9.
- **A fallback-device rule:** it never affects your chosen output.
- **Correction extras:** amount, bass / tilt preference, a curve plot, a better top-octave fit, a per-ear bass test.
- **The `crossfeed` demo pair's description** ("The centre does not change"): a small text fix, since Bs2b raises centred bass about +1.9 dB at 50 %. Done with item 4 (2026-12-09).
- **General pro features:** undo / redo, a custom plug-in editor, CLAP, a sidechain input, mid / side EQ and a multiband compressor.

## 4. Optional hardware upgrades

All of these are optional. Flubsound works fully without them.
- **Wired studio headphones.** These all have AutoEq curves, so Flubsound's correction works for them unchanged.
  - **The models:**
    - AKG K371: closed, 32 ohm, tuned near the Harman target, runs from a PC jack, and keeps the sealed bass synthwave needs.
    - Beyerdynamic DT 770 Pro 80 ohm: closed and isolating for games; its treble peak is something a correction tames.
    - Sennheiser HD 600 / HD 650: open, very low distortion; 300 ohm, so they need an amp, and they leak sound.
  - **What they improve:** lower distortion at loud levels, steadier fit and bass, a fuller top octave, and no radio link.
  - **What you lose:** wireless and the headset mic; games and chat would need a separate mic.
- **A USB DAC / headphone amp.** Only useful with wired headphones, and required for the HD 600 / 650. It gives a lower noise floor and a lower output impedance than the motherboard jack. It does nothing for the Stealth, whose converter sits inside the headset.
- **A headphone measurement fixture, or lab time.**
  - It measures your own unit through the whole path: Flubsound, Windows, the dongle and the headset.
  - It checks the correction against the ±2 dB target from 100 Hz to 8 kHz, and the left / right match, averaged over several re-seats.
  - Consumer fixtures are not lab-grade, so they need their own calibration file.
- **A webcam with the free OpenTrack software.** For head tracking, which is only useful once the Studio Monitors mode (item 13) exists. Low priority for music you listen to seated.
- **A lossless music source** (a subscription or FLAC purchases). It removes the one lossy step before Flubsound. The gain on this headset is probably small.

## 5. Questions for you

1. **Headset correction:**
   - Should Flubsound only point to the public AutoEq curve, or bundle it after a licence review?
   - May the app show third-party links?
   - Have you already imported a curve for "Speakers (Stealth 600PC Gen 3)"? We may not read your settings folder, so we cannot check this ourselves.
   - Is the loudness contour with "Follow the system volume" on for your Music strip? Free today #2 and item 3 depend on it.
2. **Preset switching:**
   - Should a switch be loudness-matched automatically, or should Flubsound only show the level change?
   - For a switch to a quieter preset such as Late Night, may it turn the quieter side up, or should it only match when you flip back?
3. **Width:**
   - Should Boost keep adding stereo width? It is what makes Signature about 123 % wide and causes the -42 dB leftover.
   - How much "wide" may Signature and Synthwave give up for a cleaner far ear?
4. **Punch:** how much bite may Punch lose on rolling or fast basslines (deadmau5-style), in exchange for steadier pads and chords?
5. **Studio Monitors:**
   - Do you want a "two speakers in a control room" mode for music?
   - May we download a licence-clean measured-room dataset (the WDR control rooms, CC BY 4.0, or SADIE II, Apache 2.0) to evaluate it later?
6. **Real-device checks:**
   - May we run a silent 30-minute soak on the Stealth endpoint (headset off your head the first time) and a 1-hour capture soak while you are away?
   - During a game, does the Game strip show the "Virtualizer" chip?
