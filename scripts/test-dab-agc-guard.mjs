// ★★★ b101 THE RTL DAB AGC — WHERE IT RUNS, AND THAT NOTHING ELSE CHANGED (Stuart 12-03 22:12: "make it the new DAB standard").
// The DAB AGC (vibe_dab_agc.h, vibe_dab_agc_impl.inc) is the standard on an RTL whose tuner can narrow its IF filter
// (R820T / R828D). Every other radio and tuner — an E4000 / FC0012 / FC0013 / FC2580, or librtlsdr refusing a bandwidth; an
// RSP, Airspy, HackRF, RX888, USRP — must run the previous DAB path byte for byte. This proves it from the source:
//   1. none of OUR commits (those touching the AGC's own files, each against its parent) nor the working tree changes
//      VibeAGC's rules, ISM's, ADS-B's, AIS's, the datalink's or DAB's receiver / service sources;
//   2. the shim's NET change removes only the known lines, each rewritten with the SAME code behind a capability test
//      (`!dabStdCapable()`, or `if (dabStdCapable()) {…} else` before it, or a wait that is false unless the AGC runs), and
//      every line it adds is a hook, the include, the capability flag or the scan / DX wiring; the modes' gain ticks are
//      byte-identical to before the experiment;
//   3. every hook is OFF where the radio cannot narrow its filter: its first statement returns false on !dabStdCapable(),
//      the flags the scan reads are set only by the AGC, and the readout tick writes nothing;
//   4. the retired switches are gone (dabTightIf, agcStyle, agcBurstListen read and dropped; no EXP AGC, no ownerOnly key).
import fs from 'node:fs';
import path from 'node:path';
import { spawnSync } from 'node:child_process';
import { fileURLToPath } from 'node:url';

const root = path.resolve(path.dirname(fileURLToPath(import.meta.url)), '..');
let pass = 0, fail = 0;
const ok = (c, what) => { c ? pass++ : fail++; console.log(`   ${c ? 'ok  ' : 'FAIL'} ${what}`); };
const git = (...a) => spawnSync('git', ['-C', root, ...a], { encoding: 'utf8', maxBuffer: 1 << 28 }).stdout || '';
const C = 'android/app/src/main/cpp/';
/* ★ OUR commits: every non-merge commit touching the AGC's own files (old and new names), each against its parent, plus the
 *  working tree — so the check holds on any branch that merged it, whatever else the merge brought. EXP_COMMITS overrides. */
