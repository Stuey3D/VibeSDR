/**
 * trackWire.ts — the AIS and APRS REPORTS as they arrive (the shapes and their sanitisers), split from tracks.ts (which
 * re-exports them). ★★ 12-13 web page diet: the spectrum socket (AIS) and the APRS decoder box read reports from the first
 * second; what a ship or a station LOOKS like on the map (tracks.ts: icons, cards, rows) comes with the map (seaKit.ts).
 * esbuild keeps a FILE in one chunk, so the half the page needs up front had to be a file of its own.
 */
import { aisDxSanitise } from '../../../src/services/aisDx';
import { mapRows } from './memBudget';   // ★ beta98-2 the bound on a report: this browser's map ceiling, not a fixed 1500 / 600
// ── the report shapes (vibe_ais_service.h / vibe_aprs_run.h) ──────────────────────────────────────────────────────
export interface AisVessel {
  mmsi: number; kind: string; name?: string; call?: string; dest?: string; imo?: number; flag?: string; country?: string;
  stype?: number; stypeName?: string; family?: string; nav?: number; navName?: string; aton?: number; atonName?: string;
  virtual?: number; offpos?: number; lat?: number; lon?: number; sog?: number; cog?: number; hdg?: number; rot?: number; turn?: number;
  draught?: number; len?: number; beam?: number; eta?: string; alt?: number; trend?: number; line?: string;
  ch?: string; level?: number; snr?: number; seen: number; age: number; posAge: number; count: number; trail?: number;
  /** ★ V12 2026-11-16 type 21's status byte (IALA A-126): light 0 none · 1 on · 2 off · 3 fault; RACON 0 none · 1 not
   *  monitored · 2 working · 3 fault; alarm 1. */
  light?: number; racon?: number; alarm?: number;
  /** ★ V12 2026-11-16 the station's weather (binary message 8, Circ.289 met/hydro), newest site first. */
  met?: AisMet[];
  /** ★ beta95 believed or not (aisDx.ts — the server's rule): dx · unconf (uLat/uLon) · held · fakes */
  dx?: number; unconf?: number; uLat?: number; uLon?: number; held?: number; fakes?: number;
}
/** One met/hydro report (vibe_ais_asm.h metJson): every field optional — a station sends what its sensors have. */
export interface AisMet {
  fi: number; age: number; lat?: number; lon?: number; obs?: string;
  wind?: number; gust?: number; windDir?: number; gustDir?: number; airC?: number; hum?: number; dewC?: number;
  hPa?: number; pTrend?: number; vis?: number; visMore?: number; level?: number; levelTrend?: number; cur?: number; curDir?: number;
  wave?: number; waveS?: number; waveDir?: number; swell?: number; swellS?: number; swellDir?: number; sea?: number;
  waterC?: number; precip?: number; sal?: number; ice?: number;
}
export interface AisNotice { age: number; mmsi: number; name: string; text: string; fi: number; what?: number; lat?: number; lon?: number; to?: number }
const MET_KEYS = ['lat', 'lon', 'wind', 'gust', 'windDir', 'gustDir', 'airC', 'hum', 'dewC', 'hPa', 'pTrend', 'vis', 'visMore', 'level',
  'levelTrend', 'cur', 'curDir', 'wave', 'waveS', 'waveDir', 'swell', 'swellS', 'swellDir', 'sea', 'waterC', 'precip', 'sal', 'ice'] as const;
