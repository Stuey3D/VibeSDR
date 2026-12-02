#!/usr/bin/env node
// check-provenance — licence-provenance similarity checker. A REQUIRED PRE-RELEASE STEP (docs/v12/PROVENANCE.md).
//
// ★ WHY. VibeSDR is GPL-3 with an App Store §7 exception that covers ONLY code Stuart owns. On 2026-12-02 an audit
//   found code too close to GPL upstreams (NAVTEX/RTTY ← fldigi + ka9q_ubersdr, WEFAX, NR, RS41 PTU, HFDL PDU, ISM
//   evohome/Neptune ← rtl_433 …) — some written AFTER the "read for facts, never copy" rule, with headers saying
//   so. A header records intent, not the result. This script checks the result.
//
// ★ WHAT IT DOES.
//   1. Shallow-clones each upstream in scripts/provenance-upstreams.json at its pinned commit into
//      ~/.cache/vibesdr-provenance/repos (never into this repo) and caches its fingerprints there.
//   2. Tokenises our own source (git ls-files, minus vendored/generated) and every upstream with ONE cross-language
//      vocabulary (scripts/provenance-lexer.mjs): identifiers → I, strings → S, numbers keep their value, types,
//      casts, brackets and namespace prefixes dropped — so a Go → C++ or JS → Swift port still matches.
//   3. Three independent passes:
//      a. MOSS-style winnowed k-gram fingerprints → matched REGIONS (line ranges both sides). Fingerprints common to
//         many upstream projects or many of our files are boilerplate and ignored. Numeric-heavy regions are reported
//         separately as TABLES.
//      b. CONSTANT SETS: ≥ N rare numeric constants co-occurring within one ~40-line chunk on both sides.
//      c. VERBATIM STRINGS ≥ 20 chars that occur in at most two upstream projects.
//   4. scripts/provenance-allowlist.json removes standard tables/constants/strings and reviewed pairs (each with a
//      reason). What is left is ranked and written as markdown + JSON.
//   5. Exit 1 when any pair against a copyleft/unlicensed upstream meets a threshold (scripts/provenance-upstreams.json
//      → thresholds). --report-only always exits 0.
//
// USAGE
//   node --max-old-space-size=2048 scripts/check-provenance.mjs              # fetch if needed, scan, gate
//   node scripts/check-provenance.mjs --report-only --out /tmp/prov        # never fails
//   node scripts/check-provenance.mjs --only rtl_433 --ours android/app/src/main/cpp/vibe_ism
//   node scripts/check-provenance.mjs --update-pins                         # move every pin to the upstream's HEAD
//   node scripts/check-provenance.mjs --report-only --ours-root ~/.cache/vibesdr-provenance/repos/ka9q_ubersdr \
//        --ours audio_extensions/wefax --skip ka9q_ubersdr     # where did an UPSTREAM's file come from?
//   options: --jobs N (default 4) · --no-fetch · --skip a,b · --min-report N (code tokens) · --md-rows N · --regions N · --quiet
//
// Runs niced, ≤ 4 workers, ~1.5 GB peak. First run tokenises the upstreams (~10 min); later runs read the cache.

import fs from 'node:fs';
import os from 'node:os';
import path from 'node:path';
import v8 from 'node:v8';
import { execFileSync } from 'node:child_process';
import { Worker, isMainThread, parentPort, workerData } from 'node:worker_threads';
import { fileURLToPath } from 'node:url';
import { lex, normalise, winnow, langOf, isTrivialConst, canonNumber, isKeyString, paletteFromJson, paletteFromHex, paletteSimilarity, LEXER_VERSION } from './provenance-lexer.mjs';

const SELF = fileURLToPath(import.meta.url);

// ================================================================================================ worker
function tokeniseFile(abs, rel, k, w, minStr) {
  let src;
  try { src = fs.readFileSync(abs, 'utf8'); } catch { return null; }
  if (src.indexOf('\u0000') >= 0) return null;
  // minified / generated one-liners
  if (rel.toLowerCase().endsWith('.json')) {
    const pal = paletteFromJson(src);
    return pal ? { rel, nTok: 0, nLines: 0, hash: new Uint32Array(0), pos: new Uint32Array(0), line: new Uint32Array(0), eline: new Uint32Array(0), table: new Uint8Array(0), consts: [], strings: [], palettes: [[pal, 1]] } : null;
  }
  const nl = (src.match(/\n/g) || []).length + 1;
  if (src.length / nl > 400) return null;
  const lang = langOf(rel);
  const { toks, lines, consts, strings, nLines } = lex(src, lang);
  const { norm, nlines } = normalise(toks, lines);
  const fp = winnow(norm, nlines, k, w);
  const cs = []; for (const [v, ln] of consts) if (!isTrivialConst(v)) cs.push(v, ln);
  const ss = []; const pals = [];
  for (const [s, ln] of strings) {
    if (s.length >= minStr || isKeyString(s)) ss.push(s.length > 400 ? s.slice(0, 400) : s, ln);
    const p = paletteFromHex(s); if (p) pals.push([p, ln]);
  }
  return {
    palettes: pals,
    rel, nTok: norm.length, nLines,
    hash: Uint32Array.from(fp.hash), pos: Uint32Array.from(fp.pos), line: Uint32Array.from(fp.line),
    eline: Uint32Array.from(fp.eline), table: Uint8Array.from(fp.table), consts: cs, strings: ss,
  };
}

if (!isMainThread) {
  try { os.setPriority(19); } catch {}
  parentPort.on('message', (job) => {
    const out = [];
    for (const rel of job.files) {
      const r = tokeniseFile(path.join(job.base, rel), rel, job.k, job.w, job.minStr);
      if (r) out.push(r);
    }
    parentPort.postMessage({ id: job.id, out });
  });
}

