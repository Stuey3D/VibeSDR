/**
 * ★★ 12-10 THE GALLERY'S AMATEUR SPOTS TAB — the drawing (the rules: src/utils/amateurSpots.ts). Its own chunk, fetched the
 * first time the tab opens (galleryPanel.ts renderAmateur) — nothing here is on a first visit.
 *  • DECODING NOW at the top (spots a minute + countries, every spotting mode), refreshed by livePoll.ts.
 *  • The DIGI MODES MAP row goes in the slot under it (galleryPanel.ts draws it, as on every other spots view).
 *  • THE HOURLY HISTORY: a bar a UTC hour (spots), then each day's hours — band · mode · spots · countries — readable on
 *    a phone; a row opens the hour's own card.
 *  ★ Text from the network is set with textContent.
 */
import { LIVE_EVERY_MS, byHour, bandWords, dayText, findWords, fmtN, histRows, hourText, liveLines, modeTotals, rowMatches,
         type HistAnswer, type HistRow, type LiveAnswer } from '../../../../src/utils/amateurSpots';
import { startPoll } from './livePoll';

const CSS = `
#amTab { font-size: 12px; color: var(--btn-text); padding: 2px 2px 8px; }
#amTab h3 { font-size: 11px; letter-spacing: 2px; color: var(--unit); font-weight: normal; margin: 12px 0 6px; }
#amTab .am-dim { color: var(--unit); font-size: 11px; }
#amTab .am-note { color: var(--unit); font-size: 11px; margin: 6px 0; line-height: 1.45; }
#amTab .am-live { border: 1px solid var(--btn-border); border-radius: 6px; padding: 8px 10px; background: rgba(255,184,51,0.03); }
#amTab .am-head { display: flex; flex-wrap: wrap; align-items: baseline; gap: 2px 14px; margin-bottom: 4px; }
#amTab .am-big { font-size: 20px; color: var(--freq); font-variant-numeric: tabular-nums; }
#amTab .am-modes { display: grid; grid-template-columns: repeat(auto-fill, minmax(150px, 1fr)); gap: 2px 14px; font-variant-numeric: tabular-nums; }
#amTab .am-modes div { display: flex; justify-content: space-between; gap: 6px; border-top: 1px solid rgba(255,160,0,0.12); padding: 3px 0; }
#amTab .am-modes b, #amTab .am-tbl b { color: var(--freq); font-weight: normal; }
#amTab .am-slot:empty { display: none; }
#amTab .am-slot { margin: 8px 0 0; }
#amTab .am-chart { width: 100%; height: 64px; display: block; background: rgba(0,0,0,0.25); border-radius: 4px; }
#amTab .am-chart rect { fill: var(--freq); opacity: 0.75; }
#amTab .am-chart text { fill: var(--unit); font-size: 9px; }
#amTab .am-tot { margin: 6px 0 2px; line-height: 1.5; display: flex; flex-wrap: wrap; gap: 0 12px; }
#amTab .am-tot span { white-space: nowrap; }
#amTab .am-day { font-size: 11px; letter-spacing: 1px; color: var(--unit); margin: 12px 0 4px; border-bottom: 1px solid var(--btn-border); padding-bottom: 2px; }
#amTab .am-hr { margin: 0; border-bottom: 1px solid rgba(255,160,0,0.10); }
#amTab .am-hr[open] { margin-bottom: 6px; }
#amTab .am-hh { display: flex; flex-wrap: wrap; justify-content: space-between; gap: 0 10px; color: var(--freq); font-variant-numeric: tabular-nums; cursor: pointer; padding: 4px 0; list-style: none; }
#amTab .am-hh::-webkit-details-marker { display: none; }
#amTab .am-hh::before { content: '▸'; color: var(--unit); margin-right: 4px; }
#amTab .am-hr[open] > .am-hh::before { content: '▾'; }
#amTab .am-hh > span:first-child { flex: 1 1 auto; }
#amTab .am-hm { flex: 1 1 100%; padding-left: 14px; }
#amTab .am-hh .am-dim { font-size: 11px; }
#amTab .am-tbl { width: 100%; border-collapse: collapse; font-variant-numeric: tabular-nums; margin-top: 2px; }
#amTab .am-tbl td { padding: 3px 4px; border-top: 1px solid rgba(255,160,0,0.10); }
#amTab .am-tbl td.r { text-align: right; white-space: nowrap; }
#amTab .am-tbl td.go { width: 1%; color: var(--unit); text-align: right; }
#amTab .am-tbl tr[role=button] { cursor: pointer; }
#amTab .am-tbl tr[role=button]:hover td, #amTab .am-tbl tr[role=button]:focus td { background: rgba(255,184,51,0.08); outline: none; }
#amTab .am-part { color: #e0c97a; font-size: 10px; margin-left: 4px; }
`;
function ensureCss(): void {
  if (document.getElementById('amTabCss')) return;
  const s = document.createElement('style'); s.id = 'amTabCss'; s.textContent = CSS; document.head.appendChild(s);
}
function el<K extends keyof HTMLElementTagNameMap>(tag: K, cls = '', text?: string): HTMLElementTagNameMap[K] {
  const e = document.createElement(tag); if (cls) e.className = cls; if (text !== undefined) e.textContent = text; return e;
}

