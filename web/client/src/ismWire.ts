/**
 * ismWire.ts — ISM's report as it arrives on the spectrum socket: its types and its sanitiser (moved verbatim from ism.ts).
 *
 * ★★ b101 web trim (Stuart approved 12-04): spectrum.ts reads every {"type":"ism"} report through ismSanitise, so this
 *    part is in every first visit; ism.ts (the ISM box, the lists, the map's icons and cards — ~38 KB) re-exports all of
 *    it and is fetched only when ISM mode or a mesh map opens (main.ts ismMod).
 */
import { meshName, meshRelays, meshNbrs, type MeshNbr } from '../../../src/utils/meshRoute';
export interface IsmDevice {
  /** ★★ (set per render, meshPlausible.ts) its reported position looks wrong for its route; never framed (_nofit) */
  _sus?: import('../../../src/utils/meshPlausible').MeshSuspect | null; _nofit?: boolean;
  key: string; kind: string; make: string; model: string; name: string; line: string;
  nick?: number; id?: string; ch?: number;
  temp?: number; hum?: number; wind?: number; gust?: number; dir?: number; rain?: number; rainNew?: number; rainRate?: number;
  kpa?: number; uv?: number; watts?: number; baro?: number; batt?: number; button?: string; note?: string; extra?: string;
  freq: number; level: number; snr: number; seen: number; age: number; count: number;
  /** ★ V12 Wireless M-Bus meters (kind 'meter', docs/v12/WMBUS-DECODER.md §4.5). The serial is `id`. Never a byte of an
   *  encrypted payload — only how long it was. */
  mfr?: string; wm?: string; ver?: number; devType?: number; sec?: number; secText?: string; encBlocks?: number; encLen?: number;
  acc?: number; every?: number; rx?: number; sts?: number; via?: string; vol?: number; energy?: number; flow?: number;
  damaged?: number; auth?: number; records?: IsmRecord[];
  /** ★ V12 LoRa (kinds meshtastic / meshcore / lorawan / lora — docs/v12/LORA-MESH.md). Mesh nodes publish their names,
   *  hardware and positions; LoRaWAN is header only (`encLen` = how long the encrypted payload was, never its bytes). */
  node?: string; short?: string; long?: string; hw?: string; role?: string; chan?: string; net?: string; mtype?: string; what?: string;
  lat?: number; lon?: number; posAge?: number; prec?: number; alt?: number; battPct?: number; volt?: number; chUtil?: number;
  hops?: number; fcnt?: number; fport?: number; priv?: number; sf?: number; bw?: number; cr?: number; sync?: string;
  msgs?: IsmMsg[];
  /** ★ V12 the ISM map: 1 = the position is a person's, rounded to ~1 km by the server (vibe_lora_track.h publishedPos);
   *  `ntype` what the node is — repeater / room / sensor / companion. */
  approx?: number; ntype?: string;
  /** ★ V12 LoRa-APRS / FANET / MeshCom (vibe_lora_ham.h): movement (km/h, °, m/s), a FANET weather station's wind, the
   *  APRS symbol and digipeater path, and `online` = a FANET pilot's own public-tracking bit (exact position). */
  speed?: number; course?: number; climb?: number; sym?: string; path?: string; online?: number;
  /** ★★ beta96 MeshCore (src/utils/meshRoute.ts): the relays of its newest flood packet, first relay first, each a hex
   *  key hash ("5a"); `direct` 1 = heard first-hand at least once (the aerial's reach, though the newest came relayed). */
  relays?: string[]; direct?: number;
  /** ★★ beta98 HEARD BY (meshRoute.ts meshHeardBy): the first relays seen on this node's own packets over the receiver's
   *  24 h store (each heard it first-hand: code, count, s since), and how many copies reached here with no relays. */
  nbrs?: MeshNbr[]; dirN?: number;
}
/** A public mesh message (Meshtastic's default channel, MeshCore's Public channel — nothing else is ever sent). */
export interface IsmMsg { ago: number; from: string; text: string; net?: string; node?: string; ch?: string; freq?: number;
  /** ★ beta96 the frame's SNR (dB, LoRa's in-band definition) and spreading factor — the chip's scale is per SF */
  snr?: number; sf?: number }
export interface IsmLora { chans: number; plan: number; dets: number; frames: number; badCrc: number; texts: number; mapped: number; dropped: number;
  /** ★ V12 2026-11-12: channels FOUND ON AIR running / known on this band (absent on an older server = 0) */
  found: number; foundKnown: number;
  /** ★★ beta97 hotfix: each running channel (centre, width, network) — absent on an older server */
  chs?: Array<{ hz: number; bw: number; net: string }> }
