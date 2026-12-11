/**
 * ★★★ THE DX LOG — one set of rules for the app and the web client (V12, 2026-11-04). docs/v12/DX-SCANNER.md.
 *
 * The server's idle DX scanner (vibe_dxscan.h) keeps what it hears on Broadcast FM and DAB in a log of its own, apart from
 * the bookmarks. Both clients show it the same way: DX only by default (a toggle shows Locals and Suspects), sorted by last
 * heard / first heard / peak signal / times heard, a LIVE NOW badge on what the current or last sweep heard, tap to tune,
 * PROMOTE (the owner) copies it into the normal bookmarks.
 *
 * ★ Nothing here is a setting of the server's: what the scanner sweeps comes back with the list (`scanner`), and whether
 *   the log exists at all is hwinfo `dxLog` — absent on an older server, which then draws no DX LOG key.
 * ★ Text from the air (PS, labels) is only ever put in the page as text, never as HTML.
 */

import { psDisplay } from './psPlaceholder.ts';

export type DxClass = 'dx' | 'local' | 'suspect' | 'provisional';
export type DxSort = 'last' | 'first' | 'peak' | 'times';

export interface DxOpening { start: number; end: number; detections: number; peakSnrDb: number; peakLevelDb?: number; services?: string[]; proof?: string }
export interface DxEntry {
  id: number; band: 'FM' | 'DAB'; key: string; class: DxClass; suspectWhy?: string;
  freqKhz?: number; pi?: string; ps?: string; psVariants?: string[];
  block?: string; eid?: string; ecc?: number; ensemble?: string; services?: { sid: number; label: string }[];
  tii?: { main: number; sub: number };
  /** ★ FM: false for a station logged WITHOUT RDS (PI 0000 — Stuart: "include non RDS stations like a digital HiFi
   *  tuner doing a scan"); stereo = its pilot locked. Absent on an older server (then judged by the PI). */
  rds?: boolean; stereo?: boolean;
  /** ★★ 12-10 FM, a TEF: found by the weak-signal path (programme heard in the noise, cleared of a strong neighbour's
   *  splatter, seen on more than one sweep) — a station with NO RDS that nobody has named. Never a made-up name. */
  unid?: boolean;
  /** ★ FM: which of the scanner's ranges (V12 2026-11-16) — 'oirt' 65.8–74 (30 kHz raster), 'ext' 76–87.5 (Japan / the
   *  Dutch pirates, 50 kHz), 'fm' 87.5–108. Absent on an older server (which only scanned 87.5–108). */
  range?: 'oirt' | 'ext' | 'fm';
  /** ★ V12 2026-11-16: a LOCAL the server has put in its discovered bookmarks. */
  inBookmarks?: boolean;
  firstHeard: number; lastHeard: number; timesHeard: number; presence: number; openings: number; live: boolean;
  peakLevelDb?: number; peakSnrDb: number; promoted?: string;
  openingList?: DxOpening[];
}
export interface DxPage {
  /** ★★ 12-11 the search the server applied (absent: an older server that ignores ?q= — the client filters its page) */
  q?: string;
  ok: boolean; total: number; offset: number; limit: number;
  counts: { dx: number; local: number; suspect: number; provisional: number };
  bootstrap: boolean; bootstrapEnds: number; sweeps: { fm: number; dab: number }; alertSeq: number; now: number;
  entries: DxEntry[];
  scanner?: { on: boolean; bands: string; waitMin: number; raster: number; viewAdmin: boolean; oirt?: boolean; ext?: boolean };
  canPromote?: boolean; error?: string;
}
export interface DxAlert { seq: number; utc: number; id: number; kind: 'new' | 'opening' | string; text: string }

export const DX_PAGE = 25;
export const DX_SORTS: { id: DxSort; label: string }[] = [
  { id: 'last', label: 'LAST HEARD' }, { id: 'first', label: 'FIRST HEARD' },
  { id: 'peak', label: 'PEAK SIGNAL' }, { id: 'times', label: 'TIMES HEARD' },
];

