#!/usr/bin/env node
// provenance-ism-sweep — per-DEVICE view of the ISM decoders against rtl_433 (companion to check-provenance.mjs).
//
// check-provenance reports per FILE; an ISM header holds 5–15 device decoders, and rtl_433's leaks were per device
// (evohome, Neptune R900, the gate-remote PWM table). This splits every vibe_ism_*.h into units — one per
// `namespace X {` and one per row of a make/model timing table — and gathers, for each unit:
//   · code regions from a check-provenance JSON run (--json, an --only rtl_433 --regions 400 run of the ISM files),
//   · rtl_433 output keys and verbatim strings in the unit,
//   · TIMING SETS: rtl_433's r_device {short_width, long_width, reset_limit, gap_limit, sync_width, tolerance} and
//     conf/*.conf flex decoders (s= l= r= g= y= t=) whose values ALL appear in the unit. Pulse widths are protocol
//     facts; rtl_433's reset/gap/tolerance choices are its own — a unit carrying those too is a table copy.
// Output: a markdown table (device unit → evidence → provisional verdict) on stdout, JSON with --out.
// A provisional verdict is a lead: CLOSE/PARTLY units must be read on both sides before the verdict is final.
//
// usage: node scripts/provenance-ism-sweep.mjs --json scan.json [--rtl433 ~/.cache/vibesdr-provenance/repos/rtl_433] [--out x.json]
import fs from 'node:fs'; import os from 'node:os'; import path from 'node:path';
import { execFileSync } from 'node:child_process';
const args = Object.fromEntries(process.argv.slice(2).reduce((a, x, i, all) => { if (x.startsWith('--')) a.push([x.slice(2), all[i + 1] && !all[i + 1].startsWith('--') ? all[i + 1] : true]); return a; }, []));
const ROOT = execFileSync('git', ['rev-parse', '--show-toplevel']).toString().trim();
const RTL = (args.rtl433 || path.join(os.homedir(), '.cache/vibesdr-provenance/repos/rtl_433')).replace(/^~/, os.homedir());
const CPP = path.join(ROOT, 'android/app/src/main/cpp');
const scan = args.json ? JSON.parse(fs.readFileSync(args.json, 'utf8')).results : [];

