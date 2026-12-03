// ★★★ b101 THE EXPERIMENT STAYS SEPARATE — Stuart's hard rule (12-03): the DAB tight IF filter + gain climb live in their own
// files (vibe_agc_experimental.h, vibe_agc_experimental_impl.inc); the known-good VibeAGC, the modes' gain rules and DAB's
// path are untouched; the shim's only change to an existing code path is ONE guarded call per place, which returns false at
// once while the owner's switch is off (the default). The burst AGC (AIS / VDL2 / ADS-B / airband / FM) was retired 12-03.
//   1. none of OUR commits (those touching vibe_agc_experimental*, each against its parent) nor the working tree changes
//      VibeAGC's, ISM's, ADS-B's, AIS's, the datalink's or DAB's sources;
//   2. the shim's NET change (our additions less what we later took out) removes nothing of the base, and every line it
//      adds is a guard, the include, the readout / hwinfo / ownerOnly / control dispatch lines, or the setter;
//      and the modes' gain ticks (ADS-B, AIS, the datalink, ISM) are byte-identical to before the experiment;
//   3. each guard is OFF unless switched on: the switch defaults to false, each guard's first statement returns false
//      while it is off, and the readout tick writes no gain and no filter;
//   4. the config's default is today's (dabTightIf false), the retired keys are gone, and it is live.
import fs from 'node:fs';
import path from 'node:path';
import { spawnSync } from 'node:child_process';
import { fileURLToPath } from 'node:url';

const root = path.resolve(path.dirname(fileURLToPath(import.meta.url)), '..');
/* ★ WHICH CHANGES ARE OURS: every commit that touches the experiment's own files (no merges), each against its parent, plus
 *  whatever is not committed yet — so the check holds on any branch that merged it (b101-local30 …), whatever else the
 *  merge brought. EXP_COMMITS="sha sha" overrides the list. */
let pass = 0, fail = 0;
const ok = (c, what) => { c ? pass++ : fail++; console.log(`   ${c ? 'ok  ' : 'FAIL'} ${what}`); };
const git = (...a) => spawnSync('git', ['-C', root, ...a], { encoding: 'utf8', maxBuffer: 1 << 28 }).stdout || '';
const C = 'android/app/src/main/cpp/';
const ours = (process.env.EXP_COMMITS || git('log', '--no-merges', '--format=%H', '--', C + 'vibe_agc_experimental.h', C + 'vibe_agc_experimental_impl.inc')).split(/\s+/).filter(Boolean);
/** our diff of these paths: each of our commits against its parent, then the working tree against HEAD */
const ourDiff = (...paths) => ours.map((c) => git('diff', '-U0', c + '^', c, '--', ...paths)).join('\n') + '\n' + git('diff', '-U0', 'HEAD', '--', ...paths);

console.log(`── 1. the known-good sources: none of our ${ours.length} commits (nor the working tree) touches them ──`);
const keep = ['vibe_agc_rules.h', 'vibe_agc_record.h', 'vibe_ism_service.h', 'vibe_ism.h', 'vibe_adsb_service.h', 'vibe_ais_service.h',
  'vibe_avi_service.h', 'vibe_mode_gain.h', 'vibe_sat_gain.h', 'vibe_rsp_vibeagc.h',
  ...fs.readdirSync(path.join(root, C)).filter((f) => /^vibe_dab/.test(f))].filter((f) => fs.existsSync(path.join(root, C, f)));
const changed = keep.filter((f) => /^[-+][^-+]/m.test(ourDiff(C + f)));
ok(changed.length === 0, `${keep.length} files byte-identical (VibeAGC's rules + record, ISM's GainRule, ADS-B / AIS / datalink, every vibe_dab*)${changed.length ? ' — CHANGED: ' + changed.join(', ') : ''}`);

