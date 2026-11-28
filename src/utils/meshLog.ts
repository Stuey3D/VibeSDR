// meshLog.ts — THE HOURLY MESH LOG in the gallery (b98), ONE rule for the web client (web/client/src/main.ts) and the app
// (src/components/GalleryOverlay.tsx / MeshLogView.tsx). Stuart 2026-11-28: "store these public messages in a time stamped
// list in the gallery split every hour. same with the other mesh network public channel messages."
//
// The server (android/app/src/main/cpp/vibe_mesh_gallery.h — keep the two in step) keeps ONE item per network per UTC hour,
// kind "meshlog", a readable .txt with one message a line:
//     14:03:12 · Public · Alice · a1b2c3d4 · 2 · a3 9f · 7.5 · -42 · 869.525 · hello from the hill
//     time (UTC) · channel · sender · sender id · hops · route · SNR dB · level dBFS · MHz · message   ("-" = not known)
// and its index line carries "mnet" (the network), "mn" (messages kept) and "mx" (past the hour's cap, not stored).
// Pure functions only (scripts/test_mesh_log.ts drives them): the list's title in the VIEWER's time zone, the parse, the
// channel / network / text filter, and the .txt / .csv exports.
// ★ Text from the air is shown as text — never parsed for links, never HTML.

export const MESH_NETS = ['meshcore', 'meshtastic', 'meshcom', 'fanet', 'loraaprs'] as const;
export type MeshNet = typeof MESH_NETS[number];
const NET_NAMES: Record<string, string> = { meshcore: 'MeshCore', meshtastic: 'Meshtastic', meshcom: 'MeshCom', fanet: 'FANET', loraaprs: 'LoRa APRS' };
export function meshNetName(net: string): string { return NET_NAMES[net] || 'LoRa'; }
/** The mode-icon id of a network's glyph (src/utils/modeIcons.ts modeIconFor) — our own drawings, never a logo. */
export function meshNetIconId(net: string): string { return net === 'loraaprs' ? 'aprs' : `meshlog-${net}`; }

export interface MeshLogItem { k: string; t: number; title?: string; mnet?: string; mn?: number; mx?: number; s?: string; f?: string }
export function isMeshLog(it: { k: string }): boolean { return it.k === 'meshlog'; }
/** The item's network: "mnet", else its slot ("meshlog-<net>-YYYY-MM-DD-HH"), else its title's first word. */
export function meshNetOf(it: MeshLogItem): string {
  if (typeof it.mnet === 'string' && it.mnet) return it.mnet;
  const m = /^meshlog-([a-z]+)-\d{4}-\d\d-\d\d-\d\d$/.exec(it.s || '');
  if (m) return m[1];
  const w = (it.title || '').split(' ')[0].toLowerCase();
  return MESH_NETS.find((n) => meshNetName(n).toLowerCase().startsWith(w)) || '';
}

const p2 = (n: number) => String(n).padStart(2, '0');
/** "14:00" in the viewer's zone (or UTC). */
export function hhmm(t: number, utc = false): string {
  const d = new Date(t * 1000);
  return utc ? `${p2(d.getUTCHours())}:${p2(d.getUTCMinutes())}` : `${p2(d.getHours())}:${p2(d.getMinutes())}`;
}
export function hhmmss(t: number, utc = false): string {
  const d = new Date(t * 1000);
  return utc ? `${p2(d.getUTCHours())}:${p2(d.getUTCMinutes())}:${p2(d.getUTCSeconds())}` : `${p2(d.getHours())}:${p2(d.getMinutes())}:${p2(d.getSeconds())}`;
}
export function ymd(t: number, utc = false): string {
  const d = new Date(t * 1000);
  return utc ? `${d.getUTCFullYear()}-${p2(d.getUTCMonth() + 1)}-${p2(d.getUTCDate())}` : `${d.getFullYear()}-${p2(d.getMonth() + 1)}-${p2(d.getDate())}`;
}
/** The messages an item holds ("mn"), else the count in its title. */
export function meshCountOf(it: MeshLogItem): { n: number; x: number } {
  const n = typeof it.mn === 'number' ? it.mn : Number(/· (\d+) messages?/.exec(it.title || '')?.[1] || 0);
  const x = typeof it.mx === 'number' ? it.mx : Number(/· (\d+) more not stored/.exec(it.title || '')?.[1] || 0);
  return { n, x };
}
/** Whether the item's hour is the one running now (it is still growing). */
export function meshIsLive(it: MeshLogItem, nowSec: number): boolean { return Math.floor(it.t / 3600) === Math.floor(nowSec / 3600); }
/** ★ The list's title in the VIEWER's time: "MeshCore public · 14:00–15:00 · 37 messages" (`utc`: "… UTC"). An hour
 *  that is still running says "so far". */
