// test-setup-bgdecode.mjs — the setup page's BACKGROUND DECODING editor (V12, 2026-10-22), its REAL code against a DOM
// stand-in: Nick's profile loads and saves back unchanged; the VFO rows run frequency → demodulator → decoder with only
// the decoders that fit the demodulator; "Want to add another background decoding profile?" appears ONLY under a
// profile that is not all day; profiles delete; no per-VFO hint line; off with nothing set stores nothing.
import fs from 'node:fs';

const src = fs.readFileSync(new URL('../android/app/src/main/cpp/vibe_setup_page.h', import.meta.url), 'utf8');
const a = src.indexOf('const BG_DECODERS'), b = src.indexOf('function collectRadio()');
if (a < 0 || b < a) { console.log('   FAIL the background decoding editor was not found in the page'); process.exit(1); }
let fail = 0;
const ok = (c, what) => { console.log(`   ${c ? 'ok  ' : 'FAIL'} ${what}`); if (!c) fail++; };

// ── a DOM just big enough for bgRender ──
class El {
  constructor(tag) { this.tag = tag; this.children = []; this.attrs = {}; this.textContent = ''; this.value = ''; this.checked = false;
    this.classList = { set: new Set(), toggle: (c, on) => (on ? this.classList.set.add(c) : this.classList.set.delete(c)), contains: (c) => this.classList.set.has(c) };
    this.options = this.children; }
  setAttribute(k, v) { this.attrs[k] = v; if (k === 'value') this.value = v; }
  appendChild(c) { this.children.push(c); if (this.tag === 'select' && this.children.length === 1 && !this._set) this.value = c.value; return c; }
  addEventListener(ev, f) { this['on' + ev] = f; }
  set innerHTML(_) { this.children.length = 0; }
  get innerHTML() { return ''; }
  all() { return [this, ...this.children.flatMap((c) => c.all())]; }
  text() { return this.textContent + this.children.map((c) => c.text()).join(' '); }
}
// ★ A <select>'s value can only be one of its options — as a browser's.
const mkSelect = () => { const s = new El('select'); let v = ''; Object.defineProperty(s, 'value', { get: () => v, set: (x) => { v = s.children.some((o) => o.value === x) ? x : (s.children[0]?.value ?? ''); }, configurable: true }); return s; };
const els = { bgProfiles: new El('div'), hwBg: new El('div'), bgOn: new El('input'), bgWait: mkSelect() };
for (const w of ['1', '2', '5', '10', '15', '30', '60']) { const o = new El('option'); o.value = w; els.bgWait.appendChild(o); }
const document = { createElement: (t) => (t === 'select' ? mkSelect() : new El(t)) };
const $ = (id) => els[id];
const cfg = { serverUtcOffsetMin: 60 };
const api = new Function('$', 'document', 'cfg', `${src.slice(a, b)}\nreturn { bgLoad, bgCollect, bgRender, model: () => bgModel, decoders: () => BG_DECODERS };`)($, document, cfg);

const NICK = { on: true, waitMin: 5, profiles: [{ centre: 500000, from: '00:00', to: '00:00',
  vfos: [{ hz: 489500, mode: 'usb', dec: 'navtex' }, { hz: 517500, mode: 'usb', dec: 'navtex' }] }] };
api.bgLoad({ driver: 'airspyhf', bgDecode: JSON.stringify(NICK) });
const box = els.bgProfiles;
const buttons = () => box.all().filter((e) => e.tag === 'button');
const btn = (label) => buttons().find((e) => e.textContent === label);
ok(els.bgOn.checked && els.bgWait.value === '5', 'Nick\'s config loads: on, 5 minutes');
ok(box.children.filter((c) => c.attrs.class === 'bgProf').length === 1 && box.text().includes('Profile 1'), 'one profile drawn');
ok(box.all().filter((e) => e.textContent.startsWith('VFO ')).length === 2, 'two VFO rows');
ok(!box.text().includes('Listening for'), 'no per-VFO "Listening for … kHz" line (Stuart: not needed, odd for WEFAX or RTTY)');
ok(box.text().includes('UTC — all day'), '00:00 – 00:00 says all day');
ok(!btn('Want to add another background decoding profile?'), '★ NO "add another profile" under an all-day profile');
ok(api.bgCollect() === JSON.stringify(NICK), `saved back unchanged: ${api.bgCollect()}`);

