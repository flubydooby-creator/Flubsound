# 13 · Studio-grade roadmap (S01–S18)

This roadmap answers the owner's question of 2026-11-04, "how can we make this studio level", and his go-ahead of
2026-12-09 ("continue with the build to make this better than studio quality"). It was produced by six audits of HEAD
b655fcb (fidelity, headphone correction, spatial, mastering, delivery, workflow), each re-run by an independent
verifier and then critiqued (23 corrections applied). The text below is addressed to the owner ("you"). The roadmap
items in section 3 are numbered S01–S18 (S17 and S18 were added on 2026-12-26, from what batch 2 left); "item N" in the text means SNN, and "Free today #N" means entry N of section 2.
Each item has a Status line like docs/11's E-items: update it in the change that moves the item.

**Provisional decisions for the first build batch (2026-12-09; the owner can change any of them, section 5):**
- S01: pointer only. No correction data is shipped; the curve's location is shown as plain, selectable text (no
  clickable links until the owner allows third-party links).
- S02: every preset switch shows its level change. Matching is an opt-in setting, off by default (a leveller such as
  Late Night is meant to play quieter); when on, a louder new preset is turned down, a quieter one is not raised.
- S04: the Studio Reference preset is added (the owner can retune it by ear).
- S05: Boost keeps adding width; the width guard is fixed instead. S06: Punch keeps its kick bite (within 0.2 dB).
- S12: code only; soaks run on the silent S/PDIF output, never on the headset, until the owner allows it.
- S13 and S16 wait for the owner (question 5). (2026-12-26: S13 is built as an opt-in that is off; keeping it is still question 5.)

**Build state of batches 1 and 2 (2026-12-23; batch 3 follows below).** Batch 1 (S01, S02, S03, S04, S07, S08, S10, S15) is combined on `wip/studio-batch1`, batch 2
(S05, S06, S09, S11, S12, S14) on top of it on `wip/studio-batch2`. Neither is reviewed or merged into the development
branch: the owner asked for building only. Each item's own Status below was written on its own branch; the figures of the
combined tree are these. Locally (MSVC 19.51, warnings as errors) flub_tests pass 1346 / 1346, flub_app_tests 539 / 539, and
the strict render diff reads 0 of 5287 against the baseline re-recorded once on the combined tree. Nothing has been heard yet.

- **The three sound changes add up.** Of the 5287 values of the strict render diff none differs by more than 0.05 dB from
  the sum of what S05, S06 and S11 move alone. Against batch 1, 46 values move by more than 0.5 dB, all of them S06's
  (Rock & Metal, Club Loud and Punchy Pop up to +0.6 LU on the drum and bass programme, S06 below).
- **Together they reach further than alone**, because each had left the others' by-products standing (settled leftovers in
  dB, batch 1 → batch 2; `flubsound-cli quality`, worst of left and right, the bass interval its IMD products):

| Preset | Two panned tones | Wide pad | 50 + 63 Hz, -12 dBFS | the same, -6 dBFS | Chords -24 | Chords -18 | Chords -12 dBFS |
|---|---|---|---|---|---|---|---|
| Flubsound Signature | -42 → -89 | -36 → -48 | -37 → -90 | -33 → -50 | -32 → -50 | -30 → **-35** | -29 → -49 |
| Synthwave | -76 → -76 | -35 → -46 | -43 → -81 | -34 → -48 | -42 → -50 | -35 → **-36** | -27 → -37 |
| Electronic & Ambient | -89 → -89 | -34 → -48 | -42 → -126 | -34 → -47 | -41 → -51 | -35 → **-36** | -27 → -37 |
| Punchy Pop | -41 → -78 | -35 → -43 | -28 → -42 | -32 → -40 | -26 → -41 | -24 → -32 | -27 → -41 |
| Rock & Metal | -44 → -84 | -39 → -52 | -30 → -87 | -31 → -53 | -27 → -52 | -26 → -34 | -27 → -52 |
| Wide Stage | -92 → -92 | -37 → -48 | -42 → -100 | -42 → -53 | -41 → -51 | -34 → -35 | -41 → -50 |
| R&B & Vocal | -44 → -76 | -38 → -48 | -41 → -82 | -33 → -51 | -39 → -50 | -34 → -36 | -29 → -50 |

- **Kicks keep their punch** (twelve presets read): the first 10 ms move by at most 0.16 dB (Rock & Metal, up), the body
  by at most 0.01 dB (Racing 0.04). Club Loud
  and Bass Head stay dense by design (about -10 to -18 dB on every row but the panned tones), and Studio Reference does
  not change at all.
- **What is left, by stage** (`--stages`): the chords at -18 dBFS are the dynamic EQ's 120 Hz de-boom band, which rides on
  the chord's beats (alone -34.9 dB; Signature without it -49.4, Synthwave -43.9 dB); the wide pad is Clarity's (alone
  -47.8 / -45.9 dB; Signature without it -65.1, Synthwave -76.5 dB); Synthwave's and Electronic's chords at -12 dBFS are
  the bass stage's (alone -36.8 / -37.6 dB, without it -47.3 / -49.4 dB). All three are gone since batch 3 (below).
- **Header room:** S12's counter now always shows on shared Windows Audio (34 px), beside S08's Δ. At 1100 px, the
  tightest window, the preset box is 106 px wide (140 before S08) and cuts a long preset name. Left for the owner (hide the zero count in tight windows, or switch to the narrow header a little earlier).
- **A blind test's side is the live strip** also with the new stages: -107 dB or lower from a 4 s loop up (the bench
  records 10 to 20 s). Its test used a 2 s loop, too short for the width guard's 1.5 s averages (-53 dB), and uses 4 s now.
- **Two tests that failed at random are fixed:** the wake-up test counted a stale wake-up, which `WakeEvent.h` allows, as a
  1 s timeout; the control server counted a request only after its reply was on the way.

**Build state of batch 3 (2026-12-26).** S17 (a calmer de-boom band), S18 (steadier pads and bass chords) and S13 (Studio
Monitors) are combined on `wip/studio-batch3`, on top of batch 2 and the first version of the shorter delay (docs/11 E42e,
be282b0). Not reviewed, not merged, not on CI, **not heard**. Locally (MSVC 19.51, warnings as errors) flub_tests pass
1467 / 1467, flub_app_tests 559 / 559, and the strict render diff reads 0 against the baseline re-recorded once on the combined
tree. The Status lines of S17 and S18 were written on their own branches; where they differ, the figures here are the ones that hold.

- **Nothing is counted twice.** None of the 5287 render values differs by more than 0.05 dB from the sum of what the
  items move alone. Against batch 2, 629 values in 22 presets differ at all, 132 by more than 0.02: a preset's loudness by
  at most 0.09 LU and a band by at most 0.10 dB (both Punchy Pop, on the 7.1 programme). Two values move by more than
  0.3 dB, Punchy Pop's distortion readings on kicks at -122 and -132 dB: 0.01 dB of input gain alone moves them by 1.9 dB.
  The gaming presets and Studio Reference do not change in any digit, and S13 changes nothing while it is off.
- **The two sound changes need each other.** The dense chord at -18 dBFS reads -49.1 dB in Signature with S17 alone, -35.3
  with S18 alone and -57.0 with both (Synthwave -44.9 / -36.7 / -61.4); Signature's wide pad -48.4 / -64.5 / -92.9 dB. The
  same rows as above, batch 2 → batch 3, and the change of a kick's first 10 ms and of its body (`quality`'s Kick row):

| Preset | Two panned tones | Wide pad | 50 + 63 Hz, -12 dBFS | the same, -6 dBFS | Chords -24 | Chords -18 | Chords -12 dBFS | Kick, first 10 ms | Kick, body |
|---|---|---|---|---|---|---|---|---|---|
| Flubsound Signature | -89 → -93 | -48 → **-93** | -90 → -130 | -50 → -60 | -50 → -65 | -35 → **-57** | -49 → -63 | +0.02 dB | 0.00 dB |
| Synthwave | -76 → -76 | -46 → **-76** | -81 → -82 | -48 → -51 | -50 → -84 | -36 → **-61** | -37 → **-61** | 0.00 | 0.00 |
| Electronic & Ambient | -89 → -89 | -48 → **-122** | -126 → -134 | -47 → -49 | -51 → -120 | -36 → **-60** | -37 → **-57** | 0.00 | 0.00 |
| Punchy Pop | -78 → -79 | -43 → -45 | -42 → -42 | -40 → -41 | -41 → -43 | -32 → **-44** | -41 → -42 | 0.00 | 0.00 |
| Rock & Metal | -84 → -90 | -52 → **-85** | -87 → -133 | -52 → -67 | -52 → -64 | -34 → **-57** | -52 → -61 | +0.03 | 0.00 |
| Wide Stage | -91 → -123 | -48 → **-95** | -100 → -130 | -53 → -99 | -51 → -79 | -35 → **-59** | -50 → -78 | +0.01 | 0.00 |
| R&B & Vocal | -77 → -77 | -48 → **-78** | -82 → -83 | -51 → -58 | -50 → -66 | -36 → **-59** | -50 → -64 | +0.02 | +0.01 |

- **A row is one arrangement of the tones' phases, and a lucky one for some.** The whole chain over eight others (range,
  and how many of the eight meet -60 dB on the pad and -45 dB on the chords):

| | Wide pad | Chords -24 | Chords -18 | Chords -12 dBFS |
|---|---|---|---|---|
| Flubsound Signature | -58 … -102 (7 of 8) | -42 … -60 (6) | -42 … -56 (6) | -41 … -59 (6) |
| Synthwave | -60 … -77 (8 of 8) | -46 … -85 (8) | -46 … -75 (8) | -37 … -57 (7) |
| Electronic & Ambient | -61 … -122 (8 of 8) | -45 … -121 (7) | -45 … -73 (7) | -39 … -53 (7) |

- **Kicks over other sounds** (seven presets, 100 and 128 BPM, batch 2 → batch 3): over a pad the first 10 ms and the body
  move by at most 0.03 dB on average. Over a dense -18 dBFS chord a kick of -4 dBFS or louder stays within 0.08 dB on average
  (three presets, single kicks up to 0.16). **One case is over the 0.2 dB limit:** a kick no louder than the chord's own
  beats (-8 dBFS) keeps more of its body, +0.17 dB in Synthwave, +0.24 in Signature and +0.31 in Punchy Pop on average,
  single kicks up to 0.66 dB, because S17's band cannot tell it from a beat. It is pinned as a `KNOWN_GAP` in `tests/test_steady_gain.cpp`; S17's own figure (0.01 dB) was for louder kicks.
- **Loudness and limiting:** on a -9 and a -14 LUFS master and on held chords nine presets move by at most 0.04 LU. The
  limiter works over 1 dB for at most 0.1 points more of the time on the masters (Signature 28.49 → 28.53 %); on
  mid-level chords Club Loud 35.0 → 36.7 %. True peaks stay at -1.05 dBTP on every loud programme.
- **Tone, in finer bands** (`tests/golden/factory-presets.json`: third octaves of 3 s of pink noise with kicks, batch 2 → batch 3): 22
  presets move, 39 of their values by more than 0.05 dB, no gaming preset and not Studio Reference in any digit; loudness by at most
  0.04 LU. S18's exciter fade tilts one spot in the highs, about -0.1 dB at 6.3 kHz and +0.15 at 8 kHz (Signature -0.09 / +0.15, Synthwave
  -0.12 / +0.18, the most in Crystal Clarity, -0.19 / +0.29). Podcast & Voice has 0.23 dB less at 6.3 kHz, from S17. The octave bands of the
  strict render diff average most of this away. The file was re-recorded late: only CI's gcc leg compares it unless
  `FLUB_GOLDEN_REFERENCE=1` is set, and run 52021569056 found it. MSVC gives the same 39 lines, digit for digit.
- **CPU, the whole chain** (pad and groove, eight presets, least of 9 runs each, measured twice): no measurable change,
  757 → 762 ns per sample on average in one set and 771 → 765 in the other (3.2 to 4.4 % of a core). Studio Monitors adds 69 to 84 ns while it plays.
- **What is left, by stage** (`--stages`):
  - Signature: in two of eight phase sets Punch's onset gate (S06) takes one of a chord's beats for a hit (-42 and -44 dB at
    -18 dBFS; -52 and -62 with Punch at 0). It is the largest single leftover on this preset now.
  - The limiter: the loud interval at -6 dBFS (Synthwave -51, without the limiter -78 dB) and one phase set of the chords at -12 dBFS.
  - Punchy Pop: the harmonics Boost adds to the bass from 35 % on, on purpose (the preset has 40 %). At 35 % its pad reads -84
    and its chords -71 / -58 / -48 dB.
  - Synthwave's two panned tones: its tape saturator, on purpose.
- **One reading got worse, at the start of a sound only:** while a levelling preset still moves after a steady tone starts,
  S18's gains follow in small starts and stops. The older alias rows, which read the second second, show it (Podcast & Voice
  5 kHz -102 → -71, Voice & Chat 1 kHz -92 → -80, Late Night 1 kHz -103 → -79 dB). In 100 ms windows it stays at -92 dB
  or lower for about four seconds, then it is gone (-116 dB, as before).
