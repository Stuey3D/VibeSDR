/* tefUi.ts — the page for a TEF6686 receiver (hwinfo radio.driver "tef"; server side tef_source.h).
 *
 * ★★★ A TEF HAS NO SPECTRUM. It gives us its own demodulated stereo audio and its RDS groups, so instead of the waterfall
 *     the page draws, top to bottom (Stuart, 2026-12-06):
 *       1. a LARGE TUNING DIAL — the app's FM-DX dial (src/components/FmdxDial.tsx) on a canvas: a horizontal band scale,
 *          a red needle, RDS station names at the frequencies this browser has heard them; tap to tune, drag to turn the
 *          dial, wheel to step (ctrl/⌘ + wheel or the − / + keys to zoom);
 *       2. a VINTAGE HI-FI SPECTRUM ANALYSER of the decoded programme, LEFT and RIGHT banks of segmented bars with peak-hold
 *          dots (Technics SH-8055 style), in the page's own display colour — only where the WINDOW has room for it;
 *       3. as much RDS as the groups carry (PS, RT, RT+, PI, PTY/PTYN, TP/TA, M/S, AF, CT, ECC, BLER) and the signal;
 *       4. the station LOGO — the page's existing RadioDNS path (main.ts rdsLogoUrl), fed by the same `rds` message.
 *     The VTS strip and the S-meter beside the main controls keep working as on every radio (the `rds` message and
 *     main.ts's radio-own meter).
 *  ★ Controls are only those the receiver really has (AGENTS.md: no dead controls): FM/AM band, bandwidth (AUTO + the 16
 *    FM filters; 3/4/6/8 kHz in AM — no AM auto), iMS and cEQ (FM), stereo/mono (FM), de-emphasis (FM), RF AGC, antenna.
 *  ★ Layout follows the WINDOW, never the device: the analyser drops out first where there is no room.
 */

export interface TefCaps {
  ranges: Array<[number, number]>;
  fmBw: number[];
  amBw: number[];
  linkUp: boolean;
  linkWhy: string;
  audio: string;
  audioProblem: string;
}
export interface TefStatus {
  freq: number; fm: boolean; level: number; stereo: boolean; mono: boolean; wam: number; usn: number;
  bwKhz: number; bw: number; eq: boolean; ims: boolean; deemph: number; agc: number; antenna: number; link: boolean;
  pi: number; piDoubt: number; groups: number; groupsBad: number; linkWhy: string; audioProblem: string;
}
export interface TefRds {
  ps: string; rt: string; pi: number; ecc: number; pty: number; ptyn: string; tp: number; ta: number; ms: number; di: number;
  ctMin: number; ctOff: number; rtpTitle: string; rtpArtist: string; longPs: string; afList: number[]; ber: number;
}
export interface TefHost {
  tune: (hz: number) => void;
  control: (f: Record<string, unknown>) => void;
  analysers: () => { l: AnalyserNode; r: AnalyserNode } | null;
  logoUrl: () => string;
  storeKey: string;
}

/** dB over S9 from the TEF's level, as the receiver's own screen converts it: dBm = dBµV − 10·log10(75) − 90, and the
 *  S line's level is dBµV + 10.875 (firmware comms.cpp / ShowSignalLevel unit 2). IARU S9: −93 dBm above 30 MHz,
 *  −73 dBm below. 6 dB per S-unit. */
export function tefDbm(levelDbf: number): number { return levelDbf - 10.875 - 10 * Math.log10(75) - 90; }
export function tefSDbOverS9(levelDbf: number, fm: boolean): number { return tefDbm(levelDbf) - (fm ? -93 : -73); }

export function parseTefCaps(caps: unknown): TefCaps | null {
  const c = caps as Record<string, unknown> | null;
  if (!c || c.driver !== 'tef') return null;
  const nums = (x: unknown) => (Array.isArray(x) ? x.map(Number).filter((n) => Number.isFinite(n)) : []);
  return {
    ranges: Array.isArray(c.ranges) ? (c.ranges as unknown[]).map((r) => [Number((r as number[])[0]), Number((r as number[])[1])] as [number, number]) : [],
    fmBw: nums(c.fmBw), amBw: nums(c.amBw),
    linkUp: c.linkUp === true, linkWhy: String(c.linkWhy ?? ''), audio: String(c.audio ?? ''), audioProblem: String(c.audioProblem ?? ''),
  };
}
export function parseTefStatus(m: Record<string, unknown>): TefStatus {
  const n = (k: string, d = 0) => (Number.isFinite(Number(m[k])) ? Number(m[k]) : d);
  return {
    freq: n('freq'), fm: m.fm === true, level: n('level', -99), stereo: m.stereo === true, mono: m.mono === true,
    wam: n('wam', -1), usn: n('usn', -1), bwKhz: n('bwKhz', -1), bw: n('bw'), eq: m.eq === true, ims: m.ims === true,
    deemph: n('deemph', 50), agc: n('agc'), antenna: n('antenna'), link: m.link === true, pi: n('pi', -1), piDoubt: n('piDoubt', -1),
    groups: n('groups'), groupsBad: n('groupsBad'), linkWhy: String(m.linkWhy ?? ''), audioProblem: String(m.audioProblem ?? ''),
  };
}
export function parseTefRds(m: Record<string, unknown>): TefRds {
  const n = (k: string, d = -1) => (Number.isFinite(Number(m[k])) ? Number(m[k]) : d);
  return {
    ps: String(m.ps ?? ''), rt: String(m.rt ?? ''), pi: n('pi'), ecc: n('ecc', 0), pty: n('pty'), ptyn: String(m.ptyn ?? ''),
    tp: n('tp'), ta: n('ta'), ms: n('ms'), di: n('di'), ctMin: n('ctMin'), ctOff: n('ctOff', 0),
    rtpTitle: String(m.rtpTitle ?? ''), rtpArtist: String(m.rtpArtist ?? ''), longPs: String(m.longPs ?? ''),
    afList: Array.isArray(m.afList) ? (m.afList as unknown[]).map(Number).filter((x) => x > 0) : [], ber: n('ber'),
  };
}

