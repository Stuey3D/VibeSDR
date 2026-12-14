/* ★★★ beta96 THE AIR & SEA MAP'S TUNE LIST (Stuart 11-26) — ONE collapsible chip in the map's top bar ("TUNE · VDL2
 *  136.700–136.975 MHz ▾") that opens a list of the air / sea whole-radio modes THIS radio can run, grouped AVIATION /
 *  MARITIME / WEATHER BALLOONS, each row an icon, the mode and its frequencies. ONE reader for the browser and the app.
 *
 *  ★★★ EVERYTHING COMES FROM THE RADIO'S OWN vibeserver.json (per radio — the radio the listener is on, never the machine):
 *    - a mode with no capability field is NOT a row (it cannot reach the band — AGENTS.md: no dead controls); a capability
 *      false is a row GREYED with the server's reason (the owner switched it off, the rate is too low);
 *    - the bands and their frequencies are the server's tables: `avdataBands` (vibeavi::bands — chLo/chHi), `sondesBands`
 *      (vibers41::bands — lo/hi), `ndbLo`/`ndbHi`, `vormapLo`/`vormapHi`; ADS-B's 1090 MHz and AIS's two channels are fixed by
 *      their standards;
 *    - THE COVER RULE (Stuart 11-26): where the radio's capture holds a whole family, the family is ONE row — the server only
 *      offers the wide option (sondes "all" at ≥ 6.7 MS/s, "ACARS + VDL2" at ≥ 6.1 MS/s, MARITIME where the capture holds
 *      AIS + DSC ch 70) when its gate passes, so the rule is derived from what is offered: a band that covers every other
 *      band offered replaces them. Never a per-driver table. A row that is LIVE is always kept (so the chip can name it).
 *  ★ DSC alone is not a whole-radio mode (it is a decoder, and inside MARITIME); HFDL stays a decoder.
 *  ★★ The ask / lock rules are not decided here: the caller greys every row with the lock's reason (TrackView.setDialLock). */
import type { AvBand } from './aviation';
import type { SondeBand } from './sondes';

export type TuneCap = { ok: boolean; why: string } | null | undefined;
export type TuneGroup = 'aviation' | 'maritime' | 'balloons' | 'ism';
export type TuneIcon = 'aircraft' | 'ship' | 'balloon' | 'beacon' | 'navaid';
export interface AirSeaTuneSource {
  adsb?: TuneCap; avdata?: TuneCap; avBands?: AvBand[]; vormap?: TuneCap; vormapLo?: number; vormapHi?: number;
  ndb?: TuneCap; ndbLo?: number; ndbHi?: number; ais?: TuneCap; aisDsc?: boolean; sondes?: TuneCap; sondeBands?: SondeBand[];
  /** The only mode this server runs ('' = none): the other modes are not rows. */
  only?: string;
}
export interface AirSeaLive { mode: '' | 'adsb' | 'avdata' | 'vormap' | 'ndb' | 'ais' | 'sondes'; avBand?: string; sdBand?: string; aisDsc?: boolean }
export interface AirSeaTuneRow {
  /** 'adsb' · 'av:<band>' · 'vormap' · 'ndb' · 'ais' · 'maritime' · 'sd:<band>' */
  id: string; group: TuneGroup; icon: TuneIcon; name: string; freq: string; live: boolean;
  /** The server's reason the row cannot be picked ('' = it can). */
  why: string;
}
export const TUNE_GROUP_LABEL: Record<TuneGroup, string> = { aviation: 'AVIATION', maritime: 'MARITIME', balloons: 'WEATHER BALLOONS', ism: 'ISM BAND' };

/** ★★★ 12-14 THE ISM MAP's TUNE (the web's ismMapRender, beta96 Stuart 11-26): ISM's bands move the radio — labelled, the live
 *  one pressed, under the ask / lock rules. Only while ISM runs on this radio AND it reaches 2+ bands: a radio with one
 *  band (or none) has no choice, so no card (no control that works on only one radio). ONE rule for the web and the app. */