export function meshLogTitle(it: MeshLogItem, nowSec: number, utc = false): string {
  const { n, x } = meshCountOf(it);
  const net = meshNetName(meshNetOf(it));
  const live = meshIsLive(it, nowSec);
  return `${net} public · ${hhmm(it.t, utc)}–${hhmm(it.t + 3600, utc)}${utc ? ' UTC' : ''} · ${n} ${n === 1 ? 'message' : 'messages'}`
    + (live ? ' so far' : '') + (x ? ` · ${x} more not stored` : '');
}
/** The zone the viewer reads in, for the viewer's line ("local time (Europe/London)"). */
export function localZoneName(): string {
  try { return Intl.DateTimeFormat().resolvedOptions().timeZone || 'local time'; } catch { return 'local time'; }
}

export interface MeshRow {
  t: number;          ///< UTC seconds
  net: string;
  channel: string; from: string; id: string;
  hops: number | null; route: string; snr: number | null; level: number | null; mhz: number | null;
  text: string;
}
const DOT = ' · ';
const dash = (s: string) => (s === '-' ? '' : s);
const numOr = (s: string): number | null => { if (s === '-' || s === '') return null; const v = Number(s); return Number.isFinite(v) ? v : null; };
/** An item's body → its messages, oldest first. `hourT`: the item's "t" (its hour's start, UTC). Lines that are not
 *  messages (the head, a note) are skipped; a damaged line costs that line only. */