const PTY_EU = [
  'None', 'News', 'Current Affairs', 'Information', 'Sport', 'Education', 'Drama',
  'Culture', 'Science', 'Varied', 'Pop Music', 'Rock Music', 'Easy Listening',
  'Light Classical', 'Serious Classical', 'Other Music', 'Weather', 'Finance',
  "Children's", 'Social Affairs', 'Religion', 'Phone In', 'Travel', 'Leisure',
  'Jazz Music', 'Country Music', 'National Music', 'Oldies Music', 'Folk Music',
  'Documentary', 'Alarm Test', 'Alarm',
];

// ── state ───────────────────────────────────────────────────────────────────────────────────
let host: TefHost | null = null;
let caps: TefCaps | null = null;
let st: TefStatus | null = null;
let rds: TefRds | null = null;
let root: HTMLElement | null = null;
let dial: HTMLCanvasElement | null = null;
let sa: HTMLCanvasElement | null = null;
let view: { lo: number; hi: number } | null = null;
let viewBand = '';
let raf = 0;
let stations: Record<string, { name: string; pi: string; at: number }> = {};
let pendingTuneHz = 0, pendingTuneAt = 0;

export function tefActive(): boolean { return !!caps; }
export function tefStatusNow(): TefStatus | null { return st; }

function ink(): string {
  const v = getComputedStyle(document.body).getPropertyValue('--freq').trim();
  return v || '#ffb833';
}
function inkRgb(): [number, number, number] {
  const c = ink();
  const m = /^#([0-9a-f]{6})$/i.exec(c);
  if (m) { const x = parseInt(m[1], 16); return [(x >> 16) & 255, (x >> 8) & 255, x & 255]; }
  const r = /rgba?\(([^)]+)\)/.exec(c);
  if (r) { const p = r[1].split(',').map((s) => parseFloat(s)); return [p[0] || 255, p[1] || 184, p[2] || 51]; }
  return [255, 184, 51];
}

// ── bands and the dial's window ─────────────────────────────────────────────────────────────
interface Band { id: string; lo: number; hi: number; step: number; fm: boolean }
const BANDS: Band[] = [
  { id: 'LW', lo: 144e3, hi: 288e3, step: 9e3, fm: false },
  { id: 'MW', lo: 522e3, hi: 1710e3, step: 9e3, fm: false },
  { id: 'SW', lo: 1.7e6, hi: 27e6, step: 5e3, fm: false },
  { id: 'OIRT', lo: 64e6, hi: 87.5e6, step: 10e3, fm: true },
  { id: 'FM', lo: 87.5e6, hi: 108e6, step: 100e3, fm: true },
];
function bandOf(hz: number): Band {
  if (hz >= 87.5e6) return BANDS[4];
  if (hz >= 64e6) return BANDS[3];
  if (hz >= 1.7e6) return BANDS[2];
  if (hz >= 514e3) return BANDS[1];
  return BANDS[0];
}
function stepFor(hz: number, span: number): number {
  const b = bandOf(hz);
  if (b.fm) return span <= 3e6 ? 10e3 : b.step;
  return b.step;
}
function defaultView(hz: number): { lo: number; hi: number } {
  const b = bandOf(hz);
  if (b.id === 'SW') { const half = 250e3; return { lo: Math.max(b.lo, hz - half), hi: Math.min(b.hi, hz + half) }; }
  return { lo: b.lo, hi: b.hi };
}
function ensureView() {
  if (!st || !st.freq) return;
  const b = bandOf(st.freq);
  if (!view || viewBand !== b.id) { view = defaultView(st.freq); viewBand = b.id; return; }
  // ★ The needle never leaves the window: a tune past its edge pans it.
  const span = view.hi - view.lo;
  if (st.freq < view.lo || st.freq > view.hi) {
    let lo = st.freq - span / 2;
    lo = Math.max(b.lo, Math.min(b.hi - span, lo));
    view = { lo, hi: lo + span };
  }
}
function zoom(factor: number, atHz?: number) {
  if (!st || !view) return;
  const b = bandOf(st.freq);
  const minSpan = b.fm ? 1e6 : b.id === 'SW' ? 50e3 : 45e3;
  const span = Math.max(minSpan, Math.min(b.hi - b.lo, (view.hi - view.lo) * factor));
  const c = atHz ?? st.freq;
  const f = (c - view.lo) / (view.hi - view.lo);
  let lo = c - f * span;
  lo = Math.max(b.lo, Math.min(b.hi - span, lo));
  view = { lo, hi: lo + span };
  drawDial();
}

// ── learned station names (this browser, per server) ───────────────────────────────────────
function loadStations() {
  try { stations = JSON.parse(localStorage.getItem(host!.storeKey) || '{}') || {}; } catch { stations = {}; }
  const cut = Date.now() - 30 * 24 * 3600e3;
  for (const k of Object.keys(stations)) if (!(stations[k]?.at > cut)) delete stations[k];
}
function learnStation() {
  if (!st || !rds || !st.fm || !host) return;
  const ps = rds.ps.trim();
  if (!ps || rds.pi < 0) return;
  const k = String(Math.round(st.freq / 1e4) * 1e4);
  const pi = rds.pi.toString(16).toUpperCase().padStart(4, '0');
  const cur = stations[k];
  if (cur && cur.name === ps && cur.pi === pi && Date.now() - cur.at < 3600e3) return;
  stations[k] = { name: ps, pi, at: Date.now() };
  const keys = Object.keys(stations);
  if (keys.length > 300) { keys.sort((a, b) => stations[a].at - stations[b].at); delete stations[keys[0]]; }
  try { localStorage.setItem(host.storeKey, JSON.stringify(stations)); } catch { /* full: the dial just forgets */ }
}

