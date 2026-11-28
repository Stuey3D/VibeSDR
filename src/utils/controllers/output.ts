/**
 * ★★ OUTPUT TO A CONTROLLER'S SCREEN AND LIGHTS (beta98). The receiver's state — frequency, mode, S-meter, the
 * station's name (RDS PS / DAB label), the step, the VFO — sent to the controller in whatever its firmware accepts,
 * described by DATA (a template in the device's profile or preset), never by code: Sloper's firmware can be supported
 * by a preset JSON alone (presets.ts, docs in the Controllers card's help).
 *
 * A template is a list of OUTPUTS; each is sent when its value changes (and at most `rate` times a second):
 *
 *   { "field": "freqText", "sysex": "F0 7D 56 53 01 {text:12} F7" }
 *        SysEx with placeholders — any bytes in hex, and:
 *          {text:N}        the field as 7-bit ASCII, padded with spaces / cut to N characters
 *          {text}          the field as 7-bit ASCII, as long as it is
 *          {u7}            the field as one byte 0…127 (a number field; scaled by "scale": [lo, hi] if given)
 *          {u14}           two bytes, LSB first, 0…16383 (scaled)   {u14be} MSB first
 *          {nib:N}         the integer as N 4-bit nibbles, MSB first (Roland-style)
 *          {len}           the byte count of what follows up to the F7 (some displays want a length)
 *   { "field": "smeter", "cc": [1, 20], "scale": [0, 127] }        CC 20 on channel 1, the value scaled
 *   { "field": "muted",  "note": [1, 36] }                         Note 36 on channel 1: on 127 / off 0
 *
 * Fields (OutputState): freq (Hz) · freqText ("96.100.0" as the VFD shows it) · freqMHz ("96.1000") · mode ("WFM") ·
 * smeter (0…1) · sunits ("S9+10") · dbfs (number) · station (RDS PS / DAB service / bookmark name) · step ("100k") ·
 * vfo ("A" / "B") · muted (0 / 1) · layer (0 / 1) · line1 / line2 (two ready-made 16-character lines).
 *
 * ★ The generic template (GENERIC_TEXT_SYSEX) uses manufacturer ID 0x7D — the MIDI spec's NON-COMMERCIAL / education
 *   ID, which no commercial device answers to — so it is safe to send to anything: a DIY display (an Arduino reading
 *   SysEx) can take it as-is.
 * ★ PURE. Tested by scripts/test_controllers.ts.
 */
export interface OutputState {
  freq?: number; freqText?: string; freqMHz?: string; mode?: string; smeter?: number; sunits?: string; dbfs?: number;
  station?: string; step?: string; vfo?: string; muted?: number; layer?: number; line1?: string; line2?: string;
  mackie1?: string; mackie2?: string;
  [k: string]: string | number | undefined;
}

export interface OutputItem {
  field: string;
  sysex?: string;
  cc?: [number, number];
  note?: [number, number];
  scale?: [number, number];
  /** The number range the field's value covers before scaling (default 0…1 for smeter, else the raw number). */
  range?: [number, number];
}
export interface OutputTemplate {
  name?: string;
  items: OutputItem[];
  /** Max sends per second per item. Default 10. */
  rate?: number;
}

/**
 * ★★ THE VIBESDR DISPLAY PROTOCOL (docs/controllers/VIBESDR-DISPLAY-PROTOCOL.md; the example Teensy / Arduino sketch
 * is docs/controllers/vibesdr_display.ino). One SysEx per field, sent only when it changes, at most 10 a second:
 *   F0 7D 56 53 <field> <data…> F7     (7D = the MIDI non-commercial ID; 56 53 = "VS")
 *   field 01 line 1 (16 chars) · 02 line 2 (16) · 03 S-meter (one byte 0…127) · 10 frequency in Hz (ASCII digits) ·
 *   11 mode ("USB") · 12 station name (RDS PS / DAB label, up to 16) · 13 step ("100k") · 14 VFO ("A" / "B")
 * A DIY screen (Sloper's Teensy) can show the two ready-made lines and ignore the rest.
 */
