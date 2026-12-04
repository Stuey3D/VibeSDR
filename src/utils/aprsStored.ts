/**
 * aprsStored.ts — ★★ b101 THE AMATEUR MAP's REMEMBERED APRS (Stuart 12-03: "HF APRS stations on the map, like the VHF
 * ones"). Shared by the web client (web/client/src/main.ts) and the app (SDRScreen → MapOverlay kind 'digi'); pure, so
 * scripts/test_aprs_stored.ts runs it in node.
 *
 * ★★★ WHAT WAS WRONG: the map's APRS layer held only THIS listener's APRS decoder box (its aprs_list). Background
 *     decoding's APRS — the RX888's HF APRS on 10.1476 MHz (300 Bd), and 2 m's too — went to the gallery's day card and
 *     never reached the map, though Stuart's rule (amateurMap.ts) is that the map shows ANY station heard in the HEARD IN
 *     window, whoever's decoder heard it. MESH already reads its day cards (amMeshLoader); APRS now does the same.
 * ★ THE SOURCE: the APRS day cards (vibe_station_log.h — slot "aprs-<day>-<kHz>-card", ONE per channel per day for the
 *   whole SERVER, every radio feeding it). Each card is one channel, so its item's `hz` says where every station on it
 *   was heard: "HF 10147.6 kHz", "VHF 144.800 MHz" — the popup and the list say it, so a DXer can tell HF from VHF.
 *   A card's rows ("16:23  08:09      3  F5ZWS-3 · digipeater · … · 44.1497 2.8793 · via F1ZXR-3") give the station, its
 *   position, the digipeater that carried it, first / last heard and its count. A b101 server also writes "For the map"
 *   (the symbol and today's track); an older card's symbol is read back from its name ("digipeater" → /#) — its overlay
 *   letter and track are not on it.
 * ★★ NO COUNT CAP: every station of every card read is kept (one per key, the newest); the backstop is this device's map
 *   ceiling (mapCeiling.ts), as for every other layer.
 */

export interface AprsStoredStation {
  key: string;
  /** the object's / item's name ('' for a station) */
  name: string;
  from: string;
  kind: string;
  /** two characters: table + code ('' = not known) */
  sym: string;
  symName: string;
  /** the rest of its readable line (comment, weather, speed …) */
  comment: string;
  lat: number;
  lon: number;
  /** UTC seconds: last and first heard (that day) */
  last: number;
  first: number;
  count: number;
  /** the digipeater (or satellite) that carried its newest packet ('' = direct / not said) */
  via: string;
  /** the channel it was heard on, Hz (0 = not known) */
  hz: number;
  trail: [number, number][];
  /** the radios that fed its card (mapScope.ts — the OTHER RADIOS key) */
  radios?: string[];
}

/** The APRS day cards' slot: "aprs-<UTC day>-<kHz>-card". */
export const APRS_CARD_SLOT = /^aprs-\d+-\d+-card$/;
/** ★ How many day cards one load reads at most (one at a time; a past day's card is read once and kept): two channels a
 *  day (2 m and 30 m) for the 30-day window. A bound on the READS — every station on each card read is drawn. */
export const APRS_CARDS_MAX = 64;
const DOT = ' · ';

/** 'HF' below 30 MHz, 'VHF' to 300 MHz, 'UHF' above; '' = not known. */
export function aprsBandOf(hz: number | null | undefined): '' | 'HF' | 'VHF' | 'UHF' {
  const h = Number(hz);
  if (!Number.isFinite(h) || h <= 0) return '';
  return h < 30e6 ? 'HF' : h < 300e6 ? 'VHF' : 'UHF';
}
/** ★ Where it was heard, as the popup and the list say it: "HF 10147.6 kHz" · "VHF 144.800 MHz" ('' = not known). */
export function aprsBandWords(hz: number | null | undefined): string {
  const b = aprsBandOf(hz);
  if (!b) return '';
  const h = Number(hz);
  return b === 'HF' ? `HF ${(Math.round(h / 100) / 10).toFixed(1)} kHz` : `${b} ${(h / 1e6).toFixed(3)} MHz`;
}

