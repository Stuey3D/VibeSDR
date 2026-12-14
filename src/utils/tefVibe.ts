/**
 * tefVibe.ts — a VibeServer-hosted TEF6686 on the app's FM-DX tuner screen (b103, Stuart 12-06: "if it connects to a
 * VibeServer-hosted TEF, gets the same screen as it does now for standard FM-DX").
 *
 * THE WIRE (server: android/app/src/main/cpp/local_sdr_shim.cpp tefStatusJson / tefRdsJson / radioCapsJsonCore; the web
 * reader is web/client/src/tefUi.ts — these parsers are that file's, field for field):
 *   hwinfo  radio: { driver: "tef", tuner: true, noSpectrum: true, ranges: [[lo,hi]…] Hz, fmBw, amBw, … }
 *   {"type":"tef",    freq (Hz), fm, level (dBf), stereo, mono (forced), eq, ims, deemph, agc, antenna, pi, …}
 *   {"type":"tefRds", ps, rt, pi (-1 none), ecc, pty, ptyn, tp, ta, ms, di, ctMin, ctOff, rtpTitle, rtpArtist, longPs,
 *                     afList (kHz), ber}            — FM only; NOT re-sent on AM (the server's tefRdsJson returns "")
 *   {"type":"tef_control", bw | ims | eq | mono | deemph | agc | antenna | band}   — client → server
 *   GET /bookmarks — the stations the server learned from RDS (bmLearn) + the owner's (services/stations.ts)
 *
 * Pure (type imports only) so scripts/test_tef_vibe.ts runs it under plain node.
 */
import type { FmdxState } from '../services/SDRBackend';
import type { DialStation } from '../components/FmdxDial';

export interface TefStatus {
  freq: number; fm: boolean; level: number; stereo: boolean; mono: boolean;
  bw: number; bwKhz: number; eq: boolean; ims: boolean; deemph: number; agc: number; antenna: number; pi: number;
  /** ★★★ 103-2 the web's readout fields (tefUi.ts): multipath / ultrasonic noise %, the PI's doubt, RDS groups (all / bad). */
  wam: number; usn: number; piDoubt: number; groups: number; groupsBad: number;
  /** ★★ 12-12 the server's real-carrier verdict (b103+ "carrier"); null = an older server (the web's st.carrier). */
  carrier: boolean | null;
  /** ★★ 12-14 the receiver's link (XDR answering), why not, and the line-in's fault — the web's st.link / linkWhy /
   *  audioProblem (tefUi.ts renderReadout's notice line). */
  link: boolean; linkWhy: string; audioProblem: string;
  /** ★★ 12-14 the SNR Adaptive NR decides on — the server's estimate (`nrSnr`, only while the link is up); NaN = none.
   *  The web's readout SNR on a TEF (tefUi.ts tefSnrEst). */
  nrSnr: number;
}
export interface TefRds {
  ps: string; rt: string; pi: number; ecc: number; pty: number; tp: number; ta: number; afList: number[];
  rtpTitle: string; rtpArtist: string;
  /** ★★★ 103-2 the web's readout fields: PTYN, music/speech, DI, clock time (minutes since UTC midnight + half-hour offset), Long PS. */
  ptyn: string; ms: number; di: number; ctMin: number; ctOff: number; longPs: string;
  /** ★★ 12-08 RadioDNS programme info the server follows for this PI (vibeserver/radiovis.h) — `"prog":{img,text}` on
   *  tefRds only while there is something; null otherwise (the web's lazy/tefRadioVis.ts reads the same). */
  prog: { img: string; text: string } | null;
}
export interface HzRange { lo: number; hi: number }

/** hwinfo `radio` says: a TEF6686 tuner (no spectrum). Anything else — every older server — is not. */
export function isTefRadio(radio: unknown): boolean {
  const r = radio as Record<string, unknown> | null;
  return !!r && typeof r === 'object' && r.driver === 'tef';
}

