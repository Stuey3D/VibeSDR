// test_mesh_route.ts — ★★ beta96 THE MESH MAP's shared rules (src/utils/meshRoute.ts, docs/v12/MESH-ROUTE.md), Stuart 11-26:
//   names kept as advertised ("t::1") and only unprintable ones cleaned · furthest DIRECT vs VIA MESH (implausible fixes
//   never count) · the flood path as MeshCore's packet format lays it out · relays matched to advertised repeaters
//   (unique / ambiguous / unknown) · the ordered drawing data (segments, badges, ticks) · MESH_ROUTE_JS played on a fake
//   map · km ↔ miles on every map surface (one preference) · the web and app copies agree.
//   npx tsx scripts/test_mesh_route.ts
import vm from 'node:vm';
import { readFileSync } from 'node:fs';
import * as web from '../web/client/src/ism.ts';
import * as app from '../src/services/ism.ts';
import { meshName, meshPlausible, meshKm, meshDist, meshFurthest, meshFarText, meshRelays, meshRoute, MESH_ROUTE_JS,
         meshSortRows, meshSortOffered, meshSortParse, meshChain, meshHeardBy, meshNbrs, meshNodeLines, MESH_ROUTE_WHY, MESH_COL_HEARD, MESH_COL_ROUTE, MESH_ROUTE_JS, type MeshKnown } from '../src/utils/meshRoute.ts';
import { amMeshPoints, amListRows } from '../src/utils/amateurMap.ts';

let pass = 0, fail = 0;
const eq = (what: string, got: unknown, want: unknown) => {
  const g = JSON.stringify(got), w = JSON.stringify(want);
  if (g === w) pass++; else { fail++; console.log(`FAIL ${what}\n     got  ${g}\n     want ${w}`); }
};
const ok = (what: string, c: boolean) => eq(what, c, true);

// ── 1. NAMES ──────────────────────────────────────────────────────────────────────────────────────────────────────────
eq('t::1 is a real name and stays exactly that', meshName('t::1'), 't::1');
eq('an emoji name is kept', meshName('Woolwich Sun Bear 🐻'), 'Woolwich Sun Bear 🐻');
eq('punctuation kept', meshName("Syston Repeater | Brist"), 'Syston Repeater | Brist');
eq('quotes and angle brackets kept (escaped where shown)', meshName('Bob\'s <relay>'), 'Bob\'s <relay>');
eq('a family emoji (ZWJ) kept whole', meshName('Home 👨‍👩‍👧'), 'Home 👨‍👩‍👧');
eq('control characters dropped', meshName('Hill\u0000\u0007 Rptr\u001b'), 'Hill Rptr');
eq('private-use and U+FFFD dropped', meshName('X�Y'), 'XY');
eq('binary rubbish → nothing usable', meshName('\u0001\u0002�'), '');
eq('whitespace only → nothing usable', meshName('  ​ '), '');
eq('over-long names cut to 40 characters', Array.from(meshName('A'.repeat(90))).length, 40);
eq('cut by characters, never mid-emoji', meshName('🐻'.repeat(50)), '🐻'.repeat(40));
eq('not a string', meshName(42), '');
{
  const card = 'Receiver:     52.3125, -0.8750\n\nEach node, most recent first (last heard · first heard · times heard · heard by · network · type · name · id · position · fewest hops · SNR dB · MHz):\n'
    + '16:00:00 · 15:00:00 · 1× · live · MeshCore · repeater · \u0001\u0002 · 8d76bb29 · 50.592710, -4.822830 · 13 · -7.0 · 869.619\n'
    + '16:00:00 · 15:00:00 · 1× · live · MeshCore · repeater · t::1 · 8d76bb30 · 50.592710, -4.822830 · 13 · -7.0 · 869.619\n';
  const w = web.ismNodesParse(card, 0, 60000), a = app.ismNodesParse(card, 0, 60000);
  eq('an unprintable name shows the short key id (web)', w.nodes[0].name, '8d76bb29');
  eq('…and t::1 stays t::1', w.nodes[1].name, 't::1');
  eq('…the app the same', JSON.stringify(a), JSON.stringify(w));
  eq('the map label of a live node with a binary long name falls back to its short name, then its id',
     [web.ismMapLabel({ ...w.nodes[0], long: '\u0001', short: '', name: '' }), app.ismMapLabel({ ...a.nodes[0], long: '\u0001', short: 'AB', name: '' })], ['8d76bb29', 'AB']);
}

// ── 2. PLAUSIBILITY + FURTHEST DIRECT / VIA MESH ───────────────────────────────────────────────────────────────────────
const RX = { lat: 52.3125, lon: -0.875 };   // the Pi 500 (its card's Receiver line)
type N = { key: string; kind: string; name: string; long?: string; node: string; ntype: string; lat: number; lon: number; hops?: number; direct?: number; relays?: string[] };
const dev = (n: N): app.IsmDevice => ({ make: 'MeshCore', model: '', line: '', freq: 869.618e6, level: -99, snr: -5, seen: 60, age: 600, count: 2, ...n, long: n.long ?? n.name } as app.IsmDevice);
const nise = dev({ key: 'c:92771c35', kind: 'meshcore', name: 'N-Ise repeater NN29', node: '92771c35', ntype: 'repeater', lat: 52.271268, lon: -0.645521, hops: 0 });
const t1 = dev({ key: 'c:8d76bb29', kind: 'meshcore', name: 't::1', node: '8d76bb29', ntype: 'repeater', lat: 50.59271, lon: -4.82283, hops: 13 });
const typo = dev({ key: 'c:0bad0bad', kind: 'meshcore', name: 'Typo', node: '0bad0bad', ntype: 'repeater', lat: -33.9, lon: 151.2, hops: 1 });
const relayedOnce = dev({ key: 'c:11223344', kind: 'meshcore', name: 'Daventry', node: '11223344', ntype: 'repeater', lat: 52.28, lon: -0.80, hops: 2, direct: 1 });
eq('N-Ise is 16 km', Math.round(meshKm(RX, nise.lat!, nise.lon!)), 16);
eq('t::1 is 334 km', Math.round(meshKm(RX, t1.lat!, t1.lon!)), 334);
ok('334 km at 13 hops is plausible', meshPlausible(334, 13));
ok('Sydney at 1 hop is not', !meshPlausible(meshKm(RX, typo.lat!, typo.lon!), 1));
ok('600 km first-hand is not', !meshPlausible(600, 0));
ok('2900 km with hops unknown is; 3100 is not', meshPlausible(2900, undefined) && !meshPlausible(3100, undefined));
const far = meshFurthest([nise, t1, typo, relayedOnce], RX, (d) => d.name);
eq('furthest DIRECT = N-Ise 16 km (Daventry, ever first-hand, is direct too but nearer)', [far.direct?.name, Math.round(far.direct!.km)], ['N-Ise repeater NN29', 16]);
eq('furthest VIA MESH = t::1 334 km; Sydney never counts', [far.mesh?.name, Math.round(far.mesh!.km)], ['t::1', 334]);
eq('the header, km', meshFarText(far), ' · furthest direct: N-Ise repeater NN29 16 km · via mesh: t::1 334 km');
eq('the header, miles', meshFarText(far, true), ' · furthest direct: N-Ise repeater NN29 10 mi · via mesh: t::1 207 mi');
eq('only via mesh heard → "furthest via mesh:"', meshFarText(meshFurthest([t1], RX, (d) => d.name)), ' · furthest via mesh: t::1 334 km');
eq('via mesh nearer than direct → said once', meshFarText({ direct: { name: 'A', km: 50 }, mesh: { name: 'B', km: 20 } }), ' · furthest direct: A 50 km');
eq('no receiver → nothing', meshFarText(meshFurthest([nise, t1], null, (d) => d.name)), '');
const rep = { band: '868', devices: [nise, t1, typo, relayedOnce] } as unknown as app.IsmReport;
eq('the live map status (app)', app.ismMapStatus(rep, RX), '3 on the map · 3 repeaters · furthest direct: N-Ise repeater NN29 16 km · via mesh: t::1 334 km');
eq('…web the same', web.ismMapStatus(rep as unknown as web.IsmReport, RX), app.ismMapStatus(rep, RX));
eq('Sydney is not plotted (app items)', app.ismMapItems(rep, RX).map((i) => i.key), ['c:92771c35', 'c:8d76bb29', 'c:11223344']);
ok('…its card says why', app.ismLoraDetail(typo, RX).some((l) => /position implausible \(not plotted\)/.test(l)));
ok('a node ever heard first-hand says so', app.ismLoraDetail(relayedOnce, RX)[0].includes('2 hops (also heard first-hand)'));

