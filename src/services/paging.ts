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
/** The hint under PAGE, with the client's names for its two rows (the app: protocol / rate; the R36S: PROTOCOL / RATE).
 *  `setsVfo`: the client switches the VFO itself (pagingVfoFor — the app and the web page); the R36S does not, so its hint
 *  (golden-tested against handheld-ui/src/paging.h) still asks for NFM at 12.5 kHz or wider. */
export function pagingHintFor(protocolRow: string, rateRow: string, setsVfo = false): string {
  return PAGING_LAW_NOTICE + (setsVfo
    ? ` Tune a paging channel \u2014 PAGE switches the VFO to NFM at ${PAGING_PASSBAND_KHZ} kHz itself. AUTO finds the protocol `
    : ' Tune a paging channel in NFM with the filter at 12.5 kHz or wider. AUTO finds the protocol ') +
    'and the rate \u2014 POCSAG 512, 1200 or 2400, or FLEX 1600, 3200 or 6400 \u2014 and names it; if AUTO cannot lock, pick ' +
    `the ${protocolRow} (and for POCSAG the ${rateRow}) below. FLEX names its own speed in every frame. The speaker is ` +
    (setsVfo
      ? 'muted while PAGE runs and recordings are silent; the speaker, recordings and the demodulator come back as they ' +
        'were when you close it. Pages are shown '
      : 'muted while PAGE runs and recordings are silent; both come back as they were when you close it. Pages are shown ') +
    'here only \u2014 never saved or sent anywhere.';
}

/* ★★★ b104 PAGE SETS THE VFO (Stuart 12-13: "it needs to auto switch to the correct demodulator … make the VFO the correct
 *  size like we do for other modes"). The engine reads the listener's OWN channel IQ — post-NCO, the dial at DC, cut to the
 *  listener's passband (vibe_paging_run.h; DecoderHost::feedChannelIq, never the wide tap) — so in USB or AM it sees a
 *  one-sided or 10 kHz slice and decodes nothing. Pressing PAGE therefore puts the decoder's VFO (A — the server refuses
 *  PAGE on B) in NFM at PAGING_PASSBAND, the way an M17 / DV ID / DRM pick draws its own channel; closing PAGE puts back
 *  what was there, as the speaker's mute already is — unless the listener has changed the mode or width since.
 * ★★ THE WIDTH: POCSAG and FLEX are 2- / 4-FSK at ±4.5 kHz (FLEX ±4.8) on 12.5 / 25 kHz channels. Carson's rule: POCSAG
 *    2400 = 2·(4.5 + 1.2) = 11.4 kHz, FLEX 3200 baud = 2·(4.8 + 1.6) = 12.8 kHz; ±0.6 kHz more each side holds a pager
 *    transmitter's and a cheap dongle's drift (≈ 4 ppm at 150 MHz). 14 kHz total. It also stays inside the NFM chain band
 *    the default ±5 kHz sits in (vibedsp pipeline.cpp chainBand: 8–16 kHz → a ≈ 48 kHz channel), so switching costs no
 *    chain rebuild of a different shape, and the channel rate stays well above the 24 kHz PAGE wants (paging_status
 *    `short`). */
export const PAGING_DEMOD = 'nfm' as const;
export const PAGING_PASSBAND: readonly [number, number] = [-7000, 7000];
const PAGING_PASSBAND_KHZ = (PAGING_PASSBAND[1] - PAGING_PASSBAND[0]) / 1000;
/** A VFO's demodulator and passband edges (Hz, about the dial). */
export interface PagingVfo { mode: string; lo: number; hi: number }
/** What PAGE sets the VFO to, or null when it is already there. */
export function pagingVfoFor(now: PagingVfo): PagingVfo | null {
  const want = { mode: PAGING_DEMOD, lo: PAGING_PASSBAND[0], hi: PAGING_PASSBAND[1] };
  return now.mode === want.mode && Math.round(now.lo) === want.lo && Math.round(now.hi) === want.hi ? null : want;
}
/** On closing PAGE: the VFO to put back (`was` — what it was before PAGE set it), or null — PAGE changed nothing, or the
 *  listener has since picked another mode or width (theirs wins; nothing is undone under them). */
export function pagingVfoRestore(was: PagingVfo | null, now: PagingVfo): PagingVfo | null {
  if (!was) return null;
  return pagingVfoFor(now) === null ? was : null;
}
export const PAGING_HINT = pagingHintFor('protocol', 'rate', true);

/* ★★★ b104 ONE PAGE, ONE ROW (Stuart 12-13: the PAGE box was one continuous text flow — a long page wrapped into the next
 *  and they ran together). Each page is drawn as its own row: a header (arrival time UTC · protocol · address ·
 *  function / phase) over the message body, indented; rows divided and alternately shaded; a short numeric page sits on
 *  the header's line. The TEXT is unchanged — the web keeps each page's line as the row's textContent ("[POCSAG 1200 ·
 *  1234567 · F3] HELLO\n"), the app keeps decoderText — so copying, CLR and anything reading the text see what they always
 *  did, one page per line. Rows are capped at PAGING_ROWS_MAX, as the lines were. */
export const PAGING_ROWS_MAX = 200;
export interface PageRowView {
  /** "POCSAG 1200 · 1234567 · F3" — the bracket's inside; '' when the line is not a page header. */
  head: string;
  /** The line as sent up to and including "] " ('' when no header) — head + body + "\n" rebuild the line exactly. */
  lead: string;
  /** The message (or "(tone only)"…), without its trailing newline. */
  body: string;
  /** A short numeric page (a call-back number): drawn on the header's line. */
  numeric: boolean;
}
/** One 0x01 line (vibe_paging_run.h PagingRun::line) → its row. */
export function pageRowView(line: string): PageRowView {
  const s = line.replace(/\n$/, '');
  const m = /^\[([^\]\n]{1,80})\] ?/.exec(s);
  const head = m ? m[1] : '', lead = m ? m[0] : '', body = m ? s.slice(m[0].length) : s;
  return { head, lead, body, numeric: body.length > 0 && body.length <= 24 && /^[0-9 \-.*()\[\]U]+$/.test(body) };
}
/** The row's time: when the page arrived here, UTC ("14:02:37Z"). */
export function pagingTimeUtc(ms: number): string {
  const d = new Date(ms), p = (n: number) => String(n).padStart(2, '0');
  return `${p(d.getUTCHours())}:${p(d.getUTCMinutes())}:${p(d.getUTCSeconds())}Z`;
}
/** The app's rows: a page's arrival appended, the oldest dropped past PAGING_ROWS_MAX (append order, as the text). */
export interface PageRow { t: number; line: string }
export function pageRowsAdd(rows: readonly PageRow[], line: string, t: number): PageRow[] {
  const next = [...rows, { t, line }];
  return next.length > PAGING_ROWS_MAX ? next.slice(next.length - PAGING_ROWS_MAX) : next;
}
