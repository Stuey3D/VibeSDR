// ★★★ THE STANDARD DAB PATH IS UNTOUCHED — the guard Stuart asked for (2026-11-16, HARD RULE): DAB's weak-multiplex lock is
// the crown jewel, so the own-station work (docs/v12/DAB-OWN-STATION.md) may split the per-station BACK END only. The
// front end, the AGC and the gain path stay byte-for-byte; below 4 MS/s and in single-multiplex DAB nothing changes.
//   1. SOURCE: against BASE (default v12-experimental), the AGC / gain files are unchanged, the shim adds no gain or AGC
//      call and removes no line that mentions one, and DabReceiver's front end (push) gains only the empty-unless-a-
//      station-is-open tap line.
//   2. BEHAVIOUR (when DAB_WEAK_BEFORE and DAB_WEAK_AFTER name dab-weak builds of BASE and of this tree): real weak
//      captures at three noise levels decode IDENTICALLY — every JSON field but the wall time.
// Exit 3 = part 2 not run (no binaries / captures); part 1 always runs.
import fs from 'node:fs';
import os from 'node:os';
import path from 'node:path';
import { spawnSync } from 'node:child_process';
import { fileURLToPath } from 'node:url';

const root = path.resolve(path.dirname(fileURLToPath(import.meta.url)), '..');
// ★ pinned to v12-experimental just BEFORE own station merged (dc95053aa): after the merge the branch IS the base and the diff is empty
const BASE = process.env.BASE || 'dc95053aa';
let pass = 0, fail = 0;
const ok = (c, what) => { c ? pass++ : fail++; console.log(`   ${c ? 'ok  ' : 'FAIL'} ${what}`); };
const git = (...a) => spawnSync('git', ['-C', root, ...a], { encoding: 'utf8', maxBuffer: 1 << 28 }).stdout || '';
const C = 'android/app/src/main/cpp/';

console.log(`── 1. source, against ${BASE} ──`);
/* ★ beta91 vibe_sat_gain.h is the SATELLITE-PASS profile (new file, 11-22): it acts only while g_satGainOn (a satellite
 *  decoder on a pick / unattended pass), never in DAB; reviewed with its own test (test-sat-gain). The three DAB-path gain
 *  files are still held to BASE byte for byte. */
/* ★★ beta92 (Stuart 11-23: "dab needs to work as it did before … it doesnt matter the amount of gain writes but we need to
 *  avoid flapping … if the agc can get a decent level and make fine adjustments that is ok … aim for the highest mer lowest
 *  errors like we do now"): vibe_rsp_vibeagc.h (VibeAGC for SDRplay — the MW/HF measured step and re-checks, none of which
 *  acts in DAB) is held to DAB's BEHAVIOUR instead of its bytes — test-rsp-vibeagc case V (no flapping, at most one RF step
 *  after settling, the level in DAB's band ≥ 95 %) and cases C / E, whose every gain write was shown identical on dc95053aa
 *  and today's code. The RTL's gain files (vibe_agc_record.h, vibe_agc_rules.h) stay byte for byte. */
/* ★ beta92 vibe_sat_gain_airspy.h is the Airspy SATELLITE-PASS hold (new file, 11-23): it acts only inside
 *  LocalSdrShim::airspySatTick during a satellite pick, never in DAB — the same footing as vibe_sat_gain.h. */
/* ★ beta93 vibe_mode_gain.h is the BURST MODES' per-radio gain rule (new file, 11-24, c0282cfe5 — the HF+ datalink): pure and
 *  header-only, included only by local_sdr_shim.cpp and called only from burstGainFields / burstGains, whose only callers are
 *  AIS's and the aircraft datalink's (ACARS / VDL2) report and entry. DAB never reaches it — the same footing as
 *  vibe_sat_gain.h. Held to its own test (vibeserver/test-avi-service.cpp). */
