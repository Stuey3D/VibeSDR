/**
 * ★★ 12-10 THE GALLERY'S PSK REPORTER TAB — the drawing (the rules: src/utils/pskrTab.ts). Its own chunk, fetched the
 * first time the tab opens (galleryPanel.ts renderPskr) — nothing here is on a first visit.
 *  ★ Every figure is on the page as text — nothing needs a hover (phones); a title= repeats it for the desktop.
 *  ★ Text from the network is set with textContent; the SVG carries numbers and our own time strings only.
 *  ★ The idea of fetching receiver ranks is M9PSY's (UberSDR); the layout follows Stuart's badge; our own code.
 */
import { DAY, TOP_LISTED, ago, bandName, best24, bestPrev24, dayLine, dayClose, dayTrend, droppedOut, fmtDur, fmtN, gaps, gridBands, heldFor, last24, overall,
         series, snapTime, stepTrend, wsprSeries, isBand, bandOrder, reportBands, reportBandsLine, rateLines, RATE_EVERY_MS, type RateAnswer, type Measure, type Pt, type RanksHistory, type RanksNow,
         ownTotals, notListedLine, ownOnlyLine, ownSourceLines, utcDate,
         dayRows, daySummary, missingWords, closeHeading, dayPlace, dayTotal, dayBands, dayStep, parseDays, type DayRecord, type DaysAnswer } from '../../../../src/utils/pskrTab';
import { startPoll } from './livePoll';

const CSS = `
#pskrTab { font-size: 12px; color: var(--btn-text); padding: 2px 2px 8px; }
#pskrTab .pk-h { display: flex; flex-wrap: wrap; align-items: baseline; gap: 4px 10px; margin: 2px 0 8px; }
#pskrTab .pk-call { font-size: 15px; letter-spacing: 1px; color: var(--freq); }
#pskrTab .pk-dim, #pskrTab .pk-note { color: var(--unit); font-size: 11px; }
#pskrTab .pk-note { margin: 6px 0; line-height: 1.45; }
#pskrTab .pk-rate { margin: -2px 0 8px; font-variant-numeric: tabular-nums; display: flex; flex-wrap: wrap; gap: 0 12px; }
#pskrTab .pk-rate:empty { display: none; }
#pskrTab .pk-rate b { color: var(--freq); font-weight: normal; }
#pskrTab .pk-rate span { white-space: nowrap; }
#pskrTab .pk-gap { border: 1px solid #e0c97a; background: rgba(224,201,122,0.08); color: #e0c97a; border-radius: 6px; padding: 6px 8px; margin: 6px 0; line-height: 1.45; }
#pskrTab h3 { font-size: 11px; letter-spacing: 2px; color: var(--unit); font-weight: normal; margin: 12px 0 6px; }
#pskrTab .pk-ov { display: grid; grid-template-columns: repeat(auto-fit, minmax(260px, 1fr)); gap: 8px; }
#pskrTab .pk-card { border: 1px solid var(--btn-border); border-radius: 6px; padding: 8px 10px; background: rgba(255,184,51,0.03); min-width: 0; }
#pskrTab .pk-card.pk-out { border-color: rgba(255,90,90,0.5); background: rgba(255,90,90,0.05); }
#pskrTab .pk-t { font-size: 11px; letter-spacing: 1px; color: var(--unit); margin-bottom: 4px; }
#pskrTab .pk-big { font-size: 20px; color: var(--freq); font-variant-numeric: tabular-nums; }
#pskrTab .pk-row { display: flex; flex-wrap: wrap; align-items: baseline; gap: 2px 8px; margin: 2px 0; }
#pskrTab .pk-kv { display: grid; grid-template-columns: auto 1fr; gap: 1px 10px; margin: 4px 0; font-variant-numeric: tabular-nums; }
#pskrTab .pk-kv span:nth-child(odd) { color: var(--unit); font-size: 11px; }
#pskrTab .up { color: #3ddc84; } #pskrTab .down { color: #ff5a5a; } #pskrTab .same { color: var(--unit); }
#pskrTab .pk-bands { display: grid; grid-template-columns: repeat(auto-fill, minmax(230px, 1fr)); gap: 8px; }
#pskrTab .pk-m { border-top: 1px solid rgba(255,160,0,0.15); padding-top: 4px; margin-top: 4px; }
#pskrTab .pk-m:first-of-type { border-top: 0; }
#pskrTab .pk-short { color: var(--btn-text); line-height: 1.4; }
#pskrTab svg { display: block; max-width: 100%; }
#pskrTab .pk-graph { width: 100%; height: auto; aspect-ratio: 320 / 76; background: rgba(0,0,0,0.25); border-radius: 4px; margin: 4px 0; }
#pskrTab .pk-spark { width: 100%; height: 30px; margin: 3px 0 1px; }
#pskrTab svg text { fill: var(--unit); font-size: 9px; }
/* ★★ 12-14 the sections: CURRENT (rolling 24 h) and CLOSE OF PLAY (a saved row a UTC day — AMATEUR SPOTS' hour rows' look) */
#pskrTab h2 { font-size: 12px; letter-spacing: 2px; color: var(--freq); font-weight: normal; margin: 4px 0 6px; border-bottom: 1px solid var(--btn-border); padding-bottom: 2px; }
#pskrTab h2.pk-sec2 { margin-top: 18px; }
#pskrTab .pk-dr { margin: 0; border-bottom: 1px solid rgba(255,160,0,0.10); }
#pskrTab .pk-dr[open] { margin-bottom: 8px; }
#pskrTab .pk-dh { display: flex; flex-wrap: wrap; gap: 0 10px; color: var(--freq); font-variant-numeric: tabular-nums; cursor: pointer; padding: 4px 0; list-style: none; }
#pskrTab .pk-dh::-webkit-details-marker { display: none; }
#pskrTab .pk-dh::before { content: '▸'; color: var(--unit); margin-right: 4px; }
#pskrTab .pk-dr[open] > .pk-dh::before { content: '▾'; }
#pskrTab .pk-miss { color: var(--unit); padding: 4px 0 4px 14px; border-bottom: 1px solid rgba(255,160,0,0.10); font-variant-numeric: tabular-nums; }
#pskrTab .pk-day { padding: 4px 0 2px 14px; }
#pskrTab .pk-day h4 { font-size: 12px; font-weight: normal; color: var(--btn-text); margin: 2px 0 6px; letter-spacing: 1px; }
`;
let cssDone = false;
function ensureCss() {
  if (cssDone) return;
  const st = document.createElement('style'); st.id = 'pskrCss'; st.textContent = CSS; document.head.appendChild(st); cssDone = true;
}

