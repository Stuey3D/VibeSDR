# Gallery SNR + capture health: was it the signal, or us? (beta98, 2026-11-28)

Stuart, looking at a noisy background SSTV picture (Martin M2, 14230 kHz USB, 15:17 UTC on the Pi 500's RSP1B, which was
then dropping ~25 s of IQ a minute from a CPU bug): *"colour coded snr for all gallery items would be useful so i can see if
poor images are us or the signal. on the open image page and the list"*. Then: give every picture the NAVTEX treatment, a
colour strip down its LEFT side, line by line, with the "ours" losses marked in it.

Branch `b98-gallery-snr`, from `v12-experimental` 200ef61f1.

## The record

Each item saved by a beta98 server carries `"cq":{…}` on its index line (`vibe_capture_quality.h` `Quality::json`):

| Key | Meaning |
|---|---|
| `v` | 1 |
| `sm` | the SNR scale (`src/utils/snrColour.ts` `SNR_SCALES` key) |
| `a` `lo` `hi` `n` | mean (of powers) / lowest / highest SECOND, dB; seconds measured |
| `t0` `t1` | received from / to, UTC s |
| `ls` | seconds OUR side lost; by source `lr` (radio driver), `lc` (capture queue), `lb` (background front end), `lt` (IQ slice tap), `ld` (the decoder fell behind) |
| `gp` | holes that reached the DSP |
| `st` `rows` | the strip, base64url, ≤ 256 line groups (bit 7 = we lost capture there; 0–6: 0 = no measure, else dB + 40), spanning `rows` picture lines |
| `lg` `le` | lines received / expected |
| `tg` `tgn` `tgx` `tgs` | the time graph (mean / lowest / highest per point, the same bytes, ≤ 60 points), seconds a point |

Typical size: 700 bytes (a 256-line SSTV picture; a 3000-line chart ~750 bytes). Older items have none: the clients draw
nothing, never a fake value.

## Where the numbers come from

- **SSTV and WEFAX.** A tone meter in the decoder host (`capq::ToneMeter`). It box-averages to 12 kHz, then takes a 256-point
  Hann DFT every 50 ms over the picture's tone band (SSTV 1050–2450 Hz, WEFAX 1350–2450) and a noise band BELOW it
  (250–850 Hz). An SSB filter's top edge would starve an upper band of noise and make a weak signal read strong, so no upper
  band is used. The result is the SNR in 2500 Hz, the same scale `tools/sstv_bench` synthesises at.
  - Accuracy, from `test-gallery-quality`: within ±1.5 dB from 0 to 10 dB. Above ~12 dB the picture's own FM sidebands leak
    into the noise band, so it reads LOW: a ceiling of ~16–18 dB on worst-case random content. It never reads high.
  - Cost: 0.16 ms per second of audio on the M5, ~0.02 % of a core.
  - Threshold 0 dB. From `sstv_bench`: M1, M2, S1 and PD120 hold their SSIM to ~6 dB, fall from 3 dB, halve at 0 dB, and
    give no picture at −6. WEFAX has the same shape (`tools/wefax-bench/wefax_snr_bench`, a 120 LPM chart): flat to 6 dB,
    worse from 3, lines lost at 0 (91 of 120), nothing at −3. On the same audio the meter read 16.5 / 9.6 / 6.0 / 3.2 / 0.4
    for 20 / 10 / 6 / 3 / 0 dB.
- **METEOR LRPT.** The pass's own reading: (S+N)/N from the demodulator's Es/N0, a second's mean (`vibe_lrpt_run.h`).
  Threshold 4 dB (`kNeedDb`). Each 8-line strip is placed by WHEN it landed. A gap strip, never decoded, spans the time
  between its decoded neighbours and takes the worst second in that span. A northbound pass's strip is turned with the
  picture.
- **NAVTEX.** Its own SNR (beta96, 100 Hz bit bandwidth) and our losses.
- **Everything else** (RTTY/CW/PSK/SITOR runs, SSDV pictures, FT8/CW/PSK hour cards): our losses only, no SNR yet.

## "Ours"

Only the seconds a counter says were thrown away (`capq` ledger, one per radio process):

| Source | Where it is counted |
|---|---|
| The radio's library | `noteUsbDrop`, REPORTED drops only (Stuart 11-28): the RSP's inferred holes (SampleSeqWatch) stay out until verified on his Pi 500 |
| Our capture queue overflowing | `enqueueIq*` drop |
| Background decoding's front end | `BgRunner::feedIq` busy and queue drops (background items only) |
| An IQ slice tap | `vibe_wide_tap.h` (only items fed by a slice: LRPT, Band spots and skimmer cards) |
| The decoder host's own queue | `DecoderHost::noteLost_`, "the decoder fell behind" |

≥ 0.5 s (`kOursBadSec`) earns the ⚠ badge. Less is still shown in DETAILS.

## Clients

- **List** (web `captureQualityDom.ts capChipEl`, app `CaptureQuality.tsx CaptureChipInline`): THE SNR chip (the map
  LIST's `.snrChip` / `SnrChip` colours) and ⚠.
- **Open item:** the verdict, then DETAILS: SNR avg/lowest/highest, when received, lines, what was lost and where, and the
  SNR over time (mean line, min–max band, losses shaded, the scale's red/green edges dotted).
- **The strip** beside a picture: runs in fractions of the picture's height, so it lines up row for row at any scale. Grey
  means no measure; black stripes mean we lost capture. Tap it for "Lines 120–127 · 2 dB (red) · capture lost on our side
  here". DOWNLOAD WITH STRIP is `?strip=1` (`vibe_strip_burn.h`, drawn on request, nothing stored).
- **Filters** (`gallery.json ?complete=1&clean=1&q=good|moderate|poor`, from the in-memory table, so there are no extra reads):
  COMPLETE ONLY · NO LOSS ON OUR SIDE · ALL · GOOD · MODERATE · POOR (Stuart 11-28: words, each the item's own per-mode band; `q=good|moderate|poor`, `clean=1`). They are judged on each item's OWN scale (a dB figure
  across modes means nothing). The keys are drawn only when the server answers `"qf":true`.

## Not done (said, not hidden)

- **No SSTV callsign or origin map.** Our SSTV decoder does not decode the FSK ID, so there is nothing to place.
- **No SNR for the text runs, SSDV or the summary cards.** The fsk decoder's 0x08 slices are NAVTEX-only. SSDV packets
  carry no SNR to the tap. Only health is kept.
- **Day logs and standing cards carry nothing.** This covers ISM, NDB, posgal, the APRS/AIS station logs, the DSC day log
  and the ORBCOMM sky plot. A day's "our losses" is not a quality of any one message. Their lines keep their own
  ` · SNR n dB` tokens.
- **Not linked to the satellite pass record.** The pass summary is a log line, not a stored record.
- **Not verified on air.** Only synthetic tests have been run.