export function ismTuneRows(bands: ReadonlyArray<{ id: string; name: string; region?: string }> | null | undefined, liveBand: string | null | undefined): AirSeaTuneRow[] {
  const b = bands ?? [];
  if (b.length < 2) return [];
  return b.map((x) => ({ id: x.id, group: 'ism' as const, icon: 'beacon' as const, name: 'ISM', freq: `${x.name}${x.region ? ' \u00b7 ' + x.region : ''}`, live: liveBand === x.id, why: '' }));
}
/** The ISM card's chip: "TUNE · ISM 868 MHz" (the live band, without its region), or "TUNE". */
export function ismTuneChip(rows: readonly AirSeaTuneRow[]): string {
  const l = rows.find((r) => r.live);
  return l ? `TUNE \u00b7 ISM ${l.freq.split(' \u00b7 ')[0]}` : 'TUNE';
}

/** 131525000 → "131.525"; 400000000 → "400"; 117950000 → "117.95". */
export function mhz(hz: number): string { return (hz / 1e6).toFixed(4).replace(/\.?0+$/, ''); }
function range(lo: number, hi: number, unit: 'MHz' | 'kHz' = 'MHz'): string {
  if (unit === 'kHz') return `${Math.round(lo / 1e3)}–${Math.round(hi / 1e3)} kHz`;
  return lo === hi ? `${mhz(lo)} MHz` : `${mhz(lo)}–${mhz(hi)} MHz`;
}

/** The datalink bands with the cover rule applied: a band whose id names every other offered band ("acars+vdl2") replaces them. */
export function avBandsShown(bands: AvBand[], liveId?: string): AvBand[] {
  const cover = bands.find((b) => { const parts = b.id.split('+'); return parts.length > 1 && bands.every((o) => o === b || parts.includes(o.id)); });
  return cover ? bands.filter((b) => b === cover || b.id === liveId) : bands;
}
/** The sonde bands with the cover rule applied: a band spanning every other offered band replaces them. */
export function sondeBandsShown(bands: SondeBand[], liveId?: string): SondeBand[] {
  if (bands.length < 2) return bands;
  const lo = Math.min(...bands.map((b) => b.lo)), hi = Math.max(...bands.map((b) => b.hi));
  const cover = bands.find((b) => b.lo > 0 && b.lo <= lo && b.hi >= hi);
  return cover ? bands.filter((b) => b === cover || b.id === liveId) : bands;
}