const ownFiles = [C + 'vibe_dab_agc.h', C + 'vibe_dab_agc_impl.inc', C + 'vibe_agc_experimental.h', C + 'vibe_agc_experimental_impl.inc'];
const ours = (process.env.EXP_COMMITS || git('log', '--no-merges', '--format=%H', '--', ...ownFiles)).split(/\s+/).filter(Boolean);
const ourDiff = (...paths) => ours.map((c) => git('diff', '-U0', c + '^', c, '--', ...paths)).join('\n') + '\n' + git('diff', '-U0', 'HEAD', '--', ...paths);
const strip = (src) => src.replace(/\/\*[\s\S]*?\*\//g, '').replace(/\/\/.*$/gm, '');

console.log(`── 1. the known-good sources: none of our ${ours.length} commits (nor the working tree) touches them ──`);
const keep = ['vibe_agc_rules.h', 'vibe_agc_record.h', 'vibe_ism_service.h', 'vibe_ism.h', 'vibe_adsb_service.h', 'vibe_ais_service.h',
  'vibe_avi_service.h', 'vibe_mode_gain.h', 'vibe_sat_gain.h', 'vibe_rsp_vibeagc.h',
  ...fs.readdirSync(path.join(root, C)).filter((f) => /^vibe_dab/.test(f) && !/^vibe_dab_agc/.test(f))].filter((f) => fs.existsSync(path.join(root, C, f)));
const changed = keep.filter((f) => /^[-+][^-+]/m.test(ourDiff(C + f)));
ok(changed.length === 0, `${keep.length} files byte-identical (VibeAGC's rules + record, ISM, ADS-B / AIS / datalink, DAB's receiver and service)${changed.length ? ' — CHANGED: ' + changed.join(', ') : ''}`);

console.log('── 2. the shim: the hooks, and the previous path\'s lines kept behind a capability test ──');
const diff = ourDiff(C + 'local_sdr_shim.cpp').split('\n');
// ★ net: our additions less what a later commit of ours took out (and the same for removals)
const addCount = new Map(), remCount = new Map();
for (const l of diff) {
  if (l.startsWith('+') && !l.startsWith('+++')) addCount.set(l.slice(1), (addCount.get(l.slice(1)) || 0) + 1);
  if (l.startsWith('-') && !l.startsWith('---')) remCount.set(l.slice(1), (remCount.get(l.slice(1)) || 0) + 1);
}
const netAdd = [], netRem = [];
for (const [k, n] of addCount) { const m = n - (remCount.get(k) || 0); for (let i = 0; i < m; i++) netAdd.push(k); }
for (const [k, n] of remCount) { const m = n - (addCount.get(k) || 0); for (let i = 0; i < m; i++) netRem.push(k); }
// ★ the previous path's lines this rewrites — each one's code survives verbatim behind the capability test (checked below)
const rewritten = [
  /^\s*if \(learned >= 0\) dabSeedGain\(this, learned, Impl::nowSecs\(\)\);$/,
  /^\s*if \(!remembered && g_vibeAgcRtlOn\.load\(std::memory_order_relaxed\)\)$/,
  /^\s*if \(complete && labelled && fibAt >= 0 && !g_dab\.ensembleLabel\(\)\.empty\(\)\) break;$/,
  /^\s*if \(labelled && fibAt >= 0 && t - lastChange > kDxQuietS && t > 6\.0\) break;$/,
  /^\s*\|\| pendingTunerBw >= 0; \}\);$/,   // ★★ 12-12 the writer's wake, + `|| pendingVga` (§5)
];
const badRem = netRem.filter((l) => l.trim() && !rewritten.some((re) => re.test(l)));
ok(badRem.length === 0, `the previous path loses nothing but the ${rewritten.length} rewritten lines${badRem.length ? '\n        ' + badRem.slice(0, 6).map((l) => l.trim().slice(0, 140)).join('\n        ') : ''}`);
const allowAdd = [
  /^\s*$/, /^\s*\/\/ /, /^\s*\/?\*/, /^\s*\*\//,
  /^#include "vibe_dab_agc\.h"/, /^#include "vibe_dab_agc_impl\.inc"/,
  /^\s*if \(p->dabStdGain\(target\)\) return;/, /^\s*if \(dabStdIf\(\)\) return;/,
  /^\s*if \(!stopping\.load\(\) && !restarting\.load\(\)\) dabStdTick\(\);/,
  /^static std::atomic<bool>\s+g_rtlTunerBwFailed\{false\};$/,
  /^\s*if \(bw > 0\) g_rtlTunerBwFailed\.store\(rc != 0, std::memory_order_relaxed\);/,
  /^\s*if \(learned >= 0 && !dabStdCapable\(\)\) dabSeedGain\(this, learned, Impl::nowSecs\(\)\);$/,
  /^\s*if \(dabStdCapable\(\)\) \{$/, /^\s*const double ws = nowSecs\(\);$/,
  /^\s*while \(dabStdBlk_\.load\(\) != int\(idx\) && nowSecs\(\) - ws < 1\.0\) std::this_thread::sleep_for\(std::chrono::milliseconds\(20\)\);$/,
  /^\s*\} else if \(!remembered && g_vibeAgcRtlOn\.load\(std::memory_order_relaxed\)\)$/,
  /^\s*if \(!remembered && g_vibeAgcRtlOn\.load\(std::memory_order_relaxed\) && !dabStdCapable\(\)\)$/,
  /^\s*const bool climbWait = vibedabagc::dabDxWaitForClimb\(dx, dabStdBusy_\.load\(\), q\.merDb, t, maxBlockS\);$/,
  /^\s*if \(complete && labelled && fibAt >= 0 && !g_dab\.ensembleLabel\(\)\.empty\(\) && !climbWait\) break;$/,
  /^\s*if \(labelled && fibAt >= 0 && t - lastChange > kDxQuietS && t > 6\.0 && !climbWait\) break;$/,
];
/* ★★ 12-12 §5 THE VGA BELOW 0 dB (Stuart 12-12: "if we can reduce the overload then that would be good"): its code sits between
 *  VGA-BEGIN / VGA-END markers in the shim and is checked in §5 below; outside them only the writer's three lines. */