/* ── an older card's symbol, from its name (vibe_aprs.h symbolName — the APRS 1.0.1 meanings): [code, primary, alternate] ── */
const SYM_NAMES: [string, string, string][] = [
  ['!', 'police station', 'emergency'], ['#', 'digipeater', 'digipeater (overlay)'], ['$', 'phone', 'bank'], ['&', 'HF gateway', 'gateway'],
  ["'", 'small aircraft', 'crash site'], ['-', 'house', 'house (HF)'], ['.', 'X', ''], ['/', 'dot', ''], ['<', 'motorcycle', 'advisory'],
  ['=', 'railway engine', 'railway'], ['>', 'car', ''], ['?', 'server', 'info kiosk'], ['@', 'hurricane', ''], ['A', 'aid station', 'box'],
  ['C', 'canoe', 'coastguard'], ['E', 'eyeball', 'smoke'], ['F', 'farm vehicle', 'freezing rain'], ['H', 'hotel', 'haze'],
  ['I', 'TCP/IP', 'rain shower'], ['K', 'school', 'kenwood'], ['O', 'balloon', ''], ['P', 'police', 'parking'], ['R', 'RV', 'restaurant'],
  ['S', 'shuttle', 'satellite'], ['U', 'bus', 'sunny'], ['X', 'helicopter', 'pharmacy'], ['Y', 'yacht', 'radios'], ['[', 'jogger', 'wall cloud'],
  ['^', 'large aircraft', 'aircraft'], ['_', 'weather station', 'weather site'], ['a', 'ambulance', 'ARRL / ARES'], ['b', 'bicycle', 'blowing dust'],
  ['f', 'fire engine', 'funnel cloud'], ['j', 'jeep', 'work zone'], ['k', 'truck', 'SUV'], ['l', 'laptop', 'area'], ['n', 'node', ''],
  ['r', 'repeater', 'restrooms'], ['s', 'boat', 'ship'], ['u', '', 'truck'], ['v', 'van', ''], ['y', 'Yagi at QTH', 'skywarn'],
];
const SYM_OF_NAME = new Map<string, string>();
for (const [code, pri, alt] of SYM_NAMES) {
  if (pri && !SYM_OF_NAME.has(pri)) SYM_OF_NAME.set(pri, '/' + code);
  if (alt && !SYM_OF_NAME.has(alt)) SYM_OF_NAME.set(alt, '\\' + code);
}
/** The symbol a name stands for ("digipeater (overlay)" → "\\#"), '' when the name is not one of the standard's. */
export function aprsSymOfName(name: string): string { return SYM_OF_NAME.get(String(name || '')) ?? ''; }

const okTxt = (v: unknown, n: number) => String(v ?? '').replace(/[\u0000-\u001f\u007f]/g, '').slice(0, n);
const POS = /^(-?\d{1,2}\.\d+) (-?\d{1,3}\.\d+)$/;
const ROW = /^(\d\d):(\d\d) {2}(\d\d):(\d\d) +(\d+) {2}(.+)$/;
const symOk = (y: string) => y.length === 2 && /^[\x21-\x7e][\x20-\x7e]$/.test(y);

