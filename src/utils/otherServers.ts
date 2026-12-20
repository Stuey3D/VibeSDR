/* ★★★ "OTHER SERVERS I HOST" (Stuart 12-20) — the clients' half of android/app/src/main/cpp/vibe_other_servers.h: the
 * owner's links to their other SDR servers, published as `otherServers: [{type, url, desc}]` by vibeserver.json, the front
 * door's /vibeserver/radios and the directory. The web landing, the app's landing and the app's Server mode all use this.
 *
 * ★ A LINK, NEVER A RADIO: it is not counted, not asked whether it is up, and opens the other server's own page (or, in the
 *   app, our own receiver screen when the app speaks that server's protocol).
 * ★ Checked again here: the text came from somebody else's server. Pure — tested by scripts/test_other_servers.ts.
 */
export type OtherServerType = 'ubersdr' | 'owrx' | 'kiwi' | 'web888' | 'fmdx' | 'vibeserver' | 'websdr' | 'phantomsdr'
  | 'novasdr' | 'fernsdr' | 'vertexsdr' | 'nosdr' | 'other';
export interface OtherServer { type: OtherServerType; url: string; desc: string }

/** Type word → the name shown. The order is the dropdown's. */
export const OTHER_SERVER_TYPES: ReadonlyArray<readonly [OtherServerType, string]> = [
  ['ubersdr', 'UberSDR'], ['owrx', 'OpenWebRX+'], ['kiwi', 'KiwiSDR'], ['web888', 'Web-888'], ['fmdx', 'FM-DX'],
  ['vibeserver', 'VibeServer'], ['websdr', 'WebSDR'], ['phantomsdr', 'PhantomSDR'], ['novasdr', 'NovaSDR'],
  ['fernsdr', 'FernSDR'], ['vertexsdr', 'VertexSDR'], ['nosdr', 'no-sdr'], ['other', 'Other SDR server'],
];
export const OTHER_SERVERS_MAX = 12;
export const OTHER_SERVERS_HEAD = 'Other servers I host';
export const OTHER_SERVERS_SUB = 'clicking these will take you to the servers own page';

export function otherServerName(t: OtherServerType): string {
  return OTHER_SERVER_TYPES.find(([k]) => k === t)?.[1] ?? 'Other SDR server';
}
/** The types this app opens on its own receiver screen; every other type is the server's own web page. */
export type NativeServerType = 'ubersdr' | 'owrx' | 'kiwi' | 'web888' | 'fmdx' | 'vibeserver';
export function nativeServerType(t: OtherServerType): NativeServerType | null {
  return t === 'ubersdr' || t === 'owrx' || t === 'kiwi' || t === 'web888' || t === 'fmdx' || t === 'vibeserver' ? t : null;
}
/** http(s) with a host, nothing that could leave an attribute; else ''. The same test as vibe_other_servers.h safeUrl. */
export function otherServerUrl(v: unknown): string {
  const u = typeof v === 'string' ? v.trim() : '';
  // eslint-disable-next-line no-control-regex
  return u.length <= 300 && /^https?:\/\/[^\u0000-\u0020\u007f"'<>\\/?#][^\u0000-\u0020\u007f"'<>\\]*$/i.test(u) ? u : '';
}
/** A published list (or the stored text) → clean rows. Junk = none. */
export function otherServersOf(v: unknown): OtherServer[] {
  let a = v;
  if (typeof a === 'string') { try { a = a ? JSON.parse(a) : []; } catch { a = []; } }
  if (!Array.isArray(a)) return [];
  const out: OtherServer[] = [];
  for (const e of a) {
    if (out.length >= OTHER_SERVERS_MAX) break;
    if (!e || typeof e !== 'object') continue;
    const r = e as Record<string, unknown>;
    const url = otherServerUrl(r.url);
    if (!url) continue;
    // eslint-disable-next-line no-control-regex
    const desc = typeof r.desc === 'string' ? [...r.desc.replace(/[\u0000-\u001f\u007f]/g, ' ').trim()].slice(0, 80).join('').trim() : '';
    out.push({ type: OTHER_SERVER_TYPES.some(([k]) => k === r.type) ? r.type as OtherServerType : 'other', url, desc });
  }
  return out;
}
/** A link's one name, for a page title or a screen reader: the owner's words, else the software's — never the raw link.
 *  ★ A ROW draws the description on the left and the software's name beside its logo on the right; with no description, just
 *    name and logo (Stuart 12-20). */
export function otherServerText(s: OtherServer): string { return s.desc || otherServerName(s.type); }
/** Editor rows → the stored text ('' = none). Rows whose link will not do are left out, as the server does. */
export function otherServersText(rows: ReadonlyArray<{ type: string; url: string; desc: string }>): string {
  const v = otherServersOf(rows as unknown);
  return v.length ? JSON.stringify(v) : '';
}
/** Why an editor row would not be saved; '' = fine, or still untouched. */
export function otherServerRowWhy(r: { url: string; desc: string }): string {
  if (!r.url.trim()) return r.desc.trim() ? 'This one needs its link.' : '';
  return otherServerUrl(r.url) ? '' : 'This link will not be saved. It has to start with https:// or http://.';
}
