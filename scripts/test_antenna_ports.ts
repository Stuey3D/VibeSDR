// ★★ b101 THE ANTENNA PORTS GROUP, THE CLIENTS' HALF — src/utils/antennaPortNames.ts (aerialRows, bandInputRows, switchChip)
// as the web client and the app draw it, and the setup page's own copy of the rules (vibe_setup_page.h: the typed-list
// conversion, the row check, and "an untouched radio writes nothing"). The server's half is vibeserver/test-antenna-ports.cpp.
import {
  aerialRows, aerialStatus, coverageFrom, useAerialList, preferredPortAt, rangeLabel, bandInputsFrom, bandInputRows, switchChip,
} from '../src/utils/antennaPortNames.ts';
import fs from 'node:fs';

let pass = 0, fail = 0;
const ok = (c: boolean, what: string) => { c ? pass++ : fail++; console.log(`   ${c ? 'ok  ' : 'FAIL'} ${what}`); };
console.log('test_antenna_ports');

// ── Stuart's RSPdx: A 0–200 MHz, B 200–2000 MHz, C not in use (already gone from `antennas`), default A ──
const cover = coverageFrom({ auto: true, default: 'A', rules: [['A', 0, 200e6], ['B', 200e6, 2000e6]] });
const ports = ['A', 'B'];
const names = { A: 'Random Wire', B: 'Super Scan Stick' };
const at = (hz: number) => aerialRows(ports, names, cover, hz, 'A');
ok(preferredPortAt(ports, cover, 10e6) === 'A' && preferredPortAt(ports, cover, 100e6) === 'A', '10 MHz, 100 MHz → A preferred');
ok(preferredPortAt(ports, cover, 250e6) === 'B' && preferredPortAt(ports, cover, 1e9) === 'B', '250 MHz, 1 GHz → B preferred');
ok(preferredPortAt(ports, cover, 2.5e9) === 'A', '2.5 GHz (no row) → the default, A');
ok(at(250e6)[0].outside && !at(250e6)[1].outside, '250 MHz: A dimmed "outside its range", B not');
ok(!at(2.5e9)[0].outside && at(2.5e9)[0].preferredHere, '2.5 GHz: A is the default — preferred, not dimmed');
ok(at(10e6)[0].range === '0–200 MHz' && at(10e6)[1].range === '200 MHz–2 GHz', 'ranges read "0–200 MHz", "200 MHz–2 GHz"');
ok(aerialStatus(at(10e6)[0]) === 'in use · preferred here', 'status words: "in use · preferred here"');
const off = coverageFrom({ auto: false, default: 'A', rules: [['A', 0, 200e6]] });
ok(aerialRows(ports, names, off, 250e6, 'A').every(r => !r.outside && !r.preferredHere && !r.range),
   'auto OFF: nothing dimmed, nothing "preferred here", no ranges');
ok(aerialRows(ports, names, null, 250e6, 'B').every(r => !r.outside && !r.preferredHere), 'unconfigured radio: plain list, as before');
ok(rangeLabel(150e6, 1e12) === '150 MHz and up' && rangeLabel(500e3, 30e6) === '500 kHz–30 MHz', 'range labels');
ok(coverageFrom('x') === null && coverageFrom({ rules: [['A', 5, 1], [7, 0, 1], ['B', -1, 2]] })!.rules.length === 0,
   'malformed hwinfo dropped entry by entry');

// ── the list vs the compact row ──
ok(useAerialList({ A: 'Loop' }, ['A', 'B']) && !useAerialList({}, ['A', 'B']), 'any name → one per line; none → the compact A/B/C row');
ok(!useAerialList({ Z: 'Old' }, ['A', 'B']), '…a name for a port no longer listed does not count');
ok(aerialRows(['A', 'B'], { A: 'Loop' }, null, 0)[1].name === '', 'an unnamed port shows the radio’s own name (no "Antenna 1" invention)');

// ── band-fixed: an Airspy HF+ Dual Port ──
const inputs = bandInputsFrom([{ name: 'HF', lo: 500, hi: 31e6 }, { name: 'VHF', lo: 60e6, hi: 260e6 }, { name: 'x', lo: 5, hi: 1 }]);
ok(inputs.length === 2, 'HF+ Dual Port: two band inputs (a bad one dropped)');
const br = bandInputRows(inputs, { HF: 'Long wire' }, 7e6);
ok(br[0].title === 'HF Antenna' && br[0].detail === 'Long wire' && br[0].inUse && !br[1].inUse, '7 MHz: "HF Antenna: Long wire" in use');
ok(bandInputRows(inputs, {}, 145e6)[1].inUse && bandInputRows(inputs, {}, 45e6).every(b => !b.inUse), '145 MHz: VHF; 45 MHz (the hole): neither');

// ── the switch chip ──
ok(switchChip(undefined) === null, 'no switch paired → no chip');
ok(switchChip({ connected: true, state: 'ok' })!.text === 'Switch connection: OK', '"Switch connection: OK"');
const bad = switchChip({ connected: false, state: 'unknown', error: 'refused' })!;
ok(!bad.ok && bad.text === '⚠ Switch connection issue' && /not answering \(refused\)/.test(bad.detail), '⚠ chip, detail kept for the tooltip/owner');
ok(!switchChip({ connected: true, state: 'several' })!.ok && !switchChip({ connected: true, state: 'unknown' })!.ok, 'several relays on / state unknown → issue');
ok(!/experimental/i.test(JSON.stringify([switchChip({ connected: true, state: 'ok' }), bad])), 'listeners never see "experimental"');