/** ★ One APRS day card → its stations WITH A POSITION. `item` = its gallery index line (t = the day, hz = its channel). */
export function aprsCardParse(text: string, item: { t: number; hz?: number }): AprsStoredStation[] {
  const out: AprsStoredStation[] = [];
  if (typeof text !== 'string' || !text) return out;
  const day = Math.floor(Number(item?.t) / 86400) * 86400;
  if (!Number.isFinite(day)) return out;
  const hz = Number.isFinite(Number(item?.hz)) && Number(item.hz) > 0 ? Number(item.hz) : 0;
  const lines = text.split('\n');
  const head = lines.findIndex((l) => l.startsWith('last   first  count  station'));
  if (head < 0) return out;
  const byWho = new Map<string, AprsStoredStation>();
  let i = head + 1;
  for (; i < lines.length && lines[i].trim(); i++) {
    const m = ROW.exec(lines[i]);
    if (!m) continue;
    const segs = m[6].split(DOT);
    let at = -1;
    for (let k = segs.length - 1; k >= 1; k--) if (POS.test(segs[k])) { at = k; break; }
    if (at < 0) continue;   // ★ no position (a status, a message): not on a map
    const p = POS.exec(segs[at])!;
    const lat = Number(p[1]), lon = Number(p[2]);
    if (!(Math.abs(lat) <= 90 && Math.abs(lon) <= 180) || (lat === 0 && lon === 0)) continue;
    const who = segs[0];
    const obj = /^(.+) \(([^()]+)\)$/.exec(who);
    const name = obj ? obj[1] : '', from = obj ? obj[2] : who;
    const viaSeg = segs.slice(at + 1).reverse().find((x) => x.startsWith('via '));
    const symName = at > 1 && SYM_OF_NAME.has(segs[1]) ? segs[1] : '';
    const rest = segs.slice(symName ? 2 : 1, at).filter((x) => x && x !== 'removed');
    const sym = aprsSymOfName(symName);
    const weather = sym.endsWith('_') || rest.some((x) => /°C$|% RH$|hPa$/.test(x));
    const last = day + Number(m[1]) * 3600 + Number(m[2]) * 60, first = day + Number(m[3]) * 3600 + Number(m[4]) * 60;
    const st: AprsStoredStation = {
      key: okTxt(obj ? 'obj:' + name : who, 40), name: okTxt(name, 40), from: okTxt(from, 16),
      kind: weather ? 'weather' : obj ? 'object' : 'position', sym, symName: okTxt(symName, 40), comment: okTxt(rest.join(DOT), 160),
      lat, lon, last, first: Math.min(first, last), count: Math.max(1, Number(m[5]) || 1),
      via: okTxt(viaSeg ? viaSeg.slice(4) : '', 40), hz, trail: [[lat, lon]],
    };
    if (!st.key) continue;
    byWho.set(who, st);
    out.push(st);
  }
  // ★ b101 "For the map": the symbol (with its overlay) and today's track, by the row's name
  const mapAt = lines.findIndex((l, k) => k > head && l.startsWith('For the map ('));
  if (mapAt > 0) {
    for (let k = mapAt + 1; k < lines.length && lines[k]; k++) {
      const l = lines[k];
      const d = l.indexOf(DOT);
      if (d <= 0) continue;
      const st = byWho.get(l.slice(0, d));
      const rest = l.slice(d + DOT.length);
      const sym = rest.slice(0, 2);
      if (!st || !symOk(sym) || rest.slice(2, 2 + DOT.length) !== DOT) continue;
      const pts = rest.slice(2 + DOT.length).split(' ').map((q) => q.split(',').map(Number))
        .filter((q) => q.length === 2 && Math.abs(q[0]) <= 90 && Math.abs(q[1]) <= 180).map((q) => [q[0], q[1]] as [number, number]);
      st.sym = sym;
      if (sym[1] === '_') st.kind = 'weather';
      if (pts.length) {
        const lastPt = pts[pts.length - 1];
        st.trail = lastPt[0] === st.lat && lastPt[1] === st.lon ? pts : [...pts, [st.lat, st.lon]];
      }
    }
  }
  return out;
}

/** ★ Every card's stations → one per key: the newest heard wins (its position, line and channel); counts add up across
 *  channels and days; the newest's track, the older day's joined before it when the station was on the move both days. */
export function aprsStoredMerge(per: AprsStoredStation[][]): AprsStoredStation[] {
  const by = new Map<string, AprsStoredStation>();
  for (const list of per) for (const s of list ?? []) {
    if (!s || !s.key) continue;
    const o = by.get(s.key);
    if (!o) { by.set(s.key, { ...s, trail: s.trail.slice() }); continue; }
    const [nw, old] = s.last >= o.last ? [s, o] : [o, s];
    const trail = old.trail.length > 1 || nw.trail.length > 1 ? [...old.trail, ...nw.trail].slice(-200) : nw.trail.slice();
    by.set(s.key, { ...nw, first: Math.min(nw.first, old.first), count: nw.count + old.count, trail,
      sym: nw.sym || old.sym, symName: nw.symName || old.symName, radios: [...new Set([...(nw.radios ?? []), ...(old.radios ?? [])])] });
  }
  return [...by.values()];
}

/** ★ What digiAprsPoints reads (an aprs_list station's shape) — the remembered ones, `age` = since last heard. */
export function aprsStoredAsStations(stored: readonly AprsStoredStation[] | null | undefined, nowSec: number): any[] {
  return (stored ?? []).map((s) => ({
    key: s.key, from: s.from, name: s.name, kind: s.kind, sym: s.sym || '/.', symName: s.symName, lat: s.lat, lon: s.lon,
    seen: Math.max(0, nowSec - s.last), count: s.count, comment: s.comment, via: s.via, hz: s.hz, trail: s.trail,
    ...(s.radios && s.radios.length ? { radios: s.radios } : {}), stored: true,
  }));
}
/** ★★ THE APRS LAYER: this listener's live decoder first (it is current to the second; its channel is the box's), then
 *  every remembered station it has not heard — one marker per station either way. */
export function aprsWithStored(live: readonly any[] | null | undefined, liveHz: number, stored: readonly AprsStoredStation[] | null | undefined, nowSec: number): any[] {
  const out: any[] = [];
  const keys = new Set<string>();
  for (const st of live ?? []) {
    if (!st) continue;
    keys.add(String(st.key));
    out.push(st.hz ? st : { ...st, hz: liveHz });
  }
  for (const st of aprsStoredAsStations(stored, nowSec)) if (!keys.has(st.key)) out.push(st);
  return out;
}
