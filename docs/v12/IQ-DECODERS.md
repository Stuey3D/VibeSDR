# Decoders on the radio's IQ, not the listener's audio (b101-iq-decoders2, 2026-12-02)

> ## ★★★ THE RULE (Stuart, 2026-12-02)
> **On a VibeServer the only processing that runs in the app itself is on-device transcription / translation. Every
> decoder — data modes, CW, digital modes, SELCAL, everything — runs on the server, and on an updated VibeServer it reads
> the radio's IQ (the decoder tap).** The app's on-device, audio-based decoders exist only for **KiwiSDR / Web-888**
> (Kiwi's built-in decoders could not be made to work with us). OpenWebRX and UberSDR run their **own** server-side
> decoders and the app is only a view onto them (unchanged). A VibeServer too old to advertise the capability keeps its
> current behaviour: the server decodes the listener's audio (before NR, notch and squelch).

Stuart's words: *"I'd like to get the wefax/rtty/selcal etc onto IQ path. That would also mean these decoders need 2
operating modes in the app itself: on updated VibeServers where the decoder can run on IQ we do that, and then the auto BW
/ Adaptive NR can be for listener audio only — it's also protected from squelch and any user settings that may break the
audio. The app would also have audio-based versions of these decoders as the compatibility on KiwiSDRs and older
VibeServers etc."*

## Why

Up to b101 a listener-opened WEFAX, SSTV, RTTY, CW, PSK, FT8 … was fed `decoders_.feedSession(c->session, pcm …)` in
`local_sdr_shim.cpp`: the listener's audio **before** their NR / notch / squelch but **after** their channel filter and
AUTO bandwidth. AUTO cut the top lines of a Northwood chart (the title) — `~/Desktop/WEFAX-compare/nr/README.txt`; the
stop-gap was `AutoPassband::setKeep(300, 2700)` while a decoder read the audio, which took AUTO away from the listener.
HFDL, DSC MF/HF, SITOR-A, NAVTEX and SELCAL had already moved to the pipeline's decoder tap in b101 (`vibe_hf_iq.h`).

## Architecture — one mechanism for every decoder

```
 radio IQ ─► RxPipeline cascade ─┬─► listener's channel filter ─► demod ─► AGC ─► AUTO ─► audio ─► NR ─► notch ─► squelch ─► listener
                                 │                                                           │
                                 │                                                           └─ (fallback only) ─► DecoderHost::feed
                                 └─► DECODER TAP (setDecoderTap(±3.2 kHz, flat): the dial at DC, cut BEFORE the channel filter)
                                       └─► DecoderHost::feedChannelIq(wide) ─► decode thread:
                                             ├─ HfIqFront → analytic audio 12 kS/s → HFDL / DSC / SITOR-A / NAVTEX / SELCAL   (b101)
                                             └─ HfIqFront → TapAudio → 48 kS/s audio → decode_() / spots_()                    (this branch)
                                                  WEFAX, SSTV, RTTY (fsk / AUTO), CW, PSK, MFSK/Olivia/Contestia/THOR/…, Hell,
                                                  JTTY, ALE, NCDXF, balloons, time stations, DTMF/5-tone, Single digital spots
```

* **`TapAudio`** (`vibe_hf_iq.h`) — the audio decoders' own fixed receiver on the tap: shift the band's centre to DC, a
  real-tap low-pass (FirDecimator, NEON / SSE), **level** with the audio AGC's own law (`HfIqLevel`: 2 ms attack, 400 ms
  release, setpoint 0.25, ≤ ×256 — the level every decoder was tuned on), back up, real part, ×4 to 48 kS/s
  (RationalResampler, NEON / SSE). The decoders themselves are unchanged — they get 48 kS/s audio as before.
  * band by the dial's mode: **USB / LSB 250–3000 Hz**, 250 Hz edges, Hamming (≥ 53 dB): the other sideband is stopped
    from 0 Hz (measured 67 dB down).
  * **CW (Option A, Stuart 12-02): the window follows the listener's CW filter WIDTH** — centred on the pitch (a carrier
    on the dial is a 600 Hz tone), ± half the width they set, clamped to **±50 … ±450 Hz**; edges as narrow as the window
    (100–250 Hz) so a neighbour just outside is really stopped (±100 Hz stops from ±200 Hz: a carrier 300 Hz away 62 dB
    down). The width is the one the listener SET (`Env::filterHz` → their channel's `bwHz`, the one dial's `vfoBwHz`),
    never AUTO's moving edges; NR, notch, squelch, AGC and AUTO still never touch the decode. VFO B: not told → ±450 Hz.
    * **Floor ±50 Hz, why:** the CW engine (`decoders/cw_skimmer.h`) reads ≈ 47 Hz FFT bins, so ±50 Hz is the tone's own
      bin and one either side — room for a carrier mistuned by half a bin and for keying sidebands up to ~40 WPM (a dit
      rate of ~33 Hz). Narrower would only ring the keying; it cannot separate anything the engine could tell apart.
    * **Ceiling ±450 Hz:** the default CW filter (1200 Hz → ±600) clamps to ±450 — exactly the window the tap used before
      Option A (output bit-identical, tested), so the default behaviour is unchanged.
    * Cost: a narrow window's sharper edges are a longer FIR (±100 Hz ≈ 400 taps at 12 kS/s, ≈ 10 M MAC/s on the decode
      thread) — CW only, only while a narrow filter is set.
  * the sideband / BFO mapping is read from the host's own `rfOfAudio` once a second (as the HF data decoders).