// ================================================================================================ main
if (isMainThread) await main();

async function main() {
  const args = parseArgs(process.argv.slice(2));
  try { os.setPriority(10); } catch {}
  const ROOT = execFileSync('git', ['rev-parse', '--show-toplevel'], { cwd: path.dirname(SELF) }).toString().trim();
  const cfgPath = path.join(ROOT, 'scripts/provenance-upstreams.json');
  const cfg = JSON.parse(fs.readFileSync(cfgPath, 'utf8'));
  const allow = JSON.parse(fs.readFileSync(path.join(ROOT, 'scripts/provenance-allowlist.json'), 'utf8'));
  const M = cfg.matching; const K = M.k, W = M.w;
  const cacheDir = cfg.cacheDir.replace(/^~/, os.homedir());
  const repoDir = path.join(cacheDir, 'repos'), fpDir = path.join(cacheDir, 'fp');
  fs.mkdirSync(repoDir, { recursive: true }); fs.mkdirSync(fpDir, { recursive: true });
  const log = (...a) => { if (!args.quiet) console.error(...a); };
  const t0 = Date.now();
  const el = () => ((Date.now() - t0) / 1000).toFixed(0) + 's';

  let ups = cfg.upstreams;
  if (args.only) { const set = new Set(args.only.split(',')); ups = ups.filter((u) => set.has(u.name)); }
  if (args.skip) { const set = new Set(args.skip.split(',')); ups = ups.filter((u) => !set.has(u.name)); }

  // ---------------------------------------------------------------- fetch / pin
  if (args['update-pins']) {
    for (const u of cfg.upstreams) {
      if (args.only && !ups.includes(u)) continue;
      const dir = path.join(repoDir, u.name);
      ensureRepo(u, dir, null, log);
      u.rev = git(dir, ['rev-parse', 'HEAD']);
      log(`pin ${u.name} = ${u.rev}`);
    }
    writeConfig(cfgPath, cfg);
    log('pins written to', path.relative(ROOT, cfgPath));
    if (!args.scan) return;
  }
  for (const u of ups) {
    const dir = path.join(repoDir, u.name);
    if (!args['no-fetch']) ensureRepo(u, dir, u.rev, log);
    if (!fs.existsSync(dir)) { console.error(`!! upstream ${u.name} missing (run without --no-fetch)`); process.exit(2); }
    u._rev = git(dir, ['rev-parse', 'HEAD']);
    if (u.rev && u._rev !== u.rev) log(`!! ${u.name}: checkout ${u._rev.slice(0, 10)} is not the pin ${u.rev.slice(0, 10)}`);
  }

  // ---------------------------------------------------------------- worker pool
  const jobs = Math.max(1, Math.min(+args.jobs || 4, os.cpus().length - 2));
  const pool = makePool(jobs);
  const tokeniseAll = async (base, files) => {
    const batches = []; for (let i = 0; i < files.length; i += 40) batches.push(files.slice(i, i + 40));
    const res = await Promise.all(batches.map((b) => pool.run({ base, files: b, k: K, w: W, minStr: M.stringMinLength })));
    return res.flat();
  };

  // ---------------------------------------------------------------- our side
  // --ours-root DIR: audit ANOTHER tree (e.g. an upstream's own provenance) instead of this repo
  const OURS_ROOT = args['ours-root'] ? path.resolve(String(args['ours-root']).replace(/^~/, os.homedir())) : ROOT;
  const ours = args['ours-root'] ? listUpstream(OURS_ROOT, { include: args.ours ? args.ours.split(',') : undefined }, cfg.upstreamDefaults) : listOurs(ROOT, cfg.ours, args.ours);
  log(`[${el()}] tokenising ${ours.length} of our files`);
  const O = await tokeniseAll(OURS_ROOT, ours);
  const surfaces = args['ours-root'] ? O.map(() => ({ name: 'external', risk: 9 })) : classifySurfaces(ROOT, cfg, O.map((f) => f.rel));
  const oFiles = O.map((f, i) => ({ rel: f.rel, nTok: f.nTok, nLines: f.nLines, surface: surfaces[i] }));
  // our fingerprint index, sorted by hash
  let nO = 0; for (const f of O) nO += f.hash.length;
  const oH = new Uint32Array(nO), oF = new Uint32Array(nO), oP = new Uint32Array(nO), oL = new Uint32Array(nO), oE = new Uint32Array(nO), oT = new Uint8Array(nO);
  { let j = 0; O.forEach((f, fi) => { for (let i = 0; i < f.hash.length; i++, j++) { oH[j] = f.hash[i]; oF[j] = fi; oP[j] = f.pos[i]; oL[j] = f.line[i]; oE[j] = f.eline[i]; oT[j] = f.table[i]; } }); }
  const order = new Uint32Array(nO); for (let i = 0; i < nO; i++) order[i] = i;
  order.sort((a, b) => oH[a] - oH[b] || a - b);
  // unique hashes + their run in `order` + our-file df
  const uH = [], uStart = [], uDf = [];
  for (let i = 0; i < nO;) {
    const h = oH[order[i]]; let j = i; const fs_ = new Set();
    while (j < nO && oH[order[j]] === h) { fs_.add(oF[order[j]]); j++; }
    uH.push(h); uStart.push(i); uDf.push(fs_.size); i = j;
  }
  uStart.push(nO);
  const UH = Uint32Array.from(uH), UDF = Uint16Array.from(uDf.map((x) => Math.min(x, 65535)));
  const findU = (h) => { let lo = 0, hi = UH.length - 1; while (lo <= hi) { const m = (lo + hi) >> 1; const v = UH[m]; if (v === h) return m; if (v < h) lo = m + 1; else hi = m - 1; } return -1; };
  log(`[${el()}] ours: ${O.length} files, ${nO} fingerprints, ${UH.length} distinct`);

  // our constants + strings
  const allowConst = new Set(); for (const e of allow.constants || []) for (const v of e.values) { const c = canonNumber(String(v)); if (c) allowConst.add(c); }
  const allowStr = (allow.strings || []).map((e) => ({ re: new RegExp(e.match), reason: e.reason }));
  const oConstDf = new Map();          // const → our-file df
  const oConsts = O.map((f) => { const m = []; for (let i = 0; i < f.consts.length; i += 2) m.push([f.consts[i], f.consts[i + 1]]); return m; });
  oConsts.forEach((cs) => { for (const v of new Set(cs.map((x) => x[0]))) oConstDf.set(v, (oConstDf.get(v) || 0) + 1); });
  const oStrings = new Map();          // string → [[fileIdx, line]]
  O.forEach((f, fi) => { for (let i = 0; i < f.strings.length; i += 2) { const s = f.strings[i]; if (!(isKeyString(s) || (s.length >= M.stringMinLength && interestingString(s))) || allowStr.some((a) => a.re.test(s))) continue; if (!oStrings.has(s)) oStrings.set(s, []); oStrings.get(s).push([fi, f.strings[i + 1]]); } });
  const oPalettes = []; O.forEach((f, fi) => { for (const [p, ln] of f.palettes || []) oPalettes.push({ fi, ln, p }); });
  for (const f of O) { f.consts = null; f.strings = null; f.palettes = null; f.hash = f.pos = f.line = f.eline = f.table = null; }

  // ---------------------------------------------------------------- upstream caches
  const upFiles = [];                  // global upstream file table {u, rel, nTok}
  const caches = [];
  for (const u of ups) {
    const dir = path.join(repoDir, u.name);
    const cfile = path.join(fpDir, `${u.name}@${u._rev.slice(0, 12)}.k${K}w${W}.lex${LEXER_VERSION}.s${M.stringMinLength}.${hashCfg(u, cfg.upstreamDefaults)}.v8`);
    let C;
    if (fs.existsSync(cfile)) C = v8.deserialize(fs.readFileSync(cfile));
    else {
      const files = listUpstream(dir, u, cfg.upstreamDefaults);
      log(`[${el()}] tokenising ${u.name} (${files.length} files)`);
      const R = await tokeniseAll(dir, files);
      C = packCache(R);
      fs.writeFileSync(cfile + '.tmp', v8.serialize(C)); fs.renameSync(cfile + '.tmp', cfile);
    }
    caches.push({ u, cfile, base: upFiles.length, nFiles: C.files.length });
    for (const f of C.files) upFiles.push({ u, rel: f.rel, nTok: f.nTok });
  }
  pool.close();
  log(`[${el()}] ${upFiles.length} upstream files in ${ups.length} upstreams`);

  // ---------------------------------------------------------------- pass 1: document frequencies (only for things we have)
  const hFiles = new Uint32Array(UH.length), hProj = new Uint16Array(UH.length), hLastF = new Int32Array(UH.length).fill(-1), hLastP = new Int32Array(UH.length).fill(-1);
  const cDf = new Map();               // const → upstream file df
  const sHits = new Map();             // string → [[gFile, line]]
  const upPalettes = [];
  for (let ci = 0; ci < caches.length; ci++) {
    const cc = caches[ci]; const C = v8.deserialize(fs.readFileSync(cc.cfile));
    for (let i = 0; i < C.hash.length; i++) {
      const ui = findU(C.hash[i]); if (ui < 0) continue;
      const gf = cc.base + C.file[i];
      if (hLastF[ui] !== gf) { hLastF[ui] = gf; hFiles[ui]++; }
      if (hLastP[ui] !== ci) { hLastP[ui] = ci; hProj[ui]++; }
    }
    C.files.forEach((f, fi) => {
      for (const [p, ln] of f.palettes || []) upPalettes.push({ g: cc.base + fi, ln, p });
      for (const v of new Set(f.consts.filter((_, i) => i % 2 === 0))) if (oConstDf.has(v)) cDf.set(v, (cDf.get(v) || 0) + 1);
      for (let i = 0; i < f.strings.length; i += 2) { const s = f.strings[i]; if (oStrings.has(s)) { if (!sHits.has(s)) sHits.set(s, []); sHits.get(s).push([cc.base + fi, f.strings[i + 1]]); } }
    });
  }
  log(`[${el()}] pass 1 done`);
  const goodHash = (ui) => UDF[ui] <= M.maxOurFiles && hProj[ui] <= M.maxUpstreamProjects && hFiles[ui] <= M.maxUpstreamFiles;
  // round integers ≥ 1000 that are multiples of 5 (band edges, channel plans, sample rates, frequencies in Hz/kHz) are
  // plan facts, not expression; they never count towards a constant set
  const planLike = (v) => { const n = Number(v); return Number.isInteger(n) && Math.abs(n) >= 1000 && n % 5 === 0; };
  const rareConst = (v) => !allowConst.has(v) && !planLike(v) && (oConstDf.get(v) || 99) <= M.constMaxOurFiles && (cDf.get(v) || 0) <= M.constMaxUpstreamFiles && (cDf.get(v) || 0) > 0;

  // our const chunks
  const CL = M.constChunkLines, CS = M.constChunkStride;
  const chunkIds = (ln) => { const a = Math.floor((ln - 1) / CS); return a > 0 ? [a, a - 1] : [a]; };
  const chunkSets = (cs) => {       // Map chunk → Set(rare consts), skipping table-like chunks
    const all = new Map(), rare = new Map();
    for (const [v, ln] of cs) for (const c of chunkIds(ln)) { if (!all.has(c)) all.set(c, new Set()); all.get(c).add(v); if (rareConst(v)) { if (!rare.has(c)) rare.set(c, new Set()); rare.get(c).add(v); } }
    for (const [c, s] of all) if (s.size > M.constTableChunk) rare.delete(c);
    return rare;
  };
  const constPost = new Map();         // const → [[ourFile, chunk]]
  oConsts.forEach((cs, fi) => { for (const [c, set] of chunkSets(cs)) if (set.size >= M.constMinShared) for (const v of set) { if (!constPost.has(v)) constPost.set(v, []); constPost.get(v).push(fi, c); } });

  // ---------------------------------------------------------------- pass 2: matches
  const pairs = new Map();             // "o|g" → {o, g, m: [], consts: [], strings: []}
  const pairOf = (o, g) => { const key = o + '|' + g; let p = pairs.get(key); if (!p) { p = { o, g, m: [], consts: [], strings: [], keys: [], palettes: [] }; pairs.set(key, p); } return p; };
  const upAllow = (allow.upstreamFiles || []).map((e) => ({ u: e.upstream, re: toRe(e.path) }));
  const upSkipped = (g) => upAllow.some((a) => a.u === upFiles[g].u.name && a.re.test(upFiles[g].rel));
  for (let ci = 0; ci < caches.length; ci++) {
    const cc = caches[ci]; const C = v8.deserialize(fs.readFileSync(cc.cfile));
    for (let i = 0; i < C.hash.length; i++) {
      const ui = findU(C.hash[i]); if (ui < 0 || !goodHash(ui)) continue;
      const g = cc.base + C.file[i];
      if (upSkipped(g)) continue;
      for (let r = uStart[ui]; r < uStart[ui + 1]; r++) {
        const j = order[r];
        pairOf(oF[j], g).m.push([oP[j], oL[j], oE[j], C.pos[i], C.line[i], C.eline[i], oT[j] | C.table[i]]);
      }
    }
    // constant sets
    C.files.forEach((f, fi) => {
      const g = cc.base + fi; if (upSkipped(g)) return;
      const cs = []; for (let i = 0; i < f.consts.length; i += 2) cs.push([f.consts[i], f.consts[i + 1]]);
      const rare = chunkSets(cs);
      for (const [uc, set] of rare) {
        if (set.size < M.constMinShared) continue;
        const cnt = new Map();
        for (const v of set) { const post = constPost.get(v); if (!post) continue; for (let i = 0; i < post.length; i += 2) { const key = post[i] + ':' + post[i + 1]; if (!cnt.has(key)) cnt.set(key, []); cnt.get(key).push(v); } }
        for (const [key, vs] of cnt) if (vs.length >= M.constMinShared) {
          const [o, oc] = key.split(':').map(Number);
          pairOf(o, g).consts.push({ ourLines: [oc * CS + 1, oc * CS + CL], upLines: [uc * CS + 1, uc * CS + CL], values: vs.sort() });
        }
      }
    });
  }
  // strings: long verbatim strings in ≤ stringMaxUpstreamProjects projects; output keys only when RARE (≤ keyMaxUpstreamFiles
  // upstream files and ≤ keyMaxOurFiles of ours) — "temperature_C" is rtl_433's convention everywhere, "flame_status" is not
  for (const [s, hits] of sHits) {
    const key = isKeyString(s) && s.length < M.stringMinLength;
    const projs = new Set(hits.map((h) => upFiles[h[0]].u.name));
    if (projs.size > M.stringMaxUpstreamProjects) continue;
    if (key && (new Set(hits.map((h) => h[0])).size > M.keyMaxUpstreamFiles || new Set(oStrings.get(s).map((x) => x[0])).size > M.keyMaxOurFiles)) continue;
    for (const [o, ol] of oStrings.get(s)) for (const [g, ul] of hits) { if (!upSkipped(g)) (key ? pairOf(o, g).keys : pairOf(o, g).strings).push({ text: s, ourLine: ol, upLine: ul }); }
  }
  // palettes
  for (const op of oPalettes) for (const up of upPalettes) {
    const sim = paletteSimilarity(op.p, up.p);
    if (sim >= 0.8 && !upSkipped(up.g)) pairOf(op.fi, up.g).palettes.push({ ourLine: op.ln, upLine: up.ln, similarity: +sim.toFixed(2), entries: up.p.length });
  }
  log(`[${el()}] pass 2: ${pairs.size} candidate pairs`);

  // ---------------------------------------------------------------- score pairs
  const TH = cfg.thresholds;
  const allowPairs = (allow.pairs || []).map((e) => ({ ...e, oRe: toRe(e.ours), uRe: e.upstreamPath ? toRe(e.upstreamPath) : null }));
  // signatures: a region (code or table) of ours whose numbers include ALL the listed values is a published standard
  const allowSigs = (allow.signatures || []).map((e) => ({ ...e, oRe: toRe(e.ours || '/./'), vals: new Set(e.contains.map((v) => canonNumber(String(v)))) }));
  const sigOf = (rel, reg) => { reg.values ||= numbersIn(path.join(OURS_ROOT, rel), reg.oL1, reg.oL2); return allowSigs.find((a) => a.oRe.test(rel) && [...a.vals].every((v) => reg.values.has(v))); };
  const minReport = +args['min-report'] || 30;
  const results = [];
  for (const p of pairs.values()) {
    const of = oFiles[p.o], uf = upFiles[p.g];
    const r = scorePair(p, K, M.minRegion || 0);
    // code regions that are a published algorithm/standard (allowlist signatures) do not count
    if (allowSigs.length && r.codeRegions.length) {
      const keep = r.codeRegions.filter((reg) => !sigOf(of.rel, reg));
      if (keep.length !== r.codeRegions.length) { r.codeRegions = keep; r.codeTokens = keep.reduce((a, g) => a + g.tokens, 0); r.longest = keep.reduce((a, g) => Math.max(a, g.tokens), 0); }
    }
    // constant sets: merge overlapping chunk hits, keep the distinct value sets
    const cmap = new Map(); for (const c of p.consts) { const key = c.values.join(','); const prev = cmap.get(key); if (!prev) cmap.set(key, c); }
    let consts = [...cmap.values()].sort((a, b) => b.values.length - a.values.length);
    // drop const sets fully contained in a bigger one
    consts = consts.filter((c, i) => !consts.slice(0, i).some((d) => c.values.every((v) => d.values.includes(v))));
    const constShared = consts.length ? consts[0].values.length : 0;
    const strs = dedupeStrings(p.strings); const keys = dedupeStrings(p.keys); const pals = p.palettes;
    // tables allowlisted when they contain the listed signature values
    let tableTokens = 0; const tables = [];
    for (const reg of r.tableRegions) {
      const al = sigOf(of.rel, reg);
      if (al) { reg.allowed = al.reason; continue; }
      tableTokens += reg.tokens; tables.push(reg);
    }
    if (r.codeTokens < minReport && tableTokens < minReport && constShared < M.constMinShared && !strs.length && keys.length < 2 && !pals.length) continue;
    const pa = allowPairs.find((a) => a.oRe.test(of.rel) && (a.upstream === '*' || a.upstream === uf.u.name) && (!a.uRe || a.uRe.test(uf.rel)));
    const metrics = { codeTokens: r.codeTokens, longestRegion: r.longest, tableTokens, constShared, strings: strs.length, keys: keys.length, palettes: pals.length, ourFileTokens: of.nTok, coverage: +(r.codeTokens / Math.max(1, of.nTok)).toFixed(3) };
    const hitsTh = [];
    if (TH.codeTokens && metrics.codeTokens >= TH.codeTokens && metrics.longestRegion >= (TH.codeTokensMinLongest || 0)) hitsTh.push('code');
    if (TH.longestRegion && metrics.longestRegion >= TH.longestRegion) hitsTh.push('region');
    if (TH.tableTokens && metrics.tableTokens >= TH.tableTokens) hitsTh.push('table');
    if (TH.constShared && metrics.constShared >= TH.constShared) hitsTh.push('constants');
    if (TH.strings && metrics.strings >= TH.strings) hitsTh.push('strings');
    if (TH.keys && metrics.keys >= TH.keys) hitsTh.push('keys');
    if (TH.palettes && metrics.palettes >= TH.palettes) hitsTh.push('palette');
    const permissive = !!uf.u.permissive;
    const flagged = hitsTh.length > 0 && !pa && !permissive;
    results.push({
      ours: of.rel, surface: of.surface.name, risk: of.surface.risk, upstream: uf.u.name, upstreamFile: uf.rel, licence: uf.u.licence,
      permissive, flagged, why: hitsTh, allowlisted: pa ? pa.reason : null,
      score: +(metrics.codeTokens + metrics.longestRegion + 0.5 * metrics.tableTokens + 25 * Math.max(0, constShared - 2) + 30 * metrics.strings + 15 * Math.max(0, metrics.keys - 1) + 300 * metrics.palettes).toFixed(0),
      metrics, regions: r.codeRegions.slice(0, +args.regions || 12).map(fmtRegion), tables: tables.slice(0, +args.regions || 6).map(fmtRegion), constants: consts.slice(0, +args.regions || 8), strings: strs.slice(0, 10), keys: keys.slice(0, +args.regions || 20), palettes: pals.slice(0, 4),
    });
  }
  results.sort((a, b) => (b.flagged - a.flagged) || (b.flagged && a.flagged ? a.risk - b.risk : 0) || b.score - a.score);
  log(`[${el()}] ${results.length} pairs reported, ${results.filter((r) => r.flagged).length} flagged`);

  // ---------------------------------------------------------------- write report
  const out = args.out || path.join(ROOT, 'docs/v12/PROVENANCE-SCAN');
  const meta = {
    generated: new Date().toISOString(), commit: git(ROOT, ['rev-parse', 'HEAD']), lexer: LEXER_VERSION, matching: M, thresholds: TH,
    ours: O.length, upstreams: ups.map((u) => ({ name: u.name, url: u.url, rev: u._rev, licence: u.licence, permissive: !!u.permissive })),
    seconds: Math.round((Date.now() - t0) / 1000),
  };
  fs.mkdirSync(path.dirname(out), { recursive: true });
  fs.writeFileSync(out + '.json', JSON.stringify({ meta, results }, null, 1) + '\n');
  fs.writeFileSync(out + '.md', renderMd(meta, results, args));
  log(`[${el()}] wrote ${path.relative(ROOT, out)}.md/.json`);
  const nFlag = results.filter((r) => r.flagged).length;
  if (nFlag) {
    console.error(`\n✗ provenance: ${nFlag} flagged pair(s) — see ${path.relative(ROOT, out)}.md`);
    for (const r of results.filter((x) => x.flagged).slice(0, 25)) console.error(`  ${r.surface.padEnd(10)} ${r.ours}  ↔  ${r.upstream}:${r.upstreamFile}  [${r.why.join(',')}] score ${r.score}`);
    if (!args['report-only']) process.exit(1);
  } else console.error('✓ provenance: no flagged pairs');
}

