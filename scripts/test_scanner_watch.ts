/**
 * ★★★ b101 THE SCANNER, M2 — "WATCH, DON'T HOP" (src/services/scanner.ts WatchView / watchHop; the server's live list,
 * vibe_voice_skim.h). A fake clock, a frame every 100 ms, a fake VibeServer that keeps the voice skimmer's list the way
 * the server does (a voice is FAST after ~1 s of speech, CONFIRMED after ~3 s, "on" while heard in the last 2 s) and the
 * meter the M1 probe reads. Silent.
 *   1. 40 m and 80 m: time to FIND AND LAND on a real voice — M2 (the list) against M1 (hop → settle → sample), 30 seeds
 *   2. only confirmed speech stops it: a carrier and a data block never do (M1 stops on both)
 *   3. a voice that ends: the stop leaves within ~1 s of it dropping off the list (M1 waits the whole hang)
 *   4. the FOUND list fills from the live list without a stop
 *   5. a range wider than the capture on a radio of our own: stepped a capture width at a time, round and round
 *   6. the QSO hopper: tags inside the capture are never probed; a live ★ is snapped to mid-stop (FAST is enough)
 *   7. no list (an old server): M1 exactly as before
 * Run: node --no-warnings scripts/test_scanner_watch.ts
 */
import {
  ScannerController, ssbFixHz, scanTiming, WATCH_GONE_MS,
  type ScanHost, type ScanReach, type ScanTarget, type MeterMode, type ScanSample, type WatchView, type WatchChannel, type ScanTag,
} from '../src/services/scanner.ts';
import type { SDRMode } from '../src/services/sdrProtocol.ts';

let fails = 0, passes = 0;
function ok(what: string, cond: boolean, detail = '') {
  if (cond) { passes++; console.log(`   ok   ${what}`); return; }
  fails++; console.error(`   FAIL ${what}${detail ? `\n        ${detail}` : ''}`);
}

/** A seeded RNG (mulberry32). */
function rng(seed: number) { return () => { seed |= 0; seed = (seed + 0x6D2B79F5) | 0; let t = Math.imul(seed ^ (seed >>> 15), 1 | seed); t = (t + Math.imul(t ^ (t >>> 7), 61 | t)) ^ t; return ((t ^ (t >>> 14)) >>> 0) / 4294967296; }; }

/** A QSO: one carrier, overs of `over` s with gaps; talking (syllables) inside an over. */
interface Qso { hz: number; db: number; lsb: boolean; t0: number; over: number; gap: number; id: number }
function talking(q: Qso, t: number): boolean {
  if (t < q.t0) return false;
  const cyc = q.over + q.gap, ph = (t - q.t0) % cyc;
  if (ph >= q.over) return false;
  return Math.floor(t * 4 + q.id) % 5 !== 0;   // ★ syllables: 4 in 5 quarter-seconds
}
/** Steady things a level probe stops on and the voice list never lists. */
interface Steady { hz: number; db: number }

