# The app's one signal-meter model (b101-sigbar, 2026-12-05)

Audit: `VibeSDR-b101-audits/audit-controls.md` row #32 / item 14 (app bar topped out ~3 dB above the web's mark).
Stuart: "signal bar in the app has to work over multiple different server types but it also has to correctly drive things
like the squelch on the VibeServers and correctly trigger the correct adaptive NR AGC etc."

## RESUME HERE

Built and committed on `b101-sigbar`. Owed: the device checks below. Nothing on the server or the web changed.

## The model — `src/constants/sigMeterModel.ts`

Bar maps (`SigBarMap`, `sigBar.ts`): `'level'` (replaces `'dbfs'` + `'owrx'`) = `sScaleNorm`, the web's `barNormOf`;
`'snr'` / `'snrpk'` = `sigNorm`; `'dbf'` = FM-DX (untouched).

| Backend (`meterBackendOf`) | Level on the bar (+ trim, + `sig.cal`) | SNR bar? | Squelch gate (units sent) |
|---|---|---|---|
| `vibe` — VibeServer, own radio, rtl_tcp, SpyServer | `sig.chan` raw dBFS + cal | yes (`snrpk` where sent) | level: RAW dBFS → `setSquelchVfo('A')` |
| `kiwi` | S-meter dBm | no (forced S-meter) | level: dBm (app-side gate) |
| `owrx` | S-meter mapped to dBm (`owrxSmeterCal.ts`) | no | level: `squelch_level` in mapped dBm (adapter → raw) |
| `icom` | the radio's S-meter dBm | no | none (the radio squelches) |
| `ubersdr` | radiod baseband power | yes (`snr`) | SNR: `min_snr = T + 10·log10(filter width)` (`uberSnrGateWire`), re-sent on width change |

A gate in the other quantity than the bar goes through `floor` = level − displayed SNR (EMA 0.1, frozen under a finger):
level gate on an SNR bar → `sigNorm(thr − floor)`; SNR gate on a level bar → `sScale(thr + floor + vg)`.
The VFO A/B rows are always level bars; each row drags its own map (`onSquelchDragA` / `onSquelchDragB`).
Auto squelch sends its threshold directly through `applySqlThr` (no bar-position round trip); its line uses `sqlPos`.

Not touched: Adaptive NR / AGC decide server-side on `sig.snr`; the app never sends a meter figure to the server.
`snrShowDb` (`sig.snrPk`) feeds only the readout, the bar, the watch and the squelch line's place.

Not shared (report only): the handheld (`handheld-ui/src/app_impl.h`) draws its bar linear −121…−13 dBFS; the watches draw the
phone's 0..1 position with fixed SNR-bar colour stops and send squelch back as a position (so they follow the model).

## Tests

- `scripts/test_sigMeterModel.ts` (110): level map ≡ `sScaleNorm`, exact inverse, per-backend invariant (the fill meets the
  line where the gate flips, drag → value → same line, readout threshold), raw dBFS out on a VibeServer, UberSDR wire.
- `scripts/test_sigBarOvl.ts` (37), `scripts/test_vibeSquelch.ts`, `test_faceplate_meters.ts`, `test_owrxSmeterCal.ts` pass.
- `test_vfoAB.ts` 167/1 — the one failure (BALANCE row order vs "VFO STEREO</Text>") fails the same without this branch.
- Root type-check clean (TS2591 noise only).

## Device checks owed

1. VibeServer, S-meter readout: app bar and web bar side by side on one station — same fill, same S text, same squelch line.
2. VibeServer: drag squelch on the bar to just above the noise → audio closes on noise, opens on a signal exactly as the fill
   crosses the line; the web's line (same server, same listener settings) sits at the same S-unit.
3. VibeServer, SNR readout: the squelch line sits on the SNR bar and moves only a little with the floor; opens at the line.
4. VFO A/B: both rows show level fills; drag each row, the other VFO's gate unchanged; with B selected the main bar's line is B's.
5. Kiwi: the squelch line now sits where the fill opens the gate (it was on a different scale).
6. OpenWebRX: bar on the S scale (noise ≈ S3); AudioSheet slider and the main-bar line agree.
7. UberSDR: SNR squelch on SSB 2.7 kHz and AM 10 kHz opens at the line (both readouts); change the filter with squelch on — still at the line.
8. Icom: no squelch row in the audio sheet; bar on the S scale.
9. Auto squelch on each backend: line tracks, gate opens on voice.