// the decoders offered follow the demodulator
const row2 = box.children.filter((c) => c.attrs.class === 'bgProf')[0].children.filter((e) => e.attrs.class === 'bgVfo')[1];
const [md, dc] = row2.children.filter((e) => e.tag === 'select');
ok(dc.children.map((o) => o.value).join() === 'navtex,rtty,rtty-ham,rtty-weather,wefax,sstv,ft8,cw-skim-24,cw-skim-48,cw-skim-96,psk-skim-6,psk-skim-12,rtty-skim-24,rtty-skim-48,rtty-skim-96,aprs-hf,dsc,sitora,hfdl,spots-band,ndb-skim',
   'USB offers NAVTEX, RTTY, WEFAX, SSTV, FT8, the CW skimmers (24/48/96 kHz), the PSK skimmers (6/12 kHz), the RTTY skimmers (24/48/96 kHz, beta90), HF APRS, DSC, SITOR-A, HFDL (beta98), Band digital spots and — the HF+ reaches LF — the NDB skimmer (V12 2026-10-27; SITOR-A 2026-10-29)');
md.value = 'lsb'; md.onchange();
// ★★ beta98 (Stuart 11-28: 7171 kHz LSB is 40 m's SSTV calling frequency) — SSTV on LSB; the USB-only ones greyed, said
{
  const live = dc.children.filter((o) => !('disabled' in o.attrs)), grey = dc.children.filter((o) => 'disabled' in o.attrs);
  ok(live.map((o) => o.value).join() === 'navtex,rtty,rtty-ham,rtty-weather,sstv,aprs-hf,dsc,sitora' && dc.value === 'navtex',
     `LSB offers NAVTEX, RTTY, SSTV, HF APRS, DSC, SITOR-A — and keeps NAVTEX (${live.map((o) => o.value).join()})`);
  ok(grey.some((o) => o.value === 'wefax') && grey.some((o) => o.value === 'ft8') && grey.every((o) => / \u2014 USB only$/.test(o.textContent)),
     `…WEFAX, FT8/FT4 and the skimmers listed greyed, "USB only" — never silently missing (${grey.map((o) => o.textContent).join(' | ')})`);
  ok(!grey.some((o) => o.value === 'sstv' || o.value === 'navtex'), '…and nothing that runs on LSB is greyed');
}
ok(api.model().profiles[0].vfos[1].mode === 'lsb' && !row2.text().includes('Listening for'), '...the VFO is LSB now, and still no hint line');
// the LSB SSTV VFO saves and loads back as it was (7171 kHz LSB)
{
  dc.value = 'sstv'; dc.onchange && dc.onchange();
  const v = api.model().profiles[0].vfos[1]; v.hz = 7171000;
  const saved = api.bgCollect();
  ok(/"hz":7171000,"mode":"lsb","dec":"sstv"/.test(saved), `an LSB SSTV VFO is saved (${saved})`);
  api.bgLoad({ driver: 'airspyhf', bgDecode: saved });
  ok(api.bgCollect() === saved && api.model().profiles[0].vfos[1].dec === 'sstv' && api.model().profiles[0].vfos[1].mode === 'lsb', '…and loads back unchanged');
  api.bgLoad({ driver: 'airspyhf', bgDecode: JSON.stringify(NICK) });
}
{
  const row = box.children.filter((c) => c.attrs.class === 'bgProf')[0].children.filter((e) => e.attrs.class === 'bgVfo')[1];
  const [md2] = row.children.filter((e) => e.tag === 'select');
  md2.value = 'lsb'; md2.onchange();
}
const row2b = box.children.filter((c) => c.attrs.class === 'bgProf')[0].children.filter((e) => e.attrs.class === 'bgVfo')[1];
const [mdN, dcN] = row2b.children.filter((e) => e.tag === 'select');
mdN.value = 'nfm'; mdN.onchange();
ok(dcN.children.map((o) => o.value).join() === 'sstv,aprs,dsc-vhf' && api.model().profiles[0].vfos[1].dec === 'sstv', 'NFM offers SSTV, APRS and DSC (VHF channel 70), and the VFO becomes SSTV');