* **Which dials**: `tapAudioMode()` — usb, lsb, cw, cwu, cwl, cwr. AM / SAM / DSB / DRM / FM dials keep the listener's
  audio (an AM envelope or an FM discriminator is a different demodulator; APRS 1200 / SAME / tones live on NFM).
* **DecoderHost** (`vibe_decoder_host.h`):
  * `audioOnTap()` — a decoder that reads audio runs here (anything that set `active_` and is not an HF-data / packet /
    paging / navaid / skimmer run), or Single spots. `decoderTap()` then asks for the flat ±3.2 kHz tap; packet's ±12 kHz
    tap still wins (an NFM dial).
  * `audioTapLive()` — and the dial is SSB / CW and a tap block came in the last 2 s. While true `feed()` returns at once
    (the listener's audio is not even queued) and the decode thread skips any audio block still queued.
  * the decode thread: tap block → `tapAudioLocked_` (under `decMtx_`) → `tapOut_` → `decode_()` / `spots_()` exactly as
    audio, stamped with the tap block's capture UTC (FT8 slots).
  * `inputNow()` — "iq" / "audio", for the ack and the admin row.
  * `audTapRunning()` — the process count; `anyTapRunning()` includes it, so the router passes tap blocks on.
* **Shim** (`local_sdr_shim.cpp`):
  * the tap is set where packet's / HF data's was (`pktTapSync` via `navWideSync`), now also after a spots
    subscribe / unsubscribe;
  * **AUTO's 300–2700 Hz keep** — `decoderNeedsAutoKeep()`: released whenever the host's decoders read the tap (the keep
    only ever acted on SSB, which is exactly what the tap serves); **kept** only where decoders still read the audio
    (an Icom — no IQ). *Justification:* the keep was the stop-gap for decoders on the audio; with nothing reading SSB
    audio it would only take AUTO away from the listener, which is what Stuart asked to end. The ≤ 2 s before the first
    tap block are read from the audio unkept (a decoder starts on noise-to-signal anyway).
  * the attach ack carries `"input":"iq"|"audio"`; `{"type":"decoder_input","input":…}` follows when the dial's mode
    changes it (never kept in the gap log). Older clients ignore both.
* **Background VFOs** (`vibe_bgdecode.h`) are unchanged: their pipelines have no listener processing; HFDL / DSC /
  SITOR-A / NAVTEX already read the tap there.

## The capability (versioned)

`hwinfo` (the spectrum socket) and `vibeserver.json`'s radio capabilities (`vsTunableJson`, what the app's probe reads):

```json
"decoderInput": {
  "v": 1,
  "iq": ["fsk","wefax","sstv","time","msf","dcf77","rwm","wwv","wwvb","jjy","tdf","cw","psk","mfsk","olivia","thor","hell",
         "jtty","ncdxf","balloon","tones","ale","same","aprs","fctlm","spots",
         "hfdl","dsc","sitora","navtex","selcal",
         "cwskim","pskskim","rttyskim","lrpt","orbcomm","xpdr","vor","sarsat" (+ "paging" where this process may run it)],
  "tapModes": ["usb","lsb","cw","cwu","cwl","cwr"],
  "hf": ["hfdl","dsc","sitora","navtex","selcal"]
}
```