const shimSrc = fs.readFileSync(path.join(root, C, 'local_sdr_shim.cpp'), 'utf8');
const vgaLines = new Set();
for (const m of shimSrc.matchAll(/\/\* VGA-BEGIN[^\n]*\*\/\n([\s\S]*?)\n\/\* VGA-END \*\//g)) for (const l of m[1].split('\n')) vgaLines.add(l);
allowAdd.push(/^\/\* VGA-(BEGIN|END)/, /^\s*\|\| pendingTunerBw >= 0 \|\| pendingVga; \}\);$/,
  /^\s*const bool vg = pendingVga; pendingVga = false;$/,
  /^\s*if \(gn >= 0 \|\| vg\) \{ std::lock_guard<std::recursive_mutex> dlk\(devMtx\); rtlVgaSyncLocked_\(\); \}$/);
const badAdd = netAdd.filter((l) => !vgaLines.has(l) && !allowAdd.some((re) => re.test(l)));
ok(badAdd.length === 0, `every line it adds is a hook, the include, the capability flag or the scan / DX wiring${badAdd.length ? '\n        ' + badAdd.slice(0, 8).map((l) => l.trim().slice(0, 140)).join('\n        ') : ''}`);
const shim = fs.readFileSync(path.join(root, C, 'local_sdr_shim.cpp'), 'utf8');
// ★ the previous path's code is still there, behind the test
ok(/if \(learned >= 0 && !dabStdCapable\(\)\) dabSeedGain\(this, learned, Impl::nowSecs\(\)\);/.test(shim),
   'DAB entry: its own seed from DAB\'s memory, unchanged, wherever the AGC does not run');
ok(/\} else if \(!remembered && g_vibeAgcRtlOn\.load\(std::memory_order_relaxed\)\)\n\s*dabSeedGain\(this, scanSeedSteps, nowSecs\(\), nullptr, "not heard here before: entering at the scan's noise gain"\);/.test(shim),
   "band scan: the noise-gain seed, unchanged, wherever the AGC does not run (else it waits ≤ 1 s for the AGC's own seed)");
ok(/if \(!remembered && g_vibeAgcRtlOn\.load\(std::memory_order_relaxed\) && !dabStdCapable\(\)\)\n\s*dabSeedGain\(this, gainStepsBefore, nowSecs\(\), nullptr, "back from the scan: the gain it had before"\);/.test(shim),
   'band scan end: the gain back, unchanged, wherever the AGC does not run');
