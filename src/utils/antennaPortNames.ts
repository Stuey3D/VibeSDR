/**
 * ★★★ THE OWNER'S NAMES FOR A RADIO'S OWN ANTENNA PORTS (V12, 2026-11-03) — what a listener READS beside a port.
 *
 * The server publishes `radio.antennaNames` in hwinfo — an object keyed by the port names the same radio lists in
 * `antennas` ("A", "Hi-Z", "Tuner 2 50Ω", "RX2 (B)"), cleaned, bounded and escaped by vibe_port_names.h. A client draws
 * the label from here and still SENDS the port name ({type:"antenna"}, rsp_control `antenna`): a name is only ever read.
 * Nothing about any radio is known here (feedback: the app has no hardcoded settings) — no names, no ports, the bare port.
 *
 * ★ The server's twin is portnames::display in android/app/src/main/cpp/vibe_port_names.h; the same cases are pinned in
 *   scripts/test_antenna_port_names.ts and vibeserver/test-port-names.cpp. The web client imports this file.
 */

export const PORT_NAME_MAX = 40;   // bytes, as the server bounds it — the setup inputs use the same figure

export type PortNames = Record<string, string>;

/** `radio.antennaNames` as the client received it: only string values, each trimmed. Anything else = no names. */
export function portNamesFrom(raw: unknown): PortNames {
  const out: PortNames = {};
  if (!raw || typeof raw !== 'object' || Array.isArray(raw)) return out;
  for (const [k, v] of Object.entries(raw as Record<string, unknown>)) {
    if (typeof v !== 'string') continue;
    const t = v.replace(/[\u0000-\u001f\u007f-\u009f]/g, ' ').replace(/\s+/g, ' ').trim();
    if (t) out[k] = t;
  }
  return out;
}

/** "Discone (RX2)", "Discone · RX2 (A)" (no nested brackets), or the bare port when it has no name. */
export function portLabel(port: string, names?: PortNames | null): string {
  const n = names?.[port];
  if (!n) return port;
  return port.endsWith(')') ? `${n} · ${port}` : `${n} (${port})`;
}

/** What an owner typed, cut to the server's bound on a whole character (UTF-8 bytes, as vibe_port_names.h counts). */
export function clampPortName(s: string, max = PORT_NAME_MAX): string {
  let out = '';
  let bytes = 0;
  for (const ch of s.replace(/[\u0000-\u001f\u007f-\u009f]/g, ' ')) {
    const b = new TextEncoder().encode(ch).length;
    if (bytes + b > max) break;
    out += ch; bytes += b;
  }
  return out;
}

/* ★★ b101 THE ANTENNA PORTS GROUP, AS A LISTENER SEES IT (Stuart 2026-12-03). hwinfo `radio.antennaPorts`, written by
 * vibe_antenna_ports.h hwinfoJson: {"auto":bool,"default":"A","rules":[["A",lo,hi],…]} — `rules` in the server's own
 * FIRST-MATCH order, so "preferred here" is exactly the aerial the server's automatic switch would choose (outside every
 * row: the default). Absent on a radio nobody has set up — then the list shows names only, as before. Ports the owner
 * took out of use are already gone from `antennas`. Numbers in Hz; hi ≥ 1e11 means "and upwards".
 * Also `radio.antennaMode` ("switchable" | "band-fixed" | "single") and, band-fixed, `radio.bandInputs` — inputs the
 * HARDWARE picks by frequency (an Airspy HF+ Dual Port's HF and VHF): shown read-only, never as switch buttons.
 * Nothing about any radio is known here. The web client and the app both draw from these functions. */

export interface AntennaCoverage {
  auto: boolean;
  def: string;
  rules: [string, number, number][];
}

const okNum = (v: unknown): v is number => typeof v === 'number' && Number.isFinite(v) && v >= 0;

/** `radio.antennaPorts` as received; anything malformed is dropped entry by entry; nothing usable = null. */
export function coverageFrom(raw: unknown): AntennaCoverage | null {
  if (!raw || typeof raw !== 'object' || Array.isArray(raw)) return null;
  const o = raw as Record<string, unknown>;
  const rules: AntennaCoverage['rules'] = [];
  if (Array.isArray(o.rules)) for (const r of o.rules)
    if (Array.isArray(r) && typeof r[0] === 'string' && okNum(r[1]) && okNum(r[2]) && r[2] > r[1]) rules.push([r[0], r[1], r[2]]);
  return { auto: o.auto === true, def: typeof o.default === 'string' ? o.default : '', rules };
}

function hzText(v: number): string {
  const f = (x: number) => String(Math.round(x * 1000) / 1000);
  return v >= 1e9 ? `${f(v / 1e9)} GHz` : v >= 1e6 ? `${f(v / 1e6)} MHz` : v >= 1e3 ? `${f(v / 1e3)} kHz` : `${f(v)} Hz`;
}

