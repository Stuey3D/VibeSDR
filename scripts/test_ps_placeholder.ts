// test_ps_placeholder.ts — an encoder-default RDS PS ("* RDS *") is shown as received, labelled "(No Station Name)"
// (Stuart 12-03: Sloper's 101.0 MHz, PI 5264, PS "* RDS *", RadioText "AMICA (2026)"). src/utils/psPlaceholder.ts and the
// shared readers that use it: the bookmark name, the DX log title / "PS seen", the waterfall's learnt + DX labels.
//   npx tsx scripts/test_ps_placeholder.ts
import { PS_NO_NAME_NOTE, psAsName, psDisplay, psPlaceholder } from '../src/utils/psPlaceholder.ts';
import { bookmarkDefaultName } from '../src/utils/bookmarkName.ts';
import { dxPsSeen, dxTitle, type DxEntry } from '../src/utils/dxLog.ts';
import { bookmarkSignals, dxDialLabel, dxDialName } from '../src/utils/knownSignals.ts';

let pass = 0, fail = 0;
const ok = (c: boolean, what: string) => { c ? pass++ : fail++; console.log(`   ${c ? 'ok  ' : 'FAIL'} ${what}`); };
console.log('test_ps_placeholder');

// ── recognised ──
for (const ps of ['* RDS *', '*RDS*', '* RDS*', '*RDS *', ' * RDS * ', 'RDS', '  RDS   ', 'rds', 'RDS ON', 'RDS  ON', '-RDS-', '- RDS -',
                  '--------', '********', '........', '________', '        ', '', '-', '*'])
  ok(psPlaceholder(ps), `placeholder: ${JSON.stringify(ps)}`);
ok(psPlaceholder(null) && psPlaceholder(undefined), 'null / undefined count as empty');

// ── never a plausible name ──
for (const ps of ['RDS FM', 'RADIO', 'R.D.S.', 'RDS1', 'RDS 1', 'CRDS', 'RDSRADIO', 'BBC R4', 'AMICA', 'KISS FM', '*KISS*', '-KISS-',
                  '* - * - ', '-*-*-*-*', '88888888', '00000000', 'A', 'ON RDS', 'RDS-ON', 'ITALIA', 'RADIO 1', 'R 101'])
  ok(!psPlaceholder(ps), `a name: ${JSON.stringify(ps)}`);

// ── display: as received, then the note ──
ok(PS_NO_NAME_NOTE === '(No Station Name)', 'the note');
ok(psDisplay('* RDS *') === '* RDS * (No Station Name)', '"* RDS *" → "* RDS * (No Station Name)"');
ok(psDisplay('  * RDS *  ') === '* RDS * (No Station Name)', 'trimmed, the inner spacing kept as received');
ok(psDisplay('--------') === '-------- (No Station Name)', '"--------" labelled');
ok(psDisplay('RDS ON') === 'RDS ON (No Station Name)', '"RDS ON" labelled');
ok(psDisplay('BBC R4 ') === 'BBC R4', 'a real name passes through, trimmed');
ok(psDisplay('RDS FM') === 'RDS FM' && psDisplay('R.D.S.') === 'R.D.S.', 'near-misses are left alone');
ok(psDisplay('        ') === '' && psDisplay('') === '' && psDisplay(undefined) === '', 'nothing received → nothing to show');
ok(psAsName('* RDS *') === '' && psAsName(' AMICA ') === 'AMICA', 'psAsName withholds a placeholder as a NAME');

// ── the bookmark name ──
ok(bookmarkDefaultName({ rds: '* RDS *', hz: 101e6 }) === '* RDS * (No Station Name)', 'bookmark: a lone placeholder is offered labelled');
ok(bookmarkDefaultName({ rds: '* RDS *', station: 'Radio Amica', hz: 101e6 }) === 'Radio Amica', 'bookmark: a real station name wins');
ok(bookmarkDefaultName({ rds: '* RDS *', station: '* RDS *', hz: 101e6 }) === '* RDS * (No Station Name)',
   "bookmark: the bar's own copy of the placeholder is not 'something better'");
ok(bookmarkDefaultName({ rds: '* RDS * (No Station Name)', hz: 101e6 }) === '* RDS * (No Station Name)', 'bookmark: an already-labelled name is not labelled twice');
ok(bookmarkDefaultName({ rds: 'BBC R4', station: 'Radio 4', hz: 93.5e6 }) === 'BBC R4', 'bookmark: a real PS still comes first');
ok(bookmarkDefaultName({ station: 'RDS', hz: 101e6 }) === 'RDS', "bookmark: a person's own station name is theirs, even 'RDS'");

// ── the DX log ──
const fm = (o: Partial<DxEntry>): DxEntry => ({ id: 1, band: 'FM', key: 'k', class: 'dx', freqKhz: 101000, pi: '5264', ...o } as DxEntry);
ok(dxTitle(fm({ ps: '* RDS *' })) === '* RDS * (No Station Name)', 'DX log title labelled');
ok(dxTitle(fm({ ps: 'AMICA' })) === 'AMICA', 'DX log title: a name unchanged');
ok(dxTitle(fm({ ps: '   ' })) === 'PI 5264', 'DX log title: an all-space PS still falls back to the PI');
ok(dxPsSeen(fm({ psVariants: ['* RDS *', 'AMICA'] })) === 'PS seen: * RDS * (No Station Name) · AMICA', '"PS seen" labels the placeholder');
ok(dxPsSeen(fm({ psVariants: ['AMICA'] })) === '', '"PS seen" only when more than one');

// ── waterfall labels: DX catches and LEARNT FM names; a personal bookmark is the person's ──
ok(dxDialName({ band: 'FM', ps: '* RDS *', pi: '5264', freqKhz: 101000 } as any) === '* RDS * (No Station Name)', 'DX dial name labelled');
ok(dxDialLabel({ band: 'FM', ps: '* RDS *', pi: '5264', freqKhz: 101000, lastHeard: 0 } as any, 0).startsWith('* RDS * (No Station Name) · DX'),
   'DX dial label: the note is not cut to 16 characters');
ok(dxDialLabel({ band: 'FM', ps: 'A VERY LONG STATION NAME', pi: '5264', freqKhz: 101000, lastHeard: 0 } as any, 0).startsWith('A VERY LONG STA…'),
   'DX dial label: a long real name is still shortened');
const learnt = bookmarkSignals([], [{ name: '* RDS *', frequency: 101e6, mode: 'wfm', source: 'server', manual: false, nameSrc: 2 }], false);
ok(learnt.length === 1 && learnt[0].label === '* RDS * (No Station Name)', 'learnt FM label labelled');
const mine = bookmarkSignals([{ name: 'RDS', frequency: 101e6, mode: 'wfm' }], [], false);
ok(mine.length === 1 && mine[0].label === 'RDS', "a personal bookmark's label is left as typed");

console.log(`\n  ${pass} passed, ${fail} failed`);
process.exit(fail ? 1 : 0);