// ── 3. THE PATH, AS MESHCORE'S PACKET FORMAT LAYS IT OUT ──────────────────────────────────────────────────────────────
// packet_format.md: header (bits 0-1 route type: 0 TRANSPORT_FLOOD, 1 FLOOD, 2 DIRECT, 3 TRANSPORT_DIRECT; bits 2-5
// payload type, 4 = ADVERT; bits 6-7 version) · [4 transport-code bytes for the TRANSPORT_ types] · path_len (bits 0-5
// the hop count, bits 6-7 the hash size − 1) · path (hop count × hash size bytes, each relay appending its hash) · payload.
// This reader states that layout for the fixtures; the server's own (vibe_meshcore.h) is tested on the same bytes by
// test-lora-nodes. What the server sends — "5a 9f 1c" — is what meshRelays must take.
function packet(route: number, hashSize: number, path: number[], payload = [0xaa, 0xbb]): Uint8Array {
  const hops = path.length / hashSize;
  return Uint8Array.from([(4 << 2) | route, ...(route === 0 || route === 3 ? [1, 2, 3, 4] : []), ((hashSize - 1) << 6) | hops, ...path, ...payload]);
}
function relaysOf(b: Uint8Array): string {
  const route = b[0] & 3; let i = 1;
  if (route === 0 || route === 3) i += 4;
  const hops = b[i] & 63, hs = (b[i] >> 6) + 1; i++;
  if (hs === 4 || hops * hs > 64 || i + hops * hs > b.length) return 'bad';
  if (route === 2 || route === 3) return '';   // a DIRECT packet's path is the route still to go, not one travelled
  const out: string[] = [];
  for (let h = 0; h < hops; h++) out.push(Array.from(b.slice(i + h * hs, i + (h + 1) * hs), (x) => x.toString(16).padStart(2, '0')).join(''));
  return out.join(' ');
}
eq('FLOOD, 1-byte hashes', relaysOf(packet(1, 1, [0x5a, 0x9f, 0x1c])), '5a 9f 1c');
eq('TRANSPORT_FLOOD (transport codes skipped)', relaysOf(packet(0, 1, [0x5a, 0x9f])), '5a 9f');
eq('2-byte hashes', relaysOf(packet(1, 2, [0xab, 0xcd, 0x01, 0x02])), 'abcd 0102');
eq('3-byte hashes', relaysOf(packet(1, 3, [0xab, 0xcd, 0xef])), 'abcdef');
eq('DIRECT: no route travelled', relaysOf(packet(2, 1, [0x5a, 0x9f])), '');
eq('first-hand: no relays', relaysOf(packet(1, 1, [])), '');
eq('meshRelays takes the server\'s field', meshRelays(relaysOf(packet(1, 1, [0x5a, 0x9f, 0x1c]))), ['5a', '9f', '1c']);
eq('…upper case folded', meshRelays('5A 9F'), ['5a', '9f']);
eq('…mixed widths (as written)', meshRelays('abcd 01'), ['abcd', '01']);
eq('…odd digits refused', meshRelays('5a 9'), undefined);
eq('…4-byte hash refused', meshRelays('01020304'), undefined);
eq('…non-hex refused', meshRelays('5a zz'), undefined);
eq('…empty = none', meshRelays(''), undefined);
eq('…capped at 64 hops', meshRelays(Array(64).fill('7f').join(' '))?.length, 64);
eq('…over-long text refused', meshRelays('7f '.repeat(200)), undefined);
eq('the wire (ismSanitise) carries relays and direct', (() => {
  const r = app.ismSanitise({ type: 'ism', band: '868', devices: [{ key: 'k', kind: 'meshcore', name: 'X', line: '', freq: 869.6e6, level: -90, snr: 3, seen: 1, age: 1, count: 1,
                                                       node: '8d76bb29', relays: '5a 9f 1c', direct: 1, hops: 3 }] });
  const d = r?.devices[0]; return [d?.relays, d?.direct];
})(), [['5a', '9f', '1c'], 1]);