// ── DOM ─────────────────────────────────────────────────────────────────────────────────────
function el<K extends keyof HTMLElementTagNameMap>(tag: K, cls?: string, text?: string): HTMLElementTagNameMap[K] {
  const e = document.createElement(tag);
  if (cls) e.className = cls;
  if (text != null) e.textContent = text;
  return e;
}
const STYLE = `
#tefView{position:absolute;inset:0;z-index:5;display:flex;flex-direction:column;gap:10px;overflow-y:auto;overflow-x:hidden;
  padding:10px 12px calc(var(--mcard-bottom,0px) + var(--mcard-h,190px) + 4.5em);background:var(--bg,#080601);color:var(--btn-text);}
body.tef #wf, body.tef #bands, body.tef #scale, body.tef #ptrFreq { visibility:hidden; }
#tefView .tefTop{display:flex;align-items:center;gap:14px;flex-wrap:wrap}
#tefView .tefFreq{font:600 clamp(28px,5vw,54px)/1 var(--mono,ui-monospace,monospace);color:var(--freq);letter-spacing:.02em}
#tefView .tefFreq small{font-size:.42em;color:var(--unit);margin-left:.3em}
#tefView .tefPs{font:600 clamp(20px,3.4vw,38px)/1 var(--mono,ui-monospace,monospace);color:var(--btn-active-tx);min-width:8ch;white-space:pre}
#tefView .tefChips{display:flex;gap:6px;flex-wrap:wrap}
#tefView .chip{border:1px solid var(--btn-border);border-radius:4px;padding:2px 6px;font:600 11px ui-monospace,monospace;color:var(--text-dim)}
#tefView .chip.on{color:var(--btn-active-tx);border-color:var(--btn-active-bdr);background:var(--btn-active-bg)}
#tefView .tefLogo{height:64px;max-width:160px;object-fit:contain;margin-left:auto;border-radius:6px;background:rgba(255,255,255,.04)}
#tefView canvas.tefDial{width:100%;height:clamp(140px,22vh,230px);display:block;border-radius:8px;cursor:pointer;touch-action:none;
  background:linear-gradient(#0b0a07,#050403);box-shadow:inset 0 0 0 1px var(--bar-border)}
#tefView canvas.tefSa{width:100%;height:clamp(200px,30vh,320px);display:block;border-radius:8px;background:#030302;
  box-shadow:inset 0 0 0 1px var(--bar-border)}
#tefView .tefCtl{display:flex;gap:6px;flex-wrap:wrap;align-items:center}
#tefView .tefCtl button,#tefView .tefCtl select{font:600 12px ui-monospace,monospace;background:var(--btn-bg);color:var(--btn-text);
  border:1px solid var(--btn-border);border-radius:5px;padding:5px 9px;cursor:pointer}
#tefView .tefCtl button.on{background:var(--btn-active-bg);color:var(--btn-active-tx);border-color:var(--btn-active-bdr)}
#tefView .tefCtl .lab{font:11px ui-monospace,monospace;color:var(--text-dim);margin-left:6px}
#tefView .tefRds{display:grid;grid-template-columns:repeat(auto-fill,minmax(200px,1fr));gap:6px 14px;
  font:13px ui-monospace,monospace;border-top:1px solid var(--bar-border);padding-top:8px}
#tefView .tefRds .k{color:var(--text-dim);font-size:11px;display:block}
#tefView .tefRds .v{color:var(--btn-text);word-break:break-word}
#tefView .tefRds .wide{grid-column:1/-1}
#tefView .tefRt{font:500 clamp(14px,1.8vw,19px)/1.3 ui-monospace,monospace;color:var(--freq);min-height:1.3em}
#tefView .tefWhy{color:#f0b060;font:13px ui-monospace,monospace}
`;

function btn(label: string, on: () => void, title?: string): HTMLButtonElement {
  const b = el('button', '', label);
  b.type = 'button';
  if (title) b.title = title;
  b.onclick = on;
  return b;
}

let ui: {
  freq: HTMLElement; ps: HTMLElement; chips: HTMLElement; logo: HTMLImageElement; rt: HTMLElement; why: HTMLElement;
  ctl: HTMLElement; rdsGrid: HTMLElement;
} | null = null;

function build(parent: HTMLElement) {
  if (!document.getElementById('tefStyle')) {
    const s = el('style'); s.id = 'tefStyle'; s.textContent = STYLE; document.head.appendChild(s);
  }
  root = el('div'); root.id = 'tefView';
  const top = el('div', 'tefTop');
  const freq = el('div', 'tefFreq');
  const ps = el('div', 'tefPs');
  const chips = el('div', 'tefChips');
  const logo = el('img', 'tefLogo'); logo.alt = ''; logo.hidden = true;
  logo.onerror = () => { logo.hidden = true; };
  top.append(freq, ps, chips, logo);
  const rt = el('div', 'tefRt');
  dial = el('canvas', 'tefDial');
  sa = el('canvas', 'tefSa');
  const ctl = el('div', 'tefCtl');
  const why = el('div', 'tefWhy');
  const rdsGrid = el('div', 'tefRds');
  root.append(top, rt, dial, sa, ctl, why, rdsGrid);
  parent.appendChild(root);
  ui = { freq, ps, chips, logo, rt, why, ctl, rdsGrid };
  wireDial(dial);
  window.addEventListener('resize', layout);
  document.addEventListener('visibilitychange', () => { if (!document.hidden) startLoop(); });
}