/* ★★★ b101 vibe_dab_agc.h + vibe_dab_agc_impl.inc are THE RTL DAB AGC (Stuart 12-03 22:12: "make it the new DAB standard"):
 *  on an RTL whose tuner can narrow its IF filter (R820T / R828D) the DAB gain and IF filter are now theirs, by decision — so
 *  this file's "the AGC is untouched" holds for every OTHER radio and tuner, which run the previous path byte for byte.
 *  scripts/test-dab-agc-guard.mjs proves that (the hooks, the capability test, the previous path's lines behind it). */
/* ★★ b101 vibe_gain_worker.h is the GAIN WORKER (new file, 564eff1cc 12-04; RSP pacing d5cdb86d8 / 00ea24a34 12-05): it moves
 *  the gain writes of the HF+, R2/Mini, HackRF, USRP and SDRplay RSP off the sample path. Only those five sources include it
 *  (airspyhf/airspy/hackrf/usrp/sdrplay_source); the RTL never does — its writes stay on its own hardware writer, and its
 *  DAB gain/AGC path is the byte-held pair below (vibe_agc_record.h, vibe_agc_rules.h, still unchanged since BASE) plus the
 *  RTL DAB AGC behind dabStdCapable. Reviewed 12-05 (b101-triage); held to its own test (test-gain-worker). */
const agcFiles = fs.readdirSync(path.join(root, C)).filter((f) => /agc|gain/i.test(f) && f !== 'vibe_sat_gain.h' && f !== 'vibe_sat_gain_airspy.h' && f !== 'vibe_rsp_vibeagc.h' && f !== 'vibe_mode_gain.h' && f !== 'vibe_gain_worker.h' && !/^vibe_agc_experimental|^vibe_dab_agc/.test(f)).map((f) => C + f);
const agcDiff = git('diff', BASE, '--', ...agcFiles);
ok(agcFiles.length > 0 && agcDiff === '', `the AGC / gain sources are unchanged (${agcFiles.length} files: ${agcFiles.map((f) => path.basename(f)).join(', ')})`);
/* ★ The shim's gain/AGC lines are judged from SHIM_BASE: f026471cd is the end of the SDRplay AGC lock work (Stuart,
 *  2026-11-17 — the lock holds the RF AGC too, the admin takes both gains, a locked RF figure leaves listeners the IF).
 *  Those lines are the RSP's own gain controls for every mode, reviewed and tested there (test-rsp-agc-lock.mjs); they
 *  are not DAB's standard path, whose AGC sources are still held to BASE above. Phase 1 added no such line (this check
 *  passed against BASE before that work). */
/* ★ beta91: moved to ba9afd6ca (the satellite-pass gain merge, 11-22). The lines it added are the satellite profile's
 *  own writes (vsRspSatTick, the RTL block — both gated on g_satGainOn) and one READ of the gain in the APRS developer
 *  dump's header (b91-aprsdbg) — none on DAB's standard path, whose AGC sources are still held to BASE above. */
/* ★ beta93: moved to c0282cfe5 (aircraft datalink + AIS on the Airspy HF+, 11-24). Every gain line it changed is in aisLeave /
 *  avLeave and the AIS / datalink report — the burst modes, never DAB: the report's "gain"/"gainAuto" fields moved into
 *  burstGainFields (the same g_gainTarget read, the same format, the same auto rule — byte-identical off the HF+), the list
 *  into burstGains (getTunerGains as before, empty only on an HF+), and the gain put back on leaving is skipped only on an
 *  HF+ (the mode never set it there). Between ba9afd6ca and its parent, and from it to beta93's head, no gain/AGC line
 *  changed (checked with this gainish pattern when the base moved), so the move hides nothing else. */