// ── 4. ★★★ beta98 ONE LIKELY CHAIN, NEVER A FAN (Stuart 11-29, his Pi 500: "3 hops has lots of arrows") ─────────────────
const K = (id: string, name: string, lat: number, lon: number, x: Partial<MeshKnown> = {}): MeshKnown => ({ id, name, lat, lon, seen: 60, ...x });
const P = (k: MeshKnown): [number, number] => [k.lat, k.lon];
const kinds = (r: { hops: Array<{ k: string }> }) => r.hops.map((h) => h.k).join('');
const perTick = (r: { seg: Array<{ t: number }>; ticks: number }) => Array.from({ length: r.ticks }, (_, i) => r.seg.filter((s) => s.t === i + 1).length);
{ // 4a. Stuart's own card, on a fake-but-real-shaped England: 82 · one of MagpiesNest, NN6 · 5d · one of five · 3e · one of four
  const magpies = K('82aa0001', 'MagpiesNest', 51.62, -1.26), nn6 = K('82aa0002', 'New Model Repeater NN6', 52.33, -0.98);
  const m1acb = K('5d000001', 'M1ACB RP', 53.48, -2.24), hadd = K('5d000002', 'Haddenham (Bucks)', 51.77, -0.94), th3 = K('5d000003', 'Th3mi55ingl1nk Repeater', 54.6, -5.9),
        tb04 = K('5d000004', 'TB04 Yagi-tsbnet.co.uk', 50.37, -4.14), jay = K('5d000005', 'JayCee-Repeater', 52.95, 1.3);
  const edge = K('3e000001', 'Edgehill Daventry', 52.26, -1.16, { direct: true }), hors = K('3e000002', 'Horsford Repeater', 52.69, 1.24),
        bish = K('3e000003', 'Bishops Waltham R2', 50.95, -1.21), sn12 = K('3e000004', 'SN-12 RPT 6FQ', 51.36, -2.0);
  const kn = [magpies, nn6, m1acb, hadd, th3, tb04, jay, edge, hors, bish, sn12];
  const r = meshRoute({ lat: 51.45, lon: -1.0, relays: ['82', '5d', '3e'], node: 'ffeeddcc' }, kn, RX)!;
  eq('Stuart\'s route: one candidate per hop', r.hops.map((h) => (h as { n?: string }).n), ['MagpiesNest', 'Haddenham (Bucks)', 'Edgehill Daventry']);
  eq('…ONE line per tick — never a fan (node→1, 1→2, 2→3, 3→receiver)', perTick(r), [1, 1, 1, 1]);
  eq('…one badge per hop', r.marks.map((m) => m.i), [1, 2, 3]);
  ok('…the newcomer\'s line on the card', r.words[1] === MESH_ROUTE_WHY);
  ok('…the alternatives in words, never drawn', r.words.slice(2).every((w) => /same code:|could also be:/.test(w)));
  eq('…the view fits only the chain', r.fit.length, 5);
}
{ // 4b. UNIQUE: one match → known, solid
  const a = K('a1000001', 'Alpha', 52.0, -1.0);
  const r = meshRoute({ lat: 51.9, lon: -1.1, relays: ['a1'] }, [a], RX)!;
  eq('unique → known', [kinds(r), r.words[0], r.words[1]], ['p', 'route: 1 hop, 1 known', '1 · a1 · Alpha']);
  eq('…solid lines, no dash, no gap', r.seg.map((s) => [s.dash, s.gap]), [[false, false], [false, false]]);
  eq('…node → Alpha → receiver', r.seg.map((s) => [s.a, s.b]), [[[51.9, -1.1], P(a)], [P(a), [RX.lat, RX.lon]]]);
}
{ // 4c. AMBIGUOUS, resolved by reach: the far twin is 400 km from everything → "the only one in reach", solid
  const near = K('82000001', 'Near Twin', 52.1, -1.0), far = K('82000002', 'Far Twin', 55.9, -3.2);
  const r = meshRoute({ lat: 52.0, lon: -1.2, relays: ['82'] }, [near, far], RX)!;
  eq('the only one in reach → known', [kinds(r), r.words[2]], ['p', '1 · 82 · Near Twin (the only one in reach; same code: Far Twin)']);
  ok('…drawn solid; Far Twin never drawn', r.seg.every((s) => !s.dash && !s.gap) && !r.seg.some((s) => s.b[0] === 55.9) && r.marks.length === 1);
}
{ // 4d. AMBIGUOUS, a close call: two repeaters 8 km apart → LIKELY, dashed, badge "likely", the other named
  const x = K('5d000001', 'Haddenham (Bucks)', 51.77, -0.94), y = K('5d000002', 'Thame Hill', 51.74, -1.03);
  const r = meshRoute({ lat: 51.6, lon: -1.0, relays: ['5d'] }, [x, y], RX)!;
  eq('a close call → likely', [kinds(r), r.words[0]], ['g', 'route: 1 hop, 0 known, 1 likely']);
  eq('…its words', r.words[2], '1 · 5d · likely Haddenham (Bucks); could also be: Thame Hill');
  ok('…the lines to and from it dashed, not gaps', r.seg.every((s) => s.dash && !s.gap));
  ok('…its badge marked as a guess', r.marks.length === 1 && r.marks[0].g);
}
{ // 4e. IMPOSSIBLE HOP: the only match is 600 km away → not placed; the line jumps it, dotted; no badge
  const a = K('a1000001', 'Alpha', 52.0, -1.0), z = K('77000001', 'Shetland', 60.2, -1.2), c = K('c3000001', 'Gamma', 52.2, -0.9);
  const r = meshRoute({ lat: 51.9, lon: -1.1, relays: ['a1', '77', 'c3'] }, [a, z, c], RX)!;
  eq('impossible hop → not placed', [kinds(r), r.words[0]], ['pup', 'route: 3 hops, 2 known, 1 not placed']);
  eq('…its words', r.words.find((w) => w.startsWith('2 · 77')), '2 · 77 · not placed: none of its one match is in reach (Shetland)');
  eq('…Alpha → Gamma jumps it, dotted, lit with Gamma (tick 3)', r.seg.filter((s) => s.gap).map((s) => [s.t, s.a, s.b]), [[3, P(a), P(c)]]);
  eq('…no badge for it', r.marks.map((m) => m.i), [1, 3]);
  ok('…Shetland is never drawn or fitted', !r.seg.some((s) => s.b[0] === 60.2) && !r.fit.some((p) => p[0] === 60.2));
  const u = meshRoute({ lat: 51.9, lon: -1.1, relays: ['a1', '0e'] }, [a], RX)!;
  eq('a code no repeater heard here answers', u.words.find((w) => w.startsWith('2 · 0e')), '2 · 0e · unknown repeater 0x0e (not heard advertising here)');
  eq('…the receiver line jumps it, dotted', u.seg.map((s) => s.gap), [false, true]);
}
{ // 4f. UNKNOWN SENDER POSITION: no first line; the first hop is chosen by the second
  const w1 = K('11000001', 'West One', 51.5, -3.2), e1 = K('11000002', 'East One', 52.2, -0.7), b2 = K('22000001', 'Bee', 52.25, -0.8);
  const r = meshRoute({ relays: ['11', '22'] }, [w1, e1, b2], RX)!;
  eq('no position: hop 1 = the one in reach of hop 2', (r.hops[0] as { n: string }).n, 'East One');
  eq('…drawing starts at hop 1 (no sender line)', r.seg.map((s) => s.t), [2, 3]);
  eq('…o is null', r.o, null);
  // a suspect (not believed) position: solved without it; the line from it dotted
  const s2 = meshRoute({ lat: 40.0, lon: -8.0, relays: ['11', '22'], trusted: false }, [w1, e1, b2], RX)!;
  eq('suspect position: same pick as unknown', (s2.hops[0] as { n: string }).n, 'East One');
  ok('…its first line dotted and said in words', s2.seg[0].gap && s2.words[1].includes('out of reach'));
  // and a believed position that no chain can reach is treated the same (probably old or a joke)
  const s3 = meshRoute({ lat: 40.0, lon: -8.0, relays: ['11', '22'] }, [w1, e1, b2], RX)!;
  ok('an unreachable claimed position falls back the same way', (s3.hops[0] as { n: string }).n === 'East One' && s3.seg[0].gap);
}
{ // 4g. RECEIVER RANGE: the last hop must be in reach of this receiver; between two good ones, the first-hand one wins
  const prev = K('a1000001', 'Alpha', 53.9, -1.5);
  const nearRx = K('3e000001', 'By The Receiver', 52.3, -0.9), farRx = K('3e000002', 'By Alpha', 54.0, -1.4);
  const r = meshRoute({ lat: 54.1, lon: -1.6, relays: ['a1', '3e'] }, [prev, nearRx, farRx], RX)!;
  eq('the last hop is the one the receiver can hear', (r.hops[1] as { n: string }).n, 'By The Receiver');
  const d1 = K('3e000003', 'Heard Here', 52.30, -0.95, { direct: true }), d2 = K('3e000004', 'Never Heard Here', 52.33, -0.92);
  const r2 = meshRoute({ lat: 52.2, lon: -1.1, relays: ['3e'] }, [d2, d1], RX)!;
  eq('…of two, the one this receiver hears first-hand', (r2.hops[0] as { n: string }).n, 'Heard Here');
  const old = K('44000001', 'Silent Three Days', 52.0, -1.0, { seen: 3 * 86400 }), now = K('44000002', 'Heard A Minute Ago', 52.0, -1.02);
  const r3 = meshRoute({ lat: 51.95, lon: -1.01, relays: ['44', '3e'] }, [old, now, d1], RX)!;
  eq('…and of two equally near, the one heard recently', (r3.hops[0] as { n: string }).n, 'Heard A Minute Ago');
}
{ // 4h. the solver itself, exactly: a skipped hop costs more than any placed chain; reach widens per skipped hop
  const sol = meshChain([52, -1], [[{ p: [52.1, -1], pen: 0 }], [], [{ p: [52.2, -1], pen: 0 }]], [52.3, -1]);
  eq('meshChain: picks, one gap (the empty layer)', [sol.pick, sol.gaps], [[0, -1, 0], 1]);
  eq('a node is never its own relay', meshRoute({ lat: 50, lon: -4, relays: ['8d'], node: '8d76bb29' }, [{ id: '8d76bb29', name: 'self', lat: 50, lon: -4 }], RX)!.words[0], 'route: 1 hop, 0 known, 1 not placed');
  eq('no relays → no route', meshRoute({ lat: 50, lon: -4, relays: [] }, [], RX), null);
  eq('no receiver → no last line', meshRoute({ lat: 52, lon: -1, relays: ['a1'] }, [K('a1000001', 'A', 52.1, -1)], null)!.seg.length, 1);
  const many: MeshKnown[] = Array.from({ length: 9 }, (_, i) => K(`77${i}0`, `M${i}`, 52.0 + i * 0.001, -1));
  const r = meshRoute({ lat: 52, lon: -1, relays: ['77'] }, many, RX)!;
  ok('nine near-identical matches: ONE drawn, six named, "+2 more"', r.marks.length === 1 && /could also be: (M\d, ){5}M\d \(\+2 more\)$/.test(r.words[2]));
}
// privacy: a companion with a matching key is never a route stop (ismRouteKnown takes repeaters and room servers only)
{
  const comp = dev({ key: 'c:a1ffffff', kind: 'meshcore', name: 'Alice', node: 'a1ffffff', ntype: 'companion', lat: 52.24, lon: -0.89 });
  const room = dev({ key: 'c:b2eeeeee', kind: 'meshcore', name: 'Room', node: 'b2eeeeee', ntype: 'room', lat: 52.1, lon: -1.0 });
  const kn = app.ismRouteKnown([comp, room, nise, typo], RX);
  eq('known stops: repeaters and room servers, plotted ones only (no companion, no Sydney)', kn.map((k) => k.name).sort(), ['N-Ise repeater NN29', 'Room']);
  eq('…carrying when heard and whether first-hand', kn.find((k) => k.name === 'N-Ise repeater NN29'), { id: '92771c35', name: 'N-Ise repeater NN29', lat: 52.271268, lon: -0.645521, seen: 60, direct: true });
  eq('…web the same', web.ismRouteKnown([comp, room, nise, typo] as unknown as web.IsmDevice[], RX), kn);
}