console.log('── 2. the shim: only the guard lines ──');
const diff = ourDiff(C + 'local_sdr_shim.cpp').split('\n');
// ★ a line one of OUR commits added and a later one moved or removed (ADS-B's guard, 12-03) is ours, not the base's
const addedByUs = new Set(diff.filter((l) => l.startsWith('+') && !l.startsWith('+++')).map((l) => l.slice(1)));
const removed = diff.filter((l) => l.startsWith('-') && !l.startsWith('---') && !addedByUs.has(l.slice(1)));
ok(removed.length === 0, `nothing of the base removed or rewritten (${removed.length})${removed.length ? '\n        ' + removed.slice(0, 5).join('\n        ') : ''}`);
// ★ the NET additions: what our commits added, less what a later one of ours took out (the retired burst AGC, 12-03)
const removedByUs = new Map();
for (const l of diff) if (l.startsWith('-') && !l.startsWith('---')) removedByUs.set(l.slice(1), (removedByUs.get(l.slice(1)) || 0) + 1);
const net = [];
for (const l of diff) {
  if (!l.startsWith('+') || l.startsWith('+++')) continue;
  const k = l.slice(1), n = removedByUs.get(k) || 0;
  if (n > 0) { removedByUs.set(k, n - 1); continue; }
  net.push(k);
}
const shim = fs.readFileSync(path.join(root, C, 'local_sdr_shim.cpp'), 'utf8');
const fnBody = (src, sig) => { const at = src.indexOf(sig); if (at < 0) return ''; const e = src.indexOf('\n    }\n', at); return src.slice(at, e); };
const topFnBody = (src, sig) => { const at = src.indexOf(sig); if (at < 0) return ''; return src.slice(at, src.indexOf('\n}\n', at)); };
const setterBody = topFnBody(shim, 'void LocalSdrShim::setDabTightIf(');
const allowLine = [
  /^\s*$/,
  /^#include "vibe_agc_experimental(\.h|_impl\.inc)"/,
  /^\s*\/\/ ★★ b101 (the )?EXPERIMENTAL/,
  /^\s*if \(p->expDabGain\(target\)\) return;   \/\/ ★★ b101 EXPERIMENTAL/,
  /^\s*if \(expDabIf\(\)\) return;   \/\/ ★★ b101 EXPERIMENTAL/,
  /^\s*if \(!stopping\.load\(\) && !restarting\.load\(\)\) expTick\(\);/,
  /^\s*j \+= expHwinfoJson\(\);/,
  /^\s*j \+= ownerOnlyJson\(sock\);   \/\/ ★★★ b101 WHICH controls/,
  /^\s*if \(expRtl\(\)\) k\.push_back\("agcExp"\);/,
  /^\s*if \(type == "agcexp"\) \{ if \(adminGate\("the experimental DAB AGC"\)\) expControl\(msg\); else sendHwInfo\(sock\); return; \}$/,
];
const bad = net.filter((l) => !allowLine.some((re) => re.test(l)) && !(setterBody && setterBody.includes(l)));
ok(bad.length === 0, `every line the experiment adds is a guard, the include, a readout / hwinfo / ownerOnly / control line or the setter${bad.length ? '\n        ' + bad.map((l) => l.trim().slice(0, 140)).join('\n        ') : ''}`);
ok(!!setterBody && !/setGain|queueHwGain|setTunerBandwidth|g_gainTarget|g_ovl/.test(setterBody), 'the setter LocalSdrShim::setDabTightIf stores the switch (and re-applies the filter choice) — no gain write');
const guards = (shim.match(/\bexp(AdsbGain|AisGain|Vdl2Gain|ListenGain|DabGain|DabIf)\(/g) || []).length;
ok(guards === 2, `two guarded calls (DAB's climb in VibeAGC, DAB's IF filter) — ${guards}`);
ok(!/expAdsbGain|expAisGain|expVdl2Gain|expListenGain|agcStyle|agcBurstListen/.test(shim), 'the burst AGC is gone from the shim (retired 12-03)');
ok(/if \(target < 0\) return;[^\n]*\n\s*if \(p->expDabGain\(target\)\) return;/.test(shim), 'VibeAGC: the DAB climb after its own early returns (manual, ADS-B / ISM, direct sampling, no ceiling)');
ok(/if \(expDabIf\(\)\) return;[^\n]*\n\s*if \(g_dabMode\.load\(std::memory_order_relaxed\)\) \{\n\s*\/\* ★★★ ONE CONSTANT, READ ONCE\./.test(shim), "DAB: just before the standard IF filter block, after the wide-rate one");
// ★★ the modes are back exactly as they were before the experiment (the burst guards are gone, not left inert)
{
  const oldest = ours[ours.length - 1];
  const before = oldest ? git('show', `${oldest}^:${C}local_sdr_shim.cpp`) : '';
  for (const [name, sig] of [['ADS-B', '    void adsbTick() {'], ['AIS', '    void aisTick() {'], ['the datalink (ACARS / VDL2)', '    void avTick() {'], ['ISM', '    void ismTick() {']]) {
    const a = fnBody(before, sig), b = fnBody(shim, sig);
    ok(!!a && a === b, `${name}: its gain tick is byte-identical to before the experiment (${oldest ? oldest.slice(0, 9) + '^' : '?'})`);
  }
}

console.log('── 3. the guards are OFF unless switched on ──');
const inc = fs.readFileSync(path.join(root, C, 'vibe_agc_experimental_impl.inc'), 'utf8');
ok(/static inline std::atomic<bool> expDabTight_\{false\};/.test(inc) && !/expBurst_|expListen_|expModeGain|BurstLoop/.test(inc), 'the switch starts false; nothing of the burst AGC is left');
const first = (fn) => { const at = inc.indexOf(`bool ${fn}(`); return at < 0 ? '' : inc.slice(inc.indexOf('{', at) + 1).trimStart().split('\n')[0]; };
ok(/^if \(!expDabTight_\.load\(std::memory_order_relaxed\)\) return false;/.test(first('expDabIf')), 'expDabIf: off → false before reading or touching anything');
ok(/^if \(!expDabTight_\.load\(std::memory_order_relaxed\) && !expDabOwn_\) return false;/.test(first('expDabGain')) && /bool expDabOwn_ = false;/.test(inc),
   'expDabGain (the DAB climb): off and not holding → false before reading or touching anything; it never holds at start');
{
  const at = inc.indexOf('bool expDabGain('), body = inc.slice(at, inc.indexOf('\n}\n', at));
  // ★ every gain write is after the switch-on test (`want`), and before the lock only the pre-lock trim writes (a hot
  //   converter stepped down, 12-03); DAB's own per-block memory is never touched
  const wantAt = body.indexOf('const bool want = expDabTight_.load(std::memory_order_relaxed)');
  const writes = [...body.matchAll(/expWriteGain\(/g)].map((m) => m.index);
  const preAt = body.indexOf('if (!expDabOwn_) {'), preEnd = body.indexOf('return expDab_.preHeld();');
  const preWrites = writes.filter((w) => w > preAt && w < preEnd).length;
  const seedAt = body.indexOf('if (blk != expDabGainBlk_) {'), seedEnd = body.indexOf('expDab_.hold(t);');
  const seedWrites = writes.filter((w) => w > seedAt && w < seedEnd).length;
  ok(wantAt > 0 && writes.length > 0 && writes.every((w) => w > wantAt) && preWrites === 1 && seedWrites === 1 && /pre-lock hot/.test(body)
     && !/dabGainMem\[|dabGainSave|dabGainLoad/.test(body),
     'expDabGain: every write follows the switch-on test; before the lock only the block\'s own starting gain and the pre-lock trim write; DAB\'s own per-block memory is never touched');
}
{
  const at = inc.indexOf('void expTick()'), body = inc.slice(at, inc.indexOf('\n}\n', at));
  const fast = body.match(/if \(expDabTight_\.load\(std::memory_order_relaxed\) && \(expDab_\.preHeld\(\) \|\| expDab_\.cooling\(\)[\s\S]*?expDabGain\(target\);\n\s*\}/);
  const rest = (fast ? body.replace(fast[0], '') : body).replace(/\/\*[\s\S]*?\*\//g, '').replace(/\/\/.*$/gm, '');
  ok(at > 0 && !!fast && !/setGain|queueHwGain|setTunerBandwidth|g_gainTarget\.store|g_ovl|expWriteGain|expDabGain/.test(rest),
     'the readout / A/B tick reads only — its one exception is the climb\'s own 0.5 s call while dabTightIf is on and the climb already holds the gain');
}

console.log('── 4. the default is today ──');
const cfgH = fs.readFileSync(path.join(root, 'vibeserver/vibeserver_config.h'), 'utf8');
ok((cfgH.match(/bool dabTightIf = false;/g) || []).length === 2 && !/agcStyle|agcBurstListen/.test(cfgH.replace(/\/\*[\s\S]*?\*\//g, '')),
   'Config and RadioConfig: dabTightIf false; the retired agcStyle / agcBurstListen fields are gone');
const live = fs.readFileSync(path.join(root, 'vibeserver/live_settings.h'), 'utf8');
ok(/to\.dabTightIf = from\.dabTightIf;/.test(live), 'it is LIVE (live_settings.h copyLiveRadio): no restart');

console.log(`test-agc-experimental-guard: ${pass} passed, ${fail} failed`);
process.exit(fail ? 1 : 0);
