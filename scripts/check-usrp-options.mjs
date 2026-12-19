// ★★★ THE USRP's OWNER OPTIONS AND ITS RADIO AGC — HWINFO → CONTROLS, from fake capability objects (V12, 2026-11-02).
// No radio here, so the three places that draw them are driven from the shapes the server writes:
//   1. the Setup page (usrpOptsHtml / usrpImgHtml in vibe_setup_page.h): a choice the radio did not report is not drawn;
//   2. every option key the server writes (vibe_usrp_caps.h capsJson) is read by the page, and the AGC keys by the app
//      panel and the web client;
//   3. the web client's RADIO AGC switch is drawn only when the radio accepted AGC, and says it is not VibeSDR's AGC.
//   node scripts/check-usrp-options.mjs
import { readFileSync } from 'node:fs';
const root = new URL('..', import.meta.url).pathname;
const read = (p) => readFileSync(root + p, 'utf8');
let fails = 0;
const ok = (c, what) => { console.log(`   ${c ? 'ok  ' : 'FAIL'} ${what}`); if (!c) fails++; };

const page = read('android/app/src/main/cpp/vibe_setup_page.h');
const grab = (name) => { const m = page.match(new RegExp(`function ${name}\\([^)]*\\) \\{[\\s\\S]*?\\n\\}`)); ok(!!m, `setup page has ${name}()`); return m ? m[0] : ''; };
const src = ['usrpOptsHtml', 'usrpImgGuess', 'usrpImgSize', 'usrpImgHtml'].map(grab).join('\n');
const names = page.match(/const USRP_IMG_NAMES = \[[^\]]*\];/);
ok(!!names, 'setup page lists UHD\'s image names');
// eslint-disable-next-line no-new-func
const f = new Function(`${names ? names[0] : ''}\n${src}\nreturn { usrpOptsHtml, usrpImgGuess, usrpImgHtml, USRP_IMG_NAMES };`)();

// ── 1. the options card ──
const off = f.usrpOptsHtml(null, {});
ok(!/<select|<input/.test(off) && /while this radio is running/.test(off), 'radio not running: no control, and the page says when they appear');
const bare = f.usrpOptsHtml({ driver: 'usrp', clockSources: [], timeSources: [], gpsdo: false, dcOffset: false, iqBalance: false }, {});
ok(!/<select|<input/.test(bare) && /reported no/.test(bare), 'a radio that reported nothing: nothing drawn, said so');
const b210 = { driver: 'usrp', clockSources: ['internal', 'external'], timeSources: ['internal', 'external'], clock: 'external',
               refLocked: false, gpsdo: false, dcOffset: true, dcOffsetOn: true, iqBalance: true, iqBalanceOn: true,
               rxBwRange: [200000, 56000000], rxBwChoices: [200000, 1000000, 5000000, 56000000], rxBwAuto: true, rxBwHz: 2400000 };