class FakeVibe implements ScanHost {
  t = 0;
  r: ScanReach;
  capLo: number; capHi: number; movable: boolean;
  qsos: Qso[] = []; steady: Steady[] = [];
  tunedTo: ScanTarget | null = null; tunes: ScanTarget[] = [];
  gate = true; list = true;
  ctl: ScannerController;
  // the server's view of each voice: first heard (talking), last heard
  heard = new Map<number, { first: number; last: number }>();
  /** How long a voice stays on the list after it was last heard (s): 8 = SDRScreen's VOICE_RECENT_S; 2 = before 12-21. */
  recentS = 8;
  /** ★★★ 12-21 ids the skimmer has LOST (not listed) though they still talk; `sq` = the listener's auto squelch is on. */
  hidden = new Set<number>(); sq = false;
  constructor(o: { reach: ScanReach; capLo: number; capHi: number; movable?: boolean; timing?: 'vibeserver' }) {
    this.r = o.reach; this.capLo = o.capLo; this.capHi = o.capHi; this.movable = !!o.movable;
    this.ctl = new ScannerController(this, scanTiming('vibeserver', false));
  }
  now() { return this.t; }
  reach() { return this.r; }
  tune(t: ScanTarget) {
    this.tunes.push(t); this.tunedTo = t;
    // a radio of our own: the capture follows the tune when it leaves it
    if (this.movable && (t.frequency < this.capLo || t.frequency > this.capHi)) {
      const w = this.capHi - this.capLo;
      this.capLo = t.frequency - w / 2; this.capHi = t.frequency + w / 2;
      this.heard.clear();
    }
  }
  setGate(o: boolean) { this.gate = o; }
  meterMode(): MeterMode { return 'snr'; }
  /** The server's list, as vibe_voice_skim.h keeps it: FAST after 1 s of speech heard, CONFIRMED after 3 s. */
  watch(): WatchView | null {
    if (!this.list) return null;
    const active: WatchChannel[] = [];
    for (const q of this.qsos) {
      if (q.hz < this.capLo || q.hz > this.capHi) continue;
      if (this.hidden.has(q.id)) continue;
      const h = this.heard.get(q.id);
      // ★★ 12-21 as SDRScreen's watch(): a voice heard in the last RECENT s is listed, `now` = heard in the last 2 s
      if (!h || this.t - h.last > this.recentS) continue;
      const age = h.last - h.first;
      if (age < 1.0) continue;
      active.push({ hz: q.hz + (q.id % 7) * 9 - 27, mode: q.lsb ? 'lsb' : 'usb', snr: q.db, key: `v${q.id}`, confirmed: age >= 3.0, now: this.t - h.last <= 2.0 });
    }
    return { capLo: this.capLo, capHi: this.capHi, active, movable: this.movable, settleMs: 1500 };
  }
  /** The level the M1 probe reads at the dial (dB over the floor). */
  above(hz: number): number {
    let v = 0;
    for (const q of this.qsos) if (Math.abs(q.hz - hz) <= 1300 && talking(q, this.t)) v = Math.max(v, q.db);
    for (const s of this.steady) if (Math.abs(s.hz - hz) <= 1300) v = Math.max(v, s.db);
    return v;
  }
  ssbCarrier = 0; ssbErr = 0; probeSince = -1;
  step() {
    this.t += 0.1;
    for (const q of this.qsos) {
      if (q.hz < this.capLo || q.hz > this.capHi || !talking(q, this.t)) continue;
      const h = this.heard.get(q.id);
      if (!h || this.t - h.last > 8.0) this.heard.set(q.id, { first: this.t, last: this.t }); else h.last = this.t;
    }
    const hz = this.tunedTo?.frequency ?? 0;
    const a = this.above(hz);
    // ★★★ 12-21 the SSB probe: the voice's TRUE carrier (ssbCarrier); the estimator answers after 2 s of probing
    const pt = this.ctl.ssbProbeTarget();
    if (!pt) this.probeSince = -1; else if (this.probeSince < 0) this.probeSince = this.t;
    const ssbOffHz = pt && this.ssbCarrier && this.t - this.probeSince >= 2 && a >= 4 ? this.ssbCarrier - hz + this.ssbErr : undefined;
    const s: ScanSample = { snr: a, level: -110 + a, floor: -110, tunedHz: hz, ...(this.sq ? { sqOpen: a >= 4 } : {}),
                            ...(ssbOffHz !== undefined ? { ssbOffHz } : {}) };
    this.ctl.feed(s); this.ctl.tick();
  }
  run(sec: number) { const end = this.t + sec; while (this.t < end - 1e-9) this.step(); }
  // ★ the clock in SECONDS here; the engine's own constants are ms — scale
}
// The engine counts ms: give it a ms clock
class FakeMs extends FakeVibe { now() { return this.t * 1000; } }

const isVoiceAt = (f: FakeVibe, hz: number) => f.qsos.some((q) => Math.abs(q.hz - hz) <= 600);
const BAND40 = { loHz: 7_060_000, hiHz: 7_200_000, stepHz: 2500, mode: 'lsb' as SDRMode };
const BAND80 = { loHz: 3_600_000, hiHz: 3_800_000, stepHz: 2500, mode: 'lsb' as SDRMode };
const LOCK: ScanReach = { allowed: true, loHz: 0, hiHz: 30_000_000, key: 'rx888' };

/** One band, one seed, one mode: seconds from START until the first STOP on a real voice (∞ = not within `limit`), and
 *  how many stops landed on something that was not a voice. Every QSO is under way before the start (the band as you find
 *  it), so neither mode waits for a voice to begin. */
