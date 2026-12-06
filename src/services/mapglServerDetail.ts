/**
 * mapglServerDetail.ts — the SERVER's High Detail pack, read by HTTP byte range from React Native (GitHub #77).
 *
 * ★★★ THE WEB'S SOURCE, THE APP'S FETCH. The web map reads /mapgl/vibemap-detail.pmtiles on the server it came from
 *     (web/client/src/mapgl.ts). The app's map page lives on a LOCAL origin (MapOverlay: the page is written beside the
 *     bundled packs), so a fetch from inside it would be cross-origin — and an https page could not read an http server at
 *     all (mixed content). So the page asks over the bridge exactly as it does for the phone's copy ({t:'mgrange'}), and
 *     React Native fetches the range — no CORS, no mixed-content rule — and answers base64. The page cannot tell the two apart.
 * ★★ ON DEMAND ONLY (page-load shape): nothing is read until the map is OPEN — one 127-byte probe (the PMTiles header), then
 *    only the ranges the map asks for, which at detail zoom is a handful of few-KB tiles per view. No prefetch, ever.
 * ★★ BOUNDED: the ranges are kept in a byte-bounded LRU (RANGE_CACHE_BYTES) for the pmtiles directories asked again as the
 *    view moves; MapLibre bounds its own tile cache. A 1 GB phone holds at most that much here.
 * ★ A server that ignores Range (answers 200, not 206) is NEVER read whole — the body is abandoned unread and the range is
 *   a miss (coarse map there). The pack is ~250 MB.
 */
import { DETAIL_BYTES, toBase64 } from './mapglDetail';
import { parseContentRange, RangeLru, serverDetailUrl } from './mapglDetailSource';

export { serverDetailUrl };

const PROBE_TIMEOUT_MS = 4000;
/** Under the page's own first wait (mapPackRead.ts PACK_READ_TIMEOUTS_MS[0] = 10 s), so a slow try is retried by the page. */
const RANGE_TIMEOUT_MS = 9000;
const RANGE_CACHE_BYTES = 2 * 1024 * 1024;
/** A "no pack" answer is believed for this long, so reopening the map does not ask again every time — and a pack the owner
 *  installs meanwhile is still found on a later opening (the web asks on every opening — mapgl.ts probeMapGL). */
const NEGATIVE_TTL_MS = 2 * 60 * 1000;

const known = new Map<string, { bytes: number | null; at: number }>();
const cache = new RangeLru(RANGE_CACHE_BYTES);

/** Does this server have the pack? Its total size in bytes, or null. Never throws; the header's magic is checked, so a
 *  server that answers 200 with a page for any path (not a VibeServer) is not mistaken for one with a pack. */
export async function probeServerDetail(url: string): Promise<number | null> {
  const k = known.get(url);
  if (k && (k.bytes != null || Date.now() - k.at < NEGATIVE_TTL_MS)) return k.bytes;
  let bytes: number | null = null;
  const ctrl = new AbortController();
  const t = setTimeout(() => ctrl.abort(), PROBE_TIMEOUT_MS);
  try {
    const r = await fetch(url, { headers: { Range: 'bytes=0-126' }, signal: ctrl.signal, cache: 'no-store' } as RequestInit);
    const cr = r.status === 206 ? parseContentRange(r.headers.get('content-range')) : null;
    if (cr && cr.first === 0) {
      const u = new Uint8Array(await r.arrayBuffer());
      if (String.fromCharCode(...u.subarray(0, 7)) === 'PMTiles') bytes = cr.total;
    } else {
      ctrl.abort();   // ★ a 200 would be the whole pack — never read it
    }
  } catch { /* unreachable, older server, timeout: no pack */ } finally { clearTimeout(t); }
  known.set(url, { bytes, at: Date.now() });
  return bytes;
}

/** Whether the server's pack is the published one (for the source rule and the hint). */
export function serverDetailCurrent(bytes: number | null): boolean { return bytes === DETAIL_BYTES; }

/** Exactly `length` bytes from `offset` of the server's pack, base64 — or null (the page retries, then draws coarse there). */
export async function readServerDetailRange(url: string, offset: number, length: number): Promise<string | null> {
  if (!(length > 0) || !(offset >= 0)) return null;
  const key = url + '#' + offset + ':' + length;
  const hit = cache.get(key);
  if (hit !== undefined) return hit;
  const ctrl = new AbortController();
  const t = setTimeout(() => ctrl.abort(), RANGE_TIMEOUT_MS);
  try {
    const r = await fetch(url, { headers: { Range: `bytes=${offset}-${offset + length - 1}` }, signal: ctrl.signal,
                                 cache: 'no-store' } as RequestInit);
    const cr = r.status === 206 ? parseContentRange(r.headers.get('content-range')) : null;
    if (!cr || cr.first !== offset) { ctrl.abort(); return null; }
    const u = new Uint8Array(await r.arrayBuffer());
    if (u.length === 0 || u.length > length) return null;
    const b64 = toBase64(u);
    cache.set(key, b64);
    return b64;
  } catch {
    return null;
  } finally { clearTimeout(t); }
}

/** When the map closes: the cached ranges go (the next map may be on another server). */
export function dropServerDetailCache(): void { cache.clear(); }
