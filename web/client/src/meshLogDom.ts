/**
 * meshLogDom.ts — THE HOURLY MESH LOG in the web gallery's viewer (b98; Stuart 2026-11-28: "store these public messages in
 * a time stamped list in the gallery split every hour"). An item of kind "meshlog" (vibe_mesh_gallery.h) opens here as a
 * readable list instead of its raw .txt: the hour's messages as a CHAT THREAD — oldest at the top, newest at the bottom,
 * a bubble each (sender and time above the text), the running hour opened at its newest and new messages arriving below, the time in the viewer's own zone (LOCAL / UTC
 * key), the network (when the same hour holds more than one) and channel as chips, a search box, and EXPORT .TXT / .CSV
 * of exactly what is shown. The current hour's item still grows: while it is open it is read again once a minute.
 * ★ The rules are src/utils/meshLog.ts (the app's too); this file only draws. Text from the air is set as textContent —
 *   never HTML, never a link.
 * ★ Bounded: at most MESH_VIEW_MAX rows are drawn (an hour holds ≤ 2,000 per network); the rest are counted.
 */
import { MESH_VIEW_MAX, filterMeshRows, hhmmss, meshChannels, meshExportName, meshHopsText, meshLogCsv, meshLogTitle, meshLogTxt,
         meshNetIconId, meshNetName, meshNetsOf, meshShownLine, mergeMeshRows, ymd, type MeshRow } from '../../../src/utils/meshLog';
import { addModeIcon } from './modeIconDom';

export interface MeshLogSource { it: { k: string; t: number; title?: string; mnet?: string; mn?: number; mx?: number; s?: string; f?: string }; net: string; body: string }

let cssDone = false;
function ensureCss() {
  if (cssDone) return;
  cssDone = true;
  const st = document.createElement('style');
  st.textContent = `#galMesh .mlBar{display:flex;flex-wrap:wrap;gap:6px;align-items:center;margin:6px 0}`
    + `#galMesh .mlBar .btn{font-size:12px;padding:3px 10px;min-height:0}`
    + `#galMesh input[type=search]{flex:1 1 12em;min-width:0;padding:5px 8px;font:inherit;color:var(--btn-text);`
    + `background:var(--btn-bg);border:1px solid var(--btn-border);border-radius:6px}`
    // ★ a chat thread: oldest at the top, newest at the bottom, one bubble a message (sender + time above the text)
    + `#galMeshList{max-height:52vh;overflow-y:auto;border:1px solid var(--btn-border);border-radius:8px;background:rgba(0,0,0,0.25);padding:6px 0}`
    + `#galMeshList .mlRow{margin:0 8px 6px;padding:5px 10px 6px;max-width:calc(100% - 40px);width:fit-content;min-width:min(14em,calc(100% - 40px));`
    + `box-sizing:border-box;background:var(--btn-bg);border:1px solid var(--btn-border);border-radius:12px 12px 12px 3px;overflow-wrap:anywhere}`
    + `#galMeshList .mlRow:last-child{margin-bottom:0}`
    + `#galMeshList .mlHead{display:flex;gap:4px 10px;font-size:12px;align-items:baseline}`
    + `#galMeshList .mlFrom{color:var(--btn-active-tx);font-weight:600;min-width:0;overflow:hidden;text-overflow:ellipsis;white-space:nowrap}`
    + `#galMeshList .mlTime{font-variant-numeric:tabular-nums;color:var(--freq);margin-left:auto;white-space:nowrap}`
    + `#galMeshList .mlText{color:var(--btn-text);margin-top:2px;white-space:pre-wrap;font-size:14px;line-height:1.35}`
    + `#galMeshList .mlMeta{display:flex;flex-wrap:wrap;gap:0 8px;font-size:11px;color:var(--text-dim);margin-top:3px}`
    + `#galMesh .mlEmpty{padding:10px}`;
  document.head.appendChild(st);
}
function key(label: string, on: boolean, aria: string, click: () => void, icon = ''): HTMLButtonElement {
  const b = document.createElement('button'); b.type = 'button'; b.className = 'btn' + (on ? ' on' : '');
  b.textContent = label; b.setAttribute('aria-pressed', on ? 'true' : 'false'); b.setAttribute('aria-label', aria); b.title = aria;
  if (icon) addModeIcon(b, icon);
  b.onclick = click;
  return b;
}
function save(name: string, text: string, type: string) {
  try {
    const url = URL.createObjectURL(new Blob([text], { type }));
    const a = document.createElement('a'); a.href = url; a.download = name; document.body.appendChild(a); a.click(); a.remove();
    setTimeout(() => URL.revokeObjectURL(url), 2000);
  } catch { /* an old browser: DOWNLOAD above still saves the server's .txt */ }
}