/** ★ The analyser needs a desktop-sized WINDOW (width and height) — dropped first where there is no room. */
function layout() {
  if (!sa) return;
  const roomy = window.innerWidth >= 820 && window.innerHeight >= 640;
  sa.style.display = roomy ? '' : 'none';
  drawDial();
}

// ── controls ────────────────────────────────────────────────────────────────────────────────
function renderControls() {
  if (!ui || !st || !caps || !host) return;
  const h = host;
  const c = ui.ctl;
  c.textContent = '';
  const fmB = btn('FM', () => h.control({ band: 'fm' }), 'FM broadcast (64–108 MHz) — the receiver goes to its last FM frequency');
  const amB = btn('AM', () => h.control({ band: 'am' }), 'AM (LW / MW / SW) — the receiver goes to its last AM frequency');
  fmB.classList.toggle('on', st.fm); amB.classList.toggle('on', !st.fm);
  c.append(fmB, amB);
  // Bandwidth: AUTO + filters (FM); 3/4/6/8 kHz (AM: no auto on this firmware)
  c.append(el('span', 'lab', 'BW'));
  const sel = el('select');
  const list = st.fm ? caps.fmBw : caps.amBw;
  if (st.fm) { const o = el('option', '', `AUTO${st.bw === 0 && st.bwKhz > 0 ? ` (${st.bwKhz} k)` : ''}`); o.value = '0'; sel.append(o); }
  for (const w of list) { const o = el('option', '', `${w / 1000} kHz`); o.value = String(w); sel.append(o); }
  sel.value = String(st.fm ? st.bw : (list.includes(st.bw) ? st.bw : (list.find((w) => Math.abs(w / 1000 - st!.bwKhz) < 0.6) ?? list[0])));
  sel.onchange = () => h.control({ bw: Number(sel.value) });
  c.append(sel);
  if (st.fm) {
    const ims = btn('iMS', () => h.control({ ims: !st!.ims }), 'iMS — the tuner\'s multipath suppression');
    const eq = btn('cEQ', () => h.control({ eq: !st!.eq }), 'cEQ — the tuner\'s channel equaliser');
    const ster = btn(st.mono ? 'MONO' : 'STEREO', () => h.control({ mono: !st!.mono }), 'Stereo allowed, or forced mono');
    ims.classList.toggle('on', st.ims); eq.classList.toggle('on', st.eq); ster.classList.toggle('on', !st.mono);
    c.append(ims, eq, ster, el('span', 'lab', 'DE-EMPH'));
    for (const us of [50, 75, 0]) {
      const b = btn(us ? `${us} µs` : 'OFF', () => h.control({ deemph: us }));
      b.classList.toggle('on', st.deemph === us);
      c.append(b);
    }
  }
  c.append(el('span', 'lab', 'AGC'));
  const agcSel = el('select');
  const agcLab = st.fm ? ['92', '90', '87', '84'] : ['102', '99', '96', '94'];
  agcLab.forEach((l, i) => { const o = el('option', '', `${l} dBµV`); o.value = String(i); agcSel.append(o); });
  agcSel.value = String(st.agc);
  agcSel.title = 'The tuner\'s RF AGC threshold';
  agcSel.onchange = () => h.control({ agc: Number(agcSel.value) });
  c.append(agcSel, el('span', 'lab', 'ANT'));
  for (const a of [0, 1]) {
    const b = btn(String(a + 1), () => h.control({ antenna: a }), 'The tuner\'s antenna input');
    b.classList.toggle('on', st.antenna === a);
    c.append(b);
  }
}

function fmtFreq(hz: number): { v: string; u: string } {
  if (hz >= 30e6) return { v: (hz / 1e6).toFixed(hz % 1e5 ? 2 : 1), u: 'MHz' };
  return { v: String(Math.round(hz / 1e3)), u: 'kHz' };
}
function piHex(pi: number) { return pi >= 0 ? pi.toString(16).toUpperCase().padStart(4, '0') : '—'; }
function sText(db: number): string {
  if (!Number.isFinite(db)) return 'S—';
  if (db >= 1) return `S9+${Math.round(db)}`;
  return `S${Math.max(0, Math.min(9, Math.round(9 + db / 6)))}`;
}

function renderReadout() {
  if (!ui || !st) return;
  const f = fmtFreq(st.freq);
  ui.freq.innerHTML = '';
  ui.freq.append(document.createTextNode(f.v), Object.assign(el('small'), { textContent: f.u }));
  const ps = st.fm && rds ? rds.ps : '';
  ui.ps.textContent = ps || (st.fm ? '' : bandOf(st.freq).id);
  ui.rt.textContent = st.fm && rds ? rds.rt : '';
  const chips: Array<[string, boolean, string?]> = [
    [st.fm ? 'FM' : 'AM', true],
    ['ST', st.fm && st.stereo, 'Stereo pilot'],
    ['RDS', st.fm && st.pi >= 0, 'RDS'],
    ['TP', !!rds && rds.tp === 1], ['TA', !!rds && rds.ta === 1],
    [sText(tefSDbOverS9(st.level, st.fm)), true, 'S-meter (IARU)'],
  ];
  ui.chips.textContent = '';
  for (const [t, on, title] of chips) { const c = el('span', 'chip' + (on ? ' on' : ''), t); if (title) c.title = title; ui.chips.append(c); }
  const why = !st.link ? (st.linkWhy || 'The TEF receiver is not answering') : st.audioProblem ? 'Audio: ' + st.audioProblem : '';
  ui.why.textContent = why;
  ui.why.hidden = !why;
  const url = st.fm && host ? host.logoUrl() : '';
  if (url && ui.logo.src !== url) { ui.logo.hidden = false; ui.logo.src = url; }
  if (!url) ui.logo.hidden = true;
}