// ================================================================================================ helpers
function parseArgs(a) {
  const o = {};
  for (let i = 0; i < a.length; i++) {
    const m = /^--([^=]+)(?:=(.*))?$/.exec(a[i]); if (!m) continue;
    if (m[2] !== undefined) o[m[1]] = m[2];
    else if (a[i + 1] && !a[i + 1].startsWith('--') && ['only', 'skip', 'ours', 'ours-root', 'out', 'jobs', 'min-report', 'md-rows', 'regions'].includes(m[1])) o[m[1]] = a[++i];
    else o[m[1]] = true;
  }
  return o;
}
function git(dir, a) { return execFileSync('git', ['-C', dir, ...a], { stdio: ['ignore', 'pipe', 'pipe'] }).toString().trim(); }
function toRe(s) { if (s instanceof RegExp) return s; const m = /^\/(.*)\/([a-z]*)$/.exec(s); if (m) return new RegExp(m[1], m[2]); return { test: (x) => x === s || x.startsWith(s) }; }
function writeConfig(p, cfg) {
  const { upstreams, ...rest } = cfg;
  let s = JSON.stringify(rest, null, 2);
  s = s.slice(0, -2) + ',\n  "upstreams": [\n' + upstreams.map((u) => '    ' + JSON.stringify(u)).join(',\n') + '\n  ]\n}\n';
  fs.writeFileSync(p, s);
}