/** The DECODING NOW box from one answer. */
export function paintLive(box: HTMLElement, j: LiveAnswer | null): void {
  const r = liveLines(j);
  box.innerHTML = '';
  box.appendChild(el('h3', '', 'DECODING NOW'));
  box.lastElementChild!.setAttribute('style', 'margin-top:0');
  if (!r) { box.appendChild(el('div', 'am-dim', j === null ? 'Waiting for the server…' : 'This server does not say what it is decoding (an older version).')); return; }
  if (!r.on || !r.modes.length) {
    box.appendChild(el('div', 'am-dim', r.on ? `Nothing spotted in the last ${r.windowMin} minutes.` : 'No spotting decoder has run in the last 20 minutes — background decoding or a listener’s FT8 / CW / PSK / RTTY decoder fills this.'));
    return;
  }
  const head = el('div', 'am-head');
  const a = el('span'); a.appendChild(el('span', 'am-big', r.total)); a.appendChild(document.createTextNode(' spots in all'));
  const c = el('span'); c.appendChild(el('span', 'am-big', fmtN(r.countries))); c.appendChild(document.createTextNode(` countr${r.countries === 1 ? 'y' : 'ies'}`));
  head.appendChild(a); head.appendChild(c);
  head.appendChild(el('span', 'am-dim', `last ${r.windowMin} min · every radio`));
  box.appendChild(head);
  const g = el('div', 'am-modes');
  for (const m of r.modes) {
    const d = el('div');
    const l = el('span'); l.appendChild(el('b', '', m.mode)); d.appendChild(l);
    d.appendChild(el('span', '', `${m.rate} · ${fmtN(m.countries)} ctry`));
    d.title = `${m.mode}: ${fmtN(m.spots)} spots from ${fmtN(m.countries)} countr${m.countries === 1 ? 'y' : 'ies'} in the last ${r.windowMin} minutes`;
    g.appendChild(d);
  }
  box.appendChild(g);
  box.title = `Spots this server decoded in the last ${r.windowMin} minutes, every radio together (a station two radios heard counts once) — refreshed every ${LIVE_EVERY_MS / 1000} s while this tab is open`;
}
export function startLive(box: HTMLElement, get: () => Promise<LiveAnswer | null>, alive: () => boolean): () => void {
  return startPoll<LiveAnswer>((j) => paintLive(box, j), get, alive, LIVE_EVERY_MS);
}

/** Spots per hour, oldest left → newest right, up to 48 bars; the hour ticks every 6 h. */
function chart(hours: { h: number; spots: number }[]): SVGSVGElement {
  const NS = 'http://www.w3.org/2000/svg';
  const W = 480, H = 64, B = 12;
  const svg = document.createElementNS(NS, 'svg'); svg.setAttribute('viewBox', `0 0 ${W} ${H}`); svg.setAttribute('preserveAspectRatio', 'none');
  svg.setAttribute('class', 'am-chart'); svg.setAttribute('role', 'img');
  const list = hours.slice(0, 48).reverse();
  if (!list.length) return svg;
  const first = list[0].h, last = list[list.length - 1].h, span = Math.max(1, (last - first) / 3600 + 1);
  const max = Math.max(1, ...list.map((x) => x.spots));
  const bw = W / span;
  for (const x of list) {
    const i = (x.h - first) / 3600, hgt = Math.max(1, (x.spots / max) * (H - B - 4));
    const r = document.createElementNS(NS, 'rect');
    r.setAttribute('x', (i * bw + 0.5).toFixed(1)); r.setAttribute('width', Math.max(1, bw - 1).toFixed(1));
    r.setAttribute('y', (H - B - hgt).toFixed(1)); r.setAttribute('height', hgt.toFixed(1));
    const t = document.createElementNS(NS, 'title'); t.textContent = `${hourText(x.h)}: ${fmtN(x.spots)} spots`; r.appendChild(t);
    svg.appendChild(r);
  }
  for (let i = 0; i < span; i++) {
    const h = first + i * 3600;
    if (new Date(h * 1000).getUTCHours() % 6) continue;
    const t = document.createElementNS(NS, 'text'); t.setAttribute('x', (i * bw + 1).toFixed(1)); t.setAttribute('y', String(H - 2));
    t.textContent = `${String(new Date(h * 1000).getUTCHours()).padStart(2, '0')}`; svg.appendChild(t);
  }
  svg.setAttribute('aria-label', `Spots an hour, ${list.length} hours, the most ${fmtN(max)}`);
  return svg;
}