function landTime(band: typeof BAND40, nVoices: number, nSteady: number, seed: number, useList: boolean, limit = 120) {
  const R = rng(seed);
  const f = new FakeMs({ reach: LOCK, capLo: 0, capHi: 32_400_000 });
  f.list = useList;
  const ch = Math.floor((band.hiHz - band.loHz) / band.stepHz);
  for (let i = 0; i < nVoices; i++) {
    const hz = band.loHz + 3000 + Math.floor(R() * (ch - 2)) * band.stepHz + Math.floor(R() * 2000) - 1000;   // ★ inside the band
    f.qsos.push({ hz, db: 8 + R() * 20, lsb: R() > 0.1, t0: -60 * R(), over: 15 + R() * 30, gap: 1 + R() * 3, id: i + 1 });
  }
  for (let i = 0; i < nSteady; i++) f.steady.push({ hz: band.loHz + Math.floor(R() * ch) * band.stepHz, db: 15 });
  // warm the server's list: the band has been on the air (the skimmer runs whether or not anyone scans)
  for (let i = 0; i < 50; i++) f.step();
  const t0 = f.t;
  f.ctl.setSource('band'); f.ctl.setBand(band); f.ctl.start();
  let falseStops = 0, landed = Infinity, lastState = '';
  while (f.t - t0 < limit) {
    f.step();
    const st = f.ctl.state;
    if (st === 'STOPPED' && lastState !== 'STOPPED') {
      const hz = f.ctl.current!.frequency;
      if (isVoiceAt(f, hz)) { landed = f.t - t0; break; }
      falseStops++;
      f.ctl.skip();
    }
    lastState = st;
  }
  return { landed, falseStops, tunes: f.tunes.length };
}

console.log('── 1. find and land on a real voice: M2 (the live list) vs M1 (hop, settle, sample) ──');
for (const [name, band, voices, steady] of [['40 m, busy (15 voices, 3 carriers/data)', BAND40, 15, 3], ['80 m, quiet (1 voice, 2 carriers)', BAND80, 1, 2]] as const) {
  const m1: number[] = [], m2: number[] = []; let fs1 = 0, fs2 = 0, miss1 = 0, miss2 = 0;
  for (let s = 1; s <= 30; s++) {
    const a = landTime(band, voices, steady, s, false), b = landTime(band, voices, steady, s, true);
    if (Number.isFinite(a.landed)) m1.push(a.landed); else miss1++;
    if (Number.isFinite(b.landed)) m2.push(b.landed); else miss2++;
    fs1 += a.falseStops; fs2 += b.falseStops;
  }
  const med = (x: number[]) => { const y = [...x].sort((p, q) => p - q); return y.length ? y[Math.floor(y.length / 2)] : Infinity; };
  const p90 = (x: number[]) => { const y = [...x].sort((p, q) => p - q); return y.length ? y[Math.floor(y.length * 0.9)] : Infinity; };
  console.log(`   ${name}: M1 median ${med(m1).toFixed(1)} s, 90 % ${p90(m1).toFixed(1)} s, ${miss1} of 30 not within 120 s, ${fs1} false stops`);
  console.log(`   ${' '.repeat(name.length)}  M2 median ${med(m2).toFixed(1)} s, 90 % ${p90(m2).toFixed(1)} s, ${miss2} of 30 not within 120 s, ${fs2} false stops`);
  ok(`${name}: M2 lands on a voice within 2 s (median ${med(m2).toFixed(1)} s)`, med(m2) <= 2.0);
  ok(`${name}: M2 is faster than M1 (median)`, med(m2) < med(m1));
  ok(`${name}: M2 never stops on a carrier or data (${fs2})`, fs2 === 0);
  ok(`${name}: M2 never misses (${miss2})`, miss2 === 0);
}

