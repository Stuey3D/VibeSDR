// test-setup-download-log.mjs — b101 SETUP'S "DOWNLOAD LOG" BUTTON: the page's REAL downloadLog() (vibe_setup_page.h) against a
// fake two-radio server. Pinned:
//   • the whole page script still parses (a raw-string page breaks silently otherwise);
//   • the button is in the save bar and wired;
//   • it asks THIS process first, then every OTHER radio under /r/<serial>/, each with its own admin proof (authQueryFor);
//   • the file joins them in that order under a header per process, with the state line (listing + network) and the
//     "masked" warning; a radio that refuses (401) or cannot be reached is named in the file, never fails the download;
//   • the file is offered as vibeserver-log-<time>.txt and the button comes back.
// Silent, no browser.   node scripts/test-setup-download-log.mjs
import fs from 'node:fs';
const src = fs.readFileSync(new URL('../android/app/src/main/cpp/vibe_setup_page.h', import.meta.url), 'utf8');
let pass = 0, fail = 0;
const ok = (c, w) => { console.log(`   ${c ? 'ok  ' : 'FAIL'} ${w}`); c ? pass++ : fail++; };

const html = src.slice(src.indexOf('R"HTML(') + 7, src.lastIndexOf(')HTML"'));
const scripts = [...html.matchAll(/<script>([\s\S]*?)<\/script>/g)].map((m) => m[1]);
let parsed = true;
for (const s of scripts) { try { new Function(s); } catch (e) { parsed = false; console.log('     ', e.message); } }
ok(scripts.length > 0 && parsed, `the page's ${scripts.length} script block(s) parse`);
ok(/<div class="bar hide" id="bar"[\s\S]{0,600}<button id="logBtn"/.test(html), 'the Download log button sits in the save bar');
ok(/\$\("logBtn"\)\.onclick = downloadLog;/.test(html), 'the button is wired to downloadLog');

const a = html.indexOf('async function downloadLog() {'), b = html.indexOf('\n}\n', a) + 3;
ok(a > 0 && b > a, 'downloadLog found');
const block = html.slice(a, b);

const calls = [];
const resp = (status, body) => ({ status, ok: status >= 200 && status < 300, json: async () => body });
const fetchFake = async (u) => {
  const url = new URL(String(u), 'http://box');
  calls.push(url.pathname + (url.search ? '?' + url.searchParams.get('proof') : ''));
  if (url.pathname === '/vibeserver/radios') return resp(200, { radios: [
    { serial: 'DOOR', mine: true, name: 'Door' }, { serial: 'AAA1', name: 'HF+' }, { serial: 'BBB2', name: 'RSP' }, { serial: 'CCC3', name: 'Dead' }] });
  if (url.pathname === '/vibeserver/admin/log') return resp(200, { role: 'front door', pid: 1, source: 'ring', version: '12.0.0~beta101', text: 'door line 1\ndoor line 2' });
  if (url.pathname === '/r/AAA1/vibeserver/admin/log') return resp(200, { role: 'radio', pid: 2, source: 'ring', text: 'hf+ line' });
  if (url.pathname === '/r/BBB2/vibeserver/admin/log') return resp(401, {});
  if (url.pathname === '/r/CCC3/vibeserver/admin/log') throw new Error('connection refused');
  return resp(404, {});
};
let blobText = null, clicked = null;
const btn = { disabled: false, textContent: 'Download log' };
const env = {
  $: (id) => (id === 'logBtn' ? btn : null),
  fetch: fetchFake,
  authQueryFor: async (p) => `proof=${p || 'self'}`,
  cfg: { dirStatus: { listed: false, internet: false } },
  WIFI: { mode: 'setup-ap', wired: true, internet: false, hasWifi: true },
  location: { host: 'box.local:48000' },
  Blob: class { constructor(parts) { blobText = parts.join(''); } },
  URL: { createObjectURL: () => 'blob:x', revokeObjectURL() {} },
  document: { createElement: () => ({ click() { clicked = this.download; }, remove() {} }), body: { appendChild() {} } },
  setTimeout: (f) => f(),
};
const downloadLog = new Function(...Object.keys(env), `${block}\nreturn downloadLog;`)(...Object.values(env));
await downloadLog();

const logCalls = calls.filter((c) => c.includes('admin/log'));
ok(JSON.stringify(logCalls) === JSON.stringify(['/vibeserver/admin/log?self', '/r/AAA1/vibeserver/admin/log?/r/AAA1',
  '/r/BBB2/vibeserver/admin/log?/r/BBB2', '/r/CCC3/vibeserver/admin/log?/r/CCC3']),
  'this process first, then each other radio, each with its own proof; the door\'s own entry is not asked twice');
const t = blobText || '';
ok(t.indexOf('door line 2') > 0 && t.indexOf('door line 2') < t.indexOf('hf+ line'), 'the file holds both logs, in order');
ok(/===== This process — front door · 12\.0\.0~beta101 · pid 1 \(ring\) =====/.test(t), 'a header per process (role, version, pid, source)');
ok(/Radio RSP: not available \(HTTP 401\)/.test(t) && /Radio Dead: not reached \(connection refused\)/.test(t), 'a refusing or unreachable radio is named in the file');
ok(/State: \{"listing":\{"listed":false,"internet":false\},"network":\{"mode":"setup-ap","wired":true,"internet":false,"hasWifi":true\}\}/.test(t),
   'the state line carries the listing and the network verdict');
ok(/masked/.test(t) && /Check the file before posting/.test(t), 'the file says addresses are masked and to check it before posting');
ok(/^vibeserver-log-\d{4}-\d\d-\d\d-\d\d-\d\d-\d\d\.txt$/.test(clicked || ''), `offered as ${clicked}`);
ok(btn.disabled === false && btn.textContent === 'Download log', 'the button comes back');

// ── b101 the tunnel line on a WIRED Portable with its hotspot up (Sloper 12-01: "the box is its own hotspot" on Ethernet) ──
{
  const a2 = html.indexOf('function renderDirStatus(st) {'), b2 = html.indexOf('\n}\n', a2) + 3;
  // ★ b101 On tour (renderOnTourNow, called first by renderDirStatus) is lifted with it
  const a3 = html.indexOf('function renderOnTourNow(st) {'), b3 = html.indexOf('\n}\n', a3) + 3;
  const fn = (a3 >= 0 ? html.slice(a3, b3) : '') + html.slice(a2, b2);
  const line = (wifi, st) => {
    const el = { textContent: '', innerHTML: '' };
    const env2 = { $: (id) => (id === 'dirStatus' ? el : id === 'dirList' ? { checked: true } : null), POCKET: true, WIFI: wifi, dirReachBase: () => '' };
    try { new Function(...Object.keys(env2), `${fn}\nreturn renderDirStatus;`)(...Object.values(env2))(st); } catch (e) { return 'THREW ' + e.message; }
    return el.textContent;
  };
  const hot = line({ mode: 'setup-ap', wired: false }, { internet: true });
  const wiredNoNet = line({ mode: 'setup-ap', wired: true }, { internet: false });
  const wiredNet = line({ mode: 'setup-ap', wired: true }, { internet: true, listed: false });
  ok(/its own hotspot/.test(hot), 'hotspot only: "the box is its own hotspot"');
  ok(/^Tunnel waiting for an internet connection\.$/.test(wiredNoNet), `wired, no internet verdict: waiting, no hotspot claim ("${wiredNoNet}")`);
  ok(!/waiting/.test(wiredNet), 'wired with internet: not "waiting"');
}

console.log(`\n   ${pass} passed, ${fail} failed`);
process.exit(fail ? 1 : 0);
