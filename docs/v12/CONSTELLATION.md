# The constellation + decoder-health view (beta98, 2026-11-28)

Branch `b98-constellation` (off `v12-experimental`). Approved by Stuart 2026-11-28 for beta98. Our own code; nothing read
from SatDump or any other decoder — the look is the house's (the SATELLITE box's keys, the decoder tokens' chart colours).

## What a person sees

A **SIGNAL** card under the decoder's own lines in the SATELLITES panel, for a METEOR LRPT, FUNcube or ORBCOMM pick —
and only there. ★★★ Stuart 11-28: "it should all be handled by the one-stop-shop SATELLITES button" — the satellite decoders
(lrpt, fctlm, orbcomm, xpdr: `src/services/satDecoders.ts`) are in no decoder menu (web, app, handheld), a shared room's one
is never followed into a decoder box, and an older way in (a cached page's key) opens SATELLITES instead (web `satOpenFor`).
The server still decodes them for the satellite engine and the unattended passes.

- the **constellation**: the symbol points the decoder decides on, after timing and carrier recovery, the last six frames
  drawn fading (persistence), faint dashed rings where the clusters should be — **4** for QPSK / OQPSK, **2** for BPSK and
  for ORBCOMM's differential symbol steps (turned onto the I axis);
- **lights** for each stage, named by the server: DEMOD · VITERBI · SYNC · RS (ORBCOMM: DEMOD · SYNC · CHECK — it has no
  convolutional code, so no Viterbi light is drawn). Green = locked, amber = part of the way, dim = not yet;
- the **SNR** now / peak / average, what a decode needs, and the last minute as a sparkline (dashed line = needed);
- the carrier offset (and lock metric), the Viterbi's channel **bit-error rate**, **Reed–Solomon per block** (LRPT's four
  interleaved words, FUNcube's two), frames good / failed (ORBCOMM: packets), and one plain verdict line;
- **?** explains how to read it. SIGNAL folds the card away (remembered per viewer) — and the frames stop.

In the **gallery**, a METEOR pass keeps a **pass record**: its signal each second, which stages held (four lanes), and the
points at the best moment and mid-pass — drawn above its pictures. A pass that decoded **no picture** now leaves a short
readable report in the METEOR list ("METEOR LRPT · no picture — heard, never locked") with the same record above it.

## Wire

- Client → server, decoder socket: `{"type":"constellation","on":true,"points":256}` / `{"type":"constellation","on":false}`
  (`"vfo":"B"` for VFO B's host). Sent when the card is open AND on screen; re-sent after every (re)attach.
- Server → that socket only, ~4 a second: `0xC5 | ver 1 | clusters | scale | u16 n | u16 jsonLen | n × (i8 I, i8 Q) | JSON`.
  The JSON: `dec mod sym snr snrPk snrAvg need off lock ber lk[4] lkn vm rsb fr bad carriers cn hist` (hist once a second).
- Never broadcast, never in the joiner's replay or the gap log, never in the gallery tap. A client that never asked never
  receives the opcode.

## Cost (the 256 MB / Pi 2 rules)

- **Nobody looking: nothing.** `Tap::push` is one relaxed atomic load and a return (0.25 ns a call measured on the M5).
- **Looking:** one symbol in N (N = rate × 0.25 s / points: 70 for LRPT at 256 points) into a fixed 512-point ring (1 KB),
  under a try-lock — the decode thread never waits; if a reader holds the ring the point is dropped and counted.
  test-constellation: 20 M pushes alone 8 ms, with a reader snapshotting 548 k times 19 ms, 10 k dropped.
- **CPU:** the LRPT decoder at 150 kS/s, 512 points: +2.6 % of the decoder (0.68 → 0.70 % of one M5 core).
- **Bandwidth:** measured end to end (the real server, METEOR at 72k): 734–785 bytes a frame at 256 points, 3.7–4.0
  frames a second ≈ **3 kB/s** (≈ 24 kbit/s) while the card is open; 512 points ≈ 1.3 kB a frame ≈ 5 kB/s. Only to the
  sockets that asked; 0 when the card is folded, the box minimised or the tab hidden (each checked: no frame for 3 s).
- **Memory:** 1 KB ring per decoder; the pass record ≤ 1800 s × 3 bytes + ≤ 24 held snapshots × 1 KB; filed record
  ≈ 3–6 KB (a 40 s synthetic pass: 3.2 KB).
- Client: one canvas (Skia: one `Points` primitive) per persistence layer, drawn once per frame; the app's frames go
  `DecoderClient → constellationBus → the card` — never the screen's React state.

## Where

| | |
|---|---|
| `vibe_constellation.h` | the ring (`Tap`), `Health`, the frame, `clusterStats`, `Emitter` (4 Hz + sparkline), `PassRecord` |
| `vibe_lrpt.h`, `vibe_lrpt_fec.h` | the lead demodulator's soft pairs to the tap; FrameSync's re-encoded channel BER (`channelErrors`) and per-word RS counts |
| `vibe_lrpt_run.h` | health, lights, the pass record (a snapshot at each new peak and every 20 s; peak + mid filed at the summary) |
| `vibe_bpsk_rx.h`, `vibe_fctlm.h` | FUNcube: the Costas-normalised points; `FrameDiag` (both RS words + BER) |
| `vibe_orbcomm.h`, `vibe_orbcomm_run.h` | ORBCOMM: the best carrier's differential steps; the packet check as the last light |
| `vibe_decoder_host.h` | `constellation(peer, on, points)` — its own leaf lock, weak peers pruned on send |
| `local_sdr_shim.cpp` | `{"type":"constellation"}` |
| `vibe_bgdecode.h`, `vibe_gallery.h` | the record item (kind `sathealth`), `hl` on the pictures / the no-picture report; `dataKind` keeps records and outlines out of ALL |
| `src/services/constellation.ts` | the clients' parser, words, plan, pass record (shared) |
| web `constellationCard.ts`, `passRecordDom.ts`; app `ConstellationCard.tsx`, `PassRecordView.tsx` | the card and the record |

## Tests

`vibeserver/test-constellation` (the ring, LRPT good / poor / noise, subscribe → silence, the pass record, FUNcube, ORBCOMM,
the cost), `vibeserver/test-constellation-host` (per socket, closed socket pruned, gallery records),
`scripts/test_constellation_app.ts` (the server's own frames and records: test/fixtures/constellation),
`scripts/test-web-constellation.mjs` (end to end through the real server and page: 30 / 0 — four tight clusters at EVM
11.9 dB with every light green on the good clip, a smear at 2.7 dB with every light off on the poor one, ~4 frames a
second, folded / hidden = silence, the gallery's record above a picture and above a no-picture report, 390 px).
★ Headless Edge reports a page HIDDEN a few seconds in — and a hidden page's card rightly stops — so the test page owns
its visibility (`window.__hidden`) and tests both.

## Not done / for Stuart

- Pass records are METEOR's only: FUNcube has its own per-pass telemetry CSV, ORBCOMM its sky plot; both have the live card.
- The transponder finder's FUNcube telemetry (`xpdr`) and the satellite FT8 skimmer have no card.
- Not yet seen on a real pass.