// ── 4i. ★★★ beta98 HEARD BY (Stuart 11-29: "change the arrows to which other repeaters heard that one first hand") ───────
eq('meshNbrs reads the wire, most first', meshNbrs('82:2:3600 5d:14:120 zz:1 3e:1'), [{ h: '5d', n: 14, ago: 120 }, { h: '82', n: 2, ago: 3600 }, { h: '3e', n: 1, ago: undefined }]);
eq('…nothing usable → undefined', [meshNbrs(''), meshNbrs(42), meshNbrs('x'.repeat(2000))], [undefined, undefined, undefined]);
{
  const me = { lat: 52.0, lon: -1.0, node: 'abcdef01' };
  const hadd = K('5d000002', 'Haddenham (Bucks)', 51.77, -0.94), far5d = K('5d000001', 'M1ACB RP', 53.48, -2.24);
  const mag = K('82aa0001', 'MagpiesNest', 51.92, -1.2), mag2 = K('82aa0002', 'Magpie Two', 51.9, -1.27);
  const hb = meshHeardBy({ ...me, nbrs: [{ h: '5d', n: 14 }, { h: '82', n: 2 }, { h: '3e', n: 1 }], dirN: 5 }, [hadd, far5d, mag, mag2], RX)!;
  eq('HEARD BY: the key word', [hb.kind, hb.label], ['heard', 'HEARD BY']);
  eq('…the card, in words', hb.words[0], 'heard first-hand by 4 stations (its packets over the last 24 h): Haddenham (Bucks) ×14, likely MagpiesNest ×2 (or Magpie Two), 0x3e ×1 (not heard advertising here), this receiver ×5');
  ok('…the newcomer\'s line (codes shared)', hb.words[1] === MESH_ROUTE_WHY);
  eq('…lines from the repeater to each hearer: solid for a link seen often, dashed for a guess; the receiver last', hb.seg.map((s) => [s.t, s.b, s.dash]),
     [[1, P(hadd), false], [2, P(mag), true], [3, [RX.lat, RX.lon], false]]);
  ok('…every line starts at the repeater', hb.seg.every((s) => s.a[0] === 52.0 && s.a[1] === -1.0));
  eq('…badges carry the counts', hb.marks.map((m) => [m.x, m.g]), [['×14', false], ['×2', true], ['×5', false]]);
  const edge = K('3e000001', 'Edgehill Daventry', 52.1, -1.2), sn12 = K('3e000004', 'SN-12 RPT 6FQ', 51.36, -2.0);
  const cl = meshHeardBy({ ...me, nbrs: [{ h: '3e', n: 4 }] }, [edge, sn12], RX)!;
  eq('a hearer clearly the nearest (18 km vs 107 km) is certain, the other not drawn', [cl.links[0].name, cl.links[0].sure, cl.seg.length], ['Edgehill Daventry', true, 1]);
  const one = meshHeardBy({ ...me, nbrs: [{ h: '5d', n: 1 }] }, [hadd], RX)!;
  ok('a one-off link is dashed even when the hearer is certain', one.seg[0].dash && !one.marks[0].g);
  const fb = meshHeardBy({ ...me, relays: ['5d', '99'] }, [hadd], RX)!;
  eq('no server count (older server / a day card): the newest packet\'s first relay is one observation', fb.words[0], 'heard first-hand by one station (its newest packet): Haddenham (Bucks) ×1');
  eq('…first-hand only (direct, count unknown)', meshHeardBy({ ...me, direct: true }, [], RX)!.words[0], 'heard first-hand by one station (its newest packet): this receiver');
  eq('…no evidence at all → no key', meshHeardBy({ ...me }, [hadd], RX), null);
  // the app / web wiring: a repeater's card offers HEARD BY, a companion's ROUTE
  const r1 = dev({ key: 'c:5d000002', kind: 'meshcore', name: 'Haddenham (Bucks)', node: '5d000002', ntype: 'repeater', lat: 51.77, lon: -0.94, hops: 0 });
  const r2 = { ...dev({ key: 'c:abcdef01', kind: 'meshcore', name: 'Hilltop', node: 'abcdef01', ntype: 'repeater', lat: 52.0, lon: -1.0, hops: 1 }), nbrs: [{ h: '5d', n: 3 }], dirN: 2 } as app.IsmDevice;
  const kn = app.ismRouteKnown([r1, r2], RX);
  const rt = app.ismRouteOf(r2, kn, RX)!;
  eq('ismRouteOf(repeater) = HEARD BY', [rt.label, rt.words[0]], ['HEARD BY', 'heard first-hand by 2 stations (its packets over the last 24 h): Haddenham (Bucks) ×3, this receiver ×2']);
  ok('…its card key says HEARD BY', /data-lbl="HEARD BY"[^>]*>HEARD BY<\/button>/.test(app.ismMapCard(r2, RX, false, rt)));
  eq('…web the same', web.ismRouteOf(r2 as unknown as web.IsmDevice, kn, RX)!.words, rt.words);
  eq('the wire carries nbrs and dirN (ismSanitise)', (() => {
    const s = app.ismSanitise({ type: 'ism', band: '868', devices: [{ key: 'k', kind: 'meshcore', name: 'X', line: '', freq: 869.6e6, level: -90, snr: 3, seen: 1, age: 1, count: 1, node: 'abcdef01', nbrs: '5d:14:120 82:2:3600', dirN: 5 }] });
    return [s?.devices[0].nbrs, s?.devices[0].dirN];
  })(), [[{ h: '5d', n: 14, ago: 120 }, { h: '82', n: 2, ago: 3600 }], 5]);
}

// the 13-hop fixture the drawing tests below play (a chain from Cornwall towards the receiver)
const ids = ['a1', 'b2', 'c3', 'd4', 'e5', 'f6', '17', '28', '39'];
const known: MeshKnown[] = ids.map((h, i) => ({ id: `${h}00ff00`, name: `R${i + 1}`, lat: 50.7 + i * 0.15, lon: -4.6 + i * 0.4 }));
known.push({ id: '4a000001', name: 'Twin A', lat: 51.0, lon: -3.95 }, { id: '4a000002', name: 'Twin B', lat: 51.02, lon: -3.9 });
known.push({ id: '5b000001', name: 'Pair 1', lat: 51.3, lon: -2.6 }, { id: '5b000002', name: 'Pair 2', lat: 58.0, lon: -2.0 });
const path13 = ['a1', 'b2', '4a', 'c3', '0e', 'd4', 'e5', '5b', 'f6', '17', '0f', '28', '39'];
const rt = meshRoute({ lat: 50.55, lon: -4.9, relays: path13, node: '8d76bb29' }, known, RX)!;
eq('13 hops: 10 known (Pair 1 the only one in reach), 1 likely (the twins), 2 not placed', [kinds(rt), rt.words[0]],
   ['ppgpupppppupp', 'route: 13 hops, 10 known, 1 likely, 2 not placed']);