// ---- units
const units = [];
for (const f of fs.readdirSync(CPP).filter((f) => /^vibe_ism_.*\.h$|^vibe_wmbus\.h$/.test(f)).sort()) {
  const L = fs.readFileSync(path.join(CPP, f), 'utf8').split('\n');
  const starts = [];
  L.forEach((ln, i) => { const m = /^namespace\s+([A-Za-z_0-9]+)\s*\{/.exec(ln); if (m && m[1] !== 'vibeism' && m[1] !== 'vibe') starts.push([m[1], i + 1]); });
  starts.forEach(([ns, s], k) => {
    let e = k + 1 < starts.length ? starts[k + 1][1] - 1 : L.length;
    for (let i = s; i < e; i++) if (new RegExp(`^\\}\\s*//\\s*namespace\\s+${ns}\\b`).test(L[i - 1])) { e = i; break; }
    const head = (i) => { let h = i; while (h > s + 1 && /^\s*\/\//.test(L[h - 2])) h--; return h; };
    // one unit per device decoder function (`inline bool name(const Burst& …)`) when the namespace holds several;
    // the namespace's own `decode` dispatcher and helpers stay with the namespace
    const fns = [];
    for (let i = s; i <= e; i++) { const m = /^inline bool (\w+)\(const Burst&/.exec(L[i - 1] || ''); if (m && m[1] !== 'decode') fns.push([m[1], i]); }
    if (fns.length >= 2) {
      fns.forEach(([fn, i], j) => {
        const h = head(i); const end = j + 1 < fns.length ? head(fns[j + 1][1]) - 1 : e;
        units.push({ file: f, unit: `${ns}::${fn}`, l1: h, l2: end, text: L.slice(h - 1, end).join('\n') });
      });
    } else {
      const h = head(s);
      units.push({ file: f, unit: ns, l1: h, l2: e, text: L.slice(h - 1, e).join('\n') });
    }
    // table rows: {"Make", "model", numbers…}
    for (let i = s; i <= e; i++) {
      const m = /^\s*\{\s*"([^"]+)",\s*"([^"]+)",([^}]*)\}/.exec(L[i - 1] || '');
      if (m && /\d/.test(m[3])) units.push({ file: f, unit: `${ns}: ${m[1]} ${m[2]}`, l1: i, l2: i, text: L[i - 1], row: true });
    }
  });
}

// ---- rtl_433 timing sets
const num = (s) => { const v = Number(s); return Number.isFinite(v) ? v : null; };
const timing = [];
const devDir = path.join(RTL, 'src/devices');
for (const f of fs.readdirSync(devDir).filter((f) => f.endsWith('.c'))) {
  const src = fs.readFileSync(path.join(devDir, f), 'utf8');
  for (const m of src.matchAll(/r_device\s+const\s+(\w+)\s*=\s*\{([\s\S]*?)\n\};/g)) {
    const body = m[2]; const g = (k) => { const x = new RegExp(`\\.${k}\\s*=\\s*([0-9.]+)`).exec(body); return x ? num(x[1]) : null; };
    const name = (/\.name\s*=\s*"([^"]+)"/.exec(body) || [])[1] || m[1];
    timing.push({ src: `src/devices/${f}`, name, widths: [g('short_width'), g('long_width'), g('sync_width')].filter((v) => v && v > 50), limits: [g('reset_limit'), g('gap_limit'), g('tolerance')].filter((v) => v && v > 0) });
  }
}
for (const f of fs.readdirSync(path.join(RTL, 'conf')).filter((f) => f.endsWith('.conf'))) {
  const src = fs.readFileSync(path.join(RTL, 'conf', f), 'utf8');
  for (const m of src.matchAll(/decoder\s*\{([\s\S]*?)\}/g)) {
    const kv = {}; for (const x of m[1].matchAll(/(?:^|[\s,])([a-z]+)\s*=\s*([^,\n]+)/g)) kv[x[1]] = x[2].trim();
    const k = (a, b) => num(kv[a] ?? kv[b]);
    timing.push({ src: `conf/${f}`, name: kv.name || kv.n || f, widths: [k('s', 'short'), k('l', 'long'), k('y', 'sync')].filter((v) => v && v > 50), limits: [k('r', 'reset'), k('g', 'gap'), k('t', 'tolerance')].filter((v) => v && v > 0) });
  }
}
const STOP = new Set(['sensor', 'sensors', 'temperature', 'humidity', 'remote', 'remotes', 'weather', 'station', 'thermometer', 'wireless', 'with', 'from', 'this', 'that', 'bits', 'byte', 'bytes', 'pulse', 'pulses', 'frame', 'gate', 'meter', 'power', 'rain', 'gauge', 'wind', 'reading', 'burst', 'const', 'inline', 'return', 'decode', 'model', 'make', 'kind', 'none', 'only', 'each', 'same', 'type', 'data', 'code', 'sync', 'check', 'button', 'device', 'devices', 'pool', 'probe', 'contact', 'smoke', 'alarm', 'motion', 'door', 'window', 'switch', 'light', 'tpms', 'tyre', 'tire', 'car', 'key', 'keyfob', 'monitor', 'thermostat', 'sends', 'sent', 'every', 'seconds', 'checksum', 'nibble', 'nibbles', 'channel', 'battery', 'after', 'before', 'than', 'then', 'they', 'when', 'which', 'there', 'also', 'more', 'most', 'some', 'like', 'over', 'into', 'just', 'here', 'what', 'have', 'been', 'were', 'will', 'would', 'could', 'should']);
const numsIn = (t) => new Set([...t.matchAll(/(?<![\w.])(\d+(?:\.\d+)?)(?![\w.])/g)].map((m) => Number(m[1])));

// ---- evidence per unit
const rows = [];
for (const u of units) {
  const rel = 'android/app/src/main/cpp/' + u.file;
  const ev = { regions: [], keys: new Set(), strings: new Set(), consts: [], timing: [] };
  for (const r of scan.filter((x) => x.ours === rel && x.upstream === 'rtl_433')) {
    for (const g of r.regions) if (g.ourLines[1] >= u.l1 && g.ourLines[0] <= u.l2) ev.regions.push({ up: r.upstreamFile, tokens: g.tokens, ours: g.ourLines, upLines: g.upLines });
    for (const k of r.keys || []) if (k.ourLine >= u.l1 && k.ourLine <= u.l2) ev.keys.add(`${k.text} (${path.basename(r.upstreamFile)})`);
    for (const s of r.strings || []) if (s.ourLine >= u.l1 && s.ourLine <= u.l2) ev.strings.add(`${s.text.slice(0, 60)} (${path.basename(r.upstreamFile)})`);
    for (const c of r.constants || []) if (c.ourLines[1] >= u.l1 && c.ourLines[0] <= u.l2) ev.consts.push({ up: r.upstreamFile, values: c.values });
  }
  const ns = numsIn(u.text);
  // only rtl_433 decoders of the SAME device family (a make/model word in common) — the same widths on an unrelated
  // device are a coincidence of round numbers
  const words = (t) => new Set((t.toLowerCase().match(/[a-z][a-z0-9]{3,}/g) || []).filter((w) => !STOP.has(w)));
  const uw = words((u.text.split('\n').filter((l) => /^\s*\/\/|"/.test(l)).join(' ')) + ' ' + u.unit);
  for (const t of timing) {
    if (t.widths.length < 2) continue;
    if (!t.widths.every((v) => ns.has(v))) continue;
    const tw = words(t.name + ' ' + path.basename(t.src, path.extname(t.src)));
    if (![...tw].some((w) => uw.has(w))) continue;
    const lim = t.limits.filter((v) => ns.has(v) && v >= 100);
    ev.timing.push({ src: t.src, name: t.name, widths: t.widths, limits: lim });
  }
  const longest = ev.regions.reduce((a, g) => Math.max(a, g.tokens), 0);
  const code = ev.regions.reduce((a, g) => a + g.tokens, 0);
  const tableCopy = ev.timing.some((t) => t.limits.length >= 2);
  let verdict = 'CLEAN';
  if (longest >= 60 || tableCopy) verdict = 'CLOSE?';
  else if (longest >= 30 || ev.keys.size >= 3 || ev.strings.size >= 2 || ev.timing.some((t) => t.limits.length >= 1) || ev.consts.length) verdict = 'PARTLY?';
  rows.push({ file: u.file, unit: u.unit, lines: [u.l1, u.l2], row: !!u.row, verdict, longest, code, keys: [...ev.keys], strings: [...ev.strings], consts: ev.consts, timing: ev.timing, regions: ev.regions.sort((a, b) => b.tokens - a.tokens).slice(0, 5) });
}
if (args.out) fs.writeFileSync(args.out, JSON.stringify(rows, null, 1));
const md = ['| file | device unit | lines | provisional | evidence |', '|---|---|---|---|---|'];
for (const r of rows) {
  const e = [];
  if (r.longest) e.push(`code ${r.code} tok (longest ${r.longest}) ↔ ${[...new Set(r.regions.map((g) => path.basename(g.up)))].join(', ')}`);
  if (r.keys.length) e.push(`keys: ${r.keys.slice(0, 6).join(', ')}`);
  if (r.strings.length) e.push(`strings: ${r.strings.slice(0, 3).join(' · ')}`);
  for (const t of r.timing.slice(0, 3)) e.push(`timing = ${t.src} "${t.name}" widths ${t.widths.join('/')}${t.limits.length ? ` + limits ${t.limits.join('/')}` : ''}`);
  for (const c of r.consts.slice(0, 2)) e.push(`consts ${c.values.join(',')} ↔ ${path.basename(c.up)}`);
  md.push(`| ${r.file} | ${r.unit} | ${r.lines[0]}–${r.lines[1]} | ${r.verdict} | ${e.join('; ') || '—'} |`);
}
console.log(md.join('\n'));