const h = f.usrpOptsHtml(b210, { usrpClock: 'external', usrpDcOffset: false, usrpRxBw: 5000000 });
ok(/id="usrpClock"/.test(h) && /id="usrpTime"/.test(h), 'clock and time selectors drawn from the radio\'s lists');
ok(!/value="gpsdo"/.test(h), 'no GPSDO fitted → no GPSDO choice');
ok(/<option value="external" selected>/.test(h), 'the saved clock is selected');
ok(/NOT locked/.test(h), 'an unlocked external reference is said');
ok(/id="usrpDcOffset"(?![^>]*checked)/.test(h) && /id="usrpIqBalance"[^>]*checked/.test(h), 'corrections: the saved OFF and the default ON');
ok(/id="usrpRxBw"/.test(h) && /<option value="5000000" selected>/.test(h) && /AUTO/.test(h), 'bandwidth: AUTO + the radio\'s choices, the saved one selected');
const withG = f.usrpOptsHtml({ ...b210, clockSources: ['internal', 'external', 'gpsdo'], gpsdo: true, gpsLocked: true }, {});
ok(/value="gpsdo"/.test(withG) && /GPS locked/.test(withG), 'a GPSDO fitted: offered, and its lock shown');
const noBw = f.usrpOptsHtml({ ...b210, rxBwRange: undefined, rxBwChoices: [] }, {});
ok(!/id="usrpRxBw"/.test(noBw), 'a trivial bandwidth range (none published) = no bandwidth control');
const oneClk = f.usrpOptsHtml({ ...b210, clockSources: [], timeSources: [] }, {});
ok(!/id="usrpClock"/.test(oneClk) && !/id="usrpTime"/.test(oneClk), 'no clock choice reported = no selector');
const note = f.usrpOptsHtml({ ...b210, optionsNote: 'this radio has no GPSDO fitted' }, {});
ok(/no GPSDO fitted/.test(note), 'a refusal from the radio is shown in words');
const xss = f.usrpOptsHtml({ ...b210, optionsNote: '<img src=x onerror=alert(1)>' }, {});
ok(!/<img/.test(xss), 'radio-supplied text is escaped');
ok(/\.\.\.\(drv === "usrp" \? usrpCollect\(\) : \{\}\)/.test(page), 'the save sends the USRP options only for a USRP');
const coll = grab('usrpCollect');
for (const k of ['usrpClock', 'usrpTime', 'usrpDcOffset', 'usrpIqBalance', 'usrpRxBw'])
  ok(new RegExp(`if \\(\\$\\("${k}"\\)\\)`).test(coll), `usrpCollect sends ${k} only when it is drawn`);

// ── the image section ──
ok(f.usrpImgGuess('USRP B200mini') === 'usrp_b200mini_fpga.bin' && f.usrpImgGuess('USRP B210') === 'usrp_b210_fpga.bin'
   && f.usrpImgGuess('Ettus USRP B200/B210 (31A0B7C)') === 'usrp_b210_fpga.bin', 'the file name a radio needs, from what it calls itself');
const img = f.usrpImgHtml({ dir: '/etc/vibeserver/uhd-images', files: [{ name: 'usrp_b210_fpga.bin', bytes: 5207532, mtime: 1, kind: '7-series (Kintex/Artix) image — for clone boards' }] },
                          'This board needs its maker\'s FPGA image — upload usrp_b210_fpga.bin', 'USRP B210', null);