function renderRds() {
  if (!ui || !st) return;
  const g = ui.rdsGrid;
  g.textContent = '';
  const add = (k: string, v: string, wide = false) => {
    const d = el('div', wide ? 'wide' : '');
    d.append(el('span', 'k', k), el('span', 'v', v || '—'));
    g.append(d);
  };
  const dbm = tefDbm(st.level);
  add('SIGNAL', `${sText(tefSDbOverS9(st.level, st.fm))} · ${dbm.toFixed(1)} dBm · ${st.level.toFixed(1)} dBf · ${(st.level - 10.875).toFixed(1)} dBµV`);
  add(st.fm ? 'MULTIPATH · ULTRASONIC NOISE' : 'CO-CHANNEL · NOISE', st.wam >= 0 ? `${st.wam} % · ${st.usn} %` : '');
  add('IF BANDWIDTH', st.bwKhz > 0 ? `${st.bwKhz} kHz${st.fm && st.bw === 0 ? ' (auto)' : ''}` : '');
  if (!st.fm) return;
  const r = rds;
  add('PI', st.pi >= 0 ? piHex(st.pi) + (st.piDoubt > 0 ? ' ' + '?'.repeat(st.piDoubt) : '') : '');
  add('PS', r?.ps ?? '');
  add('PTY', r && r.pty >= 0 ? `${r.pty} · ${PTY_EU[r.pty] ?? ''}${r.ptyn ? ' · ' + r.ptyn : ''}` : '');
  add('TP · TA · M/S', r ? `${r.tp === 1 ? 'TP' : r.tp === 0 ? 'no TP' : '—'} · ${r.ta === 1 ? 'TA' : r.ta === 0 ? 'no TA' : '—'} · ${r.ms === 1 ? 'Music' : r.ms === 0 ? 'Speech' : '—'}` : '');
  add('ECC', r && r.ecc > 0 ? r.ecc.toString(16).toUpperCase().padStart(2, '0') : '');
  add('DI', r && r.di >= 0 ? [r.di & 1 ? 'stereo' : 'mono', r.di & 2 ? 'art. head' : '', r.di & 4 ? 'compressed' : '', r.di & 8 ? 'dynamic PTY' : ''].filter(Boolean).join(', ') : '');
  if (r && r.ctMin >= 0) {
    const t = new Date(r.ctMin * 60e3);
    add('CT (UTC · offset)', `${t.toISOString().slice(0, 16).replace('T', ' ')} · ${r.ctOff >= 0 ? '+' : ''}${(r.ctOff / 2).toFixed(1)} h`);
  } else add('CT', '');
  add('BLER', st.groups ? `${Math.round((100 * st.groupsBad) / st.groups)} % of ${st.groups} groups` : '');
  add('RADIOTEXT', r?.rt ?? '', true);
  if (r && (r.rtpTitle || r.rtpArtist)) add('RT+ · NOW PLAYING', `${r.rtpArtist}${r.rtpArtist && r.rtpTitle ? ' — ' : ''}${r.rtpTitle}`, true);
  if (r && r.longPs) add('LONG PS', r.longPs, true);
  add('AF', r && r.afList.length ? r.afList.map((k) => (k / 1000).toFixed(1)).join('  ') : '', true);
}

