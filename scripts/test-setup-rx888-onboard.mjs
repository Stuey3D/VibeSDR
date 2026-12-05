// test-setup-rx888-onboard.mjs — ★★★ b101 RX888 ONBOARDING + DECODE BY FAMILY on the Setup page (Stuart 12-02).
// The page's own functions, lifted out of vibe_setup_page.h and driven with fake benchmarks — no browser, no radio, silent:
//   1. the preset's values (locked range, ADC 64.8 MS/s = span 0–32.4 MHz, RF centre 16.2 MHz, VibeAGC on + locked) and
//      the figures main.cpp forces for an RX888 (the same centre and rate, so the two cannot disagree);
//   2. the banner's gate: suggested (tap = apply) ONLY when the wide benchmark kept up at 32.4 MS/s; otherwise it says what
//      the benchmark recommends instead, and the preset stays (the benchmark sets the default, never hides);
//   3. the 129.6 MS/s confirm: its words (heat, damage without stronger cooling, forum threads), and the rate list's words;
//   4. "Not recommended" (Decode everything, each family, the chosen total): from the benchmark's CPU figures and the slots,
//      with the reason in CPU %; unmeasured = no badge;
//   5. the markup: drawn only for driver "rx888", the 129.6 confirm wired in the capture phase, "(test build)" gone.
//   node scripts/test-setup-rx888-onboard.mjs
import { readFileSync } from 'node:fs';
const root = new URL('..', import.meta.url).pathname;
const page = readFileSync(root + 'android/app/src/main/cpp/vibe_setup_page.h', 'utf8');
const mainCpp = readFileSync(root + 'vibeserver/main.cpp', 'utf8');
let fails = 0, passes = 0;
const ok = (c, what) => { console.log(`   ${c ? 'ok  ' : 'FAIL'} ${what}`); c ? passes++ : fails++; };
const grab = (name) => { const m = page.match(new RegExp(`function ${name}\\([^)]*\\) \\{[\\s\\S]*?\\n\\}`)); ok(!!m, `setup page has ${name}()`); return m ? m[0] : ''; };
const konst = (name) => { const m = page.match(new RegExp(`const ${name} = \\{[\\s\\S]*?\\};`)); ok(!!m, `setup page has ${name}`); return m ? m[0] : ''; };
const src = [konst('BG_FAM_ROWS'), ...['rx888PresetValues', 'rx888PresetMatches', 'rx888RateLabel', 'rx888WideConfirmText', 'rx888Verdict',
  'rx888BannerHtml', 'bgPlanCost', 'rx888LimitedRate', 'rx888LinkHtml', 'usrpLinkHtml', 'autoStepDownHtml'].map(grab)].join('\n');