export interface IsmRecord { q: string; v?: number; u?: string; t?: string; st: number; fn: string; tariff?: number; qual?: number }
export interface IsmBand { id: string; name: string; hz: number; region?: string }   // ★ region: beta72, the BANDS list
/** ★ beta94 an UNIDENTIFIED burst, described by the server (vibe_ism_unknown.h): modulation, coding, rate (bit/s for PWM /
 *  PPM, symbols/s for NRZ / Manchester), the shortest run (µs), marks, length (ms), level and SNR (dB), FSK's deviation.
 *  ★★★ Shape only — no samples, no bits, for anybody (Stuart 2026-11-25: no keyless-entry capture). */
export interface IsmUnk { id: number; ago: number; hz: number; mod: string; code?: string; rate?: number; unit?: number; n?: number;
  ms: number; lvl: number; snr: number; dev?: number; clipped?: number }
/** ★ beta94 a STEADY CARRIER (not a burst — not counted as unidentified): where it is now, how far it has drifted (lo–hi),
 *  its level, seconds since last seen and how long it has been seen for. */
export interface IsmSteady { hz: number; lvl: number; lo: number; hi: number; age: number; for: number }
export interface IsmReport {
  type: 'ism'; band?: string; bandName?: string; centre: number; custom?: number; rate?: number; now?: number;
  bursts?: number; decoded?: number; unknown?: number; noise?: number; dropped?: number; capture?: number;
  gain?: number; gainAuto?: number;
  /** ★ beta94 THE ISM AUTO CHIP: the capture's peak over the last second (dBFS) and the share near full scale (%) — what
   *  ISM's own gain rule judges by (vibe_ism_service.h GainRule). */
  peak?: number; clipPct?: number;
  /** ★ beta94 the unidentified bursts (newest first), the steady carriers, and how many bursts were carriers */
  unk?: IsmUnk[]; steady?: IsmSteady[]; steadyN?: number;
  /** ★ V12 meters (868 band only): how many are listed, frames whose later block failed, collectors' frames, and
   *  wmGap = 1 when the capture cannot hold 868.95 MHz's meters (0.9 MS/s). */
  meters?: number; damaged?: number; collector?: number; wmGap?: number;
  /** ★ V12 LoRa: the engine's status and the public messages, newest first (vibe_ism_service.h report()). */
  lora?: IsmLora; msgs?: IsmMsg[];
  devices: IsmDevice[];
}
export interface IsmUnits { mph: boolean; pressure: 'psi' | 'kpa' | 'bar' }

export const LORA_KINDS = ['meshtastic', 'meshcore', 'lorawan', 'lora', 'loraaprs', 'meshcom', 'fanet'];