// ── the dial ────────────────────────────────────────────────────────────────────────────────
function niceTick(span: number, px: number): number {
  const want = span / Math.max(4, px / 90);
  const p = Math.pow(10, Math.floor(Math.log10(want)));
  for (const m of [1, 2, 5, 10]) if (p * m >= want) return p * m;
  return p * 10;
}
function drawDial() {
  if (!dial || !st || !view) return;
  ensureView();
  const dpr = window.devicePixelRatio || 1;
  const w = dial.clientWidth, h = dial.clientHeight;
  if (!w || !h) return;
  if (dial.width !== Math.round(w * dpr) || dial.height !== Math.round(h * dpr)) { dial.width = Math.round(w * dpr); dial.height = Math.round(h * dpr); }
  const g = dial.getContext('2d')!;
  g.setTransform(dpr, 0, 0, dpr, 0, 0);
  g.clearRect(0, 0, w, h);
  const [ir, ig, ib] = inkRgb();
  const INK = `rgb(${ir},${ig},${ib})`, DIM = `rgba(${ir},${ig},${ib},0.35)`;
  const { lo, hi } = view;
  const x = (f: number) => ((f - lo) / (hi - lo)) * w;
  const scaleY = h * 0.62;
  // ticks
  const major = niceTick(hi - lo, w);
  const minor = major / 5;
  g.lineWidth = 1;
  for (let f = Math.ceil(lo / minor) * minor; f <= hi; f += minor) {
    const isMaj = Math.abs(f / major - Math.round(f / major)) < 1e-6;
    const xx = Math.round(x(f)) + 0.5;
    g.strokeStyle = isMaj ? INK : DIM;
    g.beginPath(); g.moveTo(xx, scaleY); g.lineTo(xx, scaleY + (isMaj ? 18 : 9)); g.stroke();
    if (isMaj) {
      g.fillStyle = INK; g.font = '600 13px ui-monospace,monospace'; g.textAlign = 'center';
      const lab = hi > 30e6 ? (f / 1e6).toFixed(major < 1e6 ? 1 : 0) : String(Math.round(f / 1e3));
      g.fillText(lab, xx, scaleY + 34);
    }
  }
  g.strokeStyle = DIM; g.beginPath(); g.moveTo(0, scaleY + 0.5); g.lineTo(w, scaleY + 0.5); g.stroke();
  // learned station names (FM), in rows that do not collide
  const rows: number[] = [-1e9, -1e9, -1e9];
  g.font = '600 12px ui-monospace,monospace'; g.textAlign = 'center';
  const tunedK = String(Math.round(st.freq / 1e4) * 1e4);
  const items = Object.entries(stations).map(([k, v]) => ({ hz: Number(k), ...v })).filter((s) => s.hz >= lo && s.hz <= hi)
    .sort((a, b) => a.hz - b.hz);
  for (const s of items) {
    const xx = x(s.hz);
    const tw = g.measureText(s.name).width + 8;
    let row = rows.findIndex((r) => xx - tw / 2 > r);
    if (row < 0) continue;
    rows[row] = xx + tw / 2;
    const y = scaleY - 10 - row * 16;
    const tuned = String(s.hz) === tunedK;
    g.fillStyle = tuned ? 'hsl(4,95%,58%)' : `rgba(${ir},${ig},${ib},0.85)`;
    g.fillText(s.name, xx, y);
    g.strokeStyle = DIM; g.beginPath(); g.moveTo(Math.round(xx) + 0.5, y + 3); g.lineTo(Math.round(xx) + 0.5, scaleY); g.stroke();
  }
  // the needle
  const nx = Math.round(x(st.freq)) + 0.5;
  g.strokeStyle = 'hsl(4,95%,52%)'; g.lineWidth = 2;
  g.shadowColor = 'hsl(4,95%,52%)'; g.shadowBlur = 8;
  g.beginPath(); g.moveTo(nx, 4); g.lineTo(nx, h - 4); g.stroke();
  g.shadowBlur = 0;
  // band name + zoom hint
  g.fillStyle = DIM; g.font = '11px ui-monospace,monospace'; g.textAlign = 'left';
  g.fillText(`${bandOf(st.freq).id}  ·  drag to tune · wheel steps · ctrl+wheel zooms`, 8, h - 8);
}
function wireDial(c: HTMLCanvasElement) {
  let down: { x: number; hz: number; moved: boolean } | null = null;
  const hzAt = (px: number) => (view ? view.lo + (px / c.clientWidth) * (view.hi - view.lo) : 0);
  const send = (hz: number, force = false) => {
    if (!host || !st || !view) return;
    const b = bandOf(st.freq);
    const step = stepFor(hz, view.hi - view.lo);
    let f = Math.round(hz / step) * step;
    f = Math.max(b.lo, Math.min(b.hi, f));
    st.freq = f; drawDial(); renderReadout();
    const now = performance.now();
    pendingTuneHz = f;
    if (force || now - pendingTuneAt > 120) { pendingTuneAt = now; host.tune(f); pendingTuneHz = 0; }
  };
  c.addEventListener('pointerdown', (e) => {
    if (!st) return;
    c.setPointerCapture(e.pointerId);
    down = { x: e.clientX, hz: st.freq, moved: false };
  });
  c.addEventListener('pointermove', (e) => {
    if (!down || !view) return;
    const dx = e.clientX - down.x;
    if (Math.abs(dx) > 4) down.moved = true;
    if (down.moved) send(down.hz + (dx / c.clientWidth) * (view.hi - view.lo) * 0.5);
  });
  c.addEventListener('pointerup', (e) => {
    if (!down) return;
    const r = c.getBoundingClientRect();
    if (!down.moved) send(hzAt(e.clientX - r.left), true);
    else if (pendingTuneHz) send(pendingTuneHz, true);
    down = null;
  });
  c.addEventListener('wheel', (e) => {
    if (!st || !view) return;
    e.preventDefault();
    const r = c.getBoundingClientRect();
    if (e.ctrlKey || e.metaKey) { zoom(e.deltaY > 0 ? 1.25 : 0.8, hzAt(e.clientX - r.left)); return; }
    const step = stepFor(st.freq, view.hi - view.lo);
    send(st.freq + (e.deltaY > 0 ? -step : step), true);
  }, { passive: false });
  c.addEventListener('dblclick', () => { if (st) { view = defaultView(st.freq); drawDial(); } });
}

