/**
 * Stereo broadcast FM on newer OpenWebRX+ (12-20): the REAL OwrxAdapter against a pretend server. The app's WFM asks for
 * `bcfm` where the server lists it, gets its filter, its RDS and two channels of sound; an older server is asked for `wfm`.
 * Run: node scripts/test-owrx-stereo-fm.mjs      (OWRX_ADAPTER=<file> tests another copy of the adapter)
 */
import { build } from 'esbuild';
import { mkdtempSync, rmSync } from 'fs';
import { tmpdir } from 'os';
import { join } from 'path';
import { pathToFileURL } from 'url';
const root = new URL('..', import.meta.url).pathname, dir = mkdtempSync(join(tmpdir(), 'owrxfm-'));
let pass = 0, fail = 0; const ok = (c, m) => { c ? pass++ : fail++; console.log(`  ${c ? 'ok  ' : 'FAIL'} ${m}`); };
const played = []; globalThis.__played = played;
const stub = { name: 'stub', setup(b) {
  b.onResolve({ filter: /^(react-native|expo.*|@react-native.*)$/ }, (a) => ({ path: a.path, namespace: 'stub' }));
  b.onResolve({ filter: /\/extAudioOut$/ }, (a) => ({ path: a.path, namespace: 'audio' }));
  b.onLoad({ filter: /.*/, namespace: 'audio' }, () => ({ contents: `export class ExtAudioOut { s=false; start(){this.s=true} isStarted(){return this.s} push(b,r,c){globalThis.__played.push({n:atob(b).length/2,r,c})} burst(){} stop(){} detach(){} }` }));
  b.onLoad({ filter: /.*/, namespace: 'stub' }, () => ({ contents: 'module.exports = new Proxy({ Platform: { OS: "ios", select: (o) => o.ios }, NativeModules: {} }, { get: (t, k) => k in t ? t[k] : undefined });' }));
} };
await build({ entryPoints: [process.env.OWRX_ADAPTER || join(root, 'src/services/OwrxAdapter.ts')], bundle: true, format: 'esm', platform: 'node', outfile: join(dir, 'a.mjs'), plugins: [stub], logLevel: 'error', define: { __DEV__: 'false' }, loader: { '.png': 'empty' } });
const asked = []; globalThis.fetch = async (u, o) => { asked.push(o?.headers?.['User-Agent'] ?? ''); throw new Error('offline'); };
let sock; globalThis.WebSocket = class { constructor() { sock = this; this.sent = []; } send(s) { this.sent.push(s); } close() {} };
const { OwrxAdapter } = await import(pathToFileURL(join(dir, 'a.mjs')).href);
const M = (id, w, type = 'analog') => ({ modulation: id, name: id.toUpperCase(), type, ...(w ? { bandpass: { low_cut: -w, high_cut: w } } : {}) });
const NEW = [M('nfm', 4000), M('wfm', 75000), { ...M('bcfm'), bandpass: null, ifRate: 192000 }, M('am', 4000)], OLD = NEW.filter((m) => m.modulation !== 'bcfm');
const config = (start) => ({ type: 'config', value: { sdr_id: 'a', profile_id: 'b', center_freq: 88e6, samp_rate: 10e6, fft_size: 4096, fft_compression: 'adpcm', audio_compression: 'none', start_mod: start, start_offset_freq: 0 } });
function session(msgs, mode) {
  const got = { meta: [], modes: [] }; played.length = 0;
  const cb = new Proxy({}, { get: (_, k) => k === 'onMetadata' ? (m) => got.meta.push(m) : k === 'onFmStereo' ? (v) => (got.stereo ??= []).push(v) : k === 'onModes' ? (l) => { got.modes = l; } : () => {} });
  const a = new OwrxAdapter('http://pretend.invalid', 'u', cb); a.connect(88e6, mode).catch(() => {}); sock.onopen();
  const say = (j) => sock.onmessage({ data: typeof j === 'string' ? j : JSON.stringify(j) });
  say('CLIENT DE SERVER server=openwebrx version=v1.2.134'); msgs.forEach(say);
  const last = () => JSON.parse(sock.sent.filter((s) => s.includes('"mod"')).at(-1)).params;
  return { a, got, say, last, bin: (u) => sock.onmessage({ data: Uint8Array.from(u).buffer }) };
}
const wide = (p) => p.low_cut === -75000 && p.high_cut === 75000;
// ★ BCFM as OpenWebRX+ really lists it (owrx/modes.py): no filter, a 192 kHz channel — this test once invented ±75 kHz for it
const whole = (s) => s.last().low_cut === null && s.last().high_cut === null && s.a.getStatus().bandwidthLow === -96000 && s.a.getStatus().bandwidthHigh === 96000;
const modes = (l) => ({ type: 'modes', value: l });
for (const [what, msgs, mode] of [['modes after config', [config('bcfm'), modes(NEW)]], ['modes before config', [modes(NEW), config('bcfm')]],
  ['the app arriving in USB', [config('bcfm'), modes(NEW)], 'usb'], ['a config with no starting mode, the app in a saved BCFM', [config(undefined), modes(NEW)], 'bcfm']]) {
  const s = session(msgs, mode);
  ok(s.a.getStatus().mode === 'wfm' && s.last().mod === 'bcfm' && whole(s), `a server that starts in BCFM (${what}): the app says WFM, asks for bcfm, the whole channel (no filter sent, ±96 kHz shown) — ${s.a.getStatus().mode} ${s.last().mod} ${s.last().low_cut}`);
  s.a.destroy?.();
}
{ const s = session([config('nfm'), modes(NEW)]);
  ok(!s.got.modes.some((m) => m.id === 'bcfm') && s.got.modes.filter((m) => m.id === 'wfm').length === 1, 'the menu lists one broadcast FM, and no BCFM among the decoders');
  s.a.setMode('wfm'); ok(s.last().mod === 'bcfm' && whole(s), 'the WFM button asks for the stereo mode');
  ok(s.got.modes.find((m) => m.id === 'wfm')?.stereoChoice === true, 'a server with both FM modes offers the WFM STEREO switch');
  s.a.setStereo(false); ok(s.last().mod === 'wfm' && wide(s.last()) && s.a.getStatus().mode === 'wfm', 'STEREO off asks for their mono WFM at its own ±75 kHz, still WFM in the app');
  s.a.setStereo(true); ok(whole(s), 'STEREO back on: the whole channel again'); s.a.setBandwidth(-60000, 60000); s.a.setStereo(false);
  ok(s.last().high_cut === 60000, 'a filter set by hand survives the switch'); s.a.setMode('am'); s.a.setMode('wfm'); ok(s.last().mod === 'wfm' && wide(s.last()), 'WFM picked with STEREO off opens at ±75 kHz');
  s.a.setStereo(true); ok(s.last().mod === 'bcfm', 'STEREO on goes back to BCFM');
  s.a.setMode('am'); { const n = sock.sent.length; s.a.setStereo(false); ok(sock.sent.length === n, 'pressed in another mode, nothing is sent'); }
  s.a.setMode('wfm'); ok(s.last().mod === 'wfm', '…and the next WFM is mono'); s.a.setStereo(true);
  s.a.setMode('am'); ok(s.last().mod === 'am', 'AM is still AM');
  s.a.tune(89e6, 'wfm'); ok(s.last().mod === 'bcfm' && whole(s), 'a tune that lands on FM brings the wide filter, not AM\'s 4 kHz');
  s.a.setBandwidth(-60000, 60000); s.a.tune(90e6, 'wfm'); ok(s.last().high_cut === 60000, 'a filter set by hand stays while tuning in FM');
  s.say({ type: 'metadata', value: { protocol: 'RDS', pi: '0x8202', ps: 'RADIO 2' } });
  const m = s.got.meta.at(-1); ok(m?.stationName === 'RADIO 2' && m?.badge === 'RDS' && m?.pi === '8202', 'RDS arrives, labelled for an app in WFM');
  s.say({ type: 'metadata', value: { protocol: 'RDS', pi: '0x8202', radiotext: 'ON AIR NOW', prog_type: 'Pop music' } }); s.say({ type: 'metadata', value: { protocol: 'RDS', pi: '0x8202', ps: 'RADIO 2' } });
  { const k = s.got.meta.at(-1); ok(k.text === 'ON AIR NOW' && k.pty === 'Pop music', 'RadioText and the programme type stay while other RDS messages arrive'); }
  s.say({ type: 'metadata', value: { protocol: 'RDS', pi: '0x83E1', ps: 'VERONICA' } }); { const k = s.got.meta.at(-1); ok(!k.text && !k.pty && k.pi === '83E1', 'a new station starts clean'); }
  s.bin([6, 1, 0, 2, 0, 3, 0, 4, 0]); ok(played.at(-1)?.c === 2 && played.at(-1)?.r === 48000 && played.at(-1)?.n === 4, 'message type 6 plays as two channels at 48 kHz');
  s.bin([4, 1, 0, 2, 0]); ok(played.at(-1)?.c === 1, 'message type 4 is still one channel'); s.a.destroy?.(); }
{ const s = session([config('wfm'), modes(OLD)]); ok(s.last().mod === 'wfm' && wide(s.last()), 'an older server is asked for wfm, as ever'); ok(!s.got.modes.some((m) => m.stereoChoice), '…and has no switch'); s.a.destroy?.(); }
{ // ★ 12-20 the stereo light, through the adapter: type-6 audio with different channels lights it, equal ones put it out, hiss never does
  const s = session([config('bcfm'), modes(NEW)]); const seen = (s.got.stereo = []);
  let ph = 0, rnd = 7; const R = () => ((rnd = (rnd * 1103515245 + 12345) >>> 0) / 2 ** 31 - 1) * 9000;
  const play = (secs, f) => { for (let k = 0; k < secs * 10; k++) { const b = Buffer.alloc(1 + 4800 * 4); b[0] = 6; for (let i = 0; i < 4800; i++, ph++) { const [l, r] = f(ph); b.writeInt16LE(l | 0, 1 + i * 4); b.writeInt16LE(r | 0, 3 + i * 4); } s.bin(b); } };
  const tone = (p, hz, g) => Math.sin(p * hz * 2 * Math.PI / 48000) * g;
  play(2, (p) => [tone(p, 440, 8000), tone(p, 440, 8000)]); ok(seen.length === 0, 'equal channels: the stereo light stays off');
  play(2, () => [R(), R()]); ok(seen.length === 0, 'hiss between stations does not light it');
  play(2, (p) => [tone(p, 440, 8000) + tone(p, 700, 900), tone(p, 440, 8000)]); ok(seen.at(-1) === true, 'a stereo programme lights it');
  play(3, (p) => [tone(p, 440, 8000), tone(p, 440, 8000)]); ok(seen.at(-1) === true, 'three seconds of a mono voice do not blink it');
  play(4, (p) => [tone(p, 440, 8000), tone(p, 440, 8000)]); ok(seen.at(-1) === false, '…a mono programme puts it out');
  s.a.destroy?.(); }
ok(asked.length > 0 && asked.every((u) => /^VibeSDR\/[\d.]+ \(\+https:\/\/vibesdr\.net\)$/.test(u)), `every page request says who we are (${asked.length})`);
rmSync(dir, { recursive: true, force: true });
console.log(`test-owrx-stereo-fm: ${pass} passed, ${fail} failed`); process.exit(fail ? 1 : 0);