export function parseMeshLog(body: string, hourT: number, net: string): MeshRow[] {
  const out: MeshRow[] = [];
  const base = Math.floor(hourT / 3600) * 3600;
  for (const l of String(body || '').split('\n')) {
    const m = /^(\d\d):(\d\d):(\d\d) · /.exec(l);
    if (!m) continue;
    const f: string[] = []; let q = 11;
    for (let i = 0; i < 8; i++) { const d = l.indexOf(DOT, q); if (d < 0) break; f.push(l.slice(q, d)); q = d + DOT.length; }
    if (f.length !== 8) continue;
    const secs = (Number(m[2]) * 60 + Number(m[3]));   // ★ into its hour (an item holds one hour)
    out.push({ t: base + secs, net, channel: dash(f[0]), from: dash(f[1]), id: dash(f[2]), hops: numOr(f[3]), route: dash(f[4]),
               snr: numOr(f[5]), level: numOr(f[6]), mhz: numOr(f[7]), text: l.slice(q) });
  }
  return out;
}
/** Several items' rows (one hour, every network), OLDEST FIRST — a chat thread, read down to the newest (Stuart 11-28). */
export function mergeMeshRows(lists: MeshRow[][]): MeshRow[] { return lists.flat().sort((a, b) => a.t - b.t || a.net.localeCompare(b.net)); }
/** The channels the rows hold, the busiest first. */
export function meshChannels(rows: MeshRow[]): string[] {
  const n = new Map<string, number>();
  for (const r of rows) n.set(r.channel || '-', (n.get(r.channel || '-') || 0) + 1);
  return [...n.entries()].sort((a, b) => b[1] - a[1] || a[0].localeCompare(b[0])).map((e) => e[0]);
}
export function meshNetsOf(rows: MeshRow[]): string[] { return MESH_NETS.filter((n) => rows.some((r) => r.net === n)); }
export interface MeshFilter { net?: string; channel?: string; query?: string }
/** The rows a filter keeps: one network ('' = all), one channel ('' = all), and a search over sender, id, channel and text. */
export function filterMeshRows(rows: MeshRow[], f: MeshFilter): MeshRow[] {
  const q = (f.query || '').trim().toLowerCase();
  return rows.filter((r) => (!f.net || r.net === f.net) && (!f.channel || (r.channel || '-') === f.channel)
    && (!q || `${r.from}\n${r.id}\n${r.channel}\n${r.text}`.toLowerCase().includes(q)));
}
/** A row's journey in words: "direct", "2 hops", "2 hops via a3 9f". */
export function meshHopsText(r: MeshRow): string {
  const h = r.hops == null ? '' : r.hops === 0 ? 'direct' : `${r.hops} ${r.hops === 1 ? 'hop' : 'hops'}`;
  return r.route ? `${h ? `${h} ` : ''}via ${r.route}` : h;
}
/** ★ The .txt export: one message a line, in the zone the viewer chose. */
export function meshLogTxt(rows: MeshRow[], heading: string, utc: boolean): string {
  const zone = utc ? 'UTC' : localZoneName();
  const lines = [heading, `Times: ${zone}. Public channel messages as this server decoded them.`, ''];
  for (const r of [...rows].sort((a, b) => a.t - b.t)) {
    const parts = [`${ymd(r.t, utc)} ${hhmmss(r.t, utc)}`, meshNetName(r.net), r.channel || '-', r.from || r.id || '-'];
    const j = meshHopsText(r);
    if (j) parts.push(j);
    if (r.snr != null) parts.push(`SNR ${r.snr} dB`);
    lines.push(`${parts.join(DOT)}: ${r.text}`);
  }
  return lines.join('\n') + '\n';
}
const csvCell = (v: string | number | null) => {
  if (v == null) return '';
  const s = String(v);
  // ★ a cell a spreadsheet would run as a formula is quoted with a leading apostrophe (CSV injection)
  const safe = /^[=+\-@\t\r]/.test(s) && !/^-?\d+(\.\d+)?$/.test(s) ? `'${s}` : s;
  return /[",\n\r]/.test(safe) || safe !== s ? `"${safe.replace(/"/g, '""')}"` : safe;
};
/** ★ The .csv export: a header row, then one message a row, oldest first; both times (UTC ISO and the viewer's own). */
export function meshLogCsv(rows: MeshRow[]): string {
  const head = ['utc', 'local', 'network', 'channel', 'sender', 'sender_id', 'hops', 'route', 'snr_db', 'level_dbfs', 'mhz', 'message'];
  const out = [head.join(',')];
  for (const r of [...rows].sort((a, b) => a.t - b.t)) {
    out.push([new Date(r.t * 1000).toISOString().replace('.000Z', 'Z'), `${ymd(r.t)} ${hhmmss(r.t)}`, meshNetName(r.net), r.channel, r.from, r.id,
              r.hops, r.route, r.snr, r.level, r.mhz, r.text].map(csvCell).join(','));
  }
  return out.join('\r\n') + '\r\n';
}
/** "MeshCore public 2026-11-28 1400" + ext — the export's file name (the viewer's zone, or UTC). */
export function meshExportName(net: string, hourT: number, ext: 'txt' | 'csv', utc: boolean): string {
  const n = net ? meshNetName(net) : 'Mesh';
  return `${n} public ${ymd(hourT, utc)} ${hhmm(hourT, utc).replace(':', '')}${utc ? ' UTC' : ''}.${ext}`;
}
/** The gallery items for the same hour as `it` (every network), at most 5 — the viewer's ALL NETWORKS. */
export function sameHourItems<T extends MeshLogItem>(it: T, list: T[]): T[] {
  const h = Math.floor(it.t / 3600);
  const seen = new Set<string>();
  const out: T[] = [];
  for (const x of [it, ...list]) {
    if (!isMeshLog(x) || Math.floor(x.t / 3600) !== h) continue;
    const n = meshNetOf(x);
    if (!n || seen.has(n)) continue;
    seen.add(n); out.push(x);
    if (out.length >= 5) break;
  }
  return out;
}
/** The words under the viewer's list ("12 of 37 messages · times in Europe/London"). */
export function meshShownLine(shown: number, total: number, utc: boolean): string {
  return `${shown === total ? `${total}` : `${shown} of ${total}`} ${total === 1 ? 'message' : 'messages'} · times in ${utc ? 'UTC' : localZoneName()}`;
}
/** The rows the viewer draws at most at once (the item holds ≤ 2,000 per network; 5 networks merged ≤ 10,000). */
export const MESH_VIEW_MAX = 2500;