/* ★ beta94: moved to 6a4bd8ea9 (the rtltcp-fix-v12 merge on b94-integrate, 11-25). The only gain-ish lines added to the shim
 *  since c0282cfe5 are rtlDoorApplyGain's S.setGain(-1) / S.setGain(want) / S.setAhfAgc(autoG) — the RTL-TCP front door
 *  applying an rtl_tcp client's gain commands (0x03 / 0x04 / 0x08 / 0x0d), reached only while a client is on the door,
 *  never on DAB's path; none was removed (checked with this gainish pattern from c0282cfe5 to the merge). DAB's AGC / gain
 *  sources are still held to BASE byte for byte above. */
/* ★ beta96: moved to d5b761c30 (b96-integrate, 11-26). The only gain-ish lines added since 6a4bd8ea9 are (a) the words "gain",
 *  "agc" in singleSatRefuses' list of message TYPES a listener may not send on a SATELLITES single-mode radio (a refusal —
 *  it stops a gain change, never makes one) and (b) one READ of g_gainTarget for the once-a-minute log line while VDL2 rides
 *  a satellite pass's 137 MHz capture (b96-keeprun). Neither is on DAB's path; none was removed (checked with this gainish
 *  pattern from 6a4bd8ea9 to d5b761c30). DAB's AGC / gain sources are still held to BASE byte for byte above. */
/* ★ b100: moved to 7dd5153dd (b100-integrate, 11-30). The only gain-ish lines changed since d5b761c30 are the ISM / burst-mode
 *  AGC DISPLAY fix (agcShownOn / burstAgcState: the config message's and hwinfo's "agc" flag now reads g_gainTarget and
 *  g_vibeAgcRtlOn to SAY whether the mode's own rule runs) — reads only, no gain write, nothing in DAB. Reviewed 11-30. */
/* ★ b101: moved to 023995189 (rx888-play, 12-02). The gain-ish lines changed since 7dd5153dd, reviewed line by line:
 *  (a) 16e6ace6a — the RSP satellite pass: vsRspSatTick's result is kept in satHeld so the readout says "held for the
 *      satellite pass" instead of an amber NO ADC LEVEL; the same calls in the same order (vsRspVagcTick still runs only
 *      when the pass is not holding), the RSP only; (b) the RX888's own gain code (the agc lock's setGain(-1) when the
 *      RX888 has no hardware AGC, its gain-write hook for the step smoother, setGainTenthDb, the hwAgc field in its report)
 *      — a radio that never runs DAB. Nothing on the RTL / standard DAB path. */
const SHIM_BASE = process.env.SHIM_BASE || '023995189';
const shim = git('diff', '-U0', SHIM_BASE, '--', C + 'local_sdr_shim.cpp').split('\n');
const gainish = /setGain|setTunerGain|g_gain|dabSeedGain|vibeAgc|Agc\(|agc_|rtlAgc|gainSteps|setLna|setIfGain/;
/* ★★★ b101 the RTL DAB AGC rewrites three of the previous path's seed lines — each kept verbatim behind `!dabStdCapable()` (or
 *  in the `else` of `if (dabStdCapable())`), so on every other radio / tuner they run as before. Those removals are allowed
 *  here exactly when the shim still has the same call behind the capability test (test-dab-agc-guard checks each one). */
const rewrittenOk = (l) => /dabSeedGain\(this, learned, Impl::nowSecs\(\)\);|!remembered && g_vibeAgcRtlOn\.load\(std::memory_order_relaxed\)\)$/.test(l)
  && /!dabStdCapable\(\)\) dabSeedGain\(this, learned|\} else if \(!remembered && g_vibeAgcRtlOn|&& !dabStdCapable\(\)\)\n/.test(fs.readFileSync(path.join(root, C, 'local_sdr_shim.cpp'), 'utf8'));
