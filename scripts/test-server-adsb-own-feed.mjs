// ★★ 12-19 A SERVER'S OWN ADS-B RADIO → A FLIGHT TRACKER, through the REAL processes (Paul, Almere: an RTL-SDR dedicated to
// ADS-B beside other radios; "the feed to map.flights does not seem to work at all"). test-server-aircraft-feeds.mjs covers a
// feed from ANOTHER receiver; this covers our own decoder: radio process → loopback ingest → front door's hub → the site.
// The site is a stand-in on this machine that behaves as feed.map.flights was seen to (12-19): says nothing at connect, then
// a 0x1A 'P' + 3 bytes ping about every 5 s. Synthetic 1090 MHz replies (the Riddle's CRC-good examples), nobody connected.
// Silent. Exit 3 = not run (no VIBESERVER_BIN).   usage: VIBESERVER_BIN=… node scripts/test-server-adsb-own-feed.mjs
import net from 'node:net';
import crypto from 'node:crypto';
import fs from 'node:fs';
import os from 'node:os';
import path from 'node:path';
import { spawn } from 'node:child_process';
import { fileURLToPath } from 'node:url';
const root = path.resolve(path.dirname(fileURLToPath(import.meta.url)), '..');
const BIN = process.env.VIBESERVER_BIN || '';
if (!BIN || !fs.existsSync(BIN)) { console.log('   not run — set VIBESERVER_BIN to a vibeserver built from this tree'); process.exit(3); }
let pass = 0, fail = 0;
const ok = (c, what) => { c ? pass++ : fail++; console.log(`   ${c ? 'ok  ' : 'FAIL'} ${what}`); };
const sleep = (ms) => new Promise((r) => setTimeout(r, ms));
const freePort = () => new Promise((res) => { const s = net.createServer(); s.listen(0, '127.0.0.1', () => { const p = s.address().port; s.close(() => res(p)); }); });
const until = async (f, ms) => { for (let t = 0; t < ms; t += 200) { if (await f()) return true; await sleep(200); } return f(); };
const kids = []; process.on('exit', () => { for (const k of kids) { try { k.kill('SIGTERM'); } catch {} } });
const dir = fs.mkdtempSync(path.join(os.tmpdir(), 'vs-ownfeed-'));
for (const d of ['data', 'run']) fs.mkdirSync(path.join(dir, d));

// ── 2 s of 1090 MHz at 2.4 MS/s, unsigned 8-bit IQ: 200 replies a second, a little noise ──
const FRAMES = ['8D4840D6202CC371C32CE0576098', '8D40621D58C382D690C8AC2863A7', '8D40621D58C386435CC412692AD6'];
const N = 4800000, iq = Buffer.alloc(N * 2);
for (let i = 0; i < iq.length; i++) iq[i] = 127 + Math.round(Math.random() * 2);
for (let f = 0; f < 400; f++) {
  const m = Buffer.from(FRAMES[f % 3], 'hex'), hi = new Uint8Array(240);           // half-µs chips
  for (const c of [0, 2, 7, 9]) hi[c] = 1;
  for (let b = 0; b < 112; b++) hi[16 + 2 * b + ((m[b >> 3] >> (7 - (b & 7))) & 1 ? 0 : 1)] = 1;
  const at = f * 12000 + 100 + (f % 5);
  for (let s = 0; s < 288; s++) {                                                  // each sample = 5 ticks of 12 MHz, a chip = 6
    let a = 0; for (let k = 0; k < 5; k++) a += hi[Math.floor((s * 5 + k) / 6)] || 0;
    iq[2 * (at + s)] = Math.min(255, iq[2 * (at + s)] + Math.round(a * 18));
  }
}
const CLIP = path.join(dir, 'adsb.u8'); fs.writeFileSync(CLIP, iq);

