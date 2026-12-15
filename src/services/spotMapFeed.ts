/**
 * spotMapFeed.ts — ★★★ 12-15 THE FEEDS OF THE NATIVE SPOT AND HFDL MAPS (NativeSpotMap / NativeHfdlMap). What the WebView
 * page did for itself, done by React Native:
 *
 *   · the DIGI / CW map on a REMOTE receiver opens its own /ws/dxcluster (the registered session's uuid — the server rejects
 *     a random one) and subscribes to the digital or CW spots, as the page's connect(): the server replays its buffer, then
 *     streams; a dropped socket comes back after 3 s. A bad frame is counted, never silently lost (the page's __badSpots).
 *     ★ On the app's own decoder (local) there is no socket: the screen pushes the spots it already has (a second socket
 *     would steal the decoder panel's stream — the page's rule).
 *   · the HFDL map polls /addon/hfdl/aircraft every 5 s and /groundstations after each, and /api/description once for the
 *     receiver — React Native's fetch on the instance's own origin (the page's hostFetch: only these paths, 10 s timeout).
 */
import { USER_AGENT } from '../constants/version';
import { isAllowedHostFetchPath } from '../utils/pageSafety';

/** One /ws/dxcluster text frame → the spot's data when it is the kind asked for, else null (thrown = a bad frame). */
export function parseSpotFrame(text: string, cw: boolean): Record<string, unknown> | null {
  const m = JSON.parse(text);
  if (!m || typeof m !== 'object') return null;
  if ((m.type === 'digital_spot' && !cw) || (m.type === 'cw_spot' && cw)) return m.data && typeof m.data === 'object' ? m.data : {};
  return null;
}
export function spotSocketUrl(wsBase: string, uuid: string): string {
  return wsBase.replace(/\/+$/, '').replace(/^http/, 'ws') + '/ws/dxcluster?user_session_id=' + encodeURIComponent(uuid);
}

export class SpotSocket {
  private ws: WebSocket | null = null;
  private timer: ReturnType<typeof setTimeout> | null = null;
  private dead = false;
  bad = 0;
  private badLog = 0;
  constructor(private url: string, private cw: boolean, private onSpot: (d: Record<string, unknown>) => void) { this.open(); }
  private open() {
    if (this.dead) return;
    const ws = new (WebSocket as unknown as { new (u: string, p: undefined, o: { headers: Record<string, string> }): WebSocket })(
      this.url, undefined, { headers: { 'User-Agent': USER_AGENT } });
    this.ws = ws;
    ws.onopen = () => { try { ws.send(JSON.stringify({ type: this.cw ? 'subscribe_cw_spots' : 'subscribe_digital_spots' })); } catch { /* closes */ } };
    ws.onmessage = (e) => {
      if (typeof e.data !== 'string') return;
      try { const d = parseSpotFrame(e.data, this.cw); if (d) this.onSpot(d); }
      catch (x) {
        this.bad++;
        const now = Date.now();
        if (now - this.badLog > 10000) { this.badLog = now; console.error(`[fault] map dxcluster: dropped bad spot (${this.bad} total)`, x); }
      }
    };
    ws.onclose = () => { if (this.ws === ws) this.ws = null; if (!this.dead) this.timer = setTimeout(() => this.open(), 3000); };
    ws.onerror = () => { /* onclose follows */ };
  }
  close() {
    this.dead = true;
    if (this.timer) clearTimeout(this.timer);
    try { this.ws?.close(); } catch { /* gone */ }
    this.ws = null;
  }
}

/** The page's hostFetch: GET base+path as JSON, null on anything wrong (a poll treats null as "no data this tick"). */
export async function hostJson(baseUrl: string, path: string, timeoutMs = 10000): Promise<unknown> {
  if (!isAllowedHostFetchPath(path)) return null;
  try {
    const r = await fetch(baseUrl.replace(/\/+$/, '') + path, { signal: AbortSignal.timeout(timeoutMs) });
    if (!r.ok) return null;
    return JSON.parse(await r.text());
  } catch { return null; }
}
