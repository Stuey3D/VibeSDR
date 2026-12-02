/**
 * The deck's supplemental line (src/constants/deckSupplement.ts) and the VFD NR tag (b101, Stuart 12-02):
 *   ★ priority sat > sync > air, one line, in the airband tag's plain text;
 *   ★ every wording fits its kind's FIXED room (SUPP_CHARS), so the digits never move;
 *   ★ the NR glass tag is NR + THREE fixed cells, the level right-aligned (ControlsBar nrGlassTag — a copy is held here).
 *
 * Run: node --no-warnings scripts/test_deck_supplement.ts
 */
import { deckSupplement, satDopFigure, satSupplement, syncSupplement, SUPP_CHARS } from '../src/constants/deckSupplement.ts';
import { dspGlassParts, isServerBlanker, nrBadgePlain, nrBadgeText, nrGlassTag, SERVER_NR } from '../src/constants/nrBadge.ts';
import { statusSegSlots } from '../src/constants/statusField.ts';

let fails = 0, passes = 0;
function eq(what: string, got: unknown, want: unknown) {
  const g = JSON.stringify(got), w = JSON.stringify(want);
  if (g === w) { passes++; return; }
  fails++;
  console.error(`FAIL ${what}\n   got  ${g}\n   want ${w}`);
}

const b = (offHz: number, dir: 1 | -1 | 0 = 1, dim = false) => ({ dir, dim, offHz, label: 'x' });
eq('840 Hz', satDopFigure(843), '840 Hz');
eq('8.5 kHz', satDopFigure(-8460), '8.5 kHz');
eq('12 kHz', satDopFigure(12400), '12 kHz');
eq('sat up', satSupplement(b(8460))?.text, 'DOPPLER ▲ 8.5 kHz');
eq('sat down', satSupplement(b(-840, -1))?.text, 'DOPPLER ▼ 840 Hz');
eq('sat armed', satSupplement({ dir: 0, dim: true, label: 'x' })?.text, 'DOPPLER ARMED');
eq('sat armed dim', satSupplement({ dir: 0, dim: true, label: 'x' })?.dim, true);
for (let hz = 0; hz <= 60000; hz += 37) {
  const t = satSupplement(b(hz))!.text;
  if ([...t].length > SUPP_CHARS.sat) { eq(`sat fits at ${hz}`, t, `≤ ${SUPP_CHARS.sat} chars`); break; }
}
passes++;

const st = (lock: boolean, offHz: number) => ({ lock, offHz, q: 1, loHz: 0, hiHz: 0, auto: false, cut: false, pilot: false, notchHz: 0 });
eq('sync +5.4', syncSupplement(st(true, 5.4), 'sam', true)?.text, 'SYNC +5.4 Hz');
eq('sync -123.4', syncSupplement(st(true, -123.4), 'sam', true)?.text, 'SYNC −123.4 Hz');
eq('dsb', syncSupplement(st(true, 12), 'dsb', true)?.text, 'DSB +12.0 Hz');
eq('searching', syncSupplement(st(false, 0), 'sam', true)?.text, 'SYNC SEARCHING');
eq('not a sync mode', syncSupplement(st(true, 5), 'am', false), null);
for (let hz = -999; hz <= 999; hz += 7.3) {
  const t = syncSupplement(st(true, hz), 'sam', true)!.text;
  if ([...t].length > SUPP_CHARS.sync) { eq(`sync fits at ${hz}`, t, `≤ ${SUPP_CHARS.sync} chars`); break; }
}
passes++;

const sync = syncSupplement(st(true, 5), 'sam', true);
eq('sat wins', deckSupplement({ sat: b(3000), sync, airTag: 'CH 128.590 · 8.33' })?.kind, 'sat');
eq('sync over air', deckSupplement({ sat: null, sync, airTag: 'CH 128.590 · 8.33' })?.kind, 'sync');
eq('air alone, unchanged', deckSupplement({ sat: null, sync: null, airTag: 'CH 128.590 · 8.33' })?.text, 'CH 128.590 · 8.33');
eq('nothing', deckSupplement({ sat: null, sync: null, airTag: null }), null);

// ── the NR badge (src/constants/nrBadge.ts) ──
eq('adaptive live', nrBadgeText({ serverNr: false, level: 15, adaptive: true, live: 72 }), 'NR72');
eq('manual = the slider value', nrBadgeText({ serverNr: false, level: 15, adaptive: false, live: 72 }), 'NR75');
eq('adaptive, no report yet = the slider', nrBadgeText({ serverNr: false, level: 15, adaptive: true, live: -1 }), 'NR75');
eq('server NR', nrBadgeText({ serverNr: true, level: 0, adaptive: false, live: -1 }), SERVER_NR);
eq('off', nrBadgeText({ serverNr: false, level: 0, adaptive: false, live: -1 }), '');
eq('plain words', [nrBadgePlain('NR72'), nrBadgePlain(SERVER_NR), nrBadgePlain('')], ['NR72', 'NR', 'NR']);
eq('NR72', nrGlassTag('NR72'), 'NR 72');
eq('NR5', nrGlassTag('NR5'), 'NR  5');
eq('NR100', nrGlassTag('NR100'), 'NR100');
eq('plain NR → three dark cells', nrGlassTag(''), 'NR   ');
eq('Kiwi blanker is NB', [isServerBlanker('Noise Blanker'), isServerBlanker('Spectral NR')], [true, false]);
// the glass: every NR form is FIVE cells inside its frame, the server form the node mark + " NR"
for (const t of ['', 'NR5', 'NR72', 'NR100', SERVER_NR]) {
  const g = dspGlassParts(t, ['NB', 'AN'], 'seg');
  const [a, b] = g.frames[0];
  eq(`NR box five cells (${t || 'plain'})`, b - a + 1, 5);
  eq(`three frames (${t || 'plain'})`, g.frames.length, 3);
}
eq('server parts', dspGlassParts(SERVER_NR, [], 'seg').parts, [{ kind: 'node' }, ' NR']);
eq('dot brackets', dspGlassParts('NR72', ['NB'], 'dot').parts, ['[', 'NR 72', ']', '[', 'NB', ']']);
const segRun = dspGlassParts(SERVER_NR, ['NB'], 'seg');
eq('seg cells match the frames', statusSegSlots(segRun.parts, (x) => [...x].map(c => (c === ' ' ? '' : c))).cells.length - 1, segRun.frames[1][1]);

console.log(`${fails ? 'FAIL' : 'ok  '} deck supplement: ${passes} passed, ${fails} failed`);
if (fails) process.exit(1);
