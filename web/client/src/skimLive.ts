/**
 * skimLive.ts — ★★★ 11-30 THE AMATEUR MAP's LIVE VIEW in the map's window (the CW / RTTY skimmers' rows). ★ b101 the poll, the
 * answer's parsing and each row's pieces live in src/services/skimLive.ts (the app's amateur map runs the same code); this
 * file is the web's HTML for a row and the URL beside the MESSAGES', bundled into the window's one plain script
 * (digiMsgsStandalone.ts → window.VibeDigiMsgs).
 */
import { skimRowModel, type SkimRow } from '../../../src/services/skimLive';

export { SKIM_LIVE_PATH, SKIM_LIVE_POLL_MS, SkimLivePoller, skimRows, type SkimRow, type SkimSig } from '../../../src/services/skimLive';

/** The skimlive.json URL beside a digimsgs.json URL (the same host, its own path). '' when there is none. */
export function skimLiveUrl(msgUrl: string): string {
  if (!msgUrl) return '';
  try { const u = new URL(msgUrl); u.pathname = u.pathname.replace(/[^/]*$/, 'skimlive.json'); u.search = ''; return u.href; }
  catch { return ''; }
}

const esc = (v: unknown) => String(v == null ? '' : v).replace(/[&<>"']/g, (c) => ({ '&': '&amp;', '<': '&lt;', '>': '&gt;', '"': '&quot;', "'": '&#39;' }[c] as string));

/** One LIVE row: the call (or — while unconfirmed) in its mode's colour; MHz · band · CW / RTTY · speed or settings · SNR;
 *  heard now / when; the text as it arrives (its end, ellipsised from the left) — EXPLAIN reads it in plain English. */
export function skimRowHtml(r: SkimRow, o: { explain: boolean; plain?: (t: string) => string; now?: number }): string {
  const m = skimRowModel(r, o);
  return `<div class="trkRow kvRow skRow${m.active ? '' : ' gone'}" role="button" tabindex="0" data-nofocus="1" data-key="${esc(m.key)}" data-call="${esc(m.call)}" title="${esc(m.title)}">`
    + `<span class="id"><b><i class="sw" style="background:${m.colour}"></i><span class="nmT${m.call ? '' : ' none'}">${esc(m.call || '—')}</span>`
    + `<span class="kv">${m.kv.map((t) => `<span>${esc(t)}</span>`).join('<i></i>')}</span></b>`
    + `<small class="skTx${m.waiting ? ' wait' : ''} q-${esc(m.q)}"><bdi>${esc(m.shown || '…')}</bdi></small></span>`
    + `<span class="rg"></span><span class="ag"><span class="agL">${m.active ? '● ' : ''}${esc(m.age)}</span><span class="agS">${esc(m.age)}</span></span></div>`;
}