console.log('── 3. a voice that ends: the stop leaves as it drops off the list ──');
{
  const f = new FakeMs({ reach: LOCK, capLo: 0, capHi: 32_400_000 });
  f.qsos.push({ hz: 7_120_000, db: 20, lsb: true, t0: 0, over: 12, gap: 600, id: 1 });   // one over, then silence
  f.qsos.push({ hz: 7_150_000, db: 20, lsb: true, t0: 20, over: 600, gap: 1, id: 2 });   // another station, later
  f.run(5);
  f.ctl.setSource('band'); f.ctl.setBand(BAND40); f.ctl.setConfig({ hangMs: 8000 }); f.ctl.start();
  f.run(3);
  ok('stopped on the first voice', f.ctl.state === 'STOPPED' && Math.abs(f.ctl.current!.frequency - 7_120_000) < 600);
  let left = -1;
  while (f.t < 40) { f.step(); if (left < 0 && (f.ctl.state !== 'STOPPED' || Math.abs(f.ctl.current!.frequency - 7_120_000) > 600)) left = f.t; }
  // the over ends at 12 s; the list drops it 2 s later; the stop leaves WATCH_GONE_MS after that — not the 8 s hang
  ok(`left ${(left - 12).toFixed(1)} s after the over ended (list 2 s + ${WATCH_GONE_MS / 1000} s; the hang was 8 s)`, left > 0 && left - 12 <= 2.0 + WATCH_GONE_MS / 1000 + 0.6);
  ok('…waited, then landed on the second voice when it came up', f.ctl.state === 'STOPPED' && Math.abs(f.ctl.current!.frequency - 7_150_000) < 600);
  console.log('── 4. the FOUND list fills from the live list ──');
  ok(`both voices are in FOUND (${f.ctl.found.length})`, f.ctl.found.length === 2);
}

console.log('── 2+4. only confirmed speech: a band of carriers and data never stops a watched scan ──');
{
  const f = new FakeMs({ reach: LOCK, capLo: 0, capHi: 32_400_000 });
  for (let i = 0; i < 10; i++) f.steady.push({ hz: 7_070_000 + i * 12_500, db: 25 });
  f.ctl.setSource('band'); f.ctl.setBand(BAND40); f.ctl.start();
  f.run(30);
  ok(`no stop in 30 s (state ${f.ctl.state}, ${f.tunes.length} tunes)`, f.ctl.state === 'WATCHING' && f.tunes.length === 0);
}

console.log('── 4b. ★★★ a band scan goes LOW TO HIGH and wraps; an ignored channel is never landed on again (Stuart 12-20, airband) ──');
{
  const f = new FakeMs({ reach: LOCK, capLo: 0, capHi: 32_400_000 });
  // four stations talking all the time, the strongest NOT the lowest — the old pick (strongest, least recent) zig-zagged
  for (const [i, hz, db] of [[1, 7_150_000, 30], [2, 7_090_000, 12], [3, 7_180_000, 25], [4, 7_120_000, 18]] as const)
    f.qsos.push({ hz, db, lsb: true, t0: 0, over: 600, gap: 1, id: i });
  f.run(5);
  f.ctl.setSource('band'); f.ctl.setBand(BAND40);
  f.ctl.setConfig({ untilStops: false, timeLimit: true, timeLimitMs: 5000 });
  f.ctl.start();
  const stops: number[] = [];
  let ignoredAt = -1;
  while (f.t < 70) {
    f.step();
    const c = f.ctl.current;
    if (f.ctl.state === 'STOPPED' && c && (!stops.length || Math.abs(stops[stops.length - 1] - c.frequency) > 600)) {
      stops.push(c.frequency);
      if (ignoredAt < 0 && Math.abs(c.frequency - 7_120_000) < 600) { ignoredAt = f.t; f.ctl.ignoreCurrent(); }
    }
  }
  const k = stops.map((x) => Math.round(x / 1e4));   // 10 kHz units: 709, 712, 715, 718
  const firstRound = k.slice(0, 4).join(',');
  ok(`the first round is in order, low to high (${k.join(' → ')})`, firstRound === '709,712,715,718' || firstRound === '709,715,718,709');
  const after = stops.slice(stops.findIndex((x) => Math.abs(x - 7_120_000) < 600) + 1);
  ok(`7120 was ignored and never stopped on again (${after.filter((x) => Math.abs(x - 7_120_000) < 600).length} times after)`,
     ignoredAt > 0 && after.every((x) => Math.abs(x - 7_120_000) >= 600));
  let ups = 0, wraps = 0;
  for (let i = 1; i < k.length; i++) (k[i] > k[i - 1] ? ups++ : wraps++);
  ok(`every move is up the band except the wrap at the top (${ups} up, ${wraps} wraps in ${k.length} stops)`, k.length >= 8 && wraps <= Math.ceil(k.length / 3));
  ok('after the top it starts again at the bottom', k.some((x, i) => i > 0 && k[i - 1] === 718 && x === 709));
}

