/**
 * ★★ THE TEF'S BAND SNAPSHOT — the bars under its dial (Stuart 12-07 / 12-08). ONE COPY for the web page (tefUi.ts) and
 * the app (TunerScreen), so both read the same picture and say the same footnote.
 *
 * The server keeps one level per 100 kHz FM channel (vibe_tef_band.h): every channel the DX Log's scan stopped on (the
 * BASE), plus the channel a listener settled on (that bar moves while they listen). It arrives inside
 * GET /vibeserver/dxlog.json as `tefBand`, so a receiver without a DX Log never shows bars.
 * The tuned channel's bar is drawn from the LIVE S line here as well, so it moves at once, not at the next fetch.
 */

export interface TefBand {
  loKhz: number;
  stepKhz: number;
  /** dBf per channel, null = never read */
  lv: Array<number | null>;
  /** seconds old per channel at `serverNow` (-1 = never read) */
  age: number[];
  /** 'S' scan · 'L' listener · '-' never */
  src: string;
  /** the newest SCAN reading, server UTC seconds (0 = none yet) */
  scanAt: number;
  /** the server's clock when it answered (dxlog.json `now`), and ours then — ages are counted on from these */
  serverNow: number;
  gotAtMs: number;
  /** ★ 12-09 the other FM ranges the scan covers (OIRT 30 kHz, extended 50 kHz), each its own strip — main band only above */
  more?: TefBand[];
}

/** ★★ 12-09 the range's strip that covers @p khz (the main band or one of `more`), or null. */
export function tefBandPart(b: TefBand | null, khz: number): TefBand | null {
  if (!b) return null;
  for (const x of [b, ...(b.more ?? [])]) if (khz >= x.loKhz && khz <= x.loKhz + (x.lv.length - 1) * x.stepKhz) return x;
  return null;
}
/** ★★ 12-09 the strip to draw for a view: the one under its centre, else the one overlapping it most. */
export function tefBandForView(b: TefBand | null, loHz: number, hiHz: number): TefBand | null {
  if (!b) return null;
  const mid = tefBandPart(b, Math.round((loHz + hiHz) / 2e3));
  if (mid) return mid;
  let best: TefBand | null = null, bestW = 0;
  for (const x of [b, ...(b.more ?? [])]) {
    const w = Math.min(hiHz, (x.loKhz + (x.lv.length - 1) * x.stepKhz) * 1e3) - Math.max(loHz, x.loKhz * 1e3);
    if (w > bestW) { bestW = w; best = x; }
  }
  return best;
}

/** The settle a page's own live reading needs before it is KEPT on the chart when the dial moves on — the server's rule
 *  (vibe_tef_band.h kSettleS: a passing tune never counts). */
export const TEF_KEEP_SETTLE_MS = 3000;
/** ★★ 12-08 (Stuart: "noise floor bar is being discarded when listener is tuning … it shows and then I tune away and it
 *  goes"): the server keeps a settled listener reading, but the page's copy is only fetched every 5 minutes — so the
 *  bar vanished on tuning away and came back minutes later. The page keeps its own settled reading straight away: that
 *  channel reads @p dbf, now, from a listener. False when off the raster. */
export function tefBandKeep(whole: TefBand, khz: number, dbf: number, nowMs: number): boolean {
  const b = tefBandPart(whole, khz);   // ★ 12-09 the strip of the range it is in
  if (!b) return false;
  const i = Math.round((khz - b.loKhz) / b.stepKhz);
  if (i < 0 || i >= b.lv.length || khz !== b.loKhz + i * b.stepKhz || !Number.isFinite(dbf)) return false;
  b.lv[i] = dbf;
  b.age[i] = -(nowMs - b.gotAtMs) / 1000;   // ★ ages run on from gotAtMs: this reads as 0 s old now
  b.src = b.src.slice(0, i) + 'L' + b.src.slice(i + 1);
  return true;
}

