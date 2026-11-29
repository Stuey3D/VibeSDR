/**
 * settingsFile.ts — ★★★ b100 YOUR SETTINGS IN A FILE, FOR ANY VIBESERVER (Stuart, 2026-11-29: "I would suggest a config
 * exporter so someone switching between vibesdr.net servers and private ones have a simple file to import and everything
 * sets up including custom controller mapping too" · "any user customisable settings for display/controls/personal
 * bookmarks move across, anything like NR, Auto Squelch etc are going to be specific to each server").
 *
 * SAVE FOR ALL (web portable.ts + directory/public/store.html) only reaches *.vibeserver.vibesdr.net pages — one browser
 * store shared by that one site. A server on its own address or on a LAN never sees it, so the same settings go in a file:
 * EXPORT on one page, IMPORT on another. What travels, and nothing else:
 *   • `view` — the menu's listener settings (portable.ts VIEW_KEYS: display, waterfall, spectrum, VFO, control colours,
 *     the mouse, the game controller), each a number, boolean or short string;
 *   • `ls` — a few personal settings kept outside the menu's prefs (PERSONAL_LS_KEYS), short strings;
 *   • `bookmarks` — YOUR bookmarks (the UberSDR-compatible list the bookmark export writes);
 *   • `controllers` — every MIDI / keyboard / game-controller mapping and macro (engine.ts CtlStore).
 * Never hardware, gain, NR, squelch, the antenna, where you are tuned, the owner's settings or any password.
 * Pure (no DOM, no storage) so scripts/test_settings_file.ts proves it; the clients do the reading and writing.
 */
import { importJson, type CtlStore } from './controllers/engine';

export const SETTINGS_KIND = 'vibesdr-settings';
export const SETTINGS_V = 1;
/** A file bigger than this is not ours (bookmarks are capped at 1 MB by the store, controllers at 512 KB by importJson). */
export const SETTINGS_MAX_BYTES = 2 * 1024 * 1024;
/** ★ Personal settings the web keeps in their own localStorage keys rather than the menu's prefs: the game controller's
 *  chosen button layout (gamepad.ts) and the phone layout's meter style (mobile.ts). Short strings only. */
export const PERSONAL_LS_KEYS = ['vibe.padProfile', 'vibe.mMeterMode'] as const;

export interface SettingsFile {
  kind: typeof SETTINGS_KIND; v: typeof SETTINGS_V;
  /** what wrote it ("web page", "VibeSDR app") and when (ISO) — shown, never trusted */
  from?: string; saved?: string;
  view: Record<string, number | boolean | string>;
  ls: Record<string, string>;
  bookmarks: unknown[];
  controllers: CtlStore | null;
}

/** A value a view setting may hold: what store.html's cleanView keeps (finite number, boolean, string ≤ 64). */
function okVal(x: unknown): x is number | boolean | string {
  return typeof x === 'boolean' || (typeof x === 'number' && Number.isFinite(x)) || (typeof x === 'string' && x.length <= 64);
}
/** Only the named keys, only plain values. */
export function cleanSettingsView(v: unknown, keys: readonly string[]): Record<string, number | boolean | string> {
  const out: Record<string, number | boolean | string> = {};
  if (!v || typeof v !== 'object' || Array.isArray(v)) return out;
  for (const k of keys) {
    if (!Object.prototype.hasOwnProperty.call(v, k)) continue;
    const x = (v as Record<string, unknown>)[k];
    if (okVal(x)) out[k] = x;
  }
  return out;
}
export function cleanPersonalLs(v: unknown): Record<string, string> {
  const out: Record<string, string> = {};
  if (!v || typeof v !== 'object' || Array.isArray(v)) return out;
  for (const k of PERSONAL_LS_KEYS) {
    const x = (v as Record<string, unknown>)[k];
    if (typeof x === 'string' && x.length > 0 && x.length <= 64 && /^[\w .:-]+$/.test(x)) out[k] = x;
  }
  return out;
}

