// test_map_legend.ts — ★★★ beta97 THE KEY INSIDE THE MAP CARD (Stuart, build 586, the HFDL map on the Mac: the page drew its
// legend at its old top-left place UNDER the MAP card). The page READS its own legend into items (LEGEND_READ_JS) and React
// Native draws them in the card's KEY fold (legendClean → KeyFold); the page's legend panel never shows on a card map. And
// the credits fold to their (i) after 5 s on every map (MapLibre's compact, Leaflet's att-fold).
//   npx tsx scripts/test_map_legend.ts
// The fixture is the reader's real output, run in headless Edge over each map's legend markup (the track maps' / HFDL
// .lg-row, the ADS-B layer's .t / .r / .bar / .ax and its All-time switch, the digital map's .lrow with counts and SVGs).
import { readFileSync } from 'node:fs';
import { createRequire } from 'node:module';
import { legendClean, legendColour, legendSvg, svgForRn, LEGEND_READ_JS } from '../src/utils/mapLegend';
import { NAV_HAZARDS, NAV_HAZARD_COLOURS, NAV_MARK_ROWS, navGlyphSvg, navMarkRowSvg } from '../src/services/navtexIcons';
import { shipLegendRows, windLegendRows } from '../src/services/shippingMap';
import { STORED_SONDE_ICON, STORED_VOR_ICON } from '../src/services/storedLayers';
import { seaLegendRows } from '../src/services/seaAreas';
import { APRS_LEGEND, aprsIcon } from '../src/utils/aprsSymbols';
const { renderSvg } = createRequire(import.meta.url)('./lib/rnSvgRender.cjs') as { renderSvg: (xml: string) => string | null };

let pass = 0, fail = 0;
const ok = (c: unknown, what: string) => { c ? pass++ : fail++; console.log(`   ${c ? 'ok  ' : 'FAIL'} ${what}`); };
const fx = JSON.parse(readFileSync(new URL('./fixtures/map_legend_read.json', import.meta.url), 'utf8'));

console.log('── the reader\'s items, cleaned ──');
const hf = legendClean(fx.hfdl);
ok(hf.length === 8 && hf[0].k === 'h' && (hf[0] as any).text === 'AIRCRAFT AGE', 'HFDL: AIRCRAFT AGE heading first (the scroll arrows skipped)');
ok(hf.some((x) => x.k === 'row' && x.text === 'no sig' && x.dot === 'rgba(120, 120, 140, 0.6)'), 'HFDL: strong / medium / weak / NO SIG with their dots');
const ad = legendClean(fx.adsb);
ok(ad.some((x) => x.k === 'row' && x.glyph === '✈' && x.gc === 'rgb(255, 80, 60)' && x.text === 'Emergency'), 'ADS-B: the aircraft glyph in its colour');
ok(ad.some((x) => x.k === 'bar' && x.stops.length === 3) && ad.some((x) => x.k === 'axis' && x.labels.join() === '0,10k,20k,30k,40k ft'), 'ADS-B: the altitude bar and its axis');
ok(!ad.some((x) => x.k === 'h' && x.text === 'ADS-B RANGE'), 'ADS-B: a hidden part (the range key while RANGE is off) is not read');
ok(ad.some((x) => x.k === 'check' && x.i === 0 && !x.on), 'ADS-B: the All-time outline switch, pressed back to the page (__legCheck)');
const dg = legendClean(fx.digi);
ok(dg.some((x) => x.k === 'row' && x.text === 'FT8' && x.letter === '8' && x.n === '1,204' && x.sq), 'spots: the lettered mode mark and its count');
ok(dg.some((x) => x.k === 'row' && !!x.svg && x.text === 'Station'), 'spots: the APRS symbol as the page drew it (SVG)');

console.log('── nothing from the page is trusted ──');
ok(legendColour('url(javascript:x)') === undefined && legendColour('rgba(0, 0, 0, 0)') === undefined && legendColour('#4FC3F7') === '#4FC3F7', 'colours: rgb / hsl / #hex only; transparent = none');
ok(legendSvg('<svg onload="x()"></svg>') === undefined && legendSvg('<svg><script>x</script></svg>') === undefined
   && legendSvg('<svg><a href="https://x"></a></svg>') === undefined && !!legendSvg('<svg viewBox="0 0 2 2"><path d="M0 0"/></svg>'), 'SVGs: no scripts, events or links');