const dest = { bytes: Buffer.alloc(0), conns: 0, closed: 0 };
const dsrv = net.createServer((c) => {
  dest.conns++; const t = setInterval(() => { try { c.write(Buffer.from([0x1a, 0x50, 0xb1, 0x14, 0x16])); } catch {} }, 5000);
  c.on('data', (d) => { dest.bytes = Buffer.concat([dest.bytes, d]); }); c.on('error', () => {}); c.on('close', () => { clearInterval(t); dest.closed++; });
});
await new Promise((r) => dsrv.listen(0, '127.0.0.1', r));
const UUID = '0f3c3a2b-1234-4abc-9def-0123456789ab', ADMIN = 'own-feed-test';
// ★ below the systems' ephemeral ports: the door's loopback ingest takes ANY free port, and beside a random P it took P + 2 (the radio's own)
const P = 20000 + 10 * Math.floor(Math.random() * 1000);
const cfg = path.join(dir, 'config.json');
fs.writeFileSync(cfg, JSON.stringify({
  configured: true, name: 'Own ADS-B', adminPass: ADMIN, port: P, fullMode: true, locator: 'JO22oj',
  adsbShare: JSON.stringify({ push: true, feeds: [{ host: '127.0.0.1', port: dsrv.address().port, on: true, uuid: UUID }] }),
  radios: [{ serial: 'own-a', driver: 'rtlsdr', label: 'FM', enabled: true, configured: true, users: 1, rate: 2048000 },
           { serial: 'own-adsb', driver: 'rtlsdr', label: 'ADS-B', enabled: true, configured: true, users: 1, rate: 2400000,
             landingAdsb: true, adsbKeepRunning: true, ...(process.env.ONLY_ADSB ? { onlyMode: 'adsb' } : {}) }],
}));
const rtlPort = await freePort();
kids.push(spawn(process.execPath, [path.join(root, 'vibeserver/fake-rtl-tcp.mjs'), '--port', String(rtlPort), '--rate', '2400000', '--adsb', CLIP], { stdio: 'ignore' }));
await sleep(800);
const env = { ...process.env, VIBESERVER_NO_RADIO_SPAWN: '1', VIBESERVER_CONFIG: cfg, VIBESERVER_DATA_DIR: path.join(dir, 'data'), VIBESERVER_RUNTIME_DIR: path.join(dir, 'run') };
const lf = (n) => path.join(dir, `${n}.log`), out = (n) => { const fd = fs.openSync(lf(n), 'w'); return ['ignore', fd, fd]; };
kids.push(spawn(BIN, [], { env, stdio: out('door') }));
await sleep(1500);
kids.push(spawn(BIN, ['--radio-serial', 'own-adsb', '--tcp', `127.0.0.1:${rtlPort}`], { env, stdio: out('radio') }));
const H = `http://127.0.0.1:${P}`;
const status = async () => {
  const nonce = (await (await fetch(`${H}/vibeserver/auth`)).json()).nonce;
  return (await fetch(`${H}/vibeserver/admin/adsbfeed?vs_admin_nonce=${nonce}&vs_admin_auth=${crypto.createHmac('sha256', ADMIN).update(nonce).digest('hex')}`)).json();
};
const acs = async () => { try { return (await (await fetch(`${H}/vibeserver/aircraft.json`)).json()).aircraft || []; } catch { return []; } };
ok(await until(async () => (await acs()).length >= 2, 25000), `the dongle's aircraft are on the server's map, nobody connected (${(await acs()).map((a) => a.icao).join(', ')})`);
const head = Buffer.concat([Buffer.from([0x1a, 0xe4]), Buffer.from(UUID)]);
ok(await until(() => dest.bytes.length > 400, 25000), `★ the site receives them (${dest.bytes.length} bytes, ${dest.conns} connection(s))`);
ok(dest.bytes.subarray(0, 38).equals(head), 'the station UUID is the first thing sent (0x1A 0xE4 + 36 characters)');
ok(dest.bytes.includes(Buffer.from('8D40621D58C382D690C8AC2863A7', 'hex')), "the aircraft's own bytes arrive");
const b0 = dest.bytes.length; await sleep(12000);
ok(dest.bytes.length > b0 && dest.conns === 1 && dest.closed === 0, `still one link, still flowing, through the site's pings (+${dest.bytes.length - b0} bytes in 12 s)`);
const st = await status();
console.log(`   the Setup page's line: ${st.line}`);
ok(/connected, \d\d+ messages/.test(st.line) && !/not running/.test(st.line), 'the Setup page says so');
if (fail) for (const n of ['door', 'radio']) console.log(`--- ${n}\n` + fs.readFileSync(lf(n), 'utf8').split('\n').filter((l) => /ADS-B|feed|error|FAIL|radio/i.test(l)).slice(-25).join('\n').slice(0, 5000));
console.log(`\ntest-server-adsb-own-feed: ${pass} passed, ${fail} failed`);
process.exit(fail ? 1 : 0);