// ★★ beta98 HFDL (Stuart 11-28): offered on USB, greyed "USB only" on LSB; its row says what the dial is; the profile round-trips
{
  const HF = { on: true, waitMin: 5, profiles: [{ centre: 8900000, from: '00:00', to: '00:00', vfos: [{ hz: 8977000, mode: 'usb', dec: 'hfdl' }, { hz: 8942000, mode: 'usb', dec: 'hfdl' }] }] };
  api.bgLoad({ driver: 'rtlsdr', rate: 2400000, bgDecode: JSON.stringify(HF) });
  ok(api.bgCollect() === JSON.stringify(HF), `two HFDL VFOs (8977 + 8942 kHz USB) save back unchanged: ${api.bgCollect()}`);
  const rows = box.children.filter((c) => c.attrs.class === 'bgProf')[0].children.filter((e) => e.attrs.class === 'bgVfo');
  const [, dcH] = rows[0].children.filter((e) => e.tag === 'select');
  ok(dcH.value === 'hfdl' && dcH.children.some((o) => o.value === 'hfdl' && o.textContent === 'HFDL'), 'the row shows HFDL');
  ok(/published HFDL frequency/.test(box.text()) && /1440 Hz above it/.test(box.text()) && /aircraft table/.test(box.text()), 'its line: the dial is the published frequency, the carrier 1440 Hz above, messages to the aircraft table');
  const [mdH] = rows[1].children.filter((e) => e.tag === 'select');
  mdH.value = 'lsb'; mdH.onchange();
  const rows2 = box.children.filter((c) => c.attrs.class === 'bgProf')[0].children.filter((e) => e.attrs.class === 'bgVfo');
  const [, dcL] = rows2[1].children.filter((e) => e.tag === 'select');
  ok(dcL.children.some((o) => o.value === 'hfdl' && 'disabled' in o.attrs && /USB only/.test(o.textContent)), 'on LSB: HFDL greyed, "USB only"');
  api.bgLoad({ driver: 'airspyhf', bgDecode: JSON.stringify(NICK) });
}

