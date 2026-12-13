/**
 * ★★★ V12 PAGING (POCSAG and FLEX, AUTO). The phone's own plugged-in radio (its own VibeServer, vibe_paging_run.h, offers
 * `"paging": true` + `pagingModes` in vibeserver.json), and since b104 a VibeServer by its owner's choice "Paging decoder:
 * Off / Admin only / Everybody" (vibe_paging_gate.h) — there the offer comes per socket in hwinfo, only to whoever may run
 * it. ★★★ No offer = no trace: no key, no hint, no tour sentence (Stuart 12-13).
 *
 * ★★ THE MANUAL CHOICES ARE THE SERVER'S DATA (`pagingModes`, AUTO first): one key per entry, so a FLEX receiver later is
 *    more entries and not a new client. Nothing here lists the rates.
 * ★ Nothing paging is kept: no gallery, no file — the text box is the only place a page appears.
 */
import { parseGroupedModes, type GroupedMode } from './autoModes';
export type PagingMode = GroupedMode;

/** `pagingModes` from vibeserver.json, or [] — each {id, label, group} (autoModes.ts: PROTOCOL then RATE rows). */
export function parsePagingModes(v: unknown): PagingMode[] { return parseGroupedModes(v, 16); }

export interface PagingStatus { mode: string; detected: string; pages: number; rate: number; short: boolean }
export function parsePagingStatus(d: any): PagingStatus | null {
  if (!d || typeof d !== 'object') return null;
  return {
    mode: typeof d.mode === 'string' ? d.mode : 'auto',
    detected: typeof d.detected === 'string' ? d.detected.slice(0, 32) : '',
    pages: Number.isFinite(d.pages) ? d.pages : 0,
    rate: Number.isFinite(d.rate) ? d.rate : 0,
    short: d.short === true,
  };
}
/** The status line: what is locked (or that it is listening), the page count, and the narrow-filter warning. */
export function pagingStatusText(s: PagingStatus | null): string {
  if (!s) return 'listening…';
  const head = s.detected ? s.detected : s.mode === 'auto' ? 'listening — AUTO (rate from the signal)' : 'listening';
  const n = s.pages ? ` · ${s.pages} page${s.pages === 1 ? '' : 's'}` : '';
  const w = s.short ? ' · filter narrow: widen NFM to 12.5 kHz or more' : '';
  return head + n + w;
}
/** ★★★ THE LAW (Stuart, 2026-11-16) — shown wherever PAGE is offered or described: the hint under the key, the tour,
 *  About, the R36S's PAGE box. ONE copy: every client reads this (the R36S's paging.h is golden-tested against it). */
export const PAGING_LAW_NOTICE =
  'Decoding pagers is illegal in certain countries \u2014 please check the laws in your country before using it.';
/** ★★★ RECORDINGS ARE SILENT WHILE PAGE RUNS (Stuart, 2026-11-16: "Recording should be silent for pager that way nobody
 *  can record and decode again later"). The ENGINE sends silence on every stream while its paging receiver runs
 *  (vibe_paging_gate.h), so every recorder and record buffer fed from it records silence; raw IQ out is refused. These
 *  are the words — the short one beside REC, the long one under it. */
export const PAGING_REC_SILENT = 'REC \u00b7 silent while PAGE runs';
export const PAGING_REC_NOTE =
  'While PAGE runs, recordings are silent \u2014 the record buffer too \u2014 and raw IQ out is off, so no page can be ' +
  'recorded and decoded later. Normal audio comes back when PAGE stops.';
/** Is REC silent now? Only while PAGE itself runs (APRS mutes the speaker but its audio records as ever). */
export function pagingRecSilent(activeDecoder: string | null | undefined): boolean { return activeDecoder === 'paging'; }
/* ★ beta98-2: no banner while PAGE runs — its mute is the app's own, so PAGE's status line says "audio muted"
 *  (silentDecoder.ts appMuteNote; Stuart 2026-11-29: the banner is for an external mute only). REC says it is silent. */
/** The hint under PAGE, with the client's names for its two rows (the app: protocol / rate; the R36S: PROTOCOL / RATE). */
export function pagingHintFor(protocolRow: string, rateRow: string): string {
  return PAGING_LAW_NOTICE + ' Tune a paging channel in NFM with the filter at 12.5 kHz or wider. AUTO finds the protocol ' +
    'and the rate \u2014 POCSAG 512, 1200 or 2400, or FLEX 1600, 3200 or 6400 \u2014 and names it; if AUTO cannot lock, pick ' +
    `the ${protocolRow} (and for POCSAG the ${rateRow}) below. FLEX names its own speed in every frame. The speaker is ` +
    'muted while PAGE runs and recordings are silent; both come back as they were when you close it. Pages are shown ' +
    'here only \u2014 never saved or sent anywhere.';
}
export const PAGING_HINT = pagingHintFor('protocol', 'rate');
