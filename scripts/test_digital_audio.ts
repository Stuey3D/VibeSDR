/**
 * test_digital_audio.ts — ★★★ 12-12 the app's half of two web changes:
 *   1. NO NR ON ANY DIGITAL MODE (web 8ee78bcb2 / 067530a89 / 7255d5155): src/utils/digitalAudio.ts, and the wiring in
 *      VibeServerWsClient (setDigitalAudio — every send and the native pump held off, the wishes kept), SDRScreen (no badges,
 *      reports not painted, the phone's own radio) and AudioSheet (the NOISE section → the note).
 *   2. THE DAB GAIN'S STAGE in the meter's line (web c200ae5cd / 9bda74bdc): src/utils/dabGainStage.ts and its wiring.
 *   Run: node --no-warnings scripts/test_digital_audio.ts
 * ★ SILENT: no audio, no network.
 */
import { readFileSync } from 'node:fs';
import { digitalAudioMode, digitalNoiseNote } from '../src/utils/digitalAudio.ts';
import { DAB_GAIN_FRESH_MS, dabGainLine, dabLabelWithGain, parseDabGain, withDabGain } from '../src/utils/dabGainStage.ts';

let pass = 0, fail = 0;
const ok = (c: boolean, what: string) => { (c ? pass++ : fail++); console.log(`  ${c ? 'ok  ' : 'FAIL'} ${what}`); };
const rd = (p: string) => readFileSync(new URL(`../${p}`, import.meta.url), 'utf8');

console.log('── 1. which modes are digital ──');
ok(digitalAudioMode(true, 'wfm') === 'DAB', 'DAB (its demod underneath reads WFM)');
ok(digitalAudioMode(false, 'drm') === 'DRM' && digitalAudioMode(false, 'freedv') === 'FreeDV'
   && digitalAudioMode(false, 'm17') === 'M17' && digitalAudioMode(false, 'dvsig') === 'Digital voice', 'DRM, FreeDV, M17, DV — the web\'s names');
ok(['usb', 'lsb', 'am', 'sam', 'nfm', 'wfm', 'cwu', ''].every((m) => digitalAudioMode(false, m) === ''), 'every analogue mode: not digital');
ok(digitalAudioMode(false, null) === '' && digitalAudioMode(false, undefined) === '', 'no mode yet: not digital');
const web = rd('web/client/index.html');
ok(web.includes('is digital: the audio arrives finished, so noise reduction, the blanker and the notches don&rsquo;t apply.')
   && digitalNoiseNote('DRM') === 'DRM is digital: the audio arrives finished, so noise reduction, the blanker and the notches don’t apply.',
   'the note is the web\'s, word for word');