/** From a dxlog.json body (null when it has no usable `tefBand`). */
export function parseTefBand(j: unknown, gotAtMs: number): TefBand | null {
  const o = j as { tefBand?: Record<string, unknown>; now?: unknown } | null;
  const main = o?.tefBand ? parseOne(o.tefBand, Number(o?.now) || 0, gotAtMs) : null;
  const more = (Array.isArray(o?.tefBand?.more) ? (o!.tefBand!.more as unknown[]) : [])
    .map((x) => parseOne(x as Record<string, unknown>, Number(o?.now) || 0, gotAtMs)).filter((x): x is TefBand => !!x);
  if (!main && !more.length) return null;
  // ★ 12-09 a server with only OIRT / extended readings yet: the first of them stands in as the whole
  const top = main ?? more.shift()!;
  if (more.length) top.more = more;
  return top;
}
function parseOne(b: Record<string, unknown> | null | undefined, now: number, gotAtMs: number): TefBand | null {
  if (!b || typeof b !== 'object') return null;
  const lv = Array.isArray(b.lv) ? (b.lv as unknown[]).map((v) => (typeof v === 'number' && isFinite(v) ? v : null)) : [];
  const age = Array.isArray(b.age) ? (b.age as unknown[]).map((v) => (typeof v === 'number' && isFinite(v) ? v : -1)) : [];
  const loKhz = Number(b.lo), stepKhz = Number(b.step);
  if (!lv.length || !(loKhz > 0) || !(stepKhz > 0) || !lv.some((v) => v != null)) return null;
  return {
    loKhz, stepKhz, lv, age, src: typeof b.src === 'string' ? b.src : '',
    scanAt: Number(b.scanAt) || 0, serverNow: now, gotAtMs,
  };
}

/** The dBf a bar is scaled to: empty channels read ~0–13 dBf on the DP-666, locals 50–65 — 70 is the top. */
export const TEF_BAR_TOP_DBF = 70;
/** A bar's height, 0..1. */
export function tefBarFrac(dbf: number): number {
  return Math.max(0, Math.min(1, dbf / TEF_BAR_TOP_DBF));
}
/** Older than this, a bar is drawn faint — it is history, not the band now. */
export const TEF_BAR_STALE_S = 6 * 3600;

export interface TefBar { hz: number; dbf: number; frac: number; live: boolean; stale: boolean;
  /** 0–1: fades the bar out toward a dial edge with more band beyond it (1 = full) — the "more off screen" cue */
  edge: number }

/** The share of the view a bar fades over at an edge with more band past it (Stuart 12-08: "shadowing on the edges … more
 *  off screen"). At the band's own end (87.5 / 108) the bars stop sharp: nothing is past it. */
export const TEF_EDGE_FADE = 0.06;

/**
 * The bars between lo and hi (Hz). The tuned channel's bar is the LIVE level (smoothed by the caller) while the dial sits
 * on it — the person listening sees it breathe; every other bar is the snapshot.
 */
export function tefBandBars(b: TefBand, loHz: number, hiHz: number, nowMs: number, live?: { hz: number; dbf: number } | null): TefBar[] {
  const out: TefBar[] = [];
  const add = (nowMs - b.gotAtMs) / 1000;
  const liveKhz = live && isFinite(live.dbf) ? Math.round(live.hz / 1e3) : -1;
  const step = b.stepKhz * 1e3, bandLo = b.loKhz * 1e3, bandHi = bandLo + (b.lv.length - 1) * step;
  const fadeW = Math.max(1, (hiHz - loHz) * TEF_EDGE_FADE);
  const moreL = bandLo < loHz - step / 2, moreR = bandHi > hiHz + step / 2;
  const edgeOf = (hz: number) => Math.max(0.08, Math.min(1, moreL ? (hz - loHz) / fadeW : 1, moreR ? (hiHz - hz) / fadeW : 1));
  for (let i = 0; i < b.lv.length; i++) {
    const khz = b.loKhz + i * b.stepKhz, hz = khz * 1e3;
    if (hz < loHz || hz > hiHz) continue;
    if (khz === liveKhz) { out.push({ hz, dbf: live!.dbf, frac: tefBarFrac(live!.dbf), live: true, stale: false, edge: 1 }); continue; }
    const v = b.lv[i];
    if (v == null) continue;
    const a = (b.age[i] ?? -1) + add;
    out.push({ hz, dbf: v, frac: tefBarFrac(v), live: false, stale: a > TEF_BAR_STALE_S, edge: edgeOf(hz) });
  }
  return out;
}

