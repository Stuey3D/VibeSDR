/**
 * ★★★ b101-iq-decoders2 THE DECODER PATH (src/services/decoderInput.ts; docs/v12/IQ-DECODERS.md): which side decodes, and
 * on what — automatic, from the server's `decoderInput` capability. Capability present / absent / an older server, every
 * server type, the dial modes, and the attach ack's word.
 */
import { readFileSync } from 'node:fs';
import { decoderPath, parseDecoderInput, parseInputWord, serverExtOf, isVibeEngine } from '../src/services/decoderInput.ts';

let pass = 0, fail = 0;
const ok = (c: boolean, m: string) => { if (c) { pass++; console.log('   ok  ', m); } else { fail++; console.log('   FAIL', m); } };

// what a b101-iq-decoders2 server sends (DecoderHost::inputCapsJson)
const NEW = {
  decoderInput: {
    v: 1,
    iq: ['fsk', 'wefax', 'sstv', 'time', 'msf', 'dcf77', 'rwm', 'wwv', 'wwvb', 'jjy', 'tdf', 'cw', 'psk', 'mfsk', 'olivia', 'thor', 'hell',
         'jtty', 'ncdxf', 'balloon', 'tones', 'ale', 'same', 'aprs', 'fctlm', 'spots', 'hfdl', 'dsc', 'sitora', 'navtex', 'selcal',
         'cwskim', 'pskskim', 'rttyskim', 'lrpt', 'orbcomm', 'xpdr', 'vor', 'sarsat'],
    tapModes: ['usb', 'lsb', 'cw', 'cwu', 'cwl', 'cwr'],
    hf: ['hfdl', 'dsc', 'sitora', 'navtex', 'selcal'],
  },
};

console.log('parsing the capability');
const caps = parseDecoderInput(NEW);
ok(!!caps && caps.v === 1 && caps.iq.has('wefax') && caps.tapModes.has('usb') && caps.hf.has('selcal'), 'v1 parsed');
ok(parseDecoderInput({}) === null, 'an older server (no field): null');
ok(parseDecoderInput({ decoderInput: { iq: ['wefax'] } }) === null, 'no version: not trusted');
ok(parseDecoderInput({ decoderInput: 'yes' }) === null && parseDecoderInput(null) === null, 'junk: null');
const fut = parseDecoderInput({ decoderInput: { v: 2, iq: ['wefax', '<script>', 7], tapModes: ['usb'], hf: [], extra: 1 } });
ok(!!fut && fut.v === 2 && fut.iq.has('wefax') && fut.iq.size === 1, 'a later version with the same fields is read the same; bad names dropped');

console.log('the extension names');
ok(serverExtOf('rtty') === 'fsk' && serverExtOf('rtty', { rttySkim: true }) === 'rttyskim', 'RTTY = fsk / rttyskim');
ok(serverExtOf('cw') === 'cw' && serverExtOf('cw', { cwSkim: true }) === 'cwskim' && serverExtOf('psk', { pskSkim: true }) === 'pskskim', 'CW / PSK one signal or skimmer');
ok(serverExtOf('wefax') === 'wefax', 'others as they are');

console.log('an updated VibeServer');
for (const d of ['wefax', 'fsk', 'sstv', 'psk', 'cw', 'mfsk', 'hell', 'spots', 'ale', 'jtty'])
  ok(decoderPath('vibeserver', caps, d, 'usb') === 'server-iq', `${d} on USB: the server, on IQ`);
ok(decoderPath('vibeserver', caps, 'wefax', 'lsb') === 'server-iq', 'LSB too');
ok(decoderPath('vibeserver', caps, 'cw', 'cwu') === 'server-iq' && decoderPath('vibeserver', caps, 'cw', 'cw') === 'server-iq', 'CW dials');
ok(decoderPath('vibeserver', caps, 'aprs', 'nfm') === 'server-audio' && decoderPath('vibeserver', caps, 'same', 'nfm') === 'server-audio',
   'an FM dial: the server, on the listener’s audio (the tap is not FM audio)');
