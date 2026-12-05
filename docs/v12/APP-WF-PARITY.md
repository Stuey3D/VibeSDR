# b101 app ↔ web waterfall / gallery parity (branch b101-app-wf, 12-05)

From the audits `audit-gallery-waterfall.md` and `audit-controls.md` (VibeSDR-b101-audits).

## What was done
| Item | Shared module (web + app) | App | Web |
|---|---|---|---|
| Band-crossing banner with Predicted / Actual conditions on a VibeServer | `src/utils/bandCrossing.ts` | `SDRScreen` showBandNotif; `src/services/bandConditions.ts` (60 s cache, no timer, read on arrival + on a crossing) | `main.ts` checkBandCrossing / refreshBandConditions use it |
| Live gallery view stops when its item has finished | `src/utils/galleryLive.ts` liveShouldCheck / liveItemGone | `GalleryLiveView` retryOrGone | `galleryLive.ts` retryOrGone uses it |
| Needle labels "LISTEN 7.174M" / "RF CENTRE 100.000M" | `src/utils/wfMarkerLabels.ts` | `WaterfallView` | `waterfall.ts` |
| FREQUENCY AT POINTER (+ bookmark under pointer) | `src/utils/pointerFreq.ts`, `src/utils/bookmarkHover.ts` | `WaterfallView` pointer events → `PointerFreqTag`; `SDRScreen` wfTapTarget (shared by tap + label); switch in CONTROL CUSTOMISATION under WHEEL (`lsv_ptrFreq`, default ON, offered once a mouse is seen or on a Mac) | `main.ts` cardFreqPlain + label placement use it |
| Map tab counts are real (#60) | — | `SDRScreen` tabN; `MapChrome` figure only when > 0 | (already) |
| SAME empty-window words (#62) | `alertDecoders.ts` SAME_IDLE | `DecoderPanel` | (already) |

## Not done
- #32 signal-bar top (−40 vs "−43 dBFS"): the app bar is linear (dB+130)/90 and the web bar is the S-meter scale
  (sScaleNorm) — different shapes, not one constant; the same map places the squelch line and its drags in ~6 places.
  Needs a decision (adopt sScaleNorm on the app's dBFS bar?) rather than a constant nudge.
- DAB wide-view block hint on hover (the web shows it under the pointer) — not ported; the app's label hides in DAB.

## Tests
`scripts/test_band_crossing.ts` (24), `scripts/test_wf_marker_labels.ts` (7), `scripts/test_pointer_freq.ts` (19),
`scripts/test_gallery_live.ts` (38, +6), `scripts/test_bookmark_hover.ts` still passes. All in run-tests.sh. Root
type-check clean. build-web built clean (header not committed — rebuild after merge).

## RESUME HERE — device checks owed
- iPad + trackpad/mouse, Mac (Designed for iPad), Android + mouse: the pointer label appears, follows, flips at the
  edges, hides on press/drag/leave, matches where a click tunes; the switch appears under WHEEL after the first hover.
  RN 0.86 pointer events (hover) are assumed on for both platforms in the new architecture — confirm on Android.
- Touch: no label, no switch, taps and pans unchanged (the root View now carries pointer handlers).
- VibeServer: cross into 40 m → "… — Conditions: Predicted: … / Actual: … (N dB)"; UberSDR keeps its ft8_snr tail.
- LIVE NOW: open a live item, let it finish while the socket is down → "That is no longer being received" and it stops.