export interface DxQuery { band?: '' | 'FM' | 'DAB'; showLocal?: boolean; showSuspect?: boolean; sort?: DxSort; page?: number;
  /** ★★ 12-11 the SEARCH box (dxMatches): the server returns only what matches, of every class */
  q?: string }
/** The query string for GET /vibeserver/dxlog.json (page is 1-based). */
export function dxQuery(q: DxQuery): string {
  const p: string[] = [];
  if (q.band) p.push(`band=${q.band}`);
  if (q.showLocal) p.push('local=1');
  if (q.showSuspect) p.push('suspect=1');
  if (q.sort && q.sort !== 'last') p.push(`sort=${q.sort}`);
  const sq = (q.q || '').trim().slice(0, 40);
  if (sq) p.push(`q=${encodeURIComponent(sq)}`);
  p.push(`offset=${Math.max(0, ((q.page || 1) - 1) * DX_PAGE)}`, `limit=${DX_PAGE}`);
  return p.join('&');
}
export function dxPageCount(total: number): number { return Math.max(1, Math.ceil(total / DX_PAGE)); }

/** "12:04 UTC" today, else "3 Nov 12:04 UTC" — the log is UTC, as the server keeps it. */
export function dxWhen(t: number, now = Date.now() / 1000): string {
  const d = new Date(t * 1000), n = new Date(now * 1000);
  const p2 = (x: number) => String(x).padStart(2, '0');
  const hm = `${p2(d.getUTCHours())}:${p2(d.getUTCMinutes())} UTC`;
  if (d.getUTCFullYear() === n.getUTCFullYear() && d.getUTCMonth() === n.getUTCMonth() && d.getUTCDate() === n.getUTCDate()) return hm;
  const mon = ['Jan', 'Feb', 'Mar', 'Apr', 'May', 'Jun', 'Jul', 'Aug', 'Sep', 'Oct', 'Nov', 'Dec'][d.getUTCMonth()];
  return `${d.getUTCDate()} ${mon} ${hm}`;
}
/** How long ago, briefly: "now", "4 min", "3 h", "2 d". */
export function dxAgo(t: number, now = Date.now() / 1000): string {
  const s = Math.max(0, now - t);
  if (s < 90) return 'now';
  if (s < 5400) return `${Math.round(s / 60)} min`;
  if (s < 172800) return `${Math.round(s / 3600)} h`;
  return `${Math.round(s / 86400)} d`;
}

/** The row's left column: "98.8" (MHz), "69.80" (OIRT — always two decimals on its 30 kHz raster), "86.65" (off the
 *  100 kHz raster) or "12D". */