function ensureRepo(u, dir, rev, log) {
  const run = (a, cwd) => execFileSync('nice', ['-n', '10', 'git', ...a], { cwd, stdio: ['ignore', 'pipe', 'pipe'] });
  if (!fs.existsSync(path.join(dir, '.git'))) {
    log(`clone ${u.name} ${u.url}`);
    fs.mkdirSync(dir, { recursive: true });
    run(['init', '-q'], dir); run(['remote', 'add', 'origin', u.url], dir);
  }
  let head = ''; try { head = git(dir, ['rev-parse', 'HEAD']); } catch {}
  if (rev && head === rev) return;
  if (rev) {
    try { run(['fetch', '-q', '--depth', '1', 'origin', rev], dir); run(['checkout', '-q', '--force', 'FETCH_HEAD'], dir); return; }
    catch { log(`  ${u.name}: server will not serve ${rev.slice(0, 10)} by SHA; fetching ${u.ref}`); }
  }
  run(['fetch', '-q', '--depth', '1', 'origin', u.ref], dir); run(['checkout', '-q', '--force', 'FETCH_HEAD'], dir);
}

function listOurs(ROOT, oc, filter) {
  const files = execFileSync('git', ['ls-files', '-z'], { cwd: ROOT, maxBuffer: 1 << 28 }).toString().split('\0').filter(Boolean);
  const ex = oc.exclude.map(toRe);
  const fl = filter ? filter.split(',') : null;
  return files.filter((f) => oc.extensions.some((e) => f.endsWith(e)) && !ex.some((r) => r.test(f)) && (!fl || fl.some((p) => f.startsWith(p)))
    && (() => { try { return fs.statSync(path.join(ROOT, f)).size <= oc.maxFileBytes; } catch { return false; } })()
    && !(/\.(js|mjs|cjs)$/.test(f) && isGenerated(path.join(ROOT, f))));
}