const el = <K extends keyof HTMLElementTagNameMap>(tag: K, cls?: string, text?: string): HTMLElementTagNameMap[K] => {
  const e = document.createElement(tag); if (cls) e.className = cls; if (text != null) e.textContent = text; return e;
};
const hm = (t: number) => { const d = new Date(t * 1000); return `${String(d.getHours()).padStart(2, '0')}:${String(d.getMinutes()).padStart(2, '0')}`; };
/** ★ a time in the 24 h window: "15:50", or "15:50 yesterday" (the window spans two days — a bare time is ambiguous) */
let nowRef = 0;
let rankFetched = 0;   // ★★ 12-12 when this server last fetched PSK Reporter's top 50 (unix s)

const when = (t: number) => hm(t) + (new Date(t * 1000).toDateString() !== new Date((nowRef || t) * 1000).toDateString() ? ' yesterday' : '');
/** ★ held since before the history's window: "all 24 h", never "24 h 25 min" */
const heldWords = (sec: number) => (sec >= DAY ? 'all 24 h' : fmtDur(sec));
const arrow = (dir: 'up' | 'down' | 'same') => (dir === 'up' ? '▲' : dir === 'down' ? '▼' : '●');
const WORD: Record<Measure, [string, string]> = { reports: ['report', 'reports'], countries: ['country', 'countries'] };
const nWord = (n: number, m: Measure) => `${fmtN(n)} ${n === 1 ? WORD[m][0] : WORD[m][1]}`;

/** A place-over-time line: rank 1 at the top, a smooth curve, a dot where the place changed, a ring on the best. Gaps
 *  where not listed. `big` = the headline graph (axis labels); else a sparkline. */
