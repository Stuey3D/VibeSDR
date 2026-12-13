/**
 * digiMapCore.ts — the DIGI MODES MAP's smallest parts (digiMapShared.ts re-exports them): the time windows and a caller's
 * overlay cleaned. ★★ 12-13 web page diet: the radio page needs only these up front (the opener runs inside a click); the
 * rest of digiMapShared (the APRS points, the map page's FIT / cluster scripts, the gallery's cards) loads when a map tab
 * asks for the picture (main.ts digiSharedMod). esbuild keeps a FILE in one chunk, so they had to be a file of their own.
 */
/** ★ An extra layer a caller draws on the map — the satellite client's orbit track and footprint, the stations it heard
 *  through the bird. Numbers only (and short labels), cleaned again by the map page. */
export interface DigiMapOverlay {
  /** The toggle's name ("ISS PASS"), ≤ 24 characters. */
  label: string;
  /** Polylines of [lat, lon] — an orbit's ground track (split at the antimeridian by the caller). */
  lines?: [number, number][][];
  /** Circles — a footprint (km radius) around a sub-satellite point. */
  circles?: { lat: number; lon: number; km: number }[];
  /** Points with a label — the satellite now, a station. */
  points?: { lat: number; lon: number; label: string }[];
  /** A colour for all of it (#rgb / #rrggbb), default the map's cyan. */
  colour?: string;
}

export const DIGI_WINDOWS: { id: string; label: string; words: string }[] = [
  { id: '1h', label: '1H', words: 'the last hour' },
  { id: '24h', label: '24H', words: 'the last 24 hours' },
  { id: '7d', label: '7D', words: 'today and the 7 days before' },
  { id: '30d', label: '30D', words: 'today and the 30 days before' },
  { id: 'all', label: 'ALL', words: 'everything this server has kept' },
];
export function digiWindowOf(v: unknown): string { const s = String(v ?? ''); return DIGI_WINDOWS.some((w) => w.id === s) ? s : '24h'; }

export const okNum = (v: unknown, lo: number, hi: number): number | null => { const n = Number(v); return v == null || !Number.isFinite(n) ? null : Math.max(lo, Math.min(hi, n)); };
export const okTxt = (v: unknown, n: number) => String(v ?? '').replace(/[<>&"'`\\\u0000-\u001f]/g, '').slice(0, n);

/** ★ An overlay cut to its fields and bounds (a caller's bug must not put an object where a number goes). */
export function digiOverlayClean(o: unknown): DigiMapOverlay | null {
  const x = o as any;
  if (!x || typeof x !== 'object') return null;
  const ll = (p: any): [number, number] | null => {
    const la = okNum(p?.[0], -90, 90), lo = okNum(p?.[1], -540, 540);
    return la == null || lo == null ? null : [la, lo];
  };
  const lines = Array.isArray(x.lines) ? x.lines.slice(0, 16).map((l: any) => (Array.isArray(l) ? l.slice(0, 2000).map(ll).filter(Boolean) : []))
    .filter((l: any[]) => l.length >= 2) : [];
  const circles = Array.isArray(x.circles) ? x.circles.slice(0, 16).map((c: any) => {
    const la = okNum(c?.lat, -90, 90), lo = okNum(c?.lon, -180, 180), km = okNum(c?.km, 0, 20000);
    return la == null || lo == null || km == null ? null : { lat: la, lon: lo, km };
  }).filter(Boolean) : [];
  const points = Array.isArray(x.points) ? x.points.slice(0, 500).map((p: any) => {
    const la = okNum(p?.lat, -90, 90), lo = okNum(p?.lon, -180, 180);
    return la == null || lo == null ? null : { lat: la, lon: lo, label: okTxt(p?.label, 32) };
  }).filter(Boolean) : [];
  const colour = /^#[0-9a-fA-F]{3}([0-9a-fA-F]{3})?$/.test(String(x.colour ?? '')) ? String(x.colour) : undefined;
  if (!lines.length && !circles.length && !points.length) return null;
  return { label: okTxt(x.label, 24) || 'OVERLAY', lines, circles, points, ...(colour ? { colour } : {}) };
}