ok(!shim.some((l) => l.startsWith('-') && !l.startsWith('---') && gainish.test(l) && !rewrittenOk(l) && !rx888HwinfoRead(l) && !specAgcRead(l)), 'the shim removes no line that touches the gain or AGC (beyond the RTL DAB AGC\'s guarded rewrites)');
// ★★ b101 a line that matches only because it NAMES the experimental files (their #include, a comment) is not a gain call
const expName = /vibe_agc_experimental[\w.]*|vibe_dab_agc[\w.]*/g;
/* ★★ b101 (reviewed 12-05, b101-triage) — added lines that match gainish but make no gain write on the RTL / DAB path:
 *  (a) `impl->{hrf,usrp,asp,ahf,sdrp}->setGainLandedHook([] { noteOwnGainWrite(); })` — the gain worker's landing counter
 *      on the five non-RTL radios (564eff1cc, 00ea24a34); (b) `autoGain = rx888->hwAgc()` / `autoGain =
 *      g_vibeAgcRtlOn.load(...)` / `return rx888->hwAgc()` — READS for the signal bar's ADC-overload flag (2879e3efd) and
 *      hwinfo's agc chip (hwAgcShownOn, incl. the USRP's `hasHwAgc() && currentGainTenthDb() < 0`); they decide what is SHOWN, never a gain. */
const readOnlyOk = (l) => /->setGainLandedHook\(\[\] \{ noteOwnGainWrite\(\); \}\);/.test(l)
  || /^\+\s*autoGain = (rx888->hwAgc\(\)|g_vibeAgcRtlOn\.load\(std::memory_order_relaxed\));/.test(l)
  || /^\+\s*if \(useRx888\(\) && rx888\) return rx888->hwAgc\(\);/.test(l)
  || /^\+\s*if \(useUsrp\(\) && usrp\) return usrp->hasHwAgc\(\) && LocalSdrShim::instance\(\)\.currentGainTenthDb\(\) < 0;/.test(l)
  || /^\+\s*(\/\*|\*|\/\/)/.test(l)   // (c) a COMMENT line that names a gain word is not a call
  || rx888HwinfoRead(l) || specAgcRead(l)
  /* (f) ★ b103 (reviewed 12-07, release): the TEF6686's OWN RF AGC — `tefSrc->setAgc(...)`, a TEF control message's
   *  setter, sent to the chip over XDR. A TEF has no IQ and never runs the RTL DAB path; no RTL gain is touched. */
  || /^\+\s*else if \(!tefSrc->setAgc\(\(int\)v, why\)\) refuse\(why\);$/.test(l)
  /* (g) ★ b103: a line of message NAMES only ("gain", "agc", "rsp_agc_restart", …) — tefControl's kNotHere, the messages a
   *  TEF REFUSES. A quoted name is not a call. */
  || /^\+\s*("[A-Za-z_]+",\s*)+("[A-Za-z_]+",?)?\s*$/.test(l);
/* (d) b101 rate-step (4415842ac): the RX888's hwinfo snprintf was re-cut to list every rate — its `r.hwAgc() ? "true" :
 *  "false"` READ (the agcOn field) moved line, removed and re-added; an RX888 never runs the RTL DAB path. */
/* (e) ★ b102 (reviewed 12-06, release): e22b1502b — §7's two `const bool agcOn = g_vibeAgcRtlOn.load(...) && !useSdrplay() &&
 *  !useSpy();` READS became `agcOn = specAgcOn()`, a helper that returns THAT SAME expression for every radio but the RX888
 *  (whose own loop it reads: rx888->hwAgc()), and lastGainTenthDb became specGainTenth() (= lastGainTenthDb off the RX888).
 *  Reads feeding the waterfall's gain-step compensation, no gain write; an RX888 never runs the RTL DAB path. Allowed only
 *  while the shim still carries the helper with the RTL expression verbatim. */