function rankSvg(pts: Pt[], big: boolean, now: number): SVGSVGElement | null {
  const ps = pts.filter((p) => p.rank != null) as { t: number; rank: number }[];
  if (ps.length < 2) return null;
  const W = big ? 320 : 200, H = big ? 76 : 30, L = big ? 40 : 2, R = 4, T = big ? 8 : 3, B = big ? 16 : 3;
  const t0 = Math.min(ps[0].t, now - DAY), t1 = Math.max(now, ps[ps.length - 1].t);
  let lo = Infinity, hi = -Infinity;
  for (const p of ps) { lo = Math.min(lo, p.rank); hi = Math.max(hi, p.rank); }
  if (hi - lo < 2) { lo = Math.max(1, lo - 1); hi = lo + 2; }
  const x = (t: number) => L + ((t - t0) / Math.max(1, t1 - t0)) * (W - L - R);
  const y = (r: number) => T + ((r - lo) / (hi - lo)) * (H - T - B);
  // ★ runs of consecutive listed points (a gap where the band was out of the list)
  const runs: { x: number; y: number; r: number }[][] = [];
  let run: { x: number; y: number; r: number }[] = [];
  for (const p of pts) {
    if (p.rank == null) { if (run.length) runs.push(run); run = []; continue; }
    run.push({ x: x(p.t), y: y(p.rank), r: p.rank });
  }
  if (run.length) runs.push(run);
  const f = (v: number) => v.toFixed(1);
  let body = '';
  if (big) {
    body += `<line x1="${L}" y1="${T}" x2="${L}" y2="${H - B}" stroke="rgba(255,184,51,0.25)"/><line x1="${L}" y1="${H - B}" x2="${W - R}" y2="${H - B}" stroke="rgba(255,184,51,0.25)"/>`;
    body += `<text x="${L - 4}" y="${T + 4}" text-anchor="end">No. ${lo}</text><text x="${L - 4}" y="${H - B + 3}" text-anchor="end">No. ${hi}</text>`;
    body += `<text x="${L}" y="${H - 3}">${when(t0)}</text><text x="${W - R}" y="${H - 3}" text-anchor="end">now ${hm(t1)}</text>`;
  }
  for (const rn of runs) {
    if (rn.length === 1) { body += `<circle cx="${f(rn[0].x)}" cy="${f(rn[0].y)}" r="1.8" fill="#ffb833"/>`; continue; }
    for (let i = 1; i < rn.length; i++) {
      const p0 = rn[Math.max(0, i - 2)], a = rn[i - 1], b = rn[i], p3 = rn[Math.min(rn.length - 1, i + 1)], k = 0.2;
      const col = b.r < a.r ? '#3ddc84' : b.r > a.r ? '#ff5a5a' : '#c49a3a';
      body += `<path d="M${f(a.x)},${f(a.y)} C${f(a.x + (b.x - p0.x) * k)},${f(a.y + (b.y - p0.y) * k)} ${f(b.x - (p3.x - a.x) * k)},${f(b.y - (p3.y - a.y) * k)} ${f(b.x)},${f(b.y)}" fill="none" stroke="${col}" stroke-width="${big ? 2 : 1.5}" stroke-linecap="round" vector-effect="non-scaling-stroke"/>`;
    }
    for (let i = 0; i < rn.length; i++) {
      const changed = (i > 0 && rn[i - 1].r !== rn[i].r) || (i < rn.length - 1 && rn[i + 1].r !== rn[i].r);
      if (changed) body += `<circle cx="${f(rn[i].x)}" cy="${f(rn[i].y)}" r="${big ? 2.2 : 1.6}" fill="#ffb833"/>`;
    }
  }
  const best = ps.reduce((a, b) => (b.rank < a.rank ? b : a));
  body += `<circle cx="${f(x(best.t))}" cy="${f(y(best.rank))}" r="${big ? 4 : 3}" fill="none" stroke="#FFD700" stroke-width="1.3"/>`;
  const svg = document.createElementNS('http://www.w3.org/2000/svg', 'svg');
  svg.setAttribute('viewBox', `0 0 ${W} ${H}`); if (!big) svg.setAttribute('preserveAspectRatio', 'none');   // ★ the headline keeps its shape (its labels)
  svg.setAttribute('class', big ? 'pk-graph' : 'pk-spark');
  svg.setAttribute('role', 'img');
  svg.setAttribute('aria-label', `Place over the last 24 hours: from No. ${ps[0].rank} to No. ${ps[ps.length - 1].rank}, best No. ${best.rank}`);
  svg.innerHTML = body;
  return svg;
}