/** A report from the wire, sanitised: only plain fields of the types we read, at most 300 devices. */
export function ismSanitise(msg: any): IsmReport | null {
  if (!msg || msg.type !== 'ism') return null;
  const num = (v: any) => (typeof v === 'number' && Number.isFinite(v) ? v : undefined);
  const str = (v: any, n = 120) => (typeof v === 'string' ? v.slice(0, n) : undefined);
  const devices: IsmDevice[] = [];
  // ★★★ beta98-2 (both branches) a backstop against a broken answer only, never a design limit: the server's own most —
  //     sensors + meters to ITS RAM (vibe_ism_service.h maxDevices / maxMeters, ≤ 8 192 each) and the mesh table's RAM
  //     ceiling (≤ 20 000, b98-2-mesh-keep) = 36 384. Was a silent 800.
  for (const d of Array.isArray(msg.devices) ? msg.devices.slice(0, 2 * 8192 + 20000) : []) {
    if (!d || typeof d !== 'object' || typeof d.line !== 'string') continue;
    devices.push({
      key: str(d.key, 24) ?? '', kind: str(d.kind, 16) ?? 'sensor', make: str(d.make, 40) ?? '', model: str(d.model, 60) ?? '',
      name: str(d.name, 80) ?? '', line: str(d.line, 400) ?? '', nick: num(d.nick), id: str(d.id, 16), ch: num(d.ch),
      temp: num(d.temp), hum: num(d.hum), wind: num(d.wind), gust: num(d.gust), dir: num(d.dir), rain: num(d.rain), rainNew: num(d.rainNew),
      rainRate: num(d.rainRate), kpa: num(d.kpa), uv: num(d.uv), watts: num(d.watts), baro: num(d.baro), batt: num(d.batt),
      button: str(d.button, 16), note: str(d.note, 40), extra: str(d.extra, d.kind === 'meter' ? 200 : 60),
      freq: num(d.freq) ?? 0, level: num(d.level) ?? -99, snr: num(d.snr) ?? 0, seen: num(d.seen) ?? 0, age: num(d.age) ?? 0,
      count: num(d.count) ?? 1,
      ...(d.kind === 'meter' ? meterFields(d, num, str) : {}),
      ...(LORA_KINDS.includes(d.kind) ? loraFields(d, num, str) : {}),
    });
  }
  const msgsOf = (a: any): IsmMsg[] => (Array.isArray(a) ? a.slice(0, 60) : []).filter((m: any) => m && typeof m.text === 'string')
    .map((m: any) => ({ ago: num(m.ago) ?? 0, from: str(m.from, 40) ?? '', text: str(m.text, 240) ?? '', net: str(m.net, 12), node: str(m.node, 16), ch: str(m.ch, 20), freq: num(m.freq),
      ...(num(m.snr) !== undefined && num(m.sf) !== undefined ? { snr: num(m.snr), sf: num(m.sf) } : {}) }));
  const lo = msg.lora && typeof msg.lora === 'object' ? msg.lora : null;
  return {
    type: 'ism', band: str(msg.band, 8), bandName: str(msg.bandName, 40), centre: num(msg.centre) ?? 0, custom: num(msg.custom),
    rate: num(msg.rate), now: num(msg.now), bursts: num(msg.bursts), decoded: num(msg.decoded), unknown: num(msg.unknown),
    noise: num(msg.noise), dropped: num(msg.dropped), capture: num(msg.capture), gain: num(msg.gain), gainAuto: num(msg.gainAuto),
    meters: num(msg.meters), damaged: num(msg.damaged), collector: num(msg.collector), wmGap: num(msg.wmGap),
    lora: lo ? { chans: num(lo.chans) ?? 0, plan: num(lo.plan) ?? 0, dets: num(lo.dets) ?? 0, frames: num(lo.frames) ?? 0, badCrc: num(lo.badCrc) ?? 0,
                 texts: num(lo.texts) ?? 0, mapped: num(lo.mapped) ?? 0, dropped: num(lo.dropped) ?? 0,
                 found: num(lo.found) ?? 0, foundKnown: num(lo.foundKnown) ?? 0,
                 // ★★ beta97 hotfix: the running channels (the map's waterfall fits them) — bounded, numbers checked
                 chs: Array.isArray(lo.chs) ? lo.chs.slice(0, 64).filter((c: any) => c && Number.isFinite(Number(c.hz))).map((c: any) => ({ hz: Number(c.hz), bw: Number.isFinite(Number(c.bw)) ? Number(c.bw) : 125e3, net: typeof c.net === 'string' ? c.net.slice(0, 16) : '' })) : undefined } : undefined,
    msgs: lo ? msgsOf(msg.msgs) : undefined,
    peak: num(msg.peak), clipPct: num(msg.clipPct),
    unk: Array.isArray(msg.unk) ? ismUnkSanitise(msg.unk, num, str) : undefined,
    steady: Array.isArray(msg.steady) ? msg.steady.slice(0, 16).filter((c: any) => c && num(c.hz) !== undefined)
      .map((c: any) => ({ hz: num(c.hz)!, lvl: num(c.lvl) ?? -99, lo: num(c.lo) ?? num(c.hz)!, hi: num(c.hi) ?? num(c.hz)!, age: num(c.age) ?? 0, for: num(c.for) ?? 0 })) : undefined,
    steadyN: num(msg.steadyN),
    devices,
  };
}
const UNK_MODS = ['OOK', 'FSK', 'carrier'], UNK_CODES = ['PWM', 'PPM', 'NRZ/Manchester'];
function ismUnkSanitise(a: any[], num: (v: any) => number | undefined, str: (v: any, n?: number) => string | undefined): IsmUnk[] {
  return a.slice(0, 32).filter((u: any) => u && num(u.id) !== undefined && num(u.hz) !== undefined && UNK_MODS.includes(u.mod))
    .map((u: any) => ({ id: num(u.id)!, ago: num(u.ago) ?? 0, hz: num(u.hz)!, mod: str(u.mod, 8)!, code: UNK_CODES.includes(u.code) ? u.code : undefined,
                        rate: num(u.rate), unit: num(u.unit), n: num(u.n), ms: num(u.ms) ?? 0, lvl: num(u.lvl) ?? -99, snr: num(u.snr) ?? 0,
                        dev: num(u.dev), clipped: num(u.clipped), iq: num(u.iq), kb: num(u.kb), cut: num(u.cut) }));
}

