/**
 * test_freedv.ts — src/services/freedv.ts, the ONE RULE the app and the web client both read for FreeDV as a mode
 * (docs/v12/FREEDV.md): what is offered, the report, the VTS line, the passband side, the message.
 *   Run: node --no-warnings --max-old-space-size=512 scripts/test_freedv.ts
 * ★ SILENT: no audio, no network.
 */
import { FREEDV_SUBS, FREEDV_SIDEBANDS, freedvSidebandLabel, freedvOffered, freedvPassband, freedvSidebandAt, freedvSubMessage, freedvSubLabel, freedvVts, parseFreeDv } from '../src/services/freedv.ts';

let pass = 0, fail = 0;
const ok = (c: boolean, what: string) => { (c ? pass++ : fail++); console.log(`  ${c ? 'ok  ' : 'FAIL'} ${what}`); };
const eq = (a: unknown, b: unknown) => JSON.stringify(a) === JSON.stringify(b);

console.log('── offered only where the server lists it ──');
ok(freedvOffered(undefined).length === 0 && freedvOffered({}).length === 0, 'no list (another backend, an older server) → none');
ok(freedvOffered({ modes: ['usb', 'lsb', 'drm'], freedvSubs: ['700D'] }).length === 0, '"freedv" not in modes (no libcodec2) → none, whatever freedvSubs says');
ok(eq(freedvOffered({ modes: ['freedv'], freedvSubs: ['1600', '700D'] }), ['700D', '1600']), 'our key order, only what the library runs');
ok(eq(freedvOffered({ modes: ['freedv'], freedvSubs: ['700D', '700E', '1600', '2020'] }), ['700D', '700E', '1600']), 'unknown sub-modes ignored');
// ★ V12 RADE: V2 (FreeDV 3, 12-25) first, then V1 (still "RADE" on the wire); a server with RADE alone offers just those
ok(eq(freedvOffered({ modes: ['freedv'], freedvSubs: ['700D', '700E', '1600', 'RADE', 'RADEV2'] }), [...FREEDV_SUBS]) && FREEDV_SUBS[0] === 'RADEV2' && FREEDV_SUBS[1] === 'RADE', 'RADE V2, RADE V1, then 700D 700E 1600');
ok(eq(freedvOffered({ modes: ['freedv'], freedvSubs: ['RADEV2', 'RADE'] }), ['RADEV2', 'RADE']), 'RADE alone (a server without libcodec2)');
ok(eq(freedvOffered({ modes: ['freedv'], freedvSubs: ['RADE', '700D'] }), ['RADE', '700D']), 'an older server: V1 only, no V2 key');
ok(freedvSubLabel('RADEV2') === 'RADE V2' && freedvSubLabel('RADE') === 'RADE V1' && freedvSubLabel('700D') === '700D', 'key legends: RADE V2 / RADE V1');
ok(freedvVts(parseFreeDv({ type: 'freedv', sub: 'auto', state: 'sync', mode: 'RADEV2', snr: 8 })) === 'FreeDV RADE V2 · 8 dB', 'V2 in sync on the line');

console.log('── the report ──');
ok(parseFreeDv({ type: 'drm' }) === null && parseFreeDv(null) === null, 'not a report → null');
const s0 = parseFreeDv({ type: 'freedv', sub: 'auto', sb: 'usb', state: 'search', mode: '' })!;
ok(s0 && !s0.sync && s0.mode === '' && s0.sub === 'auto' && s0.snr === undefined, 'searching');
const s1 = parseFreeDv({ type: 'freedv', sub: 'auto', sb: 'lsb', state: 'sync', mode: '700D', snr: 6.4, text: 'G4ABC Stuart\u0007' })!;
ok(s1.sync && s1.mode === '700D' && s1.snr === 6 && s1.sb === 'lsb' && s1.text === 'G4ABC Stuart', 'in sync: mode, SNR rounded, sideband, text kept printable');
ok(parseFreeDv({ type: 'freedv', sub: '2020', state: 'search' })!.sub === 'auto', 'an unknown choice reads as AUTO');
ok(parseFreeDv({ type: 'freedv', state: 'search', mode: '700D', snr: 3 })!.snr === undefined, 'no SNR while searching');

console.log('── the VTS line ──');
ok(freedvVts(null) === 'FreeDV · searching', 'before the first report');
ok(freedvVts(s0) === 'FreeDV · searching', 'AUTO searching');
ok(freedvVts(parseFreeDv({ type: 'freedv', sub: '1600', state: 'search' })) === 'FreeDV 1600 · searching', 'a manual choice searching names it');
ok(freedvVts(s1) === 'FreeDV 700D · 6 dB · G4ABC Stuart', 'in sync: mode · SNR · text');
ok(freedvVts(s1).length <= 40, 'short enough for the R36S');

