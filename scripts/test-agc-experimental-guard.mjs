// ★★★ b101 THE EXPERIMENTS STAY SEPARATE — Stuart's hard rule (12-03): the burst AGC and the DAB tight IF filter live in their
// own files (vibe_agc_experimental.h, vibe_agc_experimental_impl.inc); the known-good VibeAGC, ISM's GainRule and DAB's path
// are untouched; the shim's only change to an existing code path is ONE guarded call per place, which returns false at once
// while the owner's switches are off (the default).
//   1. in OUR commits (those touching vibe_agc_experimental*, each against its parent) and the working tree: VibeAGC's, ISM's, ADS-B's, AIS's, the datalink's and DAB's sources are
//      byte-identical;
//   2. the shim's diff removes nothing, and every line it adds is one of the guard lines, the include, the readout / hwinfo /
//      ownerOnly / control dispatch lines, or the setter (which only stores the switches);
//   3. each guard is OFF unless switched on: the switches default to false, each guard's first statement returns false
//      while they are off, and the readout tick writes no gain and no filter;
//   4. the config's defaults are today's: agcStyle "peak", agcBurstListen false, dabTightIf false.
// Behaviour with the switches off is then today's by construction — the guarded functions' code after the guard is the
// base's, byte for byte (part 2). vibeserver/test-agc-rules.cpp (VibeAGC's rules, unchanged) and test-dab-standard-path-guard
// still run as before.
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
// hunks of added lines
const hunks = [];
for (const l of diff) {
  if (l.startsWith('@@')) hunks.push([]);
  else if (l.startsWith('+') && !l.startsWith('+++') && hunks.length) hunks[hunks.length - 1].push(l.slice(1));
}
const allowLine = [
  /^\s*$/,
  /^#include "vibe_agc_experimental(\.h|_impl\.inc)"/,
  /^\s*\/\/ ★★ b101 (the )?EXPERIMENTAL/,
  /^\s*if \((p->)?exp(AdsbGain|AisGain|Vdl2Gain|ListenGain|DabGain)\([a-z, ]*\)\) return;   \/\/ ★★ b101 EXPERIMENTAL/,
  /^\s*if \(expDabIf\(\)\) return;   \/\/ ★★ b101 EXPERIMENTAL/,
  /^\s*burst \? \(burstListen \? " \(AIS, VDL2, airband, FM\)" : " \(AIS, VDL2\)"\) : "", dabTightIf \? "on" : "off"\);$/,   // ★ the setter's log line (its wording, 12-03)
  /^\s*if \(!stopping\.load\(\) && !restarting\.load\(\)\) expTick\(\);/,
  /^\s*j \+= expHwinfoJson\(\);/,
  /^\s*j \+= ownerOnlyJson\(sock\);   \/\/ ★★★ b101 WHICH controls/,   // ★ the same line, its comment moved below the new one
  /^\s*if \(expRtl\(\)\) k\.push_back\("agcExp"\);/,
  /^\s*if \(type == "agcexp"\) \{ if \(adminGate\("the experimental AGC"\)\) expControl\(msg\); else sendHwInfo\(sock\); return; \}$/,
];
const bad = [];
let setter = false;
for (const h of hunks) {
  if (h.some((l) => /^void LocalSdrShim::setAgcExperiments\(/.test(l))) {
    // ★ the setter: stores the three switches, logs, and re-applies the IF filter choice — nothing else
    setter = true;
    const body = h.join('\n');
    if (/setGain|queueHwGain|setTunerBandwidth|g_gainTarget|g_ovl/.test(body)) bad.push('setAgcExperiments writes a gain or a filter');
    continue;
  }
  for (const l of h) {
    if (!allowLine.some((re) => re.test(l))) bad.push(l.trim().slice(0, 140));
  }
}
ok(bad.length === 0, `every added line is a guard, the include, a readout / hwinfo / ownerOnly / control line or the setter${bad.length ? '\n        ' + bad.join('\n        ') : ''}`);
const shimNow = fs.readFileSync(path.join(root, C, 'local_sdr_shim.cpp'), 'utf8');
const guards = (shimNow.match(/\bexp(AdsbGain|AisGain|Vdl2Gain|ListenGain|DabGain|DabIf)\(/g) || []).length;
ok(guards === 5, `five guarded calls (AIS, VDL2, listening, DAB's climb, DAB's IF filter) — ${guards}`);
ok(!/expAdsbGain/.test(shimNow), 'ADS-B is NOT in the burst rule (12-03: its own message-count search decodes more)');
ok(setter, 'the setter LocalSdrShim::setAgcExperiments');
// ★ each guard sits right where it should: after the mode's listener-gain checks / VibeAGC's own early returns
const shim = fs.readFileSync(path.join(root, C, 'local_sdr_shim.cpp'), 'utf8');
ok(/const int cur = g_gainTarget\.load\(std::memory_order_relaxed\);\n\s*if \(expAisGain\(t, cur\)\) return;[^\n]*\n\s*if \(cur >= 0 && cur != aisGainSet_\) \{/.test(shim), 'AIS: BEFORE "a listener set the gain", so the experiment\'s own writes never trip it; the code after it is unchanged');
ok(/const int cur = g_gainTarget\.load\(std::memory_order_relaxed\);\n\s*if \(expVdl2Gain\(t, cur\)\) return;[^\n]*\n\s*if \(cur >= 0 && cur != avGainSet_\) \{/.test(shim), 'VDL2: likewise');
ok(/if \(target < 0\) return;[^\n]*\n\s*if \(p->expListenGain\(target\)\) return;[^\n]*\n\s*if \(p->expDabGain\(target\)\) return;/.test(shim), 'VibeAGC: after its own early returns (manual, ADS-B / ISM, direct sampling, no ceiling) — listening, then the DAB climb');
ok(/if \(expDabIf\(\)\) return;[^\n]*\n\s*if \(g_dabMode\.load\(std::memory_order_relaxed\)\) \{\n\s*\/\* ★★★ ONE CONSTANT, READ ONCE\./.test(shim), "DAB: just before the standard IF filter block, after the wide-rate one");

console.log('── 3. the guards are OFF unless switched on ──');
const inc = fs.readFileSync(path.join(root, C, 'vibe_agc_experimental_impl.inc'), 'utf8');
ok(/static inline std::atomic<bool> expBurst_\{false\};/.test(inc) && /static inline std::atomic<bool> expListen_\{false\};/.test(inc)
   && /static inline std::atomic<bool> expDabTight_\{false\};/.test(inc), 'the three switches start false');
ok(/std::atomic<int> expActive_\{0\};/.test(inc), 'nothing is active at start');
const first = (fn) => { const at = inc.indexOf(`bool ${fn}(`); return at < 0 ? '' : inc.slice(inc.indexOf('{', at) + 1).trimStart().split('\n')[0]; };
ok(/^if \(!expBurst_\.load\(std::memory_order_relaxed\) && expActive_ != 2\) return false;/.test(first('expAisGain')), 'expAisGain: off → false before reading or touching anything');
{
  const at = inc.indexOf('bool expModeGain('), body = inc.slice(at, inc.indexOf('\n}\n', at));
  ok(/if \(!want \|\| manual \|\| \(cur >= 0 && cur != set && cur != expWrote_\)\)/.test(body) && /expWrote_ = set;/.test(body),
     'a listener\'s gain (anything the rule did not write) or a listener holding it: the mode\'s own code decides, as before; the rule\'s own writes are never a listener\'s');
}
ok(/^if \(!expBurst_\.load\(std::memory_order_relaxed\) && expActive_ != 3\) return false;/.test(first('expVdl2Gain')), 'expVdl2Gain: likewise');
ok(/^if \(!expDabTight_\.load\(std::memory_order_relaxed\)\) return false;/.test(first('expDabIf')), 'expDabIf: likewise');
ok(/^if \(!expDabTight_\.load\(std::memory_order_relaxed\) && !expDabOwn_\) return false;/.test(first('expDabGain')) && /bool expDabOwn_ = false;/.test(inc),
   'expDabGain (the DAB climb): off and not holding → false before reading or touching anything; it never holds at start');
{
  const at = inc.indexOf('bool expDabGain('), body = inc.slice(at, inc.indexOf('\n}\n', at));
  const own = body.indexOf('expDabOwn_ = true'), firstWrite = body.indexOf('expWriteGain(');
  ok(own > 0 && firstWrite > own && /if \(!expDabOwn_\) return false;/.test(body) && !/dabGainMem|dabGainSave/.test(body),
     'expDabGain: no gain is written before the climb holds the block; until then VibeAGC\'s DAB logic runs; DAB\'s own per-block memory is never touched');
}
{
  const at = inc.indexOf('bool expListenGain('), body = inc.slice(at, inc.indexOf('\n}\n', at));
  const wantAt = body.indexOf('const bool want = expBurst_.load(std::memory_order_relaxed) && expListen_.load(std::memory_order_relaxed)');
  const firstWrite = Math.min(...['queueHwGain', 'g_ovlSteps.store', 'g_climbAt.store', 'agcChannelForget'].map((k) => { const i = body.indexOf(k); return i < 0 ? 1e9 : i; }));
  const offPath = body.slice(wantAt, body.indexOf('return false;', wantAt));
  ok(wantAt > 0 && wantAt < firstWrite && /if \(expActive_ == 4\)/.test(offPath),
     'expListenGain: both switches are tested before any write; off and never active → false with nothing touched');
}
{
  const at = inc.indexOf('void expTick()'), body = inc.slice(at, inc.indexOf('\n}\n', at));
  ok(at > 0 && !/setGain|queueHwGain|setTunerBandwidth|g_gainTarget\.store|g_ovl/.test(body), 'the readout / A/B tick reads only — no gain, no filter');
}

console.log('── 4. the defaults are today ──');
const cfgH = fs.readFileSync(path.join(root, 'vibeserver/vibeserver_config.h'), 'utf8');
ok((cfgH.match(/std::string agcStyle = "peak";/g) || []).length === 2 && (cfgH.match(/bool agcBurstListen = false, dabTightIf = false;/g) || []).length === 2,
   'Config and RadioConfig: agcStyle "peak", agcBurstListen false, dabTightIf false');
const live = fs.readFileSync(path.join(root, 'vibeserver/live_settings.h'), 'utf8');
ok(/to\.agcStyle = from\.agcStyle; to\.agcBurstListen = from\.agcBurstListen; to\.dabTightIf = from\.dabTightIf;/.test(live), 'all three are LIVE (live_settings.h copyLiveRadio): no restart');

console.log(`test-agc-experimental-guard: ${pass} passed, ${fail} failed`);
process.exit(fail ? 1 : 0);
