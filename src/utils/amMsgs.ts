/**
 * amMsgs.ts — ★★★ b101 THE AMATEUR MAP's MESSAGES, STATION CARD and BAND / MODE chips as DATA (docs/v12/DIGI-MSGS.md,
 * docs/v12/APP-REST-PARITY.md). One code for both clients:
 *   · the web map's window draws its MESSAGES rows from digiMsgRowModel (web/client/src/digiMsgsStandalone.ts rowHtml);
 *   · the app's amateur map (MapOverlay, React Native) draws the same model as its rows and in a station's card.
 * The words, the order of the pieces and the rules (which held messages name a station; the ALL chip) are the web map's
 * (web/client/src/digiMapPage.ts), never a copy. Pure: no fetch, no drawing.
 */
import type { DigiMsg } from '../services/digiMsgs';
import { spotDetailParts, spotMsgLines, bearingDeg, type SpotExplainer, type SpotMsgLine } from './spotDetail';
import { gridToLatLon, haversineKm } from '../services/grid';
import { digiModeStyle, digiModeFamily } from './digiModes';

type LatLon = { lat: number; lon: number };

/** Distance (km) and bearing (°) from the receiver to the message's locator; nulls when either end is unknown. */
export function digiMsgRange(m: { grid?: string }, me: LatLon | null): { km: number | null; brg: number | null } {
  const them = m.grid ? gridToLatLon(m.grid) : null;
  if (!me || !them) return { km: null, brg: null };
  return { km: haversineKm(me, them), brg: bearingDeg(me, them) };
}

/** hh:mm:ss UTC of a time in seconds. */
/** ★★★ 12-18 a message's UTC DAY when it is not today's ('' today): "17 Dec" — the MESSAGES rows said 04:46:47 under
 *  04:24:23 for yesterday morning's (Stuart: a 24 h window and a UTC clock with no date, Mac Ha in UTC+7). */
export function dayUtc(tS: number, nowMs: number = Date.now()): string {
  const d = new Date(tS * 1000), n = new Date(nowMs);
  if (d.getUTCFullYear() === n.getUTCFullYear() && d.getUTCMonth() === n.getUTCMonth() && d.getUTCDate() === n.getUTCDate()) return '';
  return `${d.getUTCDate()} ${['Jan', 'Feb', 'Mar', 'Apr', 'May', 'Jun', 'Jul', 'Aug', 'Sep', 'Oct', 'Nov', 'Dec'][d.getUTCMonth()]}`;
}
export function hmsUtc(tS: number): string {
  const d = new Date(tS * 1000);
  const p = (n: number) => String(n).padStart(2, '0');
  return `${p(d.getUTCHours())}:${p(d.getUTCMinutes())}:${p(d.getUTCSeconds())}`;
}

/** One MESSAGES row, as data: the call in its mode's colour, distance and SNR (the pill), the collapsed one-line message
 *  (`second`), EXPAND's detail line (`detail`, parts joined " · ", each part unbreakable) and its message line(s)
 *  (EXPLAIN's plain English, the message as decoded under it). */
export interface DigiMsgRowModel { key: string; call: string; colour: string; pill: string[]; second: string; detail: string; lines: SpotMsgLine[]; time: string;
  /** ★★★ 12-18 the UTC day when not today ("17 Dec"), '' today */
  day: string }
export function digiMsgRowModel(m: DigiMsg, o: { me: LatLon | null; expand: boolean; explain: SpotExplainer | null; countryOf?: (c: string) => string }): DigiMsgRowModel {
  const st = digiModeStyle(m.mode);
  const colour = /^#[0-9a-fA-F]{3,8}$/.test(st.colour) ? st.colour : '#9fb0c2';
  const r = digiMsgRange(m, o.me);
  const pill = [r.km != null ? `${Math.round(r.km).toLocaleString('en-GB')} km` : '', `${m.snr > 0 ? '+' : ''}${m.snr} dB`].filter(Boolean);
  // collapsed: mode · band · the message, one line to SCAN; expanded, the detail line says mode and band (no second copy)
  const second = o.expand ? '' : [m.via ? `via ${m.via}` : '', m.mode, m.via ? '' : m.band ?? '', m.msg || m.how || ''].filter(Boolean).join(' · ');
  let detail = '', lines: SpotMsgLine[] = [];
  if (o.expand) {
    const country = o.countryOf ? o.countryOf(m.call) : '';
    detail = spotDetailParts({ via: m.via, mode: m.mode, band: m.band, grid: m.grid, km: r.km, bearing: r.brg, tMs: m.t * 1000,
      snr: m.snr, dt: m.dt ?? null, rfHz: m.hz, extra: country ? [country] : [] }).map((x) => x.replace(/ /g, ' ')).join(' · ');   // ★ a part never breaks inside ("14.0755 MHz")
    lines = spotMsgLines({ mode: m.mode, msg: m.msg, how: m.how, callsign: m.call }, o.explain, o.countryOf);
  }
  return { key: `m:${m.id}`, call: m.call, colour, pill, second, detail, lines, time: hmsUtc(m.t), day: dayUtc(m.t) };
}

