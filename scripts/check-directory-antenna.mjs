// check-directory-antenna.mjs — the Android server's directory listing names the aerial the SERVER is serving, and a
// /setup-page save tells the directory at once (b98, Stuart 11-29).
//
// ★★★ WHY IT EXISTS. vibeserver.vibesdr.net listed the Xcover 4S with "YouLoop & nooelec LaNA HF" and the old
//     "Covers 0–300 MHz · 80 m · 160 m · 6 m …" while its own landing page and /vibeserver.json said "Moonraker Super Scan
//     Stick & nooelec LaNA" / "25-2000MHz Wideband Scanner Vertical". Two faults (logcat 11-29 01:08–01:23):
//       1. VibeTunnel.buildStatus put the top-level `antenna` from the value publish() was handed by the app's screen —
//          frozen in the renewal lambda and in prefs (K_ANT) — so an aerial changed on the /setup page was never sent, on
//          any ping, ever. The ranges beside it were read live from /vibeserver.json and did catch up.
//       2. A /setup save restarts the engine but not the tunnel or its pinger, so even the live fields waited for the
//          next 15-minute renewal (save 01:11:39, last ping 01:08:14, Stuart looked at 01:13).
//     Linux (directory.cpp) reads every radio's antenna / ranges / filters from /vibeserver/radios on each ping and sends
//     no top-level antenna, so fault 1 is Android-only.
// ★ Static, like check-android-settings-parity.mjs: the Android server cannot be driven headless here.
import fs from 'node:fs';
const read = (p) => fs.readFileSync(new URL(`../${p}`, import.meta.url), 'utf8');
const TUN = read('android/app/src/main/java/com/vibesdr/app/VibeTunnel.kt');
const OPS = read('android/app/src/main/java/com/vibesdr/app/VibeServerOps.kt');
const REM = read('android/app/src/main/java/com/vibesdr/app/VibeRemoteSetup.kt');
const DIR = read('vibeserver/directory.cpp');
let pass = 0, fail = 0;
const ok = (c, what) => { c ? pass++ : fail++; console.log(`   ${c ? 'ok  ' : 'FAIL'} ${what}`); };
const body = (src, sig) => {
  const i = src.indexOf(sig);
  if (i < 0) return '';
  let d = 0, j = src.indexOf('{', i);
  for (let k = j; k < src.length; k++) {
    if (src[k] === '{') d++;
    else if (src[k] === '}' && --d === 0) return src.slice(j, k + 1);
  }
  return '';
};
const strip = (s) => s.replace(/\/\*[\s\S]*?\*\//g, '').replace(/\/\/.*$/gm, '');

console.log('directory antenna — the listing says what the server serves');
const pa = TUN.match(/private fun publishedAntenna\(ident: JSONObject\?, stored: String\): String =\s*([^\n]+)/);
ok(!!pa, 'VibeTunnel.publishedAntenna(ident, stored) exists');
ok(pa && /ident\?\.optString\("antenna"/.test(pa[1]) && /\?: stored/.test(pa[1]),
   'publishedAntenna: the server\'s own /vibeserver.json antenna first, the stored value only as the fallback');
const bs = strip(body(TUN, 'private fun buildStatus('));
ok(bs.length > 1000, 'buildStatus found');
ok(!/if \(antenna\.isNotEmpty\(\)\) out\.put\("antenna", antenna\)/.test(bs),
   'buildStatus no longer publishes the stored `antenna` argument straight through');
ok(/publishedAntenna\(ident, antenna\)[^\n]*out\.put\("antenna"/.test(bs),
   'buildStatus: top-level antenna = publishedAntenna(ident, antenna)');
ok(/publishedAntenna\(it, ""\)[^\n]*put\("antenna"/.test(bs),
   'buildStatus: the single radio carries the server\'s antenna too (the page reads r.antenna first, as directory.cpp sends)');
ok(/for \(k in arrayOf\("antennaRanges", "antennaFilters"\)\)\s*\n\s*it\.optString\(k\)/.test(bs),
   'buildStatus: ranges and filters still read from /vibeserver.json');

console.log('a /setup save reaches the directory now, not at the next renewal');
const rn = strip(body(TUN, 'fun republishNow()'));
ok(/lastPublish\?\.invoke\(\)/.test(rn) && /pinger\.execute/.test(rn) && /running\.get\(\)/.test(rn),
   'VibeTunnel.republishNow: one ordinary ping through lastPublish, on the pinger thread, only while listed');
const rs = strip(body(OPS, 'fun restartFromSettings('));
ok(/restarted with the settings saved on the remote page"\)\s*\n\s*VibeTunnel\.republishNow\(\)/.test(rs),
   'VibeServerOps.restartFromSettings: republishNow() after the engine is back');
const cp = strip(REM);
ok(/else if \(listingAct != null\) applyListing\(ctx, listingAct, merged\)\s*\n\s*else VibeTunnel\.republishNow\(\)/.test(cp),
   'VibeRemoteSetup: a save without a restart (and no listing change) republishes too');

console.log('Linux parity (directory.cpp) — per radio, live each ping, no top-level antenna');
ok(/j \+= ",\\"antenna\\":\\"" \+ jsonStr\(r, "antenna"\)/.test(DIR), 'directory.cpp: per-radio antenna from /vibeserver/radios');
ok(/httpGetLocal\(port, "\/vibeserver\/radios"\)/.test(DIR), 'directory.cpp: /vibeserver/radios read on each publish');

console.log(`\n${pass} passed, ${fail} failed`);
process.exit(fail ? 1 : 0);