/** "0–200 MHz", "500 kHz–30 MHz", "150 MHz and up". */
export function rangeLabel(lo: number, hi: number): string {
  if (!(hi < 1e11)) return `${hzText(lo)} and up`;
  const a = hzText(lo), b = hzText(hi);
  const ua = a.slice(a.lastIndexOf(' ')), ub = b.slice(b.lastIndexOf(' '));
  return `${lo === 0 || ua === ub ? a.slice(0, a.lastIndexOf(' ')) : a}–${b}`;
}

const same = (a: string, b: string) => a.toLowerCase() === b.toLowerCase();   // ★ the typed list wrote "antenna c" for "C"

/** One line of the listener's aerial list. */
export interface AerialRow {
  port: string;          // what is SENT ({type:"antenna"}) — and what is SHOWN when the owner gave no name
  name: string;          // the owner's name, or ""
  range: string;         // the automatic-switch rows naming this port, "0–200 MHz, 430–440 MHz"; "" when none / auto off
  inUse: boolean;
  preferredHere: boolean;
  outside: boolean;      // auto rows exist for this port and the dial is outside them all — selectable, drawn dimmed
}

/** Named → one aerial per line; nobody named anything → today's compact row of the radio's own port names. */
export function useAerialList(names: PortNames, ports?: string[]): boolean {
  return (ports ?? Object.keys(names)).some(p => !!names[p]);
}

/** The aerial the server would choose at `hz` with automatic switching on (first row, else the default), or "". */
export function preferredPortAt(ports: string[], cover: AntennaCoverage | null, hz: number): string {
  if (!cover?.auto || !(hz > 0)) return '';
  for (const [p, lo, hi] of cover.rules)
    if (hz >= lo && hz <= hi) return ports.find(x => same(x, p)) ?? '';
  return cover.def ? ports.find(x => same(x, cover.def)) ?? '' : '';
}

/** Every port the radio lists (already only those in use), in its order, with what a listener reads beside it. */
export function aerialRows(ports: string[], names: PortNames, cover: AntennaCoverage | null, hz: number, inUse?: string): AerialRow[] {
  const pick = preferredPortAt(ports, cover, hz);
  const auto = !!cover?.auto;
  return ports.map(port => {
    const mine = auto ? cover!.rules.filter(([p]) => same(p, port)) : [];
    const covers = !(hz > 0) || mine.some(([, lo, hi]) => hz >= lo && hz <= hi);
    return {
      port,
      name: names[port] ?? '',
      range: mine.map(([, lo, hi]) => rangeLabel(lo, hi)).join(', '),
      inUse: port === inUse,
      preferredHere: !!pick && port === pick,
      outside: mine.length > 0 && !covers && port !== pick,
    };
  });
}

/** The small words after the range: "in use", "preferred here", "outside its range". */
export function aerialStatus(r: AerialRow): string {
  return [r.inUse ? 'in use' : '', r.preferredHere ? 'preferred here' : '', r.outside ? 'outside its range' : '']
    .filter(Boolean).join(' · ');
}

/** A band input the hardware picks by frequency ("HF", 500, 31e6). */
export interface BandInput { name: string; lo: number; hi: number }

export function bandInputsFrom(raw: unknown): BandInput[] {
  if (!Array.isArray(raw)) return [];
  const out: BandInput[] = [];
  for (const e of raw) {
    if (!e || typeof e !== 'object') continue;
    const o = e as Record<string, unknown>;
    if (typeof o.name === 'string' && o.name && okNum(o.lo) && okNum(o.hi) && o.hi > o.lo) out.push({ name: o.name, lo: o.lo, hi: o.hi });
  }
  return out;
}

/** One read-only line per band input: "HF Antenna" · the owner's name · its range · in use at this frequency. */
export interface BandInputRow { name: string; title: string; detail: string; range: string; inUse: boolean }
export function bandInputRows(inputs: BandInput[], names: PortNames, hz: number): BandInputRow[] {
  return inputs.map(b => ({
    name: b.name, title: `${b.name} Antenna`, detail: names[b.name] ?? '', range: rangeLabel(b.lo, b.hi),
    inUse: hz >= b.lo && hz <= b.hi,
  }));
}

/** ★ The external switch's status as a LISTENER sees it: one short chip. The detail is for the tooltip / the owner. */
export function switchChip(sw: unknown): { ok: boolean; text: string; detail: string } | null {
  if (!sw || typeof sw !== 'object') return null;
  const o = sw as Record<string, unknown>;
  const err = typeof o.error === 'string' && o.error ? ` (${o.error})` : '';
  const detail = o.connected !== true ? `The antenna switch is not answering${err}.`
               : o.state === 'several' ? 'The switch reports more than one antenna connected.'
               : o.state === 'unknown' ? 'Waiting for the switch to say which antenna is connected.' : '';
  return detail ? { ok: false, text: '⚠ Switch connection issue', detail }
                : { ok: true, text: 'Switch connection: OK', detail: 'The antenna switch is answering.' };
}
