/**
 * mapCeiling.ts — ★★★ beta98-2 HOW MANY MAP ITEMS A CLIENT KEEPS, from the device's memory — shared by the web client
 * (web/client/src/memBudget.ts memClass) and the app (services/deviceClass.ts).
 *
 * ★★★ STUART (2026-11-29): "any limits like that on any map need to be removed so that if on a strong day loads come in
 *     such as aircraft etc then they need to display". The clients cut every report at a fixed number (2000 aircraft, 1500
 *     ships, 600 APRS, 800 ISM devices, 200 DSC pins …) — silently. Those were guards against a broken or hostile server,
 *     not design limits; the server's own tables now follow ITS RAM (vibe_map_ceiling.h, at most 16 384 a table).
 *
 * THE CEILING: a bound on untrusted input that is still far above any busy day — per memory class, one parsed item being
 * ~1–2 KB of JS objects: 4 096 (tiny: ≤ 1 GB, the 32-bit phones / 512 MB boards — ~8 MB), 8 192 (small: ≤ 2 GB),
 * 16 384 (medium: ≤ 4 GB, the server's own hard ceiling), 32 768 (full).
 * ★★ NOTHING IS CUT SILENTLY: where a client does cut (past its ceiling, or a list drawn as rows), it says "N of M"
 *    (listMoreWords) — and the MAP itself always draws everything it holds (GPU symbol layers, clustered when zoomed out).
 */

export type MapMemClass = 'tiny' | 'small' | 'medium' | 'full';

export const MAP_ROWS: Record<MapMemClass, number> = { tiny: 4096, small: 8192, medium: 16384, full: 32768 };

const GB = 1024 * 1024 * 1024;
/** The class from the device's RAM (bytes) — unknown / Android's low-RAM flag = tiny (the smallest device decides). */
export function mapClassOfBytes(totalMemoryBytes: number | null | undefined, isLowRamDevice = false): MapMemClass {
  if (isLowRamDevice || typeof totalMemoryBytes !== 'number' || !Number.isFinite(totalMemoryBytes) || totalMemoryBytes <= 0) return 'tiny';
  if (totalMemoryBytes <= 1.25 * GB) return 'tiny';
  if (totalMemoryBytes <= 2.5 * GB) return 'small';
  if (totalMemoryBytes <= 4.5 * GB) return 'medium';
  return 'full';
}
/** The app: what the native deviceClass() getter handed back ({ totalMemoryBytes, isLowRamDevice? }) → the rows. */
export function mapRowsFromDeviceClass(raw: unknown): number {
  const o = (raw && typeof raw === 'object' ? raw : {}) as Record<string, unknown>;
  return MAP_ROWS[mapClassOfBytes(typeof o.totalMemoryBytes === 'number' ? o.totalMemoryBytes : null, o.isLowRamDevice === true)];
}

/** The first `cap` of `all` and how many there were — a cut that knows its total. */
export function cutRows<T>(all: readonly T[], cap: number): { rows: T[]; total: number } {
  return { rows: all.length > cap ? all.slice(0, Math.max(0, cap)) : all.slice(), total: all.length };
}

const n = (x: number) => Math.round(x).toLocaleString('en-GB');
/** ★ The words when a list shows fewer rows than it has: "Showing the first 300 of 3,000 aircraft — every one is on the
 *  map" — '' when nothing was cut. */
export function listMoreWords(shown: number, total: number, noun = 'items', onMap = true): string {
  if (!(total > shown) || shown < 0) return '';
  return `Showing the first ${n(shown)} of ${n(total)} ${noun}${onMap ? ' — every one is on the map' : ''}`;
}
/** ★ The words when a REPORT was cut before it reached the map (past this device's ceiling, or the server's): "3,000 of
 *  4,200 aircraft shown" — '' when nothing was. */
export function shownOfWords(shown: number, total: number, noun = 'items'): string {
  if (!(total > shown) || shown < 0) return '';
  return `${n(shown)} of ${n(total)} ${noun} shown`;
}

/* ── THE HOST'S CEILING, for the parsers both hosts share (src/services/*): the web client sets it from memBudget's class,
 *    the app from the native deviceClass() — once, at start. Until then (tests, an early report): the tiny class. ── */
let clientRows = MAP_ROWS.tiny;
/** The host says how many items one map report may carry here (bounded 1 024 … 32 768). */
export function setClientMapRows(rows: number): void {
  if (Number.isFinite(rows)) clientRows = Math.max(1024, Math.min(MAP_ROWS.full, Math.round(rows)));
}
/** How many items one map report may carry on this device (a bound on untrusted input, far above any busy day). */
export function clientMapRows(): number { return clientRows; }
