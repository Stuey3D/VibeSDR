# VibeSDR's own voice NR and audio noise blanker (`vibedsp/voice_clean`)

Branch `b101-clean-nr`, 2026-12-02. A clean-room rewrite, from the published literature, of the voice noise DSP that the
12-02 licence audit found to be ports:

| Was | Where | Now |
|---|---|---|
| app "NR" (WebSDR-style masker), "NR2", "NB" | `ios/VibeSDR/VibeDSP.swift`, `android/.../VibeDSP.kt` | **deleted** → `VoiceNR` + `AudioImpulseBlanker` |
| `AudioNR` (VibeServer's per-listener / VFO B "Noise reduction") | `android/app/src/main/cpp/decoders/audio_nr.{h,cpp}` | **deleted** → `VoiceNR` |

One C++ core, `android/app/src/main/cpp/vibedsp/voice_clean.{h,cpp}`, used by:

- **VibeServer** and the apps' in-process server (local dongle): `local_sdr_shim.cpp` — the listener's NR (`ClientDsp`),
  the shared-dial NR, VFO B's NR (`WatchDsp`), `setNR` / `setNrStrength`, the benchmark's `dec_nr` row. Protocol and
  sliders unchanged.
- **iOS app** (UberSDR audio): `VibePowerModule.swift` → C API (`ios/VibeSDR/VibeVoiceClean.h`) → `libvibelocalsdr_ios.a`.
  `voice_clean.cpp` is in `vibedsp/SOURCES`, which `build_ios.sh` reads. **The prebuilt iOS library must be rebuilt
  (`modules/vibe-local-sdr/build_ios.sh`) before the iOS app links — not run on this branch.**
- **Android app** (UberSDR audio): `VibeStreamService` → `VibeVoiceClean.kt` → `vibe_voice_clean_jni.cpp`.

The NR also follows a **MODE + BAND hint** (AM family inside an AM broadcast band → eases off on music; see below).

Not touched: Broadcast FM's own processing (weak-signal NR, IMS, CEQ, NB — `RxPipeline`), and the server's NOISE
BLANKER (`ImpulseBlanker`, IQ before demodulation). WFM never passes through `VoiceNR`.

## What each NR / NB key does, by server type

The rule (Stuart): where the control drives a **server's own** NR/NB, it keeps doing exactly that; the on-device engines
run only where the app processed the audio itself.

| Server type | NR control: before → after | NB control: before → after |
|---|---|---|
| **UberSDR** (client DSP) | NR key cycled off → "NR" (WebSDR-style masker) → "NR2" (spectral subtraction), on-device → **off ⇄ NR**, on-device `VoiceNR`, strength 1.0 | NB key, on-device old blanker → on-device `AudioImpulseBlanker` |
| UberSDR, **SERV** on (server DSP section) | NR key locked to SERV, the server does it → **unchanged** | unchanged |
| **VibeServer** (network) | NR slider → the server's per-listener NR over the protocol → **unchanged control**; inside the server the engine is now `VoiceNR`, matched to the old one's behaviour | NOISE BLANKER → server IQ `ImpulseBlanker` → **unchanged** |
| **Local dongle** (the app's own in-process server) | NR slider → shim NR → **unchanged control**, engine now `VoiceNR` (Android now; iOS after `build_ios.sh`) | unchanged |
| **OpenWebRX / OWRX+** | NR threshold slider → OWRX server NR → **unchanged** | — |
| **KiwiSDR** | no NR / NB keys in the audio sheet → **unchanged** | — |
| Broadcast FM (any server) | the FM row's weak-signal NR → **unchanged** (not routed through VoiceNR) | FM NB / NBX → unchanged |

(The audio sheet shows the client NR/NB keys for every backend that is not OWRX, Kiwi, local/VibeServer or
recording-only — `uberDsp`. Only the UberSDR Opus path feeds the native engines; that was already so.)

Controls: the NR key is now off ⇄ on (any mode string other than `"off"` means on, so older JS sending `"nr2"` still
works); the controller registry keeps `noise:nrmode` as a two-way choice so mappings made against the old three-way one
still work (their NR2 position = on). On-device strength 1.0 = the server slider at 80 % (app level 12).

## Design

### VoiceNR (noise reduction) — behaviour matched to VibeServer's previous NR

Stuart (12-02): *"how our servers noise reduction works i am happy with"*. The old `AudioNR` was run as a **black box**
over the test clips at seven strengths and its OUTPUT measured; the new engine is our own design, tuned to land on
those measured curves. No code, constant or structure was taken from it.

- **STFT**: √(periodic Hann) analysis/synthesis, 50 % overlap, frame = smallest power of two ≥ 20 ms (256 @ 12 k,
  512 @ 24 k, 1024 @ 48 k; ~21 ms, 47 Hz bins at every rate), PFFFT. In place, same count out, fixed latency one frame.
- **Noise PSD**: Gerkmann & Hendriks (2012) MMSE / speech-presence tracker (α = 0.95 per 16 ms instead of 0.8 —
  measured better on every clip; stagnation cap 0.999 instead of 0.99 — clean-voice fidelity 25 → 38 dB), with a
  **minimum-statistics floor** after Martin (2001) (1.6 s, light smoothing) so a noise floor that jumps is followed.
  Start-up estimate = the minimum of frames 1–3 (NR is often switched on mid-programme).
- **Gain**: Ephraim & Malah MMSE-LSA (1985) with the decision-directed a-priori SNR (1984) and a ξ floor (Cappé 1994).
- **Strength → behaviour** (tables in `voice_clean.cpp`, the old NR's measured output): the gain floor lands the
  noise *between words* on {0, −2.4, −5.5, −8.4, −8.4, −9.5, −10.2} dB at strengths {0, .25, .5, .75, 1, 1.2, 1.4};
  a frame speech-presence (whole-spectrum a-posteriori SNR, instant attack, ~150 ms release) deepens it *under
  speech* by the old engine's measured extra {0, 0.16, 0.58, 1.4, 1.4, 1.63, 1.89} dB. Strength 0 = the input untouched.
  The old engine's flat step 0.75 → 1.0 is kept so the sliders feel the same.
- **Automatic music protection** (phase 2 — one slider, no switch): a bin whose level is *steady* frame to frame
  (smoothed |Δ ln P| < 0.35 Np ≈ 1.5 dB; noise jumps ~5 dB) and 6 dB over the spectrum three bins either side is
  *tonal* (with its neighbours): its noise estimate may not rise and is pulled down to its neighbours', it is kept out
  of the minimum, and its gain releases at most 1.6 dB per frame. The minimum learns a loud bin only while ≥ 60 % of
  the noise-carrying bins have risen 6 dB together for ~0.2 s — a real noise jump is broadband and lasts; a programme,
  with gaps between its partials, does not. In music (most energy tonal over ~0.5 s), a frame whose energy more than
  doubles takes the instantaneous a-priori SNR, so a drum hit is not blunted. On speech none of this changes the curves.
- Recursive constants are specified per 16 ms and rescaled to the hop: identical time behaviour at every rate.

### AudioImpulseBlanker (noise blanker for demodulated audio)

Built from the server IQ blanker's design ideas, adapted to audio after the server's filtering (impulses arrive as
short rings):

- **Reference from kept samples only** (as the IQ blanker): the LPC-residual scale is averaged over samples not
  flagged (fallback to a 3σ-clipped mean if a block keeps almost nothing, so a sustained signal still lifts it).
- **Detection** (Vaseghi & Rayner 1990): |LPC residual| > 5 × that reference (AR order ≈ rate/1000, refitted every
  10 ms on repaired output, Levinson–Durbin), the event's peak > 4 × the signal's running RMS, and **isolated** — peak
  > 3 × every peak 3–8 ms either side (a glottal pulse or plosive is as brief, unpredictable and loud as a click, but
  the voice puts another nearby). The ring's tail (> 20 dB under the event's peak) neither extends nor rejects it.
- **Run limit, fails safe**: an event longer than 6 ms is the signal and is never touched.
- **Bridge, not hole** (the audio form of "hold, do not zero"): AR forward/backward prediction across the event with a
  raised-cosine cross-fade (Janssen, Veldhuis & Vries 1986); a blown-up prediction falls back to a straight line.
- **Blanked-fraction readout**: `blankedFraction()` (~1 s smoothing), through the C API, JNI and Kotlin — not shown yet.
- Look-ahead (latency) ≈ 20 ms.

### SIMD

Every hot loop (windowing, deinterleave/power, the tracker, tonal analysis, the gain rule, apply/reinterleave,
synthesis + overlap-add, the blanker's residual, references, peak searches, autocorrelation, AR prediction) is written
once against a four-lane type with NEON (armv7 + aarch64; armv7 divides by reciprocal + 2 Newton steps), SSE2 and a
scalar emulation (`VIBE_FORCE_SCALAR`), on `simd_internal.h`'s switches. exp / ln / E1 are polynomial or rational
approximations (A&S 5.1.11 / 5.1.56) four bins at a time; no per-bin libm call.

## Tests

- `vibeserver/test-voice-clean.cpp` (in `run-tests.sh`, 88 checks): latency exact at 8/12/16/24/48 kHz; 1/7/240/960-
  sample calls bit-identical; strength 0 = input untouched; the server curve within tolerance and monotonic; voice SNR
  rises; held chords keep their level (> −3 dB at 1.0); a +20 dB noise jump followed within 3 s; no NaN; NB never
  touches a click-free voice, removes ≥ 80 % (measured 98–99 %) of clicks in the gaps, never blanks a sustained onset.
- `scripts/test-voice-clean-simd.sh` (in `run-tests.sh`): the test built as shipped and with `VIBE_FORCE_SCALAR` +
  `PFFFT_SIMD_DISABLE`, every output dumped (4.8 M samples) and compared:
  **arm64 NEON vs scalar (Mac): max |diff| 3.6e-7, −142 dB — PASS. x86-64 SSE2 vs scalar (Lenovo, GCC): 2.4e-7,
  −154 dB — PASS.** The blanker's decisions are bit-identical across paths. armv7 / aarch64 / i686 / x86-64 NDK r27:
  compile clean with `-Wall -Wextra` (armv7 emits NEON q-register code; not runnable here).
- Also: `test-watch`, `test-bench-decoders` (`dec_nr` PASS; the suite's only failure is `dec_rade`, "not built in" —
  no RADE library in this worktree), `test-nr-roundtrip`, `test-vfo-dsp`, root `tsc` (no errors in `src/`/`web/`),
  `./gradlew :app:compileCurrentDebugKotlin` (OK), a Swift type-check of the new `VibePowerModule` code.

## Measurements

Clips: macOS TTS speech (three voices), band-limited 300–2700 Hz (AM 100–5000), hiss at 0/6/12 dB; synthetic music
(pads, plucks, drums, AM band) at 10/20 dB; a real 558 kHz AM recording; impulse mixes. (The off-air SSB recordings
were deleted 11-09; live servers were not touched.) Old engines run as untouched black boxes. **NFR** = noise removed
between words; **LKR** = musical-noise measure (lower better); **segSNR / LSD** vs clean (higher / lower better).

### VibeServer NR: old AudioNR vs new, averaged over 10 speech clips at 48 kHz

| strength | NFR old → new | under speech (extra) old → new | LKR old → new | segSNR old → new | LSD old → new | voice level in speech bins old → new |
|---|---|---|---|---|---|---|
| 0 | 0.0 → 0.0 | 0 → 0 | 0 → 0 | 1.48 → 1.48 | 17.27 → 17.28 | 0 → 0 |
| 0.25 | 2.4 → 2.4 | −0.17 → −0.20 | 0.04 → 0.01 | 3.12 → 3.18 | 15.42 → 15.42 | −0.34 → −0.25 |
| 0.5 | 5.4 → 5.3 | −0.62 → −0.75 | 0.39 → 0.12 | 4.44 → 4.70 | 13.15 → 13.31 | −0.68 → −0.36 |
| 0.75 / 1.0 | 8.3 → 8.4 | −1.55 → −1.71 | 1.29 → 0.50 | 4.96 → 5.66 | 11.23 → 11.42 | −0.94 → −0.47 |
| 1.2 | 9.4 → 9.4 | −1.91 → −2.06 | 1.68 → 0.73 | 4.88 → 5.85 | 10.82 → 10.97 | −1.15 → −0.50 |
| 1.4 | 10.1 → 10.1 | −2.33 → −2.35 | 1.97 → 0.91 | 4.77 → 5.95 | 10.66 → 10.73 | −1.33 → −0.52 |

Same depth between words (±0.1 dB) and under speech (±0.2 dB) at every slider position; segSNR better; LSD within
0.2 dB; musical noise half or less; the voice itself is attenuated about half as much. Word onsets (first 32 ms):
old −3.8 / −6.1 / −8.4 dB → new −3.4 / −5.2 / −6.2 dB at 0.5 / 1.0 / 1.4; word tails −4.4 / −6.9 / −8.7 → −4.2 /
−6.2 / −7.3. A clean voice (60 dB SNR) comes through at 39.6 / 37.2 / 36.4 dB SNR (old: 30.0 / 27.1 / 24.9). Latency:
21.3 ms (old: ~35 ms — it withholds ~1660 samples at 48 kHz). A +20 dB noise jump: back to −9.5 dB ~2.5 s later
(old: −10 dB ~2 s later). Remaining difference: on long noise-only stretches the old one went ~2.5 dB deeper than in a
pause between words (−10.8 dB at 1.0); the new one goes ~1 dB deeper there (−9.6 dB).

### Music (phase 2): off / without protection / new automatic, and the old AudioNR (synthetic AM-band music)

| clip, strength 1.0 | segSNR | LSD | NFR | LKR | held partials | drum attack | 
|---|---|---|---|---|---|---|
| music 48 k, 20 dB — off | 19.81 | 12.62 | 0 | 0 | 0 | 0 |
| — old AudioNR | 4.69 | 9.43 | 11.1 | 0.68 | −5.60 | — |
| — new without protection | 5.72 | 8.75 | 8.2 | 0.45 | −5.89 | −6.09 |
| — **new automatic** | **12.80** | **7.48** | 8.5 | 0.40 | **−1.38** | **−2.35** |
| music 48 k, 10 dB — old AudioNR | 3.24 | 14.15 | 10.9 | 0.81 | −6.98 | — |
| — new without protection | 4.51 | 14.23 | 9.1 | 0.07 | −6.17 | −6.88 |
| — **new automatic** | **9.63** | **13.31** | 9.3 | 0.01 | **−1.23** | **−2.86** |
| music 12 k, 20 dB — without / **automatic** | 5.75 / **12.68** | 8.71 / **7.39** | 8.3 / 8.5 | 0.42 / 0.34 | −5.62 / **−1.45** | −5.29 / **−2.30** |
| music 12 k, 10 dB — without / **automatic** | 4.60 / **8.54** | 14.10 / **13.28** | 9.1 / 9.2 | 0.06 / 0.00 | −5.85 / **−1.69** | −6.79 / **−3.60** |

At 0.5 and 1.4 the picture is the same (e.g. 48 k 20 dB at 1.4: partials −6.6 → −1.5 dB, segSNR 4.9 → 12.2). Same noise
removed, notes kept, drums less blunted. On the real 558 kHz AM recording (strong, little noise): loud frames −0.12 dB
(without protection −0.16), quietest 10 % −3.9 dB (−4.4) at 1.0 — nothing lost. **Speech is unchanged by the
protection: the table above is measured with it on.** A Voice/Music toggle would add little: the automatic version
already keeps the notes (−1.2…−1.8 dB, against −5…−7 without it) while removing the same noise. What is left —
drum attacks −2.3…−3.6 dB and the first ~64 ms of a new note before it counts as steady — a "music" setting could
only buy back by suppressing less noise, which the slider already does. Recommendation: no toggle.

### Real off-air, through the real receive chain (Stuart's RX888, 2026-12-02)

Files: `~/Desktop/NR-listening/5_real_offair` (README there). The IQ (`~/VibeSDR-test-audio/offair-2026-12-02/*.u8`) is run
through the server's own `RxPipeline` at the per-listener defaults (USB 2700 Hz, SAM 10 kHz, auto bandwidth off) by
`tools/nr-replay/nr_replay.cpp`, which writes exactly the audio the per-listener NR receives; the NR is then run on it,
which is what the server does. 60 m QSO at its true dial, 5398.5 kHz. Slider % = the app's real 20-step slider
(`vfoAB.ts nrStrengthOfLevel`): 25 % = 0.42, 30 % = 0.50, 50 % = 0.83, 60 % = 1.0, 75 % = 1.4, 100 % = old 1.4 / new 2.0.
(Earlier figures from offline demods and a 0–80 % map are superseded.)

- **Speech** (noise between words, 25/30/50/60/75 %): old and new within ~0.5 dB on 5450 and the QSO, new up to 2.9 dB
  deeper on 5505. At 100 % the new NR goes past the old one's ceiling: 5450 −14.4 (old −10.0), 5505 −11.7 (−6.5),
  QSO −13.0 (−12.5) dB.
- **Music, 6150 (Pink Floyd), with the broadcast hint** — instrument-level content lost at 25/30/50/60/75/100 %:
  old −4.4 −5.6 −8.7 −8.7 −11.3 −11.3; new −2.1 −2.2 −2.8 −3.0 −4.4 −7.0 dB. At 50 % less than the old NR at 25 %; at
  100 % between the old NR at 35 % (−6.8) and 40 % (−8.2), with −9.9 dB of hiss gone from the quiet passages (old at 25 %:
  −4.4). 6130 (a strong station): new ≤ −3.3 at every position, never reaching old-25 % (−3.4).
- **Blanker** (5398.5): spikes at 0:06.9 and 0:20 cut from 0.64 / 0.59 to 0.21 / 0.16 (old: 0.60 / 0.53); one at 1:36
  that sits in speech is left (old: 0.96 → 0.73). 5 places changed in 4 minutes (old 9).
- **Heterodynes**: tonal protection lapses after ~4 s on one bin, and no noise estimate rises faster than ~0.5 dB a
  frame, so a steady whistle fades into the estimate instead of being kept (or dropping 20 dB at once).

### Fading stations: AGC-compensated noise estimate and carrier-aware fade

Stuart, on a fading Floyd (6150): "keep the NR at the same level … when the music fades out this hiss stays removed and
it fades to silence".
- **AGC-compensated noise estimate** (every mode). `RxPipeline` now publishes, for each audio block it hands out, the
  gain its AGC — and synchronous AM's carrier levelling — applied (`audioGainDb`) and the AM family's carrier level
  (`carrierDb`; NaN otherwise). The server hands both to the listener's NR with every block (per-listener, the shared
  dial, VFO B through `ChannelFx::levels`). `VoiceNR::setInputGainDb` moves every level-valued piece of its state (the
  noise PSD, the smoothed periodogram, the minima, the last clean estimate, the previous periodogram) by exactly the
  change, in the frame it happens, before the tracker runs — so the 0.5 dB/frame rise limit only ever applies to the
  tracker's own learning. Test: a +12 dB AGC step keeps the reduction (−8.8 → −8.9 dB in the next 0.5 s; −1.4 dB if
  not told).
- **Carrier-aware fade** (AM family, while NR is on). The fade depth is the carrier's drop below its median over the
  last ~10 s (a steady station, however weak, sits on its median — never touched); the carrier-to-noise ratio (carrier
  at the NR input vs the NR's own noise power, Parseval) says whether the drop has taken it towards the noise. From 3 dB
  below the median, fully by 9 dB, while the CNR is under ~28 dB (fully at 16), the output is eased down to 14 dB ×
  strength (gentle low on the slider, ~28 dB at 2.0); attack 200 ms, release 100 ms, a per-sample ramp — no gate, no
  chop, no click.
- Real chain (`nr_replay` records the pipeline's own gain and carrier per block): in fades the output now sits at
  −4.6 / −6.8 / −10.9 / −15.7 dB (6150, 30/50/75/100 %) where the hint alone left −1.9 / −2.5 / −3.7 / −5.6 and the old NR
  −4.6 / −6.8 / −9.0 / −9.0; steady passages identical (sd ≤ 0.01 dB — no pumping); back with the carrier (6130 0.2–0.4 s;
  6150 ~1.2 s, its carrier recovers slowly). Speech curves unchanged (SSB gets only the compensation).
- Apps on audio-only servers (UberSDR): no receive chain, so no gain or carrier to hand over — these two do not apply
  there; the in-app local dongle goes through the server code and gets both.

### Adaptive NR (b101-nr-auto)

A button beside the NR slider ("Adaptive NR", web `#nrAuto`, app AudioSheet; lit while on), with a one-line note under
it: "Adaptive NR: eases off on strong signals and rises as they fade — never past the slider." (Stuart
12-02 chose this shorter form: it fits two lines at phone width) **Never lit while the slider is Off** (b101-nr-auto-ui, Stuart 12-02): the stored/server "on" is
kept and lights again when the slider comes up; a press at Off sends nothing and flashes the slider once (web
`#nr.nrFlash`, app Animated border; reduced motion = a steady outline). The slider is the MAXIMUM;
`VoiceNR::setAuto` makes the strength in use follow the channel SNR (`setChannelSnrDb` ← VibeServer's `sig.snr`,
passband over the noise in the same bandwidth): ≤ 12 dB → the whole slider, ≥ 32 dB → 20 % of it, a raised cosine
between (`autoFactor`, pure, tested). Up τ 0.25 s, down τ 4 s, ≤ ~1 dB of floor per frame, a 0.04 dead band so a steady
station holds still; never above the slider; unknown SNR = the whole slider; off = today's NR exactly (tested
bit-identical). Protocol: the `nr` message gains `auto` (old servers ignore it; a message without it leaves the setting),
hwinfo reports `nrAuto` (absent = not offered → no button), `sig` carries `nrLive` (the strength in use, only while
Adaptive is on) → the badge shows NRnn (the slider % in use), moving on ≥ 5 points or after 1 s settled.
**Stacking**: the broadcast-music hint, its progressive protection and the carrier-aware fade all read the strength IN
USE — strong: light NR with full instrument protection; fading: the slider's NR and the fade eases the hiss down.
Measured (real chain; fixed vs adaptive at the same slider): 6150 strong-passage instruments −3.3 → −1.9 dB at 75 %,
−5.1 → −2.3 at 100 %, level in fades −6.6 → −6.4 / −9.0 → −8.8 dB; 6130 −1.7 → −1.1, −2.4 → −1.3 (fades −7.4 → −7.1,
−10.4 → −9.9). Speech barely moves (pauses pull it straight back up): 5505 −9.6 → −9.0 dB at 75 %.
Not yet: VFO B (its own NR keeps the fixed slider); the in-app local dongle; the app's on-device NR on UberSDR — possible
(UberSDR sends the channel SNR with every audio packet) but that NR is an on/off key at strength 1.0 with no slider.

### The slider's top quarter (strength 1.4 → 2.0)

The app's slider is 20 steps: levels 1–12 = strength 0–1.0, 12–15 = 1.0–1.4, and 15–20 were clamped at 1.4 — the top
quarter did nothing. **Chosen: extend the strength range, not remap it.** Clients still send a strength; levels ≤ 15
(and the web's 0–80 %) send exactly what they always did, levels 15–20 (web 80–100 %) now run on to 2.0. A new server
accepts up to 2.0 (`local_sdr_shim.cpp` clamps, `VoiceNR::setStrength`); an OLD server clamps 2.0 to 1.4 — i.e. behaves
as today; an OLD client never sends more than 1.4 — unchanged on a new server. `nrLevelOfReport` / `nrPercent` are the
exact inverses (test-vfo-dsp, test-nr-roundtrip). Speech at 2.0: ~12–14 dB of noise between words, musical noise no
higher than the old engine's at 1.4 (synthetic LKR 1.81 vs 1.97).

### The MODE + BAND hint (music on AM broadcast)

Rule (`vibe_bands.h` `amBroadcastMusic`, the server's own band table, so one list for server, apps and — through
`bandplan.json` — the web): an AM-family mode (am, sam, sau, sal, ecssu, ecssl, amst) and a frequency inside a band of
this region's table labelled *broadcast* below 30 MHz (LW 148.5–283.5 kHz, MW 526.5–1606.5 — 525–1705 in Region 2 —
and the Article 5 SW broadcast bands). Plumbed: VibeServer per listener (`clientRetune`), VFO B (`ChannelFx::tuned`),
the shared dial (`rxModeDial` + `audioFreq`); the apps' on-device NR via `setNrContext(hz, mode, lat, lon)` →
`vibe_nr_broadcast_music` (same rule; the receiver's position picks the region). While on, blended over ~0.5 s: a
bin's gain may not fall below a spectrally smoothed (±2 bins) Wiener amplitude gain √(ξ/(β+ξ)), β = 1 + 8·strength (the
slider still acts), every gain releases at most 1.6 dB a frame, and the extra depth under speech is off. **Progressive**
(Stuart: "could sacrifice the instruments slightly for more NR at higher levels"): the protection is full up to
strength 0.5 and weakens with the slider (to 30 % of itself), and above strength 1.0 the noise estimate is over-weighted
by up to 3.5 dB (at 2.0) — more hiss out of the music at the top, at a little instrument cost. Off = the
speech curves exactly (re-measured: unchanged). Switching it on and off every 2 s over music: no 10 ms level step
beyond the programme's own (test-voice-clean).

### App path (UberSDR, 12 kHz): old NR2 / old "WebSDR NR" / new (strength 1.0)

The new NR now behaves like the server's at 80 %: ~8.4 dB of noise removed (old NR2: ~1 dB; old WebSDR NR: 19–41 dB,
a gate with heavy musical noise, LKR 2.2–4.2 vs new ≤ 0.9). Clean voice: new 38 dB SNR, WebSDR NR 22.7, NR2 6.0.
CPU 0.010 % vs 0.20 % (NR2) and 3.3 % (WebSDR NR) of a core.

### Noise blanker (12 kHz)

| clip | input segSNR / LSD | old NB | **new NB** |
|---|---|---|---|
| QSO + 100 Hz power-line clicks | 1.72 / 10.18 | 2.97 / 9.05 | **4.77 / 8.10** |
| net + QRN crashes | 24.25 / 1.85 | 24.07 / 1.74 | **24.97 / 1.57** |
| speech + hiss, no impulses (damage, SNR vs its input) | — | 18.1 dB / 36.6 dB | **untouched / untouched (0 repairs)** |

Clicks in a voice's gaps: 98–99 % of their energy removed at 12/24/48 kHz. By design a click inside a loud syllable
that is not 3× the voice around it is left alone.

### CPU (% of one core, 20 ms calls)

| | Mac M5 Pro, NEON | Lenovo i5-11300H, SSE2 | scalar (Lenovo) |
|---|---|---|---|
| new NR, 48 kHz | **0.039** | **0.128** | 0.48 |
| old AudioNR, 48 kHz | 0.060 | 0.183 | — |
| new NR, 12 kHz | **0.010** | **0.033** | 0.13 |
| old NR2 / WebSDR NR, 12 kHz | 0.20 / 3.26 | — | — |
| new NB, 12 kHz / 48 kHz | 0.009 / 0.054 | 0.026 / 0.131 | 0.028 / 0.139 |
| old NB, 12 kHz | 0.017 | — | — |

The scalar path (ARMv6 / plain-i686 builds only) costs more than the old AudioNR did on x86; every shipping build
(arm64, armv7 NEON, x86-64, i386 with -msse2) takes a vector path. The music protection costs ~15 %.

## NB visibility ("cannot tell if it is working") — proposal, not built

- **Server NB**: `RxPipeline` already measures the blanked fraction (`nbRate_`, smoothed) for **both** switches (FM NB
  and the audio-menu NOISE BLANKER / `nbxOn_`), but it is sent only inside the WFM Advanced-RDS message (`nbRate`,
  read by `AdvRdsPanel.tsx` and the web's RDS panel). On every other mode — where the audio-menu NB lives — it never
  leaves the server. Smallest change: add `nbRate` to the per-listener status the client already receives several
  times a second (the S-meter/status message), and show **"NB 3 %"** in small text beside the NOISE BLANKER key while
  it is on (app `AudioSheet`, web `nbxBtn`); "NB 0 %" tells the listener it is armed but finding nothing.
- **Audio NB** (UberSDR): `AudioImpulseBlanker::blankedFraction()` is exposed (C API `vibe_audionb_blanked_fraction`,
  `VibeVoiceClean.blankedFraction()`); a native getter polled at 2 Hz while the NB key is on can show the same
  "NB 3 %" beside the key. Same words and place on every server type.

## Listening files

`/private/tmp/claude-501/-Users-stuey3d-VibeSDR/a72cc054-bf82-4aee-92a8-f464f69c0b1a/scratchpad/nr-listen/` (README
inside): `1_server_AB_per_strength` (old AudioNR vs new at all six slider strengths, three clips),
`2_app_ubersdr`, `3_music` (off / old / without protection / automatic at three strengths, plus the real AM
recording), `4_noise_blanker`. Not yet listened to by a person.

## Literature

- Y. Ephraim, D. Malah, IEEE TASSP 32(6), 1984 (MMSE-STSA, decision-directed a-priori SNR); IEEE TASSP 33(2), 1985 (MMSE-LSA).
- O. Cappé, "Elimination of the musical noise phenomenon with the Ephraim and Malah noise suppressor", IEEE TSAP 2(2), 1994.
- T. Gerkmann, R. C. Hendriks, "Unbiased MMSE-based noise power estimation with low complexity and low tracking delay", IEEE TASLP 20(4), 2012.
- R. Martin, "Noise power spectral density estimation based on optimal smoothing and minimum statistics", IEEE TSAP 9(5), 2001.
- S. V. Vaseghi, P. J. W. Rayner, "Detection and suppression of impulsive noise in speech communication systems", IEE Proc. I 137(1), 1990.
- A. J. E. M. Janssen, R. N. J. Veldhuis, L. B. Vries, "Adaptive interpolation of discrete-time signals that can be modeled as autoregressive processes", IEEE TASSP 34(2), 1986.
- J. Makhoul, "Linear prediction: a tutorial review", Proc. IEEE 63(4), 1975.
- M. Abramowitz, I. Stegun, *Handbook of Mathematical Functions*, §5.1.
- Y. Uemura et al., musical-noise kurtosis-ratio measure, ICASSP 2009.

## Clean-room statement

`voice_clean.{h,cpp}`, `test-voice-clean.cpp`, `test-voice-clean-simd.sh`, `vibe_voice_clean_jni.cpp`,
`VibeVoiceClean.kt` and `VibeVoiceClean.h` were written on this branch from the papers above and our own experiments.
The implementations replaced — the NR/NR2/NB classes in `VibeDSP.swift` / `VibeDSP.kt`, `decoders/audio_nr.{h,cpp}`,
and any UberSDR / WebSDR / KiwiSDR / wdsp source, `nr2.js`, `noise-blanker.js`, `websdr-nr.js` — were never opened,
read, grepped for content or diffed. Their locations came from grepping class names for line numbers; their interfaces
from their callers only (`VibePowerModule.swift`, `VibeStreamService.kt`, `VibeStreamModule.kt`, `local_sdr_shim.cpp`,
`vibe_benchmark_more.h`) and the two Swift/Kotlin files' header comments outside the classes. For measurement they were
copied from git untouched into a scratch directory, compiled, and run as black boxes; the only lines read from
`audio_nr.cpp` were its `#include`s, to supply an include path. **Behaviour matching** used only their measured outputs
(noise level between words and under speech, voice level, segSNR, LSD, musical noise, onsets, latency, step response),
never their code or constants. The server's IQ blanker (`iqclean.cpp`, `vibedsp.h`, `pipeline.cpp` — our own code) was
read for its design ideas, as allowed. The old engines were deleted by whole file.
