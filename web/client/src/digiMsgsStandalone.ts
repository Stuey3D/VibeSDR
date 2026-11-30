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
import { spotDetailParts, spotMsgLines, bearingDeg, type SpotExplainer } from '../../../src/utils/spotDetail';
import { explainSpot, showRawUnder } from '../../../src/utils/amateurExplain';
import { countryForCallsign } from '../../../src/services/callsignCountry';
import { gridToLatLon, haversineKm } from '../../../src/services/grid';
import { digiModeStyle } from '../../../src/utils/digiModes';
import { plainEnglish } from '../../../src/utils/cwVocab';
import { SkimLivePoller, skimLiveUrl, skimRowHtml, SKIM_LIVE_POLL_MS } from './skimLive';

const EXPLAINER: SpotExplainer = { explainSpot, showRawUnder };
const esc = (v: unknown) => String(v == null ? '' : v).replace(/[&<>"']/g, (c) => ({ '&': '&amp;', '<': '&lt;', '>': '&gt;', '"': '&quot;', "'": '&#39;' }[c] as string));
const hms = (tS: number) => { const d = new Date(tS * 1000); const p = (n: number) => String(n).padStart(2, '0'); return `${p(d.getUTCHours())}:${p(d.getUTCMinutes())}:${p(d.getUTCSeconds())}`; };

/** Distance (km) and bearing (°) from the receiver to the message's locator; nulls when either end is unknown. */
export function rangeOf(m: DigiMsg, me: { lat: number; lon: number } | null): { km: number | null; brg: number | null } {
  const them = m.grid ? gridToLatLon(m.grid) : null;
  if (!me || !them) return { km: null, brg: null };
  return { km: haversineKm(me, them), brg: bearingDeg(me, them) };
}

/** One MESSAGES row: the call in its mode's colour, distance and SNR, the message (mode · band · as decoded) and the UTC time;
 *  EXPAND adds the detail line (spotDetailParts) and the message line(s) (spotMsgLines — EXPLAIN's plain English, the message
 *  as decoded under it). The row's key is the message's number; data-call names its station (a tap finds it on the map). */
export function rowHtml(m: DigiMsg, o: { me: { lat: number; lon: number } | null; expand: boolean; explain: boolean }): string {
  const st = digiModeStyle(m.mode);
  const colour = /^#[0-9a-fA-F]{3,8}$/.test(st.colour) ? st.colour : '#9fb0c2';
  const r = rangeOf(m, o.me);
  const pill = [r.km != null ? `${Math.round(r.km).toLocaleString('en-GB')} km` : '', `${m.snr > 0 ? '+' : ''}${m.snr} dB`].filter(Boolean);
  // collapsed: mode · band · the message, one line to SCAN; expanded, the detail line says mode and band (no second copy)
  const second = o.expand ? '' : [m.via ? `via ${m.via}` : '', m.mode, m.via ? '' : m.band ?? '', m.msg || m.how || ''].filter(Boolean).join(' · ');
  let more = '';
  if (o.expand) {
    const country = countryForCallsign(m.call);
    more = `<small class="dmDet">${esc(spotDetailParts({ via: m.via, mode: m.mode, band: m.band, grid: m.grid, km: r.km, bearing: r.brg, tMs: m.t * 1000,
        snr: m.snr, dt: m.dt ?? null, rfHz: m.hz, extra: country ? [country] : [] }).map((x) => x.replace(/ /g, ' ')).join(' · '))}</small>`   // ★ a part never breaks inside ("14.0755 MHz")
      + spotMsgLines({ mode: m.mode, msg: m.msg, how: m.how, callsign: m.call }, o.explain ? EXPLAINER : null, countryForCallsign)
        .map((l) => `<small class="dmMsg${l.kind === 'expl' ? ' dmExpl' : l.kind === 'raw' ? ' dmRaw' : ''}"${l.kind === 'raw' ? ' title="As decoded"' : ''}><bdi>${esc(l.text)}</bdi></small>`).join('');
  }
  return `<div class="trkRow kvRow dmRow${o.expand ? ' dmX' : ''}" role="button" tabindex="0" data-nofocus="1" data-key="m:${m.id}" data-call="${esc(m.call)}">`
    + `<span class="id"><b><i class="sw" style="background:${colour}"></i><span class="nmT">${esc(m.call)}</span>`
    + `<span class="kv">${pill.map((t) => `<span>${esc(t)}</span>`).join('<i></i>')}</span></b>${second ? `<small class="dmSec">${esc(second)}</small>` : ''}${more}</span>`
    + `<span class="rg"></span><span class="ag"><span class="agL">${esc(hms(m.t))}</span><span class="agS">${esc(hms(m.t).slice(0, 5))}</span></span></div>`;
}

export { DigiLogFollower, digiMsgWindowS, DIGI_MSGS_PATH, avMsgInWindow, avMsgLabel, avLogCount, avLogEndWords };
/* ★★★ 11-30 the LIST's LIVE view (skimLive.ts): the background CW / RTTY skimmers' rows; EXPLAIN = the decoder box's CW / RTTY
 *  reader (src/utils/cwVocab plainEnglish) */
export { SkimLivePoller, skimLiveUrl, skimRowHtml, SKIM_LIVE_POLL_MS, plainEnglish };
/* ★★★ 11-30 a STATION's card (the amateur map, digiMapPage.ts stationCard): the bearing and the call's country, the same code */
export { bearingDeg, countryForCallsign as countryOf };
/** This device's ceiling for the list (src/utils/mapCeiling.ts clientMapRows — 4 096 … 32 768). */
export const ceiling = (): number => avMsgCeiling();