/** Held messages that name the station (the server's own rule — vibe_digi_msglog.h keys — for what is held before it
 *  answers): its call, its locator (6 or 4 characters), or the call as a word of the message. */
export function digiMsgHas(m: { call: string; grid?: string; msg?: string }, k: string): boolean {
  const g = String(m.grid || '').toUpperCase();
  return m.call === k || g === k || g.slice(0, 4) === k || (' ' + String(m.msg || '').toUpperCase().replace(/[<>]/g, '') + ' ').indexOf(' ' + k + ' ') >= 0;
}

/* ★★★ 11-30 BAND and MODE in MAP CONTROLS (the web map's facetsOf / allOn / allFlip / filtOk): chips for the bands and the mode
 *  families the window holds, most heard first, each with its count; each chip toggles; the ALL chip at the head of its row is
 *  pressed while every chip of the row is on (pressing it turns them all off), otherwise pressing it turns them all on. */
export type Facet = [string, number];
/** The bands and mode families the window holds (before the filter), most heard first. '?' = not known. */
export function amFacets(items: readonly { band?: string | null; mode: string }[], fams?: readonly string[]): { bands: Facet[]; modes: Facet[] } {
  const b = new Map<string, number>(), m = new Map<string, number>();
  for (const s of items) {
    const bk = s.band || '?', mk = digiModeFamily(s.mode, fams) || '?';
    b.set(bk, (b.get(bk) ?? 0) + 1); m.set(mk, (m.get(mk) ?? 0) + 1);
  }
  const order = (mp: Map<string, number>): Facet[] => [...mp].sort((x, y) => y[1] - x[1] || String(x[0]).localeCompare(String(y[0])));
  return { bands: order(b), modes: order(m) };
}
/** The ALL chip pressed: every chip of the row on. */
export function facetAllOn(facets: readonly Facet[], off: ReadonlySet<string>): boolean { return facets.every((x) => !off.has(x[0])); }
/** The ALL chip's press: all off when all were on, else all on — one press, never one chip at a time. */
export function facetAllFlip(facets: readonly Facet[], off: ReadonlySet<string>): Set<string> {
  return facetAllOn(facets, off) ? new Set([...off, ...facets.map((x) => x[0])]) : new Set();
}
/** One chip's press. */
export function facetFlip(off: ReadonlySet<string>, id: string): Set<string> { const n = new Set(off); if (n.has(id)) n.delete(id); else n.add(id); return n; }
/** Through the BAND and MODE chips. */
export function facetOk(s: { band?: string | null; mode: string }, bandOff: ReadonlySet<string>, modeOff: ReadonlySet<string>, fams?: readonly string[]): boolean {
  return !bandOff.has(s.band || '?') && !modeOff.has(digiModeFamily(s.mode, fams) || '?');
}

/* ★★★ 11-30 A STATION's CARD (the web map's stationCardHtml): its details, then its messages. */
export interface AmStationIn { call: string; mode?: string; band?: string; country?: string; grid?: string; km?: number | null;
  lat?: number | null; lon?: number | null; snr?: number | null; freqHz?: number | null; timeMs?: number; src?: number | null;
  bands?: string[]; modes?: string[]; count?: number;
  /** ★★ 12-14 the radios that heard it (ids — the card's "Heard by A and B", the web's heardBy) */
  radios?: string[] }