// ── the hi-fi spectrum analyser ─────────────────────────────────────────────────────────────
const SA_BANDS = [25, 40, 63, 100, 160, 250, 400, 630, 1000, 1600, 2500, 4000, 6300, 10000, 16000];
const SA_LABELS = ['25', '40', '63', '100', '160', '250', '400', '630', '1k', '1k6', '2k5', '4k', '6k3', '10k', '16k'];
const SA_SEGS = 22, SA_TOP = -12, SA_FLOOR = -78;
const lvl = [new Float32Array(SA_BANDS.length), new Float32Array(SA_BANDS.length)];
const pk = [new Float32Array(SA_BANDS.length), new Float32Array(SA_BANDS.length)];
const pkAt = [new Float64Array(SA_BANDS.length), new Float64Array(SA_BANDS.length)];
let saBuf: Float32Array<ArrayBuffer> | null = null;
let lastFrame = 0;
function bandLevels(a: AnalyserNode, out: Float32Array) {
  if (!saBuf || saBuf.length !== a.frequencyBinCount) saBuf = new Float32Array(a.frequencyBinCount);
  a.getFloatFrequencyData(saBuf);
  const hzPerBin = a.context.sampleRate / a.fftSize;
  const k = Math.pow(2, 1 / 3);
  for (let i = 0; i < SA_BANDS.length; i++) {
    const f0 = SA_BANDS[i] / k, f1 = SA_BANDS[i] * k;
    let b0 = Math.max(1, Math.floor(f0 / hzPerBin)), b1 = Math.min(saBuf.length - 1, Math.ceil(f1 / hzPerBin));
    if (b1 < b0) b1 = b0;
    let p = 0;
    for (let b = b0; b <= b1; b++) p += Math.pow(10, saBuf[b] / 10);
    out[i] = p > 0 ? 10 * Math.log10(p) : -200;
  }
}
const tmp = new Float32Array(SA_BANDS.length);
// ★★ THE AUDIO LEVEL METERS (Stuart 12-06): L and R as two HORIZONTAL segmented bars above the analyser — peak level of
//    the decoded programme in dBFS, the same VFD segments, fast attack / slow fall and a peak-hold segment.
const LV_SEGS = 40, LV_FLOOR = -48, LV_TOP = 0;
const lv = new Float32Array(2), lvPk = new Float32Array([LV_FLOOR, LV_FLOOR]), lvPkAt = new Float64Array(2);
let tdBuf: Float32Array<ArrayBuffer> | null = null;
function peakDb(a: AnalyserNode): number {
  if (!tdBuf || tdBuf.length !== a.fftSize) tdBuf = new Float32Array(a.fftSize);
  a.getFloatTimeDomainData(tdBuf);
  let m = 0;
  for (let i = 0; i < tdBuf.length; i++) { const v = Math.abs(tdBuf[i]); if (v > m) m = v; }
  return m > 0 ? 20 * Math.log10(m) : -200;
}
function drawSa(now: number, dt: number) {
  if (!sa || sa.style.display === 'none' || !host) return;
  const an = host.analysers();
  const dpr = window.devicePixelRatio || 1;
  const w = sa.clientWidth, h = sa.clientHeight;
  if (!w || !h) return;
  if (sa.width !== Math.round(w * dpr) || sa.height !== Math.round(h * dpr)) { sa.width = Math.round(w * dpr); sa.height = Math.round(h * dpr); }
  const g = sa.getContext('2d')!;
  g.setTransform(dpr, 0, 0, dpr, 0, 0);
  g.clearRect(0, 0, w, h);
  const [ir, ig, ib] = inkRgb();
  const fall = ((SA_TOP - SA_FLOOR) / 0.45) * dt;   // ★ full scale in ~450 ms: a real analyser's decay
  for (let ch = 0; ch < 2; ch++) {
    if (an) bandLevels(ch ? an.r : an.l, tmp); else tmp.fill(-200);
    for (let i = 0; i < SA_BANDS.length; i++) {
      const v = Math.max(SA_FLOOR, Math.min(SA_TOP, tmp[i]));
      lvl[ch][i] = v > lvl[ch][i] ? v : Math.max(v, lvl[ch][i] - fall);   // fast attack, slow fall
      if (lvl[ch][i] >= pk[ch][i]) { pk[ch][i] = lvl[ch][i]; pkAt[ch][i] = now; }
      else if (now - pkAt[ch][i] > 900) pk[ch][i] = Math.max(SA_FLOOR, pk[ch][i] - ((SA_TOP - SA_FLOOR) / 2.2) * dt);
    }
  }
  // ── the L / R level meters, across the top ──
  const lvRowH = 15, lvGap = 6, lvTop = 4, lvLab = 18;
  const lvW = w - 16 - lvLab - 40;
  const lvSegW = lvW / LV_SEGS;
  for (let ch = 0; ch < 2; ch++) {
    const v = an ? Math.max(LV_FLOOR, Math.min(LV_TOP, peakDb(ch ? an.r : an.l))) : LV_FLOOR;
    lv[ch] = v > lv[ch] ? v : Math.max(v, lv[ch] - ((LV_TOP - LV_FLOOR) / 0.45) * dt);
    if (lv[ch] >= lvPk[ch]) { lvPk[ch] = lv[ch]; lvPkAt[ch] = now; }
    else if (now - lvPkAt[ch] > 1200) lvPk[ch] = Math.max(LV_FLOOR, lvPk[ch] - ((LV_TOP - LV_FLOOR) / 2.5) * dt);
    const y = lvTop + ch * (lvRowH + lvGap);
    g.fillStyle = `rgba(${ir},${ig},${ib},0.8)`; g.font = '600 11px ui-monospace,monospace'; g.textAlign = 'left';
    g.fillText(ch ? 'R' : 'L', 8, y + lvRowH - 3);
    const lit = Math.round(((lv[ch] - LV_FLOOR) / (LV_TOP - LV_FLOOR)) * LV_SEGS);
    const pseg = Math.round(((lvPk[ch] - LV_FLOOR) / (LV_TOP - LV_FLOOR)) * LV_SEGS) - 1;
    for (let sgi = 0; sgi < LV_SEGS; sgi++) {
      const x = 8 + lvLab + sgi * lvSegW;
      const hot = sgi >= LV_SEGS - 6;   // the last 6 dB
      const on = sgi < lit || sgi === pseg;
      g.fillStyle = on ? (hot ? `rgb(${Math.min(255, ir + 40)},${Math.round(ig * 0.55)},${Math.round(ib * 0.4)})` : `rgb(${ir},${ig},${ib})`)
                       : `rgba(${ir},${ig},${ib},0.10)`;
      g.fillRect(x, y, Math.max(2, lvSegW * 0.72), lvRowH);
    }
  }
  g.fillStyle = `rgba(${ir},${ig},${ib},0.6)`; g.font = '10px ui-monospace,monospace'; g.textAlign = 'center';
  for (const d of [-48, -36, -24, -12, -6, 0]) {
    const x = 8 + lvLab + ((d - LV_FLOOR) / (LV_TOP - LV_FLOOR)) * lvW;
    g.fillText(String(d), Math.min(w - 12, x), lvTop + 2 * lvRowH + lvGap + 12);
  }
  const saTop = lvTop + 2 * lvRowH + lvGap + 22;
  // two banks, LEFT | RIGHT
  const gap = 24, labH = 18, chanH = saTop + 16;
  const bankW = (w - gap - 16) / 2;
  const n = SA_BANDS.length;
  const colW = bankW / n;
  const barW = Math.max(3, colW * 0.68);
  const top = chanH + 4, bottom = h - labH;
  const segH = (bottom - top) / SA_SEGS;
  const segFill = Math.max(1.5, segH * 0.72);
  g.font = '600 10px ui-monospace,monospace'; g.textAlign = 'center';
  for (let ch = 0; ch < 2; ch++) {
    const x0 = 8 + ch * (bankW + gap);
    g.fillStyle = `rgba(${ir},${ig},${ib},0.75)`;
    g.textAlign = 'left'; g.fillText(ch ? 'RIGHT' : 'LEFT', x0, saTop + 10); g.textAlign = 'center';
    for (let i = 0; i < n; i++) {
      const cx = x0 + i * colW + (colW - barW) / 2;
      const lit = Math.round(((lvl[ch][i] - SA_FLOOR) / (SA_TOP - SA_FLOOR)) * SA_SEGS);
      const pSeg = Math.min(SA_SEGS - 1, Math.round(((pk[ch][i] - SA_FLOOR) / (SA_TOP - SA_FLOOR)) * SA_SEGS) - 1);
      for (let s = 0; s < SA_SEGS; s++) {
        const y = bottom - (s + 1) * segH + (segH - segFill) / 2;
        const on = s < lit;
        // ★ A VFD: the unlit segments are a dim ghost of the lit colour; the top few run hotter.
        const hot = s >= SA_SEGS - 4;
        g.fillStyle = on ? (hot ? `rgb(${Math.min(255, ir + 40)},${Math.round(ig * 0.55)},${Math.round(ib * 0.4)})` : `rgb(${ir},${ig},${ib})`)
                         : `rgba(${ir},${ig},${ib},0.10)`;
        g.fillRect(cx, y, barW, segFill);
      }
      if (pSeg >= 0 && pSeg >= lit - 1) {
        const y = bottom - (pSeg + 1) * segH + (segH - segFill) / 2;
        g.fillStyle = `rgb(${Math.min(255, ir + 60)},${Math.min(255, ig + 60)},${Math.min(255, ib + 60)})`;
        g.fillRect(cx, y, barW, segFill);
      }
      g.fillStyle = `rgba(${ir},${ig},${ib},0.6)`;
      g.fillText(SA_LABELS[i], cx + barW / 2, h - 5);
    }
  }
}
function startLoop() {
  if (raf || !caps) return;
  const tick = (t: number) => {
    raf = 0;
    if (!caps || document.hidden) return;   // ★ paused with the tab; visibilitychange restarts it
    if (t - lastFrame >= 33) {               // ~30 fps
      const dt = lastFrame ? Math.min(0.2, (t - lastFrame) / 1000) : 0.033;
      lastFrame = t;
      drawSa(t, dt);
    }
    raf = requestAnimationFrame(tick);
  };
  raf = requestAnimationFrame(tick);
}

