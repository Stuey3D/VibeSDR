// test_sat_scroll_app.ts — ★★★ beta98 A LIVE LIST NEVER MOVES THE SATELLITES PANEL, the app's half (src/components/SatellitePanel.tsx,
// Stuart 11-28: ORBCOMM packets pouring in made the panel "bounce about" under his finger on the way to the pass list). No
// React Native renderer runs here, so the rule is checked where it lives: every live list in the panel sits in a LiveBox
// (a FIXED-height ScrollView of its own, maintainVisibleContentPosition so the reader's place holds), its rows carry STABLE
// keys (the packet, the line — never the index, which would make every row "new" each time one is added and defeat the
// anchoring), one-line readouts are one line, and the constellation card's readouts are always there, one line each.
// The web's half — the same rules measured in a real browser at 5 packets a second — is scripts/test-web-sat-scroll.mjs.
import fs from 'node:fs';
import path from 'node:path';
import { lineKeys, LIVE_ROW_H } from '../src/utils/liveList';
import { orbPktKey, ORB_PKTS_MAX, type OrbPkt } from '../src/services/orbcomm';

let fail = 0;
const ok = (c: boolean, what: string) => { console.log(`   ${c ? 'ok  ' : 'FAIL'} ${what}`); if (!c) fail++; };
const src = fs.readFileSync(path.join(__dirname, '..', 'src/components/SatellitePanel.tsx'), 'utf8');
const card = fs.readFileSync(path.join(__dirname, '..', 'src/components/ConstellationCard.tsx'), 'utf8');

console.log('── the keys ──');
const pk = (t: number, rf: number, hex: string): OrbPkt => ({ t, norad: 1, type: 'downlink', snr: 9, rf, sat: 'FM1', text: 'x', hex, raw: false, fixed: 0 });
const ks = [pk(100, 137287500, ''), pk(100, 137290000, ''), pk(101, 137287500, ''), pk(100, 137287500, '1A 30')].map(orbPktKey);
ok(new Set(ks).size === 4, `a packet's key is its time, carrier and bytes (${ks.join(' · ')})`);
ok(orbPktKey(pk(100, 137287500, '')) === ks[0], 'the same packet keeps its key as others arrive');
const lk = lineKeys(['a', 'b', 'a', 'a']);
ok(lk.join() === 'a#0,b#0,a#1,a#2', `plain lines: text + occurrence (${lk.join(', ')})`);
ok(lineKeys(['n', 'a', 'b', 'a', 'a'])[2] === 'b#0' && lineKeys(['n', 'a', 'b', 'a', 'a'])[1] === 'a#0', 'a line keeps its key when a new line arrives above it');
ok(ORB_PKTS_MAX >= 40, `the packets box holds all ${ORB_PKTS_MAX} kept (scroll for older)`);

console.log('── the panel ──');
ok(/export function LiveBox[\s\S]{0,600}style=\{\{ height: rows \* LIVE_ROW_H \+ 4, flexGrow: 0 \}\}[\s\S]{0,200}maintainVisibleContentPosition=\{\{ minIndexForVisible: 0/.test(src),
   'LiveBox: a fixed height, its own scroll, the reader\'s place kept (maintainVisibleContentPosition)');
ok(LIVE_ROW_H === 15 && /mono:\s*\{[^}]*lineHeight: 15/.test(src) && /from '\.\.\/utils\/liveList'/.test(src), 'its row height is the mono line\'s');
for (const [name, re] of [
  ['ORBCOMM recent packets', /<LiveBox rows=\{8\} testID="satOrbPackets">\s*\{p\.orbcomm\?\.pkts\.length \? p\.orbcomm\.pkts\.map\(\(k\) => \(\s*<View key=\{orbPktKey\(k\)\}>/],
  ['ORBCOMM birds', /<LiveBox rows=\{9\} testID="satOrbBirds">/],
  ['APRS packet lines', /<LiveBox rows=\{8\} testID="satPackets">[\s\S]{0,200}lineKeys\(ls\)[\s\S]{0,80}key=\{ks\[i\]\}/],
  ['VFO B packet lines', /<LiveBox rows=\{8\}>\s*\{p\.bPackets\?\.length \? \(\(ls\) => \{ const ks = lineKeys\(ls\)/],
  ['the skimmer\'s spots', /<LiveBox rows=\{6\} testID="satXpdrHeard">/],
  ['the transponder finder\'s rows', /<LiveBox rows=\{11\} testID="satXpdrRows">/],
  ['telemetry values', /<LiveBox rows=\{7\}><View style=\{s\.tlmGrid\}>/],
  ['a CW beacon\'s text', /<LiveBox rows=\{4\}><Text style=\{s\.mono\} selectable>\{satCwTail\(p\.cwText/],
  ['a skimmed beacon\'s list', /<LiveBox rows=\{6\}><Text style=\{s\.mono\} selectable>\{satBeaconText\(p\.beacon\)/],
] as Array<[string, RegExp]>) ok(re.test(src), `${name}: in a fixed box`);
ok(!/pkts\.slice\(0, 20\)\.map\(\(k, i\)|key=\{`\$\{k\.t\}\.\$\{i\}`\}/.test(src), 'no packet keyed by its index');
ok(/<Text style=\{s\.detailNp\} numberOfLines=\{1\}>\{orbNoteText\(orbStatus\) \|\| ' '\}<\/Text>/.test(src)
   && /numberOfLines=\{1\}>\{orbCountsText\(orbStatus\?\.counts\) \? `Packets: /.test(src), 'ORBCOMM\'s note and counts: always one line each');
ok((src.match(/s\.state2\]\} numberOfLines=\{2\}>\{stateLine\}/g) || []).length === 2 && /state2:\s*\{ minHeight: 2 \* 15 \}/.test(src), 'the decoder\'s line: always two lines high, never more');

console.log('── the constellation card ──');
ok(/numberOfLines=\{1\}>\{h \? constSnrText\(h\) : ' '\}/.test(card) && /numberOfLines=\{1\}>\{\(h && constModeText\(h\)\) \|\| ' '\}/.test(card)
   && /numberOfLines=\{1\}>\{\(h && constCodeText\(h\)\) \|\| ' '\}/.test(card) && /numberOfLines=\{1\}>\{h \? constFramesText\(h\) : ' '\}/.test(card),
   'every readout line always there, one line each');
ok(/lights: \{[^}]*minHeight: 40/.test(card) && /\(h\?\.lights \?\? \[\]\)\.map/.test(card), 'the lights row: always there, a fixed minimum height');

console.log(fail ? `\n${fail} FAILED` : '\nall passed');
process.exit(fail ? 1 : 0);