ok(legendClean('x').length === 0 && legendClean(Array(500).fill({ k: 'h', text: 'A' })).length === 120, 'not a list → nothing; bounded at 120 items');
ok(legendClean([{ k: 'check', text: 'x', i: 99 }]).length === 0, 'a switch index out of range is dropped');

console.log('── the page and the card ──');
const mo = readFileSync(new URL('../src/components/MapOverlay.tsx', import.meta.url), 'utf8');
const mc = readFileSync(new URL('../src/components/MapChrome.tsx', import.meta.url), 'utf8');
ok(!/--keyTop|--keyLeft/.test(mo), 'the page\'s legend positioning (--keyTop / --keyLeft) is gone');
ok(/#dleg,#legend\{display:none!important;\}/.test(mo) && /#legend\{display:none!important;\}/.test(mo), 'card maps: the page\'s legend panels never show');
ok(!/legEl\.classList\.toggle\('open'/.test(mo) && !/acLayer\.toggleLegend\(/.test(mo), '__cardsKey never opens the page legend or the ADS-B layer\'s');
ok((mo.match(/window\.__cardsKey=function\(on\)\{legOn=!!on;/g) ?? []).length === 2, 'both page bridges (the track maps, and HFDL / spots / CW / AMATEUR) read their legend into the card');
ok((mo.match(/keyItems: (p\.)?legendItems, onKeyCheck:/g) ?? []).length === 3, 'every MAP card (the track maps incl. AIR & SEA, spots / CW / HFDL, AMATEUR) gets the items');
ok(/\{m\.keyOn && <KeyFold items=\{m\.keyItems \?\? \[\]\}/.test(mc), 'the KEY fold sits inside the MAP card (its scroll)');
ok(/function legItems\(roots\)/.test(LEGEND_READ_JS) && mo.includes('${LEGEND_READ_JS}'), 'the reader is in the page\'s shared script (every map)');
console.log('── ★★★ the credits are the cards\' (i); no page zoom (Stuart, build 587) ──');
const mc2 = mc;
ok(!/L\.control\.zoom\(/.test(mo) && !/new [A-Za-z.]*NavigationControl/.test(mo), 'no map draws its own zoom control (L.control.zoom → MapLibre NavigationControl on the GPU map): the cards\' [− +] only');
ok(/scale: false,   \/\/ ★★★ beta97 the scale is the cards'/.test(mo) && /scale:false\}\);/.test(mo), 'no page scale bar on either basemap (the cards draw it)');
ok(/body:not\(\.credOn\) \.maplibregl-ctrl-attrib,body:not\(\.credOn\) \.leaflet-control-attribution\{display:none!important;\}/.test(mo) && /\.maplibregl-ctrl-attrib-button\{display:none!important;\}/.test(mo),
   'folded, the page draws no credits and no (i) of its own (nothing under the native layer)');
ok(/window\.__credits=function\(v\)/.test(mo) && /rnPost\(\{t:'credits',on:on\}\)/.test(mo) && /set\(true\);\n\s*setTimeout\(fold,5000\)/.test(mo), 'shown as the map opens, folded after 5 s / the first touch; React Native told the state');
ok((mo.match(/credits: \{ on: (p\.)?creditsOn, onToggle: \(\) => (p\.)?pageCall\('__credits'\) \}/g) ?? []).length === 3, 'every card map (track maps incl. AIR & SEA, spots / CW / HFDL, AMATEUR) gets the (i)');
ok(/\{!!credits && <ChipKey style=\{\[styles\.help, credits\.on && styles\.chipOpen\]\} words=\{credits\.on \? 'Hide the map credits' : 'Show the map credits'\} onPress=\{credits\.onToggle\}>/.test(mc2),
   'the (i) is a chip of the native bottom-right group (scale · [− +] · ? · (i)), a pad / keyboard stop like its neighbours');
ok((mo.match(/onBrTop=\{\(px\) => (p\.)?pageCall\('__cardsBr', px\)\}/g) ?? []).length === 3 && /onLayout=\{\(e\) => onTop\?\.\(Math\.round\(pos\.bottom \+ e\.nativeEvent\.layout\.height \+ 6\)\)\}/.test(mc2),
   'shown, the credits open just ABOVE the measured group on every map — never under it');


console.log('── ★★★ b101 the KEY can never close the AIR & SEA map (Mac Ha, Android, 12-05) ──');
// The exact icon: shippingMap aisIcon, a ship under way pointing along its heading — a CSS rotate on the ROOT <svg>.
const SHIP = shipLegendRows(['ships'])[0][0].match(/<svg[\s\S]*<\/svg>/)![0];
ok(/^<svg width="14" height="26" viewBox="0 0 14 26" style="transform:rotate\(45deg\)">/.test(SHIP), 'the AIS ship icon still carries its root style="transform:rotate(45deg)" (the fixture of the fault)');
ok(/Expected transform functions/.test(renderSvg(SHIP) ?? ''), 'raw, react-native-svg THROWS on it in Svg.render ("Expected transform functions but "r" found") — what closed the map');
const shipRn = legendSvg(SHIP)!;
ok(!!shipRn && !/style=|deg/.test(shipRn) && /<g transform="rotate\(45 7 13\)">/.test(shipRn) && /viewBox="-7\.14 -1\.14 28\.28 28\.28"/.test(shipRn),
   'cleaned: the CSS rotate becomes an SVG rotate about the viewBox centre, the viewBox grown to the turned box (no clipped bow)');
ok(renderSvg(shipRn) === null, 'cleaned, it draws through react-native-svg');
ok(svgForRn('<svg viewBox="0 0 4 4"><g transform="rotate(30deg 2 2)"/><g transform="rotate(10) foo(1)"/><path style="transform:scale(2);fill:red;bad" d="M0 0"/></svg>')
   === '<svg viewBox="0 0 4 4"><g transform="rotate(30 2 2)"/><g/><path style="fill:red" d="M0 0"/></svg>',
   'a transform attribute keeps plain SVG grammar only (deg stripped, unknown functions dropped); no CSS transform or valueless declaration in any style');
// Every icon any KEY can carry — the AIR & SEA map's (warnings, marks, ships, DSC, wind, sea areas, the remembered VOR / sonde),
// the spots map's APRS symbols, and the reader's fixture — cleaned as legendClean does, then drawn by react-native-svg.
const every: Array<[string, string]> = [
  ...NAV_HAZARDS.map((h) => [`warning ${h.id}`, navGlyphSvg(h.id, 14, NAV_HAZARD_COLOURS[h.id])] as [string, string]),
  ...NAV_MARK_ROWS.map((h) => [`mark ${h.words}`, navMarkRowSvg(h, 14)] as [string, string]),
  ...shipLegendRows(['ships', 'dsc']).map(([g, w]) => [w, g] as [string, string]),
  ...windLegendRows().map(([g, w]) => [w, g] as [string, string]), ...seaLegendRows(true).map(([g, w]) => [w, g] as [string, string]),
  ['remembered VOR', STORED_VOR_ICON.html], ['remembered sonde', STORED_SONDE_ICON.html],
  ...APRS_LEGEND.map((r) => [`APRS ${r.words}`, aprsIcon(r, 20).html] as [string, string]),
  ...(['hfdl', 'adsb', 'digi'] as const).flatMap((k) => (fx[k] as Array<{ svg?: string; text: string }>).filter((x) => x.svg).map((x) => [`fixture ${x.text}`, x.svg!] as [string, string])),
];
const bad = every.map(([w, h]) => { const m = h.match(/<svg[\s\S]*<\/svg>/); const c = m && legendSvg(m[0]); return !c ? `${w}: refused` : (renderSvg(c) ? `${w}: ${renderSvg(c)}` : ''); }).filter(Boolean);
ok(every.length > 40 && bad.length === 0, `every KEY icon (${every.length}) is accepted and draws through react-native-svg${bad.length ? ' — ' + bad.join('; ') : ''}`);
ok(/\{it\.svg \? <KeyIcon xml=\{it\.svg\}/.test(mc) && !/<SvgXml xml=\{it\.svg\}/.test(mc), 'KeyFold draws each SVG through KeyIcon, never a bare SvgXml');
ok(/class KeyIcon extends React\.Component[\s\S]{0,200}static getDerivedStateFromError\(\) \{ return \{ bad: true \}; \}/.test(mc)
   && /<SvgXml xml=\{xml\}[^>]*onError=\{keyIconParseError\} fallback=/.test(mc), 'KeyIcon is an error boundary (a throw at render draws its dot) and SvgXml\'s own parse error draws the fallback');

console.log(`test_map_legend: ${pass} passed, ${fail} failed`);
process.exit(fail ? 1 : 0);