ok(decoderPath('vibeserver', caps, 'wefax', 'am') === 'server-audio', 'an AM dial: the server, on audio');
ok(decoderPath('vibeserver', caps, 'navtex', 'usb') === 'server-iq' && decoderPath('vibeserver', caps, 'selcal', 'am') === 'server-iq'
   && decoderPath('vibeserver', caps, 'selcal', 'nfm') === 'server-audio', 'the HF data decoders: IQ on anything but FM');
ok(decoderPath('vibeserver', caps, 'cwskim', 'am') === 'server-iq' && decoderPath('vibeserver', caps, 'lrpt', 'wfm') === 'server-iq',
   'a decoder with its own IQ slice: IQ whatever the dial');
ok(decoderPath('vibeserver', caps, 'whisper', 'usb') === 'server-audio', 'not listed: the server, on audio');
ok(decoderPath('rtltcp', caps, 'wefax', 'usb') === 'server-iq' && decoderPath('spyserver', caps, 'fsk', 'usb') === 'server-iq',
   'the app’s own engine (rtl_tcp, SpyServer, the phone’s radio) is a VibeServer');

console.log('an older VibeServer (no capability)');
for (const d of ['wefax', 'fsk', 'cw', 'navtex', 'selcal'])
  ok(decoderPath('vibeserver', null, d, 'usb') === 'server-audio', `${d}: the server, on the listener’s audio (as before) — never on this device`);

console.log('other server types');
ok(decoderPath('kiwi', caps, 'wefax', 'usb') === 'device-audio' && decoderPath('web888', null, 'fsk', 'usb') === 'device-audio',
   'KiwiSDR / Web-888: this device, on the Kiwi’s audio');
ok(decoderPath('ubersdr', caps, 'wefax', 'usb') === 'server-own' && decoderPath('owrx', null, 'fsk', 'usb') === 'server-own',
   'UberSDR / OpenWebRX: their own server decoders — the app is a view');
ok(decoderPath('fmdx', null, 'wefax', 'usb') === 'none', 'FM-DX: none');
ok(isVibeEngine('vibeserver') && !isVibeEngine('kiwi') && !isVibeEngine(undefined), 'isVibeEngine');

console.log('the server’s own word');
ok(parseInputWord('iq') === 'iq' && parseInputWord('audio') === 'audio' && parseInputWord(undefined) === null && parseInputWord('x') === null,
   'the ack’s input: iq / audio / not said');

console.log('the rule in the app: on a VibeServer only transcription runs on this device');
const screen = readFileSync(new URL('../src/screens/SDRScreen.tsx', import.meta.url), 'utf8');
// the on-device decoder sidecar (startDecoderService / feedDecoderPcm) is started for a Kiwi only
const svc = screen.split('startDecoderService')[0].slice(-600);
ok(/if \(!isKiwi\) \{ setDecoderBase\(baseUrl\); return; \}/.test(svc), 'SDRScreen: the on-device decoder service starts only for a Kiwi');
const feeders = ['src/services/VibeServerAdapter.ts', 'src/services/UberSDRAdapter.ts', 'src/services/OwrxAdapter.ts']
  .filter((f) => readFileSync(new URL('../' + f, import.meta.url), 'utf8').includes('feedDecoderPcm'));
ok(feeders.length === 0, 'no VibeServer / UberSDR / OpenWebRX adapter feeds the on-device decoders (' + feeders.join(', ') + ')');
ok(screen.includes('decoderPath(route.params.serverType'), 'SDRScreen works the path out at every attach');
const dc = readFileSync(new URL('../src/services/DecoderClient.ts', import.meta.url), 'utf8');
ok(dc.includes("m.type === 'decoder_input'") && dc.includes('parseInputWord(m.input)'), 'DecoderClient reads the ack’s input and decoder_input');

console.log(`\n${pass} passed, ${fail} failed`);
process.exit(fail ? 1 : 0);