const agoWords = (s: number) => { s = Math.max(0, Math.round(s)); return s < 90 ? `${s} s ago` : s < 5400 ? `${Math.round(s / 60)} min ago` : s < 172800 ? `${Math.round(s / 3600)} h ago` : `${Math.round(s / 86400)} days ago`; };
/** Who heard a stored station (vibe_station_store.h origin bits) — the list's own words (amateurMap.ts amSrcWords). */
export function amSrcText(src: number): string {
  const w: string[] = [];
  if (src & 1) w.push('background decoding');
  if (src & 2) w.push('a listener’s decoder');
  if (src & 4) w.push('a satellite pass');
  return w.length ? 'Heard by ' + w.join(' and ') : '';
}
/** The card's detail lines (`dim` = the quieter ones): country; locator · km · bearing; mode · band · SNR · MHz; bands /
 *  modes; last heard; how heard. No station (heard without a locator): the one line that says so. */
export function amStationLines(call: string, s: AmStationIn | null, o: { me: LatLon | null; nowMs: number; countryOf?: (c: string) => string;
  /** ★★ 12-14 the server's radios (logRadio.ts — null unless 2+): their names for "Heard by …" */
  radios?: ReadonlyArray<{ id: string; name: string }> | null }): Array<{ text: string; dim: boolean }> {
  const out: Array<{ text: string; dim: boolean }> = [];
  const line = (text: string, dim = false) => { if (text) out.push({ text, dim }); };
  line((s && s.country) || (o.countryOf ? o.countryOf(call) : '') || '');
  if (!s) { line('No locator from it in this window — not on the map.', true); return out; }
  const brg = o.me && s.lat != null && s.lon != null ? Math.round(bearingDeg(o.me, { lat: s.lat, lon: s.lon })) : null;
  line([s.grid ?? '', s.km != null && Number.isFinite(s.km) ? `${Math.round(s.km).toLocaleString('en-GB')} km` : '', brg != null ? `${brg}°` : ''].filter(Boolean).join(' · '));
  line([s.mode ?? '', s.band ?? '', s.snr != null && Number.isFinite(s.snr) ? `${s.snr > 0 ? '+' : ''}${s.snr} dB` : '', s.freqHz ? `${(s.freqHz / 1e6).toFixed(4)} MHz` : ''].filter(Boolean).join(' · '));
  if ((s.bands && s.bands.length > 1) || (s.modes && s.modes.length > 1)) line(`Bands ${(s.bands ?? [s.band ?? '']).join(' ')} · Modes ${(s.modes ?? [s.mode ?? '']).join(' ')}`, true);
  if (s.timeMs) line(`Last heard ${hmsUtc(s.timeMs / 1000).slice(0, 5)} UTC (${agoWords((o.nowMs - s.timeMs) / 1000)})${s.count ? ` · heard ${s.count}×` : ''}`, true);
  line([s.src != null ? amSrcText(s.src) : 'Heard by this app’s decoder', amHeardBy(s.radios, o.radios ?? null)].filter(Boolean).join(' · '), true);
  return out;
}
/** ★★ 12-14 "Heard by A and B" / "Heard by A, B and C" — a station two or more of the server's radios heard (the web's
 *  heardBy); '' with one radio, or where the server names no radios. */
export function amHeardBy(ids: readonly string[] | null | undefined, radios: ReadonlyArray<{ id: string; name: string }> | null): string {
  if (!radios || !ids || ids.length < 2) return '';
  const n = ids.map((id) => radios.find((r) => r.id === id)?.name || id);
  return 'Heard by ' + (n.length === 2 ? n.join(' and ') : `${n.slice(0, -1).join(', ')} and ${n[n.length - 1]}`);
}
/** The card's MESSAGES section: the station's own day once the server answered (`own`), else the held ones that name it. */
export const AM_CARD_ROWS = 50;
export function amStationMsgs<M extends DigiMsg>(call: string, o: { own: { msgs: M[]; total: number | null } | null; held: M[]; asked: boolean }):
  { list: M[]; total: number; shown: M[]; empty: string; more: string } {
  const list = o.own ? o.own.msgs : o.held.filter((m) => digiMsgHas(m, call));
  const total = o.own ? Math.max(list.length, o.own.total ?? 0) : list.length;
  return { list, total, shown: list.slice(0, AM_CARD_ROWS),
    empty: list.length ? '' : o.own || o.asked ? `No messages from or to ${call} in this window.` : 'Fetching its messages…',
    more: list.length > AM_CARD_ROWS || !o.own ? (o.own ? `All ${total.toLocaleString('en-GB')} in the MESSAGES tab ›` : 'Its whole day in the MESSAGES tab ›') : '' };
}