// ── entry points from main.ts ───────────────────────────────────────────────────────────────
/** hwinfo.radio → on (a TEF) or off (anything else: the waterfall comes back). */
export function tefApplyCaps(c: unknown, h: TefHost, parent: HTMLElement | null): boolean {
  const next = parseTefCaps(c);
  if (!next) {
    if (caps) { caps = null; st = null; rds = null; document.body.classList.remove('tef'); root?.remove(); root = null; ui = null; }
    return false;
  }
  caps = next; host = h;
  document.body.classList.add('tef');
  if (!root && parent) { build(parent); loadStations(); }
  layout();
  startLoop();
  return true;
}
export function tefOnStatus(m: Record<string, unknown>) {
  if (!caps) return;
  const prev = st;
  st = parseTefStatus(m);
  // ★ A drag in progress owns the needle until the receiver catches up.
  if (pendingTuneHz) st.freq = pendingTuneHz;
  if (!prev || prev.freq !== st.freq) { if (prev && Math.abs(prev.freq - st.freq) > 1) rds = null; }
  ensureView();
  drawDial();
  renderReadout();
  if (!prev || prev.fm !== st.fm || prev.bw !== st.bw || prev.bwKhz !== st.bwKhz || prev.ims !== st.ims || prev.eq !== st.eq
      || prev.mono !== st.mono || prev.deemph !== st.deemph || prev.agc !== st.agc || prev.antenna !== st.antenna) renderControls();
  renderRds();
}
export function tefOnRds(m: Record<string, unknown>) {
  if (!caps) return;
  rds = parseTefRds(m);
  learnStation();
  renderReadout();
  renderRds();
  drawDial();
}
/** The S-meter beside the main controls (main.ts radio-own meter): dB over S9, or null when not a TEF. */
export function tefSDb(): number | null {
  return caps && st && st.link ? tefSDbOverS9(st.level, st.fm) : null;
}