/** The TUNE list's rows, in its order (AVIATION, MARITIME, WEATHER BALLOONS). */
export function airSeaTuneRows(s: AirSeaTuneSource, live: AirSeaLive): AirSeaTuneRow[] {
  const rows: AirSeaTuneRow[] = [];
  const allowed = (m: string) => !s.only || s.only === m;
  const why = (c: TuneCap) => (c && !c.ok ? c.why || 'Not available on this radio' : '');
  // ── AVIATION ──
  if (s.adsb && allowed('adsb')) rows.push({ id: 'adsb', group: 'aviation', icon: 'aircraft', name: 'ADS-B', freq: '1090 MHz', live: live.mode === 'adsb', why: why(s.adsb) });
  if (s.avdata && allowed('avdata')) {
    const bands = s.avBands ?? [];
    if (!bands.length) rows.push({ id: 'av:', group: 'aviation', icon: 'aircraft', name: 'DATALINK', freq: 'ACARS / VDL2', live: live.mode === 'avdata', why: why(s.avdata) });
    for (const b of avBandsShown(bands, live.mode === 'avdata' ? live.avBand : undefined)) {
      const both = b.id.includes('+');
      rows.push({ id: `av:${b.id}`, group: 'aviation', icon: 'aircraft', name: b.name,
                  freq: b.chLo && b.chHi ? (both ? `both · ${range(b.chLo, b.chHi)}` : range(b.chLo, b.chHi)) : (b.hz ? `${mhz(b.hz)} MHz` : ''),
                  live: live.mode === 'avdata' && live.avBand === b.id, why: why(s.avdata) });
    }
  }
  if (s.vormap && allowed('vormap'))
    rows.push({ id: 'vormap', group: 'aviation', icon: 'navaid', name: 'VOR / ILS scan', freq: range(s.vormapLo || 108e6, s.vormapHi || 117.95e6), live: live.mode === 'vormap', why: why(s.vormap) });
  if (s.ndb && allowed('ndb'))
    rows.push({ id: 'ndb', group: 'aviation', icon: 'beacon', name: 'NDB', freq: s.ndbLo && s.ndbHi ? range(s.ndbLo, s.ndbHi, 'kHz') : '190–535 kHz', live: live.mode === 'ndb', why: why(s.ndb) });
  // ── MARITIME ── (MARITIME = AIS + DSC ch 70 replaces AIS where the capture holds both — the cover rule)
  if (s.ais && allowed('ais')) {
    const aisLive = live.mode === 'ais' && !live.aisDsc;
    if (!s.aisDsc || aisLive) rows.push({ id: 'ais', group: 'maritime', icon: 'ship', name: 'AIS', freq: '161.975 + 162.025 MHz', live: aisLive, why: why(s.ais) });
    if (s.aisDsc) rows.push({ id: 'maritime', group: 'maritime', icon: 'ship', name: 'MARITIME', freq: 'AIS + DSC ch 70', live: live.mode === 'ais' && !!live.aisDsc, why: why(s.ais) });
  }
  // ── WEATHER BALLOONS ──
  if (s.sondes && allowed('sondes')) {
    const bands = s.sondeBands ?? [];
    if (!bands.length) rows.push({ id: 'sd:', group: 'balloons', icon: 'balloon', name: 'Sondes', freq: '400–406 MHz', live: live.mode === 'sondes', why: why(s.sondes) });
    for (const b of sondeBandsShown(bands, live.mode === 'sondes' ? live.sdBand : undefined))
      rows.push({ id: `sd:${b.id}`, group: 'balloons', icon: 'balloon', name: 'Sondes', freq: b.lo && b.hi ? range(b.lo, b.hi) : b.name,
                  live: live.mode === 'sondes' && live.sdBand === b.id, why: why(s.sondes) });
  }
  return rows;
}

/** ★★★ beta97 AIR & SEA LIVE's modes — the WEB's rule, step for step (main.ts airSeaModes / asAllowed): each mode whose
 *  capability says ok, under the only-mode rule, in the web's order. The key is offered when this has anything (or a mode
 *  is on). One rule so the app's TUNES THE RADIO ITSELF matches the web's for the same server and radio (Stuart, build 586:
 *  "AIR & SEA missing from TUNES THE RADIO ITSELF in the app too"). */
export function airSeaLiveModes(s: AirSeaTuneSource): string[] {
  const ok = (c: TuneCap, m: string) => !!c?.ok && (!s.only || s.only === m);
  const out: string[] = [];
  if (ok(s.adsb, 'adsb')) out.push('adsb');
  if (ok(s.avdata, 'avdata')) out.push('av');
  if (ok(s.vormap, 'vormap')) out.push('vormap');
  if (ok(s.ndb, 'ndb')) out.push('ndb');
  if (ok(s.ais, 'ais')) { out.push('ais'); if (s.aisDsc) out.push('maritime'); }
  if (ok(s.sondes, 'sondes')) out.push('sd');
  return out;
}

/** The chip's words: "TUNE · VDL2 136.700–136.975 MHz" (the live row), or "TUNE" when nothing here is live. */
export function airSeaTuneChip(rows: AirSeaTuneRow[]): string {
  const l = rows.find((r) => r.live);
  return l ? `TUNE · ${l.name} ${l.freq}` : 'TUNE';
}

/** ★★★ 12-09 (Stuart, GitHub #86) Is TUNE offered for these rows? Two or more is a choice; ONE row is a choice too while it is
 *  not live — AIR & SEA LIVE now opens with nothing tuned, and "use this radio for ADS-B or not" is the question. One live
 *  row alone (a single-mode radio already in it) is no choice: no TUNE. ONE rule for the web (asTuneRows) and the app. */