/** "▲ +2" / "▼ −1" / "● same" after a place (vs the previous snapshot). */
function stepEl(pts: Pt[]): HTMLElement | null {
  const s = stepTrend(pts);
  if (!s) return null;
  /* ★ 12-14 SAY WHAT EACH MEASURES (Stuart: "Improving today with a red down arrow"): the arrow is the last hourly step,
   *  the word is the whole 24 h — both true, and side by side they read as a contradiction without their spans. */
  const e = el('span', s.dir, s.dir === 'same' ? `${arrow('same')} same this hour` : `${arrow(s.dir)} ${s.delta > 0 ? '+' : '−'}${Math.abs(s.delta)} this hour`);
  e.title = `Previous snapshot: No. ${s.prev}`;
  return e;
}
/** ★ 12-14 NUMBERS, NOT A WORD (Stuart: "it needs to be clearer best in 24 Hr No11 previous 24H no14"): the day's best
 *  place and where it stood 24 h ago, coloured by the day's direction (dayTrend). The word stays in the hover. */
function dayEl(pts: Pt[], full: Pt[], now: number): HTMLElement | null {
  const l = dayLine(pts, full, now);
  if (!l) return null;
  const d = dayTrend(pts);
  const e = el('span', l.dir, l.text);
  if (d) e.title = `${d.word} over 24 h: No. ${d.start} at the start of the period; a move of one place either way counts as stable`;
  return e;
}

/** Not listed: "Not in the top 50 · No. 50 has 9,800 reports" — PSK Reporter's figures only. `you` = PSK Reporter's own 24 h
 *  total for this server (the overall boxes, with the opt-in setting on and a fresh fetch), else null. */
function shortEl(m: Measure, bar: number | undefined, you: number | null, listedAt: number | null): HTMLElement {
  /* ★★ 12-10 ONLY PSK REPORTER'S OWN FIGURES (Stuart: "It needs to get the actual rolling 24h figure from PSKR"). This
   *  server's own sent count restarts with the server, so it is never shown, nor used for "short by"; PSK Reporter's own
   *  total for this receiver (ranks.json "own") is, against No. 50's — both are PSK Reporter's. */
  // ★★ 12-12 when the top 50 was fetched and when the next (hourly) fetch is due
  const tbl = rankFetched > 0 ? { at: hm(rankFetched), inMin: Math.max(0, Math.ceil((rankFetched + 3600 - nowRef) / 60)) } : null;
  const e = el('div', 'pk-short', notListedLine(m, bar, you, tbl));
  e.title = listedAt != null ? `Last listed at No. ${listedAt}` : 'PSK Reporter lists only its top 50; both figures here are PSK Reporter\u2019s own';
  return e;
}

/** One measure of one band (or the overall row): listed → place, trend, graph; not listed → the No. 50 bar. */
function measureEl(m: Measure, pts24: Pt[], full: Pt[], now: number, cur: { rank: number | null; n: number | null }, bar: number | undefined,
                   you: number | null, big: boolean): HTMLElement {
  const box = el('div', big ? '' : 'pk-m');
  const name = m === 'reports' ? 'Reports' : 'Countries';
  if (cur.rank != null) {
    const row = el('div', 'pk-row');
    row.appendChild(el('span', big ? 'pk-t' : 'pk-dim', name));
    row.appendChild(el('span', big ? 'pk-big' : 'pk-call', `No. ${cur.rank}`));
    const st = stepEl(pts24); if (st) row.appendChild(st);
    const dy = dayEl(pts24, full, now); if (dy) row.appendChild(dy);
    const dc = dayClose(pts24);   // ★★ 12-14 today against yesterday's close (00:00 UTC) — positions only
    if (dc) {
      const g = el('span', dc.word === 'Improving' ? 'up' : dc.word === 'Declining' ? 'down' : 'same', `${dc.word} today`);
      g.title = `No. ${dc.cur} now; No. ${dc.close} at the close of ${utcDate(dc.closeT)} (${when(dc.closeT)} UTC)`;
      row.appendChild(g);
    }
    if (cur.n != null) row.appendChild(el('span', 'pk-dim', `${nWord(cur.n, m)} in 24 h`));
    box.appendChild(row);
    const g = rankSvg(pts24, big, now); if (g) box.appendChild(g);
    const b = best24(pts24, now), held = heldFor(pts24, now), st2 = stepTrend(pts24);
    const listed = pts24.filter((p) => p.rank != null);
    if (big) {
      const kv = el('div', 'pk-kv');
      const add = (k: string, v: string) => { kv.appendChild(el('span', '', k)); kv.appendChild(el('span', '', v)); };
      if (listed.length) add('Start', `No. ${listed[0].rank} at ${when(listed[0].t)}`);
      if (st2) add('Previous', `No. ${st2.prev}`);
      add('Current', `No. ${cur.rank}${held ? ` · held ${heldWords(held)}` : ''}`);
      if (b) add('Best current 24 h', `No. ${b.rank} at ${when(b.t)}`);
      const pb = bestPrev24(full, now); if (pb) add('Best previous 24 h', `No. ${pb.rank}`);
      box.appendChild(kv);
    } else {
      const bits: string[] = [];
      if (held) bits.push(`held ${heldWords(held)}`);
      if (b && b.rank !== cur.rank) bits.push(`best reached ${when(b.t)}`);   // ★ 12-14 the place itself is on the line above (dayEl)
      if (bits.length) box.appendChild(el('div', 'pk-dim', bits.join(' · ')));
    }
  } else {
    const row = el('div', 'pk-row'); row.appendChild(el('span', big ? 'pk-t' : 'pk-dim', name)); box.appendChild(row);
    const out = droppedOut(pts24, now);
    if (out) box.appendChild(el('div', 'down', `Left the top ${TOP_LISTED} at ${when(out.at)} (was No. ${out.was})`));
    box.appendChild(shortEl(m, bar, you, out ? out.was : null));
  }
  return box;
}

