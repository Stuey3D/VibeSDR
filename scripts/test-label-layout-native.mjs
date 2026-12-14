#!/usr/bin/env node
/**
 * THE NATIVE LABEL LAYOUT === THE JS ONE (spectrum/label_layout.h vs src/utils/knownSignals.ts labelLayout).
 * Random crowded scenes — thousands of stations at full span, ties, emoji, trailing spaces, labels already ending "…",
 * ISM channels with alts (and an empty alts), blocked boxes — laid out by both; every box must match exactly
 * (signal, x, lx, w, row, lines).
 *   node --no-warnings scripts/test-label-layout-native.mjs [scenes]
 */
import { execFileSync } from 'node:child_process';
import { mkdtempSync, writeFileSync } from 'node:fs';
import { tmpdir } from 'node:os';
import path from 'node:path';
import { fileURLToPath } from 'node:url';
import { labelLayout, estimateLabelWidth } from '../src/utils/knownSignals.ts';

const root = path.dirname(path.dirname(fileURLToPath(import.meta.url)));
const dir = mkdtempSync(path.join(tmpdir(), 'vibe-label-'));
const bin = path.join(dir, 'test_label_layout');
execFileSync('clang++', ['-std=c++20', '-O2', '-o', bin, path.join(root, 'android/app/src/main/cpp/spectrum/test_label_layout.cpp')]);

const N = Number(process.argv[2]) || 1500;
let seed = 12345;
const rnd = () => (seed = (seed * 1103515245 + 12345) % 2147483648) / 2147483648;
const pick = (a) => a[Math.floor(rnd() * a.length)];
const NAMES = ['BBC World Service', 'Radio Romania Int', 'CHU', 'VOA', 'R Marti', 'WWV', 'Deutsche Welle', 'KBS World',
  'RTTY wx DDH47', 'Radio Caroline', 'China Radio Int', 'Ràdio Exterior', 'NHK 🎌 World', 'Trailing  ', 'Already…', 'ab',
  'Long name with many many words in it', 'R Free Asia', '中国国际广播电台', 'Ελληνική', '  spaced  out  '];
const hex = (s) => (s ? Buffer.from(s, 'utf8').toString('hex') : '-');

let lines = [];
const expected = [];
for (let k = 0; k < N; k++) {
  const crowd = rnd();
  const n = crowd < 0.2 ? Math.floor(rnd() * 20) : crowd < 0.7 ? 50 + Math.floor(rnd() * 600) : 1000 + Math.floor(rnd() * 5000);
  const full = 32.4e6;
  const span = rnd() < 0.4 ? full : rnd() < 0.5 ? full * rnd() : 5e3 + rnd() * 2e5;
  const lo = rnd() * (full - span);
  const ismScene = rnd() < 0.15;
  const list = [];
  for (let i = 0; i < n; i++) {
    const hz = rnd() < 0.1 && list.length ? list[list.length - 1].hz : Math.floor(lo - span * 0.1 + rnd() * span * 1.2);
    const s = { hz, label: pick(NAMES) + (rnd() < 0.3 ? ' ' + i : ''), prio: Math.floor(rnd() * 8), src: 'eibi', dec: '', dialHz: hz, mode: 'am' };
    if (ismScene && rnd() < 0.7) { s.ism = { net: 'x', bw: 1, heard: false }; s.alts = rnd() < 0.1 ? [] : ['MC ' + (hz / 1e3).toFixed(3), (hz / 1e3).toFixed(3)].slice(0, 1 + Math.floor(rnd() * 2)); }
    list.push(s);
  }
  list.sort((a, b) => a.hz - b.hz);
  const width = 300 + Math.floor(rnd() * 2400);
  const dial = rnd() < 0.05 ? NaN : lo + rnd() * span;
  const rows = 1 + Math.floor(rnd() * 4);
  const gap = pick([4, 6]);
  const max = pick([12, 20, Math.floor(width / 30)]);
  const fs = pick([9, 10]), px = 3, kk = pick([0.6, 0.62]);
  const blocked = [];
  if (rnd() < 0.7) { blocked.push({ row: 0, x0: 0, x1: 30 }, { row: 1, x0: 0, x1: 30 }); }
  if (rnd() < 0.5) { const l = rnd() * width; blocked.push({ row: Math.floor(rnd() * 4), x0: l, x1: l + 96 }); }
  const measure = (t) => estimateLabelWidth(t, fs, px, kk);
  // ★ a quarter of the scenes skip a few signals (tunedStation.ts step 3): JS lays out the FILTERED list
  const skip = rnd() < 0.25 && list.length ? Array.from(new Set(Array.from({ length: 1 + Math.floor(rnd() * 5) }, () => Math.floor(rnd() * list.length)))) : [];
  const kept = skip.length ? list.filter((_, i) => !skip.includes(i)) : list;
  const out = labelLayout(kept, lo, span, width, measure, dial, blocked, 3, rows, gap, max);
  expected.push(out.map((p) => [list.indexOf(p.sig), p.x, p.lx, p.w, p.row, p.lines ? p.lines[0] : null]));
  lines.push(`SCENE ${lo} ${span} ${width} ${Number.isFinite(dial) ? dial : 'nan'} ${rows} ${gap} ${max} ${fs} ${px} ${kk} ${blocked.length}`);
  for (const b of blocked) lines.push(`${b.row} ${b.x0} ${b.x1}`);
  lines.push(String(list.length));
  for (const s of list) lines.push(`${s.hz} ${s.prio} ${s.ism ? 1 : 0} ${s.alts ? 1 : 0} ${s.alts ? s.alts.length : 0} ${hex(s.label)}${s.alts ? ' ' + s.alts.map(hex).join(' ') : ''}`.trimEnd());
  lines.push(`${skip.length}${skip.length ? ' ' + skip.join(' ') : ''}`);
}
const input = path.join(dir, 'scenes.txt');
writeFileSync(input, lines.join('\n') + '\n');
const got = execFileSync(bin, { input: lines.join('\n') + '\n', maxBuffer: 1 << 30 }).toString().trim().split('\n');

let at = 0, bad = 0, boxes = 0;
for (let k = 0; k < N; k++) {
  const cnt = Number(got[at++]);
  const exp = expected[k];
  let same = cnt === exp.length;
  for (let i = 0; i < cnt; i++) {
    const f = got[at++].split(' ');
    const e = exp[i];
    if (!e) { same = false; continue; }
    const line = f[6] === '-' ? null : Buffer.from(f[6], 'hex').toString('utf8');
    const ok = Number(f[0]) === e[0] && Number(f[1]) === e[1] && Number(f[2]) === e[2] && Number(f[3]) === e[3]
      && Number(f[4]) === e[4] && (Number(f[5]) === 1 ? line : null) === e[5];
    if (!ok) same = false;
  }
  boxes += exp.length;
  if (!same) { bad++; if (bad <= 3) console.log(`  ✗ scene ${k}: JS ${JSON.stringify(exp.slice(0, 4))} vs native ${got.slice(at - cnt, at - cnt + 4).join(' | ')}`); }
}
console.log(`${bad ? '✗' : '✓'} native label layout: ${N - bad}/${N} scenes identical (${boxes} boxes)`);
process.exit(bad ? 1 : 0);