/* ★★ 12-14 ONLY ROWS THAT CAN BE PICKED COUNT (Stuart, the Air's RX888 MkII: "the radio control card is a bit redundant on
 *  the RX888" — it offered ADS-B 1090 MHz and NDB, both greyed with the server's reason). A greyed row is no choice, so a
 *  card of greyed rows (or one live row beside them) is not offered; where something CAN be picked, the greyed rows still
 *  show with their reasons. */
export function tuneOffered(rows: ReadonlyArray<{ live: boolean; why?: string }>): boolean {
  const u = rows.filter((r) => r.live || !r.why);
  return u.length > 1 || (u.length === 1 && !u[0].live);
}

/** The question over the TUNE card on AIR & SEA LIVE's first opening — short, for listeners reading a second language. */
export const AIR_SEA_ASK = 'Use this radio to decode?';

/** ★★★ 12-09 (Stuart) WHAT AIR & SEA LIVE DOES when pressed:
 *   'reopen' — a mode is already running: its map comes back;
 *   'ask'    — the map opens with the radio LEFT WHERE IT WAS and the TUNE card open once with AIR_SEA_ASK over the modes —
 *              the listener chooses; nothing is taken on entry;
 *   'direct' — a server set up for ONE air / sea mode (onlyMode): the map is that radio's only screen, there is nothing to
 *              choose, so it goes straight in as before.
 *  ★★★ A page with no radio behind it (the landing's standalone map, a viewer tab, the app's AirSeaScreen) never comes here:
 *  it has no AIR & SEA LIVE and no TUNE at all — viewing the map must never take a radio someone else is listening on. */
export function airSeaLiveAction(o: { anyOn: boolean; only: string }): 'reopen' | 'ask' | 'direct' {
  return o.anyOn ? 'reopen' : o.only ? 'direct' : 'ask';
}

/** A row's mode in the only-mode / capability terms (for the callers' gates). */
export function tuneRowMode(id: string): AirSeaLive['mode'] {
  return id === 'adsb' ? 'adsb' : id.startsWith('av:') ? 'avdata' : id === 'vormap' ? 'vormap' : id === 'ndb' ? 'ndb'
    : id === 'ais' || id === 'maritime' ? 'ais' : id.startsWith('sd:') ? 'sondes' : '';
}

/** The row icons (16 px line glyphs, currentColor) — the web's TrackView and the app's list draw the same shapes. */
export const TUNE_ICON_PATH: Record<TuneIcon, string> = {
  aircraft: 'M8 1.5c.6 0 1 .5 1 1.2V6l5 3v1.4l-5-1.5v3l1.5 1.2V14L8 13.3 5.5 14v-.9L7 11.9v-3L2 10.4V9l5-3V2.7c0-.7.4-1.2 1-1.2z',
  ship: 'M3 9h10l-1.6 3.6c-.2.5-.7.9-1.3.9H5.9c-.6 0-1.1-.4-1.3-.9L3 9zm2-1V5h2V3h2v2h2v3H5z',
  balloon: 'M8 1.5a4.5 4.5 0 0 1 4.5 4.5c0 2.6-2.3 4.6-3.6 5.4L9.5 13h-3l.6-1.6C5.8 10.6 3.5 8.6 3.5 6A4.5 4.5 0 0 1 8 1.5zM6.5 14h3v1h-3z',
  beacon: 'M7.3 6h1.4L11 14.5H9.6L8 8.6 6.4 14.5H5L7.3 6zM8 2.2a2 2 0 1 1 0 3.6 2 2 0 0 1 0-3.6zM3.2 1.8l1 .9a4.6 4.6 0 0 0 0 4.6l-1 .9a6 6 0 0 1 0-6.4zm9.6 0a6 6 0 0 1 0 6.4l-1-.9a4.6 4.6 0 0 0 0-4.6z',
  navaid: 'M8 1.5 14.5 8 8 14.5 1.5 8 8 1.5zm0 2.1L3.6 8 8 12.4 12.4 8 8 3.6zM8 6.3a1.7 1.7 0 1 1 0 3.4 1.7 1.7 0 0 1 0-3.4z',
};