/** The file's text. `bookmarks` is the bookmark export's array; `controllers` the engine's store (null = none set up). */
export function buildSettingsFile(o: { view: Record<string, unknown>; viewKeys: readonly string[]; ls?: Record<string, unknown>;
                                        bookmarks?: unknown[] | null; controllers?: CtlStore | null; from: string; now?: Date }): string {
  const f: SettingsFile & { about: string } = {
    kind: SETTINGS_KIND, v: SETTINGS_V,
    about: 'VibeSDR settings: display, colours, mouse and controller settings, MIDI and game-controller mappings and bookmarks. '
         + 'Open any VibeServer’s page, MENU → ALL SERVERS → IMPORT SETTINGS, and choose this file.',
    from: o.from, saved: (o.now ?? new Date()).toISOString(),
    view: cleanSettingsView(o.view, o.viewKeys),
    ls: cleanPersonalLs(o.ls),
    bookmarks: Array.isArray(o.bookmarks) ? o.bookmarks : [],
    controllers: o.controllers && Object.keys(o.controllers.devices || {}).length + (o.controllers.macros?.length ?? 0) > 0 ? o.controllers : null,
  };
  return JSON.stringify(f, null, 2);
}

export type ParsedSettings = { ok: true; file: SettingsFile; counts: { view: number; ls: number; bookmarks: number; controllers: number; macros: number } }
                           | { ok: false; why: string };

/** Read a file someone chose. Everything is checked again here — a settings file is a stranger's text. */
export function parseSettingsFile(text: string, viewKeys: readonly string[]): ParsedSettings {
  if (typeof text !== 'string' || !text.trim()) return { ok: false, why: 'That file is empty.' };
  if (text.length > SETTINGS_MAX_BYTES) return { ok: false, why: 'That file is too big to be a VibeSDR settings file.' };
  let x: any;
  try { x = JSON.parse(text); } catch { return { ok: false, why: 'That is not a VibeSDR settings file.' }; }
  if (!x || typeof x !== 'object' || x.kind !== SETTINGS_KIND) {
    if (x && (x.kind === 'vibesdr-controllers' || x.kind === 'vibesdr-controller'))
      return { ok: false, why: 'That is a controller file — import it in the CONTROLLERS card.' };
    return { ok: false, why: 'That is not a VibeSDR settings file.' };
  }
  if (x.v !== SETTINGS_V) return { ok: false, why: 'That settings file is from a newer VibeSDR — update this server first.' };
  const view = cleanSettingsView(x.view, viewKeys);
  const ls = cleanPersonalLs(x.ls);
  const bookmarks = Array.isArray(x.bookmarks) ? x.bookmarks.filter((b: unknown) => b && typeof b === 'object' && !Array.isArray(b)).slice(0, 2000) : [];
  let controllers: CtlStore | null = null;
  if (x.controllers != null) {
    const c = importJson(JSON.stringify({ ...x.controllers, kind: 'vibesdr-controllers' }));
    if (!c || c.kind !== 'all') return { ok: false, why: 'The controller mappings in that file are damaged — nothing was imported.' };
    controllers = c.store;
  }
  const file: SettingsFile = { kind: SETTINGS_KIND, v: SETTINGS_V, from: typeof x.from === 'string' ? x.from.slice(0, 40) : undefined,
                               saved: typeof x.saved === 'string' ? x.saved.slice(0, 40) : undefined, view, ls, bookmarks, controllers };
  const counts = { view: Object.keys(view).length, ls: Object.keys(ls).length, bookmarks: bookmarks.length,
                   controllers: controllers ? Object.keys(controllers.devices).length : 0, macros: controllers?.macros.length ?? 0 };
  if (!counts.view && !counts.ls && !counts.bookmarks && !counts.controllers && !counts.macros) return { ok: false, why: 'That settings file has nothing in it to import.' };
  return { ok: true, file, counts };
}

/** ★ An import ADDS: a controller in the file replaces the same controller here; others here stay; macros by id. */
export function mergeCtlStores(here: CtlStore, incoming: CtlStore): CtlStore {
  const devices = { ...here.devices, ...incoming.devices };
  const byId = new Map(here.macros.map((m) => [m.id, m] as const));
  for (const m of incoming.macros) byId.set(m.id, m);
  return { v: 1, devices, macros: [...byId.values()] };
}

/** What the import did, in words ("display 31 · bookmarks 12 · controllers 2 (MIDI / keyboard / game controller)"). */
export function settingsCountWords(c: { view: number; ls: number; bookmarks: number; controllers: number; macros: number }): string {
  const p: string[] = [];
  if (c.view + c.ls) p.push(`${c.view + c.ls} display and control setting${c.view + c.ls === 1 ? '' : 's'}`);
  if (c.bookmarks) p.push(`${c.bookmarks} bookmark${c.bookmarks === 1 ? '' : 's'}`);
  if (c.controllers) p.push(`${c.controllers} controller mapping${c.controllers === 1 ? '' : 's'}`);
  if (c.macros) p.push(`${c.macros} macro${c.macros === 1 ? '' : 's'}`);
  return p.join(' · ');
}