export function aisMetSanitise(a: unknown): AisMet[] | undefined {
  if (!Array.isArray(a)) return undefined;
  const out: AisMet[] = [];
  for (const m of a.slice(0, 4)) {
    if (!m || typeof m !== 'object') continue;
    const o: any = { fi: num((m as any).fi) ?? 0, age: num((m as any).age) ?? 0 };
    const obs = str((m as any).obs, 12); if (/^\d\d \d\d:\d\d$/.test(obs)) o.obs = obs;
    for (const k of MET_KEYS) { const n = num((m as any)[k]); if (n != null) o[k] = n; }
    out.push(o);
  }
  return out.length ? out : undefined;
}
export interface AisReport {
  type: 'ais'; rate: number; now: number; msgs: number; msgRate: number; chA: number; chB: number; repaired: number;
  dropped: number; capture: number; noise: number; vessels: AisVessel[]; safety: { age: number; mmsi: number; name: string; text: string; to?: number }[];
  gain?: number; gainAuto?: number;
  notices?: AisNotice[];
  /** ★★★ beta96 the maritime combination: "ais+dsc" while AIS runs with DSC channel 70 (vibe_maritime_combo.h); its calls so far. */
  combo?: 'ais+dsc'; dscCalls?: number;
  /** ★ beta96 2 = a vessel's "snr" is its last frame's (vibe_ais.h burstSnr_); older servers read the floor AFTER the
   *  frame (~3 dB whatever the ship) — no chip from them. */
  snrv?: number;
}
export interface AprsStation {
  key: string; from: string; kind: string; name?: string; sym: string; symName?: string; lat?: number; lon?: number;
  course?: number; speed?: number; alt?: number; altBad?: number; comment?: string; status?: string; micE?: string; path?: string; via?: string;
  raw?: string; line?: string; wx?: Record<string, number>; killed?: number; msg?: number; seen: number; age: number; count: number;
  posAge: number; trail?: [number, number][];
  /** ★ beta96 its last frame's SNR (dB, the carrier over the widest IQ filter's floor) — none from an audio-only frame */
  snr?: number;
}
export interface AprsList {
  baud: number; frames: number; repaired: number; dupes: number; stations: AprsStation[];
  messages: { age: number; from: string; to: string; text: string; kind: string; id?: string }[];
}