Reading it (`src/services/decoderInput.ts decoderPath`): an extension in `iq` reads IQ — the `hf` ones on any dial but
FM, the tap-audio ones on a `tapModes` dial, the rest (own IQ slices: skimmers, LRPT, ORBCOMM, VOR …) always. Absent =
an older server. The attach ack's `input` is authoritative for the running decoder.

## Fallback matrix — decoder × server type × path

| decoder | VibeServer ≥ b101-iq-decoders2, USB/LSB/CW dial | same, FM / AM dial | older VibeServer | phone's own radio, rtl_tcp, SpyServer (the app's in-process VibeServer engine) | UberSDR | OpenWebRX | KiwiSDR / Web-888 | FM-DX |
|---|---|---|---|---|---|---|---|---|
| WEFAX, SSTV, RTTY, CW (one signal), PSK (one signal), MFSK / Olivia / Contestia / THOR / DominoEX / MT63, Hell, JTTY, ALE, NCDXF, balloons, time stations, Single digital spots (FT8/FT4/JS8/WSPR …) | **server, IQ** (TapAudio) | server, audio (pre-NR) | server, audio (pre-NR, post-AUTO) | as a VibeServer | server's own | server's own | **on-device, audio** | — |
| APRS 300 Bd (HF) | server, IQ | — | server, audio | as a VibeServer | own | own | on-device | — |
| APRS 1200 / SAME / DTMF-5-tone (NFM) | — | server, audio (9600/AUTO packet: IQ) | server, audio | as a VibeServer | own | own | on-device | — |
| NAVTEX, SELCAL, DSC MF/HF, SITOR-A, HFDL | server, IQ (HfIqFront, b101) | IQ on AM; audio on FM (SELCAL, VHF DSC) | server, audio | as a VibeServer | own | own | on-device | — |
| CW / PSK / RTTY skimmers, Band spots, LRPT, ORBCOMM, transponder finder, VOR / ILS, 406 MHz, paging | server, IQ (own slices — unchanged) | server, IQ | server, IQ (unchanged) | as a VibeServer | own | own | on-device where offered | — |
| transcription / translation | **on-device** (the one exception) | on-device | on-device | on-device | on-device | on-device | on-device | — |

* "server's own" = UberSDR's audio extensions / OpenWebRX's secondary demodulators: **the app is only a view** (kept
  exactly as is).
* "on-device" for a Kiwi = the app's in-process decoder service (`VibeLocalSDR.startDecoderService` + `feedDecoderPcm`,
  the same C++ decoders, fed the Kiwi's audio) — started **only** when `isKiwi` (SDRScreen), never on a VibeServer.