ok(/if \(p->dabStdGain\(target\)\) return;/.test(shim) && /if \(dabStdIf\(\)\) return;[^\n]*\n\s*if \(g_dabMode\.load\(std::memory_order_relaxed\)\) \{\n\s*\/\* ★★★ ONE CONSTANT, READ ONCE\./.test(shim),
   'VibeAGC and applyAutoIf: one hook each, the 2.048 MHz block right behind it');
ok(!/expDab|expRtl|expTick|agcExp|setDabTightIf|agcexp/.test(strip(shim)), 'no EXP AGC left in the shim: no switch, no button handler, no ownerOnly key');
{
  const oldest = ours[ours.length - 1];
  const before = oldest ? git('show', `${oldest}^:${C}local_sdr_shim.cpp`) : '';
  const fnBody = (src, sig) => { const at = src.indexOf(sig); if (at < 0) return ''; return src.slice(at, src.indexOf('\n    }\n', at)); };
  for (const [name, sig] of [['ADS-B', '    void adsbTick() {'], ['AIS', '    void aisTick() {'], ['the datalink (ACARS / VDL2)', '    void avTick() {'], ['ISM', '    void ismTick() {']]) {
    const a = fnBody(before, sig), b = fnBody(shim, sig);
    ok(!!a && a === b, `${name}: its gain tick is byte-identical to before the experiment (${oldest ? oldest.slice(0, 9) + '^' : '?'})`);
  }
}

console.log('── 3. every hook is OFF where the radio cannot narrow its filter ──');
const inc = fs.readFileSync(path.join(root, C, 'vibe_dab_agc_impl.inc'), 'utf8');
const incS = strip(inc);
const first = (fn) => { const at = incS.indexOf(`bool ${fn}(`); return at < 0 ? '' : incS.slice(incS.indexOf('{', at) + 1).trimStart().split('\n')[0]; };
{
  const at = incS.indexOf('bool dabStdCapable() const'), body = incS.slice(at, incS.indexOf('\n}\n', at));
  ok(/if \(!dabStdRtl\(\) \|\| g_rtlTunerBwFailed\.load/.test(body) && /return ty == 5 \|\| ty == 6;/.test(body),
     'dabStdCapable: an RTL (USB or rtl_tcp) with an R820T (5) / R828D (6), and librtlsdr has not refused a bandwidth');
  const rtl = incS.slice(incS.indexOf('bool dabStdRtl() const'), incS.indexOf('\n}\n', incS.indexOf('bool dabStdRtl() const')));
  ok(/useSpy\(\) \|\| useSdrplay\(\) \|\| useAirspyHf\(\) \|\| useHackRf\(\) \|\| useAirspy\(\) \|\| useUsrp\(\) \|\| useRx888\(\) \|\| useIcom\(\)\) return false;/.test(rtl),
     'dabStdRtl: an RSP, Airspy (R2 / HF+), HackRF, USRP, RX888, Icom or SpyServer is never an RTL here');
}
ok(/^if \(!dabStdCapable\(\) && !dabStdOwn_\) return false;/.test(first('dabStdGain')), 'dabStdGain: first statement — false where the radio cannot narrow its filter (and the AGC holds nothing)');
ok(/^if \(!dabStdCapable\(\)\) return false;/.test(first('dabStdIf')), 'dabStdIf: first statement — false there (the 2.048 MHz block runs)');
{
  const at = incS.indexOf('bool dabStdGain('), body = incS.slice(at, incS.indexOf('\n}\n', at));
  const capAt = body.indexOf('const bool want = dabStdCapable()');
  const ownAt = body.indexOf('dabStdOwn_ = true');
  const writes = [...body.matchAll(/dabStdWriteGain\(/g)].map((m) => m.index);
  ok(capAt > 0 && ownAt > capAt && writes.length > 0 && writes.every((w) => w > capAt) && !/dabGainMem\[|dabGainSave|dabGainLoad/.test(body),
     'dabStdGain: every gain write follows the capability test; DAB\'s own per-block memory is never read or written');
}
{
  const bodyOf = (sig) => { const at = incS.indexOf(sig); return at < 0 ? '' : incS.slice(at, incS.indexOf('\n}\n', at)); };
  const inAgc = bodyOf('bool dabStdGain(') + bodyOf('void dabStdRelease(');
  const count = (src, re) => (src.match(re) || []).length;
  const flags = [/dabStdBusy_ = /g, /dabStdBlk_ = /g];
  ok(flags.every((re) => count(incS, re) > 0 && count(incS, re) === count(inAgc, re)) && !/dabStdBusy_|dabStdBlk_\s*=/.test(strip(shim).replace(/dabStdBusy_\.load\(\)|dabStdBlk_\.load\(\)/g, '')),
     'the flags the band scan / DX sweep read (dabStdBlk_, dabStdBusy_) are set only by the AGC (dabStdGain / dabStdRelease) — never where it does not run');
}
{
  const at = incS.indexOf('void dabStdTick()'), body = incS.slice(at, incS.indexOf('\n}\n', at));
  const fast = body.match(/if \(isStd && \(g_dabChannel\.load\(\) != dabStdBlk_[\s\S]*?dabStdGain\(target\);\n\s*\}/);
  const rest = fast ? body.replace(fast[0], '') : body;
  ok(at > 0 && !!fast && !/setGain|queueHwGain|setTunerBandwidth|g_gainTarget\.store|g_ovl|dabStdWriteGain|dabStdGain\(/.test(rest),
     'dabStdTick reads only — its one exception is the AGC\'s own 0.5 s call, where it runs (isStd) and holds the gain or a block was tuned');
}

console.log('── 4. the retired switches are gone ──');
const cfgH = strip(fs.readFileSync(path.join(root, 'vibeserver/vibeserver_config.h'), 'utf8'));
const cfgC = fs.readFileSync(path.join(root, 'vibeserver/vibeserver_config.cpp'), 'utf8');
ok(!/dabTightIf|agcStyle|agcBurstListen/.test(cfgH), 'no dabTightIf / agcStyle / agcBurstListen field in the config');
ok((cfgC.match(/"dabTightIf", g2\)/g) || []).length === 2, '…and a file that still has them reads them into a throwaway, so they are dropped on the next save');
const page = fs.readFileSync(path.join(root, C, 'vibe_setup_page.h'), 'utf8');
ok(!/dabTightIf|agcStyleBurst|agcBurstListen|agcExpRow/.test(page), 'Setup has no EXPERIMENTAL row');
const web = fs.readFileSync(path.join(root, 'web/client/src/main.ts'), 'utf8') + fs.readFileSync(path.join(root, 'web/client/index.html'), 'utf8');
ok(!/agcExp|AgcExp|EXP AGC/.test(web) && /row\('AGC', escapeHtml\(dabAgcSignalText\(dabAgcRd\)\)\)/.test(web), 'web: no EXP AGC button or ADMIN key; the SIGNAL pane\'s "AGC" row');
ok(!/'agcExp'/.test(fs.readFileSync(path.join(root, 'src/utils/ownerOnly.ts'), 'utf8')), 'no ownerOnly key agcExp');

console.log('── 5. 12-12 the VGA below 0 dB: off unless asked for, DAB only, a no-op in the normal case ──');
{
  const v = shimSrc.match(/void rtlVgaSyncLocked_\(\) \{([\s\S]*?)\n    \}/);
  const cap = shimSrc.match(/bool rtlVgaCapable\(\) const \{([\s\S]*?)\n    \}/);
  ok(!!cap && /getenv\("VIBE_DAB_VGA"\)/.test(cap[1]) && /ty == 5 \|\| ty == 6/.test(cap[1]) && /useTcp\(\)/.test(cap[1]),
     'offered only with VIBE_DAB_VGA=1, on a USB R820T / R828D');
  ok(!!v && /if \(!g_dabMode\.load\(std::memory_order_relaxed\)\) want = 8;/.test(v[1]), 'anything but DAB gets librtlsdr\'s own VGA');
  ok(!!v && /if \(want == 8 && rtlVgaChip_ == 8\) return;/.test(v[1]), 'the normal case writes nothing at all');
  const agc = fs.readFileSync(path.join(root, C, 'vibe_dab_agc_impl.inc'), 'utf8');
  ok(/dabStdGains_\.size\(\) > 1 && dabStdGains_\.front\(\) == 0 && rtlVgaCapable\(\)/.test(agc) && /queueVga\(8\);/.test(agc),
     'the DAB AGC adds the rungs only where offered, and hands the VGA back when it lets go');
}

console.log(`test-dab-agc-guard: ${pass} passed, ${fail} failed`);
process.exit(fail ? 1 : 0);