console.log('── 4c. ★★ a cluster of WEAK voices that break up is stopped on, not passed by in its gaps (Stuart 12-21 00:18, 80 m) ──');
for (const recent of [8, 2]) {
  const f = new FakeMs({ reach: LOCK, capLo: 0, capHi: 32_400_000 });
  f.recentS = recent;
  f.qsos.push({ hz: 3_650_000, db: 30, lsb: true, t0: 0, over: 600, gap: 1, id: 1 });        // a strong one, always talking
  for (const [i, hz, t0] of [[2, 3_700_000, 0], [3, 3_703_000, 2.3], [4, 3_706_000, 4.6]] as const)
    f.qsos.push({ hz, db: 8, lsb: true, t0, over: 1.2, gap: 5.8, id: i });                    // weak: a word or two, then fading
  f.qsos.push({ hz: 3_760_000, db: 25, lsb: true, t0: 0, over: 600, gap: 1, id: 5 });
  f.run(12);
  f.ctl.setSource('band'); f.ctl.setBand(BAND80);
  f.ctl.setConfig({ untilStops: false, timeLimit: true, timeLimitMs: 4000 });
  f.ctl.start();
  const stops = new Set<number>();
  // ★ where it TUNED (a voice of the list): landing on a weak one in a gap waits out DELAY for it rather than showing STOPPED
  //   — and in ONE PASS up the band (Stuart saw them passed by; on a later pass luck finds them): up to the first wrap
  while (f.t < 100) f.step();
  let prev = -1;
  for (const t of f.tunes) { if (!t.watchKey) continue; const k = Math.round(t.frequency / 1e3); if (k < prev) break; stops.add(k); prev = k; }
  const weak = [3700, 3703, 3706].filter((k) => [...stops].some((x) => Math.abs(x - k) <= 1));
  if (recent === 8) ok(`all three weak voices stopped on in the first pass (${weak.join(', ')} of 3700, 3703, 3706; stops ${[...stops].sort().join(' ')})`, weak.length === 3);
  else { console.log(`   (before 12-21, "on" only: ${weak.length} of the 3 in the first pass)`); ok('…and the old rule ("on" only) missed some — the test can tell', weak.length < 3); }
}

console.log('── 4d. ★★★ the AUTO SQUELCH drives the hold: a stop stays while it is open, though the skimmer lost the voice (Stuart 12-21) ──');
for (const sq of [true, false]) {
  const f = new FakeMs({ reach: LOCK, capLo: 0, capHi: 32_400_000 });
  f.sq = sq;
  f.qsos.push({ hz: 3_700_000, db: 9, lsb: true, t0: 0, over: 600, gap: 1, id: 1 });
  f.run(6);
  f.ctl.setSource('band'); f.ctl.setBand(BAND80); f.ctl.setConfig({ untilStops: true, hangMs: 3000, timeLimit: false });
  f.ctl.start();
  f.run(6);
  const landed = f.ctl.state === 'STOPPED' && Math.abs((f.ctl.current?.frequency ?? 0) - 3_700_000) < 600;
  f.hidden.add(1);   // the skimmer loses it; it is still talking
  f.run(12);
  const still = f.ctl.state === 'STOPPED' && Math.abs((f.ctl.current?.frequency ?? 0) - 3_700_000) < 600;
  if (sq) ok(`auto squelch ON: landed, and still holding 12 s after the skimmer lost it (landed ${landed}, holding ${still})`, landed && still);
  else console.log(`   (auto squelch off: holding ${still} — the list alone decides)`);
}

