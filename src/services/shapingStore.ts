/**
 * ★★★ 12-24 AUDIO SHAPING — the presets, the listener's own EQs and REMEMBER FOR EACH MODE, in one place for the AUDIO SHAPING
 * page (AudioSheet ShapingPane), the EQ PRESETS widget card (WidgetRails) and the mode follower (SDRScreen → noteMode).
 * Everything is kept natively (VibePowerModule getAudioShaping / setAudioShaping, UserDefaults "vibe.shaping"): this module only
 * reads it and writes changes, and tells its listeners so an open page or card repaints.
 *
 * ★★ ASSIGN EQ TO + AUTO SWITCH EQ (Stuart 12-24: "next to the presets we have an assign EQ … Assign EQ to: (Dropdown list) SSB,
 *    AM/SAM/ECSS/DSB (kept together as these are all for listening to AM stations), NFM, WFM, DAB. Then a 2nd button Auto
 *    Switch EQ On/Off"). ASSIGN gives the chosen family the EQ that is on now (the preset and its curve — a custom curve too);
 *    with AUTO SWITCH on, tuning into that family brings it back. A family with nothing assigned keeps whatever is on.
 *    Preamp and the compressor are not per mode: they are the listener's ears, not the station's.
 */
import { NativeModules } from 'react-native';
import { SHAPING_PRESETS } from '../generated/shapingPresets';

export type ShapingCfg = { preset: string; bands: number[]; preamp: number; trim: number; comp: number };
export type UserPreset = { id: string; name: string; bands: number[]; trim: number };
type ModeEq = { preset: string; bands: number[]; trim: number };
type Stored = Partial<ShapingCfg> & { user?: unknown; auto?: unknown; byMode?: unknown };
export const SHAPING_FLAT: ShapingCfg = { preset: 'flat', bands: Array(15).fill(0), preamp: 0, trim: 0, comp: 0 };
export const USER_PRESETS_MAX = 12;

type VP = { getAudioShaping?: () => Promise<Stored>; setAudioShaping?: (cfg: Record<string, unknown>) => void };
const vp = (): VP => ((NativeModules as { VibePowerModule?: VP }).VibePowerModule ?? {});

const num = (v: unknown, lo: number, hi: number) => (typeof v === 'number' && Number.isFinite(v) ? Math.max(lo, Math.min(hi, v)) : 0);
const bands15 = (v: unknown): number[] | null =>
  Array.isArray(v) && v.length >= 15 ? v.slice(0, 15).map((x) => num(x, -12, 12)) : null;

export function cleanShaping(d: Stored | null | undefined): ShapingCfg {
  return { preset: typeof d?.preset === 'string' ? d.preset : 'flat', bands: bands15(d?.bands) ?? SHAPING_FLAT.bands.slice(),
           preamp: num(d?.preamp, -6, 12), trim: num(d?.trim, -12, 12), comp: Math.round(num(d?.comp, 0, 2)) };
}
export function cleanUserPresets(v: unknown): UserPreset[] {
  if (!Array.isArray(v)) return [];
  return v.filter((p) => p && typeof p.id === 'string' && typeof p.name === 'string' && bands15(p.bands))
    .slice(0, USER_PRESETS_MAX)
    .map((p) => ({ id: p.id, name: String(p.name).slice(0, 20), bands: bands15(p.bands)!, trim: num(p.trim, -12, 12) }));
}
function cleanByMode(v: unknown): Record<string, ModeEq> {
  const out: Record<string, ModeEq> = {};
  if (!v || typeof v !== 'object') return out;
  for (const [k, e] of Object.entries(v as Record<string, unknown>)) {
    const x = e as Partial<ModeEq> | null; const b = bands15(x?.bands);
    if (x && typeof x.preset === 'string' && b) out[k] = { preset: x.preset, bands: b, trim: num(x.trim, -12, 12) };
  }
  return out;
}
/** A preset's name, built-in or the listener's ('' if neither). */
export function presetName(id: string, user: UserPreset[]): string {
  return SHAPING_PRESETS.find((p) => p.id === id)?.name ?? user.find((p) => p.id === id)?.name ?? '';
}
/** A preset's curve, built-in or the listener's (null if neither). */
export function presetBands(id: string, user: UserPreset[]): readonly number[] | null {
  return SHAPING_PRESETS.find((p) => p.id === id)?.db ?? user.find((p) => p.id === id)?.bands ?? null;
}
/** The AUDIO menu's one-line summary: "SSB Voice · Light", "Custom · +3 dB", "Off". */
export function shapingSummary(c: ShapingCfg, user: UserPreset[] = []): string {
  const name = c.preset === 'custom' ? 'Custom' : (presetName(c.preset, user) || 'Flat');
  const parts = [name !== 'Flat' ? name : '', c.preamp ? `${c.preamp > 0 ? '+' : ''}${c.preamp} dB` : '', c.comp ? (c.comp === 1 ? 'Light' : 'Heavy') : ''].filter(Boolean);
  return parts.length ? parts.join(' · ') : 'Off';
}