/** ★★ 12-10 "Currently sending: 10,543/min total · 8,543/min FT8 · …" — painted into the tab's rate line. */
export function paintRate(box: HTMLElement, j: RateAnswer | null): void {
  const r = rateLines(j);
  box.innerHTML = '';
  if (!r) return;
  box.appendChild(el('span', 'pk-dim', 'Currently sending:'));
  const tot = el('span'); tot.appendChild(el('b', '', r.total)); tot.appendChild(document.createTextNode(' total')); box.appendChild(tot);
  for (const [m, v] of r.modes) { const s = el('span'); s.appendChild(el('b', '', v)); s.appendChild(document.createTextNode(` ${m}`)); box.appendChild(s); }
  box.title = `Reports a minute to PSK Reporter, every radio together — averaged over the batches of the last ${j?.windowMin ?? 20} minutes (they go every five)`;
}
/** ★★ 12-10 the rate's refresh — every RATE_EVERY_MS at most, only while the tab is open and the page is seen (livePoll.ts). */
export function startRate(box: HTMLElement, get: () => Promise<RateAnswer | null>, alive: () => boolean, everyMs = RATE_EVERY_MS): () => void {
  return startPoll<RateAnswer>((j) => paintRate(box, j), get, alive, RATE_EVERY_MS, everyMs);
}

/* ══ ★★ 12-14 CLOSE OF PLAY (Stuart 12-14) — one row a saved UTC day under the live view; pressed, that day in the live
 *  view's layout: the overall Reports / Countries boxes, then BY BAND — places at the close, no graphs (a day is one
 *  snapshot), ▲▼ against the day before's close where both were listed. Drawn when a row first opens. All UTC. ══ */