/** Draw the viewer into `el` for `sources` (the opened item first, then the same hour's other networks). `parse` turns a
 *  source into rows. Returns a repaint for new sources (the live hour's re-read). */
export function meshLogView(el: HTMLElement, first: MeshLogSource, parse: (s: MeshLogSource) => MeshRow[]): (sources: MeshLogSource[]) => void {
  ensureCss();
  let sources: MeshLogSource[] = [first];
  let net = first.net, channel = '', query = '', utc = false;
  let searchHad = false;
  const liveHour = () => Math.floor(first.it.t / 3600) === Math.floor(Date.now() / 3600000);
  /* ★ WHERE THE THREAD SITS (Stuart 11-28: "like an SMS chat thread … on opening the current hour, scroll to the bottom"):
   *  'open' / 'view' (a filter, the search, LOCAL/UTC) — the running hour at its newest (the bottom), a finished hour at its
   *  start (the top, read in order); 'live' (the minute's re-read) — at the bottom if the reader was there, so new messages
   *  come into view, else exactly where they had scrolled to. */
  const paint = (mode: 'open' | 'view' | 'live' = 'view') => {
    const prev = el.querySelector('#galMeshList') as HTMLElement | null;
    const wasBottom = !prev || prev.scrollHeight - prev.scrollTop - prev.clientHeight < 24, prevTop = prev ? prev.scrollTop : 0;
    const rows = mergeMeshRows(sources.map(parse));
    const nets = meshNetsOf(rows);
    if (net && !nets.includes(net) && nets.length) net = nets.includes(first.net) ? first.net : '';
    const byNet = filterMeshRows(rows, { net });
    const chans = meshChannels(byNet);
    if (channel && !chans.includes(channel)) channel = '';
    const shown = filterMeshRows(byNet, { channel, query });
    const focusSearch = searchHad; searchHad = false;
    el.innerHTML = '';
    // ── the title line (the viewer's zone) ──
    const now = Date.now() / 1000;
    const h = document.createElement('div'); h.className = 'hint';
    h.textContent = sources.length > 1 && !net
      ? `Mesh public · ${ymd(first.it.t, utc)} ${hhmmss(first.it.t, utc).slice(0, 5)}–${hhmmss(first.it.t + 3600, utc).slice(0, 5)}${utc ? ' UTC' : ''} · every network`
      : meshLogTitle((sources.find((s) => s.net === net) || first).it, now, utc);
    el.appendChild(h);
    // ── networks (only when the hour holds more than one) ──
    if (nets.length > 1) {
      const r = document.createElement('div'); r.className = 'mlBar'; r.setAttribute('role', 'group'); r.setAttribute('aria-label', 'Network');
      r.appendChild(key('ALL NETWORKS', !net, 'Every network heard this hour', () => { net = ''; paint(); }));
      for (const n of nets) r.appendChild(key(meshNetName(n), net === n, `Only ${meshNetName(n)}`, () => { net = n; paint(); }, meshNetIconId(n)));
      el.appendChild(r);
    }
    // ── channels ──
    if (chans.length > 1) {
      const r = document.createElement('div'); r.className = 'mlBar'; r.setAttribute('role', 'group'); r.setAttribute('aria-label', 'Channel');
      r.appendChild(key('ALL CHANNELS', !channel, 'Every channel', () => { channel = ''; paint(); }));
      for (const c of chans.slice(0, 12)) r.appendChild(key(c === '-' ? 'NO CHANNEL' : c, channel === c, `Only channel ${c}`, () => { channel = c; paint(); }));
      el.appendChild(r);
    }
    // ── search, the zone, the exports ──
    const bar = document.createElement('div'); bar.className = 'mlBar';
    const q = document.createElement('input'); q.type = 'search'; q.id = 'galMeshSearch'; q.placeholder = 'Search sender, channel or message…';
    q.setAttribute('aria-label', 'Search the messages'); q.value = query;
    q.oninput = () => { query = q.value; searchHad = true; paint(); };
    bar.appendChild(q);
    bar.appendChild(key(utc ? 'UTC' : 'LOCAL', utc, utc ? 'Times in UTC — show local time' : 'Times in your local time — show UTC',
                        () => { utc = !utc; paint(); }));
    const heading = h.textContent || 'Mesh public messages';
    bar.appendChild(key('EXPORT .TXT', false, 'Save the messages shown as a text file',
                        () => save(meshExportName(net, first.it.t, 'txt', utc), meshLogTxt(shown, heading, utc), 'text/plain;charset=utf-8')));
    bar.appendChild(key('EXPORT .CSV', false, 'Save the messages shown as a spreadsheet (CSV)',
                        () => save(meshExportName(net, first.it.t, 'csv', utc), '﻿' + meshLogCsv(shown), 'text/csv;charset=utf-8')));
    el.appendChild(bar);
    // ── the list ──
    const list = document.createElement('div'); list.id = 'galMeshList'; list.setAttribute('role', 'list');
    if (!shown.length) {
      const e = document.createElement('div'); e.className = 'hint mlEmpty';
      e.textContent = rows.length ? 'No message matches.' : 'No messages in this item.';
      list.appendChild(e);
    }
    // ★ oldest first; past MESH_VIEW_MAX the NEWEST are drawn (the bottom of the thread is the point)
    for (const r of shown.slice(-MESH_VIEW_MAX)) {
      const row = document.createElement('div'); row.className = 'mlRow'; row.setAttribute('role', 'listitem');
      const hd = document.createElement('div'); hd.className = 'mlHead';
      const fr = document.createElement('span'); fr.className = 'mlFrom'; fr.textContent = r.from || r.id || 'unknown sender';
      if (r.id && r.from && r.id !== r.from) fr.title = r.id;
      hd.appendChild(fr);
      const tm = document.createElement('span'); tm.className = 'mlTime'; tm.textContent = hhmmss(r.t, utc); tm.title = `${ymd(r.t, true)} ${hhmmss(r.t, true)} UTC`;
      hd.appendChild(tm);
      const tx = document.createElement('div'); tx.className = 'mlText'; tx.textContent = r.text;
      const meta = document.createElement('div'); meta.className = 'mlMeta';
      if (sources.length > 1 && !net) { const n = document.createElement('span'); n.textContent = meshNetName(r.net); addModeIcon(n, meshNetIconId(r.net)); meta.appendChild(n); }
      if (r.channel) { const c = document.createElement('span'); c.textContent = r.channel; meta.appendChild(c); }
      const j = meshHopsText(r); if (j) { const s = document.createElement('span'); s.textContent = j; meta.appendChild(s); }
      if (r.snr != null) { const s = document.createElement('span'); s.textContent = `SNR ${r.snr} dB`; meta.appendChild(s); }
      row.appendChild(hd); row.appendChild(tx); if (meta.childElementCount) row.appendChild(meta);
      list.appendChild(row);
    }
    el.appendChild(list);
    if (mode === 'live') list.scrollTop = wasBottom ? list.scrollHeight : prevTop;
    else list.scrollTop = liveHour() ? list.scrollHeight : 0;
    const foot = document.createElement('div'); foot.className = 'hint'; foot.id = 'galMeshFoot';
    foot.textContent = meshShownLine(shown.length, byNet.length, utc)
      + (shown.length > MESH_VIEW_MAX ? ` · the newest ${MESH_VIEW_MAX} drawn — search to narrow, or EXPORT for all` : '');
    el.appendChild(foot);
    if (focusSearch) { const s = el.querySelector('#galMeshSearch') as HTMLInputElement | null; if (s) { s.focus(); s.setSelectionRange(s.value.length, s.value.length); } }
  };
  paint('open');
  // ★ the hour's other networks joined, or the running hour read again: the reader's place is kept (see 'live')
  return (next: MeshLogSource[]) => { if (next.length) { sources = next; searchHad = document.activeElement?.id === 'galMeshSearch'; paint('live'); } };
}