/** The tab. `rangeWords`: the time range's phrase ("in the last 24 hours"; '' = ALL); `find`: the gallery's search. Returns the live box
 *  (for startLive) and the slot the DIGI MODES MAP row goes in. */
export function renderAmateurTab(host: HTMLElement, hist: HistAnswer | null, opts: { nowSec: number; rangeWords: string; find: string;
                                 open: (r: HistRow) => void }): { live: HTMLElement; mapSlot: HTMLElement } {
  ensureCss();
  host.innerHTML = '';
  const root = el('div'); root.id = 'amTab'; host.appendChild(root);
  const live = el('div', 'am-live'); root.appendChild(live);
  paintLive(live, null);
  const mapSlot = el('div', 'am-slot'); root.appendChild(mapSlot);

  root.appendChild(el('h3', '', 'HOURLY HISTORY'));
  const words = findWords(opts.find);
  const all = histRows(hist);
  const rows = all.filter((r) => rowMatches(r, words));
  if (!hist) { root.appendChild(el('div', 'am-note', 'The history did not load — try again.')); return { live, mapSlot }; }
  if (!rows.length) {
    root.appendChild(el('div', 'am-note', all.length && words.length ? `No hours match “${opts.find.trim()}” ${opts.rangeWords || 'in the gallery'}.`
      : `No hourly spot cards ${opts.rangeWords || 'in the gallery'}. An hour is written when it closes, for each dial background decoding or a listener spotted on.`));
    return { live, mapSlot };
  }
  const hours = byHour(rows);
  root.appendChild(chart(hours));
  const sum = rows.reduce((t, r) => t + r.s, 0);
  const tot = el('div', 'am-tot');
  const first = el('span'); first.appendChild(el('b', '', fmtN(sum))); first.appendChild(document.createTextNode(` spots in ${hours.length} hour${hours.length === 1 ? '' : 's'}`));
  first.style.color = 'var(--freq)'; tot.appendChild(first);
  for (const [m, n] of modeTotals(rows)) tot.appendChild(el('span', 'am-dim', `${m} ${fmtN(n)}`));
  root.appendChild(tot);
  root.appendChild(el('div', 'am-note', `${opts.rangeWords ? `Hours ${opts.rangeWords}` : 'Every hour still in the gallery'}${words.length ? ` · matching “${opts.find.trim()}”` : ''}. `
    + 'Countries are counted per band: an hour’s “≥” is the most on one band (a country heard on two bands is not counted twice). Press an hour for its bands, and a band for that hour’s card.'
    + (hist.more ? ' The oldest hours are not shown — choose a shorter range.' : '')));

  let day = -1;
  for (const hr of hours) {
    const d = Math.floor(hr.h / 86400);
    if (d !== day) { day = d; root.appendChild(el('div', 'am-day', dayText(hr.h, opts.nowSec))); }
    // ★ one line an hour (its totals and modes); pressed, its bands — the newest hour open. A phone reads a day at a glance.
    const box = el('details', 'am-hr');
    if (hr === hours[0]) box.open = true;
    const hh = el('summary', 'am-hh');
    const when = el('span', '', hourText(hr.h));
    if (hr.partial) { const p = el('span', 'am-part', 'PART'); p.title = 'A run started or stopped inside this hour: it holds the part heard'; when.appendChild(p); }
    hh.appendChild(when);
    hh.appendChild(el('span', '', `${fmtN(hr.spots)} spots · ≥${fmtN(hr.countriesFloor)} countr${hr.countriesFloor === 1 ? 'y' : 'ies'}`));
    hh.appendChild(el('span', 'am-dim am-hm', modeTotals(hr.rows).map(([m, n]) => `${m} ${fmtN(n)}`).join(' · ')));
    box.appendChild(hh);
    const t = el('table', 'am-tbl');
    for (const r of hr.rows) {
      const tr = el('tr');
      tr.appendChild(el('td', '', bandWords(r.b)));
      const m = el('td'); m.appendChild(el('b', '', r.m)); tr.appendChild(m);
      tr.appendChild(el('td', 'r', `${fmtN(r.s)} spots`));
      tr.appendChild(el('td', 'r', `${fmtN(r.c)} ctry`));
      if (r.f) {
        tr.appendChild(el('td', 'go', '›'));
        tr.tabIndex = 0; tr.setAttribute('role', 'button');
        tr.setAttribute('aria-label', `${bandWords(r.b)} ${r.m} ${hourText(r.h)}: ${r.s} spots, ${r.c} countries — open the card`);
        tr.onclick = () => opts.open(r);
        tr.onkeydown = (e) => { if (e.key === 'Enter' || e.key === ' ') { e.preventDefault(); opts.open(r); } };
        if ((r.n ?? 1) > 1) tr.title = `${r.n} cards this hour (two radios’ or two runs’) — the first opens`;
      } else tr.appendChild(el('td', 'go', ''));
      t.appendChild(tr);
    }
    box.appendChild(t);
    root.appendChild(box);
  }
  return { live, mapSlot };
}