eq('…never more than ONE line a tick', Math.max(...perTick(rt)), 1);
eq('…ticks with a line: every placed hop + the receiver (not the two unplaced)', perTick(rt), [1, 1, 1, 1, 0, 1, 1, 1, 1, 1, 0, 1, 1, 1]);

// ── 5. MESH_ROUTE_JS, PLAYED ON A FAKE MAP ────────────────────────────────────────────────────────────────────────────
{
  const added: Array<{ kind: string; st?: any; html?: string; removed: boolean }> = [];
  const timers: Array<{ at: number; fn: () => void; id: number; dead: boolean }> = [];
  let tid = 0;
  const layer = (kind: string, st?: any, html?: string) => { const l = { kind, st, html, removed: false };
    return { addTo() { added.push(l); return this; }, remove() { l.removed = true; } }; };
  const L = { polyline: (_p: unknown, st: any) => layer(st.dashArray === '2 7' ? 'gap' : st.dashArray ? 'dash' : 'line', st),
              marker: (_p: unknown, o: any) => layer(o.icon.options.className, undefined, o.icon.options.html), divIcon: (o: any) => ({ options: o }) };
  const sb: any = { window: {}, Math, Number, String, isFinite, console,
                    setTimeout: (fn: () => void, ms: number) => { const t = { at: ms, fn, id: ++tid, dead: false }; timers.push(t); return t.id; },
                    clearTimeout: (id: number) => { const t = timers.find((x) => x.id === id); if (t) t.dead = true; } };
  vm.runInNewContext(MESH_ROUTE_JS + '\nthis.meshRouteDraw = meshRouteDraw;', sb);
  const h = sb.meshRouteDraw({}, L, JSON.parse(JSON.stringify(rt)));
  eq('page text: tick 1 drawn at once (the first line + R1 badge + its arrow)', added.map((a) => a.kind), ['line', 'vmr-ar', 'vmr-bd']);
  eq('the rest wait, one tick each 300 ms (the hop animation kept)', timers.map((t) => t.at), Array.from({ length: 13 }, (_, i) => (i + 1) * 300));
  for (const t of timers.slice(0, 5)) t.fn();   // ticks 2-6
  eq('by tick 6: the likely hop\'s two dashed lines and the dotted jump over 0e', [added.filter((a) => a.kind === 'dash').length, added.filter((a) => a.kind === 'gap').length], [2, 1]);
  const c = h; c.clear();
  eq('clear(): every layer removed', added.every((a) => a.removed), true);
  eq('…and the ticks still to come cancelled', timers.slice(5).every((t) => t.dead), true);
  const n0 = added.length; for (const t of timers.slice(5)) t.fn();
  eq('…a late tick draws nothing', added.length, n0);
  added.length = 0; timers.length = 0;
  sb.meshRouteDraw({}, L, JSON.parse(JSON.stringify(rt)));
  for (const t of timers) t.fn();
  eq('played through: one polyline per segment', added.filter((a) => ['line', 'dash', 'gap'].includes(a.kind)).length, rt.seg.length);
  eq('…an arrowhead per segment, pointing on (towards the receiver)', added.filter((a) => a.kind === 'vmr-ar').length, rt.seg.length);
  eq('…a badge per hop drawn: its number, "likely" on the guess', added.filter((a) => a.kind === 'vmr-bd').map((a) => />([^<]+)<\/span>/.exec(a.html!)![1]),
     rt.marks.map((m) => `${m.i}${m.g ? ' likely' : ''}`));
  eq('…dotted lines = the jumps over unplaced hops', added.filter((a) => a.kind === 'gap').length, rt.seg.filter((s) => s.gap).length);
  ok('no backtick, backslash or closing script tag in the page text', !/[`\\]|<\/script/i.test(MESH_ROUTE_JS));
  // HEARD BY plays through the same drawing: "×14" badges
  added.length = 0; timers.length = 0;
  const hb = meshHeardBy({ lat: 52, lon: -1, nbrs: [{ h: 'a1', n: 14 }] }, [K('a1000001', 'A', 52.1, -1)], RX)!;
  sb.meshRouteDraw({}, L, JSON.parse(JSON.stringify(hb)));
  for (const t of timers) t.fn();
  eq('HEARD BY: a line and a "×14" badge', [added.filter((a) => a.kind === 'line').length, />([^<]+)<\/span>/.exec(added.find((a) => a.kind === 'vmr-bd')!.html!)![1]], [1, '×14']);
  added.length = 0; timers.length = 0;
  sb.meshRouteDraw({}, L, { seg: [], marks: [{ t: 1, p: [52, -1], i: 1, g: false, x: '<img src=x onerror=1>' }], ticks: 1, fit: [] });
  ok('…a badge text is filtered (no markup can ride in it)', !/<img/.test(added[0].html!));
  // reduced motion: everything at once
  added.length = 0; timers.length = 0;
  sb.window.matchMedia = () => ({ matches: true });
  sb.meshRouteDraw({}, L, JSON.parse(JSON.stringify(rt)));
  eq('reduced motion: drawn at once, no timers', [timers.length, added.filter((a) => a.kind === 'vmr-bd').length], [0, rt.marks.length]);
  sb.window.matchMedia = () => ({ matches: false });
  added.length = 0; timers.length = 0;
  const flown: any[] = [];
  const L2 = { ...L, latLngBounds: (pts: any) => ({ pts }) };
  sb.meshRouteDraw({ flyToBounds: (b: any, o: any) => { flown.push({ b, o }); } }, L2, JSON.parse(JSON.stringify(rt)));
  const fitT = timers.find((t) => t.at === 60);
  ok('a fit is scheduled 60 ms after the press', !!fitT && flown.length === 0);
  fitT?.fn();
  eq('…to the route\'s fit points, padded, never past zoom 11', [flown.length, JSON.stringify(flown[0]?.b.pts) === JSON.stringify(rt.fit), flown[0]?.o.maxZoom, flown[0]?.o.paddingTopLeft], [1, true, 11, { x: 48, y: 48 }]);
}
// ── 5b. WHICH POINTS THE VIEW FITS ─────────────────────────────────────────────────────────────────────────────────────
{
  const has = (pts: Array<[number, number]>, p: [number, number]) => pts.some((q) => q[0] === p[0] && q[1] === p[1]);
  ok('the fit holds the node, every hop drawn and the receiver', has(rt.fit, rt.o!) && rt.hops.every((h) => h.k === 'u' || has(rt.fit, h.p)) && has(rt.fit, [RX.lat, RX.lon]));
  ok('…and never an alternative (Pair 2, Twin B)', !has(rt.fit, [58.0, -2.0]) && !has(rt.fit, [51.02, -3.9]));
}
// ── 5c. THE CARD's ROUTE BUTTON — only on a node with a path (no dead control) ────────────────────────────────────────
{
  const rtT1 = meshRoute({ lat: t1.lat!, lon: t1.lon!, relays: ['92'], node: '8d76bb29' }, app.ismRouteKnown([nise], RX), RX);
  const withBtn = app.ismMapCard(t1, RX, false, rtT1), noBtn = app.ismMapCard(nise, RX, false, null);
  ok('a node with a path: a ROUTE button keyed to it (app card)', /<button type="button" class="vmrBtn" data-rtk="c:8d76bb29" data-lbl="ROUTE" aria-pressed="false"[^>]*>ROUTE<\/button>/.test(withBtn));
  ok('a node without one: no button', !/vmrBtn/.test(noBtn));
  ok('the web card the same', /class="vmrBtn" data-rtk="c:8d76bb29"/.test(web.ismMapCard(t1 as unknown as web.IsmDevice, RX, false, rtT1)) && !/vmrBtn/.test(web.ismMapCard(nise as unknown as web.IsmDevice, RX)));
  ok('the key is escaped in the attribute', /data-rtk="c:a&quot;b"/.test(app.ismMapCard({ ...t1, key: 'c:a"b' }, RX, false, rtT1)));
}
{
}

// ── 6. THE CARDS: ROUTES SECTION ROUND TRIP, ROUTE CARD ───────────────────────────────────────────────────────────────
{
  const card = 'Receiver:     52.3125, -0.8750\n\nEach node, most recent first (last heard · first heard · times heard · heard by · network · type · name · id · position · fewest hops · SNR dB · MHz):\n'
    + '16:14:11 · 16:14:11 · 1× · live · MeshCore · repeater · MW3ASG Repeater · 3252aed0 · 51.533397, -3.094019 · 3 · -10.5 · 869.618\n'
    + '16:12:37 · 16:12:35 · 2× · live · MeshCore · repeater · Syston Repeater | Brist · 70504539 · 51.467898, -2.505826 · 0 · -6.7 · 869.619\n'
    + '16:11:35 · 16:11:27 · 2× · live · MeshCore · repeater · N-Ise repeater NN29 · 92771c35 · 52.271268, -0.645521 · 0 · -6.3 · 869.618\n'
    + '\nRoutes heard (id · the relays of its newest packet, first relay first; each the first byte(s) of a repeater\'s key):\n'
    + '3252aed0 · 70 0e 92\nnope · zz\n';
  const g = web.ismNodesParse(card, 0, 60000), ga = app.ismNodesParse(card, 0, 60000);
  eq('the Routes section read back onto its node', g.nodes[0].relays, ['70', '0e', '92']);
  eq('…app the same', JSON.stringify(ga), JSON.stringify(g));
  const items = app.ismGalItems(ga.nodes, ga.rx);
  const it = items.find((i) => i.key === g.nodes[0].key)!;
  // ★★★ beta98 MW3ASG is a REPEATER: its card shows HEARD BY — on a day card, its newest packet's first relay (Syston)
  // ★★★ b98-2 …AND its probable route here (meshNodeLines): Syston (70) → 0x0e (unknown, jumped, dotted) → N-Ise (92) → receiver
  eq('the gallery map item: a repeater carries HEARD BY, then its probable route', [it._rt?.label, it._rt?.words[0], it._rt?.words[1]],
     ['HEARD BY', 'heard first-hand by one station (its newest packet): Syston Repeater | Brist ×1 (blue lines)',
      'probable route here: 3 hops, 2 known, 1 not placed (amber line, numbered hops)']);
  eq('…its lines: the blue hearer (also the route\'s first leg — drawn once, blue), then the amber chain (the unknown hop jumped, dotted)', it._rt?.seg.map((x) => [x.t, x.b, x.dash, x.gap, x.col ?? 'amber']),
     [[1, [51.467898, -2.505826], true, false, MESH_COL_HEARD], [3, [52.271268, -0.645521], false, true, 'amber'], [4, [52.3125, -0.875], false, false, 'amber']]);
  eq('…badges: the count BELOW the hearer, the hop numbers above', it._rt?.marks.map((m) => [m.x ?? m.i, !!m.dn, m.col ?? 'amber']), [['×1', true, MESH_COL_HEARD], [1, false, 'amber'], [3, false, 'amber']]);
  eq('…fitted to both ends: the repeater, every placed hop and this receiver', it._rt?.fit, [[51.533397, -3.094019], [51.467898, -2.505826], [52.271268, -0.645521], [52.3125, -0.875]]);
  ok('…its card says it, with the HEARD BY key', /heard first-hand by one station \(its newest packet\): Syston Repeater \| Brist ×1/.test(it._cd) && /data-lbl="HEARD BY"/.test(it._cd));
  ok('the web gallery card too', /heard first-hand by one station/.test(web.ismGalCard(g.nodes[0], g.rx, false, web.ismRouteOf(g.nodes[0], web.ismRouteKnown(g.nodes, g.rx), g.rx))));
  // a companion with the same day-card route: ONE likely chain, the unknown hop jumped
  const comp = { ...ga.nodes[0], ntype: 'companion', key: 'gc' };
  const crt = app.ismRouteOf(comp, app.ismRouteKnown(ga.nodes, ga.rx), ga.rx)!;
  eq('…a companion with that route: the chain', [crt.label, crt.words[0], crt.words.slice(-3)], ['ROUTE', 'route: 3 hops, 2 known, 1 not placed',
     ['1 · 70 · Syston Repeater | Brist', '2 · 0e · unknown repeater 0x0e (not heard advertising here)', '3 · 92 · N-Ise repeater NN29']]);
  eq('gallery status: furthest direct and via mesh', app.ismGalStatus(ga.nodes, ga.rx), '3 nodes heard · 3 repeaters · furthest direct: Syston Repeater | Brist 146 km · via mesh: MW3ASG Repeater 175 km');
  eq('…web the same', web.ismGalStatus(g.nodes, g.rx), app.ismGalStatus(ga.nodes, ga.rx));
  // merging days: the fewest hops, the newer day's route
  const older = { ...ga.nodes[0], last: ga.nodes[0].last - 86400, first: ga.nodes[0].first - 86400, hops: 0, relays: ['11'] };
  const m = app.ismGalMerge([[older], [ga.nodes[0]]], 60000)[0];
  eq('merged days: fewest hops 0, the newer route', [m.hops, m.relays], [0, ['70', '0e', '92']]);
}

// ── 7. KM ↔ MILES on every mesh surface (one preference) — never NM ───────────────────────────────────────────────────
eq('meshDist', [meshDist(16.09), meshDist(16.09, true), meshDist(5), meshDist(5, true)], ['16 km', '10.0 mi', '5.0 km', '3.1 mi']);
{
  const st = app.ismMapStatus(rep, RX, true);
  ok('live status in miles', / 10 mi · via mesh: t::1 207 mi$/.test(st) && !/km|NM/.test(st));
  eq('…web the same', web.ismMapStatus(rep as unknown as web.IsmReport, RX, true), st);
  eq('app NODES rows in miles, nearest first', app.ismMapRows(rep, RX, true).map((r) => r.range), ['3.9 mi', '10 mi', '207 mi']);
  ok('web NODES rows in miles', (() => { const h = web.ismMapRows(rep as unknown as web.IsmReport, RX, true); return /10 mi <span class="brg">/.test(h) && /207 mi/.test(h) && !/ km /.test(h); })());
  ok('the card in miles (app + web)', /10 mi [NESW]/.test(app.ismMapCard(nise, RX, true)) && /10 mi [NESW]/.test(web.ismMapCard(nise as unknown as web.IsmDevice, RX, true)));
  ok('…and in km by default', /16 km [NESW]/.test(app.ismMapCard(nise, RX)));
  ok('the ISM list detail follows the same switch', app.ismLoraDetail(nise, RX, true, true).some((l) => /10 mi/.test(l)));
  // the stored preference: the ISM list's mph flag IS the maps' miles
  eq('app: the stored ISM prefs drive it', [app.parseIsmPrefs('{"mph":true}').units.mph, app.parseIsmPrefs('{}').units.mph], [true, false]);
  let heard: boolean | null = null; const off = app.ismMilesOn((m) => { heard = m; });
  app.ismMilesSet(true); eq('app: the maps hear the switch', [heard, app.ismMilesGet()], [true, true]);
  off(); app.ismMilesSet(false); eq('…until they stop listening', heard, true);
  // the AMATEUR map's MESH tab
  const pts = amMeshPoints([nise, t1, typo].map((d) => ({ ...d, age: 60 })), [], 0, { rx: RX, miles: true });
  eq('AMATEUR MESH: miles, Sydney left out', pts.map((p) => [p.name, p.dist]), [['N-Ise repeater NN29', '10 mi'], ['t::1', '207 mi']]);
  eq('…its list rows show them', amListRows('mesh', { mesh: pts }, 'all', 0, () => '#fff').map((r) => r.range), ['10 mi', '207 mi']);
  const ptsKm = amMeshPoints([nise], [], 0, { rx: RX });
  eq('…km by default', ptsKm[0].dist, '16 km');
  const withRt = amMeshPoints([{ ...t1, ntype: 'companion', age: 60, relays: ['92'] }, { ...nise, age: 60 }], [], 0, { rx: RX });
  const twr = withRt.find((p) => p.name === 't::1')?.rw ?? [];
  eq('…a MeshCore companion carries its route, matched to the repeaters on the map', [twr[0], twr[twr.length - 1]], ['route: 1 hop, 1 known', '1 · 92 · N-Ise repeater NN29']);
  ok('…its claimed 318 km first link is out of reach: said, and the line from it dotted', /out of reach/.test(twr[1]) && withRt.find((p) => p.name === 't::1')!.rt!.seg[0].gap);
  const repRt = amMeshPoints([{ ...nise, age: 60, nbrs: '70:3:60', dirN: 4 }, { ...nise, node: '70504539', name: 'Syston', long: 'Syston', key: 'c:7050', lat: 52.4, lon: -0.7, age: 60 }], [], 0, { rx: RX });
  eq('…a REPEATER carries HEARD BY (the server\'s nbrs + dirN)', repRt.find((p) => p.name === 'N-Ise repeater NN29')?.rw?.[0], 'heard first-hand by 2 stations (its packets over the last 24 h): Syston ×3, this receiver ×4');
}

// ── 8. THE APP's MAP PAGES carry it (MapOverlay.tsx is page text: read as source) ─────────────────────────────────────
{
  const mo = readFileSync(new URL('../src/components/MapOverlay.tsx', import.meta.url), 'utf8');
  const am = readFileSync(new URL('../src/utils/amateurMap.ts', import.meta.url), 'utf8');
  ok('app ISM page: MESH_ROUTE_JS carried on the ism page', mo.includes("${kind === 'ism' ? MESH_ROUTE_JS : ''}"));
  // ★★★ b98-2 (Stuart 11-29) the lines come WITH the card: a tap (onSelect) or a LIST row (__trkFocus) draws them at once
  ok('app ISM page: a tap opens the card and ZOOMS IN (the layer\'s focus), clears another node\'s route and DRAWS its own (b98-2)',
     mo.includes("if(KIND==='ism'){if(trkRtKey&&String(k)!==trkRtKey)trkRoute(null);") && mo.includes("if(k!=null)setTimeout(function(){try{if(trkLayer)trkLayer.focus(String(k));}catch(e){}},0);\n            trkRouteOn(k);}}"));
  ok('app ISM page: a LIST row\'s node draws its lines too', mo.includes("if(!l||!l.focus(String(k)))trkWantFocus=String(k);else trkRouteOn(k);"));
  ok('app ISM page: trkRouteOn draws only a node not already drawn (never toggles it off)', mo.includes("function trkRouteOn(k){if(KIND!=='ism'||k==null)return;k=String(k);if(trkRtKey!==k&&trkRt[k])trkRoute(k);}"));
  ok('app ISM page: the card\'s ROUTE key toggles it', mo.includes("rb.addEventListener('click',function(ev){ev.stopPropagation();trkRoute(rb.getAttribute('data-rtk'));});"));
  ok('app: the pad\'s ROUTE key in the list, only for a node with a route', /route=\{kind === 'ism' && trkSel && trk\.items\.some\(\(it\) => it\.key === trkSel && !!\(it as \{ _rt\?: unknown \}\)\._rt\)/.test(mo)
     && readFileSync(new URL('../src/components/MapChrome.tsx', import.meta.url), 'utf8').includes("{!!L.route && <NavRow>"));   // ★★★ beta97 the cards' LIST drawer
  ok('app AMATEUR: the pad\'s ROUTE key for a chosen mesh node with a route', mo.includes('route: amSel && amateur?.mesh.some((x) => x.key === amSel && !!x.rt)'));
  ok('app ISM page: each item\'s _rt kept by key', /trkRt\[String\(a\[r0\]\.key\)\]=a\[r0\]\._rt/.test(mo));
  ok('AMATEUR pages: MESH_ROUTE_JS rides with AMATEUR_JS', /export const AMATEUR_JS = MESH_ROUTE_JS \+/.test(am));
  ok('AMATEUR pages: a mesh marker tap opens its card, zooms in (amMeshPick) and draws its lines (b98-2)', am.includes("AM_MK[n.key].on('click',function(){amMeshPick(n);})") && mo.includes('amRouteBind();')
     && am.includes("if(n.rt&&AM_RT_KEY!==n.key)amRouteShow(n);}"));
  ok('AMATEUR: the card\'s ROUTE only on a node with a path', am.includes("+(n.rt?'<div class=\"vmrRow\"><button type=\"button\" class=\"vmrBtn\" data-amk=\"'+esc(n.key)"));
  ok('AMATEUR: a chosen node holds the auto fit; the card closing (or the empty map) clears the route and resumes it',
     /function amCardClosed\(\)\{if\(Date\.now\(\)-AM_SEL_AT<400\)return;if\(AM_RT\)amRouteShow\(null\);amRelease\(\);\}/.test(am) && /map\.on\('popupclose',amCardClosed\)/.test(am));
  ok('app: the maps follow the ISM list\'s units', readFileSync(new URL('../src/components/IsmPanel.tsx', import.meta.url), 'utf8').includes('ismMilesSet(u.mph)'));
}

// ── 9. THE NODES LIST's ORDER — NEAREST | LATEST (Stuart 11-26: "meshcore list needs to filter by nearest first and latest
//       first"). Ties: nearest then latest. No receiver position: LATEST, and no key (never a NEAREST that does nothing). ──
{
  const A = { ...nise, key: 'A', seen: 300 };                     // 16 km, heard 5 min ago
  const B = { ...relayedOnce, key: 'B', seen: 30 };               //  6 km, 30 s
  const C = { ...t1, key: 'C', seen: 5 };                         // 334 km, 5 s
  const D = { ...nise, key: 'D', name: 'N-Ise twin', long: 'N-Ise twin', seen: 10 };   // 16 km (A's spot), 10 s
  const E = { ...t1, key: 'E', name: 't::2', long: 't::2', seen: 30 };                // 334 km (C's spot), 30 s (B's age)
  const r = { band: '868', devices: [A, B, C, D, E] } as unknown as app.IsmReport;
  const keys = (rows: { key: string }[]) => rows.map((x) => x.key);
  const webKeys = (h: string) => Array.from(h.matchAll(/data-key="([^"]+)"/g)).map((m) => m[1]);
  const NEAR = ['B', 'D', 'A', 'C', 'E'], LATE = ['C', 'D', 'B', 'E', 'A'];
  eq('NEAREST (the default): by distance; a tie on distance → the most recently heard first', keys(app.ismMapRows(r, RX)), NEAR);
  eq('…asked for by name the same', keys(app.ismMapRows(r, RX, false, 'nearest')), NEAR);
  eq('LATEST: the most recently heard first; a tie on age → the nearest first', keys(app.ismMapRows(r, RX, false, 'latest')), LATE);
  eq('web NEAREST = app', webKeys(web.ismMapRows(r as unknown as web.IsmReport, RX)), NEAR);
  eq('web LATEST = app', webKeys(web.ismMapRows(r as unknown as web.IsmReport, RX, false, 'latest')), LATE);
  eq('no receiver position: LATEST whatever is picked (app)', [keys(app.ismMapRows(r, null, false, 'nearest')), keys(app.ismMapRows(r, null, false, 'latest'))], [['C', 'D', 'B', 'E', 'A'], ['C', 'D', 'B', 'E', 'A']]);
  eq('…web the same', webKeys(web.ismMapRows(r as unknown as web.IsmReport, null, false, 'nearest')), ['C', 'D', 'B', 'E', 'A']);
  eq('…no distance shown', app.ismMapRows(r, null).every((x) => x.range === ''), true);
  eq('the key: offered with a position, the pick kept', [meshSortOffered('nearest', RX), meshSortOffered('latest', RX)], ['nearest', 'latest']);
  eq('the key: NOT offered without one (no dead NEAREST)', [meshSortOffered('nearest', null), meshSortOffered('latest', undefined)], [null, null]);
  eq('stored value: only "latest" changes it; anything else is NEAREST', [meshSortParse('latest'), meshSortParse('nearest'), meshSortParse(null), meshSortParse('furthest')], ['latest', 'nearest', 'nearest', 'nearest']);
  eq('the order never changes what is on the map: same rows, same status', [keys(app.ismMapRows(r, RX, false, 'latest')).sort(), app.ismMapStatus(r, RX)], [NEAR.slice().sort(), app.ismMapStatus(r, RX)]);
  eq('…nor the map items (their own order)', keys(app.ismMapItems(r, RX)), ['A', 'B', 'C', 'D', 'E']);
  // a range unknown in a row (never in the lists — a plotted node has a position — but the rule is total): last in NEAREST
  eq('meshSortRows: a row with no range sorts last under NEAREST', meshSortRows([{ d: { seen: 1 }, k: null, n: 'x' }, { d: { seen: 9 }, k: { km: 5 }, n: 'y' }], 'nearest', RX).map((x) => x.n), ['y', 'x']);
  // THE GALLERY's map (its nodes carry seen = now − last heard)
  const g = [A, B, C, D, E].map((d) => ({ ...d, first: 0, last: 0, origin: 'live' })) as unknown as app.IsmGalNode[];
  eq('gallery NEAREST (app)', keys(app.ismGalRows(g, RX)), NEAR);
  eq('gallery LATEST (app)', keys(app.ismGalRows(g, RX, false, 'latest')), LATE);
  eq('gallery web = app (both orders)', [webKeys(web.ismGalRows(g as unknown as web.IsmGalNode[], RX)), webKeys(web.ismGalRows(g as unknown as web.IsmGalNode[], RX, false, 'latest'))], [NEAR, LATE]);
  eq('gallery without a position: LATEST', keys(app.ismGalRows(g, null, false, 'nearest')), ['C', 'D', 'B', 'E', 'A']);
  // the wiring (source): the web's maps give the key (the AIR & SEA chip) only with a position, remembered per viewer
  const mt = readFileSync(new URL('../web/client/src/main.ts', import.meta.url), 'utf8');
  const tk = readFileSync(new URL('../web/client/src/tracks.ts', import.meta.url), 'utf8') + readFileSync(new URL('../web/client/src/mapChrome.ts', import.meta.url), 'utf8');
  ok('web live map: the key + its order', mt.includes("ismMapView.setSort(meshSortOffered(meshSort, myPos()), (v) => meshSortSet(v, ismMapRender), 'nodes');") && mt.includes('ismMapRows(r, myPos(), mi, meshSort)'));
  ok('web gallery map: the key + its order', mt.includes("ismGalView?.setSort(meshSortOffered(meshSort, rx), (v) => meshSortSet(v, draw), 'nodes');") && mt.includes('ismGalRows(nodes, rx, mi, meshSort)'));
  ok('web: remembered in localStorage (lsGet / lsSet — try/catch)', mt.includes('let meshSort: MeshSort = meshSortParse(lsGet(MESH_SORT_KEY));') && mt.includes('lsSet(MESH_SORT_KEY, meshSort)'));
  ok('web: the chip names its rows for a screen reader', tk.includes("setSort(sort: string | null, onSort: (s: string) => void, what = 'aircraft')") && tk.includes('host.setAttribute(\'aria-label\', `Sort the ${what}`);'));
  ok('web AIR & SEA keeps its chip (aircraft — ADS-B live too since the one LIST, purge 11-27)', /v\.setSort\(tab === 'aircraft' \? asSort : null, /.test(mt));
}

// ── 11. ★★★ b98-2 A REPEATER's LINES, ALL AT ONCE (Stuart 11-29, the Pi 500's "Long Furlong Omni", 12 hops, 102 mi S) ──────────
{
  const rx = { lat: 52.3125, lon: -0.875 };
  const til = K('75b1e499', 'Tilehurst South', 51.44732, -1.02781), har = K('75000002', 'Mesh Harston', 52.138, 0.083);
  const ben = K('c1c2c3c4', 'Benson', 51.6223, -1.1028), hay = { ...K('340bd912', 'Haystack Daventry', 52.28021, -1.161), direct: true };
  const lf = { lat: 50.856056, lon: -0.429854, node: 'c36f5f29' };
  const heard = meshHeardBy({ ...lf, nbrs: [{ h: '75', n: 2 }] }, [til, har, ben, hay], rx);
  const route = meshRoute({ ...lf, relays: ['75', 'ee', 'c1', '34'] }, [til, har, ben, hay], rx);
  const both = meshNodeLines(heard, route)!;
  eq('meshNodeLines: the key word stays HEARD BY', [both.kind, both.label], ['heard', 'HEARD BY']);
  eq('…HEARD BY in sky blue to Tilehurst (likely: Mesh Harston shares 75), the count below it',
     both.seg.filter((x) => x.col === MESH_COL_HEARD).map((x) => [x.b, x.dash]), [[[51.44732, -1.02781], true]]);
  eq('…the probable route in amber: (its first leg is the blue line) Tilehurst → (0xee jumped, dotted) → Benson → Haystack → this receiver',
     both.seg.filter((x) => !x.col).map((x) => [x.t, x.b, x.gap]), [[3, [51.6223, -1.1028], true], [4, [52.28021, -1.161], false], [5, [52.3125, -0.875], false]]);
  eq('…its hop badges still number every placed hop, 1 at the hearer', both.marks.filter((m) => !m.col).map((m) => [m.i, m.p]), [[1, [51.44732, -1.02781]], [3, [51.6223, -1.1028]], [4, [52.28021, -1.161]]]);
  eq('…fitted to BOTH ENDS (the repeater, its hearer, the route\'s hops and this receiver)', both.fit,
     [[50.856056, -0.429854], [51.44732, -1.02781], [51.6223, -1.1028], [52.28021, -1.161], [52.3125, -0.875]]);
  ok('…words: HEARD BY first (blue), then the route (amber), the newcomer\'s line once',
     /^heard first-hand by one station .*likely Tilehurst South ×2 \(or Mesh Harston\) \(blue lines\)$/.test(both.words[0])
     && /^probable route here: 4 hops, .*\(amber line, numbered hops\)$/.test(both.words.find((w) => w.startsWith('probable')) ?? '')
     && both.words.filter((w) => w.includes(MESH_ROUTE_WHY)).length === 1);
  eq('…ticks: the longer of the two', both.ticks, Math.max(heard!.ticks, route!.ticks));
  eq('either part alone is itself', [meshNodeLines(heard, null) === heard, meshNodeLines(null, route) === route, meshNodeLines(null, null)], [true, true, null]);
  ok('the drawing takes each part\'s colour (a bad one falls back to amber) and puts a "dn" badge below its point',
     MESH_ROUTE_JS.includes("function col(c){return (typeof c==='string'&&/^#[0-9a-f]{6}$/i.test(c))?c:COL;}") && MESH_ROUTE_JS.includes("var c=col(s.col);var st={color:c")
     && MESH_ROUTE_JS.includes('iconAnchor:[w/2,m.dn?-8:24]') && MESH_COL_ROUTE === '#ffd34d' && MESH_ROUTE_JS.includes("COL='#ffd34d'"));
}

console.log(`test_mesh_route: ${pass} passed, ${fail} failed`);
process.exit(fail ? 1 : 0);
