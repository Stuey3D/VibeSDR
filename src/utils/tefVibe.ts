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
}
export interface TefRds {
  ps: string; rt: string; pi: number; ecc: number; pty: number; tp: number; ta: number; afList: number[];
  rtpTitle: string; rtpArtist: string;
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
  };
}
export function parseTefRds(m: Record<string, unknown>): TefRds {
  return {
    ps: str(m, 'ps', 16), rt: str(m, 'rt', 64), pi: num(m, 'pi', -1), ecc: num(m, 'ecc', 0), pty: num(m, 'pty', -1),
    tp: num(m, 'tp', -1), ta: num(m, 'ta', -1),
    afList: Array.isArray(m.afList) ? (m.afList as unknown[]).map(Number).filter((x) => Number.isFinite(x) && x > 0).slice(0, 32) : [],
    rtpTitle: str(m, 'rtpTitle', 64), rtpArtist: str(m, 'rtpArtist', 64),
  };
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
  };
}

/** The receiver's stations (GET /bookmarks — learned from RDS by the server, and the owner's) as dial names: FM only, as
 *  the web's tefUi knownStations takes them. */
export function serverDialFrom(list: Array<{ frequency: number; name: string; mode?: string; pi?: number }>): DialStation[] {
  const out = new Map<number, DialStation>();
  for (const b of list) {
    if (!b || !(b.frequency >= 64e6 && b.frequency <= 108e6) || !b.name || (b.mode ?? 'wfm') !== 'wfm') continue;
    const hz = Math.round(b.frequency / 1e4) * 1e4;
    out.set(hz, { freqHz: hz, name: b.name.trim(), pi: typeof b.pi === 'number' && b.pi >= 0 ? piHex(b.pi) : undefined });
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