console.log('── 4e. ★★★ FINE TUNE fine-tunes a stop without leaving it or counting as tuned away (Stuart 12-21) ──');
{
  const f = new FakeMs({ reach: LOCK, capLo: 0, capHi: 32_400_000 });
  f.qsos.push({ hz: 3_784_500, db: 20, lsb: true, t0: 0, over: 600, gap: 1, id: 1 });
  f.run(6);
  f.ctl.setSource('band'); f.ctl.setBand(BAND80); f.ctl.setConfig({ untilStops: true, hangMs: 3000, timeLimit: false });
  f.ctl.start(); f.run(6);
  const at = f.ctl.current?.frequency ?? 0;
  const d = f.ctl.config.fineStepHz;
  const moved = f.ctl.nudge(d) && f.ctl.nudge(d);
  f.run(5);
  ok(`FINE TUNE starts at 100 Hz (${d}); two presses → +200 Hz, still STOPPED on the same voice (${at} → ${f.ctl.current?.frequency}, ${f.ctl.state})`,
     d === 100 && moved && f.ctl.state === 'STOPPED' && f.ctl.current?.frequency === at + 200 && f.tunedTo?.frequency === at + 200);
}

console.log('── 4g. ★★★ a WEAK voice the skimmer hears is landed on — the squelch / level check never vetoes it (Stuart 12-21) ──');
for (const sq of [true, false]) {
  // Stuart: "still skipping past the weaker ones" with AUTO SQUELCH at +5 (lowered from +7). A 3 dB voice never opens it.
  const f = new FakeMs({ reach: LOCK, capLo: 0, capHi: 32_400_000 });
  f.sq = sq;
  f.qsos.push({ hz: 3_690_000, db: 3, lsb: true, t0: 0, over: 600, gap: 1, id: 1 });
  f.qsos.push({ hz: 3_780_000, db: 20, lsb: true, t0: 0, over: 600, gap: 1, id: 2 });
  f.run(6);
  f.ctl.setSource('band'); f.ctl.setBand(BAND80); f.ctl.setConfig({ untilStops: true, hangMs: 3000, timeLimit: false });
  f.ctl.start();
  f.run(6);
  ok(`auto squelch ${sq ? 'ON' : 'off'}: landed and STOPPED on the weak 3 dB voice first (low→high) (${f.ctl.state} ${f.ctl.current?.frequency})`,
     f.ctl.state === 'STOPPED' && Math.abs((f.ctl.current?.frequency ?? 0) - 3_690_000) < 600);
  f.run(8);
  ok(`…and held it while the skimmer keeps hearing it (${f.ctl.state} ${f.ctl.current?.frequency})`,
     f.ctl.state === 'STOPPED' && Math.abs((f.ctl.current?.frequency ?? 0) - 3_690_000) < 600);
}

console.log('── 4h. ★★★ the STEP does not narrow a voice stop: 500 Hz step on SSB still listens full width (Stuart 12-21) ──');
for (const step of [500, 2500]) {
  const f = new FakeMs({ reach: LOCK, capLo: 0, capHi: 32_400_000 });
  f.qsos.push({ hz: 3_700_000, db: 20, lsb: true, t0: 0, over: 600, gap: 1, id: 1 });
  f.run(6);
  f.ctl.setSource('band'); f.ctl.setBand({ ...BAND80, stepHz: step }); f.ctl.setConfig({ untilStops: true, hangMs: 3000, timeLimit: false });
  f.ctl.start(); f.run(6);
  const c = f.ctl.current;
  ok(`step ${step} Hz: stopped on the voice with ${c ? c.bwHigh - c.bwLow : 0} Hz of passband (≥ 2400)`,
     f.ctl.state === 'STOPPED' && !!c && c.bwHigh - c.bwLow >= 2400 && Math.abs(c.frequency - 3_700_000) < 600);
}

console.log('── 4i. ★★★ the skimmer flips a stopped voice USB → LSB: the stop follows, once, onto LSB (Stuart 12-21) ──');
{
  const f = new FakeMs({ reach: LOCK, capLo: 0, capHi: 32_400_000 });
  f.qsos.push({ hz: 3_700_000, db: 20, lsb: false, t0: 0, over: 600, gap: 1, id: 1 });   // first called USB (the thin edge signal)
  f.run(6);
  f.ctl.setSource('band'); f.ctl.setBand(BAND80); f.ctl.setConfig({ untilStops: true, hangMs: 3000, timeLimit: false });
  f.ctl.start(); f.run(4);
  const m0 = f.ctl.current?.mode;
  f.qsos[0].lsb = true;                       // the vote has changed its mind
  f.run(3);
  ok(`stopped as ${m0}, now ${f.ctl.current?.mode} with ${f.ctl.current ? f.ctl.current.bwHigh - f.ctl.current.bwLow : 0} Hz, still STOPPED, ${f.ctl.sbFlips} flip`,
     m0 === 'usb' && f.ctl.current?.mode === 'lsb' && f.ctl.state === 'STOPPED' && f.ctl.sbFlips === 1 && f.ctl.current.bwLow < -2000);
  f.qsos[0].lsb = false; f.run(1);
  ok('flapping straight back inside 4 s: not followed', f.ctl.current?.mode === 'lsb' && f.ctl.sbFlips === 1);
  f.run(5);
  ok('…but after 4 s it is', f.ctl.current?.mode === 'usb' && f.ctl.sbFlips === 2);
}