- **Checked on the combined tree:** the two-minute offline soak (8 → 6 clicks in the five user rows, all of kinds known
  before; the random row draws other settings since S13 added two, and matches S13's own build), protection Normal on 60 s
  of pink (89 %, as S18 alone), the plug-in and the command-line tool build.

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
  - One exception: max momentary can read up to 0.46 LU low. Only the CLI's `analyze` shows that value; the app does not. (Fixed by item 15, 2026-12-09: the maxima are taken every 10 ms and read within 0.05 LU; on the old grid a 400 ms burst read up to 0.57 LU low.)
  - Note: the app's loudness panel measures each strip before strip gain, the comparison trim, the correction and the master limiter. It does not show what actually reaches the headset (item 15; the MASTER meter does since 2026-12-09).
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
   - If the loudness contour is on with "Follow the system volume", raise its Reference volume by the same amount. The contour does not see the correction's level drop, and would otherwise give about 2.6 dB less bass lift at low volume. (Once S03 is in your build, the contour counts the correction itself, so skip this step.)
   - If the slider is already near its maximum, you cannot get all 6 dB back there. Making it up on the headset dial restores loudness, but the contour cannot see the dial.
3. **Judge the correction by tone, over a whole chorus.** Its Compare button is not level-matched: for this curve the uncorrected side plays about 1.1-1.6 LU louder at your ear (item 3 fixes this; once S03 is in your build, Compare is matched at your ear and the page shows its trim).
4. **Compare presets with the header A/B.**
   - Put the two presets in A and B, and play each for at least 4 s once without editing. From then on every flip is matched at once, from live readings on what is playing (to within about 0.7 LU).
   - The preset browser's Preview with Match loudness is fine for a quick look, but it relies on an estimate made on test music. That estimate is 0.6-1.3 LU off, and a preset's level difference moves by up to about 1.4 LU between songs.
   - Do not judge with the ‹ › arrows, the list or hotkeys: by default those switches are not matched at all. With item 2 every switch shows its level change, and its opt-in match turns a louder preset down but never raises a quieter one, so the A/B stays the fair test.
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

Status (2026-12-09, local, Windows): the pointer is done; not yet seen on your screen, and the curve is still not shipped.
- The device profile carries it: `publishedCorrections` in `presets/devices/device-profiles.json` (model, the name tokens "stealth 600pc gen 3" / "stealth 600 gen 3", file, source, target, the two locations, the headset's mode). Another headset's pointer is a data entry, no code.
- "Speakers (Stealth 600PC Gen 3)" (also "2- …" on another port, and "Headphones (Stealth 600 Gen 3 Bluetooth)") names it. A hands-free link (16 kHz), the Stealth 700 / 600X and Realtek, USB or S/PDIF outputs name nothing.
- Settings › Correction shows it under the switch as four lines of read-only text: you can select and copy it, it has no links, and it is reachable by keyboard and screen reader. The lines say what it is (AutoEq results > Rtings > Bruel & Kjaer 5128 over-ear; Harman over-ear target, 48000 Hz), where to get it (github.com/jaakkopasanen/AutoEq or autoeq.app), how to import it, and "Set the headset to its default EQ with its on-board enhancement (Superhuman Hearing) off". Its room is kept while the model has a pointer, so an import or a remove moves nothing on the page. Once a curve is imported, the curve's status line shows instead (preamp, max boost and the S03 Compare trim).
- The banner names it after the enhancement question ("Published correction for the Turtle Beach Stealth 600 Gen 3: see Settings > Correction."), with a **Correction…** button that opens the page.
- correction-6 fixed: a fallback onto an output that a device profile matches keeps the headphone voicing, even when its form factor says Speakers (`AudioEngineHost::setHeadsetRecogniser`). Before, "Speakers (Stealth 600PC Gen 3)" got the safe speaker profile (virtualiser off, bass capped, −6 dB); the test first shows that behaviour without the recogniser.
- Tests: 2 `flub_tests` cases and 5 `flub_app_tests` cases (named in docs/TRACEABILITY R6.1 / R2.2). The pointer cases cannot build on the code before this change (no pointer API).
- Not checked: the real file's status line ("preamp 0.0 dB, max boost -0.1 dB at 395 Hz") needs the download, which this session may not make. Pointer-only or bundled, and whether the app may show third-party locations, stay your decision.
- CI: run 48571511688, all 12 jobs green (the four core legs, sanitizers, RTSan, fuzz, the three app jobs with pluginval, asio, pipewire). It ran on a temporary commit that moved the macOS legs to macos-15 (GitHub no longer starts macos-14) and let pluginval unzip with Python (the windows-2022 image 20261207.389.1 has no unzip); that commit is reverted, so the item carries no CI change. Locally (MSVC 19.51): flub_tests 1179 / 1179, flub_app_tests 448 / 448; every new case takes at most 0.23 s, here and on CI.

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

Status (2026-12-09, local, Windows; not heard, not seen on your screen): built on the branch `wip/studio-preset-level` with the provisional decisions (the change always shown; matching an opt-in setting, off by default; a louder preset turned down, a quieter one not raised).
- **Shown on every switch:** the header's list and ‹ ›, the browser's *Load*, hotkeys, the tray, `flubsound-cli ctl LoadPreset`, an imported preset (automatic profiles and *Reset strip* go through the same path). For 6 s a line under the preset name reads, e.g., *+6.8 LU vs Flubsound Signature · turned down 6.8 dB*, *−10.5 LU vs Flubsound Signature · not raised*, or *about +2 LU vs …* for an estimate; while a match holds, *level matched −6.8 dB* after that. The line has fixed bounds (nothing moves), is static text whose title is the whole sentence, and a screen reader hears each switch once (`ui/PresetSwitchLevel.*`). An edit, a save or a rename is no switch; the previous sound is named as the preset box names it (after a *Save as*, its new name).
- **Measured on what is playing:** the strip's input is copied as it arrives (`AudioEngineHost::setStripInputTap`: one wait-free copy per block on the audio thread). At the switch both presets are rendered on the strip's last 3 s of input (here 0.28–0.36 s after the load, the PC busy with other builds); from about 4.4 s the strip's meters (the chain's short-term output loudness minus the input's, the same 3 s window; their first readings at 3.5 s) refine it, frozen at about 6.4 s. Switching back to a preset the strip played within a minute is read from the meters at once. The reference-music estimate is only the first guess (shown *about*): on the synthwave loop it was 1.8–3.4 LU off (Club Loud at −14 LUFS +5.2 against +3.4 LU; Podcast & Voice at −24 LUFS +9.8 against +7.3; Late Night at −24 LUFS +2.5 against −0.9). A first design that showed the estimate and refined it from the chain's input follower failed all four audio cases (up to 2.5 LU off at 1 s, 0.4–0.8 LU low after the refinement, and no refinement at all for Late Night).
- **Numbers** (app tests, a 2 s synthwave bar looped, the output measured over whole bars). Unmatched change 1–3 s after the load / after the refinement; shown at 1 s / refined; with matching on, heard against the bar before the switch at 1–3 s / after the refinement:
  - −14 LUFS, Signature → Late Night: −10.27 / −9.80 LU; −10.5 / −10.0 LU; not raised (trim 0 dB).
  - −14 LUFS, Signature → Club Loud: +3.41 / +3.38 LU; +3.3 / +3.4 LU; +0.06 / −0.01 LU.
  - −24 LUFS, Signature → Club Loud: +6.76 / +6.76 LU; +6.8 / +6.8 LU; −0.00 / +0.00 LU.
  - −24 LUFS, Signature → Podcast & Voice: +7.30 / +7.33 LU; +7.2 / +7.3 LU; +0.09 / +0.01 LU.
  - Target met: within 1 LU 1 s after the load (largest error 0.67 LU, Late Night, whose leveller is still settling), within 0.5 LU after the refinement (largest 0.20 LU).
  - Against the audit's numbers above (its programmes are no longer on disk): Late Night at −14 LUFS and Club Loud at −24 LUFS land in its range; Club Loud at −14 LUFS (+3.4 against +2.7 … +2.9) and Podcast & Voice at −24 LUFS (+7.3 against +6.1 … +6.7) read 0.5–0.6 LU higher on this loop, inside the up to 1.4 LU a preset's change moves between two music programmes (the verifier's breakdown programme read Podcast +7.31).
  - The tests fail without the change: with the match disabled (the trim kept at 0 dB) 8 of the 14 S02 cases fail (the three louder switches, the readout's held match, the hold rules, the quick steps, the A/B and layout cases); without the strip input tap all four audio cases fail (no measurement on the programme within 20 s).
- **The match:** *Match loudness on preset switch* (Settings › Processing, also in the preset menu; `compare.presetSwitch`, off by default). A trim in the mix after the chain (a third comparison slot beside the A/B's and the module ear's, smoothed over 20 ms, so it is click-free and the maximizer's target never sees it). It holds until the next preset switch (matched in turn to the level heard then), an A/B switch to a different sound (the A/B's own match takes over), the preset menu's *Play at its own level*, the setting switched off or a strip layout change. Edits keep it; it is not saved. Steps faster than the measurement (within 2 s) are measured from the sound before them.
- **Render diff:** `--strict` with this branch's CLI: 155 of 155 renders equal to the baseline, 0 values moved; nothing in the chain changed.
- **Limits:** without a ready estimate the first ~0.3 s after a load play at the new preset's own level (the presets next to the current one in the list are estimated ahead, so the arrows and the next / previous hotkeys usually have one); a 7.1 strip gets no render (estimate, then the meters); the on-screen display and the plug-in do not show the change; the refinement gives up when the programme's level moves more than 3 LU between the two presets (a new song). Checked on synthetic loops only.
- **You:** turn the setting on, compare Late Night with Signature on a quiet and a normal Edge video, and say whether the hold rule (until the next switch) is right.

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

Status (2026-12-09, local, Windows): done in software; not yet heard.
- **Compare.** `DeviceCorrection` adds a trim to the uncorrected side, from `earloudness::estimate` (`core/src/dsp/CorrectionLoudness.cpp`: one stored Harman-type over-ear target shape, K-weighting, pink programme, a 1/24-octave grid). Settings › Correction shows it, for example "Compare is level-matched at your ear: the uncorrected side plays −1.3 dB (trim). The correction changes the level at your ear by −7.8 dB (estimated)."
- **Test curve.** A synthetic curve with the Stealth correction's main moves: −6.44 dB at 125 Hz, +5.27 dB at 400 Hz, −5.11 dB at 6.9 kHz, preamp −6.5 dB. No third-party curve is shipped, not even in the tests.
- **Before → after, at a simulated ear** (Compare − corrected; pink noise through the correction and a simulated headphone, BS.1770):
  - this curve: +1.33 → +0.06 LU (on the wire the corrected side is 1.09 LU louder without the trim, so matching on the signal would get it backwards);
  - a bass-heavy curve: +1.67 → −0.16 LU;
  - a +6 dB bell at 3 kHz: −2.34 → +0.21 LU.
- **Level estimate.** The correction's estimated level change at the ear is −7.77 dB, against −7.83 LU simulated.
- **Cap.** The trim is a weighted mean of the filters, so it never lifts Compare above the curve's largest gain (a cap guards it anyway).
- **Contour.** With *Follow the system volume*, the listening level counts the correction's level change at the ear since the reference was set (`contour.referenceCorrectionDb`). On the app test (15 dB below the reference, then a −6 dB preamp made up with +6 dB of volume), the 50 Hz lift reads:
  - before this change: 5.89 dB → 3.54 dB (2.35 dB short);
  - now: 5.89 dB → 5.89 dB, against ISO 226's 6.10 dB.

  A reference stored before S03 is taken as set with the first output's correction, so nothing moves on the update.
- **Tests:** 7 new `flub_tests` cases and 3 new `flub_app_tests` cases; three existing Compare checks now expect the trim (core, E22 room, app render). The 3 at-ear cases and the contour case were seen failing on the code before the change (the "reference set with the correction on" case passed there too, as a guard). Strict render diff: 0 of 5123 values moved in 155 renders (no preset uses the correction; the demo never uses Compare; the corrected side is unchanged).
- **Limits.** The simulated headphone is another Harman-type target built from filter sections, with ±1.5 dB of ripple, minus the curve. So the ±0.3 LU is a check of the model, not a measurement on a real ear and fit. Not run on the real AutoEq file. The reference keeps one correction value for every output.
- CI: run 48571511688, all 12 jobs green (the four core legs, sanitizers, RTSan, fuzz, the three app jobs with pluginval, asio, pipewire). It ran on a temporary commit that moved the macOS legs to macos-15 (GitHub no longer starts macos-14) and let pluginval unzip with Python (the windows-2022 image 20261207.389.1 has no unzip); that commit is reverted, so the item carries no CI change. Locally (MSVC 19.51): flub_tests 1179 / 1179, flub_app_tests 448 / 448; every new case takes at most 0.23 s, here and on CI.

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

Status (2026-12-23, local, Windows, MSVC 19.51; flub_tests 1282 / 1282, flub_app_tests 479 / 479; CI 51332625999 on `wip/studio2-width` (f0bf209) all 12 jobs green, the macOS app job in its third attempt because GitHub had no runner for it before; gcc's strict render diff 0 of 5287): built with your provisional decision (Boost keeps adding width). The width stage itself now meets every target below. In the whole chain Signature's two tones meet theirs too; three figures stay above their target because of other stages (Clarity on the pads, [S06](#s06--punch-boost-and-tighten-leave-sustained-synths-alone-effort-m); the tape saturator on Synthwave's tones). Not heard yet.

- **Built** (`WidthGuard`, [03 §7.3.1](03-dsp-design.md#731-width-a-complementary-shelf-not-an-lr4)): the guard judges four frequency ranges (split at 700, 2200 and 6500 Hz) from 1.5 s averages of how loud the sides are against the centre and whether they sit on one side only. The averages stand still on steady sound, so the width no longer wobbles with the waveform.
- **The width stage alone** (before → after):
  - Two panned tones, worst of left, right and stereo difference: Signature −37.7 → −130 dB, Synthwave's width −37.2 → −130 dB (target −80; without its mono safety, which holds such tones at 100 % width).
  - Wide pad, nine phase seeds: −30.5 … −43.4 → −152.6 dB or lower at both widths, with the mono safety on as well (target −60).
  - The inverted copy of a hard-left pink noise 6 dB under a centred one, worst octave from 250 Hz to 8 kHz: Signature −18.8 → −23.0 dB, Synthwave's width −14.0 → −23.0 dB (target −20; worst of eight noises; 44.1, 48 and 96 kHz).
  - A hard-panned sound on its own: silent in the far ear from its first sample, as before. Starting under a centred sound of the same level: −19 / −14 dB → −38 dB or lower. Right after a wide bed stops: −17 dB, under −40 dB after 50 ms (40 ms before). While a wide bed keeps playing: −16 … −24 dB, about as before.
  - The mono sum is untouched, width at or below 100 % is bit-identical, width jumps are click-free (1.01 × the steady renders' curvature).
- **The whole chain** (`flubsound-cli quality`, worst of left and right): two tones Signature −42.1 → −87.6 dB (met), Synthwave −76.3 → −76.3 dB (−89 dB without its tape saturator); pad Signature −36.1 → −47.1 dB and Synthwave −34.6 → −45.9 dB (with the width stage off −47.1 / −45.9 dB: the rest is Clarity's, −59.3 / −76.5 dB without it). Over nine phase seeds the pad goes from −33.3 … −42.8 to −41.8 … −48.4 dB in Signature and from −31.7 … −41.1 to −41.4 … −46.5 dB in Synthwave, the same as with no widening at all. The met row now guards its target, the other three are re-recorded gaps.
- **How wide it still sounds** (stereo difference against centre per octave, 250 Hz – 16 kHz, Signature / Synthwave / Wide Stage / Electronic): a music-like reference mix 0.00 dB different in all four; wide pads 0.0 … −0.3 dB; diffuse material 6 dB under its centre +0.04 / +0.2 / +0.5 / +0.4 dB; the test suite's scene music (synths as loud in the sides as in the centre) −1.1 … +1.1 dB.
- **Factory renders:** the strict render diff moves 2 of 5287 values past its tolerance, both by 0.03 dB (the true peak of Signature and Punchy Pop on the music programme), and 8 more by 0.01 - 0.02 dB. Its programmes have few wide parts, so it hardly sees this change; the stereo figures above are the evidence. The baseline is re-recorded once.
- **CPU** (stage alone, per stereo sample): neutral 20.5 → 18.4 ns, width above 100 % 26.2 → 37.7 ns (0.18 % of a core).
- **What you may hear:** wide synth pads smoother and clearer, less haze around two parts panned apart; a part panned hard to one side under a loud centre a little less stretched. On a new song the width may settle once over the first second.
- **Costs:** a centred part on exactly the pitch of one side of a wide pad can still move the guard slowly (−35 … −58 dB within 2 Hz of the tones; −26 … −44 dB before); a hard-panned hit 50 ms after a wide sound stops leaves −28 dB in the far ear for 10 ms (silent before).
- **Left:** positional focus (gaming) keeps its own guard bit for bit; its sudden attack is your decision ([11 E53](11-enhancement-report.md#e53)). The same treatment would take the focus bell's two tones from −73 to −150 dB, its pad from −43 to −148 dB and its far-ear copy at 2–4 kHz from −15 to −25 dB (3 dB of focus; a scratch build), and would move every gaming render with Positional above 0. The offline soak shows why it matters: in gaming settings with automation (two rows, six seeds, 1 minute each) it finds 30 clicks before and 27 after, at the same moments, but one pair is 4 - 5 dB louder now (−48.5 → −44.5 dBFS). With only that attack softened to about 1 ms the pair is gone.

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

Status (2026-12-23, local, Windows, MSVC 19.51): built; four of the five numeric targets are met, the chords at -18 dBFS are not (the rest there is the dynamic EQ's, below). Not heard yet.

- **Built:** Clarity's onset lift (Punch, Boost, Attack) now passes a gate that opens on a clear onset only: a rise above the recent background, a gap before the note, or a hit in several bands at once. Every band has it. **Music only**: in Gaming it moved the Startle Guard's onset jump by up to 0.58 dB, so the games keep their present path, and Footsteps, Detail and Impact do not change. Tighten no longer reads a beat's dips as a decay, ignores what a mid note leaves in the low band, and cuts through two one-poles (170 and 800 Hz) that are exactly the input when it does nothing. Design: [03 §5.3.7](03-dsp-design.md#537-the-onset-gate-sustained-synths-are-no-hits-13-s06) and [§4.3.5](03-dsp-design.md#435-replace-fundamental-small-speaker-mode-and-tighten).
- **Targets** (the settled rows of S10; before → after):
  - 50 + 63 Hz at -12 dBFS (-50 dB): Signature -37.1 → **-90.1**, Synthwave -43.1 → **-62.0 dB**. Met.
  - Dense chords at -24 dBFS (-45 dB): Signature -32.2 → **-50.1**, Synthwave -42.3 → **-49.9 dB**. Met.
  - Dense chords at -18 dBFS (-45 dB): Signature -30.3 → **-35.2**, Synthwave -35.0 → **-35.9 dB**. **Not met**, a `KNOWN_GAP`: the dynamic EQ's 120 Hz de-boom band rides on the chord. Without the dynamic EQ -49.5 / -41.8 dB (Synthwave also without the bass engine -47.8 dB).
  - Just after a note starts (-90 dB): Signature -45.3 → **-103.0 dB**, settled after 1.5 s instead of 4.5 s. Met.
  - Punch's kick lift (within 0.2 dB): unchanged within 0.01 dB at 120 to 175 BPM. Tighten 0.5 on a kick's first 10 ms, re Tighten 0: -0.20 → -0.03 dB. Met.
- **What the other items hold** (after; Signature / Synthwave): the bass interval at -6 dBFS -39.4 / -37.0 dB, -47.7 / -44.6 with the bass protection held off (S11); the chords at -12 dBFS -32.6 / -27.3 dB, -45.8 / -33.1 without the protection; the pad -36.1 / -34.6 dB is the width guard's (S05). Punch 100 alone reads -127 dB or lower on the chords at -24 and -18 dBFS and -41.5 dB at -12 dBFS.
- **Hits, Punch 100, first 10 ms** (the full table is in 03 §5.3.7): kicks at 120 to 175 BPM, 16th hats, claps, snares and speech unchanged; rolling 16th bass at 128 BPM at most 0.02 dB less. Over the 0.5 dB limit: a near-legato 16th bass of three detuned saws (9 ms gaps, 0.7 dB less) and 32nd rolls whose hits ring 50 ms or longer (1.1 dB less). A kick under a pad about as loud as itself loses 0.4 dB.
- **Preset sound** (strict render diff, 692 of 5287 values in 18 presets, re-recorded; 46 by more than 0.5 dB): the presets with Tighten keep the sustained bass they thinned before. On the diff's drum and bass programme Rock & Metal +0.60, Club Loud +0.56, Punchy Pop +0.50, Earbuds +0.41, Bluetooth +0.29, Signature +0.26, Bass Head +0.22 LU, most of it at 31 to 125 Hz (up to +0.8 dB). Racing 0.2 LU less there with 0.5 to 0.7 dB less from 500 Hz up, because its Detail lift follows the fuller bass; on its game programmes at most 0.4 dB, below 125 Hz. Every other preset at most 0.1 LU.
- **Side effects measured:** Tighten's cut starts about 20 ms later after a hit. Bass Head's bass line under kicks pumps 5.02 → 5.33 dB (without Tighten 5.56 dB before and after: the old Tighten hid some of the protection's pumping, S11). The protection loop at Normal, on steady pink with Signature: 85 % after 12 s, 67 % after 60 s (89 and 71 % before; S10's open question); with Boost and the macros at 0 it now holds 100 % after 12 s (72 % before).
- **Tests:** `tests/test_sustained_synths.cpp` (17 cases) and the flipped S06 cases in `tests/test_steady_quality.cpp`. Synthetic signals only. Locally flub_tests 1282 / 1282 and flub_app_tests 479 / 479.
- **CI:** run 51333035723 on `wip/studio2-transients` (c795d49): the gcc, clang, MSVC and Apple Clang core legs, the sanitizers, RTSan, fuzz, `asio`, `pipewire` and the Windows app job green; the strict render diff on gcc 0 of 5287 values different, so the re-recorded baseline (MSVC) holds there. The Linux app job failed on a preset browser test that read freed memory (older than this item; fixed with it), and the macOS app job got no runner.
- **Since S17 and S18 (2026-12-26, together):** the chords at -18 dBFS are met, Signature -57.0 and Synthwave -61.4 dB; question (a) below is answered by them. What is left of this item: in two of eight other phase sets Punch's gate opens on a beat of Signature's chord (-42.2 / -43.5 dB, a new `KNOWN_GAP`).
- **You:** (a) the chords at -18 dBFS need a calmer de-boom band in the dynamic EQ: its own item? (b) Listen to Rock & Metal, Club Loud and Punchy Pop: they carry up to 0.6 LU more sustained bass on dense mixes now. Fine, or should their Tighten or bass go down a little?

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

Status (2026-12-09, local, Windows): built and tested; CI green (2026-12-10, below). Not yet tried on a real song, the real Stealth curve or in an ABX session.
- **Built:** `flubsound-cli demo --input song.wav --a "<settings>" --b "<settings>" [--blind [--seed N]] [--out dir] [--correction file]` (`tools/flubsound-cli/DemoAb.*`). A side is `process`'s settings options in one string (`--preset`, `--mode`, `--boost`, `--macro`, `--set`, `--ceiling`, `--profile`, `--protection`, `--smart`, `--neural`, `--correction`); a bare word names the preset, a bare `key=value` is a `--set`, `defaults` is the defaults. Each side renders the whole file as `process` would; only the louder side is turned down. `index.txt` gives both sides (as typed and as `process` options), their levels before the match, band deltas, readouts and latency. `--blind` names the files `<song> - P.wav` / `Q.wav` in a seeded order and writes the key to `blind-key.txt`; the index is the same for both orders. `--correction <ParametricEQ.txt>` on `process`, `batch` and `demo` (both sides, one side, or the pack's `device-correction` pair) reads the file as Settings › Correction › Import does and runs it after the chain through `DeviceCorrection` with the app's settings for an imported curve that is on (`tools/flubsound-cli/CorrectionFile.*`); `process` prints the Settings status line (*preamp 0.0 dB (max boost -0.1 dB at 410 Hz)*) and `--json` a `correction` object. Off unless given: **no factory render moves** (strict render diff: 0 of 5123 values).
- **Measured (MSVC 19.51):** 30 s synthetic synthwave track: Signature -18.72 LUFS and Synthwave -18.12 LUFS before the match, Synthwave turned down 0.61 dB; the files read -18.72 / -18.72 LUFS, 0.000 LU apart by the CLI and 0.0000 LU by an independent numpy BS.1770-4 meter (target 0.01 LU). Unit test: Late Night -22.56 vs Signature + Warmth 60 -14.24 LUFS, trim 8.32 dB, files 0.000 LU apart. A blind pair rendered twice with `--seed 7`: both WAVs, `index.txt` and `blind-key.txt` byte-identical (SHA-256). Correction: a synthetic curve (no third-party data) with the Stealth curve's main moves, -6.35 dB at 125 Hz, +5.34 dB at 400 Hz, -5.06 dB at 6.9 kHz and a -5.5 dB Preamp, rendered through `process --correction`: within 0.00005 dB of an independent RBJ cookbook model from 20 Hz to 20 kHz at 44.1 and 48 kHz, with and without the Preamp line (target 0.1 dB); its automatic preamp and maximum boost as the model's (0.0 dB / -0.14 dB at 410 Hz; without the Preamp line -5.36 dB). On the test track the corrected side rendered 6.83 LU quieter; matched, it has -3.8 dB at 125 Hz, +3.3 dB at 500 Hz and +2.2 dB at 8 kHz against the plain side.
- **Tests:** `tests/test_cli_ab.cpp`, 8 cases, each at most 0.7 s alone. Checked by breaking the code on purpose: without the trim the match case fails (8.32 LU apart), without the correction stage the response case (11.99 dB off) and the one-side case fail, a fixed blind order fails the blind case, and no UTF-16 decoding fails the file case. Full ctest: flub_tests 1178 / 1178, flub_app_tests 440 / 440.
- **CI (2026-12-10, `wip/studio-cli-ab`):** run 48524849150 (6263890), all 12 jobs green: `tests/test_cli_ab.cpp` built and passed on every core leg (MSVC, gcc, clang, Apple Clang on macos-15), under ASan + UBSan and RTSan; gcc's blocking strict render diff read 0 of 5123 values different; app suites 440 / 440 (Windows), 454 / 454 (Linux), 439 / 439 (macOS). The first run, 48519751975 (a302aed), had every core, sanitizer, RTSan and fuzz job green except the macos-14 leg, which GitHub cancelled within a second ("The configuration 'macos-14-arm64-us-default' is not supported", as on 96b532f's run 48473858760), so the app, `asio` and `pipewire` jobs were skipped. 6263890 moves the macOS jobs to macos-15: a CI-only commit, separate from S07, that every branch based on 96b532f needs once.
- **Limits:** a side is one strip's chain plus the correction, not the app's engine (no master limiter, hearing guard or Windows-volume contour); integrated loudness is matched over the whole file; `--blind` hides the order from the index, not from a meter (the peaks can differ).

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

Status (2026-12-09): done in software (local, Windows, MSVC 19.51: flub_tests 1184 / 1184, flub_app_tests 445 / 445, strict render diff 0 of 5123 values); not heard and not seen on the owner's screen.

**Built:** a Δ right of *Bypass* in the header (every strip, as *Bypass*) and a Δ on every module card except the virtualiser's (that module alone, on the selected strip). Hold it with the mouse, or Space / Return while focused; a screen reader's press latches it (lit, value "On"). The readout (RMS over 300 ms and sample peak, dBFS) replaces the line under *Bypass* or leads the card's note line. Never saved; a strip switch, an engine change and the blind test end it. The level-matched variant (only what is not a level change) is not built; whether to build it is an owner decision (see the listening check below).

**Per strip, not the master:** the time-aligned original (the bypass reference) exists only inside each strip's chain; the master stage (the sum, headphone correction, master limiter, hearing guard) has none. So the delta replaces each strip's output, after its meters and analyser taps, and plays through the master stage, which still holds it under the ceiling. The input gain, Auto Level, the fold and the virtualiser are on both sides, as for *Bypass*.

**Measured** (`tests/test_delta_listen.cpp`): every module off, the delta is exactly 0 (the test's −240 dBFS floor; Balanced, Quality, Low Latency and a 7.1 strip). A +6 dB bell at 1 kHz (Q 1) plays its difference within 0.001 dB of an independent model at 250 Hz–4 kHz (−14.687 / −7.449 / −0.041 / −7.487 / −14.881 dB re each tone), phase 0.000°; the readout reads RMS −27.5 dBFS (model −27.5) and peak −12.1 (model −12.1). Host blocks of 64–4096 samples give the delta sample for sample. A card's delta is in time with the header's (difference −240 dBFS). Press and release add no click or dropout (the detector's events are the normal run's, at the same frames), and the 30 ms crossfades are the bypass's. The meters read the normal output (−13.3 LUFS short-term with or without it). No allocation in `process()`; the request survives `prepare()`, and a NaN block restarts it at 0. When not held, the output is the same bit for bit (render diff above).

**The listening check, measured:** a synthetic synthwave bar (−19.5 dBFS rms) at Boost 100, Punch 100 and Warmth 100: the header's delta −15.0 rms / −6.4 pk dBFS; the cards: Loudness Maximizer −13.8, Bass Engine −23.4, Saturation −34.3, Clarity −36.0, Dynamic EQ −40.9, Stereo & Space −51.7 dBFS rms. At Boost 50: −18.5 / −7.4, Clarity −28.7 (Punch's attack is off above Boost 70 %, E04). A plain gain explains only 1.3 % of the delta's power at Boost 100 (15 % at Boost 50).

**Tests seen to fail:** with the delta's mix taken out 13 of the 14 core cases fail; with no alignment 7; with no per-module alignment the timing case; mixed before the meters the meters case; switched without the ramp the click case (2 more clicks at the press). The app cases first failed on a real bug: a mouse hold ended from outside (strip switch, safety timer) restarted at once (fixed).

**Not checked:** by ear; on the owner's screen; the CPU cost while held (one delay line of the strip's latency, a subtraction and a crossfade per sample; not measured). Not in the plug-in.

- **What:** a hold-to-listen Δ button. It plays the processed sound minus the time-aligned original, with a level readout, so you can hear the limiter, the clipper or Warmth on their own.
- **Numbers:**
  - The aligned original already cancels against the input to -154 dB, so the delta would hold only what the processing adds.
  - Targets: with all processing off, the delta stays at or below -140 dBFS; a +6 dB EQ bell gives exactly the bell's difference, within 0.1 dB.
- **Changes preset sound:** no (it is momentary).
- **You:** hold Δ at Boost 100, Punch 100 and Warmth 100 on a synthwave track.
- **Verified by:** unit tests, block-size invariance and the real-time safety tests.

#### S09 · Make the Game strip's virtualiser actually run (effort M)

Status (2026-12-23, local, Windows): done in software, with one limit on this PC: no silent output takes 7.1 yet, so games still play stereo here and the notice is what you will see. MSVC 19.51: flub_tests 1274 / 1274, flub_app_tests 489 / 489, strict render diff 0 of 160 renders moved. Not seen on the owner's screen; not tried with a real game. No sound change.
- **(a) The game's silent device** (`AppRouting::chooseSilentEndpoint (..., preferSurround)`, `AppAudioRouter::getEndpointChannels`): for an app on a 5.1 / 7.1 strip the automatic choice takes an output that Windows mixes in 8, else 6, channels first, under every existing exclusion; the other apps keep S/PDIF, and without such a device nothing changes. A device chosen by hand wins. The formats are only read, at most every 10 s and only while such an app runs. The chip's tooltip, the doubling notice and Settings › Routing say that the game can output 7.1 there, and to choose another device if the game is heard from it: a 7.1 output is in practice an HDMI receiver or monitor (S/PDIF takes stereo only here). Read on the owner's PC (`FLUB_TEST_REAL_ENDPOINTS=1`, 7 ms): all five outputs mix 2 channels, so a game still goes to S/PDIF and cannot output 7.1 there.
- **(b) *This game sends stereo: virtualiser idle*** (`ui/VirtualiserNotice.*`; docs/06 §6.10, docs/12): a grey line at a place kept free in the Game strip's row, after 10 s of stereo-only sound with the virtualiser on; it goes at once with surround or the virtualiser off, and after 10 s without sound; pauses do not make it flicker; announced once to a screen reader; the tooltip says why and what would change it. In the Simple view the Boost panel's chips end in *Virtualizer idle: stereo* instead, and the Virtualizer card's note says it too. Stereo in the 8-channel strip equals the 2-channel strip exactly from 2.5 s on (largest difference 0); a 7.1 bed stays surround and never shows the line.
- **(c) A strip's true-peak hold after a reset** (from S15): the reset keeps the interpolator's history (`TruePeakMeter::resetHold`). A −1.5 dBFS sine reset at 48 phases (60 / 997 / 5000 Hz, 44.1–192 kHz) held up to −0.39 dBTP; now −1.500 … −1.490 dBTP.
- **Tests seen to fail:** the four rate cases of (c) on the old code; with the 7.1 preference off both routing cases; with the silence rule or the 10 s / surround rules off every case that covers them. A self-check found and fixed one bug first: unassigning the game re-pointed the music app from S/PDIF to the game's device.
- **Known limit:** surround stays confirmed until the audio engine is rebuilt ([03 §8.9](03-dsp-design.md#89-known-limitations)), so a stereo game played after a 7.1 one on the same strip keeps the surround fold and does not show the line. Not checked: whether Windows' per-app capture hands over all 8 channels of a real 7.1 game, a real screen reader.
- **CI** on `wip/studio2-virtualiser-notice`: run 51325313711 (c893818) all 12 jobs green in attempt 2 (in attempt 1 GitHub had no macOS runner to give); the gcc leg's strict render diff reads 0 of 160 renders. The first run, 51317884207 (f1a17a5), had 10 of 12 green: the Linux and macOS app jobs failed one preset browser case whose test kept a reference into the preset list (an older slip in the test that shows since S04 made 32 factory presets; fixed in c893818, test only).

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

Status (2026-12-09, local, Windows, MSVC 19.51; CI 48606453424 all 12 jobs green): built. The protection loop no longer reads linear filtering as distortion (the maximizer's idle glue, and on kicks the bass engine's subsonic high-pass and mono bass). So at Normal Signature keeps 100 % on 6 s of pink (was 44 %), on a kick and bass line and on three minutes of a music-like programme (both 30 % before). On longer steady pink the loop's dynamics budget still turns it down (89 % after 12 s, 71 % after 60 s). That remainder is a `KNOWN_GAP`, and the fix is your decision.

- **Built:** `flubsound-cli quality` now ends with *Settled* lines (`quality.steady` in `--json`): every reading after 8 s, over the next 4 s, 20 Hz - 20 kHz, on left, right and (stereo signals) mid and side, with an exact DFT (each tone on a bin, so the floor is the render's own float rounding). The 997 Hz row has distortion (THD, harmonics 2-10) and noise in their own columns; every row has near-tone (wobble) and far (IMD, noise) columns, a settling curve and the time it settled. Signals: 997 Hz at -6 dBFS, two panned tones (300 Hz left and 470 Hz right, each 20 dB lower in the other channel), a wide pad, a 50 + 63 Hz bass interval at -12 / -6 dBFS (IMD over every product up to order 5) and the 31-tone dense chords at -24 / -18 / -12 dBFS. `quality --stages` adds each stage alone and the chain without it, each stage's settling time and the loop's audible residual on pink (about a minute). `quality` on Signature now takes 6.3 s in all (its earlier families about 1.5 s of it).
- **The audit's numbers, reproduced:**
  - Signature 997 Hz: -106.8 dB settled (audit -107.0), -53.5 dB in the 1-2 s window after a cold start (audit -53.7), settled after 4.5 s.
  - Matched bypass: -75.0 dB in the 1-2 s window (audit -76), -151.5 dB settled (audit -149.6; this analysis reaches the render's float rounding, as on the plain path, -152.7 to -154.5 dB on every row).
  - Two tones: L -42.1, R -42.7, M -84.5, S -38.8 dB (audit the same). Pad: -36.1 dB (audit -36.6, another random-phase pad).
  - Bass interval at -12 dBFS: -37.1 dB (the audit's verifier -37.8 over seven products, its auditor -37.1); chords -32.2 / -30.3 / -28.7 dB (audit -32 / -30 / -29).
  - The S11 shelf: -37.3 / -73.8 dB at -6 / -12 dBFS (audit -37.3 / -73.7). Audiophile Subtle: bass interval -76.3, 997 Hz -117.2 dB (audit -76 / -116.9).
  - Synthwave's pad reads -34.6 dB, the audit -33.0: a pad's reading depends on its partials' random phases, and the audit's are not recorded. The same pad with eight other phase seeds (`process`, the same analysis in numpy) reads -32.2 to -40.5 dB in Synthwave and -34.5 to -42.5 dB in Signature, so both audit figures lie inside the spread; the rows pin one seed (5205).
  - The onset row is the worst 1 s window that starts 1 to 2 s after a note starts: -45.3 dB in Signature. The audit's 1 s grid read -53.7 (1-2 s) and -50.6 dB (2-3 s); the 1.5-2.5 s window between them reads -45.3 dB.
- **Per stage, Signature** (each stage alone; `quality --stages`):
  - Settling: the bass stage 4.5 s (Tighten; it alone sets the chain's 4.5 s), the dynamic EQ 1.5 s, the others 0.5 s.
  - The width (S05) is the spatial stage: alone it leaves -41.7 dB on the two tones and -35.9 dB on the pad; without it the chain reads -87.3 / -47.1 dB.
  - The bass interval and chords (S06) are the bass stage and Clarity together: alone -40.1 / -37.0 dB on the bass interval at -12 dBFS and -35.7 / -35.0 dB on the chords at -24 dBFS. The settled 997 Hz figure is Clarity's (-106.9 dB alone).
  - The loop's own measure (audible residual on pink at -18 dBFS, protection Off): the whole chain -59.2 dB, the bass stage alone -68.1 dB (the chain without it -60.7 dB), Clarity alone -60.5 dB (without it -68.0 dB), the maximizer alone -160 dB. Before the fixes below these read -30.8 dB for the whole chain, -48.3 dB for the bass stage alone and -37.4 dB for the maximizer alone (with the maximizer's fix alone the whole chain read -46.8 dB).
- **Recorded rows** (`steady.*` in `tests/quality_targets.json`, checked on every build; each gap also a `KNOWN_GAP` case in `tests/test_steady_quality.cpp`):
  - Met: the plain path -154.5, the default chain -145.7, the matched bypass -151.5 dB (target -125 dB or lower); Signature -106.8 dB (-106).
  - S05 gaps (-80 dB two tones, -60 dB pad): Signature -42.1 / -36.1, Synthwave -76.3 / -34.6 dB.
  - S06 gaps (-50 dB bass interval, -45 dB chords at -24 / -18 dBFS, -90 dB after a note starts): Signature -37.1, -32.2 / -30.3, -45.3 dB; Synthwave -43.1, -42.3 / -35.0 dB.
  - S11 gap (-45 dB): the shelf at -6 dBFS -37.3 dB.
- **The protection loop at Normal:**
  - Before: the loop held Signature at 44 % after 6 s of pink (target 80 % or more), and at its 30 % floor from 12 s on. Its audible residual peaked at -34.9 dB, against the -35 dB budget. On anything with kicks it sat at its floor too: a kick and bass line at -12 dBFS 30 %, a music-like programme 30 % (3 minutes after `tests/test_scenes.cpp`'s makeMusic: kick, snare, hats, bass and pad in twelve 15 s sections at 0 .. -14 dB, peak -1 dBFS; generated for this check, not a repository file).
  - Cause: the maximizer's band stage (the multiband glue: a 120 Hz / 4 kHz Linkwitz-Riley split) is armed by Boost even at glue 0.001. While it is idle it is an all-pass, a pure phase change. The drive span's distortion measure compared it with the unshifted input and read that phase as a -35.4 dB residual. The maximizer alone read the same -35.4 dB at glue 0.001, 0.15 and 1, with 0 dB of glue reduction. The steady rows show it is linear (the maximizer alone: -123 dB on the chords). The loop then turned down the bass boost, harmonics and drives, none of which moved what it measured.
  - Second cause, on kicks: the bass engine's subsonic high-pass (20 Hz, 24 dB/oct, on by default) and its mono bass (an LR4 split, an all-pass on the mid the span taps) are linear too, but their impulse responses are longer than the measure's 85 ms frames on a kick. The bass engine alone on a kick and bass line peaking at -1 dBFS (Boost 0) read -35.4 dB for the high-pass and -1.3 dB with mono bass below 120 Hz.
  - Fix: the drive span's reference now passes the same all-pass, in the share in which the band stage is heard (the maximizer slot's mix × the band stage's mix). So only what the glue does beyond its phase counts as residual. The bass engine runs the bass span's reference through its own subsonic high-pass and mono bass, sample by sample with the same coefficients and corner glides, in the share the bass slot is heard (`BassEngine::setLinearReference`; a copy of the filters in the chain, a block at a time, read -52 to -60 dB while a corner glided). The cost is one mono three-band split, one mono high-pass and one LR4 split per sample, at Normal and Strict only; Off does not run them. Before → after (both fixes):
    - the maximizer alone, idle glue: -35.8 → -160 dB, governor 55 → 100 %; a riding glue (glue 1, pink at -8 dBFS, 3.3 dB of band reduction) still reads -48.1 dB (was -34.7 dB, phase included);
    - the bass engine alone on the kick and bass line: the high-pass -35.4 → -160 dB (governor 89 → 100 %), with mono bass -1.3 → -160 dB (30 → 100 %); a riding bass protection (12 dB at 60 Hz) still reads -21.1 dB (-17.8 dB with the filters in it) and withdraws its 12 dB;
    - Signature at Normal, 6 s of pink: 44 → 100 %, residual -34.9 → -63.9 dB;
    - Signature at Normal on a kick and bass line at -12 dBFS (8 s): 30 → 100 %, residual -27.6 → -45.7 dB (34 % and -31.2 dB with the maximizer's fix alone);
    - Signature at Normal on the 3-minute music-like programme: governor min 30 → 100 %, residual max -25.6 → -39.2 dB, output -21.54 → -21.33 LUFS, LRA 12.31 → 12.16 LU (it keeps its Boost and macros). Synthwave there: mean 31 → 56 %, the minimum stays at 30 %; that rest is its 5.5 dB bass shelf's protection riding, real IMD and S11's gap (with `bass.protect` 0 it reads 89 %, with the shelf at 0 dB 100 %);
    - the demo pair `protection-normal` (Boost and every macro at 100, Off → Normal; the governor stays at its floor there): its Normal side's limiter GR mean -0.73 → -0.74 dB, clipper active 3.0 → 3.0 %, 2 / 4 kHz -0.7 / -1.1 → -0.8 / -1.2 dB against Off;
    - the Loudness 100 Done-when row: residual -36.9 → -81.5 dB, PLR 8.40 → 8.37 dB; the meter bus at Loudness 100: drive residual -37.8 → -53.9 dB, bass -44.3 → -46.7 dB.
  - Other Normal / Strict tests that moved (all pass; one re-based): the E07 presence spread at Normal (pink at -45 against -12 dBFS, Music Boost 100 + Clarity 100) 3.17 → 3.53 dB, its `KnownGap` case re-based to 3.5 dB: the loop no longer turns the macros down for the false readings, so the quiet passage keeps more of its presence lift (target 1.5 dB; Relative mode 2.00 → 1.98 dB); the E07 tonal rule at Strict, presence lift 1.50 → 1.36 dB; E06's all macros at 100 on a 50 Hz sine, tracked THD+N at Normal -42.5 → -42.7 dB, at Strict -48.0 → -50.4 dB (at Normal the plain fit reads 0.75 → 1.93 %, the governor's probe ramp; the row reads the tracked fit).
  - What is left, a `KNOWN_GAP`: on longer steady pink the loop's dynamics (PLR) budget turns Signature down (89 % after 12 s, 79 % after 30 s, 71 % after 60 s; 0 % of it for distortion). The output's PLR is 8.39 dB. It is the same 8.39 dB with Boost and every macro at 0 (all modules off: 9.18 dB), so the controls the loop governs do not take it, and the loop still steps them down (72 % after 12 s with Boost and the macros at 0).
  - Also left, measured but not changed: near full scale the loop still backs off for the maximizer's limiting, whose gain riding on each kick modulates the bass line (intermodulation by the measure's definition; with the glue at 0 the limiter rides harder and it reads more). A mono kick and bass line peaking at -1 dBFS: Signature min 30 → 45 %, residual max -27.6 → -32.4 dB; with a detuned stereo pad over it: min 30 % before and after (mean 49 → 67 %), 100 % with Boost and the macros at 0. Whether -35 dB is the right budget for a limiter's riding is for the E60 listening panel.
  - Protection stays Off by default, so no preset render moves (strict render diff: 0 of 5123 values, 155 of 155 renders equal).
- **Tests:** 38 new cases: 23 in `tests/test_steady_quality.cpp`, 13 ratchet cases in `tests/test_cli_quality.cpp` and two in `tests/test_protection_measured.cpp` (the idle glue and the bass engine's filters read no residual, a riding glue and a riding bass protection do). The slowest takes 1.04 s here. The ratchet checks every recorded row on every build. The six protection cases fail without the fixes (Signature 44 % on pink, 30 % on the kick and bass line and from 12 s on pink; the maximizer alone -35.8 dB; the bass engine alone -35.4 / -1.3 dB). The new entry points are `FLUB_NONBLOCKING` and listed in `tests/test_rtsan.cpp`. Full local run: flub_tests 1208 / 1208, flub_app_tests passed.
- **CI:** run 48522798728 on `wip/studio-measure` (8a095f2): the gcc, clang and MSVC core legs (every new case, so the recorded values hold within 0.5 dB there too), the sanitizers, RTSan and fuzz jobs green; the strict render diff on gcc: 155 of 155 renders equal. The macOS core leg did not start ("The configuration 'macos-14-arm64-us-default' is not supported", as on every branch since the base commit's run 48473858760), so the app, `asio` and `pipewire` jobs were skipped and Apple Clang is unchecked. Run 48586190031 (55af498, the protection fix, with `macos-14` → `macos-15` in `ci.yml` as on `wip/studio-delta`): the 7 core, sanitizer, RTSan and fuzz jobs green, Apple Clang included (attempt 3; attempts 1 and 2 found no macOS arm64 runner); the strict render diff on gcc 0 of 5123 values; the Linux and macOS app jobs, `asio` and `pipewire` green. The Windows app job built and passed its app tests, but its pluginval step failed in attempts 3 and 4: the runner's Git Bash no longer has `unzip` (exit 127; the same step passed on other branches at 15:02 UTC). `ci.yml` now falls back to PowerShell's Expand-Archive. **Run 48606453424 (d3a819b): all 12 jobs green in its first attempt**, Apple Clang, the three app jobs with pluginval, `asio` and `pipewire` included.
- **Not checked:** gcc, clang and Apple Clang values come from CI (MSVC values are recorded for all; the margin is 0.5 dB); Synthwave's stages; nothing by ear (these are measurements).
- **Since S06 (2026-12-23):** the S06 rows above are met except the chords at -18 dBFS (Signature -35.2, Synthwave -35.9 dB), and the settled 997 Hz row is reached 1.5 s after a cold start. The dynamics budget's `KNOWN_GAP` reads 85 / 79 / 67 % after 12 / 30 / 60 s (PLR 8.50 dB, at the budget's set point); with Boost and the macros at 0 it is 100 % after 12 s and 88 % after 30 s.
- **You:** should the dynamics budget act only while a stage the loop governs takes the PLR (or aim at the PLR of the chain with those controls at 0), so that Normal keeps Signature's settings on steady programme? Either changes the sound at Normal only.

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

Status (2026-12-23, local, Windows, MSVC 19.51): done in software; not heard yet. The Synthwave-type shelf on 50 + 63 Hz at -6 dBFS reads **-96.7 dB** (was -37.3; target -45, aim -55), at -12 dBFS -120.7 (was -73.7). A single hit is caught, and its boost given back, exactly as before.

- **Built:** `flub::SustainHold` (`core/include/flub/dsp/SustainHold.h`, docs/03 §4.3.3), after the protection's detector. Until the level comes back to the same peak (within 1.5 dB and 300 ms) it changes nothing, to the bit. Then the bass counts as sustained: the level is held from peak to peak, settles slowly on the recent peaks, and goes down at the detector's own release once no peak comes back. The split protection's two detectors use it too (50 + 63 Hz -33.5 → -69.5 dB); it stays off in every preset.
- **Intervals** (the bass engine alone, -6 dBFS, *everything* but the two tones, a stricter reading than S10's product row): 50 Hz with a note 4 / 5 / 6 / 8 / 10 / 13 / 16 / 20 / 25 Hz above it -23.0 / -24.5 / -26.0 / -29.2 / -32.9 / -36.8 / -38.9 / -48.4 / -57.1 → -135.9 / -138.3 / -87.8 / -82.2 / -136.0 / -69.4 / -70.3 / -135.9 / -136.5 dB; 44.1 / 96 / 192 kHz -68.6 to -69.5. 60 random equal pairs beating at 4-25 Hz, -8 to -1 dBFS: worst -22.0 → -59.2 dB. Three-note chords: median -33.7 → -63.9, worst -22.5 → -43.5 dB (2 of 60 above -45, was 47). Beats slower than 3.3 Hz are followed as before: they cannot be told from separate notes.
- **Whole chain** (IMD products, -12 / -6 dBFS): Signature -37.1 / -33.3 → -37.1 / **-37.1**; Synthwave -43.1 / -34.0 → -43.9 / **-41.8**; Electronic & Ambient -42.5 / -34.2 → -42.5 / -40.2 dB. The dense chord at -12 dBFS: Signature -28.7 → -32.5, Synthwave -26.9 → -36.1, Electronic -27.2 → -35.7 dB. **The rest is S06's:** with Punch, Boost and Tighten at 0 the interval reads Signature -89.9 / -40.2 → -89.9 / -58.1 and Synthwave -77.3 / -36.7 → -82.1 / -51.3 dB; stage by stage at -6 dBFS Clarity's transient shaper alone reads -37.0 (Signature) and -43.8 dB (Synthwave), Signature's Tighten -40.1 dB, and Synthwave's bass stage alone -37.2 → -94.8 dB.
- **A hit:** half of the withdrawal is there 13-15 ms after the start of a loud 50 Hz note, 8-10 ms after its first crest, before and after alike (the detector's 10 ms attack). "Within 10 ms of the onset" was not true before and is not now.
- **Recovery** (to within 0.5 dB of the full boost): a single note, an 808 or a kick as before; after a chord one beat + 1/8 later: 50 + 63 Hz 100 → 191 ms, an 8 Hz beat 101 → 238 ms, a 4 Hz beat 102 → 379 ms, an 8th-note bass line 312 → 394 ms.
- **With a kick** (gain travel, mean withdrawal): four on the floor and kicks with off-beat, 16th-note or sustained bass unchanged; kicks with a sidechained fifth 11.0 → 7.7 dB/s, 2.08 → 2.37 dB; an 8th-note bass line at 128 BPM 14.3 → 0 dB/s, 1.48 → 2.22 dB (steady, a little less boost); a row of explosions 3.2 → 3.1 dB/s, 0.35 → 0.59 dB.
- **Loud masters** (a generated synthwave-like track with chords; limiter share over 1 dB, output peak): at -9.0 LUFS Signature 28.5 → 28.5 %, Synthwave 34.2 → 33.9, Electronic 32.1 → 31.9, Bass Head 21.9 → 21.1, Club Loud 77.3 → 77.3 %; at -14.0 LUFS 0.2-0.5 % either way; peaks -1.05 dBTP in all. On explosions Racing and Cinematic Adventure (Impact) keep their limiter figures. Loudness 0 to -0.08 LU.
- **Models:** the headroom model (E11 / E20) takes the held level: 9.0 dB over the LF RMS instead of 8.25 (measured on pink 8.05 → 8.88 dB); with the old figure its own test failed by 0.70 dB, now it is within 0.02 dB. Impact's burst has its own detector and keeps its figure. The protection loop's linear reference (S10) ends before the shelf and is untouched; at Normal the -14 LUFS track lets Synthwave keep 90 % on average (was 83 %), the others as before.
- **Presets moved** (baseline re-recorded once, MSVC): only the 7.1 programme (a 50 Hz LFE tone under pink), 15 of 160 renders, all from the slightly deeper steady withdrawal, none by more than 0.30 dB. 63 Hz band / loudness: Punchy Pop -0.29 dB / -0.27 LU, Classical & Jazz and Lo-Fi -0.18, Rock & Metal and Warm Vinyl -0.17, Laptop Speakers -0.16, Racing -0.14 / -0.12, Orchestral and Crystal Clarity -0.10, Wide Stage -0.09, Club Loud -0.06, Audiophile -0.05, Cinematic -0.04, Bluetooth -0.02, Horror -0.01 dB. Limiter share 0 everywhere. The music, tone-kicks, game and ambush programmes do not move, nor do the kick rows. The parameter golden files are unchanged.
- **Tests:** `tests/test_sustain_hold.cpp` (13 cases; 7 of them and the S11 row fail with the hold taken out, one headroom case with the model's old figure; the others pin that hits, kicks, the cap, blocks and reset stay as they were), `S11.shelf.bass6` at its target. Two S06 rows of Synthwave improved with it and are re-pinned (the -12 dBFS interval -43.1 → -43.9, the -18 dBFS dense chord -35.0 → -35.5 dB). The 2-minute offline soak finds the same 9 clicks in the preset rows and 8 → 6 in the fuzz row, none new.
- **CI** on `wip/studio2-bass-protection`: run 51331247680 (c501706) all 12 jobs green in attempt 2; gcc's strict render diff reads 0 of 5287 values different from the MSVC baseline. In attempt 1 GitHub had no macOS runner for the core leg. Before it, 51322082089 failed on two unused test helpers (gcc / clang), and 51323755740 had every core leg green and the Linux and macOS app jobs red on an older preset browser test (a reference into a list that the save rebuilds; not this item's, fixed with the same commit as on `wip/studio2-virtualiser-notice`). Locally (MSVC) the full ctest: flub_tests 1277 / 1277, flub_app_tests 479 / 479.
- **Listen:** docs/12 §12 row 74.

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

Status (2026-12-23, local, Windows, MSVC 19.51; CI 51341441824 all 12 jobs green): the code part is built; the runs on your headset wait for you. All runs so far went to the silent S/PDIF output, where both ends share one clock. There 20 minutes of captured music arrived bit for bit (57 600 320 frames, 0 lost), and the full engine ran 10 minutes at 480 samples and 5 minutes at 128 with 0 output underruns and 0 late callbacks. No preset sounds different.

- **Silent soak:** `--device-soak --silent-device` runs the whole engine and all its checks and hands the device zeros only. A test reads every sample a fake device gets, from the first callback to the last, over stops, late callbacks, an error, restarts at another rate and size, a latency probe and a device under another name: 288 480 samples, all exactly 0. It has not run on the headset. The stream is open while it runs, so the headset may wake up or stay awake.
- **Output underruns, really measured.** JUCE counts none on Windows: its "xruns" there are the headset microphone's. Flubsound now reads how many frames the shared output buffer still holds at both ends of each callback, and counts a gap when the buffer was seen empty and at least 1 ms of frames is missing against the clock. One read takes 2.5 µs (99 % of 2000 under 6.3 µs, the longest 455 µs with the PC busy).
  - Checked by holding one callback back on S/PDIF: 30 ms at 480 samples counts exactly 1 (8.4 ms lost), 20 ms at 128 samples 1 (12.9 ms), 40 ms on plain *Windows Audio* 1 (18.3 ms). A stall of up to 25 ms at 480 samples loses nothing, because Windows holds 1056 frames. (Since [11 E42e](11-enhancement-report.md#e42) only with *Keep the delay short* off, `--full-buffers`; with it on, a 35 ms stall lost 30.1 ms once and the output then kept a block more.)
  - Rejected: a late callback alone (it says nothing about a gap), an empty buffer alone (at 128 samples it reads 0 for a moment without a loss) and `IAudioClock` (it stops at the frames written, so it cannot show a gap).
  - Exclusive mode has no such reading, and Settings says so.
- **Names:** the header (*0 xr*) and its tooltip, Settings › Audio (one line of fixed height), the event log and the soak report say *output underruns* and *microphone glitches* for what they are. The overload warning and *Automatic buffer size* now follow real underruns, no longer late callbacks that Windows' buffer covered, nor the microphone.
- **Capture gaps:** counted per app from the packets' time stamps. Windows 11 never set its discontinuity flag on a loss here; only the time jumps. The length is a minimum: a loss while the capture thread still holds a packet showed no jump at all.
- **Capture soak:** `--device-soak --capture-source` starts a second copy of the program without a window, which plays known music to S/PDIF. Flubsound captures that program, and only that one, plays the result to the output (zeros unless `--audible`), and every captured frame is compared with the music. Holding the capture thread back for 150 ms: 1 break of exactly 5760 frames, 1 gap of *at least 120 ms*, 1 buffer underrun.
- **The runs (S/PDIF, *Windows Audio (Low Latency Mode)*, 48 kHz):**

  | Run | PC load | Late / over budget | Output underruns | Found |
  |---|---|---|---|---|
  | Capture soak, 20 min, 480 samples | 47 % (tests and builds beside it) | 0 / 0 of 120 001 | 0 | 0 frames lost or altered, 0 gaps, buffer 0 underruns / 0 overflows, 0 clicks or dropouts before and after the buffer and at the output |
  | Silent soak, 10 min, 480 samples | 37 % | 0 / 0 of 60 001 (longest 5.4 of 10 ms) | 0 | 0 clicks, 0 dropouts, 6 DC steps on explosions |
  | Silent soak, 5 min, 128 samples | 33 % | 0 / 0 of 112 504 (longest 2.35 of 2.67 ms) | 0 | 1 click and 4 DC steps on an explosion over full scale |

  All 11 detections came back at the same frame when the sessions were replayed without a device, so they are the processing's own (the 7.1 fold's instant headroom, your open E28a decision, and explosions that read as DC steps), not dropouts.
- **The capture buffer (docs/11 E42b):** the 20 ms target kept 10.06 to 20.08 ms in the 20 minutes. That margin comes from the shared clock. A one-hour simulation of the same buffer with two clocks 5 to 100 ppm apart leaves 0 to 0.3 ms in 26 of 28 runs, and 2 of the 28 had one underrun. So at 480 samples there is nothing to save, and the two-clock run may show that about 1 ms more is needed; the target is unchanged. At 128 samples (12.75 ms) 4 ms are left, so 2 to 3 ms could be saved there.
- **The remaining click (user-music 107.79 s, -43.95 dBFS):** explained, not changed. It is Boost's loudness maximizer, driven 13 dB in the Voice Chat preset: its limiter goes from a level gain to falling 0.2 dB per sample within two samples, on a steep part of the wave, and takes 5.4 dB off in 1 ms. That corner reads 0.4 dB over the detector's threshold. It is the class you accepted on 2026-10-06 (Boost's own ticks at full drive). The smooth take-over that the bypass reference's limiter already has removes it, but it moves 11 of 5287 render values by 0.01 dB in 4 of 160 renders (Club Loud, Bass Head, Punchy Pop, Voice Chat). It is no clear win either: over the six 5-minute stress rows the clicks go from 35 to 30, but one row goes from 9 to 12. With the 32nd preset (Studio Reference) the automation draws other presets, so the 2-minute row now reads 0 clicks by itself.
- **Tests:** 13 core and 21 app cases (`tests/test_glitch_counters.cpp`, `tests/app/test_app_silent_device.cpp`, `test_app_underruns.cpp`, `test_app_capture_soak.cpp`). Seen to fail without the change: the zeros (2 cases), the buffer reading (1), the microphone kept out of the watchdog (1), the rule that frames must be missing (1). Strict render diff: 0 moved values in 160 renders.
- **Not checked:** the headset and its USB driver; two real clocks; exclusive mode; a real app such as Edge as the source; underruns at other sample rates than 48 kHz on a real device (S/PDIF offers no other; 44.1, 96 and 192 kHz are simulated).
- **You:**
  1. May the silent soak run on the headset (30 minutes, headset off your head the first time), and the capture soak with S/PDIF as the source and the headset as the silent output (1 hour)?
  2. Should the maximizer get the smooth take-over, at the cost of 0.01 dB in four presets?
- **CI:** run 51341441824 on `wip/studio2-soak` (c17e990): all 12 jobs green in its first attempt; the strict render diff on gcc reads 0 of 5287 values. Before it, 51323791219 stopped on a shadowed name in a new test (gcc), and 51333169935 on two app cases: one of S12's counted a lock that JUCE's device manager takes, and the preset preview case read freed memory since the 32nd preset (a test fault from batch 1, fixed here with the same line as on the other items' branches).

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

#### S17 · A calmer de-boom band (effort S to M)

Status (2026-12-26, local, Windows, MSVC 19.51; not reviewed, not on CI): built; every numeric target is met except Synthwave's chords, 0.1 dB short. Not heard yet. **Combined with S18 that one is met too (-61.4 dB); a soft kick over a chord is not (build state of batch 3, above).**

- **Why it rode:** the partials of a dense chord beat. In the de-boom band (120 Hz) a -18 dBFS chord moves between about -19.5 and -12 dBFS, 5 to 30 times a second, right across the threshold of -14 dBFS, and the band's 10 / 150 ms times follow it (-0.13 to -1.25 dB). Threshold and ratio are not at fault, slower times would let a real boom through for longer, and S11's peak hold reaches only -36.4 dB, because a chord's crests differ by more than it allows.
- **Built:** while the level stays within +5 / -7.5 dB of its own mean, the band applies the mean of the gain it would have applied, so the average cut stays. A kick, a new or ending note, a booming syllable or a changed setting is followed as before, to the bit when hits follow each other. Design: [03 §3.3](03-dsp-design.md#33-algorithm--maths), *Steady gain*; `core/include/flub/dsp/SteadyGain.h`.
- **The other bands have the same cause and get the same fix, in Music only:** de-harsh (3.5 kHz) and the de-essers (Vocal, Crystal Clarity, Earbuds, Rock & Metal and others) ride on bright chords and leads (alone -39.6 to -42.7 dB; about 30 dB better on a chord, 2 to 6 dB on a lead, whose beats are slow and deep). **Gaming is bit-identical** (0 of its values moved): its bands follow events on purpose. One of them does ride on music in a game (below).
- **Dense chords at -18 dBFS** (target -45 dB):

  | Preset | Before | After | Without the dynamic EQ |
  |---|---|---|---|
  | (the de-boom band alone) | -34.9 | **-59.1** | |
  | Flubsound Signature | -35.1 | **-49.1** | -49.4 |
  | Synthwave | -36.1 | **-44.9** | -43.9 |
  | Electronic & Ambient | -35.9 | **-47.4** | -46.5 |
  | Wide Stage | -35.3 | **-50.0** | -50.6 |
  | R&B & Vocal | -35.7 | **-46.4** | -46.5 |

  Synthwave's rest is the bass protection's (-47.8 dB without both); its case stayed a `KNOWN_GAP` at -44.9 dB until S18 joined it. The 50 + 63 Hz interval at -6 dBFS gains too: Signature -50.2 → -60.2, Synthwave -48.2 → -51.2, R&B -51.2 → -58.0, Wide Stage -53.4 → -101.5 dB. Also at -18 dBFS: Rock & Metal -34.4 → -51.1, Acoustic -39.3 → -52.7, Punchy Pop -32.2 → -42.8, Crystal Clarity -34.3 → -43.4, Bluetooth -35.0 → -43.1 dB. Over 23 presets no settled row is more than 0.3 dB worse.
- **Its real job** (the band at Boost 35 and 100 %, before → after): a bass line on a 120 Hz resonance -1.37 → -1.37 and -2.74 → -2.78 dB on average, a booming voice unchanged, 808s at most 0.17 dB more. A new boom over a chord is caught at most 2.2 ms later (29.6 → 31.8 ms), over a quieter one at the same time. Ten minutes of beats: no creep (-0.833 dB in every minute).
- **Kicks:** alone bit-identical at 90 to 175 BPM. Over a -18 dBFS chord the first 10 ms gain 0.03 to 0.06 dB on average (single kicks up to 0.35 dB, because the band no longer happens to be at a crest or a dip), the body 0.01 dB at most, for kicks of -6 dBFS peak or more. A kick no louder than the chord's own beats is averaged in with them: at -8 dBFS its body keeps 0.18 dB more at Boost 35 % and 0.42 dB at Boost 100 % (found on the combined tree, a `KNOWN_GAP`).
- **What it costs:** at Boost 100 the resonant bass line's loudest notes are cut 0.4 dB less than before (weighted by energy -3.28 → -2.86 dB). Punchy Pop on a hot master limits a little more often (over 1 dB 51.5 → 53.1 % of the time, same loudness). About 1 ns per band and stereo sample more (one band 19.8 → 20.9, three 67.0 → 69.7 ns, the PC busy). Two readings taken while a leveller still moves (100 Hz THD+N in the first seconds) are 1.4 and 1.1 dB worse, in Late Night (-33.7 → -32.3) and Podcast & Voice (-30.8 → -29.7); their settled rows do not move. In Podcast an 8 kHz tone dips 1.02 instead of 0.73 dB under kicks.
- **Limits:** a sound whose beats are deep and slower than about 5 a second (one bass note of three detuned saws) is followed as before; pink noise keeps a quarter of its movement.
- **Preset sound** (strict render diff, re-recorded once): 81 of 5287 values in 16 presets move, the largest 0.04 dB (Voice Chat at 8 kHz, 7.1); loudness and balance at most 0.02 dB elsewhere, no gaming preset at all. The two-minute soak finds the same 15 clicks before and after.
- **Tests:** `tests/test_steady_gain.cpp` (19 cases, one of them the soft-kick `KNOWN_GAP` added on the combined tree) and the S06 / S17 cases in `tests/test_steady_quality.cpp`. Seen to fail without the change: the chord, noise, interval, de-esser, sample-rate and Music / Gaming cases and the preset rows; and, with a first version that averaged too early, the single note's settling. Two pinned readings of docs/11 E07 / E11 are re-based, their limits unchanged. Synthetic signals only. Locally flub_tests 1394 / 1394 and flub_app_tests 554 / 554 (one frame-time limit of the brain view fails now and then while the PC is fully loaded; not touched here).
- **You:** (a) Competitive FPS, Battle Royale, 7.1 Headphone Surround, Horror & Detail and Night Mode tame loud low end with a 90 Hz shelf that rides on music in a game the same way (in a model, alone: -30.5 dB at -24 dBFS, Night Mode -33 dB): the same fix there, once you have heard this one? (b) Listen on a held chord with bass under it ([12 §12](12-feature-guide.md#12-by-ear-checklist) row 75).

- **What:** make the dynamic EQ's 120 Hz de-boom band hold one gain on steady sound while it still tames real boom.
- **Why:** it was the largest single leftover after S05, S06 and S11 on your kind of music.
- **Changes preset sound:** yes, on dense sustained sound; the gaming presets no.

#### S18 · Steadier pads and bass chords (effort M)

Status (2026-12-26, local, Windows, MSVC 19.51): done in software; not heard yet. Both leftovers named after batch 2 are gone from Clarity and from the bass stage. What remains on some phase sets belongs to the dynamic EQ (S17), the limiter and S06's onset gate. It runs in Music only: the gaming presets do not change in any digit.

- **Built:**
  - *Clarity* (docs/03 §5.3.8). Most of the pad's by-products came from the air exciter (alone -48 dB): on a chord its shaper mostly makes products between the partials. It now fades out, per channel, where the sound's own highs are 12 to 20 dB louder than what it would add. The de-mud and presence gains rode on the pad's beats (-60 to -68 dB); they now stand still while they only ripple (by up to 0.6 dB in all), and follow anything larger to the bit.
  - *Bass protection* (`core/include/flub/dsp/ChordHold.h`, docs/03 §4.3.3). S11's hold needs the same peak twice, which a dense chord never gives. When for 1.2 s the low end's power stayed within 1.25 dB, it kept beating and no hit came, the withdrawal is now held at the loudest beat. It is never shallower than before.
- **Before → after** (worst of left and right; the rows' own phases, then the range over eight other phase sets):

  | | The row | Eight phase sets, whole chain | without the named other stage |
  |---|---|---|---|
  | Signature, wide pad | -48.3 → **-64.5 dB** | -42.0 … -49.2 → -44.4 … -65.4 (6 of 8 at -60) | without the dynamic EQ -62.8 or lower |
  | Synthwave, wide pad | -45.9 → **-76.5 dB** | -41.4 … -46.6 → -43.2 … -77.1 (7 of 8 at -60) | without the dynamic EQ -69.7 or lower |
  | Synthwave, chords -12 dBFS | -36.8 → **-60.6 dB** | -22.1 … -39.8 → -36.8 … -56.5 (7 of 8 at -45) | without the limiter -46.8 or lower |
  | Electronic & Ambient, chords -12 dBFS | -36.8 → **-57.2 dB** | -22.7 … -40.7 → -38.5 … -52.7 (7 of 8 at -45) | without the limiter -44.9 or lower |

  The stages alone, nine phase sets: Clarity on the pad -47.8 (Signature) / -45.9 (Synthwave) → -84.2 / -79.7 dB or lower; Synthwave's shelf on the chord -25 … -57 → -101 dB or lower (its whole bass stage -79.8 or lower).
- **Together with S17** (build state of batch 3, above): the pads reach -57.6 dB or lower in Signature and -60.1 in Synthwave over the eight phase sets, the chords at -18 dBFS -57.0 / -61.4 dB on the row.
- **Not met in place (this item alone):** the pad in phase sets 5 and 8 of Signature (-44.4, -59.5) and 5 of Synthwave (-43.2) is the dynamic EQ's; the chord in set 6 is the limiter's, which has to catch its crests; chords at -18 dBFS stay at -35.3 / -36.7 dB (S17).
- **No steady row of the 32 presets is worse by more than 0.33 dB** (Synthwave's 997 Hz tone 1.5 s after a cold start, -76.2 → -75.9; every other one within 0.3). Signature at 997 Hz settles to -134 instead of -107 dB, for the same reason. The older `MTND` row reads the 2nd second of a sound, where the chord hold makes its one move: better in 13 presets, worse in three (Orchestral -51.4 → -44.1, Punchy Pop -41.5 → -38.8, R&B -35.7 → -34.2 dB).
- **Kept:** kicks alone, over chords (12 to 24 dB down) and over a sustained 55 Hz note at 60 to 175 a minute: 0.000 dB from the bass stage. Clarity's lift: within 0.05 dB on hats, plucks, consonants and kicks over a pad; over 36 other hit signals within 0.07 dB full band and 0.23 dB over 7 kHz in the first 10 ms (a saw sequence through Signature). The boost comes back at most 80 ms later after a chord.
- **Loud masters** (limiter share over 1 dB, peak): at -9 LUFS Signature 28.49 → 28.56 %, Synthwave 33.40 → 33.44, Electronic 31.00 → 31.07, Bass Head 20.87 → 20.93, Club Loud 79.69 → 79.71; on held 8 s chords at -9 LUFS Synthwave 3.57 → 3.43, Electronic 1.30 → 1.20. Peaks -1.05 dBTP throughout.
- **Presets moved** (baseline re-recorded once, MSVC): all music and device presets but Studio Reference, 104 of 160 renders, 129 of 5568 values by more than 0.02. The highs move by at most 0.05 dB in octave bands (up to 0.29 dB in one third octave, Crystal Clarity at 8 kHz: *Tone, in finer bands* above). Bass and loudness move by at most 0.10 dB, on the 7.1 programme (Punchy Pop, 31 to 125 Hz); elsewhere by 0.04 dB. Two values move by 0.31 dB: Punchy Pop's distortion readings on kicks, at -122 and -132 dB.
- **Protection Normal** on steady pink: Signature keeps 100 / 89 / 89 % after 12 / 30 / 60 s (was 84 / 75 / 67; S10's target 80). By a hair: the peak-to-loudness ratio still sits on the budget's set point.
- **Limits:** chords shorter than about 1.5 s, chords under kicks, beats slower than 3 a second and wide reeses are followed as before; Split-Band Protection keeps S11's hold only. On a dark pad (low-passed at 4 kHz) the exciter stays: Signature -53 → -68, Synthwave -51 → -55 dB. While a pad sounds, the bells' gains depend a little on what played before it (two outputs -54 dB apart or lower; docs/03 §5.3.8).
- **CPU** (ns per stereo sample, least of 24 alternating runs, two sessions on a busy PC): Signature's Clarity on a groove 247 → 258 and 206 → 210, on a pad 211 → 231 and 195 → 192; the bass stage within 1 ns.
- **Tests:** `tests/test_steady_sustain.cpp` (22 cases) and 15 cases in `test_steady_quality.cpp`; the two pad `KNOWN_GAP`s are closed, `S18.synthwave.chords12` and `S18.electronic.chords12` are new targets. The pad and chord cases print the old path beside the new one.
- **Listen:** docs/12 §12 row 76.

- **What:** a held pad or a held low chord is boosted and brightened by a steady amount, instead of one that follows the beats inside the sound.
- **Numbers:** the pad at -60 dB or lower on Signature and Synthwave over eight phase sets; chords at -12 dBFS at -45 dB or lower on Synthwave and Electronic & Ambient, without more limiting.
- **Changes preset sound:** yes, by hundredths of a dB in octave bands on ordinary music, 0.1 to 0.3 dB in the third octaves at 6.3 and 8 kHz.
- **You:** listen to pads and held bass chords in Synthwave.
- **Verified by:** the steady rows, the hit cases and the render diff.

### D. Pro features

#### S13 · A "Studio Monitors" mode for music (effort L, built in steps M + M + L)

Status (2026-12-26, local, Windows, MSVC 19.51): built as an opt-in, off by default, in no factory preset; it still waits for your yes (question 5). flub_tests 1403 / 1403, flub_app_tests 559 / 559. No preset render moved (strict render diff: all 160 equal). **Not heard**, not seen on the owner's screen, not reviewed.

- **Built:** *Stereo & Space* › *Monitors* (switch) and *Room* (0-100 %, 50): two speakers at ±30° on the virtualiser's own head model, a centre EQ ahead of them, six early reflections per speaker and a diffuse tail. No measured data, nothing downloaded. Design: [03 §7.10](03-dsp-design.md#710-studio-monitors-docs13-s13); by ear: [12](12-feature-guide.md#studio-monitors-stereo--space-card-headphones-only), demo pair `studio-monitors` (64 → 65 pairs).
- **The lock:** it plays only on an output you marked with *Settings › Audio › This output is headphones*. The answer belongs to that endpoint, and every device start takes it back until the output is known again. Never together with crossfeed, the virtualiser, a game's own HRTF or Gaming mode; the card and the Boost panel say why it waits.
- **Compromise for the centre:** the hollow of a centred voice goes from -7.3 to -2.2 dB (Room 0), not to 0: a full inverse would colour everything that is not in the centre.

| Target | Reached |
|---|---|
| On vs off within 0.3 LU | pink ≤ 0.24, three programmes ≤ 0.25 at every Room (≤ 0.17 at 50 %); through a preset on a loud master up to **+0.39**, because the limiter works less |
| Reflections ≥ 10 dB down in 15 ms | -12.0 … -18.5 dB; the last one arrives at 14.8 / 15.3 ms (left / right speaker) |
| RT60 0.2-0.4 s | 0.33-0.22 s, 125 Hz-8 kHz |
| No ring, no flutter | autocorrelation ≤ 0.11 (noise 0.05), highest line 11.4 dB (noise 9.4), density as noise by 60 ms |
| ITD 0.25-0.3 ms, ILD rising | 0.267 ms; 2.1 dB (250 Hz) … 13.3 dB (8 kHz) |
| Limiter ≤ 0.5 dB more work | mean 0.06 … 0.51 dB less, deepest at most +0.02 dB, Signature and Club Loud on masters of -8.7 … -10.4 LUFS |
| Zero latency; < 2 % of a core | 0 samples; 0.33-0.40 % at 48 kHz (69-84 ns per sample), nothing when off |

- **Largest tone change against off** (third octaves): centre -2.2 / -1.2 / +1.7 dB at Room 0 / 50 / 100 % (1.25-1.6 kHz), a wide source -2.6 / -2.8 / -3.5 dB at 32 Hz.
- **The headset correction is left alone.** The plan was to switch its target, but a ParametricEQ file does not say which target it was made for; the Correction page says so while both play.
- **Found on the way:** at protection Normal the governor read the room as distortion and fell from 1.000 to 0.300; it now reads around the speakers.
- **Limits:** a general head, so the front may feel close to or inside your head; one Windows output that serves both a jack and speakers cannot be told apart; the plug-in cannot know its output, so the setting does nothing there.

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

Status (2026-12-23, local, Windows; CI 51357272511: 11 of 12 jobs green, the macOS app job not run on the final code): built except live matching. MSVC 19.51: flub_tests 1274 / 1274, flub_app_tests 507 / 507; no preset render moved (strict render diff: all 160 renders equal). Not tried on real music, not heard and not seen on the owner's screen; self-checked, no independent review.

- **Built:** right-click A or B › *Blind test (A/B/X)…*. *Record and start* records 10 / 15 / 20 s of the strip's own input, renders both banks from it on a worker, matches them and plays them in the strip's place; the other strips play on and the live sound comes back at the end ([06 §6.1b](06-gui.md#61b-abxpanel--the-blind-abx-test), [12](12-feature-guide.md#blind-abx)). Trials 10 / 16 / 20 / 25 (default 16), the test's power in plain words, a result sentence that does not call a miss a proof, every run saved in the *Listening* folder next to the settings, *Copy result*. Second tab: two to six presets rated blind against each other and against a hidden bypass, 0-100.
- **Match:** the two sides agree within 0.01 LU on the loop's own measure (target 0.1). Heard over ten turns: at most 0.003 LU apart on 15 s loops (Signature Boost 0 / 100, 7.60 LU apart before; Late Night / Club Loud on quiet music, 2.41; Competitive FPS / Night Mode on the 7.1 scene, 4.44). Only the louder side is turned down. The old test's match was an estimate, within 1 LU.
- **The tell is gone:** every press runs the same 5 ms dip, sample for sample, from A to an X that is A as well as to one that is B, at every block size. Before, pressing X while the hidden bank played changed nothing.
- **Power, computed** (one-sided 5 % level, a listener who is right 70 % of the time): 15 % at 10 trials (9 needed), 45 % at 16 (12), 42 % at 20 (15), 51 % at 25 (18). 20 is weaker than 16 because its threshold is stricter; the panel shows it. Answers that ignore the sound: 49.8-50.3 % right over 64 000 trials, 3.7-4.3 % of tests passed (3.84 % expected).
- **Nothing else moves:** afterwards the strip is what it would have been, bit for bit; another strip beside the loop is off by at most 1.5e-8 (44.1 / 48 / 96 kHz, blocks of 64 / 480 / 4096, stereo and 7.1). No allocation or lock on the audio thread.
- **Order with the other comparisons:** opening it ends a module listen, a Δ and a preset preview; while the loops play the strip's comparison trims are held and come back before the live sound. Another preset, an engine rebuild, a device restart, a hidden or minimised window, silence or a stalled device end it, with the reason shown.
- **Cost:** the loop's playback adds under 1 ns per sample (engine 1231 ns with a test, 1231 without, Signature at Boost 0); the strip's CPU is not doubled, because both sides are rendered beforehand: 1.8-2.6 s on one worker thread for two 15 s sides, about 1 s more per rated preset. Memory for 15 s at 48 kHz: 5.8 MB recording (23 MB on 7.1), then 5.8 MB per side. Closed: one atomic read per strip and block.
- **Tests:** `tests/test_loop_player.cpp` (10 cases), `tests/app/test_app_blind_test.cpp` (31); they replace the three E37 cases of the old test. Checked by breaking the code on purpose: a skipped press on the playing side, no match, no blend at the seam, trims not held, a preset switch ignored and no interrupt on a device stop each fail their cases. Two bugs were found by the tests while building: the match ignored the seam (0.14 LU off over three turns of a 2 s loop), and seeds that follow each other gave the rating nearly the same order. The macOS app job found a third: the reason shown when a test ends depended on which notice came first (a rebuilt engine could be called a device restart, and the other way round).
- **Not built:** live matching of both sides at once for the preset preview and the module ear (they keep their estimate and its refinement). It would need a second live chain in the preview and shares S02's input tap; it is a change of its own.
- **The loop is the strip:** at the default protection (Off) a side differs from the live strip with the same settings by -109 dB or less on a 10 s loop (Signature at Boost 50 and 100 with a personal profile; re-measured with S05, S06 and S11 in). At Normal and Strict the protection loop learns anew during the 10 s run-in and goes on for up to a minute, the same for every side, so a side is only near the live strip: -18 to -41 dB on 10 and 20 s loops (the -29 to -61 dB given here before were read on a 2 s loop). Handing the live strip's protection state to the sides would close that; not built. The unprocessed side is the recording within 3e-8.
- **Limits:** the loops hold the strip's processing; what comes after it plays live. A loop with a hard cut in it repeats the cut. The mixer's replacement is stereo, after the strip's fold.
- **CI:** run 51357272511 (4fbe0b4, the final code): 11 of 12 jobs green; the macOS app job was dropped five times because GitHub had no runner for it, so the fix of the end reason is **not confirmed on macOS** (both orders are tested on Windows and Linux). The run before it, 51331637798, did reach macOS: the app built there and 504 of 505 cases passed, all but the end reason. Its first sanitizer attempt failed in `WakeEvent wakes its waiter ...` (the neural worker's wake-up of 2026-10-08, not this item: a 1 s wait returned after under 1 ms and was counted as a timeout) and passed when run again on the same code.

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

Status (2026-12-09, local, Windows): (a)-(c) done, (d) done except the jitter-sized capture buffer (E42b), which is left as it is. MSVC 19.51. Not yet seen or heard on the owner's screen; no factory render moved (strict render diff 0 of 155 renders moved). Self-checked on 2026-12-10 in place of the independent review (the owner paused the work before it): one fix, the MASTER meter's Reset (a), and the docs corrected.
- **(a) MASTER meter** (`flub::MasterMeter`, `ui/MasterMeterPanel.*`; docs/06 §6.7.1, docs/12 §8): M / S / I, true peak, LRA and PLR of the device buffer, read in the device callback after the strip gains, the A/B trim, the correction, the master limiter and the hearing guard; Reset taken at the next block; a same-rate restart keeps the measurement. Bottom right under the right column, in the output history's row (the history narrows from 1256 to 994 px at 1280 × 820; nothing else moves; both left out under 700 px). Measured: two bypassed strips of noise (S −20.04 / −18.64 LUFS) read −16.274 LUFS on MASTER against their power sum −16.273; Music at −6 dB moves MASTER to −17.665 (predicted −17.661) and the strip's own meter not at all; through the device callback MASTER equals an independent BS.1770 meter on the device buffers (I −12.7283 / −12.7283 LUFS); a full-scale 1 kHz sine 12 dB over reads TP max −1.05 dBTP after the −1 dBTP master limiter, PLR 0.00 (−0.004). **Self-check fix (2026-12-10):** the first build's Reset also cleared the true-peak interpolator, which then rang on the step from 0 to the programme: a −1.5 dBFS sine read up to −0.42 dBTP after a reset (5 kHz: −0.62), and the limited sine above read −0.22 dBTP, PLR 0.82 (the first Status took that for the limiter's known overs). The interpolator now keeps its history, and its first 20 outputs after a reset (audio from before it) stay out of the new hold: −1.491 / −1.500 dBTP at 48 reset phases (`MasterMeter: a reset during a loud sine ...`, which fails on the first build with −0.420 / −0.621; the app case now checks −1.5 .. −0.9 dBTP and PLR 0 ± 0.05). Not fixed here: a strip's own TP hold (the LOUDNESS panel's reset, `ProcessingChain`'s `outTruePeak.reset()`) clears its interpolator the same way, older code outside this item, so a reset in a loud passage can hold that strip's TP (and with it its PLR) up to about 1 dB high until the next reset (the same mechanism, measured here on a model of it, not through the chain); fixed 2026-12-23 with S09 (c).
- **(b) Loudness panel:** PLR always shown (TP is dropped first when the row is narrow), LRA `~` and faint for the first 60 s (`LoudnessMeter::getMeasuredSeconds`, `isRangeProvisional`). The max momentary and short-term are taken on a 10 ms hop grid (gating and LRA keep the 100 ms sub-blocks). A 400 ms −23 dBFS burst: before, as low as −23.573 LUFS at a 50 ms offset (every offset from 10 to 90 ms outside ±0.1 LU); after, within 0.048 LU at every offset; a 3 s burst's max short-term 0.066 → 0.007 LU. New Tech 3341 cases 10, 11, 13 and 14 at 13 offsets (13 and 14 fail on the old grid, 10 and 11 pass on both); Tech 3341 1-6 and 3342 unchanged. `flubsound-cli analyze` (the same meter): −22.99 LUFS max momentary at offsets 0 / 30 / 50 / 70 ms (old meter on the same stimulus: −22.99 / −23.33 / −23.57 / −23.33). Cost: LoudnessMeter 5.3-5.5 → 5.9-6.0 ns per stereo sample (cl /O2, best of 7 × 120 s of noise), about 0.003 % of a core per strip at 48 kHz; the MASTER meter adds 60 ns per stereo sample, 0.29 % of a core.
- **(c) SIGNAL PATH** in Settings › Audio (`ui/SignalPathPanel.*`, `platform::AudioEndpoints::querySignalPath*`; read only, nothing is changed): per endpoint the Windows mix format, the device format, whether Windows resamples, effects (none / switched off / allowed) and spatial sound; Exclusive and ASIO say Windows is not on the path; macOS / Linux *Not available*. Tested with fake endpoints; read once on the owner's PC (`FLUB_TEST_REAL_ENDPOINTS=1`, 6 endpoints in 10 ms): every output mixes at 48 kHz 32-bit float stereo (Stealth device format 48 kHz 24-bit, S/PDIF and the three NVIDIA HDMI outputs 48 kHz 16-bit), so with Flubsound at 48 kHz **Windows does not resample**; *Microsoft Audio Home Theater Effects* is installed and **allowed** on all five outputs (Audio enhancements not switched off); spatial sound **off** on all; the Stealth microphone (48 kHz 16-bit mono device, float stereo mix) lists no effect classes. Not checked: *Spatial sound: ON* and *switched off* on a real endpoint (changing Windows settings was not allowed), the microphone's VocaEffectPack (registered outside the effect class list, not seen), and whether per-app capture takes the app before or after the endpoint effects.
- **(d) Latency per path** (`LatencyInfo::paths`, `readoutMs`; header tooltip and Settings › Processing): each source that feeds a strip has its own path; the unused headset microphone is on no path. Windows' shared buffer beyond the reported period is estimated as 1.2 periods for the shared *Windows Audio* types (`estimateOsBufferMs`). Edge on the Music strip to the Stealth at 48 kHz / 480: header **~46.0 → ~48.0 ms** = capture buffer 20.6 + engine 5.4 + device out 10.0 + Windows' buffer ~12.0 (before: + 10.0 of the unused microphone, without Windows' buffer). **E42b not done:** sizing the capture buffer from measured jitter needs a capture soak on S/PDIF with 0 discontinuities first; no capture soak exists (R1.5 plays generated programme, no capture), so the FIFO target is unchanged and the 2-4 ms are not taken. **Superseded by [11 E42e](11-enhancement-report.md#e42) (2026-12-25):** the output and the capture buffer are both shorter, and the readout now includes how late Windows hands an app's sound over (about 39 ms) and what really waits in the output (32 ms when it is kept full, not 22): the 48.0 ms were about 90. Not checked then: whether *Windows Audio (Low Latency Mode)* at a period under 480 frames also holds 2.2 periods (the 1056 frames were read at 480; the S/PDIF output allows 128). Settings › Processing's latency block has one line per path, so the capture list under it moves down a line when an app's capture starts (that list changes at the same moment).
- **Tests:** `tests/test_master_meter.cpp` (7), `tests/test_loudness_meter.cpp` (+5: Tech 3341 cases 10, 11, 13, 14, the measured seconds), `tests/app/test_app_master_meter.cpp` (12); `tests/app/test_app_overload.cpp`'s header case now expects the longest path (38.8 instead of the sum 40.0 ms). Full ctest (MSVC): flub_tests 1181 / 1181, flub_app_tests 452 / 452; every new case under 0.7 s alone. After the self-check fix (2026-12-10): flub_tests 1182 / 1182, flub_app_tests 452 / 452, full ctest passes, every new or changed case 0.02-0.61 s alone, strict render diff 0 of 155 renders moved. A first full run also failed the untouched E55 Tournament case once (its foreground-query count; 5 of 5 alone and the next full run passed).
- **CI** on `wip/studio-meters`, with a temporary commit that ran the macOS legs on macos-15 (GitHub no longer starts macos-14 jobs, also on the base branch's run 48473858760; reverted afterwards, the runner change is the owner's call): run 48526283093 (fe0d033) all 12 jobs green; run 48575255933 (the self-check fix 5572397) all 12 green in attempt 2. In attempt 1 its Windows app job passed the app tests, and its pluginval step stopped before validating (`unzip: command not found` on that runner; the same step ran on another runner 13 minutes earlier). The first run, 48524236594 (fe0d033 alone), was cancelled: its macos-14 leg never started, and the next push cancelled the rest. The last commit (the revert and this line) was pushed without a CI run (`[skip ci]`): its code is that of 5572397, and only the two runner lines of `.github/workflows/ci.yml` differ.

- **What:**
  - **A MASTER meter:** integrated, short-term and momentary loudness, true peak and LRA of what actually leaves for the headset.
  - **Loudness panel:** peak-to-loudness ratio always shown; LRA marked "provisional" for the first 60 s; max momentary measured in finer steps (every 10 ms).
  - **A "Signal path" block in Settings › Audio:** each endpoint's format, whether Windows resamples, and whether endpoint effects are on.
  - **Latency:** a readout per path that leaves out the unused headset mic, and a capture buffer sized from the measured timing jitter (saves 2-4 ms).
- **Numbers:**
  - No loudness or true-peak meter shows the final mix. The hearing guard does measure the A-weighted level after the limiter, but only once a headset sensitivity is set.
  - The app's loudness panel reads before the strip gain, the comparison trim, the correction and the master limiter.
  - The latency readout adds 10 ms of mic input that the capture path never uses.
  - The Edge-to-headset path is already about 48 ms before the radio link: capture buffer 20.6 + engine 5.4 + device 10 + about 12 ms of Windows' buffer. "Under 40 ms" is therefore not reachable on this headset; a measured figure is the realistic target. (Corrected 2026-12-25, [11 E42e](11-enhancement-report.md#e42): it was about 90 ms; it is now about 70, and about 30 before the radio link when the app has a silent output device to itself.)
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
   - Do you want a "two speakers in a control room" mode for music? (Built 2026-12-26 without measured data, off by default: S13.)
   - May we download a licence-clean measured-room dataset (the WDR control rooms, CC BY 4.0, or SADIE II, Apache 2.0) to evaluate it later?
6. **Real-device checks:**
   - May we run a silent 30-minute soak on the Stealth endpoint (headset off your head the first time) and a 1-hour capture soak while you are away?
   - During a game, does the Game strip show the "Virtualizer" chip?
