# Flubsound factory presets

This folder holds the factory preset library: 32 presets in three categories (20 Music, 9 Gaming, 3 Device). It has two parts:

| Folder | Contents |
|---|---|
| `factory/` | `<category>-<slug>.json` preset files, top level only (no sub-folders). The desktop app embeds them as BinaryData, `flubsound-cli` finds them at run time, and `cmake --install` copies them to `share/flubsound/presets/factory`. |
| `devices/device-profiles.json` | Headset and output-device profiles. They add device-aware advice and ceiling caps, and suggest presets by name (for example *Competitive FPS*, *Flubsound Signature* or *Bluetooth Headphones*). |

`tests/test_factory_presets.cpp` checks every file on every build. It confirms the metadata, that every key and choice label is known, that only non-default values are stored and that the ceilings are right. It also renders each preset through the full `ProcessingChain` and checks the output against its ceiling. Details are in the last section.

---

## How a preset works

A preset stores **base values** only. Two further layers are added on top of them in real time (`core/src/engine/MacroMap.cpp`):

* **Boost Intensity** is staged, so each part arrives at a different point:
  * clarity, width and detail come in first;
  * bass and impact come next;
  * maximizer drive and saturation come in last (drive starts at 30 %, saturation drive at 60 %; in Music mode the multiband glue joins from 40 %).