/** ★ V12 LoRa: a mesh node's / LoRaWAN device's own fields, sanitised. A position must be a real one. */
function loraFields(d: any, num: (v: any) => number | undefined, str: (v: any, n?: number) => string | undefined): Partial<IsmDevice> {
  const lat = num(d.lat), lon = num(d.lon);
  const pos = lat !== undefined && lon !== undefined && Math.abs(lat) <= 90 && Math.abs(lon) <= 180 && !(lat === 0 && lon === 0);
  const msgs: IsmMsg[] = [];
  for (const m of Array.isArray(d.msgs) ? d.msgs.slice(0, 5) : []) if (m && typeof m.text === 'string') msgs.push({ ago: num(m.ago) ?? 0, from: str(m.from, 40) ?? '', text: str(m.text, 240) ?? '',
    ...(num(m.snr) !== undefined && num(m.sf) !== undefined ? { snr: num(m.snr), sf: num(m.sf) } : {}) });
  return {
    node: str(d.node, 16), short: meshName(d.short, 8) || undefined, long: meshName(d.long, 40) || undefined, hw: str(d.hw, 40), role: str(d.role, 20), chan: str(d.chan, 20),
    net: str(d.net, 30), mtype: str(d.mtype, 24), what: str(d.what, 24), lat: pos ? lat : undefined, lon: pos ? lon : undefined,
    posAge: num(d.posAge), prec: num(d.prec), alt: num(d.alt), battPct: num(d.battPct), volt: num(d.volt), chUtil: num(d.chUtil), hops: num(d.hops),
    fcnt: num(d.fcnt), fport: num(d.fport), encLen: num(d.encLen), priv: num(d.priv), sf: num(d.sf), bw: num(d.bw), cr: num(d.cr), sync: str(d.sync, 2),
    temp: num(d.temp), hum: num(d.hum), baro: num(d.baro), msgs: msgs.length ? msgs : undefined,
    speed: num(d.speed), course: num(d.course), climb: num(d.climb), wind: num(d.wind), dir: num(d.dir), gust: num(d.gust),
    sym: str(d.sym, 2), path: str(d.path, 60), online: num(d.online),
    approx: num(d.approx), ntype: NODE_TYPES.includes(d.ntype) ? d.ntype : undefined,
    relays: meshRelays(d.relays), direct: d.direct === 1 ? 1 : undefined,
    nbrs: meshNbrs(d.nbrs), dirN: typeof d.dirN === 'number' && d.dirN > 0 && d.dirN < 1e7 ? Math.round(d.dirN) : undefined,
  };
}
export const NODE_TYPES = ['repeater', 'room', 'sensor', 'companion', 'aircraft'];

/** A meter's own fields, sanitised. */
function meterFields(d: any, num: (v: any) => number | undefined, str: (v: any, n?: number) => string | undefined): Partial<IsmDevice> {
  const records: IsmRecord[] = [];
  for (const r of Array.isArray(d.records) ? d.records.slice(0, 16) : []) {
    if (!r || typeof r !== 'object' || typeof r.q !== 'string') continue;
    records.push({ q: r.q.slice(0, 40), v: num(r.v), u: str(r.u, 12), t: str(r.t, 24), st: num(r.st) ?? 0, fn: str(r.fn, 8) ?? 'inst',
                   tariff: num(r.tariff), qual: num(r.qual) });
  }
  return {
    mfr: str(d.mfr, 4), wm: str(d.wm, 6), ver: num(d.ver), devType: num(d.devType), sec: num(d.sec), secText: str(d.secText, 40),
    encBlocks: num(d.encBlocks), encLen: num(d.encLen), acc: num(d.acc), every: num(d.every), rx: num(d.rx), sts: num(d.sts),
    via: str(d.via, 24), vol: num(d.vol), energy: num(d.energy), flow: num(d.flow), damaged: num(d.damaged), auth: num(d.auth),
    records: records.length ? records : undefined,
  };
}

export const ISM_UNITS_EVENT = 'vibesdr-ism-units';