// a generated JS BUNDLE says so in its first lines; its TypeScript source is scanned instead. (Generated C/C++
// tables are still scanned: a table's provenance is its data, and the data may have come from an upstream.)
function isGenerated(abs) {
  try { const fd = fs.openSync(abs, 'r'); const b = Buffer.alloc(400); fs.readSync(fd, b, 0, 400, 0); fs.closeSync(fd);
    return /\b(GENERATED by|AUTO-?GENERATED|@generated|DO NOT EDIT)\b/i.test(b.toString('utf8')); } catch { return false; }
}
function listUpstream(dir, u, defs) {
  const exts = u.extensions || defs.extensions; const ex = [...defs.exclude, ...(u.exclude || [])].map(toRe);
  const inc = u.include; const max = u.maxFileBytes || defs.maxFileBytes;
  const out = [];
  const walk = (d, rel) => {
    for (const e of fs.readdirSync(d, { withFileTypes: true })) {
      if (e.name === '.git') continue;
      const r = rel ? rel + '/' + e.name : e.name;
      if (e.isDirectory()) { if (!ex.some((x) => x.test(r + '/'))) walk(path.join(d, e.name), r); continue; }
      if (!e.isFile() || !exts.some((x) => e.name.toLowerCase().endsWith(x))) continue;
      if (inc && !inc.some((p) => r.startsWith(p))) continue;
      if (ex.some((x) => x.test(r))) continue;
      if (fs.statSync(path.join(d, e.name)).size > max) continue;
      out.push(r);
    }
  };
  walk(dir, '');
  return out;
}

