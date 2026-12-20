/**
 * digiMsgsStandalone.ts — ★★★ b101 THE AMATEUR MAP's MESSAGES for the map's own window (Stuart 2026-11-30: "is it possible to
 * save the ft8 etc messages and view them in the list on the map with the expand and explain buttons?" — docs/v12/DIGI-MSGS.md).
 *
 * The amateur map's window is about:blank, written as text by its opener (digiMapPage.ts), so it cannot import modules. This
 * file is bundled into ONE plain script, window.VibeDigiMsgs, by scripts/gen-mapchrome-source.mjs (beside the map chrome:
 * web/client/src/generated/digiMsgsSource.ts, DIGI_MSGS_JS, a string the page inlines) — so the window runs the SAME code as
 * everything else, never a copy:
 *   · the list logic — src/services/digiMsgs.ts DigiLogFollower over src/services/avMsgs.ts AvLog (the AIR & SEA map's MESSAGES);
 *   · EXPAND and EXPLAIN — src/utils/spotDetail.ts (the decoder box's spots list) with src/utils/amateurExplain.ts;
 *   · the call's country — src/services/callsignCountry.ts; distance and bearing — src/services/grid.ts.
 * The page owns its state and its fetch (this server's own HTTP — the stations' URL's host — never the Worker).
 */
import { DigiLogFollower, digiMsgWindowS, DIGI_MSGS_PATH, type DigiMsg } from '../../../src/services/digiMsgs';
import { avMsgCeiling, avMsgInWindow, avMsgLabel, avLogCount, avLogEndWords } from '../../../src/services/avMsgs';
import { bearingDeg, type SpotExplainer } from '../../../src/utils/spotDetail';
import { digiMsgRange, digiMsgRowModel } from '../../../src/utils/amMsgs';
import { explainSpot, showRawUnder } from '../../../src/utils/amateurExplain';
import { countryForCallsign } from '../../../src/services/callsignCountry';
import { plainEnglish } from '../../../src/utils/cwVocab';
import { SkimLivePoller, skimLiveUrl, skimRowHtml, SKIM_LIVE_POLL_MS } from './skimLive';

const EXPLAINER: SpotExplainer = { explainSpot, showRawUnder };
const esc = (v: unknown) => String(v == null ? '' : v).replace(/[&<>"']/g, (c) => ({ '&': '&amp;', '<': '&lt;', '>': '&gt;', '"': '&quot;', "'": '&#39;' }[c] as string));

/** Distance (km) and bearing (°) from the receiver to the message's locator (src/utils/amMsgs.ts — the app's too). */
export const rangeOf = (m: DigiMsg, me: { lat: number; lon: number } | null) => digiMsgRange(m, me);

/** One MESSAGES row: the call in its mode's colour, distance and SNR, the message (mode · band · as decoded) and the UTC time;
 *  EXPAND adds the detail line (spotDetailParts) and the message line(s) (spotMsgLines — EXPLAIN's plain English, the message
 *  as decoded under it). The row's key is the message's number; data-call names its station (a tap finds it on the map).
 *  ★ b101 the pieces are src/utils/amMsgs.ts digiMsgRowModel — the app's amateur map draws the same model. */
export function rowHtml(m: DigiMsg, o: { me: { lat: number; lon: number } | null; expand: boolean; explain: boolean }): string {
  const r = digiMsgRowModel(m, { me: o.me, expand: o.expand, explain: o.explain ? EXPLAINER : null, countryOf: countryForCallsign });
  const more = o.expand ? `<small class="dmDet">${esc(r.detail)}</small>`
    + r.lines.map((l) => `<small class="dmMsg${l.kind === 'expl' ? ' dmExpl' : l.kind === 'raw' ? ' dmRaw' : ''}"${l.kind === 'raw' ? ' title="As decoded"' : ''}><bdi>${esc(l.text)}</bdi></small>`).join('') : '';
  return `<div class="trkRow kvRow dmRow${o.expand ? ' dmX' : ''}" role="button" tabindex="0" data-nofocus="1" data-key="${r.key}" data-call="${esc(m.call)}">`
    + `<span class="id"><b><i class="sw" style="background:${r.colour}"></i><span class="nmT">${esc(m.call)}</span>`
    + `<span class="kv">${r.pill.map((t) => `<span>${esc(t)}</span>`).join('<i></i>')}</span></b>${r.second ? `<small class="dmSec">${esc(r.second)}</small>` : ''}${more}</span>`
    + `<span class="rg"></span><span class="ag"><span class="agL">${r.day ? `${esc(r.day)} ` : ''}${esc(r.time)}</span><span class="agS">${esc(r.day || r.time.slice(0, 5))}</span></span></div>`;   // ★★★ 12-18 an older day says which
}

export { DigiLogFollower, digiMsgWindowS, DIGI_MSGS_PATH, avMsgInWindow, avMsgLabel, avLogCount, avLogEndWords };
/* ★★★ 11-30 the LIST's LIVE view (skimLive.ts): the background CW / RTTY skimmers' rows; EXPLAIN = the decoder box's CW / RTTY
 *  reader (src/utils/cwVocab plainEnglish) */
export { SkimLivePoller, skimLiveUrl, skimRowHtml, SKIM_LIVE_POLL_MS, plainEnglish };
/* ★★★ 11-30 a STATION's card (the amateur map, digiMapPage.ts stationCard): the bearing and the call's country, the same code */
export { bearingDeg, countryForCallsign as countryOf };
/** This device's ceiling for the list (src/utils/mapCeiling.ts clientMapRows — 4 096 … 32 768). */
export const ceiling = (): number => avMsgCeiling();