/* ── the mode families (ASSIGN EQ TO's list, in Stuart's order) ────────────────────────────────────────────────────────── */
export const MODE_GROUPS: { id: string; label: string }[] = [
  { id: 'ssb', label: 'SSB' }, { id: 'am', label: 'AM/SAM/ECSS/DSB' }, { id: 'nfm', label: 'NFM' }, { id: 'wfm', label: 'WFM' }, { id: 'dab', label: 'DAB' },
  // ★ 12-24 Stuart: "we will need dropdown for DRM/FreeDV etc"
  { id: 'drm', label: 'DRM' }, { id: 'dv', label: 'FREEDV/DIGITAL VOICE' }, { id: 'cw', label: 'CW' },
];
const AM_FAMILY = new Set(['am', 'amn', 'amw', 'sam', 'sau', 'sal', 'ecss', 'ecssu', 'ecssl', 'amst', 'dsb', 'cam']);
/** The family a demodulator belongs to (null = none of the five). DAB wins over the dial's mode. */
export function modeGroup(mode: string | null | undefined, dab: boolean): string | null {
  if (dab) return 'dab';
  const m = (mode ?? '').toLowerCase();
  if (m === 'usb' || m === 'lsb') return 'ssb';
  if (AM_FAMILY.has(m)) return 'am';   // ★ ECSS is an AM station heard on one sideband: AM, not SSB
  if (m === 'fm' || m === 'nfm') return 'nfm';
  if (m === 'wfm' || m === 'wbfm') return 'wfm';
  if (m === 'drm') return 'drm';
  if (m === 'freedv' || m === 'dvsig') return 'dv';
  if (m.startsWith('cw')) return 'cw';
  return null;
}
export const groupLabel = (g: string | null) => MODE_GROUPS.find((x) => x.id === g)?.label ?? '';

/* ── the shared state: the mode the dial is on, and who wants to know about a change ─────────────────────────────────── */
let group: string | null = null;
const listeners = new Set<() => void>();
export function subscribeShaping(fn: () => void): () => void { listeners.add(fn); return () => { listeners.delete(fn); }; }
const changed = () => { for (const f of [...listeners]) { try { f(); } catch { /* a listener's fault is its own */ } } };
export const currentGroup = () => group;
export async function readShaping(): Promise<{ cfg: ShapingCfg; user: UserPreset[]; auto: boolean; byMode: Record<string, ModeEq> }> {
  let d: Stored = {};
  try { d = (await vp().getAudioShaping?.()) ?? {}; } catch { /* none kept yet */ }
  return { cfg: cleanShaping(d), user: cleanUserPresets(d.user), auto: d.auto === true, byMode: cleanByMode(d.byMode) };
}

/** Write a change (any of the settings, the user list, AUTO SWITCH). `quiet` = the caller repaints itself (no listener round). */
export async function writeShaping(patch: Partial<ShapingCfg> & { user?: UserPreset[]; auto?: boolean }, quiet = false) {
  vp().setAudioShaping?.(patch as Record<string, unknown>);
  if (!quiet) changed();
}

/** ASSIGN EQ TO: the family `g` gets the EQ that is on now (null bands = take it off the family). */
export async function assignEq(g: string, clear = false) {
  const s = await readShaping();
  if (clear) delete s.byMode[g];
  else s.byMode[g] = { preset: s.cfg.preset, bands: s.cfg.bands, trim: s.cfg.trim };
  vp().setAudioShaping?.({ byMode: s.byMode });
  changed();
}

/** Pick a preset (built-in or the listener's) — the EQ curve and its level match; preamp and compressor stay. */
export async function applyPreset(id: string, quiet = false) {
  const { user } = await readShaping();
  const p = SHAPING_PRESETS.find((x) => x.id === id);
  const u = user.find((x) => x.id === id);
  if (p) await writeShaping({ preset: p.id, bands: [...p.db], trim: p.trim }, quiet);
  else if (u) await writeShaping({ preset: u.id, bands: [...u.bands], trim: u.trim }, quiet);
}

/** SDRScreen tells this on every change of mode (and DAB on/off). A new family, with AUTO SWITCH on, gets its assigned EQ. */
export async function noteMode(mode: string | null | undefined, dab: boolean) {
  const g = modeGroup(mode, dab);
  if (g === group) return;
  group = g;
  const s = await readShaping();
  if (group !== g) return;   // the dial moved on meanwhile
  const e = s.auto && g ? s.byMode[g] : undefined;
  if (e) vp().setAudioShaping?.({ preset: e.preset, bands: e.bands, trim: e.trim });
  changed();   // ★ always: an open page shows the mode it is on
}