function packCache(R) {
  let n = 0; for (const f of R) n += f.hash.length;
  const C = { files: [], hash: new Uint32Array(n), file: new Uint32Array(n), pos: new Uint32Array(n), line: new Uint32Array(n), eline: new Uint32Array(n), table: new Uint8Array(n) };
  let j = 0;
  R.forEach((f, fi) => {
    C.files.push({ rel: f.rel, nTok: f.nTok, consts: f.consts, strings: f.strings, palettes: f.palettes || [] });
    C.hash.set(f.hash, j); C.pos.set(f.pos, j); C.line.set(f.line, j); C.eline.set(f.eline, j); C.table.set(f.table, j); C.file.fill(fi, j, j + f.hash.length);
    j += f.hash.length;
  });
  return C;
}

function makePool(n) {
  const ws = []; const queue = []; const waiting = new Map(); let id = 0;
  const free = [];
  const pump = () => { while (free.length && queue.length) { const w = free.pop(); const job = queue.shift(); w._job = job.id; w.postMessage(job); } };
  for (let i = 0; i < n; i++) {
    const w = new Worker(SELF, { resourceLimits: { maxOldGenerationSizeMb: 512 } });
    w.on('message', (m) => { const cb = waiting.get(m.id); waiting.delete(m.id); free.push(w); cb(m.out); pump(); });
    w.on('error', (e) => { console.error('worker error', e); process.exit(3); });
    ws.push(w); free.push(w);
  }
  return {
    run: (job) => new Promise((res) => { job.id = ++id; waiting.set(job.id, res); queue.push(job); pump(); }),
    close: () => { for (const w of ws) w.terminate(); },
  };
}

