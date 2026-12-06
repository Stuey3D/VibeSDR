/**
 * mapglDetailSource.ts — WHERE the map's High Detail pack is read from: this phone, the connected server, or nowhere.
 *
 * ★★★ GitHub #77 (b102, Stuart: "I never accounted for the client not having the high detailed maps and the server having
 *     them"). The web map streams the pack from the SERVER (web/client/src/mapgl.ts probeMapGL — HEAD /mapgl/vibemap-detail.pmtiles);
 *     the app only ever read a copy downloaded to the PHONE (mapglDetail.ts). The design covered "the phone's copy covers servers
 *     without one" and nobody covered the reverse — so an app on a server that HAS the pack drew the coarse map.
 *
 * ★★ THE RULE (pickDetailSource):
 *      1. the phone's copy, when it is the published pack — offline, no data;
 *      2. the server's, when it is the published pack — streamed by byte range, only the tiles in view;
 *      3. the phone's older copy — still detail, and still no data;
 *      4. the server's older pack;
 *      5. none: the basic map, exactly as before (older servers have no /mapgl/ pack — unchanged).
 *    "Published" = DETAIL_BYTES (mapglDetail.ts): a pack of any other size is an older one (the same test detailOutdated makes).
 *
 * ★ Pure — no React Native, no file system — so scripts/test_map_detail_source.ts runs it under plain node.
 */

export type DetailSource = 'phone' | 'server' | 'none';

export interface DetailCandidates {
  /** a pack is installed on this phone */
  phoneInstalled: boolean;
  /** …and it is the published one (not detailOutdated) */
  phoneCurrent: boolean;
  /** the server's pack's total size in bytes, as its Range answer said; null = the server has none (or is not a VibeServer) */
  serverBytes: number | null;
}

export function pickDetailSource(c: DetailCandidates, publishedBytes: number): DetailSource {
  if (c.phoneInstalled && c.phoneCurrent) return 'phone';
  const server = c.serverBytes != null && c.serverBytes > 0;
  if (server && c.serverBytes === publishedBytes) return 'server';
  if (c.phoneInstalled) return 'phone';
  if (server) return 'server';
  return 'none';
}

/** "bytes 0-126/250319197" → { first: 0, last: 126, total: 250319197 }; anything else → null. */
export function parseContentRange(h: string | null | undefined): { first: number; last: number; total: number } | null {
  const m = /^\s*bytes\s+(\d+)-(\d+)\/(\d+)\s*$/i.exec(String(h ?? ''));
  if (!m) return null;
  const first = Number(m[1]), last = Number(m[2]), total = Number(m[3]);
  if (!(last >= first) || !(total > last)) return null;
  return { first, last, total };
}

/** The server's /mapgl/ pack URL — at the ROOT of its origin, as the web page asks (mapgl.ts mapglBase: "the map belongs to
 *  the machine, not to a radio"; the front door answers /mapgl/ itself). null for anything that is not a plain http(s) URL.
 *  ★★★ NEVER THROUGH THE DIRECTORY'S WORKER: a <slug>.vibeserver.vibesdr.net address is the Worker's (it establishes the
 *      connection, nothing more) — the app's baseUrl is normally the server's direct address already (sdrTypes.ts
 *      vibeDirectUrl); if it is not, the map stays basic rather than pull tiles through the Worker one billed request at a time. */
export function serverDetailUrl(base: string | null | undefined): string | null {
  const m = /^(https?:\/\/[^/?#\\\s]+)/i.exec(String(base ?? '').trim());
  if (!m || m[1].includes('@')) return null;   // ★ no userinfo: the authority is the host, nothing else
  const host = m[1].replace(/^https?:\/\//i, '').replace(/:\d+$/, '').toLowerCase();
  if (host === 'vibesdr.net' || host.endsWith('.vibesdr.net')) return null;
  return m[1] + '/mapgl/vibemap-detail.pmtiles';
}

/** A tiny byte-bounded LRU for the streamed ranges (the pmtiles directories are asked again as the view moves). Bounded by
 *  BYTES, not entries, so a 1 GB phone never holds more than `maxBytes` of map here (MapLibre keeps its own bounded tile cache). */
export class RangeLru {
  private m = new Map<string, string>();
  private bytes = 0;
  private readonly maxBytes: number;
  constructor(maxBytes: number) { this.maxBytes = maxBytes; }
  get(k: string): string | undefined {
    const v = this.m.get(k);
    if (v !== undefined) { this.m.delete(k); this.m.set(k, v); }
    return v;
  }
  set(k: string, v: string): void {
    if (v.length > this.maxBytes) return;
    const old = this.m.get(k);
    if (old !== undefined) { this.m.delete(k); this.bytes -= old.length; }
    this.m.set(k, v); this.bytes += v.length;
    while (this.bytes > this.maxBytes) {
      const first = this.m.keys().next();
      if (first.done) break;
      this.bytes -= (this.m.get(first.value) ?? '').length;
      this.m.delete(first.value);
    }
  }
  clear(): void { this.m.clear(); this.bytes = 0; }
  get size(): number { return this.bytes; }
}