/** The receiver's whole reach from hwinfo `ranges` ([[lo, hi], …] Hz) — as the FM-DX screen's owner-limit evidence. */
export function tefReach(radio: unknown): HzRange | null {
  const rs = (radio as { ranges?: unknown } | null)?.ranges;
  if (!Array.isArray(rs)) return null;
  let lo = Infinity, hi = -Infinity;
  for (const r of rs) {
    if (!Array.isArray(r)) continue;
    const a = Number(r[0]), b = Number(r[1]);
    if (!(a > 0) || !(b > a)) continue;
    lo = Math.min(lo, a); hi = Math.max(hi, b);
  }
  return Number.isFinite(lo) && Number.isFinite(hi) ? { lo, hi } : null;
}

/** ★★ b103 THE ANTENNAS A VIBESERVER TEF CAN BE SWITCHED BETWEEN — the server's EXTERNAL antenna switch (the owner's MQTT
 *  relays, g_ext in local_sdr_shim.cpp vsExtAntennaFields), which hwinfo publishes for every radio as `antennas` (names),
 *  `antenna` (the selected one) and `antennaSwitch`. As the FM-DX screen's ANTENNA row takes it: [{ id, name }], id = the
 *  list position (the screen's key; the server is told the NAME). Names only — anything else is not a list. Fewer than
 *  two → [] (no row: a single socket is nothing to choose, AGENTS.md). */
export function tefAntennas(radio: unknown): Array<{ id: number; name: string }> {
  const r = radio as { antennas?: unknown } | null;
  if (!r || !Array.isArray(r.antennas)) return [];
  const out: Array<{ id: number; name: string }> = [];
  r.antennas.slice(0, 16).forEach((a, i) => {
    const name = typeof a === 'string' ? a.replace(/[\u0000-\u001f\u007f]/g, ' ').trim().slice(0, 48) : '';
    if (name) out.push({ id: i, name });
  });
  return out.length >= 2 ? out : [];
}

const num = (m: Record<string, unknown>, k: string, d: number) => (Number.isFinite(Number(m[k])) && m[k] !== null && m[k] !== '' ? Number(m[k]) : d);
const str = (m: Record<string, unknown>, k: string, max: number) =>
  // ★ Off-air text is untrusted: control characters out, length capped.
  String(m[k] ?? '').replace(/[\u0000-\u001f\u007f]/g, ' ').slice(0, max);