// iOS static-lib closure: the translation units build_ios.sh compiles, plus every header they #include "…"
function iosLibSet(ROOT, cfg) {
  const L = cfg.iosLib; const set = new Set();
  const script = fs.readFileSync(path.join(ROOT, L.buildScript), 'utf8');
  const cpp = L.cppRoot; const tus = [];
  for (const m of script.matchAll(/(?:cxx|cc)\s+"\$CPP\/([^"$]+)"/g)) tus.push(path.join(cpp, m[1]));
  for (const m of script.matchAll(/for d in ([^;]+); do cxx "\$CPP\/decoders\/\$d\.cpp"/g)) for (const d of m[1].trim().split(/\s+/)) tus.push(path.join(cpp, 'decoders', d + '.cpp'));
  for (const m of script.matchAll(/for f in "\$CPP"\/([^ ]+)\/\*\.cpp/g)) { const d = path.join(ROOT, cpp, m[1]); for (const f of fs.readdirSync(d)) if (f.endsWith('.cpp')) tus.push(path.join(cpp, m[1], f)); }
  for (const l of fs.readFileSync(path.join(ROOT, L.vibedspSources), 'utf8').split('\n')) if (/^[^\s#]+\.cpp$/.test(l.trim())) tus.push(path.join(path.dirname(L.vibedspSources), l.trim()));
  const stack = tus.filter((t) => fs.existsSync(path.join(ROOT, t)));
  while (stack.length) {
    const f = stack.pop(); if (set.has(f)) continue; set.add(f);
    let src = ''; try { src = fs.readFileSync(path.join(ROOT, f), 'utf8'); } catch { continue; }
    for (const m of src.matchAll(/^\s*#\s*include\s+"([^"]+)"/gm)) {
      const cands = [path.join(path.dirname(f), m[1]), ...L.includeDirs.map((d) => path.join(d, m[1]))];
      const hit = cands.map((c) => path.normalize(c)).find((c) => fs.existsSync(path.join(ROOT, c)));
      if (hit && !set.has(hit)) stack.push(hit);
    }
  }
  return set;
}
function classifySurfaces(ROOT, cfg, rels) {
  const ios = iosLibSet(ROOT, cfg);
  const S = cfg.ours.surfaces;
  return rels.map((r) => {
    for (const s of S) {
      if (s.iosLibClosure) { if (ios.has(r)) return s; continue; }
      if (s.prefixes.some((p) => r === p || r.startsWith(p))) return s;
    }
    return S[S.length - 1];
  });
}

var _srcCache;
function numbersIn(abs, l1, l2) {
  _srcCache ||= new Map();
  if (!_srcCache.has(abs)) { if (_srcCache.size > 64) _srcCache.clear(); _srcCache.set(abs, fs.readFileSync(abs, 'utf8').split('\n')); }
  const set = new Set();
  for (const ln of _srcCache.get(abs).slice(l1 - 1, l2)) for (const m of ln.matchAll(/\b(0[xX][0-9a-fA-F]+|\d+\.?\d*(?:[eE][+-]?\d+)?)[uUlLfF]*\b/g)) { const c = canonNumber(m[1]); if (c) set.add(c); }
  return set;
}
function hashCfg(u, d) {
  const j = JSON.stringify([u.include, u.exclude, u.extensions, d.extensions, d.exclude, d.maxFileBytes]);
  let h = 0x811c9dc5; for (let i = 0; i < j.length; i++) { h ^= j.charCodeAt(i); h = Math.imul(h, 0x01000193); }
  return (h >>> 0).toString(16);
}
function interestingString(s) {
  if (/^\s*https?:\/\//.test(s)) return false;
  const alnum = (s.match(/[A-Za-z0-9]/g) || []).length;
  if (alnum < s.length * 0.5) return false;
  if (!/[A-Za-z]{3}/.test(s)) return false;
  return true;
}
function dedupeStrings(a) { const seen = new Set(); const o = []; for (const s of a) { if (seen.has(s.text)) continue; seen.add(s.text); o.push(s); } return o; }

// Merge matched fingerprints into regions on OUR side; separate code and table regions.
function scorePair(p, K, minRegion) {
  const ms = p.m.sort((a, b) => a[0] - b[0] || a[3] - b[3]);
  const regions = [];
  let cur = null;
  for (const m of ms) {
    const [op, ol, oe, up, ul, ue, tb] = m;
    if (cur && op <= cur.oEnd + K && tb === cur.table) {
      cur.oEnd = Math.max(cur.oEnd, op + K); cur.oL2 = Math.max(cur.oL2, oe); cur.n++;
      cur.ups.push([up, ul, ue]);
    } else {
      if (cur) regions.push(cur);
      cur = { table: tb, oStart: op, oEnd: op + K, oL1: ol, oL2: oe, n: 1, ups: [[up, ul, ue]] };
    }
  }
  if (cur) regions.push(cur);
  const codeRegions = [], tableRegions = [];
  let codeTokens = 0, longest = 0;
  // union length of [start, start+K) intervals
  const cover = (starts) => { starts.sort((a, b) => a - b); let n = 0, end = -1; for (const st of starts) { const e = st + K; if (st >= end) n += K; else if (e > end) n += e - end; end = Math.max(end, e); } return n; };
  const upCodeStarts = [];
  for (const r of regions) {
    // tokens = the SMALLER of the two sides' coverage: repetitive code of ours (a 40-case switch) hitting the same
    // two upstream lines again and again is two lines of similarity, not forty
    r.tokens = Math.min(r.oEnd - r.oStart, cover(r.ups.map((u) => u[0])));
    // upstream side: the densest cluster of upstream lines
    r.ups.sort((a, b) => a[1] - b[1]);
    let best = null, c = null;
    for (const [up, ul, ue] of r.ups) {
      if (c && ul <= c.l2 + 40) { c.l2 = Math.max(c.l2, ue); c.n++; } else { c = { l1: ul, l2: ue, n: 1 }; if (!best || c.n > best.n) best = c; }
      if (c.n > best.n) best = c;
    }
    r.up = best; r.upCoherence = +(best.n / r.ups.length).toFixed(2);
    // a region counts only with ≥ 2 fingerprints that agree on the upstream side
    if (r.n < 2 || best.n < 2) continue;
    if (r.table) { r.values = new Set(); tableRegions.push(r); }
    else if (r.tokens >= minRegion) { codeRegions.push(r); codeTokens += r.tokens; longest = Math.max(longest, r.tokens); for (const u of r.ups) upCodeStarts.push(u[0]); }
  }
  codeTokens = Math.min(codeTokens, cover(upCodeStarts));
  codeRegions.sort((a, b) => b.tokens - a.tokens); tableRegions.sort((a, b) => b.tokens - a.tokens);
  return { codeTokens, longest, codeRegions, tableRegions };
}
function fmtRegion(r) { return { ourLines: [r.oL1, r.oL2], upLines: [r.up.l1, r.up.l2], tokens: r.tokens, fingerprints: r.n, coherence: r.upCoherence }; }

function renderMd(meta, results, args) {
  const L = [];
  L.push('# Provenance scan (generated)', '');
  L.push(`Generated ${meta.generated} by \`scripts/check-provenance.mjs\` at ${meta.commit.slice(0, 10)} — ${meta.ours} of our files against ${meta.upstreams.length} upstreams in ${meta.seconds}s.`);
  L.push('Read docs/v12/PROVENANCE.md for what the numbers mean. **A score is a lead, not a verdict** — read both sides before calling a pair a copy.', '');
  L.push(`Thresholds: ${Object.entries(meta.thresholds).filter(([k]) => k[0] !== '_').map(([k, v]) => `${k} ≥ ${v}`).join(' · ')} (any one flags).`, '');
  const flagged = results.filter((r) => r.flagged);
  L.push(`## Flagged: ${flagged.length}`, '');
  const row = (r) => `| ${r.flagged ? '**✗**' : r.allowlisted ? 'allow' : r.permissive ? 'perm.' : ''} | ${r.surface} | \`${r.ours}\` | ${r.upstream}: \`${r.upstreamFile}\` | ${r.licence} | ${r.metrics.codeTokens} | ${r.metrics.longestRegion} | ${r.metrics.tableTokens} | ${r.metrics.constShared} | ${r.metrics.strings} | ${r.metrics.keys} | ${r.metrics.palettes} | ${r.score} |`;
  const head = ['| | surface | ours | upstream | licence | code tok | longest | table tok | consts | strings | keys | palette | score |', '|---|---|---|---|---|---|---|---|---|---|---|---|---|'];
  L.push(...head, ...flagged.map(row), '');
  L.push('## Detail of flagged pairs', '');
  for (const r of flagged) L.push(...detail(r));
  const rest = results.filter((r) => !r.flagged).slice(0, +args['md-rows'] || 250);
  L.push(`## Below threshold, allowlisted or permissive (top ${rest.length} of ${results.length - flagged.length} by score)`, '', ...head, ...rest.map(row), '');
  L.push('## Upstreams', '', '| name | licence | commit |', '|---|---|---|', ...meta.upstreams.map((u) => `| [${u.name}](${u.url}) | ${u.licence}${u.permissive ? ' (permissive: report only)' : ''} | \`${u.rev.slice(0, 12)}\` |`), '');
  return L.join('\n');
}
function detail(r) {
  const L = [`### \`${r.ours}\` ↔ ${r.upstream} \`${r.upstreamFile}\``, '', `${r.surface} · ${r.licence} · flagged by: ${r.why.join(', ')} · coverage ${(r.metrics.coverage * 100).toFixed(1)} % of our file`, ''];
  for (const g of r.regions) L.push(`- code: ours L${g.ourLines[0]}–${g.ourLines[1]} ↔ upstream L${g.upLines[0]}–${g.upLines[1]} (${g.tokens} tokens, ${g.fingerprints} fp, coherence ${g.coherence})`);
  for (const g of r.tables) L.push(`- table: ours L${g.ourLines[0]}–${g.ourLines[1]} ↔ upstream L${g.upLines[0]}–${g.upLines[1]} (${g.tokens} tokens)`);
  for (const c of r.constants) L.push(`- constants (${c.values.length}): ours L${c.ourLines[0]}–${c.ourLines[1]} ↔ upstream L${c.upLines[0]}–${c.upLines[1]}: ${c.values.join(', ')}`);
  for (const s of r.strings) L.push(`- string: ours L${s.ourLine} ↔ upstream L${s.upLine}: \`${s.text.slice(0, 100).replace(/`/g, "'")}\``);
  if (r.keys.length) L.push(`- output keys (${r.keys.length}): ${r.keys.map((k) => `\`${k.text}\` (L${k.ourLine}↔L${k.upLine})`).join(', ')}`);
  for (const p of r.palettes) L.push(`- palette: ours L${p.ourLine} ↔ upstream L${p.upLine}: ${Math.round(p.similarity * 100)} % of ${p.entries} entries equal (±2)`);
  L.push('');
  return L;
}