/** True when any of the band lies in view (a TEF on AM, or zoomed outside 87.5–108, draws no bars and no footnote). */
export function tefBandInView(b: TefBand | null, loHz: number, hiHz: number): boolean {
  if (!b) return false;
  const lo = b.loKhz * 1e3, hi = (b.loKhz + (b.lv.length - 1) * b.stepKhz) * 1e3;
  return hiHz >= lo && loHz <= hi;
}

/**
 * The footnote: "Spectrum snapshot from the DX scan 12 min ago" — and once the scan is an hour old (someone has been
 * listening, so the scanner has not run), the TIME it was made: "Spectrum snapshot from the DX scan at 09:14".
 * `clock` formats a Date as the page's / app's local HH:MM.
 */
export function tefBandFootnote(b: TefBand, nowMs: number, clock: (d: Date) => string): string {
  if (!(b.scanAt > 0)) return 'Spectrum snapshot: waiting for the DX scan';
  const serverNowS = (b.serverNow > 0 ? b.serverNow : b.gotAtMs / 1000) + (nowMs - b.gotAtMs) / 1000;
  const ageS = Math.max(0, serverNowS - b.scanAt);
  if (ageS < 60) return 'Spectrum snapshot from the DX scan just now';
  if (ageS < 3600) return `Spectrum snapshot from the DX scan ${Math.round(ageS / 60)} min ago`;
  // ★ the scan's moment on OUR clock (the server's UTC moved by the skew between the two clocks)
  const skewMs = b.serverNow > 0 ? b.gotAtMs - b.serverNow * 1000 : 0;
  return `Spectrum snapshot from the DX scan at ${clock(new Date(b.scanAt * 1000 + skewMs))}`;
}

/** ★★ 12-09 (Stuart's phone screenshot: the footnote ran under the LOCAL · DX · BOTH switch) the strip's footnote FITTED to
 *  the room left of the switch — the longest form that fits: the full sentence, then "Snapshot …", then without "— zoom in",
 *  then cut with an ellipsis. `hidden` = station names left off the dial. Pure (the caller measures), shared with the app. */
export function tefFootFit(foot: string, hidden: number, room: number, measure: (t: string) => number): string {
  if (!foot || room <= 0) return '';
  const more = hidden > 0 ? ` \u00b7 ${hidden} more name${hidden === 1 ? '' : 's'}` : '';
  const short = foot.replace(/^Spectrum snapshot from the DX scan /, 'Snapshot ').replace(/^Spectrum snapshot: /, 'Snapshot: ');
  const tries = [foot + (more ? more + ' \u2014 zoom in' : ''), short + (more ? more + ' \u2014 zoom in' : ''),
                 short + (more ? ` \u00b7 +${hidden}` : ''), short];
  for (const t of tries) if (measure(t) <= room) return t;
  let t = short;
  while (t.length > 1 && measure(t + '\u2026') > room) t = t.slice(0, -1);
  return t.length > 1 ? t.trimEnd() + '\u2026' : '';
}

/** The live S line jumps ±2 dBf; a bar is smoothed like the server's (vibe_tef_band.h kEma). Returns the new value. */
export function tefLiveEma(prev: number | null, dbf: number): number {
  return prev == null || !isFinite(prev) ? dbf : prev + 0.3 * (dbf - prev);
}