console.log('── RADE: its end-of-over callsign is "last", shown only while searching ──');
{
  const r = parseFreeDv({ type: 'freedv', sub: 'auto', sb: 'usb', state: 'sync', mode: 'RADE', snr: 3.6, last: 'M0ABC' })!;
  ok(r.sync && r.mode === 'RADE' && r.snr === 4 && r.last === 'M0ABC', 'RADE in sync: mode, SNR, the previous over\'s callsign kept');
  ok(freedvVts(r) === 'FreeDV RADE V1 · 4 dB', 'in sync the line never shows "last" — the talker may be the other station');
  const q = parseFreeDv({ type: 'freedv', sub: 'auto', sb: 'lsb', state: 'search', mode: '', last: ' G4ABC\u0007 ' })!;
  ok(q.last === 'G4ABC', '"last" kept printable and trimmed');
  ok(freedvVts(q) === 'FreeDV · last G4ABC', 'searching: the over that has just ended, in place of "searching"');
  ok(freedvVts(parseFreeDv({ type: 'freedv', sub: 'RADE', sbSel: 'usb', state: 'search', last: 'DG4SDX' })) === 'FreeDV RADE V1 USB · last DG4SDX', '…with a manual choice and a side');
  ok(freedvVts(parseFreeDv({ type: 'freedv', sub: 'RADE', sbSel: 'usb', state: 'search', last: 'DG4SDX' })).length <= 40, 'short enough for the R36S');
  ok(parseFreeDv({ type: 'freedv', state: 'search', last: 'X'.repeat(40) })!.last!.length === 32, '"last" clipped (V2: 32 characters)');
  ok(parseFreeDv({ type: 'freedv', sub: 'RADE', state: 'search' })!.sub === 'RADE', 'RADE chosen by hand reads back');
}

console.log('── the passband side and the message ──');
ok(eq(freedvPassband('usb'), [50, 2700]) && eq(freedvPassband('lsb'), [-2700, -50]), 'USB above the dial, LSB below');
ok(freedvSidebandAt(7.174e6) === 'usb' && freedvSidebandAt(3.625e6) === 'usb' && freedvSidebandAt(14.236e6) === 'usb', 'the server\'s rule: USB on every band (FreeDV 3)');
ok(eq(freedvSubMessage('700E'), { type: 'freedv_sub', sub: '700E' }) && eq(freedvSubMessage(null), { type: 'freedv_sub' }), 'freedv_sub, with and without a choice');


console.log('── the sideband override (AUTO / USB / LSB) ──');
ok(freedvSidebandAt(7.177e6, 'usb') === 'usb' && freedvSidebandAt(14.236e6, 'lsb') === 'lsb' && freedvSidebandAt(7.177e6, 'auto') === 'usb', 'a chosen side wins over the convention; AUTO keeps it');
ok(eq(freedvSubMessage(null, 'lsb'), { type: 'freedv_sub', sb: 'lsb' }) && eq(freedvSubMessage('700D', 'auto'), { type: 'freedv_sub', sub: '700D', sb: 'auto' }), 'freedv_sub carries the sideband');
ok(parseFreeDv({ type: 'freedv', sb: 'usb', sbSel: 'usb', state: 'search' })!.sbSel === 'usb', 'the report\'s chosen side');
ok(parseFreeDv({ type: 'freedv', sb: 'lsb', state: 'search' })!.sbSel === 'auto', 'an older server (no sbSel) reads as AUTO');
ok(parseFreeDv({ type: 'freedv', sbSel: 'wsb', state: 'search' })!.sbSel === 'auto', 'nonsense reads as AUTO');
ok(freedvVts(parseFreeDv({ type: 'freedv', sub: 'auto', sbSel: 'lsb', state: 'search' })) === 'FreeDV LSB · searching', 'a chosen side searching names it');
ok(freedvVts(parseFreeDv({ type: 'freedv', sub: '700E', sbSel: 'usb', state: 'search' })) === 'FreeDV 700E USB · searching', '…with a chosen sub-mode');
ok(freedvVts(parseFreeDv({ type: 'freedv', sub: 'auto', sbSel: 'usb', state: 'sync', mode: '700D', snr: 3 })) === 'FreeDV 700D · 3 dB', 'in sync the line is unchanged');
ok(freedvSidebandAt(5.3685e6) === 'usb' && freedvSidebandAt(5.2e6) === 'usb', '60 m and its neighbours USB under AUTO');
ok(FREEDV_SIDEBANDS.join(',') === 'auto,usb,lsb' && freedvSidebandLabel('lsb') === 'LSB', 'the keys: AUTO USB LSB');

console.log(`\n${pass} passed, ${fail} failed`);
process.exit(fail ? 1 : 0);
