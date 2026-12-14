// test_air_sea_ask.ts — ★★★ 12-09 (Stuart, GitHub #86) AIR & SEA LIVE ASKS, NOTHING IS TAKEN ON ENTRY:
//   · AIR & SEA LIVE opens the map with the radio where it was; TUNE opens by itself ONCE with "Use this radio to decode?"
//   · the VIEWER in a radio session (the app's VIEWS → AIR & SEA) has TUNE too — closed, never asking
//   · ★★★ a map with NO radio session (the landing / directory: the web's standalone map and ?view=airsea tab, the app's
//     AirSeaScreen) has NO radio card at all — viewing must never take a radio someone else is listening on
//   · a one-mode server still goes straight in (nothing to choose; the map is that radio's only screen)
//   npx tsx scripts/test_air_sea_ask.ts
import { readFileSync } from 'node:fs';
import { tuneOffered, airSeaLiveAction, AIR_SEA_ASK } from '../src/services/airSeaTune';

let pass = 0, fail = 0;
const ok = (c: unknown, m: string) => { if (c) { pass++; console.log(`   ok   ${m}`); } else { fail++; console.log(`   FAIL ${m}`); } };
const rd = (p: string) => readFileSync(new URL(`../${p}`, import.meta.url), 'utf8');

console.log('── the rules (airSeaTune.ts) ──');
ok(airSeaLiveAction({ anyOn: false, only: '' }) === 'ask', 'nothing running → ASK (the radio is not taken)');
ok(airSeaLiveAction({ anyOn: true, only: '' }) === 'reopen' && airSeaLiveAction({ anyOn: true, only: 'adsb' }) === 'reopen', 'a mode running → its map comes back');
ok(airSeaLiveAction({ anyOn: false, only: 'adsb' }) === 'direct', 'a one-mode server → straight in, as before');
ok(tuneOffered([{ live: false }]) && tuneOffered([{ live: false }, { live: false }]) && tuneOffered([{ live: true }, { live: false }]),
   'one row not yet live is a choice; two or more always');
ok(!tuneOffered([]) && !tuneOffered([{ live: true }]), 'no rows, or one live row alone: no TUNE');
ok(!tuneOffered([{ live: false, why: 'Not available on this radio' }, { live: false, why: 'Busy' }]), '12-14 every row greyed: no card (the RX888: ADS-B + NDB)');
ok(!tuneOffered([{ live: true, why: '' }, { live: false, why: 'Not available on this radio' }]), '12-14 the live row beside greyed ones: nothing to switch to');
ok(tuneOffered([{ live: false, why: '' }, { live: false, why: 'Not available on this radio' }]), '12-14 one pickable row: offered, the greyed row still listed');
ok(AIR_SEA_ASK === 'Use this radio to decode?', 'the question, short');