* An **older VibeServer** keeps the current behaviour (server-side, the listener's audio before NR / notch / squelch).
  That is better than decoding on the phone would be: the phone hears the audio after the listener's NR, squelch and the
  codec.

### Audit: anything the app decodes on-device while connected to a VibeServer?

Checked (`scripts/test_decoder_input.ts` pins the first two):
* the on-device decoder service is started only for a Kiwi (`SDRScreen`: `if (!isKiwi) { setDecoderBase(baseUrl); return; }`);
* no VibeServer / UberSDR / OpenWebRX adapter feeds `feedDecoderPcm`;
* `DecoderClient` on a VibeServer only opens the server's `/ws/dxcluster` and renders what the server sends;
* the only on-device processing on a VibeServer is speech transcription / translation ("Starting on-device speech…").
* **Nothing to move.** Every decoder the app offers on a VibeServer already exists server-side.

The web client (`web/client/src/decoders.ts`) is the same: it only attaches server extensions (`audio_extension_attach`)
and draws their frames, so it gets the IQ path from the server with no change. It ignores `input` / `decoder_input`.

## The app's dual mode

`src/services/decoderInput.ts` — `parseDecoderInput`, `decoderPath`, `serverExtOf`; `sdrTypes` carries the probe's
`decoderInput`; `DecoderClient` reads the ack's `input` and `decoder_input` (`onInput`); `SDRScreen` works the path out at
every attach and writes it to the protocol log. **No setting** — automatic.

**No indicator drawn** (justified): the decoder box looks and behaves the same on either path, and on the IQ path the
listener's NR / AUTO / squelch simply stop affecting it — there is nothing for the listener to do differently, so a badge
would be chrome without an action. The path is in the protocol log (diagnostics) for support.

## What moved

* WEFAX, SSTV, RTTY (fsk + AUTO), CW one-signal, PSK one-signal, MFSK family, Hell, JTTY, ALE, NCDXF, balloons, time
  stations, DTMF / 5-tone, APRS 300, Single digital spots: listener audio → decoder tap (TapAudio) on SSB / CW dials.
* VHF DSC, SAME, APRS 1200: they now ask for the tap too (they are audio decoders), but their dial is NFM, so they keep
  reading the audio — the tap costs one short FIR there. (Accepted for one mechanism; `decoderTap()` cannot see the mode.)
* AUTO's 300–2700 Hz keep: released while the decoders read the tap.

### Known trade-offs
* **CW one-signal** (resolved by Option A): a listener who narrows the CW filter to pick one carrier narrows the decoder's
  window with it (≥ ±50 Hz); the default filter keeps ±450 Hz.
* **PSK one-signal** still uses the listener's passband centre as its cursor (a parameter, sent at attach), not as a filter.
* **Mode changes** mid-decode switch the input (≤ 1 s to notice; `decoder_input` tells the box).

## Tests and results (2026-12-02, M5 Pro)

| test | result |
|---|---|
| `test-iq-audio` (new, in run-tests) | all pass: TapAudio level −12.3 dBFS (setpoint −12.0); other sideband 67 dB down; CW band 600 ± 450 Hz; every audio decoder + Single spots asks for the flat tap and gives it back, skimmers don't; **PSK31 through a host on USB and on LSB decodes the tap's station, NOT a different station on the listener's audio, NOT a 10 dB louder one on the other sideband**; NFM dial and no-tap fall back to the audio |
| `test-iq-audio` — CW Option A | 200 Hz filter → window 600 ± 100 Hz, a carrier 300 Hz away 62 dB down; clamps ±50 / ±450; default 1200 Hz filter = the old ±450 window, output identical; **through a host: two CW stations 300 Hz apart on the tap — a 200 Hz filter on G4ABC spots G4ABC and never hears DL1XYZ; the default filter (and VFO B, not told) decodes and spots both** |
| `test-iq-host` (updated) | all pass (VHF DSC and RTTY now ask for the tap) |
| `scripts/test-iq-audio-wefax.sh` — Northwood 4610 kHz, 700 s, the server's per-listener RxPipeline | ref (fixed, NR off, audio) 1290 lines · **old** (AUTO, audio): **dLine 9 (title lost), corr 0.9758** · **tap** (AUTO + **NR 100 %** + a chattering squelch on the audio, decoder tap): **dLine 0 (header intact), corr 0.9902**, PSNR 30.9 dB, edges 97.8 % |
| SELCAL, Shannon 4651 kHz, 45 min (`test-iq-decoders --dec selcal`, `TIQ_AUTO=1` = listener AUTO on in the chain) | tap 14 / 14 both ways; **tap output byte-identical** AUTO off vs on (audio path 13) |
| NAVTEX 518, 20 min (`--dec navtex`) | tap 12 NNNN both ways; **tap output byte-identical** AUTO off vs on (the audio path's text differs) |
| RTTY | no IQ recording of RTTY exists here (rtty-nr-on is a WAV); RTTY rides the identical TapAudio → decode_ path the PSK host test proves, and its decoder is unchanged |
| `scripts/test_decoder_input.ts` (new, in run-tests) | 40 / 40: capability present / absent / unversioned / future; every server type; dial modes; the on-device audit |
| `tsc --noEmit -p tsconfig.json` (root) | 45 errors, all the known TS2591 |
| shim | `local_sdr_shim.cpp` compiles (`-fsyntax-only`, the Mac CMake flags) |

**CPU per listener** (WEFAX lane, per second of signal, M5 Pro): pipeline 1.7 → 2.1 ms/s with the tap (the tap FIR — this
figure also carries the NR the test lane runs, so it is an upper bound); decode thread 0.63 → 0.99 ms/s (TapAudio:
~160-tap complex FIR at 12 kS/s + the ×4 interpolator, ≈ 4 M MAC/s). SELCAL: pipeline with the tap 0.13–0.15 % of a core.
On a Pi 2 (~15–20× slower per core) that is about 0.6–0.8 % of a core per decoding listener, on the decode thread (each
listener's host has its own thread — the listener-per-thread rule), never on the listener's DSP thread. Not yet measured
on the Lenovo (x86) or a Pi.

## Not done / next
* x86 (Lenovo) and Pi CPU figures; an end-to-end `test-server-*.mjs` against a built vibeserver (the attach ack's
  `input`, a WEFAX on a listener with AUTO + NR through the real shim).
* The web client could show the same protocol-log line; it needs nothing to work.