* **The five mode macros:**
  * Music mode: *Punch, Width, Clarity, Loudness, Warmth*.
  * Gaming mode: *Footsteps, Positional, Impact, Detail, Voice & Score*.
  * *Warmth* (Music) is a tone control: more body in the upper bass and low mids (a bell at 200 Hz, +3.5 dB on pink noise at 100 %; the sub-bass and the vocal range stay put) and a softer top (−2.5 dB at 10 kHz), with a gentle Tube colour (under 0.5 % distortion) and automatic level compensation, so turning it changes the tone, not the loudness (within 0.3 LU; docs/11 E14, `docs/03-dsp-design.md` §14.13). A preset that sets `warmth.tapeGrit` keeps the older Warmth instead: more tape drive (audible grit), a little bass boost and harmonic bass, and no tone tilt. *Lo-Fi Chill* and *Warm Vinyl* use it.
  * *Punch* (Music), *Footsteps* and *Detail* (Gaming) also sharpen the onsets above 4 kHz (the Clarity transient shaper's high band), and *Impact* is **event-keyed** (docs/11 E04 step 4, E20): it lifts the low end only on an onset (an explosion, a hit: up to +6 dB for 80–300 ms, with a burst of harmonics, never over `bass.protect` and governed) and gives the attack of the band below about 120 Hz, so a steady rumble stays where it was (within 0.5 dB) and the steps and other high-frequency onsets under an explosion's tail keep their lift. Before, *Impact* was a static +6 dB bass shelf and harmonics, which lifted quiet rumble more than the explosion. Every preset that uses *Punch*, *Footsteps*, *Impact* or *Detail* moved with this (Phase 3 batch 5; their `intent` blocks were re-measured): the music presets with Punch by −0.1 … −0.3 LU (their full-band shaper read more of a dense mix's small onsets than the bands do), the gaming presets by up to ±0.9 LU on the ambush programme, *Cinematic Adventure* and *Racing* by −2.2 / −0.9 dB in the 31.5 Hz band (Impact's static shelf).
  * Several macros also drive internal dynamic-EQ bands, such as the footstep cue enhancer (3.2 kHz and 260 Hz: it lifts what rises out of the ambience, not the ambience itself, steady sounds or the loudest events, and its 3.2 kHz band is off on 32 kHz-and-below Bluetooth hands-free links), the voice band, de-harsh and de-boom. Explosion anti-masking no longer follows *Footsteps* (docs/11 E20): the gaming presets that tame loud low end store it as dynamic-EQ user band 1 (`dyneq.0.*`, a −22 dBFS 3:1 low shelf at 90 Hz).

Every factory preset sets Boost and the macros to a sensible *starting point*, so the user can go further from there. Anything that adds loudness or drive through Boost or a macro (maximizer drive, saturation drive, bass boost, harmonic bass) is **governed**: the SafetyGovernor scales it back when the limiter or clipper is working too hard. For this reason the factory presets get their loudness from the governed controls (Boost, Loudness), not from a fixed `max.drive`.

The maximizer's 3-band **glue** only runs while it is *armed*: the preset sets `max.glue` above 0, or a macro that can raise it (Boost Intensity or Loudness, Music mode only) is above zero. A preset without glue and with those controls at zero keeps the splitter out of the signal path entirely.

**Latency profiles** (48 kHz, algorithmic, with the current modules). The profile is chosen in Settings and is application state, like Bypass: a preset never sets it, so loading or stepping presets never changes the latency or re-prepares the engine (docs/11 E40). The *Suggested latency* columns below list the profile each preset is made for: the one it names in its `"suggestedLatencyProfile"` label, or Balanced (the default) when it names none.

| Profile | Latency | What it enables |
|---|---|---|
| **Quality** | ~28 ms | Spectral noise gate in the chain, HQ oversampling, longest look-ahead. Still well inside lip-sync tolerance for video, but not for competitive play |
| **Balanced** | ~4 ms | Default. Safe for video lip-sync |
| **Low Latency** | ~2.1 ms | Short look-ahead and oversampling, for competitive play |

These are per-strip chain figures. The desktop app adds 1.4 ms for its master limiter after the strip sum (see `docs/01-architecture.md` §5). The spectral noise gate (used by *Podcast & Voice*) runs only in Quality; in the other profiles the rest of such a preset still applies.

**Fresh strips** (the desktop app, a strip with no saved state: [docs/11 E36](../docs/11-enhancement-report.md#e36)) start from a factory preset instead of the parameter defaults at Boost 0: *Flubsound Signature* on Music and System, *Voice Chat* on Chat, and on Game *First Run – Game*, which is *Competitive FPS* with Boost 20 % (shown as a modified *Competitive FPS*), below the 25 % where Boost switches the maximizer on. It lifts −50 / −60 dBFS pink beds by +0.50 / +0.48 LU and raises the step/bed contrast of the E59 burst scenes by +1.4 to +5.6 dB. None of them sets a latency profile, and saved strip state is never overwritten.

**Loudness policy** (the preset audit, owner request 2026-10-24, [docs/11 E14](../docs/11-enhancement-report.md#e14)). *Flubsound Signature* is the reference, and it does not change loudness: on the audit's programmes (a synthwave loop and a dense synth master at −30 / −21 / −14 LUFS) it plays −0.6 … +0.7 LU re its input. The presets that do not level (Music and Device) play within about ±1.5 LU of Signature on the same input (−1.4 … +1.4 LU on those programmes). *Club Loud* is the exception, because loudness is its job (+2.7 … +6.6 LU), and *Laptop Speakers* is judged above 150 Hz, all a laptop plays. The gaming presets lift a quiet bed by about 1 dB at most, so none wins a comparison through static make-up gain: on the render diff's −47 LUFS game bed every one of them reads +1.1 … +1.6 LU (`max.bedLift` 1 in the five with compressor make-up, [docs/11 E19](../docs/11-enhancement-report.md#e19)); *Night Mode Gaming*, a leveller, +4.8. That rule covers quiet beds. On combat scenes the beds of all five sit within 0.9 dB of Competitive FPS (median momentary loudness, on a −16 and a −30 LUFS combat scene and the render diff's ambush; 2.0–3.8 dB above it before), and their events (95th percentile) between −4.2 and +0.4 dB of it (before −1.1 … +2.0), because the budget also trims combat that stays clear of the ceiling (MOBA & Strategy on the ambush −4.2 dB; before −0.6). Integrated LUFS misleads on such scenes: a lower bed can drop out of the relative gate, so Cinematic Adventure on the −16 LUFS combat scene reads +2.6 LU *louder* although its bed went down 2.3 dB and its events did not move. The levellers aim at a fixed loudness, and their descriptions say so: the night presets (*Late Night Low Volume*, *Night Mode Gaming*) at about −24 LUFS, so they are louder than Signature only on sources quieter than that; the speech presets (*Podcast & Voice*, *Voice Chat*) at about −16 to −20 LUFS short-term, louder on quiet sources by design. A plain preset switch (the list, Next / Previous, a hotkey, the browser's *Load*) shows its level change under the preset name ([docs/13 S02](../docs/13-studio-grade-roadmap.md)) but is loudness-matched only with *Match loudness on preset switch* (Settings › Processing, off by default: a louder preset is turned down to the level before the switch, a quieter one is not raised), so judge by ear with that or the other matched paths: the browser's preview, the header's A / B or matched bypass.

---

## Music (Music mode)

| Preset | Intent | Key settings (base values) | Boost / macros | Suggested latency | Ceiling |
|---|---|---|---|---|---|
| **Flubsound Signature** | Balanced everyday default for any genre | Bass +1.5 dB @ 60 Hz (adaptive, protection −6 dBFS, so the sub weight holds on −14 LUFS streams), light tighten, de-mud 0.1, a touch of air, glue 0.15 | Boost 35 %, Punch 20, Width 15, Clarity 20 | Balanced | −1 dBTP |
| **Punchy Pop** | Radio-ready energy for pop / dance-pop | Bass +2 dB, tighten 0.2, −1 dB @ 250 Hz, glue 0.25 (no mono bass: its all-pass delayed the kick's low end behind Punch's onset lift) | Boost 40 %, Punch 35, Width 15, Clarity 20, Loudness 25 | Balanced | −1 dBTP |
| **Bass Head** | Deep, heavy but controlled low end (hip-hop, EDM) | Bass +6 dB @ 55 Hz, protection raised to −4 dBFS, harmonic bass 0.2 (cutoff 90 Hz), mono < 110 Hz, subsonic 20 Hz at 12 dB/oct, −1.5 dB @ 250 Hz, EQ out −1.5 dB, glue 0.3 | Boost 45 %, Punch 25, Loudness 15 | Balanced | −1 dBTP |
| **Warm Vinyl** | Analogue record-player colour | Tape saturation (drive 2 dB, mix 0.7; 8× with ADAA in Quality up to 48 kHz), +1 dB @ 220 Hz, −1.5 dB high shelf @ 9 kHz, mono bass < 150 Hz (vinyl cut), subsonic 20 Hz at 12 dB/oct, attack −1 dB, width 0.9, clipper 0.35; `warmth.tapeGrit` (Warmth adds tape drive) | Boost 25 %, Warmth 35 | Quality | −1 dBTP |
| **Crystal Clarity** | Maximum detail without harshness | De-mud 0.15 + −1 dB @ 280 Hz, dynamic presence @ 3 kHz, air 0.15, +1 dB shelf @ 12 kHz, **7 kHz de-esser** (dyn band 3) | Boost 30 %, Clarity 40 (adds the internal de-harsh band), Punch/Width 10 | Balanced | −1 dBTP |
| **Wide Stage** | Bigger, open stereo image | Width 1.15 above 220 Hz (nothing below is widened), space 0.2, stricter mono safety (min. correlation 0.15), air 0.1 | Boost 30 %, Width 40, Clarity 15, Punch 10 | Balanced | −1 dBTP |
| **Late Night Low Volume** | Quiet listening without losing detail | **About −24 LUFS from loud masters to −40 LUFS sources**, the night level of Night Mode Gaming ([11 E21](../docs/11-enhancement-report.md#e21); −20 LUFS until 2026-10-24): **Auto Level → −26 LUFS**, then a two-way compressor 10:1 @ −24 dB (2 ms / 700 ms, knee 10 dB, sidechain high-pass 65 Hz) + **upward 10:1 below −20 dB, up to 9 dB** (floor −70 dB), +8 dB make-up; fixed low-volume contour (it does not follow the volume setting): bass +3 dB @ 80 Hz (protection −8 dBFS), +1.5 dB shelf @ 10 kHz; presence 0.2 @ 2.5 kHz | Boost 20 % | Balanced | −1 dBTP |
| **Audiophile Subtle** | Almost transparent | Bass +0.8 dB @ 40 Hz, subsonic 10 Hz, air 0.06, crossfeed 0.15, dynamic EQ off, **limiter only** (no clipper, no drive; nothing for Quality's oversampling or longer look-ahead to improve, so Balanced: 4 ms instead of 29 ms) | none | Balanced | −1 dBTP |
| **Club Loud** | Loud and dense for parties / EDM | **−9 LUFS loudness cap** (AutoDrive only ever *reduces* drive), glue 0.4, **LF-first limiting** (`max.lfLimit` 1: the kick pumps the mix less, at some cost to its body), bass +3 dB (protection −8 dBFS), tighten 0.2, mono < 100 Hz, subsonic 20 Hz at 12 dB/oct | Boost 45 %, **Loudness 60** (≈ +6 dB governed drive), Punch 15, Width 10 | Balanced | −1 dBTP |
| **Podcast & Voice** | Clear, even speech | **Spectral gate** (−9 dB); low cut 80 Hz; −2 dB @ 250 Hz; **Auto Level → −22 LUFS**, then a two-way compressor 6:1 @ −18 dB (3 ms / 800 ms) + **upward 10:1 below −18 dB, up to 12 dB**, +11.8 dB makeup: every source levelled to about −16 to −20 LUFS, louder than the presets that do not level on quiet sources (speech at −35 and −12 LUFS ends 1.8 LU apart, [11 E21](../docs/11-enhancement-report.md#e21) / [E23](../docs/11-enhancement-report.md#e23)); de-esser 6.5 kHz; presence 0.3 @ 2.8 kHz; de-mud 0.35; width 0.8; bass engine off | Boost 20 %, Clarity 20 | Quality | −1 dBTP |
| **Lo-Fi Chill** | Relaxed, dusty tape character | Tape saturation (drive 3 dB, was 6, mix 0.6; with Warmth's tape drive the governor backs off far less on −14 LUFS masters: 86–98 % of the time before, 0–91 % now), high cut 10 kHz (12 dB/oct), low cut 35 Hz, +1 dB @ 500 Hz, attack −2 / sustain +1 dB, width 0.75, space 0.2, clipper 0.3; `warmth.tapeGrit` (Warmth adds tape drive) | Boost 25 %, Warmth 40 | Quality | −1 dBTP |
| **Voice Chat** | The Chat strip's default: even, intelligible voice chat (Discord, Teams, in-game voice) | Low cut 110 Hz; de-mud 0.3; presence 0.3 @ 2.8 kHz; de-esser 6.5 kHz; speech leveller: **Auto Level → −19 LUFS**, compressor 3:1 @ −30 dB (5 ms / 150 ms, +16 dB makeup) and upward 3:1 below −42 dB (up to +12 dB); bass engine off; **no loudness maximizing**: the maximizer is only its true-peak limiter (no drive, clipper share 0, no glue) | Boost 15 % (below the 25 % where Boost starts driving the maximizer) | Balanced | −1 dBTP |
| **Classical & Jazz Dynamic** | Full dynamic range for acoustic recordings | **No drive, no clipper, no compression**; slow limiter (250 ms); bass +1.2 dB @ 80 Hz; air 0.12; crossfeed 0.3 for hard-panned vintage jazz | none | Quality | −1 dBTP |
| **Rock & Metal** | Guitars and drums with bite, without mud or fizz | Low mids −1.5 dB @ 400 Hz (Q 0.9) and de-mud 0.25; +1.5 dB @ 1.8 kHz (guitar and vocal bite); **dynamic cut @ 5 kHz** (3 dB range, 2.5:1 above −30 dBFS: cymbal and distortion fizz); bass +1 dB @ 70 Hz, tighten 0.25; glue 0.2. No added loudness (Boost 30 % is where Boost's maximizer drive starts) | Boost 30 %, Punch 30, Clarity 10 | Balanced | −1 dBTP |
| **Orchestral & Film** | Full dynamic range for orchestral, film and game scores, on headphones | **No drive, no clipper, no glue, no compression, dynamic EQ off**; slow limiter (300 ms); bass +3 dB @ 40 Hz (timpani, low brass, bass drops); −1.5 dB @ 3 kHz (Q 0.7: massed strings and brass less edgy); air 0.1; space 0.1; **Meier crossfeed 0.25** | none | Quality | −1 dBTP |
| **Acoustic & Singer-Songwriter** | Body and detail for acoustic guitar, piano and voice | **Warmth 35 %** (the tone tilt: body at 200 Hz, a gentle Tube colour); +1 dB high shelf @ 10 kHz (keeps the strings' air against Warmth's softer top); presence 0.2 @ 2.8 kHz, air 0.15; de-esser @ 6.5 kHz (dyn band 3, above −20 dBFS); crossfeed 0.15; limiter release 150 ms | Boost 20 %, Punch 10, Warmth 35 | Balanced | −1 dBTP |
| **R&B & Vocal** | Smooth low end, warm body, a forward voice | Bass +3 dB @ 55 Hz (protection −6 dBFS); **Warmth 30 %**; +1 dB @ 2.5 kHz (Q 0.9, the voice); presence 0.15 @ 3 kHz, air 0.1, de-mud 0.1; de-esser @ 7 kHz (above −22 dBFS); glue 0.2 | Boost 30 %, Punch 15, Clarity 15, Warmth 30 | Balanced | −1 dBTP |
| **Electronic & Ambient** | Deep sub and a wide, spacious image | Bass +5 dB @ 50 Hz (protection −4 dBFS), subsonic 20 Hz at 12 dB/oct; width 1.15 above 250 Hz, space 0.2, stricter mono safety (min. correlation 0.15); air 0.12; glue 0.2 | Boost 30 %, Width 35, Punch 10 | Balanced | −1 dBTP |
| **Studio Reference** | A neutral headphone reference for judging music, as from a pair of studio monitors ([docs/13 S04](../docs/13-studio-grade-roadmap.md#s04--a-studio-reference-headphones-preset-effort-s)) | **Nothing added**: width exactly 1 (the width guard never acts), dynamic EQ, Bass Engine (and its subsonic), Clarity off, contour, saturation and compressor at their defaults (off), the virtualiser off (5.1 / 7.1 folded to stereo, so the crossfeed stays on); **Bs2b crossfeed 1.0** (a hard-left click 4.69 / 5.20 / 6.82 dB down in the far ear at 125 / 250 / 500 Hz, 0.27 ms late, as from speakers at ±30°); **an EQ that undoes the crossfeed's centre** (band 5 low shelf 476 Hz −2.73 dB Q 0.58, bells 1171 Hz +3.43 dB Q 0.86, 3043 Hz −1.59 dB Q 0.89, 4850 Hz +0.92 dB Q 2: the mono sum within ±0.32 dB from 20 Hz to 20 kHz instead of +2.7 / −2.9 dB; hard-panned parts get the EQ itself, up to −2.7 / +2.9 dB); **limiter only** (no clipper, no drive). Pink and music 0.0 in every band, 0.0 LU; within 0.8 LU of Signature on a synth loop at −30 … −9 LUFS (`tests/test_studio_reference.cpp`) | none | Balanced | −1 dBTP |
| **Synthwave** | Synth-led music (synthwave, retrowave, synth-pop, progressive house / electro): wide pads, forward leads, a tight kick | Bass +5.5 dB @ 55 Hz (protection −4 dBFS), subsonic 20 Hz at 12 dB/oct; **Warmth 30 %** (Tube); +2.5 dB @ 3 kHz (Q 1.2, leads and arpeggios), relative presence 0.2 @ 3 kHz, +1 dB high shelf @ 12 kHz, air 0.15; width 1.1 above 220 Hz, space 0.15, stricter mono safety (min. correlation 0.15); glue 0.15 | Boost 30 %, Width 30, Warmth 30, Punch 5 | Balanced | −1 dBTP |

## Gaming (Gaming mode)

| Preset | Intent | Key settings (base values) | Boost / macros (Footsteps · Positional · Impact · Detail · Voice) | Suggested latency | Ceiling |
|---|---|---|---|---|---|
| **Competitive FPS** | Tactical shooters: footsteps and direction first | **No broadband downward compression** (ratio 1:1, so the compressor only lifts), upward threshold −36 dB, 2 ms attack; −2 dB low shelf @ 100 Hz, subsonic 20 Hz at 12 dB/oct and a 4.8 dB dynamic anti-masking shelf @ 90 Hz; crossfeed 0 (forced in Gaming mode) | Boost 35 % · **80** · **55** · 10 · 30 · 20 | **Low Latency** | −1 dBTP |
| **Battle Royale** | Large maps, distant gunfire, squad comms | Gentle 1.5:1 @ −14 dB (3 ms / 180 ms, no make-up) tames close explosions; upward −42 dB; −1 dB low shelf @ 100 Hz and a 3.6 dB dynamic anti-masking shelf @ 90 Hz; subsonic 20 Hz at 12 dB/oct | Boost 35 % · **75** · 55 · 25 · 45 · 10 | **Low Latency** | −1 dBTP |
| **Cinematic Adventure** | Story / open-world / RPG: impact and score | Bass +2 dB @ 50 Hz, harmonics 0.1, width 1.2 above 200 Hz, space 0.15, virtualiser room 0.2, gentle compression 1.5:1 @ −12 dB (20 / 250 ms auto), maximizer glue 0.25, **bed-lift budget 1 dB** (`max.bedLift`) | Boost 45 % · 0 · 30 · **50** · 25 · **45** | Balanced | −1 dBTP |
| **Horror Detail** | Stealth and horror: the quietest sounds matter | Upward compression 2.5:1 below −38 dB (floor −70 dB, so noise is not lifted); light 1.3:1 @ −12 dB; drone lift +1.5 dB @ 45 Hz; 3 dB dynamic anti-masking shelf @ 90 Hz; **bed-lift budget 1 dB** | Boost 35 % · 50 · 40 · 15 · **60** · 30 | Balanced | −1 dBTP |
| **Racing** | Engine body, tyre cues, spotter | Bass +2 dB @ 60 Hz, harmonics 0.15 (cutoff 100 Hz), tighten 0.2, de-mud 0.2, presence @ 2.5 kHz, 1.8:1 @ −16 dB auto release, width 1.1, **bed-lift budget 1 dB** | Boost 40 % · 0 · 40 · 35 · 30 · 35 | Balanced | −1 dBTP |
| **MOBA & Strategy** | Voice and announcer clarity, fatigue-free sessions | Dynamic cut @ 4.5 kHz (piercing spell / UI sounds), −1 dB shelf @ 9 kHz, 1.8:1 @ −16 dB (200 ms auto), width 1.1, **bed-lift budget 1 dB** | Boost 30 % · 0 · 30 · 15 · 20 · **60** | Balanced | −1 dBTP |
| **7.1 Headphone Surround** | Game set to 7.1 → binaural virtualiser | Virtual speakers: sides 90°, rears 150° (clear side/back separation), room 0.22, LFE −4 dB; 1.5:1 @ −16 dB; 2.7 dB dynamic anti-masking shelf @ 90 Hz; **bed-lift budget 1 dB**. Width, space and crossfeed are locked by the binaural policy | Boost 30 % · 45 · 40 · 30 · 30 · 35 | Balanced | −1 dBTP |
| **Night Mode Gaming** | Late-night play at low volume | **Auto Level → −14 LUFS** ahead of 3:1 @ −18 dB (3 ms / 250 ms auto), no makeup, so a quiet scene is lifted by Auto Level's +6 dB at most; **Startle Guard 20 LU** (a sudden explosion or burst of fire held to 20 LU over the ambience before it); **upward 6 dB below −32 dB** (floor −62 dB); −3 dB low shelf @ 90 Hz and a 2.1 dB dynamic anti-masking shelf | **Boost 15 %** · 35 · 30 · 0 · 35 · 45 | Balanced | −1 dBTP |
| **Tournament Clean** | Leagues that restrict audio processing | **Every module off** except the true-peak limiter (limiter only, no clipper, no drive): it keeps digital peaks under −1 dBTP and is not hearing protection; virtualiser off (multichannel is downmixed) | none | **Low Latency** | −1 dBTP |

## Device (Music mode)

| Preset | Intent | Key settings (base values) | Boost / macros | Suggested latency | Ceiling |
|---|---|---|---|---|---|
| **Laptop Speakers** | Fuller, wider built-in laptop / tablet speakers | **Small-speaker mode**: harmonic bass 0.4, speaker limit (cutoff) 150 Hz, character 0.6, subsonic at the 20 Hz default; width 1.25 above 300 Hz; −1.5 dB @ 3.5 kHz; parallel compressor 1.6:1 @ −20 dB (mix 0.7, SC high-pass 150 Hz); glue 0.3 | Boost 40 %, Punch 15, Clarity 10, Loudness 35 | Balanced | −1 dBTP |
| **Earbuds** | In-ear and open earbuds | Bass +3 dB @ 60 Hz (protection −6 dBFS: it compensates for fit and seal), harmonics 0.12 (cutoff 70 Hz), tighten 0.15, **dynamic cut @ 6.5 kHz** (in-ear resonance), crossfeed 0.25, de-mud 0.15 | Boost 35 %, Punch 15 | Balanced | −1 dBTP |
| **Bluetooth Headphones** | Bluetooth A2DP headphones and earbuds | **Ceiling −2 dBTP** (the lossy codec overshoots), soft clipper (share 0.3, knee 0.7), air exciter kept low, −1 dB shelf @ 14 kHz, mono bass < 120 Hz, width 0.95, crossfeed 0.15, bass +2.5 dB @ 60 Hz | Boost 30 %, Punch 10 | Balanced | **−2 dBTP** |

### Engineering notes and deviations

* **Output protection, in every preset:**
  * The maximizer (true-peak limiter) stays on.
  * `output.gain` is never positive: it is applied *after* the limiter, and its range ends at 0 dB.
  * The ceiling is −1 dBTP, or −2 dBTP for Bluetooth. Device profiles may lower it further (−3 dBTP for hands-free).
* **Gaming compressor settings are always explicit.** In Gaming mode *Detail* switches the compressor on (Boost and *Footsteps* no longer do since docs/11 E19: a broadband upward compressor lifts the ambience with the cues). If only it switched it on and `comp.ratio` is left at its default, the engine runs it at 1:1 (upward only), so quiet sounds come up and gunfire and explosions are not compressed by it. In Gaming the upward floor follows the programme's background (docs/11 E19): quiet sounds that rise out of the ambience come up, the steady ambience itself does not. Every Gaming preset that engages the compressor still sets the ratio on purpose: *Competitive FPS* uses 1:1, the others a gentle 1.3:1 to 3:1 with their own threshold and makeup.
* **Bass protection is adaptive.** `bass.protect` caps the *predicted* low-frequency level, so the adaptive shelf gives way on bass-heavy masters instead of making the limiter pump. **A shelf that a preset's description promises must still hold on a −14 LUFS stream** (a loud master turned down by YouTube's or Spotify's normalisation, which is most listening). Before the preset audit (2026-10-24) it did not: on such a stream the protection took 2.3 of Signature's 2.75 dB, and all of Synthwave's, Electronic & Ambient's and R&B & Vocal's sub lift, so they also got up to about 1.4 dB brighter in the top octaves as the level rose. Values: Bass Head, Electronic & Ambient and Synthwave −4; Earbuds, Flubsound Signature and R&B & Vocal −6; Club Loud, Bluetooth and Late Night −8; the default −12 dBFS elsewhere, where the boost is a trace or a matter of taste. **Orchestral & Film is the open exception:** it promises about +1.5 dB below 60 Hz and keeps −12, so on a dense −14 LUFS synth stream (standing in for a modern score's sub drops) 31.5 Hz reads +0.65 dB instead of +1.6 dB; −6 would bring +1.3 dB at almost no cost on hot masters, but it also moves the protection's knee distortion (below) to that level (a pink multitone at −14 dBFS RMS −61.8 → −27.3 dB), which a preset whose point is transparency should not take before the protection's gain is smoother: an owner question ([docs/11 E14](../docs/11-enhancement-report.md#e14)). A full-scale −9 LUFS master is still protected, at the cost of more limiting (a dense synth master through Signature: mean limiter gain reduction −0.97 → −1.14 dB; THD+N, the maximizer's residual, unchanged). **The cost that THD+N does not show:** where the protection only partly holds the shelf back (its knee), its gain follows the bass and modulates it, and the knee moves with the value. Lowering −12 to −6 moves it from a pink multitone at about −18 dBFS RMS up to −14 / −13 dBFS RMS, the level of a −14 LUFS stream: Signature everything-but-the-tones at −14 dBFS RMS −29.9 → −25.0 dB (its worst −28.1 dB at −18 → −24.5 dB at −13), almost all of it below 100 Hz (above 300 Hz within 1.3 dB); the quality suite's bass two-tone IMD Signature −37.05 → −33.29, Synthwave −43.1 → −34.0, Electronic & Ambient −41.7 → −34.2, R&B & Vocal −40.1 → −33.3 dB (Punchy Pop and Rock & Metal, whose protection did not change, read −31.7 / −31.5 dB). −8 is no middle way (Signature's worst −24.8 dB at −16 dBFS RMS): the fix is a smoother protection gain, an engine follow-up. **Done on 2026-12-23** ([docs/13 S11](../docs/13-studio-grade-roadmap.md)): the protection holds a steady amount on sustained bass. The quality suite's bass two-tone now reads Signature −37.1, Synthwave −41.8, Electronic & Ambient −40.2, R&B & Vocal −39.8 dB (Punchy Pop and Rock & Metal unchanged: Punch, not the protection), and its multitone at −12 dBFS RMS Signature −28.6 → −32.4, Synthwave −26.9 → −36.0, Electronic −27.1 → −35.7, R&B −29.1 → −38.8 dB; what is left is mostly Punch, Boost's attack and Tighten (docs/13 S06). Orchestral & Film with −6 instead of −12 would read −31.8 → −40.5 dB on that multitone at −14 dBFS RMS.
* **Mono bass** (`bass.monoBelow`) is used only where a mono low end is the point: *Warm Vinyl* (a vinyl cut), *Bass Head*, *Club Loud* and *Bluetooth Headphones*. Its crossover all-pass delays a centred kick's low end by about 4 ms behind the onset, which cost the quality suite's kick 4–7 dB in its first 10 ms, so the six presets that used it only to keep the bass centred (*Punchy Pop*, *Rock & Metal*, *Wide Stage*, *R&B & Vocal*, *Electronic & Ambient*, *Synthwave*) dropped it on 2026-10-24 (kick onset −5.1 … −6.9 → +1.1 … −2.0 dB). Modern masters carry little stereo bass, and Wide Stage widens nothing below 220 Hz anyway. **The cost is on hot masters:** the kick's low end now peaks with its onset, so on −9 … −10 LUFS masters the limiter and clipper work more (a dense synth master at −9.15 LUFS: limiter > 1 dB Wide Stage 25.1 → 60.1 %, Rock & Metal 5.1 → 10.8 %, Punchy Pop 79.8 → 91.6 % with its clipper 4.3 → 6.0 %; the render diff's music mastered to −9.6 LUFS: Punchy Pop THD+N −48.0 → −36.8 dB and loudest clip energy −33.9 → −23.1 dB, Rock & Metal THD+N −74.1 → −61.2 dB; a raw synth loop mastered to −10.3 LUFS: Wide Stage 1.6 → 6.6 %, Punchy Pop 5.6 → 16.0 %). On a −14 LUFS stream nothing moves (the limiter stays idle).
* **Subsonic at 20 Hz, 12 dB/oct** in *Bass Head*, *Club Loud*, *Warm Vinyl*, *Competitive FPS* and *Battle Royale* (docs/11 E02 subsonic slice; they had a 24 dB/oct filter at 25–30 Hz), and in *Electronic & Ambient* and *Synthwave* (added with them, docs/11 E14 step 3 and the owner's 2026-10-06 request): the 2nd order keeps about half the 4th order's group delay (Bass Head's chain at 40 Hz 18.7 → 13.8 ms) and costs a 28 Hz tone 1.0 dB (the 30 Hz 4th order 4.4 dB), with the maximizer's LF-safe envelope ([docs/11 E05](../docs/11-enhancement-report.md#e05)) there for the extra sub-20 Hz energy.
* **Laptop Speakers keeps the 20 Hz default subsonic.** With small-speaker mode on, everything below the 150 Hz speaker limit is high-passed away *after* the harmonics are generated, so the drivers never receive sub-150 Hz energy whatever the subsonic is. The subsonic runs *before* the harmonic generator, though, so it decides which fundamentals the harmonics are made from. It used to be 40 Hz, which removed most of the lowest octave the harmonics exist to restore: for a 30 Hz tone the audible-band (≥ 120 Hz) energy was −23.8 dB, against −14.8 dB at 20 Hz (−14.6 dB with the filter off; docs/11 E03). 20 Hz still keeps DC and infrasonic rumble out of the generator. The test suite requires `bass.subsonic` ≤ 20 Hz in every preset that replaces the fundamental.
* **Crossfeed 0 in Competitive FPS is not written in the file**, because it is the default. The chain also forces it to 0 in Gaming mode.
* **Studio Reference's EQ belongs to its crossfeed.** Bs2b sums a centred source +2.7 dB fuller below 200 Hz with a −2.9 dB dip at 1.2 kHz, and bands 5–8 undo exactly that, so the EQ matches Bs2b at 1.0 only. The virtualiser is off because the chain turns the crossfeed off whenever the virtualiser renders a 5.1 / 7.1 source (the binaural policy): with it on, a 7.1 source got the EQ alone (centre +3.8 / −5.1 dB, far ear −0.03 … 1.53 dB down at 125–500 Hz, measured before the fix). Gaming mode and *own HRTF* also turn the crossfeed off; the preset's description says the EQ matches this crossfeed only.
* **Auto Level** is used only where levelling is the point of the preset: *Late Night Low Volume*, *Podcast & Voice*, *Voice Chat* and *Night Mode Gaming*. Elsewhere it would flatten the intended dynamics of music and games. It lifts a quiet source by at most 6 dB, and holds its gain through a loud event (a 400 ms loudness more than 8 LU, or a 10 ms one more than 14 LU, above its 15 s measure) for up to 5 s, so an explosion does not leave the ambience after it several dB down. *Night Mode Gaming* adds the **Startle Guard** (`guard.range`, the Dynamic Range control: Off / 20 / 15 / 10 (Balanced) / 6 (Shield) LU, Off by default everywhere else), a fast ceiling for sudden loud events relative to the recent ambience; in Gaming mode the same control keys the anti-masking low shelf (band 6, "Tame").

---

## Creating your own presets

1. **Start from the closest factory preset.** Load it, adjust it, and use *Save As*. Factory presets are read-only; user presets go to the user preset folder.
2. **Adjust from the top down.** Change Boost Intensity and the five macros first, then the module cards, and only then individual parameters. The macros are staged and governed, so they are the safest way to get more.
3. **Cut before you boost.** Keep headroom with `eq.output` or `input.gain` when you add large EQ or bass boosts. `output.gain` sits after the limiter and can only attenuate (−24 … 0 dB).
4. **Get loudness from Boost Intensity and the Loudness macro** (both governed). `max.autoDrive` with `max.target` only *caps* loudness: AutoDrive can reduce the requested drive, never add to it. A fixed `max.drive` bypasses the SafetyGovernor. If the Boost panel's chip changes from "Safety governor OK" to "Governor N% · limiter" (or "· distortion"), or the limiter shows more than about 6 dB of sustained gain reduction, back off. `"auto.preamp": true` takes the chain's static boosts (EQ, bass shelf, presence / air) minus `auto.preampAllowance` (1 dB) off before the modules, so large boosts do not drive the limiter; `"max.style"` (`"Transparent"`, `"Punchy"`, `"Aggressive"`, `"Safe"`) sets the clipper and release controls as a set. No factory preset uses either yet.
5. **Keep the ceiling at −1 dBTP or lower** (−2 dBTP on Bluetooth). Leave the maximizer on.
6. **Gaming:**
   * Keep footstep and positional enhancement in one place only. Turn off the headset's own "superhuman hearing", bass boost and virtual surround.
   * Use either the game's HRTF with a stereo output or 7.1 plus Flubsound's virtualiser, never both. See `docs/10-headset-compatibility.md`. A game that fills only FL/FR of the Game strip's 8 channels is detected and folded as plain stereo after 2 s (`virt.input` Auto; Force Surround / Force Stereo override it). For a game that renders its own HRTF, set `virt.ownHrtf`: it takes the virtualiser, width, focus, crossfeed and space out.
   * `virt.lfe` is the LFE level relative to one main channel, with the virtualiser on or off (default +10 dB, the in-band convention, since schema 3; +6 dB in schema 2; above +6 dB a surround fold arms the maximizer's LF-first limiter for its headroom). `virt.lfeFold: false` drops the LFE.
   * Prefer the *Low Latency* profile (Settings) for competitive play, and set `"suggestedLatencyProfile": "Low Latency"` in competitive presets.
7. **Compare fairly.** Global bypass is loudness-matched by default (`bypass.matched`): from the first press of Bypass until it has been off for 10 s, the louder side (usually the processed one) is turned down to the other, so bypass comparisons judge tone and dynamics, not volume. The header's bank A/B flips and the preset browser's preview are matched too (by default). A plain preset switch (the list, Next / Previous, a hotkey, the browser's *Load*) is matched only with *Match loudness on preset switch* (Settings › Processing, off by default); without it a preset such as *Club Loud*, or a leveller such as *Podcast & Voice* on a quiet source, can win it by level alone (see *Loudness policy* above). Every switch shows its level change in LU under the preset name, so you can see when that happens.

### File format

```json
{
  "format": "flubsound-preset",
  "version": 3,
  "uuid": "0b7a4c1e-9d52-4f0e-8a31-5c2d7e6f9a10",
  "contentHash": "3f1d0c9e7a52b684",
  "name": "My FPS Tweak",
  "category": "Gaming",
  "author": "Me",
  "description": "What it is for and what it does, in two or three sentences.",
  "tags": ["fps", "footsteps"],
  "suggestedLatencyProfile": "Low Latency",
  "params": {
    "mode": "Gaming",
    "boost": 0.35,
    "macro.1": 0.8,
    "comp.ratio": 1,
    "eq.1.type": "Low Shelf",
    "eq.1.freq": 100,
    "eq.1.gain": -2
  }
}
```

* **Keys** are the stable string keys from `core/src/engine/Parameters.cpp`. `flubsound-cli params` lists every key with its range and default.
* **Values:**
  * Choices are written as their **label**, for example `"Gaming"`, `"Low Shelf"` or `"12 dB/oct"`.
  * Toggles are `true` / `false`.
  * Percentages are stored as 0–1.
  * Out-of-range numbers are clamped when loaded, with a warning.
* **Keep files minimal:** store only values that differ from the defaults. Missing keys load as defaults, and unknown keys are ignored, so presets stay compatible in both directions between versions.
* **Warnings:** everything the reader ignores or changes is reported, one sentence each: unknown keys with the closest known key (`unknown parameter "bost" ignored (did you mean "boost"?)`), clamped values, unknown choice labels, values of the wrong type, an invalid `uuid` and a newer schema minor. `flubsound-cli` prints them as `warning: preset: ...` on stderr (also with `--quiet`) and lists them in `--json` `render.notes`; the plug-in's *Import* shows them.
* **Schema version** (`major.minor`, written as a number such as `2` or `2.1`, also read from a string): Flubsound writes `"version": 3` and reads every major up to 3. A newer *minor* of a known major loads, with a warning (a minor only adds optional fields and keys). A newer *major* is refused with a message ("saved by a newer Flubsound version"); the file is never changed. An older major is migrated in memory, one registry step per major (`preset::migrations()` in `core/src/io/PresetIO.cpp`); only an explicit save writes the current version. A missing key means the default *of the file's version*: version 1 (and a file without `"version"`) was written sparse against the version-1 defaults, so the 1 → 2 step fills its missing keys from the frozen version-1 table (and the 2 → 3 step a version-2 file's from the version-2 table), and a default changed later never re-voices it. The only difference so far is `virt.lfe`: 0 dB in version 1, +6 dB in version 2, +10 dB in version 3. The factory presets are still version 1 (see the checks below), so they keep 0 dB unless they set `virt.lfe`. Changing any parameter default fails `tests/test_presets_golden.cpp` until the major is bumped with a migration that fills the old value.
* **`uuid`** (optional, RFC 4122, stored lower case) identifies a preset across renames: auto-profile rules, hotkeys and content packs should refer to presets by it (`preset::findByUuid`). Give every new preset its own (`python3 -c 'import uuid; print(uuid.uuid4())'`) and never change it; the plug-in's *Export* writes a new one.
* **`contentHash`** is written on save: 16 hex digits of a hash of every sound parameter's value (app state excluded). It identifies the sound, not the file, and is not a checksum; a mismatch on load only means the file was edited or the parameter table grew since.
* **Mode:** Music presets leave `mode` out (Music is the default), and Gaming presets set `"mode": "Gaming"`.
* **App state is not part of a preset:** `bypass`, `bypass.matched` and `latency.profile` belong to the application. Loading a preset never changes them. Name the profile a preset is made for with the optional top-level `"suggestedLatencyProfile"` label (`"Quality"`, `"Balanced"` or `"Low Latency"`); it is metadata, never applied on load. A `latency.profile` in `params` (older files) is read as that suggestion.
* **`intent`** (optional): what the preset is meant to do to the sound, as bounds on measured renders (see *Intent blocks* below). Every factory preset has one; the engine never reads it, it is not part of `contentHash`, and a user preset needs none. An invalid block is dropped with a warning (the preset still loads); unknown fields in it are skipped with a warning.

### Adding a factory preset (contributors)

Name the file `presets/factory/<category>-<slug>.json` in lower case, where the category is `music`, `gaming` or `device`. Then run:

```bash
cmake --build build --target flub_tests && ./build/tests/flub_tests "Factory presets"
```

The test enforces all of the following:

* **Library:**
  * the file name is `<category>-<slug>.json` in lower case, and `presets/factory` has no sub-folders;
  * preset names are unique, all three categories exist, and the presets that code and docs refer to by name exist.
* **Metadata:**
  * `"format": "flubsound-preset"`, `"version": 1`;
  * a lower-case `uuid`, unique among the factory presets, and no `fromJson` warning;
  * name, category, description and tags are present;
  * the author is `Flubsound (Flubes & Claude)`;
  * the category is Music, Gaming or Device;
  * Gaming presets are in Gaming mode and Music presets in Music mode (the Device presets use Music mode too).
* **Parameters:**
  * every key is known and appears only once;
  * choice labels are valid, toggles are booleans and numbers are in range;
  * no default values are stored.
* **Output protection:**
  * the ceiling is ≤ −1 dBTP (≤ −2 dBTP for Bluetooth);
  * the maximizer is on;
  * the output gain is ≤ 0 dB;
  * no app-state key (`bypass`, `bypass.matched`, `latency.profile`) is stored, and `suggestedLatencyProfile`, if present, is a valid profile label;
  * `max.drive` stays 0 (fixed drive is not governed).
* **Macro stacking:** with Boost Intensity and all five macros at 100 %, `bass.boost`, `bass.harmonics`, `max.drive` and `sat.drive` must not be pinned at the top of their range (the base value must leave the macros headroom).
* **Gaming policy:**
  * no stored crossfeed, width ≤ 1.25, space ≤ 0.2;
  * if the compressor is engaged, its ratio or threshold is set explicitly;
  * *Competitive* and *Tournament* presets suggest Low Latency, and the `low-latency` tag goes with a suggested Low Latency profile in every category.
* **Small-speaker mode:** a preset with `bass.replaceFundamental` keeps `bass.subsonic` ≤ 20 Hz (the subsonic runs before the harmonic generator).
* **Loading:** on a strip in each of the three profiles, with bypass on and matched bypass off, loading the preset (through `applyPresetToStore` and through `applyToStore`) leaves all three values unchanged and needs no re-prepare.
* **Render:** a hot 4 s drum, bass and pad programme (48 kHz, 512-sample blocks) is rendered through the chain in Balanced, in Low Latency (the shortest limiter look-ahead) and, when the preset suggests it, in Quality: the user, not the preset, picks the profile. The chain uses 8 channels for the 7.1 preset. The test checks that:
  * the chain latency is within the profile's bound (40 / 5 / 2.5 ms for Quality / Balanced / Low Latency);
  * the output is finite, and channels above the stereo pair are cleared;
  * the sample peak stays at or below the ceiling;
  * the true peak (4× meter) is at most 0.15 dB above the ceiling;
  * no safety clips occur and the output is not silent.
* **Stress render:** the same programme in the same profiles, with Boost Intensity and all macros at 100 %, for the first 2 s (before the SafetyGovernor reacts). The output must be finite, sample peaks must stay at or below the ceiling, the true peak within the same 0.15 dB, and the safety clamp must not engage.
* **Cross-references:** every preset that a device profile suggests exists.
* **Intent:** every preset carries a complete `intent` block, and one case per preset (`./build/tests/flub_tests "Factory presets: intent"`) renders it and checks every bound in it (see *Intent blocks*).
* **Golden** (`./build/tests/flub_tests Golden`, `tests/golden/`): every parameter default matches `parameter-defaults.json`, and every factory preset keeps its uuid and `contentHash` (`factory-presets.json`). With `FLUB_GOLDEN_REFERENCE=1` on the reference platform (Linux x86-64, gcc Release; CI's core job, gcc leg) every factory preset is also rendered (3 s of pink noise and 55 Hz kicks, Balanced) and its integrated LUFS and 1/3-octave band levels must stay within 0.05 dB of the recorded golden render. For an intended change, re-record with `FLUB_GOLDEN_UPDATE=1 ./build/tests/flub_tests Golden` on the reference platform and name the change.

### Changing how a preset sounds (contributors)

The checks above prove that a preset is safe, not how it sounds. Any change that alters the sound of a factory preset, a macro or a mode band (a preset value, a `MacroMap` row, `configureModeBands`) is measured before and after with the all-preset render diff ([docs/11 E59](../docs/11-enhancement-report.md#e59)), and its output is attached to the change:

```bash
python3 tools/scripts/preset-render-diff.py --cli build/tools/flubsound-cli/flubsound-cli
```

It renders all 32 presets, each in the latency profile it suggests, on five pinned programmes (a drum programme, a quiet game bed with footsteps, a 2 kHz tone under kicks, an ambush scene, a 7.1 bed with an LFE tone) and compares the output loudness, octave bands, 1 s level profile, pumping index and the CLI's render statistics with `tests/golden/preset-render-baseline.json`, listing every value that moved by more than 0.1 dB. The committed baseline is the reference of a gcc Release build on Linux x86-64, and CI's `core` job checks every push against it on its gcc leg (step *Preset render diff*, blocking, like the golden renders above) with `--strict`: more than 0.02 dB / LU or 0.02 percentage points (two steps of the file's 0.01 resolution) fails. Re-record the committed baseline with `--update` in the change that moves the sound on purpose, including moves below that tolerance: the step lists them in its noise-floor table, and `--print-moved` prints the line of every render that differs at all, so neither an `--update` nor a paste from the log leaves a small move behind. On 2026-10-08 gcc, clang, MSVC (2022 on CI and 2026 locally) and Apple Clang (arm64) reproduced all 155 renders of the committed file (0 of 5121 values different at its 0.01 resolution), so an `--update` on any of them is expected to pass; if CI still reports a difference, its log prints each such render's line as `--update` writes it (`--print-moved`), ready to paste. When the committed baseline does not match your build on the base commit, record your own there first (`--baseline /tmp/before.json --update`) and compare like with like.

A change that moves a factory preset's sound on purpose also updates that preset's intent block (see *Intent blocks* below); one that moves it by accident fails there.

### Intent blocks

Each factory preset states its intent in a top-level `"intent"` object, written after `"params"` ([docs/11 E14](../docs/11-enhancement-report.md#e14) step 2). The render tests above prove a preset is safe; the intent block says what it does, as bounds on measured renders, so a preset whose sound drifts away from its description fails a test, while the block leaves room for platform differences and small tuning. Example (Night Mode Gaming):

```json
  "intent": {
    "tone": {
      "pink": { "db": [-7.4, -5.0, -1.9, -0.5, -0.1, 0.2, 0.4, 0.5, 0.3, 0.2], "toleranceDb": 1.0 },
      "music": { "db": [-3.1, -2.8, -1.1, 1.4, 3.2, 3.3, 3.8, 5.0, 4.1, 3.4], "toleranceDb": 1.5 }
    },
    "loudnessOffsetLu": { "pink": -5.0, "music": -3.3, "toleranceLu": 1.0 },
    "lraLossMaxLu": 5.2,
    "thdnMaxDb": -100,
    "stepBedContrastDb": { "value": 2.4, "toleranceDb": 1.0 }
  }
```

`tests/test_factory_presets.cpp` renders each preset with the CLI's offline renderer (primed, latency compensated, 512-sample blocks, protection strength Off) in the profile it suggests (Balanced when it names none), as `preset-render-diff.py` does, on three programmes built sample for sample like that script's (the stereo programmes go through a stereo chain, the 7.1 preset included):

| Programme | What it is | Used for |
|---|---|---|
| pink | the `flubsound-cli quality` pink: Kellet pink, seed 5959, −18 dBFS RMS, the same on both channels, 4 s; measured over 1–4 s | `tone.pink`, `loudnessOffsetLu.pink` |
| music | the render diff's *music* programme (kicks, hats, a 55 Hz bass, a 440 / 660 Hz pad; −21.4 LUFS) for 6 s, continued for 6 s more at −8 dB (6–9 s) and −4 dB (9–12 s) with 10 ms ramps (loudness range 6.7 LU) | its first 6 s: `tone.music`, `loudnessOffsetLu.music`; all 12 s: `lraLossMaxLu`, `thdnMaxDb` |
| game | the render diff's *game-quiet* programme: a −50 dBFS-RMS pink bed with a 40 ms 3.2 kHz step every 400 ms; Gaming presets only | `stepBedContrastDb` |

| Field | Metric | Check |
|---|---|---|
| `tone.pink.db`, `tone.music.db` | ten octave bands, 31.5 Hz … 16 kHz (`octaveBands` of (L + R) / 2): each band's level change re the input **minus the integrated-loudness change**, so a pure gain reads 0 everywhere and the numbers describe the tonal shape. `null`: not asserted (the music has nothing in a band 40 dB under its loudest; none of today's presets needs it) | each band within `toleranceDb` |
| `loudnessOffsetLu` | integrated loudness out minus in, per programme | within `toleranceLu` |
| `lraLossMaxLu` | loudness range (EBU Tech 3342) of the input minus that of the output, on the 12 s music | at most this |
| `thdnMaxDb` | the highest measured THD+N of the saturator and clipper (`render.stats` `distortion.thdnMaxDb`) on the 12 s music; −160 dB when neither acts | at most this |
| `stepBedContrastDb` | in the 3.2 kHz band (RBJ band-pass, Q 1, of the mid): (step power above the bed / bed power) out minus in; steps are the 40 ms steps, the bed 200–360 ms after each onset | within `toleranceDb`; Gaming presets only, and required there |

Tolerances. The factory blocks were written from the renders measured after Phase 3 batch 3's retune (Late Night Low Volume and Podcast & Voice included; the five genre presets of [docs/11 E14](../docs/11-enhancement-report.md#e14) step 3, *Rock & Metal* to *Electronic & Ambient*, and *Synthwave* (2026-10-06), from their own renders when they were added) with the same defaults for every preset: tone ±1 dB on pink and ±1.5 dB on music (music drives the level-dependent stages harder), loudness ±1 LU, `lraLossMaxLu` the measured loss + 0.5 LU, `thdnMaxDb` the measured value + 3 dB (−100 dB where nothing distorts), contrast ±1 dB. They are wide enough for compiler and CPU differences (a few hundredths of a dB) and small tuning, and narrow enough that re-voicing a band, the loudness or the dynamics by more than about 1 dB fails. They are intent, not a regression pin: the golden renders and `preset-render-diff.py` keep the 0.05–0.1 dB watch. Measured values sit at the centre of each tolerance (rounded to 0.1).

**When a preset is re-voiced on purpose**, update its block in the same change and name the move:

1. Build and run `FLUB_INTENT_PRINT=1 ./build/tests/flub_tests "Factory presets: intent - Music - Bass Head"` (the case name is `Factory presets: intent - <category> - <name>`; leave the name out to print every preset). It prints the measured block in the file's format with the default tolerances, and the loudness range before → after and the THD+N it came from.
2. Replace the preset's `"intent"` object with it, unless you keep a wider tolerance on purpose; then say why in the change.
3. Attach the old and new block to the change with the render diff: a moved band, loudness, range or contrast must be the one the re-voicing meant. A tolerance is widened only for a metric that genuinely varies (say which, and by how much across the three latency profiles or two compilers), never to make an unintended move pass.

A new preset gets its block the same way (the case exists as soon as the file does; it fails until the block is in).

The known sound-quality gaps that the planned retunes address (the Night Mode post-event hole, pumping, 60 Hz THD+N, the 7.1 LFE, the 3.2 kHz lift at Bluetooth hands-free rates) are pinned by the `KnownGap:` tests in `tests/test_known_gaps.cpp` at today's values: `./build/tests/flub_tests KnownGap` prints every metric. The gaming presets are also judged on the docs/11 E60 scenes (a footstep burst scene, quiet → combat and an ambush, at −14 / −24 / −40 LUFS) in `tests/test_scenes.cpp`, which pins nine metrics per preset: `./build/tests/flub_tests Scenes:`. A change that closes a gap updates its expectation to the target named there, as the footstep cue enhancer did for short bursts out of silence and step/bed contrast (docs/11 E19), the 3-band transient shaper for the Punch kick onset (docs/11 E04 step 4: onset minus body +0.68 → +2.91 dB against its +2 dB target), the Laptop Speakers subsonic fix for the 30 Hz audible band (`KnownGap closed:`, now checked against its ≥ −15.8 dB target) and the 3 dB positional-focus cap did for the focus ILD (≤ 3 dB added at 3 kHz).