console.log('── 4f. ★★★ SSB SELF-CORRECTION: lands 500 Hz wrong → hears it, moves once onto the mark (Stuart 12-21) ──');
{
  // The skimmer puts this voice at 3784.5 (the mark the scanner lands on); its true carrier is 3784.0 (Stuart's 3621.5 case)
  const f = new FakeMs({ reach: LOCK, capLo: 0, capHi: 32_400_000 });
  f.qsos.push({ hz: 3_784_500, db: 20, lsb: true, t0: 0, over: 600, gap: 1, id: 1 });
  f.ssbCarrier = 3_784_000; f.ssbErr = 7;   // the estimator's own few Hz of scatter
  f.run(6);
  f.ctl.setSource('band'); f.ctl.setBand(BAND80); f.ctl.setConfig({ untilStops: true, hangMs: 3000, timeLimit: false });
  f.ctl.start(); f.run(3);
  const at = f.ctl.current?.frequency ?? 0;
  f.run(8);
  ok(`landed ${at}, corrected to ${f.ctl.current?.frequency} (the mark, not ${at + (3_784_000 - at) + 7}), once, still STOPPED`,
     at !== 3_784_000 && f.ctl.current?.frequency === 3_784_000 && f.ctl.ssbFixes === 1 && f.ctl.state === 'STOPPED');
  ok('done for this stop: the probe is off', f.ctl.ssbProbeTarget() === null);
}
{
  // On tune: left alone
  const f = new FakeMs({ reach: LOCK, capLo: 0, capHi: 32_400_000 });
  f.qsos.push({ hz: 3_784_500, db: 20, lsb: true, t0: 0, over: 600, gap: 1, id: 1 });
  f.ctl.setSource('band'); f.ctl.setBand(BAND80); f.ctl.setConfig({ untilStops: true, hangMs: 3000, timeLimit: false });
  f.run(6); f.ctl.start(); f.run(3);
  f.ssbCarrier = f.ctl.current?.frequency ?? 0; f.ssbErr = -30;
  const at = f.ctl.current?.frequency;
  f.run(8);
  ok(`on tune (30 Hz scatter): not moved (${at} → ${f.ctl.current?.frequency}, ${f.ctl.ssbFixes} fixes)`, f.ctl.current?.frequency === at && f.ctl.ssbFixes === 0);
}
{
  // The listener used FINE TUNE first: their ear wins
  const f = new FakeMs({ reach: LOCK, capLo: 0, capHi: 32_400_000 });
  f.qsos.push({ hz: 3_784_500, db: 20, lsb: true, t0: 0, over: 600, gap: 1, id: 1 });
  f.ssbCarrier = 3_784_000;
  f.ctl.setSource('band'); f.ctl.setBand(BAND80); f.ctl.setConfig({ untilStops: true, hangMs: 3000, timeLimit: false });
  f.run(6); f.ctl.start(); f.run(1.5);
  const at = f.ctl.current?.frequency ?? 0;
  f.ctl.nudge(100);
  f.run(8);
  ok(`after the listener's FINE TUNE: never self-corrected (${at} +100 → ${f.ctl.current?.frequency})`, f.ctl.current?.frequency === at + 100 && f.ctl.ssbFixes === 0);
}
{
  // ssbFixHz: the rule itself
  const cases: [number, number, number][] = [
    [3_621_500, +500, +500],   // Stuart's 3621.5 → 3622
    [3_622_000, -497, -500],   // read 497 → onto the mark
    [3_621_500, +340, +500],   // ★ the engine's short first answer on Stuart's clip (340) still lands on 3622
    [3_621_500, +445, +500],
    [3_622_000, -167, 0],      // ★ a false reading on his correctly tuned voice: snaps back onto the same mark — no move
    [3_622_000, +150, 0],      // inside the snap: stays on its mark
    [3_689_500, +277, +500],   // ★ the engine's first answer on the Air's 3690 voice from 3689.5 (12-21 capture) → 3690
    [3_622_000, +60, 0],       // under 80 Hz: leave it
    [3_622_000, +1500, 0],     // beyond the estimator's reach: never
    [3_737_170, -170, -170],   // Stuart's 3737.170 landing → 3737.0
  ];
  for (const [dial, off, want] of cases) ok(`ssbFixHz(${dial}, ${off}) = ${ssbFixHz(dial, off)} (want ${want})`, ssbFixHz(dial, off) === want);
}