console.log('── 2. the WS client holds them off and keeps the wishes ──');
const ws = rd('src/services/VibeServerWsClient.ts');
ok(/setDigitalAudio\(on: boolean\) \{\s*if \(on === this\.digital\) return;/.test(ws), 'setDigitalAudio: idempotent');
ok(ws.includes('nrMessage(this.nrRouteNow(), on && !this.digital,'), 'setNrEnabled: NR sent off while digital');
ok(ws.includes('notchMessage(this.nrRouteNow(), on && !this.digital)'), 'setNotch: off while digital');
ok(ws.includes('mainsMessage(this.nrRouteNow(), on && !this.digital, hz,'), 'setMainsNotch: off while digital');
ok(ws.includes('this.nrWant.on && !dg, this.nrWant.strength') && ws.includes('notchMessage(route, this.notchWant && !dg)')
   && ws.includes('mainsMessage(route, this.mainsWant && !dg,'), 'a change of route re-says them held off too');
ok(ws.includes('?.setVibeClientNr?.(true, w.on && !dg,') && ws.includes('this.notchWant === true && !dg)')
   && ws.includes('?.setVibeClientMains?.(this.mainsWant === true && !dg,') && ws.includes('?.setVibeClientHiss?.(!dg)')
   && ws.includes('?.setVibeClientWfm?.(this.nrWfm && !dg)'), 'the phone\'s own engine: NR, notch, EN, hiss shelf and G all held off');
ok(/if \(this\.nrWantSet\) \{ const m = nrMessage\(route, this\.nrWant\.on && !on,/.test(ws)
   && /if \(this\.notchWant !== null\) \{ const m = notchMessage\(route, this\.notchWant && !on\)/.test(ws)
   && /if \(this\.mainsWant !== null\) this\._sendCtl\(mainsMessage\(route, this\.mainsWant && !on,/.test(ws),
   'entering / leaving: only what the listener said is re-said — leaving puts it back');
ok(!/this\.nrWant = \{ on: on && /.test(ws) && !/this\.notchWant = on && /.test(ws), 'the wishes themselves are never overwritten by the hold');
const kt = rd('android/app/src/main/java/com/vibesdr/app/VibeStreamModule.kt');
const sw = rd('ios/VibeSDR/VibePowerModule.swift'), m = rd('ios/VibeSDR/VibePowerModule.m');
ok(/fun setVibeClientHiss\(on: Boolean\)/.test(kt) && sw.includes('@objc func setVibeClientHiss(_ on: Bool)')
   && m.includes('RCT_EXTERN_METHOD(setVibeClientHiss:(BOOL)on)'), 'setVibeClientHiss is bridged on both platforms');

console.log('── 3. the screen ──');
const sdr = rd('src/screens/SDRScreen.tsx');
ok(sdr.includes("const digiMode = isLocal ? digitalAudioMode(dabOn, status.mode) : '';"), 'digiMode from DAB + the mode (a VibeServer / own radio)');
ok(/setDigitalAudio\?\.\(!!digiMode\);\s*\}, \[connected, digiMode\]\);/.test(sdr), 'told on every change and every connect');
ok(sdr.includes('dspNr={!digiMode &&') && sdr.includes('dspNb={!digiMode &&') && sdr.includes('!digiMode && status.mode !== \'wfm\' && (hetNotchMode')
   && sdr.includes('setEnBadge(mainsKnown && mainsOn && !digiMode &&'), 'no NR / NB / AN / EN badge on a digital mode');
ok(sdr.includes('if (digiRef.current) return;   // ★★★ 12-12 held off by us') && sdr.includes('> 4000 && !digiRef.current) { setMainsOn('),
   'the server\'s held-off reports are not painted over the choice');
ok(/LocalHw\?\.setNR\?\.\(!digiMode && lvl > 0\);/.test(sdr), 'the phone\'s own radio: held off and put back');
ok(sdr.includes('digitalNote={digiMode ? digitalNoiseNote(digiMode) : undefined}'), 'the audio sheet is told');
const as = rd('src/components/AudioSheet.tsx');
ok(as.includes('{noiseGroup && !!digitalNote && <Text style={st.iqNote}>{digitalNote}</Text>}')
   && as.includes('{noiseGroup && !digitalNote && (<>'), 'AudioSheet: the NOISE rows give way to the note (no dead controls)');

console.log('── 4. the DAB gain stage ──');
const g = (stage: string, db: number, at = 0) => parseDabGain({ type: 'dabgain', stage, db }, at)!;
ok(parseDabGain({ type: 'sigtags' }, 0) === null && parseDabGain(null, 0) === null, 'not a dabgain: null');
ok(dabGainLine(g('settling', 9.7), 1e9) === 'Setting the gain…', 'settling: "Setting the gain…", for as long as it lasts');
ok(dabGainLine(g('set', 1.4), 100) === 'Gain set 1.4 dB' && dabGainLine(g('saved', 14.4), 100) === 'Saved gain 14.4 dB', 'set / saved, with the gain');
ok(dabGainLine(g('set', 1.4), DAB_GAIN_FRESH_MS + 1) === '' && dabGainLine(g('saved', 1.4), DAB_GAIN_FRESH_MS) === '', '…for 6 s, then nothing');
ok(dabGainLine(g('', 0), 0) === '' && dabGainLine(null, 0) === '', 'left the block / nothing yet: nothing');
ok(withDabGain('3 % frames lost', 'Gain set 1.4 dB') === 'Gain set 1.4 dB · 3 % frames lost'
   && withDabGain(undefined, 'Setting the gain…') === 'Setting the gain…' && withDabGain('x', '') === 'x' && withDabGain(undefined, '') === undefined,
   'the stage goes BEFORE the detail (9bda74bdc), " · " only between two');
ok(ws.includes("if (msg.type === 'dabgain') {\n      this.callbacks.onDabGain?.(msg);"), 'the WS client hands dabgain to the screen');
ok(sdr.includes('dabMeter={dabMeterShown}') && sdr.includes('withDabGain(base.detail, line)') && sdr.includes('dabQuality ?? DAB_SEARCHING'),
   'the screen puts it in the meter — searching too');

// ★★ 12-16 not "Multiplex weak" while the gain settles (Stuart's 7D screenshot: MER 25 dB, OVERLOAD, "Multiplex weak")
{
  const set = dabLabelWithGain('Multiplex weak', 'No or heavily broken audio', 'Setting the gain…');
  ok(set.label === 'Setting the gain…' && set.advice === '' && !set.gainInDetail, 'settling: the label is the gain stage, no "weak", no advice');
  const done = dabLabelWithGain('Multiplex strong', 'Clear audio', 'Gain set 1.4 dB');
  ok(done.label === 'Multiplex strong' && done.advice === 'Clear audio' && done.gainInDetail, '"Gain set" stays in the detail, the verdict stands');
  ok(dabLabelWithGain('No signal', '', 'Setting the gain…').label === 'No signal', '"No signal" is left alone');
  ok(dabLabelWithGain('Multiplex weak', 'x', '').label === 'Multiplex weak', 'no gain news: as before');
  const web = rd('web/client/src/mobile.ts'), app = rd('src/screens/SDRScreen.tsx');
  ok(/dabLabelWithGain\(q\.label, q\.advice, gl\)/.test(web) && /put\(\$\('mDabQLbl'\), lab\.label\)/.test(web)
     && /dabLabelWithGain\(base\.label, base\.advice, line\)/.test(app), 'both clients use it (web bar, app meter)');
}
console.log(`test_digital_audio: ${pass} passed, ${fail} failed`);
if (fail) process.exit(1);