const esc = (t) => String(t).replace(/[&<>"]/g, (c) => ({ '&': '&amp;', '<': '&lt;', '>': '&gt;', '"': '&quot;' }[c]));
// eslint-disable-next-line no-new-func
const f = new Function('esc', `${src}\nreturn { rx888PresetValues, rx888PresetMatches, rx888RateLabel, rx888WideConfirmText, rx888Verdict, rx888BannerHtml, bgPlanCost, rx888LimitedRate, rx888LinkHtml, usrpLinkHtml, autoStepDownHtml };`)(esc);

console.log('── 1. the preset ──');
const p = f.rx888PresetValues();
ok(p.mode === 'locked' && p.rate === 32400000 && p.adcHz === 64800000 && p.lockFreqKhz === 16200, 'locked range, complex 32.4 MS/s (ADC 64.8), centre 16 200 kHz');
ok(p.loMHz === 0 && p.hiMHz === 32.4 && p.agcLock === 1 && p.rtlAgc === true, 'span 0–32.4 MHz, VibeAGC on and locked');
ok(p.rate === p.adcHz / 2 && p.lockFreqKhz * 1e3 === p.adcHz / 4, 'the server\'s own rule: rate = ADC/2, centre = ADC/4');
ok(/o\.rate = adc \/ 2\.0; o\.lockRate = adc \/ 2\.0; o\.lockFreq = adc \/ 4\.0;/.test(mainCpp), 'main.cpp still forces the same centre and rate for an RX888');
ok(f.rx888PresetMatches({ mode: 'locked', agcLock: 1 }, '32400000', '16200'), 'matches: the button reads "on"');
ok(!f.rx888PresetMatches({ mode: 'locked', agcLock: 0 }, '32400000', '16200'), 'AGC lock off: not the preset');
ok(!f.rx888PresetMatches({ mode: 'locked', agcLock: 1 }, '64800000', '32400'), '129.6 MS/s: not the preset');

console.log('── 2. the banner\'s gate (the wide benchmark at 32.4 MS/s) ──');
const SER = '0009070201012B2F';
const cap = (hz, okk, pct) => ({ rates: [{ hz, lockedOk: okk, lockedHottestPct: pct, perListenerPct: 1 }] });
const vOk = f.rx888Verdict({ wide: { [SER]: { capture: cap(32400000, true, 41), usb: { ok: true } } } }, SER);
ok(vOk.state === 'ok' && vOk.pct === 41, 'the RX888\'s own wide run kept up: ok (41 %)');
const bOk = f.rx888BannerHtml(vOk);
ok(bOk.go && /0–64 MHz SDR detected/.test(bOk.html) && /Suggested: <b>Locked range, 0–32 MHz, 16\.2 MHz centre<\/b>/.test(bOk.html),
   'banner: "0–64 MHz SDR detected — suggested: Locked range, 0–32 MHz, 16.2 MHz centre", tappable');
const vSlow = f.rx888Verdict({ wide: { [SER]: { capture: cap(32400000, false, 96), usb: { ok: true } } } }, SER);
const bSlow = f.rx888BannerHtml(vSlow);
ok(vSlow.state === 'slow' && !bSlow.go && /not suggested on this machine/.test(bSlow.html) && /96% of a core/.test(bSlow.html),
   'too slow: NOT suggested, says the measured 96 %');
ok(/faster machine/.test(bSlow.html) && /Decode everything<\/b> off/.test(bSlow.html) && /preset below still applies/.test(bSlow.html),
   '…says what it recommends instead, and the preset stays');
const vUsb = f.rx888Verdict({ wide: { [SER]: { capture: cap(32400000, true, 30), usb: { ok: false, why: '97.10 % delivered' } } } }, SER);
ok(vUsb.state === 'usb' && !f.rx888BannerHtml(vUsb).go && /USB&nbsp;3 port/.test(f.rx888BannerHtml(vUsb).html), 'USB bus dropped samples: not suggested, a USB 3 port recommended');
const vNot = f.rx888Verdict({ wide: {} }, SER), bNot = f.rx888BannerHtml(vNot);
ok(vNot.state === 'unmeasured' && !bNot.go && /Run the wide benchmark/.test(bNot.html) && /data-rxgo="bench"/.test(bNot.html), 'not measured: not suggested, a link to run the wide benchmark');
ok(f.rx888Verdict(null, SER).state === 'unmeasured', 'no benchmark at all: unmeasured');
const vOther = f.rx888Verdict({ wide: { usrp1: { capture: cap(32000000, true, 50) } } }, SER);
ok(vOther.state === 'ok', 'a USRP measured at 32 MS/s on this machine counts (the same work, within 1 MS/s)');
ok(f.rx888Verdict({ wide: { usrp1: { capture: cap(16000000, true, 20) } } }, SER).state === 'unmeasured', '…16 MS/s does not');
ok(f.rx888Verdict({ capture: cap(32400000, false, 88) }, SER).state === 'slow', 'an older quick result\'s capture block counts too');
ok(!/<img/.test(f.rx888BannerHtml({ state: 'usb', why: '<img src=x>' }).html), 'benchmark text is escaped');

console.log('── 3. 129.6 MS/s ──');
const t = f.rx888WideConfirmText();
ok(/very hot/.test(t) && /damage/.test(t) && /stronger cooling/.test(t) && /forums/.test(t) && /anyway\?$/.test(t), 'the confirm: very hot, may damage it without stronger cooling, forum threads, "…anyway?"');
ok(/64\.8 MS\/s \(0–32\.4 MHz\) covers all of HF/.test(t), '…and names the recommended rate');
ok(/ADC 64\.8 MS\/s \(recommended\)/.test(f.rx888RateLabel(32400000)) && /ADC 129\.6 MS\/s \(advanced: runs very hot\)/.test(f.rx888RateLabel(64800000))
   && f.rx888RateLabel(2400000) === '', 'the rate list: span + ADC rate words for the RX888 only');
ok(/sel\.addEventListener\("change", \(e\) => \{[\s\S]*?rx888WideConfirmText\(\)\)\) \{[\s\S]*?e\.stopImmediatePropagation\(\);[\s\S]*?\}, true\);/.test(page),
   'the confirm runs in the CAPTURE phase and a cancel stops the other listeners');
ok(/RX888_RATE_PREV = rateSel\.value;/.test(page), 'the rate drawn from the radio is what a cancel goes back to');
ok(/32&nbsp;MHz low-pass filter in front of it keeps 10&nbsp;m and 12&nbsp;m clean/.test(page), 'the 10 / 12 m alias note is still in the RX888 card');

console.log('── 4. "Not recommended" ──');
const bench = (pcts, cores) => ({ cores, rows: Object.entries(pcts).map(([id, pct]) => ({ id, pct, grade: 'green' })) });
const ev = [{ id: 'dsc', decoders: 6, vfos: 6 }, { id: 'band', decoders: 12, vfos: 12 }, { id: 'hfdl', decoders: 105, vfos: 13 }, { id: 'wefax', decoders: 67, vfos: 9 }];
const fast = f.bgPlanCost(ev, bench({ dec_dsc: 0.3, dec_ft8band: 2, dec_cwskim: 1, dec_hfdl: 0.8, dec_wefax: 0.4 }, 16), 128);
ok(fast.measured && !fast.notRec && fast.reason === '' && fast.decoders === 190 && fast.vfos === 40, 'a 16-core box: fits, no badge (190 decoders in 40 VFOs)');
ok(Math.round(fast.corePct) === Math.round(6 * 0.3 + 12 * 3 + 105 * 0.8 + 67 * 0.4), 'the estimate: each family\'s decoders × its rows\' % of a core');
const pi = f.bgPlanCost(ev, bench({ dec_dsc: 3, dec_ft8band: 20, dec_cwskim: 8, dec_hfdl: 6, dec_wefax: 4 }, 4), 64);
ok(pi.notRec && /Not recommended on this box: by the benchmark’s figures it needs about \d+% of one core, and this box keeps about 210% \(4 cores, one left for the radio\)/.test(pi.reason) && /still runs/.test(pi.reason),
   'a Pi: Not recommended, the reason in CPU % from the benchmark, and it still runs');
const slots = f.bgPlanCost(ev, bench({ dec_dsc: 0.1 }, 16), 20);
ok(slots.notRec && /needs 40 decoder slots and this server has 20/.test(slots.reason), 'more VFOs than decoder slots: Not recommended, said why');
const none = f.bgPlanCost(ev, null, 0);
ok(!none.measured && !none.notRec, 'no benchmark: no badge (the summary asks for the quick benchmark instead)');
ok(f.bgPlanCost([{ id: 'dsc', decoders: 0, vfos: 0 }], bench({ dec_dsc: 99 }, 1), 1).notRec === false, 'a family with nothing in range costs nothing');

console.log('── 4b. a USB 2 link (b101: limited rates, said) ──');
{
  const lim = { driver: 'rx888', rx888: { linkLimited: true, adcRates: [16200000, 8100000], rateNote: 'This RX888 is connected at USB 2, ... fit an 8 MHz low-pass filter', stepNote: '' } };
  const full = { driver: 'rx888', rx888: { linkLimited: false, adcRates: [64800000, 129600000] } };
  ok(f.rx888LimitedRate(lim) === 8100000 && f.rx888LimitedRate(full) === 0 && f.rx888LimitedRate(null) === 0, 'the limited rate: the fastest reduced one (complex 8.1 MS/s), none on USB 3');
  const pl = f.rx888PresetValues(8100000);
  ok(pl.rate === 8100000 && pl.adcHz === 16200000 && pl.lockFreqKhz === 4050 && pl.hiMHz === 8.1 && pl.limited === true, 'the preset on USB 2: complex 8.1 MS/s, ADC 16.2, centre 4 050 kHz, 0–8.1 MHz');
  ok(f.rx888PresetValues(0).rate === 32400000 && f.rx888PresetValues().rate === 32400000, '…and unchanged without a limit');
  ok(f.rx888PresetMatches({ mode: 'locked', agcLock: 1 }, '8100000', '4050', 8100000) && !f.rx888PresetMatches({ mode: 'locked', agcLock: 1 }, '32400000', '16200', 8100000), 'matches the limited preset, not the full one, on USB 2');
  // ★★ b101 rate-step: offered on USB 3 too (Stuart 12-05 "offer all rates") — labelled as CPU savers, the filter in the label
  ok(/ADC 16\.2 MS\/s \(CPU saver; needs an 8 MHz low-pass filter\)/.test(f.rx888RateLabel(8100000)) && /ADC 8\.1 MS\/s \(CPU saver; needs a 4 MHz low-pass filter\)/.test(f.rx888RateLabel(4050000))
     && !/USB 2/.test(f.rx888RateLabel(8100000)), 'the reduced rates are labelled as CPU savers with the filter they need (never "USB 2" — they are offered on USB 3 too)');
  ok(f.rx888LimitedRate({ driver: 'rx888', rx888: { linkLimited: false, adcRates: [64800000, 129600000, 16200000, 8100000] } }) === 0,
     'USB 3 offering all four: the quick setup is the normal 0–32.4 MHz preset (a CPU saver is never the preset)');
  const h = f.rx888LinkHtml(lim);
  ok(/id="rx888RateNote"/.test(h) && /Reduced rate:/.test(h) && /8 MHz low-pass/.test(h) && !/rx888StepNote/.test(h), 'the card says the reduced rate in the radio\'s own words');
  ok(/Stepped down:/.test(f.rx888LinkHtml({ driver: 'rx888', rx888: { stepNote: 'It lost samples at 16.2 MS/s' } })) && f.rx888LinkHtml(full) === '', '…a step-down too; nothing on USB 3');
  ok(/USB 2/.test(f.usrpLinkHtml({ driver: 'usrp', usbNote: 'This USRP is connected at USB 2' })) && f.usrpLinkHtml({ driver: 'usrp' }) === '', 'the USRP card says its USB 2 note');
  ok(/runs at a <b>reduced 16\.2&nbsp;MS\/s<\/b>/.test(page) && /fit a low-pass filter<\/b>/.test(page) && !/it is refused with a note here/.test(page), 'the RX888 card: USB 2 runs reduced (no longer refused), with the filter advice');
}

console.log('── 4c. when the radio drops samples: warn or step down (b101 rate-step, the OWNER\'s choice) ──');
{
  const off = f.autoStepDownHtml({}), on = f.autoStepDownHtml({ autoStepDown: true });
  ok(/<label for="autoStepDown">If this radio drops samples at the set rate, drop to a lower rate automatically<\/label>/.test(off),
     'the row reads as Stuart worded it');
  ok(/Lost samples are gaps in the signal &mdash; clicks in the audio, streaks in the waterfall, failed\s+decodes\. A lower rate gives up span for a clean stream\. Stepping down restarts the radio for a few seconds\./.test(off),
     'the one-line why');
  ok(/USB icon in the health\s+card/.test(off), 'unticked = warn, and it says where (the health card\'s USB icon)');
  ok(!/ checked/.test(off) && / checked/.test(on), 'OFF by default (no surprise restarts); a saved true draws it ticked');
  const card = (drv) => { const a = page.indexOf(`} else if (drv === "${drv}") {`); const b = page.indexOf('} else ', a + 20); return page.slice(a, b); };
  ok(/autoStepDownHtml\(r\)/.test(card('usrp')) && /rx888OptsHtml\(hw && hw\.radio, r\)/.test(card('rx888'))
     && /h \+= autoStepDownHtml\(r\);/.test(grab('rx888OptsHtml')), 'drawn on the RX888 and USRP cards');
  ok((page.match(/autoStepDownHtml\(/g) || []).length === 3, '…and nowhere else (the definition + the two cards — no dead control on any other radio)');
  ok(/o\.autoStepDown = \$\("autoStepDown"\)\.checked/.test(grab('rx888Collect')) && /o\.autoStepDown = \$\("autoStepDown"\)\.checked/.test(grab('usrpCollect')),
     'saved by the two cards\' collectors (the owner\'s Setup save)');
  ok(/Losing samples:/.test(f.rx888LinkHtml({ driver: 'rx888', rx888: { stepNote: 'It is losing samples at 64.8 MS/s', dropping: true } }))
     && /Losing samples:/.test(f.usrpLinkHtml({ driver: 'usrp', stepNote: 'x', dropping: true })), 'a warning is said as "Losing samples:", never "Stepped down:"');
  /* ★★★ OWNER-ONLY (Stuart 12-05 "Make it an owner toggle"): the setting is written only by the Setup page (the owner's,
   *  behind the sign-in) and the Mac Simple window (the owner's own app). No listener path carries it: the shim (which
   *  parses every listener socket message) never reads the key, only the host's setter sets it; neither client (web, app)
   *  names it; Android's settingsPatch (a phone serves no RX888 / USRP) does not accept it. */
  const rd = (p) => readFileSync(root + p, 'utf8');
  const shim = rd('android/app/src/main/cpp/local_sdr_shim.cpp');
  ok(!/"autoStepDown"/.test(shim) && !/autoStepDown"/.test(shim), 'the shim (every listener message) never parses "autoStepDown"');
  const setters = (t) => (t.match(/setUsbAutoStepDown\(/g) || []).length;
  ok(setters(shim) === 1 && setters(mainCpp) === 2 && setters(rd('vibeserver/vibeserver_api.cpp')) === 1,
     'setUsbAutoStepDown is called only by the host: main.cpp from the config (start + live save) and the Mac Simple start');
  ok(!/autoStepDown/.test(rd('web/client/src/main.ts')) && !/autoStepDown/.test(rd('src/screens/SDRScreen.tsx'))
     && !/autoStepDown/.test(rd('src/components/LocalHardwarePanel.tsx')), 'no listener UI (web client, the app\'s receiver) carries it');
  ok(!/autoStepDown/.test(rd('android/app/src/main/cpp/vibe_android_setup.h')), 'Android\'s settingsPatch does not accept it (no RX888 / USRP on a phone)');
  const cfgCpp = rd('vibeserver/vibeserver_config.cpp');
  ok((cfgCpp.match(/"autoStepDown"/g) || []).length >= 4, 'the config reads and writes it (per radio + the effective config)');
  ok(/B\("autoStepDown", r\.autoStepDown\)/.test(cfgCpp), '…per radio');
}

console.log('── 5. the markup ──');
ok(/<div class="rxOnboard hide" id="rx888Onboard">/.test(page) && /const is = !!r && String\(r\.driver \|\| ""\) === "rx888";/.test(page), 'the onboarding panel is drawn for an RX888 only');
const at = (s) => page.indexOf(s);
ok(at('id="rx888Onboard"') > 0 && at('id="rx888Onboard"') < at('id="usageCard"'), '…above the operating modes');
ok(!/<h2>RX888/.test(page), '…not a collapsible section (no <h2>), so the banner is never folded away');
ok(/<span><b>Decode everything in range<\/b><\/span><span class="notRec hide" id="bgEvNotRec">Not recommended<\/span>/.test(page), 'Decode everything in range (b101-bg-in-range): "(test build)" dropped, the badge beside it');
ok(!/Decode everything \(test build\)/.test(page), 'no "(test build)" left on the page');
for (const fam of ['dsc', 'navtex', 'band', 'hfdl', 'wefax', 'rtty', 'ndb', 'sstv'])
  ok(new RegExp(`${fam}: \\[`).test(page), `family ${fam} has its benchmark rows`);
ok(/HW_PREFIX \+ "\/vibeserver\/bgplan\?"/.test(page), 'the family plan comes from the server (GET /vibeserver/bgplan)');
ok(/if \(famAny\) out\.families = bgModel\.families\.slice\(\);/.test(page) && /out\.famCentre = Math\.round\(bgModel\.famCentre\)/.test(page), 'the save carries families and an unlocked radio\'s centre');

console.log(`\n${passes} passed, ${fails} failed`);
process.exit(fails ? 1 : 0);
