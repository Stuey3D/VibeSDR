/**
 * trackBasics.ts — the small, shared half of tracks.ts: the range / bearing / age formatting, the HTML escape and the
 * radio's AIS / APRS capability. ★★ 12-13 web page diet (Stuart: "no point loading map code for a listener who just wants
 * to listen"): sdrTypes.ts and every decoder's report module need only these, and esbuild puts a FILE in one chunk — so
 * while they imported tracks.ts, all of it (the ship icons, cards, rows: the AIR & SEA map's) was in every first visit.
 * tracks.ts re-exports all of this unchanged; import from here in anything the page loads up front.
 */
import { cleanText } from '../utils/safeText';

export type LatLon = { lat: number; lon: number };

export function esc(v: unknown): string {
  return String(v ?? '').replace(/[&<>"']/g, (c) => ({ '&': '&amp;', '<': '&lt;', '>': '&gt;', '"': '&quot;', "'": '&#39;' }[c]!));
}

// ── the capability (the RADIO's /vibeserver.json) ─────────────────────────────────────────────────────────────────
/** ★ AIS: `ais` true = live, false + `aisWhy` = greyed with the reason, absent = this radio cannot reach 162 MHz (an HF+,
 *  an Icom, an HF-only radio) — no control at all (AGENTS.md). The web's aisReadCap. */
export interface AisCap { ok: boolean; why: string; /** ★★★ beta96 MARITIME (AIS + DSC ch 70) offered — the capture holds both */ dsc?: boolean }
export function parseAisCapability(j: unknown): AisCap | undefined {
  if (!j || typeof j !== 'object') return undefined;
  const o = j as Record<string, unknown>;
  if (o.ais === true) return { ok: true, why: '', ...(o.aisDsc === true ? { dsc: true } : {}) };
  if (o.ais === false) {
    const why = typeof o.aisWhy === 'string' ? cleanText(o.aisWhy, 200) : '';
    return { ok: false, why: why || 'AIS is not available on this receiver' };
  }
  return undefined;
}
/** ★ APRS: a listener's decoder, offered only where the server says `"aprs": true` (absent on an older server; false where
 *  the owner switched it off). `aprsHz` = the region's VHF channel from the server's position (144.800 when unsaid). */
export function parseAprsCapability(j: unknown): { on: boolean; hz: number } {
  const o = (j && typeof j === 'object' ? j : {}) as Record<string, unknown>;
  const hz = typeof o.aprsHz === 'number' && Number.isFinite(o.aprsHz) && o.aprsHz > 30e6 && o.aprsHz < 1e9 ? o.aprsHz : 144.8e6;
  return { on: o.aprs === true, hz };
}

// ── shared formatting ──────────────────────────────────────────────────────────────────────────────────────────────
const D2R = Math.PI / 180;
export function rangeBearing(rx: LatLon, lat: number, lon: number): { km: number; nm: number; brg: number } {
  const p1 = rx.lat * D2R, p2 = lat * D2R, dp = (lat - rx.lat) * D2R, dl = (lon - rx.lon) * D2R;
  const h = Math.sin(dp / 2) ** 2 + Math.cos(p1) * Math.cos(p2) * Math.sin(dl / 2) ** 2;
  const km = 2 * 6371.0088 * Math.asin(Math.min(1, Math.sqrt(h)));
  const y = Math.sin(dl) * Math.cos(p2), x = Math.cos(p1) * Math.sin(p2) - Math.sin(p1) * Math.cos(p2) * Math.cos(dl);
  return { km, nm: km / 1.852, brg: (Math.atan2(y, x) / D2R + 360) % 360 };
}
const C8 = ['N', 'NE', 'E', 'SE', 'S', 'SW', 'W', 'NW'];
export const compass8 = (d: number) => C8[Math.round(((d % 360) + 360) % 360 / 45) % 8];
export function ago(s: number): string {
  const v = Math.max(0, Math.round(s));
  return v < 5 ? 'now' : v < 60 ? `${v} s` : v < 3600 ? `${Math.round(v / 60)} min` : `${Math.floor(v / 3600)} h ${Math.round((v % 3600) / 60)} min`;
}
/** "just now" / "12 s ago" — the card's wording (ago() alone is the list's short form). */
export function heardAgo(s: number): string { const a = ago(s); return a === 'now' ? 'just now' : `${a} ago`; }