// ★ V12 CW: the page's decoder list mirrors the server's (vibe_bgdecode_config.h decoders()) — id, label, demodulators
{
  const cfg = fs.readFileSync(new URL('../android/app/src/main/cpp/vibe_bgdecode_config.h', import.meta.url), 'utf8');
  // ★ b101-bg-in-range familyIds() (9b2bc1643) is a plain id list that also reads as `{ "dsc", "navtex", …` — a decoder
  //   entry's label has a capital or a space, an id list's never does
  const server = [...cfg.matchAll(/\{ "([a-z0-9-]+)",\s+"([^"]*[A-Z0-9 ][^"]*)",\s+"[^"]*",\s+"[^"]*",\s+"([a-z,]+)"/g)].map((m) => `${m[1]}|${m[2]}|${m[3]}`)
    .filter((k) => !k.startsWith('hfdl-stations|'));   // ★ rx888-everything: made only by DECODE EVERYTHING — the page never offers it, the save refuses it
  const page = api.decoders().map((d) => `${d.id}|${d.label}|${d.modes.join(',')}`);
  ok(server.length >= 10 && server.join() === page.join(), `setup page decoders = the server's (${page.length})`);
}

// times: a window brings the "another profile" line; following it adds a second profile
const times = box.children.filter((c) => c.attrs.class === 'bgProf')[0].all().filter((e) => e.attrs.type === 'time');
times[0].value = '18:00'; times[1].value = '06:00'; times[0].onchange();
ok(!!btn('Want to add another background decoding profile?'), '★ a profile with times brings "Want to add another background decoding profile?"');
ok(box.text().includes('UTC (19:00 – 07:00 server time)'), 'the server\'s local time beside the UTC times (server at UTC+1)');
btn('Want to add another background decoding profile?').onclick();
ok(api.model().profiles.length === 2 && box.text().includes('Profile 2'), 'a second profile, with the same options');
ok(!btn('Want to add another background decoding profile?'), '...whose all-day default offers no third');
btn('+ Add another VFO').onclick();
ok(api.model().profiles[0].vfos.length === 3, '+ Add another VFO adds a row');
buttons().filter((e) => e.textContent === 'Remove')[2].onclick();
ok(api.model().profiles[0].vfos.length === 2, 'Remove takes it away');
buttons().filter((e) => e.textContent === 'Delete profile')[1].onclick();
ok(api.model().profiles.length === 1 && api.model().profiles[0].from === '18:00', 'Delete profile removes that profile only');

// ★★ V12 DSC WATCH: the DSC frequencies this radio's window hears around the profile's centre, as VFOs, in one press
{
  const watch = (radio) => {
    api.bgLoad({ ...radio, bgDecode: JSON.stringify({ on: true, waitMin: 5, profiles: [{ centre: 0, from: '00:00', to: '00:00', vfos: [{ hz: 0, mode: 'usb', dec: 'navtex' }] }] }) });
    const b = box.all().find((e) => e.tag === 'button' && e.textContent === '+ DSC watch');
    if (!b) return null;
    b.onclick();
    return api.model().profiles[0];
  };
  // an RTL at 2.4 MS/s (±1.15 MHz, the server's own window rule): two neighbouring HF frequencies — 2187.5 and 4207.5
  let p = watch({ driver: 'rtlsdr', rate: 2400000 });
  ok(p && p.vfos.length === 2 && p.vfos.every((v) => v.dec === 'dsc' && v.mode === 'usb') && p.vfos[0].hz === 2185800 && p.vfos[1].hz === 4205800
     && Math.abs(p.centre - 3197500) <= 1000, `2.4 MS/s: 2185.8 and 4205.8 kHz USB around a 3.198 MHz centre (${p && JSON.stringify(p.vfos)} @ ${p && p.centre})`);
  ok(/fall outside this radio’s ±1\.15 MHz window/.test(box.text()), 'and it says the others need a profile of their own');
  // an Airspy HF+ at 768 kS/s (±0.33 MHz): one frequency, and no channel 70 promised
  p = watch({ driver: 'airspyhf', rate: 768000 });
  ok(p && p.vfos.length === 1, `768 kS/s: one DSC VFO (${p && JSON.stringify(p.vfos)})`);
  // an RSP at 10 MS/s (±4.95 MHz): 2187.5 / 4207.5 / 6312 kHz in one window
  p = watch({ driver: 'sdrplay', rate: 10000000 });
  ok(p && p.vfos.length >= 3 && p.vfos.every((v) => v.dec === 'dsc') && p.vfos.some((v) => v.hz === 4205800) && p.vfos.some((v) => v.hz === 6310300),
     `10 MS/s: several DSC VFOs in one window (${p && p.vfos.map((v) => v.hz / 1e3).join(', ')} kHz)`);
  ok(!JSON.parse(api.bgCollect()).profiles[0].__dscMsg, 'the page\'s note on what was added is not saved');
  // a VHF-capable radio centred on channel 70
  api.bgLoad({ driver: 'rtlsdr', rate: 2400000, bgDecode: JSON.stringify({ on: true, waitMin: 5, profiles: [{ centre: 156800000, from: '00:00', to: '00:00', vfos: [{ hz: 0, mode: 'usb', dec: 'navtex' }] }] }) });
  box.all().find((e) => e.tag === 'button' && e.textContent === '+ DSC watch').onclick();
  p = api.model().profiles[0];
  ok(p.vfos.length === 1 && p.vfos[0].hz === 156525000 && p.vfos[0].mode === 'nfm' && p.vfos[0].dec === 'dsc-vhf', `centred on 156.8 MHz: channel 70 in NFM (${JSON.stringify(p.vfos)})`);
}

// off with nothing set stores nothing; an Icom does not get the control
api.bgLoad({ driver: 'rtlsdr', bgDecode: '' });
ok(!els.bgOn.checked && box.children.filter((c) => c.attrs.class === 'bgProf').length === 0 && api.bgCollect() === '', 'a radio that never had it: off, nothing drawn, nothing stored');
api.bgLoad({ driver: 'icom', bgDecode: '' });
ok(els.hwBg.classList.contains('hide'), 'an Icom: hidden (one physical receiver, no IQ to cut channels from)');

console.log(fail ? `\n${fail} FAILED` : '\nall passed');
process.exit(fail ? 1 : 0);