console.log('── 5. a range wider than a narrow radio\'s capture: stepped a capture width at a time ──');
{
  const f = new FakeMs({ reach: LOCK, capLo: 7_000_000, capHi: 7_100_000, movable: true });
  f.qsos.push({ hz: 7_175_000, db: 20, lsb: true, t0: 0, over: 600, gap: 1, id: 1 });
  f.ctl.setSource('band'); f.ctl.setBand(BAND40); f.ctl.start();
  f.run(15);
  const steps = f.tunes.filter((t) => !t.watchKey).map((t) => t.frequency);
  ok(`stepped the capture (${steps.map((x) => (x / 1e3).toFixed(0)).join(', ')} kHz)`, steps.length >= 1);
  ok('found the voice in the next window and stopped there', f.ctl.state === 'STOPPED' && Math.abs(f.ctl.current!.frequency - 7_175_000) < 600);
}

console.log('── 6. the QSO hopper on the live list; a live ★ is snapped to ──');
{
  const f = new FakeMs({ reach: LOCK, capLo: 0, capHi: 32_400_000 });
  const tag = (id: string, hz: number, mode: SDRMode, star = false): ScanTag =>
    ({ id, frequency: hz, mode, bwLow: mode === 'lsb' ? -2700 : 50, bwHigh: mode === 'lsb' ? -50 : 2700, priority: star });
  f.qsos.push({ hz: 7_130_000, db: 20, lsb: true, t0: 0, over: 600, gap: 1, id: 1 });
  f.qsos.push({ hz: 4_724_000, db: 15, lsb: false, t0: 30, over: 20, gap: 600, id: 2 });   // ★ the EAM channel goes live at 30 s
  f.ctl.setSource('list');
  f.ctl.setTags([tag('a', 7_130_000, 'lsb'), tag('b', 14_200_000, 'usb'), tag('eam', 4_724_000, 'usb', true)]);
  f.run(5); f.ctl.start(); f.run(5);
  ok('the live tag is the stop; the quiet in-capture ones were never tuned', f.ctl.state === 'STOPPED' && f.ctl.current?.tagId === 'a'
     && !f.tunes.some((t) => t.frequency === 14_200_000));
  f.run(19);   // ★ to 29 s: the EAM goes live at 30
  const snapAt = f.t;
  let snapped = -1;
  let ls = '';
  while (f.t < snapAt + 10) { f.step(); const k = `${f.ctl.state}:${f.ctl.current?.tagId}:${f.watch()!.active.map(a=>a.key+(a.confirmed?'c':'f')).join('/')}`; if (process.env.DBG && k !== ls) { console.log(f.t.toFixed(1), k); ls = k; } if (snapped < 0 && f.ctl.current?.tagId === 'eam') snapped = f.t; }
  ok(`★ 4724 kHz snapped to ${(snapped - 30).toFixed(1)} s after it went live (FAST ≈ 1 s + settle/sample)`, snapped > 0 && snapped - 30 <= 2.5);
}

console.log('── 7. no list: M1 as before ──');
{
  const f = new FakeMs({ reach: LOCK, capLo: 0, capHi: 32_400_000 });
  f.list = false;
  f.ctl.setSource('band'); f.ctl.setBand(BAND40); f.ctl.start();
  f.run(5);
  ok(`M1 hops channel by channel (${f.tunes.length} tunes in 5 s)`, f.tunes.length >= 6 && f.ctl.coverage === 'probe');
}

console.log(`\ntest_scanner_watch: ${passes} passed, ${fails} failed`);
process.exit(fails ? 1 : 0);