ok(/usrp_b210_fpga\.bin/.test(img) && /7-series/.test(img) && /Remove/.test(img), 'the owner\'s file is listed with its kind and a Remove button');
ok(/not running: This board needs its maker/.test(img), 'why the radio is not running is shown on its card');
ok(/Use this computer's UHD images/.test(img), 'the "use this computer\'s UHD images" action is there');
const scan = f.usrpImgHtml({ files: [] }, '', 'USRP B210', { systemDirs: ['/usr/share/uhd/images'], system: [
  { from: 0, dir: '/usr/share/uhd/images', name: 'usrp_b210_fpga.bin', bytes: 5207532, mtime: 1, same: false, kind: '7-series' },
  { from: 0, dir: '/usr/share/uhd/images', name: 'usrp_b200_fw.hex', bytes: 514346, mtime: 1, same: true, kind: 'FX3 firmware' }] });
ok(/differs from VibeServer/.test(scan) && /usrpImgAdopt\(0, 'usrp_b210_fpga\.bin'\)/.test(scan), 'a system file that differs can be used');
ok(!/usrpImgAdopt\(0, 'usrp_b200_fw\.hex'\)/.test(scan), 'one identical to ours is not offered');
ok(f.USRP_IMG_NAMES.length === 5 && f.USRP_IMG_NAMES.every((n) => /^usrp_b2\d\d(mini)?_(fpga\.bin|fw\.hex)$/.test(n)), 'the page offers only UHD\'s names');
const caps = read('android/app/src/main/cpp/vibe_usrp_caps.h');
for (const n of f.USRP_IMG_NAMES) ok(caps.includes(`"${n}"`), `the server accepts ${n} too`);

// ── 2. every option key written is read ──
const capsJson = caps.slice(caps.indexOf('inline std::string capsJson'));
for (const k of ['clockSources', 'timeSources', 'clock', 'time', 'refLocked', 'gpsdo', 'gpsLocked', 'dcOffset', 'dcOffsetOn',
                 'iqBalance', 'rxBwRange', 'rxBwChoices', 'rxBwHz', 'optionsNote']) {
  ok(capsJson.includes(`\\"${k}\\"`) || capsJson.includes(`("${k}"`), `server writes radio.${k}`);
  ok(new RegExp(`rc\\.${k}\\b`).test(src), `setup page reads radio.${k}`);
}
const panel = read('src/components/LocalHardwarePanel.tsx');
const web = read('web/client/src/main.ts');
ok(/p\.radio\?\.hwAgc/.test(panel) && /p\.radio\?\.agcOn/.test(panel), 'app panel: the radio AGC switch from hwAgc / agcOn');
ok(/p\.radio\?\.clockSources/.test(panel), 'app panel: the reference shown only when the radio has a choice');

// ── 3. the web client's RADIO AGC ──
const fn = web.match(/function applyUsrpCaps\([\s\S]*?\n\}/);
ok(!!fn, 'web client has applyUsrpCaps()');
ok(fn && /row\.hidden = !caps\?\.hwAgc/.test(fn[0]), 'web: RADIO AGC drawn only when the radio accepted AGC');
ok(fn && /setHwGain\(0, true\)/.test(fn[0]), 'web: ON = the AUTO end on the wire, as the app sends');
ok(/if \(isUsrp\) \{ applyUsrpCaps\(caps\)/.test(web), 'web: applied for a USRP only');
const html = read('web/client/index.html');
// ★★ 12-19 the switch PRESSED, from the page's own function (Stuart's B210: the slider at 76 dB, VibeAGC holding 40 — AGC off
//    would have sent 76). OFF must send the gain the radio is at; the name follows the loop that runs.
{
  const ts = (await import('typescript')).default;
  const js = ts.transpile(fn[0], { target: ts.ScriptTarget.ES2022, module: ts.ModuleKind.ESNext });
  const press = (caps, gainNow, slider, locked = false) => {
    const sent = [], pills = [], cls = new Set(), lab = { textContent: '' };
    const btn = { title: '', textContent: '', onclick: null, classList: { contains: (c) => cls.has(c), toggle: (c, on) => { on ? cls.add(c) : cls.delete(c); } } };
    const row = { hidden: false, querySelector: () => lab };
    const document = { getElementById: (id) => (id === 'usrpAgcRow' ? row : id === 'usrpAgc' ? btn : null) };
    new Function('document', 'spec', 'hwGains', 'hwGainNow', 'hwAgcLocked', 'radioCaps', 'showPill', '$', 'caps', `${js}\napplyUsrpCaps(caps);`)(
      document, { setHwGain: (g, auto) => sent.push([g, auto]) }, Array.from({ length: 77 }, (_, i) => i * 10), gainNow, locked, caps,
      (m) => pills.push(m), () => ({ value: String(slider) }), caps);
    btn.onclick();
    return { sent, pills, name: lab.textContent };
  };
  const V = { driver: 'usrp', hwAgc: true, agcOn: true, vibeAgc: true };
  // the slider on each hwinfo
  const main = read('web/client/src/main.ts');
  const live = main.match(/function vibeLiveGain\([\s\S]*?\n}\n/), idxFn = main.match(/function nearestGainIdx\([\s\S]*?\n}\n/);
  ok(!!live && !!idxFn && (main.match(/vibeLiveGain\(radio/g) || []).length === 2, 'web: the slider follows on every hwinfo, and after a rebuild');
  const slide = (caps, gainNow, agc, was = '76.0 dB') => {
    const g = { value: '76', max: '76' }, val = { textContent: was }, gains = Array.from({ length: 77 }, (_, i) => i * 10);
    new Function('document', 'setText', 'hwGains', 'caps', 'gains', 'agc', 'gainNow', `${ts.transpile(idxFn[0] + live[0], { target: ts.ScriptTarget.ES2022 })}\nvibeLiveGain(caps, gains, agc, gainNow);`)(
      { getElementById: (id) => (id === 'gain' ? g : val) }, (el, t) => { el.textContent = t; }, gains, caps, gains, agc, gainNow);
    return `${g.value}|${val.textContent}`;
  };
  ok(slide(V, 400) === '40|40.0 dB · AGC', 'web: VibeAGC at 40: the slider stands at 40, not 76');
  ok(slide({ ...V, agcOn: false }, 400) === '76|76.0 dB', 'web: a hand-set slider is never moved under the finger');
  ok(slide({ ...V, vibeAgc: false }, -1) === '76|76.0 dB', 'web: an older server reports no figure: nothing is claimed');
  ok(slide({ driver: 'rtl' }, 290, true) === '29|29.0 dB · AGC', 'web: an RTL-SDR under VibeAGC: the slider follows too');
  ok(slide({ driver: 'rtl' }, 290, false) === '76|76.0 dB', 'web: an RTL-SDR by hand: the slider is left alone');
  ok(slide({ driver: 'rtl' }, 290, false, '30.0 dB · AGC') === '29|29.0 dB', 'web: AGC just went off: the figure it stopped at, without "AGC"');
  ok(slide({ driver: 'sdrplay' }, 290, true) === '76|76.0 dB', 'web: other radios are not touched');
  {  // the RTL's own AUTO button, pressed
    const oc = main.match(/gainAuto\.onclick = \(\) => \{[\s\S]*?\n  \};/);
    const sent = [], cls = new Set(['on']), gainAuto = { classList: { contains: (c) => cls.has(c), toggle: (c, on) => { on ? cls.add(c) : cls.delete(c); } } };
    new Function('gainAuto', 'spec', 'hwGains', 'hwGainNow', 'hwAgcLocked', '$', ts.transpile(oc?.[0] ?? '', { target: ts.ScriptTarget.ES2022 }))(
      gainAuto, { setHwGain: (g, auto) => sent.push([g, auto]) }, [0, 100, 496], 290, false, () => ({ value: '2', disabled: true }));
    gainAuto.onclick();
    ok(JSON.stringify(sent) === '[[290,false]]', `web: an RTL-SDR's AGC off keeps 29.0 dB, not the slider's 49.6 (sent ${JSON.stringify(sent)})`);
  }
  const off = press(V, 400, 76);
  ok(off.sent.length === 1 && off.sent[0][0] === 400 && off.sent[0][1] === false, `web: AGC off keeps the radio's 40.0 dB, not the slider's 76 (sent ${JSON.stringify(off.sent)})`);
  ok(off.name === 'VibeAGC', 'web: a USRP under VibeAGC names it');
  const old = press({ ...V, vibeAgc: undefined }, -1, 30);
  ok(old.name === 'RADIO AGC' && old.sent[0][0] === 300, 'web: an older server: RADIO AGC, and the slider\'s gain (it reports none)');
  ok(press({ ...V, agcOn: false }, 300, 30).sent[0][1] === true, 'web: ON asks for AUTO');
  const lk = press(V, 400, 76, true);
  ok(lk.sent.length === 0 && /VibeAGC/.test(lk.pills[0] || ''), 'web: the owner\'s lock: nothing sent, and it says why');
}
ok(/id="usrpCtls" hidden/.test(html) && /not VibeSDR's AGC/.test(html), 'web: the radio\'s own AGC (older servers) is not called VibeSDR\'s');
ok(/body\.askLocked #usrpCtls/.test(html) && /#usrpCtls/.test(web.match(/ASK_SHIELD_SEL = [^;]*;/)[0]), 'web: shielded with the other receiver settings');

// ★★★ recv() TAKES THE BUFFER ITSELF (2026-11-03, the first real B210): uhd::ref_vector's one-pointer constructor takes
//     its argument AS the buffer, so recv(&ptr, …) wrote samples over the receive thread's stack. Never the address of a
//     pointer, in any recv() call.
{
  const us = read('android/app/src/main/cpp/usrp_source.cpp').replace(/\/\*[\s\S]*?\*\/|\/\/.*$/gm, '');
  const bad = us.match(/recv\(\s*&/g) || [];
  ok(bad.length === 0 && /recv\(\s*bp\b/.test(us), `usrp_source.cpp: every recv() is given the buffer itself, never &pointer (${bad.length} bad)`);
}

console.log(fails ? `\n${fails} FAILED` : '\nall USRP option checks pass');
process.exit(fails ? 1 : 0);
