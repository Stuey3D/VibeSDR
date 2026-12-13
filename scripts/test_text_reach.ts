// test_text_reach.ts — ★★★ b104 OFF / ADMIN ONLY / EVERYBODY (Stuart 12-13): the Setup page's TEXT_REACH functions (lifted
// out of vibe_setup_page.h) and the app's src/utils/textReach.ts read and write the same lists, the old configs read as
// they did, ALL ON never chooses one, and the warnings are Stuart's words, the same on both.
//   npx tsx scripts/test_text_reach.ts      ★ silent: no server, no browser
import { readFileSync } from 'node:fs';
import path from 'node:path';
import vm from 'node:vm';
import { JSDOM } from 'jsdom';
import * as TR from '../src/utils/textReach';

const root = path.resolve(__dirname, '..');
const read = (p: string) => readFileSync(path.join(root, p), 'utf8');
let pass = 0, fail = 0;
const ok = (c: boolean, what: string) => { c ? pass++ : fail++; console.log(`   ${c ? 'ok  ' : 'FAIL'} ${what}`); };

const page = read('android/app/src/main/cpp/vibe_setup_page.h');
const a = page.indexOf('/** ★ ONE TEXT, TWO READERS: src/screens/ServerModeScreen.tsx ALE_AMD_NOTICE. */');
const b = page.indexOf('/** The rows this radio can use');
ok(a > 0 && b > a, 'the page’s TEXT_REACH functions found');
const P: any = vm.runInNewContext(page.slice(a, b)
  + '\n;({ TEXT_REACH, textReachLevel, textReachSet, textReachTokens, AVDATA_PUBLIC_NOTICE, OFFBAND_PUBLIC_NOTICE, PAGING_NOTICE })', {});
const lvPaging = (csv: string) => TR.textReachLevel('paging', 'paging', csv);
const set = (csv: string) => new Set(csv.split(',').filter(Boolean));
const pageLevel = (csv: string, key: string, row: string) => P.textReachLevel(key, row, set(csv));
const pageSet = (csv: string, key: string, row: string, lv: number) => [...P.textReachSet(key, row, lv, set(csv))].sort().join(',');
const sorted = (csv: string) => csv.split(',').filter(Boolean).sort().join(',');

console.log('── the warnings (Stuart 12-13) ──');
ok(TR.AVDATA_PUBLIC_NOTICE === 'Aircraft messages aren’t intended for the public. Some countries allow them to be shared openly '
  + '(the US, for example, permits unencrypted aeronautical radio); others, including the UK, make passing on their contents an '
  + 'offence. Only switch this on if the law where this server is allows it — it’s your decision as the server’s owner.',
   'the aircraft warning is Stuart’s wording');
ok(P.AVDATA_PUBLIC_NOTICE === TR.AVDATA_PUBLIC_NOTICE && P.OFFBAND_PUBLIC_NOTICE === TR.OFFBAND_PUBLIC_NOTICE, 'page and app: the same warnings');
ok(!/aircraft/i.test(TR.OFFBAND_PUBLIC_NOTICE), 'the off-band rows’ warning does not say “aircraft”');
for (const k of Object.keys(TR.TEXT_REACH))
  ok(P.TEXT_REACH[k] && P.TEXT_REACH[k].note === TR.TEXT_REACH[k].note && P.TEXT_REACH[k].warning === TR.TEXT_REACH[k].warning
     && JSON.stringify(P.TEXT_REACH[k].rows) === JSON.stringify(TR.TEXT_REACH[k].rows) && P.TEXT_REACH[k].legacy === TR.TEXT_REACH[k].legacy,
     `TEXT_REACH.${k}: page and app the same (rows, tokens, note, warning)`);
ok(Object.keys(P.TEXT_REACH).sort().join() === Object.keys(TR.TEXT_REACH).sort().join() && Object.keys(TR.TEXT_REACH).sort().join() === 'ale,avtext,dvsig,paging,tones',
   'five groups: aircraft (ACARS, VDL2, HFDL), ALE, 5-tone, DV ID, and (b104) the paging decoder itself — LoRa is not one (a public channel)');
ok(P.PAGING_NOTICE === TR.PAGING_NOTICE && /Off: nobody can run it, you included/.test(TR.PAGING_NOTICE) && /nobody else sees any trace/.test(TR.PAGING_NOTICE),
   'the paging decoder’s note: page and app the same; Off = nobody (the owner too); Admin only = no trace for anybody else');
ok(TR.TEXT_REACH.paging.warning === TR.OFFBAND_PUBLIC_NOTICE && TR.TEXT_REACH.paging.rows.length === 1,
   'paging: ONE choice (no separate POCSAG / FLEX text rows), the general legal warning before Everybody');