console.log('── web ──');
const mt = rd('web/client/src/main.ts');
const mc = rd('web/client/src/mapChrome.ts');
ok(/function asTuneRows\(\): AirSeaTuneRow\[\] \{\n  if \(!spec \|\| asViewOnly \|\| \(window as any\)\.__vibeMapStandalone === true\) return \[\];/.test(mt),
   '★★★ no radio session (no spec / the standalone map / the viewer tab): no TUNE rows at all');
ok(/return tuneOffered\(rows\) \? rows : \[\];/.test(mt), 'TUNE through the one rule');
ok(/const act = airSeaLiveAction\(\{ anyOn: airSeaOn\(\), only: onlyModeNow\(\) \}\);/.test(mt)
   && /if \(act === 'ask'\) \{[\s\S]{0,400}asOpen\(\{ by: 'map', viewer: false, ask: true,/.test(mt), 'AIR & SEA LIVE: the map opens asking, nothing tuned');
ok(/if \(o\.ask && asOnRadio\(\)\) asView\.tuneAsk\(AIR_SEA_ASK\);/.test(mt), 'the question only on a radio');
ok(!/viewer: true[^\n]*ask: true|ask: true[^\n]*viewer: true/.test(mt), 'the viewer never asks');
ok(/tuneAsk\(words: string\) \{\n    if \(!this\.tuneRows\.length\) return;/.test(mc), 'no rows → nothing opens, nothing asked');
ok(/if \(!this\.cardOrder\.includes\('tune'\)\) this\.tuneAskSet\(''\);   \/\/ ★★★ 12-09 the entry's question goes with the card/.test(mc)
   && (mc.match(/this\.tuneAskSet\(''\)/g) ?? []).length >= 4, 'the question goes when TUNE shuts (any way) — later opens are the plain list');
ok(/<div class="tuneAsk" role="heading" aria-level="3" hidden><\/div>/.test(mc), 'the question is a heading in the TUNE card, hidden by default');

console.log('── app ──');
const sd = rd('src/screens/SDRScreen.tsx');
const ch = rd('src/components/MapChrome.tsx');
const as = rd('src/screens/AirSeaScreen.tsx');
const mo = rd('src/components/MapOverlay.tsx');
ok(!/\btune=/.test(as), '★★★ AirSeaScreen (the landing / directory map, no radio session) passes no TUNE — no radio card, no question');
ok(/if \(airSeaLiveAction\(\{ anyOn: false, only: onlyModeHere \|\| '' \}\) === 'ask'\) \{[\s\S]{0,500}setAsViewer\(false\);[^\n]*setAvMapOpen\(true\);\n      setAsAsk\(\(n\) => n \+ 1\);\n      return;/.test(sd),
   'AIR & SEA LIVE: the map opens, asks, and returns before anything is tuned');
ok(/const mapTune = shownMap === 'airsea' && tuneOffered\(airSeaRows\)/.test(sd) && /ask: asViewer \? 0 : asAsk \}\n\s*: (?:null;|ismTuneR\.length)/.test(sd),
   'the viewer in a session has TUNE, and never asks');
ok(/standalone: false,   \/\/ ★★★ 12-09/.test(sd), 'the shared line and its lock hold wherever TUNE is (the viewer too)');
ok(/if \(asLiveMode && !asLiveWas\.current\) setAsViewer\(false\);/.test(sd), 'a mode picked from the viewer makes it the live map');
ok(/ask: tuneRows\?\.ask \}/.test(mo) && /const tuneRows = p\.tune && tuneOffered\(p\.tune\.rows\)/.test(mo), 'MapOverlay passes the ask through, under the one rule');
ok(/if \(!askNow \|\| askNow === askSeen\.current \|\| !askRows \|\| !p\.visible\) return;\n    askSeen\.current = askNow;\n    setAsking\(askNow\); setCard\('tune'\);/.test(ch),
   'a new ask opens TUNE once, when the map shows; the same number never again');
{ // ★★★ 12-09 (Mac app 610 never asked) the mount-time resets ran AFTER the ask and shut TUNE in the same commit
  const askAt = ch.indexOf("setAsking(askNow); setCard('tune');");
  const resets = [ch.indexOf('useEffect(() => { setCard(null); }, [p.mapTapSeq]);'), ch.indexOf('useEffect(() => { if (!p.visible) { setCard(null); } }, [p.visible]);'),
                  ch.indexOf('useEffect(() => { if (hostCardKey && phone) setCard(null); }, [hostCardKey]);')];
  ok(askAt > 0 && resets.every((r) => r > 0 && r < askAt), 'the ask effect is declared after every card reset that runs on mount');
}
ok(/if \(card !== 'tune' && asking\) setAsking\(0\);/.test(ch), 'the question goes with the card');
ok(/\{!!asking && <Text style=\{s\.ask\} accessibilityRole="header">\{AIR_SEA_ASK\}<\/Text>\}/.test(ch), 'the question over the modes');
ok(/if \(!tuneOffered\(t\.rows\)\) return null;/.test(ch), 'the list through the one rule');

console.log(`\ntest_air_sea_ask: ${pass} passed, ${fail} failed`);
if (fail) process.exit(1);