export function parseTefStatus(m: Record<string, unknown>): TefStatus {
  return {
    freq: num(m, 'freq', 0), fm: m.fm === true, level: num(m, 'level', -99), stereo: m.stereo === true, mono: m.mono === true,
    bw: num(m, 'bw', 0), bwKhz: num(m, 'bwKhz', -1), eq: m.eq === true, ims: m.ims === true, deemph: num(m, 'deemph', 50),
    agc: num(m, 'agc', 0), antenna: num(m, 'antenna', 0), pi: num(m, 'pi', -1),
    wam: num(m, 'wam', -1), usn: num(m, 'usn', -1), piDoubt: num(m, 'piDoubt', -1), groups: num(m, 'groups', 0), groupsBad: num(m, 'groupsBad', 0),
    carrier: typeof m.carrier === 'boolean' ? m.carrier : null,
    link: m.link === true, linkWhy: str(m, 'linkWhy', 200).trim(), audioProblem: str(m, 'audioProblem', 200).trim(),
    nrSnr: m.nrSnr == null || m.nrSnr === '' ? NaN : num(m, 'nrSnr', NaN),
  };
}
export function parseTefRds(m: Record<string, unknown>): TefRds {
  return {
    ps: str(m, 'ps', 16), rt: str(m, 'rt', 64), pi: num(m, 'pi', -1), ecc: num(m, 'ecc', 0), pty: num(m, 'pty', -1),
    tp: num(m, 'tp', -1), ta: num(m, 'ta', -1),
    afList: Array.isArray(m.afList) ? (m.afList as unknown[]).map(Number).filter((x) => Number.isFinite(x) && x > 0).slice(0, 32) : [],
    rtpTitle: str(m, 'rtpTitle', 64), rtpArtist: str(m, 'rtpArtist', 64),
    ptyn: str(m, 'ptyn', 8), ms: num(m, 'ms', -1), di: num(m, 'di', -1), ctMin: num(m, 'ctMin', -1), ctOff: num(m, 'ctOff', 0),
    longPs: str(m, 'longPs', 32),
    prog: parseProg(m.prog),
  };
}
/** The `prog` object: an https / http image URL and a line of text, both untrusted. */
function parseProg(p: unknown): { img: string; text: string } | null {
  const o = p as { img?: unknown; text?: unknown } | null;
  if (!o || typeof o !== 'object') return null;
  const img = typeof o.img === 'string' && /^https?:\/\/[^\s]{4,500}$/i.test(o.img) ? o.img : '';
  const text = typeof o.text === 'string' ? o.text.replace(/[\u0000-\u001f\u007f]/g, ' ').trim().slice(0, 200) : '';
  return img || text ? { img, text } : null;
}
/** Hosts measured (2026-12-08) to serve the same image over https — the web's tefProgUrl. */
const HTTPS_OK = /(^|\.)(bbci\.co\.uk|bbc\.co\.uk|musicradio\.com)$/i;
export function tefProgUrl(u: string): string {
  const m = /^http:\/\/([^/:?#]+)(.*)$/i.exec(u);
  return m && HTTPS_OK.test(m[1]) ? 'https://' + m[1] + m[2] : u;
}
/** ★★ 12-08 the RadioDNS NOW row repeats nothing: hidden when the text IS the radiotext or RT+ line (case, spacing aside). */
export function progTextShown(text: string, rt: string, rtPlus: string): boolean {
  const n = (t: string) => t.replace(/\s+/g, ' ').trim().toLowerCase();
  return !!n(text) && n(text) !== n(rt) && n(text) !== n(rtPlus);
}

const piHex = (pi: number) => (pi >= 0 && pi <= 0xffff ? pi.toString(16).toUpperCase().padStart(4, '0') : '');

/** The FM-DX screen's state from the TEF's. `rds` is dropped when it belongs to another frequency or the receiver is on
 *  AM (the server stops sending tefRds there, so the last FM station's would otherwise stay on screen). */
export function tefFmdxState(st: TefStatus, rds: TefRds | null, rdsFreq: number, users: number,
                             iso?: (ecc: number | undefined, pi: string) => string): FmdxState & { mono: boolean } {
  const r = rds && st.fm && rdsFreq === st.freq ? rds : null;
  const pi = piHex(r && r.pi >= 0 ? r.pi : st.fm ? st.pi : -1);
  const ps = r?.ps.trim() ?? '';
  const rt = r?.rt.trim() ?? '';
  return {
    freqHz: st.freq,
    sig: st.level,
    stereo: st.fm && st.stereo,
    rds: !!(ps || rt || pi),
    pi, ps, rt,
    pty: r && r.pty >= 0 ? r.pty : 0,
    tp: r?.tp === 1, ta: r?.ta === 1,
    af: (r?.afList ?? []).map((k) => k * 1000),   // kHz on the wire, Hz in FmdxState
    users: Math.max(0, users),
    countryIso: iso && pi ? (iso(r && r.ecc > 0 ? r.ecc : undefined, pi) || undefined) : undefined,
    eq: st.eq, ims: st.ims, ant: st.antenna,
    mono: st.mono,
    bwKhz: st.bwKhz > 0 ? st.bwKhz : undefined,
    piSure: st.fm && st.pi >= 0 && st.piDoubt <= 0,
    carrier: st.carrier, usn: st.usn,
    prog: r?.prog ?? null,
    tef: { bw: st.bw, deemph: st.deemph, agc: st.agc, link: st.link, why: tefWhy(st), nrSnr: st.nrSnr,
           piDoubt: st.fm ? st.piDoubt : -1 },
  };
}

/* ★★ 12-14 THE RECEIVER'S OWN CONTROLS ON A VIBESERVER TEF (the web's tefUi.ts tefBwRow + renderControls): BANDWIDTH
 *  (AUTO on FM + the receiver's filters from hwinfo fmBw / amBw), DE-EMPHASIS 50 / 75 / OFF (FM), RF AGC (the owner's).
 *  Sent as {"type":"tef_control", bw | deemph | agc} — the web's sendTefControl, field for field. FM-DX has no such
 *  commands: nothing here is drawn there. */
/** The receiver's filters (Hz) from hwinfo `radio` — fmBw / amBw, as the web's parseTefCaps. */
export function tefCapsBw(radio: unknown): { fmBw: number[]; amBw: number[] } {
  const r = radio as { fmBw?: unknown; amBw?: unknown } | null;
  const nums = (x: unknown) => (Array.isArray(x) ? x.map(Number).filter((n) => Number.isFinite(n) && n > 0) : []);
  return { fmBw: nums(r?.fmBw), amBw: nums(r?.amBw) };
}
/** The BANDWIDTH keys for a band: AUTO (w 0, FM only) then each filter, "16" … kHz — the web's tefBwRow labels. */
export function tefBwKeys(fm: boolean, fmBw: number[], amBw: number[]): Array<{ label: string; w: number }> {
  const list = fm ? fmBw : amBw;
  if (!list.length) return [];
  return [...(fm ? [{ label: 'AUTO', w: 0 }] : []), ...list.map((w) => ({ label: `${w / 1000}`, w }))];
}
/** Which BANDWIDTH key is lit — the receiver's report, never the tap (the web's curBw): on FM its set filter (0 = AUTO);
 *  on AM the set filter when it is one of the list, else the one matching the reported width; -1 = none. */
export function tefCurBw(fm: boolean, bw: number, bwKhz: number, list: number[]): number {
  return fm ? bw : (list.includes(bw) ? bw : (list.find((w) => Math.abs(w / 1000 - bwKhz) < 0.6) ?? -1));
}
/** The DE-EMPHASIS keys (µs; 0 = OFF), the web's order and words. */
export const TEF_DEEMPH: ReadonlyArray<{ us: number; label: string; a11y: string }> = [
  { us: 50, label: '50 µs', a11y: 'De-emphasis 50 microseconds: Europe, Asia, Africa, Oceania' },
  { us: 75, label: '75 µs', a11y: 'De-emphasis 75 microseconds: the Americas and South Korea' },
  { us: 0, label: 'OFF', a11y: 'De-emphasis off, for measuring' },
];
/** The RF AGC thresholds, index 0–3 as the receiver takes them (dBµV) — the web's agcLab. */
export function tefAgcLabels(fm: boolean): string[] {
  return (fm ? ['92', '90', '87', '84'] : ['102', '99', '96', '94']).map((v) => `${v} dBµV`);
}
/** The control messages, exactly the web's h.control({...}) payloads (main.ts sendTefControl adds the type). */
export function tefControlMsg(f: Record<string, unknown>): Record<string, unknown> {
  return { type: 'tef_control', ...f };
}

/** ★★ 12-14 THE NOTICE LINE above the station card — the web's tefUi.ts renderReadout `why`, word for word: the link
 *  first (the receiver not answering, and why), then the line-in's fault; '' when all is well. */
export function tefWhy(st: Pick<TefStatus, 'link' | 'linkWhy' | 'audioProblem'>): string {
  return !st.link ? (st.linkWhy || 'The TEF receiver is not answering') : st.audioProblem ? 'Audio: ' + st.audioProblem : '';
}

/** ★★ 12-14 THE DECK METER on a VibeServer TEF — the web's icomSignal TEF branch (main.ts): S-units on the IARU scale from
 *  the receiver's level (VHF S9 −93 dBm on FM, HF −73 on AM), and SNR = the server's Adaptive-NR estimate (nrSnr). No
 *  reading (link down, or no level yet: below −90 dBf, the server's "none" is −99) → `known` false: the pill is BLANK,
 *  never an SNR figure (main.ts "A TEF with no reading yet"). `hfDb` is the level on the app's S scale (S9 = −73 dB:
 *  constants/meters.ts sMeterText / sigMeterModel sPos), so the app's one S formatter reads the web's S-units. */
export function tefDeckMeter(level: number, fm: boolean, link: boolean, nrSnr: number): { known: boolean; hfDb: number; snr: number } {
  if (!link || !(level > -90)) return { known: false, hfDb: NaN, snr: NaN };
  return { known: true, hfDb: tefSDbOverS9(level, fm) - 73, snr: Number.isFinite(nrSnr) ? nrSnr : NaN };
}

/** The receiver's stations (GET /bookmarks — learned from RDS by the server, and the owner's) as dial names: FM only, as
 *  the web's tefUi knownStations takes them. */
export function serverDialFrom(list: Array<{ frequency: number; name: string; mode?: string; pi?: number; manual?: boolean }>): DialStation[] {
  const out = new Map<number, DialStation>();
  for (const b of list) {
    if (!b || !(b.frequency >= 64e6 && b.frequency <= 108e6) || !b.name || (b.mode ?? 'wfm') !== 'wfm') continue;
    const hz = Math.round(b.frequency / 1e4) * 1e4;
    out.set(hz, { freqHz: hz, name: b.name.trim(), pi: typeof b.pi === 'number' && b.pi >= 0 ? piHex(b.pi) : undefined,
                  // ★ 12-10 the dial's source icon: the owner's saved one (SERVER) or learnt from RDS
                  ...(typeof b.manual === 'boolean' ? { manual: b.manual } : {}) });
  }
  return [...out.values()].sort((a, b) => a.freqHz - b.freqHz);
}

/** ★★ The server's list and this device's own RDS-learned names on one dial. THE SERVER WINS a frequency (within 5 kHz):
 *  it has heard the station on this aerial, with its PI, for every listener — a name this device learned there earlier
 *  (another station, another night) gives way. This device's names elsewhere stay. */
export function mergeServerDial(server: DialStation[], mine: DialStation[]): DialStation[] {
  if (!server.length) return mine;
  const near = (hz: number) => server.some((s) => Math.abs(s.freqHz - hz) <= 5_000);
  return [...server, ...mine.filter((d) => !near(d.freqHz))].sort((a, b) => a.freqHz - b.freqHz);
}

/** The FM step ladder a TEF really lands on: 10 kHz and up (verified 12-06 — T96105 stays on 96.100). */
export function tefFmSteps(steps: number[]): number[] {
  return steps.filter((s) => s >= 10_000);
}

/* ★★★ 103-2 THE ADVANCED RDS READOUT on the app's TEF page (Stuart 12-07: "same as we have here but with our advanced RDS
 *  readout") — row for row the web's tefUi.ts renderRds, so the two say the same thing. Pure (scripts/test-tef-readout.ts).
 *  AF is not a row here: the page already draws the AF keys (tap to tune). */
export const PTY_EU = [
  'None', 'News', 'Current Affairs', 'Information', 'Sport', 'Education', 'Drama',
  'Culture', 'Science', 'Varied', 'Pop Music', 'Rock Music', 'Easy Listening',
  'Light Classical', 'Serious Classical', 'Other Music', 'Weather', 'Finance',
  "Children's", 'Social Affairs', 'Religion', 'Phone In', 'Travel', 'Leisure',
  'Jazz Music', 'Country Music', 'National Music', 'Oldies Music', 'Folk Music',
  'Documentary', 'Alarm Test', 'Alarm',
];
/** dBm from the TEF's dBf, as the receiver's own screen converts it (the web's tefDbm). */
export function tefDbm(levelDbf: number): number { return levelDbf - 10.875 - 10 * Math.log10(75) - 90; }
/** dB over S9 (IARU: −93 dBm above 30 MHz, −73 below) — the web's tefSDbOverS9. */
export function tefSDbOverS9(levelDbf: number, fm: boolean): number { return tefDbm(levelDbf) - (fm ? -93 : -73); }
function sText(db: number): string {   // ★ the web's tefUi.ts sText, exactly
  if (!Number.isFinite(db)) return 'S\u2014';
  if (db >= 1) return `S9+${Math.round(db)}`;
  return `S${Math.max(0, Math.min(9, Math.round(9 + db / 6)))}`;
}
/** ★★ 12-10 a row's KIND picks its colour (the listener's STATION NAME / NOW PLAYING / RDS STATS colours — tefLook.ts):
 *  'ps' the station name (drawn big, the RDS SIGNAL meter beside its key), 'np' now-playing, else a stat. `pct` = the
 *  two quality figures that get a green / amber / red bar each; `rdsq` = what the RDS SIGNAL meter reads. */
export interface TefReadoutRow {
  k: string; v: string; wide?: boolean; kind?: 'ps' | 'np';
  pct?: [number, number];
  rdsq?: { freq: number; groups: number; bad: number };
}
/** ★★ 12-08 the web's order (tefUi renderRds — Stuart: "the STATION NAME and its RADIOTEXT together at the top, the name
 *  bigger and bolder — a radio's display; the technical rows follow"). Long PS / RT+ sit with them. */
/** ★★ 12-11 (Stuart: "signal line wobbles in the app, we fixed this on the client by setting all the readings to their max size")
 *  — the web's fixed slots (tefUi.ts fx): each figure padded to its widest with FIGURE spaces (U+2007, a digit's width — the
 *  app's font is proportional, so a plain space would not hold the slot) and drawn with tabular digits (TunerScreen). */
export const fx = (v: string, w: number) => v.padStart(w, '\u2007');
export function tefReadoutRows(st: TefStatus | null, rds: TefRds | null, rdsFreq: number): TefReadoutRow[] {
  if (!st) return [];
  const out: TefReadoutRow[] = [];
  const add = (k: string, v: string, wide = false, extra?: Partial<TefReadoutRow>) =>
    out.push({ k, v: v || '\u2014', ...(wide ? { wide } : {}), ...(extra ?? {}) });
  const r = st.fm && rds && rdsFreq === st.freq ? rds : null;   // ★ never another frequency's RDS
  if (st.fm) {
    add('PS', r?.ps ?? '', true, { kind: 'ps', rdsq: { freq: st.freq, groups: st.groups, bad: st.groupsBad } });
    add('RADIOTEXT', r?.rt ?? '', true, { kind: 'np' });
    if (r && (r.rtpTitle || r.rtpArtist)) add('RT+ · NOW PLAYING', `${r.rtpArtist}${r.rtpArtist && r.rtpTitle ? ' \u2014 ' : ''}${r.rtpTitle}`, true, { kind: 'np' });
    if (r && r.longPs) add('LONG PS', r.longPs, true, { kind: 'np' });
  }
  const known = st.level > -90;
  add('SIGNAL', known ? `${fx(sText(tefSDbOverS9(st.level, st.fm)), 5)} · ${fx(tefDbm(st.level).toFixed(1), 6)}\u00a0dBm · ${fx(st.level.toFixed(1), 5)}\u00a0dBf · ${fx((st.level - 10.875).toFixed(1), 5)}\u00a0dBµV` : '');
  add(st.fm ? 'MULTIPATH · ULTRASONIC NOISE' : 'CO-CHANNEL · NOISE', st.wam >= 0 ? `${fx(String(st.wam), 3)}\u00a0% · ${fx(String(st.usn), 3)}\u00a0%` : '', false,
      st.wam >= 0 ? { pct: [st.wam, Math.max(0, st.usn)] } : undefined);
  add('IF BANDWIDTH', st.bwKhz > 0 ? `${fx(String(st.bwKhz), 3)}\u00a0kHz${st.fm && st.bw === 0 ? ' (auto)' : ''}` : '');
  if (!st.fm) return out;
  // ★★ 12-14 PI, TP and TA live in the card's HEADER ROW (TunerScreen idPiRow + idAnn) — not twice; M/S keeps its cell.
  //    The web's tefUi.ts renderRdsRows since d8b942e59 (12-12).
  add('PTY', r && r.pty >= 0 ? `${r.pty} · ${PTY_EU[r.pty] ?? ''}${r.ptyn ? ' · ' + r.ptyn : ''}` : '');
  add('M/S', r ? (r.ms === 1 ? 'Music' : r.ms === 0 ? 'Speech' : '') : '');
  add('ECC', r && r.ecc > 0 ? r.ecc.toString(16).toUpperCase().padStart(2, '0') : '');
  add('DI', r && r.di >= 0 ? [r.di & 1 ? 'stereo' : 'mono', r.di & 2 ? 'art. head' : '', r.di & 4 ? 'compressed' : '', r.di & 8 ? 'dynamic PTY' : ''].filter(Boolean).join(', ') : '');
  if (r && r.ctMin >= 0) {
    const hh = String(Math.floor(r.ctMin / 60)).padStart(2, '0'), mm = String(r.ctMin % 60).padStart(2, '0');
    add('CLOCK TIME (CT)', `${hh}:${mm} ${r.ctOff === 0 ? 'UTC' : `UTC${r.ctOff > 0 ? '+' : '\u2212'}${Math.abs(r.ctOff) / 2}`}`);
  } else add('CLOCK TIME (CT)', st.groups ? 'waiting… (sent once a minute)' : '');
  add('BLER', st.groups ? `${fx(String(Math.round((100 * st.groupsBad) / st.groups)), 3)}\u00a0% of ${fx(String(st.groups), 5)} groups` : '');
  return out;
}

/** ★★ 12-08 THE RDS SIGNAL METER a TEF radio's display has (the web's tefRdsMeter): the RECENT good-block share as 0–5
 *  phone bars, red / amber / green; it empties when RDS stops and starts again on a retune. One per screen. */
export class RdsQuality {
  private f = 0; private g = 0; private b = 0; private q = 0; private t = 0;
  /** Feed the latest (freq, groups, bad); returns the bars lit, 0–5. */
  push(freq: number, groups: number, bad: number, nowMs: number): number {
    const dG = groups - this.g;
    if (freq !== this.f || dG < 0) this.q = 0;
    else if (dG > 0) this.q += (1 - (bad - this.b) / dG - this.q) * 0.35;
    else if (nowMs - this.t > 2500) this.q *= 0.5;
    if (dG || freq !== this.f) this.t = nowMs;
    this.f = freq; this.g = groups; this.b = bad;
    const q = Math.max(0, Math.min(1, this.q));
    return q < 0.05 ? 0 : Math.max(1, Math.round(q * 5));
  }
}
/** The % bars' colour (the web's tefPctBars): green to 15 %, amber to 40 %, red above. */
export function pctColour(p: number): string { return p <= 15 ? '#3fd45a' : p <= 40 ? '#ffb833' : '#ff4a3d'; }
/** The RDS SIGNAL bars' colour: 1 red, 2–3 amber, 4–5 green. */
export function rdsqColour(lit: number): string { return lit >= 4 ? '#3fd45a' : lit >= 2 ? '#ffb833' : '#ff4a3d'; }

/* ★★★ 103-2 THE SAME READOUT FOR AN FM-DX SERVER (Stuart 12-07: "make the layout the same between FM-DX and VibeServer TEF
 *  just with different fields in the Advanced RDS"). Only what an FM-DX /text frame carries — its transmitter database
 *  (TX, city, ERP, polarisation, distance and bearing from the RECEIVER) instead of the TEF's own receiver rows. A row
 *  the source never sends is not drawn (AGENTS.md: no dead rows); one it sends but has no value for yet reads "—". */
export interface FmdxReadoutIn {
  sig: number; stereo: boolean; pi: string; ps: string; rt: string; pty: number; tp: boolean; ta: boolean;
  tx?: { tx?: string; city?: string; itu?: string; erp?: number; pol?: string; dist?: number; azi?: number };
}
export function fmdxReadoutRows(st: FmdxReadoutIn | null): TefReadoutRow[] {
  if (!st) return [];
  const out: TefReadoutRow[] = [];
  const add = (k: string, v: string, wide = false, kind?: 'ps' | 'np') =>
    out.push({ k, v: v || '\u2014', ...(wide ? { wide } : {}), ...(kind ? { kind } : {}) });
  const known = Number.isFinite(st.sig) && st.sig > -90;
  // ★★ 12-10 the TEF layout's order (Stuart: TEF layout tweaks onto the FM-DX screen) — the name and radiotext first
  add('PS', st.ps, true, 'ps');
  add('RADIOTEXT', st.rt, true, 'np');
  add('SIGNAL', known ? `${fx(sText(tefSDbOverS9(st.sig, true)), 5)} · ${fx(tefDbm(st.sig).toFixed(1), 6)}\u00a0dBm · ${fx(st.sig.toFixed(1), 5)}\u00a0dBf · ${fx((st.sig - 10.875).toFixed(1), 5)}\u00a0dBµV` : '');
  add('STEREO', st.stereo ? 'Stereo' : 'Mono');
  add('PI', st.pi);
  add('PTY', st.pi && st.pty >= 0 ? `${st.pty} · ${PTY_EU[st.pty] ?? ''}` : '');
  add('TP · TA', st.pi ? `${st.tp ? 'TP' : 'no TP'} · ${st.ta ? 'TA' : 'no TA'}` : '');
  const t = st.tx;
  if (t?.tx) {
    add('TRANSMITTER', `${t.tx}${t.city ? ` · ${t.city}` : ''}${t.itu ? ` (${t.itu})` : ''}`, true);
    add('ERP · POLARISATION', [Number.isFinite(t.erp as number) && (t.erp as number) > 0 ? `${t.erp} kW` : '', t.pol ? t.pol.toUpperCase() : ''].filter(Boolean).join(' · '));
    const db = [Number.isFinite(t.dist as number) ? `${t.dist} km` : '', Number.isFinite(t.azi as number) ? `${t.azi}°` : ''].filter(Boolean).join(' · ');
    add('DISTANCE · BEARING', db ? `${db} (from receiver)` : '');
  }
  return out;
}

/** ★★★ 12-12 the programme picture's size in a column `w` wide, at most `hMax` tall: its own shape (`ar` = width / height;
 *  0 = unknown → the whole box). Pure (scripts/test_tef_app_screen.ts); drawn by AdvRdsReadout ProgArt. */
export function progArtFit(ar: number, w: number, hMax: number): { w: number; h: number } {
  if (!(ar > 0) || !(w > 0) || !(hMax > 0)) return { w, h: hMax };
  const h = w / ar;
  return h <= hMax ? { w, h: Math.round(h) } : { w: Math.round(hMax * ar), h: hMax };
}

/** ★★★ 12-12 THE STATION CARD'S RIGHT-HAND COLUMN, the web's rule (tefUi.ts .tefLogo / .tefRdsSec, lazy/tefRadioVis.ts
 *  .tefProg) — Stuart (Mac, BBC Radio 2 + Pick of the Pops): "the app has the station logo and RadioVIS image the wrong way
 *  around size-wise; the station logo shrinks to accommodate the RadioVIS in the web client". The web's column is W wide
 *  (clamp(180px,20vw,320px)); its heights are fixed shares of W at every width (9vw / 15vw against 20vw):
 *    • WITH a programme picture: the logo SHRINKS to ≈ 0.47 W tall (clamp(90px,9vw,150px)) and the picture takes the BIG slot
 *      under it — the column's full width, up to 0.75 W tall (clamp(135px,15vw,240px): a 320 × 240 RadioVIS slide fills it);
 *    • WITHOUT: the logo may fill the whole column, both heights + the 8 px gap (its own shape, so a wide logo is W wide).
 *  The column's height is the same either way (`colH`), so nothing jumps as a picture comes and goes. Pure (test_tef_app_screen). */
export function tefMediaCol(w: number): { logoArtH: number; artH: number; colH: number } {
  const W = Math.max(0, w);
  const logoArtH = Math.round(W * 0.47);
  const artH = Math.round(W * 0.75);
  return { logoArtH, artH, colH: logoArtH + 8 + artH };
}