export function dxWhere(e: DxEntry): string {
  if (e.band !== 'FM') return e.block || '';
  const khz = e.freqKhz || 0;
  const oirt = e.range === 'oirt' || (!e.range && khz > 0 && khz < 75000);
  return (khz / 1000).toFixed(oirt || khz % 100 ? 2 : 1);
}
/** The row's title: the PS (or the PI) on FM; the ensemble (or its EId) on DAB. */
/** An FM station logged without RDS (no PI to show). */
export function dxNoRds(e: DxEntry): boolean { return e.band === 'FM' && (e.rds === false || e.pi === '0000'); }
export function dxTitle(e: DxEntry): string {
  // ★ An encoder-default PS ("* RDS *") is shown as received, labelled "(No Station Name)" — psPlaceholder.ts (12-03)
  if (e.band === 'FM') return psDisplay(e.ps) || (dxNoRds(e) ? (e.unid ? 'Unidentified' : 'No RDS') : `PI ${e.pi}`);
  return (e.ensemble || '').trim() || `EId ${e.eid}`;
}
/** "PS seen: …" — every PS the station sent, placeholders labelled as in the title; '' when it sent only one. */
export function dxPsSeen(e: DxEntry): string {
  if (e.band !== 'FM' || !e.psVariants || e.psVariants.length < 2) return '';
  return `PS seen: ${e.psVariants.map((v) => psDisplay(v) || v).join(' · ')}`;
}
/** The tags beside the title, in order: LIVE NOW, the class (never "DX" — that is the default), PROMOTED. */
export function dxTags(e: DxEntry): string[] {
  const t: string[] = [];
  if (e.live) t.push('LIVE NOW');
  if (e.class === 'local') t.push('LOCAL');
  else if (e.class === 'suspect') t.push('SUSPECT');
  else if (e.class === 'provisional') t.push('BASELINE');
  // ★ a local the server put in its discovered bookmarks reads the same as one the owner promoted
  if (e.promoted || e.inBookmarks) t.push('BOOKMARKED');
  if (e.band === 'FM' && e.range === 'oirt') t.push('OIRT');
  else if (e.band === 'FM' && e.range === 'ext') t.push('EXT FM');
  return t;
}
/** The row's second line: identity, how often, when. */
export function dxSubline(e: DxEntry, now = Date.now() / 1000): string {
  const id = e.band === 'FM'
    ? (dxNoRds(e) ? (e.unid ? 'no RDS · heard in the noise' : e.stereo ? 'stereo · no RDS' : 'mono · no RDS')
       : [`PI ${e.pi}`, e.psVariants && e.psVariants.length > 1 ? `${e.psVariants.length} PS` : ''].filter(Boolean).join(' · '))
    : [`EId ${e.eid}`, e.services && e.services.length ? `${e.services.length} service${e.services.length === 1 ? '' : 's'}` : '',
       e.tii ? `TII ${e.tii.main}/${e.tii.sub}` : ''].filter(Boolean).join(' · ');
  /* ★ "heard in 3443 scans" (Stuart, 2026-11-14: "heard 3443× in 2 openings" was confusing; "the scans completed at the
   *  bottom and heard in x amount of scans is enough"). Openings are still counted and still sort the log. */
  const heard = `heard in ${e.timesHeard} scan${e.timesHeard === 1 ? '' : 's'}`;
  const snr = `peak ${Math.round(e.peakSnrDb)} dB`;
  return [id, heard, snr, `last ${dxWhen(e.lastHeard, now)}`].join(' · ');
}
/** Why it is greyed (a Suspect) — the server's own words. ★★ 12-10 an UNIDENTIFIED catch asks to be named by ear. */
export function dxSuspectLine(e: DxEntry): string {
  if (e.class === 'suspect' && e.suspectWhy) return `Possibly not a real station: ${e.suspectWhy}`;
  if (e.unid && dxNoRds(e)) return 'No RDS, heard in the noise: listen, and if you know it, bookmark it by name.';
  return '';
}

/** What tapping an entry tunes: FM → frequency + WFM; DAB → the block's first service (the block alone when it named none). */
export interface DxTune { kind: 'fm'; hz: number; mode: 'wfm' }
export interface DxTuneDab { kind: 'dab'; block: string; hz: number; sid: number }
export function dxTuneTarget(e: DxEntry): DxTune | DxTuneDab | null {
  if (e.band === 'FM' && e.freqKhz) return { kind: 'fm', hz: e.freqKhz * 1000, mode: 'wfm' };
  // ★ The server sends the block's centre (freqKhz) — no Band III table of our own
  if (e.band === 'DAB' && e.block && e.freqKhz) return { kind: 'dab', block: e.block, hz: e.freqKhz * 1000, sid: e.services && e.services.length ? e.services[0].sid : -1 };
  return null;
}