const MEAS: Measure[] = ['reports', 'countries'];
const MNAME: Record<Measure, string> = { reports: 'Reports', countries: 'Countries' };
function dayStepEl(rec: DayRecord, prev: DayRecord | null, band: string, m: Measure): HTMLElement | null {
  const st = dayStep(rec, prev, band, m);
  if (!st) return null;
  const e = el('span', st.dir, st.words);
  e.title = `No. ${st.prev} at the close of ${utcDate(rec.day - DAY)}`;
  return e;
}
function dayView(rec: DayRecord, prev: DayRecord | null, call: string): HTMLElement {
  const box = el('div', 'pk-day');
  const hd = closeHeading(rec);
  box.appendChild(el('h4', '', hd.title + (rec.call && rec.call.toUpperCase() !== call ? ` · ${rec.call}` : '')));
  if (hd.early) box.appendChild(el('div', 'pk-gap', hd.early));
  if (!rec.psk) box.appendChild(el('div', 'pk-note', 'PSK Reporter’s table was not in that day’s last ranking (WSPR only).'));
  else {
    const ov = el('div', 'pk-ov');
    for (const m of MEAS) {
      const card = el('div', 'pk-card');
      const p = dayPlace(rec, 'all', m), tot = dayTotal(rec, m);
      const row = el('div', 'pk-row');
      row.appendChild(el('span', 'pk-t', MNAME[m]));
      if (p.rank != null) {
        row.appendChild(el('span', 'pk-big', `No. ${p.rank}`));
        const st = dayStepEl(rec, prev, 'all', m); if (st) row.appendChild(st);
      }
      card.appendChild(row);
      if (p.rank == null) card.appendChild(el('div', 'pk-short', p.known ? `Not in the top ${TOP_LISTED}` : 'The all-bands place was not known that day.'));
      if (tot != null) card.appendChild(el('div', 'pk-dim', `${nWord(tot, m)} in the 24 h to the close`));
      ov.appendChild(card);
    }
    box.appendChild(ov);
    if (rec.own) {
      const d = new Date(rec.own.fetched * 1000), z = (n: number) => String(n).padStart(2, '0');
      box.appendChild(el('div', 'pk-note', `Totals: PSK Reporter’s own 24 h figures for this server, fetched ${z(d.getUTCHours())}:${z(d.getUTCMinutes())} UTC.`));
    }
    const bands = dayBands(rec);
    if (bands.length) {
      box.appendChild(el('h3', '', 'BY BAND'));
      const grid = el('div', 'pk-bands');
      for (const b of bands) {
        const card = el('div', 'pk-card');
        card.appendChild(el('div', 'pk-call', bandName(b)));
        for (const m of MEAS) {
          const p = dayPlace(rec, b, m);
          const mm = el('div', 'pk-m'), row = el('div', 'pk-row');
          row.appendChild(el('span', 'pk-dim', MNAME[m]));
          if (p.rank != null) {
            row.appendChild(el('span', 'pk-call', `No. ${p.rank}`));
            const st = dayStepEl(rec, prev, b, m); if (st) row.appendChild(st);
            if (p.n != null) row.appendChild(el('span', 'pk-dim', nWord(p.n, m)));
          } else row.appendChild(el('span', 'pk-short', `Not in the top ${TOP_LISTED}`));
          mm.appendChild(row); card.appendChild(mm);
        }
        grid.appendChild(card);
      }
      box.appendChild(grid);
    }
  }
  const wb = Object.keys(rec.wspr).sort(bandOrder);
  if (wb.length) {
    box.appendChild(el('h3', '', 'WSPR — WSPR.LIVE'));
    const grid = el('div', 'pk-bands');
    for (const b of wb) {
      const x = rec.wspr[b], card = el('div', 'pk-card'), row = el('div', 'pk-row');
      card.appendChild(el('div', 'pk-call', bandName(b)));
      row.appendChild(el('span', 'pk-call', `No. ${x.rank}`));
      if (typeof x.n === 'number') row.appendChild(el('span', 'pk-dim', `${fmtN(x.n)} stations heard`));
      card.appendChild(row); grid.appendChild(card);
    }
    box.appendChild(grid);
  }
  return box;
}
function daysSection(root: HTMLElement, days: DayRecord[] | null, nowSec: number, call: string): void {
  if (!days) return;   // ★ an older server (no ranks-days.json): nothing said
  root.appendChild(el('h2', 'pk-sec2', 'CLOSE OF PLAY — EACH UTC DAY'));
  const rows = dayRows(days, nowSec);
  if (!rows.length) {
    root.appendChild(el('div', 'pk-note', 'No day saved yet. Each UTC day’s places are saved just after 00:00 UTC, from the day’s last ranking.'));
    return;
  }
  for (const r of rows) {
    if (r.kind === 'missing') {
      const e = el('div', 'pk-miss', missingWords(r));
      e.title = 'No ranking was fetched on these days (reporting was off, or the server was down all day) — nothing is filled in';
      root.appendChild(e);
      continue;
    }
    const d = el('details', 'pk-dr');
    const sm = el('summary', 'pk-dh', daySummary(r.rec));
    d.appendChild(sm);
    let drawn = false;
    d.addEventListener('toggle', () => { if (d.open && !drawn) { drawn = true; d.appendChild(dayView(r.rec, r.prev, call)); } });
    root.appendChild(d);
  }
  root.appendChild(el('div', 'pk-note', 'Each day is saved in the gallery just after 00:00 UTC from PSK Reporter’s last ranking of the day (its 23:30 UTC round). '
    + 'Totals are PSK Reporter’s own 24 h figures when that setting is on, else the count beside the overall place. ▲ ▼ = against the day before’s close.'));
}