// ── the renderers: owner text only ever as TEXT, web + app parity ──
const web = fs.readFileSync(new URL('../web/client/src/main.ts', import.meta.url), 'utf8');
const fn = (src: string, name: string) => { const i = src.indexOf(`function ${name}(`); return i < 0 ? '' : src.slice(i, src.indexOf('\n}\n', i)); };
const ra = fn(web, 'renderAntenna');
ok(!!ra && /aerialRows\(/.test(ra) && /bandInputRows\(/.test(ra) && /switchChip\(/.test(ra), 'web: aerial list, band inputs and the chip drawn from the shared rules');
ok((ra.match(/innerHTML\s*=\s*[^;]*/g) || []).every(m => /=\s*''$/.test(m)) && /textContent/.test(ra), 'web: owner text via textContent only (innerHTML only ever cleared)');
const menu = fs.readFileSync(new URL('../src/components/MenuSheet.tsx', import.meta.url), 'utf8');
const lhp = fs.readFileSync(new URL('../src/components/LocalHardwarePanel.tsx', import.meta.url), 'utf8');
ok(/aerialRows\(/.test(menu) && /bandInputRows\(/.test(menu) && /switchChip\(/.test(menu), 'app menu: the same three');
ok(/aerialRows\(/.test(lhp), 'app hardware panel: the same aerial rows');
ok(!/dangerouslySetInnerHTML/.test(menu) && !/dangerouslySetInnerHTML/.test(lhp), 'app: React text only');
const css = fs.readFileSync(new URL('../web/client/index.html', import.meta.url), 'utf8');
ok(/\.antList \.antItem \{[^}]*width: 100%[^}]*min-width: 0/.test(css) && /overflow-wrap: anywhere/.test(css),
   'web: full-width lines that wrap — no sideways scroll at phone width');

// ── the setup page's copy: typed list → rows, row check, untouched radio writes nothing ──
const page = fs.readFileSync(new URL('../android/app/src/main/cpp/vibe_setup_page.h', import.meta.url), 'utf8');
const grab = (name: string) => { const m = page.match(new RegExp(`function ${name}\\([^)]*\\) \\{[\\s\\S]*?\\n\\}`)); return m ? m[0] : ''; };
const need = ['antHz', 'antLegacyRows', 'antRowFromHz', 'antPortsState', 'antInUse', 'antAutoRowHz', 'antPortsCommit'];
ok(need.every(n => !!grab(n)), 'the setup page carries the conversion, row and commit rules');
const src = ['const AP_UNIT = { khz: 1e3, mhz: 1e6, ghz: 1e9 };', 'const AP_UNAME = { khz: "kHz", mhz: "MHz", ghz: "GHz" };',
             'const antPortRows = new WeakMap();', 'let BANDS = [{ id: "air", lo: 108e6, hi: 137e6 }];', ...need.map(grab)].join('\n');
// eslint-disable-next-line no-new-func
const pg = new Function(`${src}; return { antLegacyRows, antPortsState, antAutoRowHz, antPortsCommit };`)() as any;
const lg = pg.antLegacyRows('0-30MHz Antenna C, 30-150MHz Antenna A, 150MHz+ antenna B, air: A, 0-30 MHz D, nonsense');
ok(lg.rows.length === 5 && lg.lost === 1, 'typed list → 5 rows, 1 not understood (said on the page)');
ok(lg.rows[0].port === 'C' && lg.rows[0].from === '0' && lg.rows[0].to === '30' && lg.rows[0].unit === 'MHz', '"0-30MHz Antenna C" → 0–30 MHz, C');
ok(lg.rows[1].from === '30' && lg.rows[1].port === 'A', '"30-150MHz" is 30 MHz, not 30 Hz');
ok(lg.rows[2].to === '' && lg.rows[2].port === 'B', '"150MHz+" → To empty ("and upwards")');
ok(lg.rows[3].port === 'A' && lg.rows[3].from === '108', 'a named band uses the server’s edges (air 108–137 MHz)');
ok(lg.rows[4].port === 'D' && lg.rows[4].to === '30', '"0-30 MHz D" (space before the unit)');
ok(pg.antAutoRowHz({ from: '5', to: '5', unit: 'MHz' }) === null && pg.antAutoRowHz({ from: '200', to: '', unit: 'MHz' }).hi === 1e12,
   'a row with From ≥ To is not finished; an empty To = and upwards');
const fresh: any = { antennaMap: '' };
const st = pg.antPortsState(fresh);
ok(!st.saved && st.inUse === null && st.def === '' && !st.auto && !st.ret && fresh.antennaPorts === undefined,
   'fresh radio: all in use, first port default, auto off, return off — and NOTHING written until an edit');
const legacy: any = { antennaMap: '0-30MHz C' };
ok(pg.antPortsState(legacy).auto === true && legacy.antennaPorts === undefined, 'a radio with the typed list: auto on, still nothing written');
const ed: any = { antennaMap: '' };
const s2 = pg.antPortsState(ed);
s2.auto = true; s2.rows.push({ from: '0', to: '200', unit: 'MHz', port: 'A' }, { from: '200', to: '2000', unit: 'MHz', port: 'B' });
s2.inUse = ['A', 'B']; s2.def = 'A';
pg.antPortsCommit(ed);
const saved = JSON.parse(ed.antennaPorts);
ok(saved.auto === true && saved.rows.length === 2 && saved.rows[1].lo === 200e6 && saved.rows[1].hi === 2000e6 && saved.inUse.join() === 'A,B'
   && saved.default === 'A' && saved.returnDefault === false, 'an edit writes the whole group in the server’s shape: ' + ed.antennaPorts);

console.log(`   ${pass} passed, ${fail} failed`);
if (fail) process.exit(1);