/** The footer: what is shown, and the baseline while a new server builds it. */
export function dxFooter(p: DxPage, shown: number): string {
  const bits: string[] = [];
  bits.push(`${p.total} shown`);
  const c = p.counts;
  bits.push(`${c.dx + c.provisional} DX · ${c.local} local · ${c.suspect} suspect`);
  if (p.sweeps) bits.push(`${p.sweeps.fm} FM · ${p.sweeps.dab} DAB scans completed`);   // ★ the same word as each row's "heard in N scans"
  // ★ V12 2026-11-16: the FM ranges swept (an older server says nothing: 87.5–108), and where the locals go
  const sc = p.scanner;
  if (sc && sc.on && sc.bands !== 'dab' && (sc.oirt !== undefined || sc.ext !== undefined)) {
    bits.push(`FM ${[sc.oirt ? 'OIRT 65.8–74' : '', sc.ext ? '76–87.5' : '', '87.5–108'].filter(Boolean).join(', ')} MHz`);
  }
  if (c.local > 0) bits.push('locals go into the bookmarks');
  let s = bits.join(' · ');
  if (p.bootstrap) s += ` — building this server's baseline until ${dxWhen(p.bootstrapEnds, p.now)}: everything is marked BASELINE and nothing alerts until then.`;
  void shown;
  return s;
}
/** The empty list, in words. */
export function dxEmptyLine(p: DxPage | null, showLocal: boolean): string {
  if (!p) return 'Could not reach the server.';
  if (p.scanner && !p.scanner.on) return 'The DX scanner is switched off on this radio — its owner can switch it on in Setup.';
  if (!showLocal && p.counts.local > 0) return `No DX yet — ${p.counts.local} local station${p.counts.local === 1 ? ' is' : 's are'} hidden (SHOW LOCALS).`;
  return 'Nothing heard yet — the scanner sweeps while nobody is listening.';
}

/** ★ Per-user alerts (opt-in, this device): which of the server's alerts are new since the last one shown. */
export function dxNewAlerts(alerts: DxAlert[], lastSeen: number): DxAlert[] {
  return alerts.filter((a) => a.seq > lastSeen).sort((a, b) => a.seq - b.seq);
}

/**
 * ★★ 12-11 THE DX LOG's SEARCH (Stuart: "need a way to search frequency as there are so many pages of junk in the 80MHz
 * range"). One rule with the server's dxMatch (vibe_dxscan.h — scripts/test_dxlog_search.ts holds both to one table):
 *   · a FREQUENCY as typed: "97.1", "97.10", "97.100" (MHz — the decimals typed must agree: 97.1 finds 97.100 and 97.15
 *     does not) or the digits without the point, "971" / "97" / "1042" (a prefix of 97100, 104200 — 65810 for OIRT);
 *   · or TEXT anywhere in its name (PS, every PS seen, "Unidentified" / "No RDS"), its PI, a DAB ensemble, service, block or
 *     EId — case ignored.
 * The server searches the WHOLE log (every page, every class); against an older server that ignores ?q= the client
 * filters the page it got with this, so a search never shows a row that does not match.
 */
export function dxMatches(e: DxEntry, query: string): boolean {
  let q = (query || '').toLowerCase().trim();
  if (q.length > 3 && q.endsWith('mhz')) q = q.slice(0, -3).trim();
  if (!q) return true;
  if (/^\d*\.?\d*$/.test(q) && q !== '.' && e.band === 'FM' && e.freqKhz && e.freqKhz > 0) {
    const ip = String(Math.floor(e.freqKhz / 1000)), frac = String(e.freqKhz % 1000).padStart(3, '0');
    const dot = q.indexOf('.');
    if (dot < 0) { if ((ip + frac).startsWith(q)) return true; }
    else {
      let fp = q.slice(dot + 1);
      while (fp.length > 3 && fp.endsWith('0')) fp = fp.slice(0, -1);
      if (q.slice(0, dot) === ip && fp.length <= 3 && frac.startsWith(fp)) return true;
    }
  }
  const has = (s?: string) => !!s && s.toLowerCase().includes(q);
  if (e.band === 'FM') {
    if (has(e.ps)) return true;
    if ((e.psVariants || []).some((v) => has(v))) return true;
    const pi = (e.pi || '').toLowerCase();
    if (pi && pi !== '0000') return has(pi) || has(`pi ${pi}`);
    return !e.ps && has(e.unid ? 'unidentified' : 'no rds');
  }
  if (has(e.ensemble) || has(e.block)) return true;
  if ((e.services || []).some((s) => has(s.label))) return true;
  const eid = (e.eid || '').toLowerCase();
  return !!eid && eid !== '0000' && (has(eid) || has(`eid ${eid}`));
}