export const VIBESDR_DISPLAY: OutputTemplate = {
  name: 'VibeSDR display protocol (DIY screens)',
  rate: 10,
  items: [
    { field: 'line1', sysex: 'F0 7D 56 53 01 {text:16} F7' },
    { field: 'line2', sysex: 'F0 7D 56 53 02 {text:16} F7' },
    { field: 'smeter', sysex: 'F0 7D 56 53 03 {u7} F7', scale: [0, 127] },
    { field: 'freq', sysex: 'F0 7D 56 53 10 {text} F7' },
    { field: 'mode', sysex: 'F0 7D 56 53 11 {text:8} F7' },
    { field: 'station', sysex: 'F0 7D 56 53 12 {text:16} F7' },
    { field: 'step', sysex: 'F0 7D 56 53 13 {text:8} F7' },
    { field: 'vfo', sysex: 'F0 7D 56 53 14 {text:1} F7' },
  ],
};
/** The old name — the generic text template IS the VibeSDR display protocol. */
export const GENERIC_TEXT_SYSEX = VIBESDR_DISPLAY;

/**
 * ★ MACKIE CONTROL's own screen (2 × 56 characters) — X-Touch, X-Touch One, Icon, many surfaces in "MCU" mode:
 * F0 00 00 66 14 12 <offset> <text> F7 (offset 0 = the top line, 56 = the bottom). Those screens light up with no
 * setup.
 */
export const MACKIE_LCD: OutputTemplate = {
  name: 'Mackie Control screen',
  rate: 8,
  items: [
    { field: 'mackie1', sysex: 'F0 00 00 66 14 12 00 {text:56} F7' },
    { field: 'mackie2', sysex: 'F0 00 00 66 14 12 38 {text:56} F7' },
  ],
};

const ascii = (s: string) => [...s].map((c) => { const k = c.charCodeAt(0); return k >= 32 && k < 127 ? k : 63; });

function num(v: string | number | undefined): number {
  return typeof v === 'number' ? v : typeof v === 'string' ? parseFloat(v) || 0 : 0;
}
function scaled(item: OutputItem, v: string | number | undefined, max: number): number {
  let x = num(v);
  const [lo, hi] = item.range ?? (item.field === 'smeter' ? [0, 1] : [0, max]);
  if (item.range || item.field === 'smeter') x = (x - lo) / Math.max(1e-9, hi - lo);
  else return Math.max(0, Math.min(max, Math.round(x)));
  const [a, b] = item.scale ?? [0, max];
  return Math.max(0, Math.min(max, Math.round(a + Math.max(0, Math.min(1, x)) * (b - a))));
}

/** One SysEx template filled in → the bytes (null if the template is not valid SysEx). */
export function fillSysex(tpl: string, item: OutputItem, v: string | number | undefined): number[] | null {
  const out: number[] = [];
  let lenAt = -1;
  for (const tok of tpl.trim().split(/\s+/)) {
    const m = /^\{(\w+)(?::(\d+))?\}$/.exec(tok);
    if (m) {
      const [, kind, arg] = m;
      if (kind === 'text') {
        let s = String(v ?? '');
        if (arg) s = s.slice(0, +arg).padEnd(+arg, ' ');
        out.push(...ascii(s));
      } else if (kind === 'u7') out.push(scaled(item, v, 127));
      else if (kind === 'u14') { const x = scaled(item, v, 16383); out.push(x & 0x7f, (x >> 7) & 0x7f); }
      else if (kind === 'u14be') { const x = scaled(item, v, 16383); out.push((x >> 7) & 0x7f, x & 0x7f); }
      else if (kind === 'nib') {
        const n = Math.max(1, Math.min(16, +(arg ?? 4)));
        const x = Math.max(0, Math.round(num(v)));
        for (let i = n - 1; i >= 0; i--) out.push(Math.floor(x / 16 ** i) % 16);
      } else if (kind === 'len') { lenAt = out.length; out.push(0); }
      else return null;
    } else if (/^[0-9a-fA-F]{1,2}$/.test(tok)) out.push(parseInt(tok, 16));
    else return null;
  }
  if (out[0] !== 0xf0 || out[out.length - 1] !== 0xf7) return null;
  // ★ inside a SysEx every byte but the two ends must be 7-bit
  for (let i = 1; i < out.length - 1; i++) if (out[i] > 0x7f) return null;
  if (lenAt >= 0) out[lenAt] = Math.min(127, out.length - 2 - lenAt);
  return out;
}