const num = (v: unknown): number | null => { const n = Number(v); return v == null || v === '' || !isFinite(n) ? null : n; };
const str = (v: unknown, n: number) => String(v ?? '').slice(0, n);
/** ★ What a report may carry, cut to its fields (a hostile or broken server must not put an object where a number goes). */
export function aisSanitise(m: any): AisReport | null {
  if (!m || m.type !== 'ais' || !Array.isArray(m.vessels)) return null;
  const vs: AisVessel[] = [];
  for (const v of m.vessels.slice(0, mapRows())) {
    const mmsi = num(v?.mmsi);
    if (mmsi == null || mmsi <= 0) continue;
    vs.push({
      mmsi, kind: str(v.kind, 8), name: str(v.name, 40), call: str(v.call, 10), dest: str(v.dest, 40), imo: num(v.imo) ?? undefined,
      flag: /^[A-Z]{2}$/.test(String(v.flag ?? '')) ? v.flag : undefined, country: str(v.country, 60),
      stype: num(v.stype) ?? undefined, stypeName: str(v.stypeName, 40), family: str(v.family, 12), nav: num(v.nav) ?? undefined,
      navName: str(v.navName, 60), aton: num(v.aton) ?? undefined, atonName: str(v.atonName, 60), virtual: num(v.virtual) ?? undefined,
      offpos: num(v.offpos) ?? undefined, lat: num(v.lat) ?? undefined, lon: num(v.lon) ?? undefined, sog: num(v.sog) ?? undefined,
      cog: num(v.cog) ?? undefined, hdg: num(v.hdg) ?? undefined, rot: num(v.rot) ?? undefined, turn: num(v.turn) ?? undefined,
      draught: num(v.draught) ?? undefined, len: num(v.len) ?? undefined, beam: num(v.beam) ?? undefined, eta: str(v.eta, 16),
      alt: num(v.alt) ?? undefined, trend: num(v.trend) ?? undefined, line: str(v.line, 200), ch: str(v.ch, 2),
      level: num(v.level) ?? undefined, snr: (num(m.snrv) ?? 0) >= 2 ? num(v.snr) ?? undefined : undefined, seen: num(v.seen) ?? 0, age: num(v.age) ?? 0,
      posAge: num(v.posAge) ?? -1, count: num(v.count) ?? 0, trail: num(v.trail) ?? undefined,
      light: num(v.light) ?? undefined, racon: num(v.racon) ?? undefined, alarm: num(v.alarm) ?? undefined, met: aisMetSanitise(v.met),
      ...aisDxSanitise(v),   // ★ beta95 DX / unconfirmed / held / implausible
    });
  }
  const safety = Array.isArray(m.safety) ? m.safety.slice(0, 20).map((s: any) => ({ age: num(s?.age) ?? 0, mmsi: num(s?.mmsi) ?? 0, name: str(s?.name, 40), text: str(s?.text, 200), to: num(s?.to) ?? undefined })) : [];
  const notices: AisNotice[] = Array.isArray(m.notices) ? m.notices.slice(-20).map((s: any) => ({ age: num(s?.age) ?? 0, mmsi: num(s?.mmsi) ?? 0, name: str(s?.name, 40),
    text: str(s?.text, 300), fi: num(s?.fi) ?? 0, what: num(s?.what) ?? undefined, lat: num(s?.lat) ?? undefined, lon: num(s?.lon) ?? undefined, to: num(s?.to) ?? undefined })) : [];
  return { notices, type: 'ais', rate: num(m.rate) ?? 0, now: num(m.now) ?? 0, msgs: num(m.msgs) ?? 0, msgRate: num(m.msgRate) ?? 0,
           chA: num(m.chA) ?? 0, chB: num(m.chB) ?? 0, repaired: num(m.repaired) ?? 0, dropped: num(m.dropped) ?? 0,
           capture: num(m.capture) ?? -1, noise: num(m.noise) ?? 0, vessels: vs, safety,
           gain: num(m.gain) ?? undefined, gainAuto: num(m.gainAuto) ?? undefined, snrv: num(m.snrv) ?? undefined,
           ...(m.combo === 'ais+dsc' ? { combo: 'ais+dsc' as const, dscCalls: num(m.dsc?.calls) ?? 0 } : {}) };
}
export function aprsSanitise(d: any): AprsList | null {
  if (!d || !Array.isArray(d.stations)) return null;
  const st: AprsStation[] = [];
  for (const s of d.stations.slice(0, mapRows())) {
    const key = str(s?.key, 40);
    if (!key) continue;
    const wx: Record<string, number> = {};
    if (s.wx && typeof s.wx === 'object') for (const k of ['tempC', 'hum', 'windDir', 'windKmh', 'gustKmh', 'rain1hMm', 'rainTodayMm', 'hPa']) { const n = num(s.wx[k]); if (n != null) wx[k] = n; }
    const trail = Array.isArray(s.trail) ? s.trail.slice(-200).filter((p: any) => Array.isArray(p) && num(p[0]) != null && num(p[1]) != null).map((p: any) => [Number(p[0]), Number(p[1])] as [number, number]) : undefined;
    st.push({ key, from: str(s.from, 16), kind: str(s.kind, 14), name: str(s.name, 12), sym: str(s.sym, 2).padEnd(2, ' '), symName: str(s.symName, 40),
              lat: num(s.lat) ?? undefined, lon: num(s.lon) ?? undefined, course: num(s.course) ?? undefined, speed: num(s.speed) ?? undefined,
              alt: num(s.alt) ?? undefined, altBad: s.altBad === 1 ? 1 : undefined, comment: str(s.comment, 200), status: str(s.status, 200), micE: str(s.micE, 20), path: str(s.path, 80),
              via: str(s.via, 16), raw: str(s.raw, 400), line: str(s.line, 300), wx: Object.keys(wx).length ? wx : undefined,
              killed: num(s.killed) ?? undefined, msg: num(s.msg) ?? undefined, seen: num(s.seen) ?? 0, age: num(s.age) ?? 0,
              count: num(s.count) ?? 0, posAge: num(s.posAge) ?? -1, trail, ...(num(s.snr) != null ? { snr: num(s.snr)! } : {}) });
  }
  const messages = Array.isArray(d.messages) ? d.messages.slice(-60).map((m: any) => ({ age: num(m?.age) ?? 0, from: str(m?.from, 16), to: str(m?.to, 12), text: str(m?.text, 200), kind: str(m?.kind, 10), id: str(m?.id, 8) || undefined })) : [];
  return { baud: num(d.baud) ?? 1200, frames: num(d.frames) ?? 0, repaired: num(d.repaired) ?? 0, dupes: num(d.dupes) ?? 0, stations: st, messages };
}