ok(lvPaging('') === 0 && lvPaging('paging+owner') === 1 && lvPaging('paging+owner,paging+public') === 2, 'paging: default Off; paging+owner Admin only; + paging+public Everybody');

console.log('── reading: old configs read as they did ──');
const lv = (csv: string, key: string, row: string) => {
  const x = TR.textReachLevel(key, row, csv), y = pageLevel(csv, key, row);
  if (x !== y) console.log(`      page ${y} ≠ app ${x} for ${key}.${row} in "${csv}"`);
  return x === y ? x : -1;
};
for (const r of ['acars', 'vdl2', 'hfdl']) {
  ok(lv('', 'avtext', r) === 0, `nothing: ${r} Off`);
  ok(lv('avdata+text', 'avtext', r) === 1, `the old one switch "avdata+text" alone: ${r} Admin only`);
}
ok(lv('avdata+text,vdl2+public,vdl2+text', 'avtext', 'acars') === 0 && lv('avdata+text,vdl2+public,vdl2+text', 'avtext', 'vdl2') === 2,
   'any row’s own token present: the legacy switch is not read (ACARS Off, VDL2 Everybody)');
ok(lv('hfdl+public', 'avtext', 'hfdl') === 2, 'a row’s public token alone reads Everybody');
for (const [k, old] of [['ale', 'ale+amd'], ['tones', 'tones+digits'], ['dvsig', 'dvsig+ids']]) {
  ok(lv(old, k, k) === 1, `"${old}" alone (every existing server): Admin only, as before`);
  ok(lv(`${old},${k}+public`, k, k) === 2, `"${old},${k}+public": Everybody`);
  ok(lv('', k, k) === 0, `${k}: nothing = Off`);
}

console.log('── writing: page and app write the same list ──');
const both = (csv: string, key: string, row: string, l: 0 | 1 | 2) => {
  const x = sorted(TR.textReachSet(csv, key, row, l)), y = pageSet(csv, key, row, l);
  if (x !== y) console.log(`      page "${y}" ≠ app "${x}"`);
  return x === y ? x : '≠';
};
ok(both('wfm,avdata+text', 'avtext', 'acars', 2) === sorted('wfm,acars+text,acars+public,vdl2+text,hfdl+text,avdata+text'),
   'old switch → ACARS Everybody: VDL2 and HFDL stay Admin only, and the legacy word stays for an older server (Admin only on all)');
ok(both('acars+text,acars+public,vdl2+text,hfdl+text,avdata+text', 'avtext', 'acars', 1) === 'avdata+text', 'every row Admin only: written as the one old word');
ok(both('avdata+text', 'avtext', 'hfdl', 0) === sorted('acars+text,vdl2+text'), 'HFDL Off: the legacy word goes (an older server must not show HFDL text)');
ok(both('acars+text', 'avtext', 'acars', 0) === '', 'the last row Off: nothing left');
ok(both('nfm,tones+digits', 'tones', 'tones', 2) === sorted('nfm,tones+digits,tones+public'), '5-tone Everybody: both words (an older server reads Admin only)');
ok(both('ale+amd,ale+public', 'ale', 'ale', 1) === 'ale+amd', 'ALE back to Admin only');
ok(both('dvsig+ids', 'dvsig', 'dvsig', 0) === '', 'DV ID Off');
for (const [k, row] of [['avtext', 'vdl2'], ['ale', 'ale'], ['tones', 'tones'], ['dvsig', 'dvsig']] as const)
  for (const l of [0, 1, 2] as const) ok(TR.textReachLevel(k, row, TR.textReachSet('usb', k, row, l)) === l, `${k}.${row}: set ${l} reads back ${l}`);

console.log('── the screens: rows, ALL ON, the reach entries ──');
const sms = read('src/screens/ServerModeScreen.tsx');
for (const [id, key] of [['avdata+text', 'avtext'], ['ale+amd', 'ale'], ['tones+digits', 'tones'], ['dvsig+ids', 'dvsig'], ['paging+owner', 'paging']]) {
  const pr = new RegExp(`\\{ id: "${id.replace('+', '\\+')}", [^}]*on: true, reach: "${key}" \\}`);
  const ar = new RegExp(`\\{ id: '${id.replace('+', '\\+')}', [^}]*on: true, reach: '${key}' \\}`);
  ok(pr.test(page) && ar.test(sms), `${id}: a reach row (on: true — ALL ON / ALL OFF never touch it) on the page and in the app`);
}
const listOf = (src: string, head: string) => { const s0 = src.indexOf(head); return src.slice(s0, src.indexOf('\n];', s0)); };
ok(!listOf(page, 'const BLOCKABLE = [').includes('(to you only)') && !listOf(sms, 'const BLOCKABLE: ModeEntry[] = [').includes('(to you only)'),
   'no switch says “(to you only)” any more');