/** The bytes for one output item, or null. */
export function renderItem(item: OutputItem, s: OutputState): number[] | null {
  const v = s[item.field];
  if (item.sysex) return fillSysex(item.sysex, item, v);
  if (item.cc) return [0xb0 | ((item.cc[0] - 1) & 15), item.cc[1] & 0x7f, scaled(item, v, 127)];
  if (item.note) { const on = num(v) > 0; return [on ? 0x90 | ((item.note[0] - 1) & 15) : 0x80 | ((item.note[0] - 1) & 15), item.note[1] & 0x7f, on ? 127 : 0]; }
  return null;
}

/** Sends only what changed, at most `rate` per second per item. */
export class OutputPump {
  private last = new Map<number, string>();
  private at = new Map<number, number>();
  constructor(public tpl: OutputTemplate) {}
  reset() { this.last.clear(); this.at.clear(); }
  /** The messages to send now. */
  frame(s: OutputState, now: number): number[][] {
    const out: number[][] = [];
    const gap = 1000 / Math.max(1, this.tpl.rate ?? 10);
    this.tpl.items.forEach((it, i) => {
      const b = renderItem(it, s);
      if (!b) return;
      const k = b.join(',');
      if (this.last.get(i) === k) return;
      if (now - (this.at.get(i) ?? -1e9) < gap) return;
      this.last.set(i, k); this.at.set(i, now);
      out.push(b);
    });
    return out;
  }
}

/** Validate a template read from JSON (an import, a preset). null if it is not one. */
export function checkTemplate(x: unknown): OutputTemplate | null {
  if (!x || typeof x !== 'object') return null;
  const o = x as Record<string, unknown>;
  if (!Array.isArray(o.items) || o.items.length > 64) return null;
  const items: OutputItem[] = [];
  for (const raw of o.items) {
    if (!raw || typeof raw !== 'object') return null;
    const r = raw as Record<string, unknown>;
    if (typeof r.field !== 'string' || r.field.length > 32) return null;
    const it: OutputItem = { field: r.field };
    const pair = (p: unknown) => Array.isArray(p) && p.length === 2 && p.every((n) => typeof n === 'number' && Number.isFinite(n)) ? p as [number, number] : undefined;
    if (typeof r.sysex === 'string') { if (r.sysex.length > 512 || !fillSysex(r.sysex, it, '')) return null; it.sysex = r.sysex; }
    if (r.cc !== undefined) { const p = pair(r.cc); if (!p) return null; it.cc = p; }
    if (r.note !== undefined) { const p = pair(r.note); if (!p) return null; it.note = p; }
    if (r.scale !== undefined) { const p = pair(r.scale); if (!p) return null; it.scale = p; }
    if (r.range !== undefined) { const p = pair(r.range); if (!p) return null; it.range = p; }
    if (!it.sysex && !it.cc && !it.note) return null;
    items.push(it);
  }
  const t: OutputTemplate = { items };
  if (typeof o.name === 'string') t.name = o.name.slice(0, 80);
  if (typeof o.rate === 'number' && o.rate > 0 && o.rate <= 60) t.rate = o.rate;
  return t;
}

/** Fill in the derived fields (line1 / line2, the Mackie lines) from the rest. */
export function deriveLines(s: OutputState): OutputState {
  const [l1, l2] = twoLines(s);
  return { ...s, line1: l1, line2: l2,
    mackie1: `${s.freqText ?? ''}  ${s.mode ?? ''}  STEP ${s.step ?? ''}  VFO ${s.vfo ?? 'A'}`.slice(0, 56),
    mackie2: `${s.station ?? ''}  ${s.sunits ?? ''}`.slice(0, 56) };
}

/** Two 16-character lines from the state (for line1 / line2). */
export function twoLines(s: OutputState): [string, string] {
  const l1 = `${s.freqText ?? ''} ${s.mode ?? ''}`.trim();
  const l2 = `${(s.station ?? '').slice(0, 9).padEnd(9, ' ')} ${s.sunits ?? ''}`.trim();
  return [l1.slice(0, 16), l2.slice(0, 16)];
}

/** S-units from dBFS-ish channel power, the ITU S9 = −73 dBm convention offset to the receiver's own reading. */
export function sUnits(db: number, s9 = -73): string {
  if (!Number.isFinite(db)) return '';
  if (db >= s9) { const over = Math.round((db - s9) / 10) * 10; return over > 0 ? `S9+${over}` : 'S9'; }
  return `S${Math.max(0, Math.min(9, 9 - Math.ceil((s9 - db) / 6)))}`;
}