export function renderPskrTab(host: HTMLElement, now: RanksNow | null, hist: RanksHistory | null, nowSec: number, daysAnswer: DaysAnswer | null = null): HTMLElement {
  const days = daysAnswer ? parseDays(daysAnswer) : null;   // ★★ 12-14 null = an older server (no ranks-days.json)
  ensureCss();
  nowRef = nowSec;
  host.innerHTML = '';
  const root = el('div'); root.id = 'pskrTab'; host.appendChild(root);
  const call = (now?.call || hist?.call || '').toUpperCase();
  const r = now?.ranks;
  const psk = r?.psk ?? null;
  rankFetched = psk?.fetched || 0;
  const own = ownTotals(now, nowSec);   // ★★ 12-10 PSK Reporter's own 24 h totals (opt-in), or why there are none

  // ── ★★ 12-14 CURRENT — the live view (then CLOSE OF PLAY, the saved days, under it)
  root.appendChild(el('h2', '', 'CURRENT — ROLLING 24 HOURS'));
  // ── the head: who, and how fresh
  const head = el('div', 'pk-h');
  if (call) head.appendChild(el('span', 'pk-call', call));
  if (psk?.fetched) head.appendChild(el('span', 'pk-dim', `PSK Reporter updated ${hm(psk.fetched)} (${ago(psk.fetched, nowSec)})`));
  if (now?.fetched) head.appendChild(el('span', 'pk-dim', `checked ${hm(now.fetched)}`));
  root.appendChild(head);
  const rate = el('div', 'pk-rate'); rate.setAttribute('aria-live', 'off'); root.appendChild(rate);

  if (!call) {
    root.appendChild(el('div', 'pk-note', 'This server has not fetched its PSK Reporter places yet — they are asked for a few minutes after reporting starts, then hourly.'));
    daysSection(root, days, nowSec, call);
    return rate;
  }
  // ── gaps in the history (trends across a gap are less sure)
  const times = (hist?.snaps ?? []).map((s) => snapTime(s));
  const gp = gaps(times, nowSec);
  if (times.length && (gp.gaps.length || gp.covers < 23)) {
    const words: string[] = [];
    for (const g of gp.gaps) words.push(g.to >= nowSec - 60 ? `no new snapshot since ${when(g.from)}` : `no snapshots ${when(g.from)} – ${when(g.to)}`);
    if (gp.covers < 23) words.push(`the history covers ${gp.covers} h of the 24 (it builds up hourly)`);
    root.appendChild(el('div', 'pk-gap', `⚠ ${words.join(' · ')} — trends and “held for” are less certain until the gap leaves the 24 h window.`));
  }

  // ── overall
  root.appendChild(el('h3', '', 'OVERALL'));
  const ov = el('div', 'pk-ov');
  for (const m of ['reports', 'countries'] as Measure[]) {
    const o = overall(r, m);
    const card = el('div', 'pk-card');
    /* ★★ 12-10 WITHOUT PSK REPORTER'S ALL-BANDS ROW THE BOX SAYS NOTHING — no place, no "not in the top 50", no band's
     *  place in its stead (Stuart: "I'd rather it said nothing than lie"). Only the measure's name and when it comes. */
    const you = own.state === 'ok' ? (m === 'reports' ? own.reports : own.countries) : null;
    if (o.fromAll) {
      const full = series(hist, call, 'all', m);
      card.appendChild(measureEl(m, last24(full, nowSec), full, nowSec, o, psk?.top50?.all?.[m], you, true));
    } else {
      card.appendChild(el('div', 'pk-dim', m === 'reports' ? 'Reports' : 'Countries'));
      // ★★ 12-10 no all-bands row: PSK Reporter's own total for us may still be shown — never a place or a top-50 claim
      if (you != null) card.appendChild(el('div', 'pk-short', ownOnlyLine(m, you)));
      card.appendChild(el('div', 'pk-note', 'The all-bands place is not known yet — it comes with the directory’s next hourly fetch from PSK Reporter.'));
    }
    ov.appendChild(card);
  }
  root.appendChild(ov);
  for (const line of ownSourceLines(own, hm)) root.appendChild(el('div', 'pk-note', line));   // ★★ 12-10 where "you" came from

  // ── every band (★★ 12-10 exactly the bands this server reports, when it says which)
  const rb = reportBands(now);
  const bands = gridBands(now, hist, nowSec);
  if (bands.length || rb) root.appendChild(el('h3', '', 'BY BAND'));
  if (rb) root.appendChild(el('div', 'pk-note', reportBandsLine(rb)));
  if (bands.length) {
    const grid = el('div', 'pk-bands');
    for (const b of bands) {
      const card = el('div', 'pk-card');
      const cur = psk?.bands?.[b] ?? {};
      const listedNow = cur.reports != null || cur.countries != null;
      card.appendChild(el('div', 'pk-call', bandName(b)));
      for (const m of ['reports', 'countries'] as Measure[]) {
        const full = series(hist, call, b, m), pts = last24(full, nowSec);
        const rank = typeof cur[m] === 'number' ? cur[m]! : null;
        const n = cur[m === 'reports' ? 'reportsN' : 'countriesN'];
        card.appendChild(measureEl(m, pts, full, nowSec, { rank, n: typeof n === 'number' ? n : null }, psk?.top50?.[b]?.[m], null, false));   // ★ per band: PSK Reporter gives no per-band total for us
      }
      if (!listedNow && droppedOut(last24(series(hist, call, b, 'reports'), nowSec), nowSec)) card.classList.add('pk-out');
      grid.appendChild(card);
    }
    root.appendChild(grid);
  }

  // ── WSPR (wspr.live), when there is any
  const ws = r?.wspr;
  const wb = Object.keys(ws?.bands ?? {}).filter((b) => isBand(b) && (!rb || rb.includes(b))).sort(bandOrder);
  if (ws && wb.length) {
    root.appendChild(el('h3', '', 'WSPR — WSPR.LIVE, LAST 24 HOURS'));
    const grid = el('div', 'pk-bands');
    for (const b of wb) {
      const x = ws.bands![b];
      if (typeof x.rank !== 'number') continue;
      const card = el('div', 'pk-card');
      card.appendChild(el('div', 'pk-call', bandName(b)));
      const pts = last24(wsprSeries(hist, call, b), nowSec);
      const row = el('div', 'pk-row');
      row.appendChild(el('span', 'pk-call', `No. ${x.rank}`));
      const st = stepEl(pts); if (st) row.appendChild(st);
      if (typeof x.n === 'number') row.appendChild(el('span', 'pk-dim', `${fmtN(x.n)} stations heard`));
      card.appendChild(row);
      const g = rankSvg(pts, false, nowSec); if (g) card.appendChild(g);
      grid.appendChild(card);
    }
    root.appendChild(grid);
  }

  // ── ★★ 12-14 the saved days, under the bands and above the footnotes (Stuart 12-14)
  daysSection(root, days, nowSec, call);

  // ── what the figures are
  const notes: string[] = [
    `PSK Reporter lists the top ${TOP_LISTED} receivers per band (and overall), never more. Outside it there is no place to show, so the tab shows `
      + `No. ${TOP_LISTED}’s figure` + (own.state === 'off' ? '.' : ', and overall this server’s own 24 h totals as PSK Reporter counts them.'),
    own.state === 'off'
      ? 'This server’s own 24 h totals can be shown overall: switch on “Show this server’s own 24-hour totals from PSK Reporter” in the server’s PSK Reporter settings.'
      : 'This server’s own totals are PSK Reporter’s figures (as its map shows them), fetched hourly; nothing is shown when the last fetch failed or is over 2 h old. PSK Reporter gives no per-band total for a receiver, so the bands show No. 50’s figure only.',
  ];
  if (!psk || (!Object.keys(psk.bands ?? {}).length && !psk.all)) notes.unshift(`${call} is not in PSK Reporter’s top ${TOP_LISTED} on any band right now.`);
  for (const n of notes) root.appendChild(el('div', 'pk-note', n));
  root.appendChild(el('div', 'pk-note', `Sources: PSK Reporter’s statistics page and wspr.live, read hourly by the VibeSDR directory. History: one snapshot an hour, kept on this server; close of play: one record a UTC day, kept in the gallery for 400 days.`));
  return rate;
}