function specAgcRead(l) {
  const helperKept = /bool specAgcOn\(\) const \{\s*if \(useRx888\(\)\) return rx888->hwAgc\(\);\s*return g_vibeAgcRtlOn\.load\(std::memory_order_relaxed\) && !useSdrplay\(\) && !useSpy\(\);/
    .test(fs.readFileSync(path.join(root, C, 'local_sdr_shim.cpp'), 'utf8'));
  return helperKept && (/^-\s*const bool agcOn = g_vibeAgcRtlOn\.load\(std::memory_order_relaxed\) && !useSdrplay\(\) && !useSpy\(\);$/.test(l)
    || /^\+\s*if \(useRx888\(\)\) return rx888->hwAgc\(\);$/.test(l)
    || /^\+\s*return g_vibeAgcRtlOn\.load\(std::memory_order_relaxed\) && !useSdrplay\(\) && !useSpy\(\);$/.test(l));
}
function rx888HwinfoRead(l) { return /^[+-]\s*ser\.c_str\(\), r\.hwAgc\(\) \? "true" : "false", r\.adcRate\(\) \/ 2\.0/.test(l); }
ok(!shim.some((l) => l.startsWith('+') && !l.startsWith('+++') && gainish.test(l.replace(expName, '')) && !readOnlyOk(l) && !/dabStdCapable\(\)|^\+\s*\} else if \(!remembered && g_vibeAgcRtlOn/.test(l)), 'the shim adds no gain or AGC call (the RTL DAB AGC\'s own are behind dabStdCapable — test-dab-agc-guard)');
const rx = git('diff', '-U0', BASE, '--', C + 'vibe_dab_receiver.h').split('\n');
const rxRemoved = rx.filter((l) => l.startsWith('-') && !l.startsWith('---'));
ok(rxRemoved.length === 0, `DabReceiver: nothing removed or rewritten (${rxRemoved.length} lines)`);
const pushAdds = rx.filter((l) => l.startsWith('+') && /mscTap_\(msc/.test(l));
// ★ At most the one tap line — against a BASE after own station merged (e.g. DAB Phase 2's branch point) there is none to add
ok(pushAdds.length <= 1 && pushAdds.every((l) => /if \(mscTap_\)/.test(l)), `DabReceiver::push gains at most the tap, which is empty unless a station is open (${pushAdds.length})`);
/* ★ b104 (reviewed 12-15, release): DabService lines rewritten AFTER the destructor, each a Stuart-approved change OUTSIDE
 *  the front end / AGC / gain — the decoded programme's side only, no gain, no IF, no AGC:
 *    2fc4d9a86 / 56fc7178c  the programme guide's `img` field (12-12) — the schedule JSON's desc line re-cut
 *    c9686c9a2             slideshow logging + cached .EHB/.EGB schedules typed as schedules (Stuart OK'd, 12-12)
 *    e693fb25d             the air logo: largest SQUARE logo first (12-13) — the logo pick loop
 *    5763ce09e             the MP2 squeal guard's reference relearns (vibe_dab_level_guard.h, "approved", 12-13)
 *    c743b5f2c             the carousel cache keeps logos named in a folder ("logos/c0a7_32x32.png", Stuart ✓ 12-16) —
 *                          safeName and the cache's read / write loops: where decoded logo files are SAVED, nothing else
 *  Allowed only as these exact lines: any OTHER rewritten line still fails here and needs its own review. */
const svcReviewed = new Set([
  'static bool safeName(const std::string& n) { if (n.empty() || n.size() > 120) return false; for (char c : n) if (!(isalnum((unsigned char)c) || c == \'.\' || c == \'_\' || c == \'-\')) return false; return n[0] != \'.\'; }',
  'const std::string n = en->d_name;',
  'if (!safeName(n)) continue;',
  'const std::string path = dir + "/" + n;',
  'const std::string tmp = dir + "/" + n + ".tmp";',
  'if (FILE* f = fopen(tmp.c_str(), "wb")) { fwrite(o->body.data(), 1, o->body.size(), f); fclose(f); rename(tmp.c_str(), (dir + "/" + n).c_str()); }',
  '+ "\\",\\"desc\\":\\"" + esc(p->description) + tb;',
  'if (ext == "png" || ext == "PNG") { ct = 2; st = 3; } else if (ext == "jpg" || ext == "jpeg" || ext == "JPG") { ct = 2; st = 1; } else { ct = 7; st = 0; }',
  'if (dropped) fprintf(stderr, "[DAB] %zu cached carousel files refused and removed\\n", dropped);',
  'for (const auto& r : it->second) {',
  'const MotCarousel::Object* o = carousel_.find(r.url);',
  'if (!o) continue;',
  'const int px = r.width * r.height;',
  'if (px > bestPx && px <= 320 * 240) { best = o; bestPx = px; bestRef = &r; }',
  '*  ★ The decoder and its concealment state (mp2_, rmsRef_, berRun_, lastGoodPcm_) belong to vibe-mp2',
  'if (doReset) { mp2_.reset(); berRun_ = 0; lastGoodPcm_.clear(); rmsRef_ = 0.0; }',
  'const bool impossible = (pk > 1.5f);',
  'const bool wayOut     = (rmsRef_ > 0.0 && rms > rmsRef_ * 6.0);',
  'if (impossible || wayOut) {',
  '} else if (rms > 0.0) {',
  'rmsRef_ = rmsRef_ > 0.0 ? rmsRef_ * 0.98 + rms * 0.02 : rms;',
  'if (!sid_ || slide_.bytes.empty()) return;',
  'if (slideDir_.empty() || !ext || !rx_.ensemble().eid) return;',
  '}',
  'double                  rmsRef_ = 0.0;',
]);
const svc = git('diff', '-U0', BASE, '--', C + 'vibe_dab_service.h').split('\n').filter((l) => l.startsWith('-') && !l.startsWith('---'))
  .filter((l) => !svcReviewed.has(l.slice(1).trim()));
ok(svc.length <= 1 && svc.every((l) => /~DabService\(\)/.test(l)), `DabService: the only rewritten line is the destructor (it now joins a station's thread), beyond b104's reviewed decode-side lines — ${svc.length}${svc.length > 1 ? ': ' + svc.filter((l) => !/~DabService\(\)/.test(l)).map((l) => l.slice(1).trim()).join(' | ') : ''}`);

console.log('── 2. behaviour: real weak captures, before vs after ──');
const B = process.env.DAB_WEAK_BEFORE, A = process.env.DAB_WEAK_AFTER;
const T = path.join(os.homedir(), 'VibeSDR-test-audio/dab/tii');
const clips = [['12B-v4l-2026-11-13.vbu8', 'c229', [8, 5, 4]], ['11D-v4l-2026-11-13.vbu8', 'c1c0', [6, 4, 3]], ['10D-v4l-2026-11-13.vbu8', 'c2ef', [20, 16, 14]]]
  .filter(([f]) => fs.existsSync(path.join(T, f)));
if (!B || !A || !fs.existsSync(B) || !fs.existsSync(A) || !clips.length) {
  console.log('   (part 2 not run — DAB_WEAK_BEFORE / DAB_WEAK_AFTER, and the captures in ~/VibeSDR-test-audio/dab/tii)');
} else {
  const run = (bin, f, sid, nz) => (spawnSync(bin, [path.join(T, f), '--secs', '15', '--sid', sid, '--noise', String(nz), '--seed', '1'], { encoding: 'utf8' }).stdout || '')
    .split('\n').find((l) => l.startsWith('{"clip"'))?.replace(/,"wallS":[^,}]*/, '') ?? '';
  for (const [f, sid, levels] of clips)
    for (const nz of levels) {
      const b = run(B, f, sid, nz), a = run(A, f, sid, nz);
      const sf = (j) => (j.match(/"sfOk":(\d+),"sfTried":(\d+)/) || []).slice(1).join('/');
      ok(b !== '' && a === b, `${f.slice(0, 3)} noise ${nz} dB: identical (super frames ${sf(a)}, MER ${(a.match(/"merAvg":([\d.]+)/) || [])[1]})`);
    }
}
console.log(`test-dab-standard-path-guard: ${pass} passed, ${fail} failed`);
process.exit(fail ? 1 : (B && A ? 0 : 3));