ok(/plain = m => !m\.on && !m\.node/.test(page) && /filter\(\(m\) => !m\.on && !m\.node\)/.test(sms), 'ALL ON / ALL OFF skip "on" rows (page and app)');
ok(/if \(m\.reach\) return textReachHtml\(m\);/.test(page) && /if \(m\.reach\) return \(\s*<TextReachChoice/.test(sms), 'both draw a reach row with the one helper');
ok(/Show it to everybody/.test(page) && /data-reach-yes/.test(page) && !/confirm\(g\.warning/.test(page), 'the page: Everybody waits for its own confirm step (no confirm())');
ok(sms.includes('Alert.alert(`Show to everybody?`, `${name}\\n\\n${g.warning}`'), 'the app: Everybody asks first, the warning in the question');
const reach = read('android/app/src/main/cpp/vibe_decoder_reach.h');
for (const t of TR.textReachTokens()) ok(new RegExp(`\\{"${t.replace('+', '\\+')}",\\d+,true\\}`).test(reach), `${t}: an option in the server's table`);

console.log('── the page’s control, in a DOM (jsdom): Everybody only after its own confirm ──');
{
  const dom = new JSDOM('<!DOCTYPE html><div id="modeBlockList"></div>');
  const e1 = page.indexOf('function esc(t) {'), e2 = page.indexOf('\n}\n', e1) + 3;
  const r = { blockedModes: 'wfm,avdata+text' };
  const ctx: any = { document: dom.window.document, radio: () => r, capMode: () => true, summaries: 0 };
  vm.createContext(ctx);
  vm.runInContext(page.slice(e1, e2) + '\nfunction modeOwnerSet() { return new Set(String(radio().blockedModes || "").split(/[,;\\s]+/).filter(Boolean).map(t => t.toLowerCase())); }\n'
    + 'function modeBlockSummary() { summaries++; }\n' + page.slice(a, page.indexOf('function textReachSummary', b)), ctx);
  const host = dom.window.document.getElementById('modeBlockList')!;
  host.innerHTML = vm.runInContext('textReachHtml({ id: "avdata+text", label: "Aircraft message text (ACARS, VDL2, HFDL)", on: true, reach: "avtext" })', ctx);
  vm.runInContext('textReachWire(document.getElementById("modeBlockList"))', ctx);
  const radio = (src: string, v: number) => host.querySelector(`input[data-reach-src="${src}"][value="${v}"]`) as any;
  const box = host.querySelector('[data-reach-confirm="avtext"]')!;
  ok(radio('acars', 1)?.checked && radio('vdl2', 1)?.checked && radio('hfdl', 1)?.checked, 'drawn from an old config: Admin only on ACARS, VDL2 and HFDL');
  ok(host.textContent!.includes(TR.AVDATA_PUBLIC_NOTICE.replace(/\u2019/g, '’')) || host.textContent!.includes(TR.AVDATA_PUBLIC_NOTICE), 'the warning is on the page beside the choice');
  const pick = (el: any) => { el.checked = true; el.dispatchEvent(new dom.window.Event('change')); };
  pick(radio('vdl2', 2));
  ok(!box.classList.contains('hide') && r.blockedModes === 'wfm,avdata+text' && radio('vdl2', 1).checked, 'Everybody: the confirm (with the warning) shows, nothing chosen yet');
  (host.querySelector('[data-reach-no="avtext"]') as any).click();
  ok(box.classList.contains('hide') && r.blockedModes === 'wfm,avdata+text', 'Cancel: nothing changed');
  pick(radio('vdl2', 2));
  (host.querySelector('[data-reach-yes="avtext"]') as any).click();
  ok(sorted(r.blockedModes) === sorted('wfm,acars+text,vdl2+text,vdl2+public,hfdl+text,avdata+text') && radio('vdl2', 2).checked,
     `“Show it to everybody”: VDL2 Everybody, the rest kept (${r.blockedModes})`);
  pick(radio('hfdl', 0));
  ok(sorted(r.blockedModes) === sorted('wfm,acars+text,vdl2+text,vdl2+public') && box.classList.contains('hide'), `Off at once, no confirm (${r.blockedModes})`);
}

console.log(`\ntest_text_reach: ${pass} passed, ${fail} failed`);
process.exit(fail ? 1 : 0);
