// test_sat_place.ts — ★★ beta94 SATELLITE IN LOCAL HARDWARE (tester Mac Ha, Stuart 2026-11-25): src/services/satPlace.ts.
//   §1 hwinfo → the cap: `dopplerNeed: "location"` read only beside a reason.
//   §2 the key: on THIS app's own engine with no position it is drawn and SELECTABLE (opens on the prompt); on a real
//      server with no location it follows the menu's rule (not drawn unless on); absent `doppler` = no key; iOS / a
//      VibeServer reached over the local path is never "own engine".
//   §3 which position: an entered one wins, else the phone's; the line says which.
//   §4 the words: Stuart's (needs your location, won't work without it, nearest town is enough) — never the owner's setup page.
//   §5 NOTHING PUBLISHED (source guards): the phone's position never reaches setLocationJson / the server location / the
//      server process / the shim's published state.
//   §6 MY LOCATION on the server list (src/services/myPlace.ts): entered > the phone's > none; the row's words; the
//      distances worked out again (and nearest first) when it changes; one stored place shared by all three editors.
//   §7 MY LOCATION never published (source guards): the picker's position code, myPlace.ts and the directories never
//      reach publishLocation / setLocationJson / the server location, and no directory request carries lat/lon.
//   §8 ★★ b101 VIBESERVER SIMPLE (`dopplerPlace: "client"`): the cap carries it; the key is SELECTABLE on a remote session
//      and the position goes to the SERVER (satPlaceTo 'server'), snapped to its 4-character square; the message, the
//      answer (with the new capability), the stored square per server; the web page and the app both wired.
//   §9 ★★ b101 ORBIT DATA FROM THIS DEVICE (satDataGive): vibesdr.net's mirror only (never CelesTrak), ONE request, no
//      retry on a failure, the body handed over unchanged, bounded, the server's refusal in its words; both clients wired.
// Pure; no device, no network, no audio.   npx tsx scripts/test_sat_place.ts
import fs from 'node:fs';
import path from 'node:path';
import { satCapFrom } from '../src/services/satellites';
import { satDataGive, SAT_DATA_URL, SAT_DATA_MAX_BYTES } from '../src/services/satPlace';
import { satOwnEngine, satNeedsPlace, satOffer, satPlaceLine, localPlaceChoose, satPlaceTo, satSquare, satLocatorSquare,
         satPlaceMsg, parseSatPlaceReply, satPlaceStoreKey, SAT_PLACE_SERVER_TEXT, SAT_PLACE_SERVER_PRIVATE, SAT_PLACE_WEB_TEXT,
         SAT_PLACE_TITLE, SAT_PLACE_TEXT, SAT_PLACE_PRIVATE, SAT_PLACE_DENIED } from '../src/services/satPlace';
import { gridCentre, latLonToGrid, haversineKm } from '../src/services/grid';
import { directoryPlace, myPlaceLine, relocate, relocateMeta, myPlaceDenied, MY_PLACE_HELP, MY_PLACE_TITLE } from '../src/services/myPlace';

let fail = 0, pass = 0;
const ok = (c: boolean, what: string) => { console.log(`   ${c ? 'ok  ' : 'FAIL'} ${what}`); if (c) pass++; else fail++; };
const root = path.resolve(__dirname, '..');
const read = (p: string) => fs.readFileSync(path.join(root, p), 'utf8');

console.log('§1 hwinfo → the cap');
const NOLOC = 'This server has no location set — the owner sets its locator on the setup page';
const capNoLoc = satCapFrom({ doppler: 1, dopplerWhy: NOLOC, dopplerNeed: 'location' });
ok(!!capNoLoc && !capNoLoc.ok && capNoLoc.need === 'location' && capNoLoc.why === NOLOC, 'no location: greyed, need location, the server’s words kept');
const capNoData = satCapFrom({ doppler: 1, dopplerWhy: 'NO SAT DATA — not downloaded yet' });
ok(!!capNoData && !capNoData.ok && capNoData.need === undefined, 'no orbit data: no need (nothing the app can give)');
ok(satCapFrom({ doppler: 1, dopplerNeed: 'location' })?.ok === true && satCapFrom({ doppler: 1, dopplerNeed: 'location' })?.need === undefined,
   'a stray dopplerNeed with no reason is ignored (ready)');
ok(satCapFrom({ dopplerWhy: NOLOC, dopplerNeed: 'location' }) === null, 'no doppler: no cap at all');
ok(satCapFrom({ doppler: 1, dopplerWhy: NOLOC, dopplerNeed: 'elsewhere' })?.need === undefined, 'an unknown need is not read');

console.log('§2 the key');
const own = satOwnEngine({ os: 'android', isLocal: true, localHost: undefined, hasNative: true });
ok(own, 'Android Local Hardware (USB / rtl_tcp / SpyServer through this phone) = own engine');
ok(!satOwnEngine({ os: 'android', isLocal: true, localHost: '192.168.1.20', hasNative: true }), 'a VibeServer over the local path is NOT own engine');
ok(!satOwnEngine({ os: 'android', isLocal: false, hasNative: true }), 'a remote server is NOT own engine');
ok(!satOwnEngine({ os: 'ios', isLocal: true, hasNative: true }), 'iOS is not (no orbit-data supply in its engine)');
ok(!satOwnEngine({ os: 'android', isLocal: true, hasNative: false }), 'an app without the native call is not');

let o = satOffer({ cap: capNoLoc, on: false, isVibe: true, ownEngine: true });
ok(o.avail && o.prompt && o.why === undefined, 'own engine, no position: drawn, SELECTABLE (not dimmed), opens on the prompt');
ok(satNeedsPlace(capNoLoc, true) && !satNeedsPlace(capNoLoc, false), 'the prompt only on the own engine');
o = satOffer({ cap: capNoLoc, on: false, isVibe: true, ownEngine: false });
ok(!o.avail && !o.prompt, 'a real server with no location: not drawn (the owner’s to fix — Stuart 10-27 menu rule)');
o = satOffer({ cap: capNoLoc, on: true, isVibe: true, ownEngine: false });
ok(o.avail && !o.prompt, '…unless on, so it can be left');
o = satOffer({ cap: capNoData, on: false, isVibe: true, ownEngine: true });
ok(!o.avail, 'own engine, no orbit data (not a position): the menu rule');
o = satOffer({ cap: { ok: true, why: '' }, on: false, isVibe: true, ownEngine: true });
ok(o.avail && !o.prompt, 'ready: drawn, straight to the timetable');
ok(!satOffer({ cap: null, on: false, isVibe: true, ownEngine: true }).avail, 'no doppler: no key (no dead controls)');
ok(!satOffer({ cap: capNoLoc, on: false, isVibe: false, ownEngine: true }).avail, 'not a VibeServer protocol: no key');
// once the position is given the engine answers ready (test-sat-observer / test-server-sat 4a prove the server half)
ok(satOffer({ cap: satCapFrom({ doppler: 1 }), on: true, isVibe: true, ownEngine: true }).prompt === false, 'position given → the timetable, not the prompt');

console.log('§3 which position');
const gps = { lat: 52.2471, lon: -0.8917 };
const ent = { lat: 51.5, lon: -0.1, label: 'London' };
ok(localPlaceChoose(ent, gps)?.src === 'entered' && localPlaceChoose(ent, gps)?.label === 'London', 'an entered town wins over the phone’s location');
ok(localPlaceChoose(null, gps)?.src === 'gps', 'none entered: the phone’s location');
ok(localPlaceChoose(null, null) === null, 'neither: none (the prompt)');
const c = gridCentre(gps.lat, gps.lon);
ok(latLonToGrid(c.lat, c.lon) === latLonToGrid(gps.lat, gps.lon) && (c.lat !== gps.lat || c.lon !== gps.lon), `snapped to its grid-square centre (${latLonToGrid(gps.lat, gps.lon)} ${c.lat}, ${c.lon})`);
ok(satPlaceLine({ ...ent, src: 'entered' }, 'IO91wm') === 'Position: London · IO91wm (entered)', `entered: "${satPlaceLine({ ...ent, src: 'entered' }, 'IO91wm')}"`);
ok(satPlaceLine({ lat: 1, lon: 1, label: 'IO92nf', src: 'entered' }, 'IO92nf') === 'Position: IO92nf (entered)', 'an entered locator is not said twice');
ok(satPlaceLine({ ...gps, src: 'gps' }, 'IO92nf') === 'Position: this phone’s location · IO92nf', 'the phone’s location says so');
ok(satPlaceLine(null, '') === '', 'none: no line');

console.log('§4 the words');
const all = [SAT_PLACE_TITLE, SAT_PLACE_TEXT, SAT_PLACE_PRIVATE, SAT_PLACE_DENIED].join(' ');
ok(/need your location/i.test(SAT_PLACE_TEXT) && /Doppler/.test(SAT_PLACE_TEXT) && /cannot work/.test(SAT_PLACE_TEXT), 'satellites need your location, Doppler, will not work without it');
ok(/nearest town is enough/.test(SAT_PLACE_TEXT), 'the nearest town is enough');
ok(/never\s+sent to a server or published/.test(SAT_PLACE_PRIVATE), 'says it is never sent or published');
ok(!/owner|setup page|temporary/i.test(all), 'never the owner’s setup page, never "temporary"');
ok(!/\b(color|center|meter)\b/i.test(all), 'UK English');

console.log('§5 nothing published (source guards)');
const lp = read('src/services/localPlace.ts');
ok(!/setLocationJson|publishLocation|setManualServerLocation|lsv_server_location|LOC_KEY\b/.test(lp.replace(/\/\*[\s\S]*?\*\//g, '').replace(/\/\/.*$/gm, '')),
   'localPlace.ts: no setLocationJson / server location / its key');
ok(/LOCAL_PLACE_KEY = 'vibe\.localPlace'/.test(lp), 'its own storage key (not the server location’s)');
ok(/gridCentre\(p\.lat, p\.lon\)/.test(lp) && /setSatObserver\?\.\(c\.lat, c\.lon\)/.test(lp), 'grid-square centre before it reaches the engine');
const kt = read('android/app/src/main/java/com/vibesdr/app/VibeLocalSdrModule.kt');
const ktFn = kt.slice(kt.indexOf('fun setSatObserver('), kt.indexOf('/** Learned station bookmarks'));
ok(ktFn.length > 0 && !/tell\(|VibeServerLink|setLocationJson/.test(ktFn), 'the module: this process’s engine only — the server process is never told');
const shim = read('android/app/src/main/cpp/local_sdr_shim.cpp');
const fnAt = shim.indexOf('void LocalSdrShim::setSatObserver(');
const fn = shim.slice(fnAt, shim.indexOf('\n}\n', fnAt));
ok(fnAt > 0 && !/g_locJson|setReceiverPosition|setBandRegion|g_rxInUs|setLocationJson/.test(fn) && /g_satObs\.device\(/.test(fn),
   'the shim: setSatObserver touches the satellite engine only (no /location, DAB position, ITU region)');
const scr = read('src/screens/SDRScreen.tsx');
ok(!/setLocationJson/.test(scr.slice(scr.indexOf('const applyLocalPlace'), scr.indexOf('const satPlaceClear'))), 'the screen’s position handlers never publish');
ok(/if \(!satOwnHere\) return;\s+\/\/ ★ loopback only/.test(scr), 'the cap re-read is loopback only (own engine)');

console.log('§6 MY LOCATION on the server list');
const nh = { lat: 52.2396, lon: -0.8958, label: 'Northampton' };   // IO92nf
const phone = { lat: 53.48, lon: -2.24 };                           // Manchester
ok(directoryPlace(nh, phone)?.src === 'entered' && directoryPlace(nh, phone)?.label === 'Northampton', 'entered beats the phone’s location');
ok(directoryPlace(null, phone)?.src === 'gps' && directoryPlace(null, phone)?.lat === phone.lat, 'none entered: the phone’s location (where allowed)');
ok(directoryPlace(null, null) === null, 'neither: none (today’s list with no location)');
ok(directoryPlace({ lat: NaN, lon: 1 }, phone)?.src === 'gps', 'a broken stored value does not win');
ok(myPlaceLine({ ...nh, src: 'entered' }) === 'Northampton IO92 (entered)', `entered: "${myPlaceLine({ ...nh, src: 'entered' })}"`);
ok(myPlaceLine({ lat: 52.3, lon: -0.9, label: 'IO92nh', src: 'entered' }) === 'IO92nh (entered)', 'an entered locator is not said twice');
ok(myPlaceLine({ lat: 52.3, lon: -0.9, src: 'entered' }) === 'IO92 (entered)', 'an entered place with no name: its square');
ok(myPlaceLine({ ...phone, src: 'gps' }) === 'This phone’s location', 'the phone’s location says so');
ok(/^Not set/.test(myPlaceLine(null)), 'none: not set');
ok(/server distances/.test(MY_PLACE_HELP) && /satellite passes/.test(MY_PLACE_HELP) && /spots and maps in Local Hardware/.test(MY_PLACE_HELP),
   'help: server distances, satellite passes, spots and maps in Local Hardware');
ok(/stays on this phone/.test(MY_PLACE_HELP) && /never sent to a server or published/.test(MY_PLACE_HELP) && /nearest town is enough/.test(MY_PLACE_HELP),
   'help: stays on this phone, never sent or published, the nearest town is enough');
ok(MY_PLACE_TITLE === 'MY LOCATION', 'the row is called MY LOCATION');
ok(/Apps › VibeSDR/.test(myPlaceDenied('android')) && !/Android|Apps ›/.test(myPlaceDenied('ios')), 'denied: the Android path on Android, never named on iOS');
ok(!/\b(color|center|meter)\b/i.test(MY_PLACE_HELP + myPlaceDenied('ios') + myPlaceDenied('android')), 'UK English');

type Row = { name: string; latitude: number | null; longitude: number | null; distance: number | null };
const rows: Row[] = [
  { name: 'Edinburgh', latitude: 55.95, longitude: -3.19, distance: null },
  { name: 'London',    latitude: 51.51, longitude: -0.13, distance: null },
  { name: 'Nowhere',   latitude: null,  longitude: null,  distance: null },
  { name: 'Manchester', latitude: 53.48, longitude: -2.24, distance: null },
];
let r = relocate(rows, nh);
ok(r.map(x => x.name).join(',') === 'London,Manchester,Edinburgh,Nowhere', `entered Northampton: nearest first (${r.map(x => x.name).join(',')})`);
ok(Math.abs((r[0].distance ?? 0) - haversineKm(nh, { lat: 51.51, lon: -0.13 })) < 1e-9 && r[3].distance === null, 'distances from the place; a server with no position has none');
r = relocate(r, phone);
ok(r[0].name === 'Manchester' && (r[0].distance ?? 99) < 1, `changed to the phone (Manchester): re-ordered at once (${r.map(x => x.name).join(',')})`);
const before = r.map(x => x.name).join(',');
r = relocate(r, null);
ok(r.every(x => x.distance === null) && r.map(x => x.name).join(',') === before, 'cleared with no phone location: no distances, order left as it is (no NEAR)');
ok(rows[0].distance === null, 'the input list is not changed in place');
const meta = { a: { dist: 5, snr: 10, lat: 51.51, lon: -0.13 }, b: { dist: 7, snr: null } };
const m1 = relocateMeta(meta, nh);
ok(Math.abs((m1.a.dist ?? 0) - haversineKm(nh, { lat: 51.51, lon: -0.13 })) < 1e-9 && m1.a.snr === 10, 'favourites’ km follow the place (snr kept)');
const m0 = relocateMeta(meta, null);
ok(m0.a.dist === null && m0.b.dist === null, 'no place: favourites have no km');

console.log('§7 MY LOCATION never published (source guards)');
const strip = (t: string) => t.replace(/\/\*[\s\S]*?\*\//g, '').replace(/\/\/.*$/gm, '');
const mp = read('src/services/myPlace.ts');
ok(!/setLocationJson|publishLocation|setManualServerLocation|lsv_server_location|LOC_KEY\b|fetch\(|NativeModules/.test(strip(mp)),
   'myPlace.ts: pure — no server location, no publish, no network, no native');
const pk = read('src/screens/InstancePickerScreen.tsx');
ok(!/publishLocation|setLocationJson|setManualServerLocation|LOC_KEY\b|lsv_server_location/.test(strip(pk)),
   'the server list never touches the server-owner’s location');
const apStart = pk.indexOf('const applyPlace = useCallback');
const apEnd = pk.indexOf('const placeClear = useCallback');
const ap = pk.slice(apStart, pk.indexOf('}, [closePlace]);', apEnd));
ok(apStart > 0 && apEnd > apStart && /setEnteredPlace/.test(ap) && /resolveLocation/.test(ap) && !/fetchDirectory|setLocationJson|publish/i.test(strip(ap)),
   'MY LOCATION’s handlers: the stored place (setEnteredPlace) + resolveLocation only — no directory re-fetch, no publish');
ok(/applyPlaceRef\.current\(directoryPlace\(entered, gps\)\)/.test(pk) && /const gps = entered \? null : await getUserLocation\(\)/.test(pk),
   'launch: an entered place wins and the phone is then not asked');
ok(/onEnteredPlaceChange\(/.test(pk), 'the list hears a change made in the SATELLITE box / the map (no restart)');
ok(/tellPlace\(v\)/.test(lp) && /tellPlace\(null\)/.test(lp), 'localPlace.ts tells listeners on set and on CLEAR');
const scr2 = strip(read('src/screens/SDRScreen.tsx'));
ok(/const entered = await getEnteredPlace\(\);/.test(scr2), 'Local Hardware reads the same stored place (spots and maps too, not only satellites)');
ok(/if \(isLocal\) setEnteredPlace\(/.test(scr2), 'the spots map’s city picker saves to the same place in Local Hardware');
const dirs = strip(read('src/services/directories.ts')) + strip(read('src/services/instancesApi.ts')) + strip(read('src/services/fmdxDirectory.ts'));
ok(!/[?&](lat|lon|latitude|longitude)=\$\{/.test(dirs) && !/searchParams\.(set|append)\(['"](lat|lon)/.test(dirs),
   'no directory request carries the listener’s lat/lon (distances are a haversine on the phone)');

console.log('§8 VibeServer Simple: the listener gives the position (b101)');
const SIMPLE_WHY = 'No location yet — satellites need yours to calculate Doppler: open SATELLITE and give your grid square';
const capSimple = satCapFrom({ doppler: 1, dopplerWhy: SIMPLE_WHY, dopplerNeed: 'location', dopplerPlace: 'client' });
ok(!!capSimple && !capSimple.ok && capSimple.need === 'location' && capSimple.place === 'client', 'the cap: need location, place client');
const capPlaced = satCapFrom({ doppler: 1, dopplerPlace: 'client' });
ok(!!capPlaced && capPlaced.ok && capPlaced.place === 'client' && capPlaced.need === undefined, 'placed: ready, still place client (it can be changed)');
ok(satCapFrom({ doppler: 1, dopplerWhy: NOLOC, dopplerNeed: 'location', dopplerPlace: 'owner' })?.place === undefined, 'an unknown place is not read');
ok(satPlaceTo(capSimple, false) === 'server' && satPlaceTo(capSimple, true) === 'engine' && satPlaceTo(capNoLoc, false) === null && satPlaceTo(null, false) === null,
   'where it goes: the server (Simple, remote), this phone (own engine), nowhere (a real server with no location)');
o = satOffer({ cap: capSimple, on: false, isVibe: true, ownEngine: false });
ok(o.avail && o.prompt && o.why === undefined, 'Simple, remote, no position: drawn, SELECTABLE, opens on the prompt');
ok(satNeedsPlace(capSimple, false) && !satNeedsPlace(capPlaced, false), 'the prompt only while the server has none');
ok(!satOffer({ cap: capNoLoc, on: false, isVibe: true, ownEngine: false }).avail, 'a real server with no location is still not drawn (the owner’s to fix)');
const sq = satSquare(52.2396, -0.8958);
ok(!!sq && sq.grid === 'IO92' && sq.lat === 52.5 && sq.lon === -1, `a precise position → IO92's centre (${JSON.stringify(sq)})`);
ok(satSquare(0, 0) === null && satSquare(NaN, 1) === null && satSquare(91, 0) === null, '0,0 / NaN / out of range: none');
ok(satLocatorSquare('io92nf')?.grid === 'IO92' && satLocatorSquare(' IO92 ')?.lat === 52.5 && satLocatorSquare('IO9') === null && satLocatorSquare('Northampton') === null,
   'a typed locator (4 or 6, any case) → its square; anything else none');
const pm = satPlaceMsg({ lat: 52.2396, lon: -0.8958 }) as Record<string, unknown>;
ok(pm.type === 'sat' && pm.op === 'place' && pm.lat === 52.5 && pm.lon === -1 && Object.keys(pm).length === 4, `the message carries the square's centre only: ${JSON.stringify(pm)}`);
ok(JSON.stringify(satPlaceMsg(null)) === '{"type":"sat","op":"place","clear":1}', 'CLEAR');
const rp = parseSatPlaceReply({ type: 'sat', op: 'place', state: 'placed', grid: 'IO92', doppler: 1, dopplerPlace: 'client' });
ok(!!rp && rp.state === 'placed' && rp.grid === 'IO92' && rp.cap?.ok === true && rp.cap.place === 'client', 'the answer: placed, its square, the new capability');
const rf = parseSatPlaceReply({ type: 'sat', op: 'place', state: 'OFF', why: 'Only a VibeServer Simple…' });
ok(!!rf && rf.state === 'OFF' && /Simple/.test(rf.why || '') && rf.cap === null, 'a refusal: OFF with why');
ok(parseSatPlaceReply({ type: 'sat', state: 'OFF', why: 'x' }) === null, 'the lock\'s OFF is not a place answer');
ok(satPlaceStoreKey('192.168.1.20:8073') === 'vibe.satPlace.192.168.1.20:8073', 'the square is kept per server');
ok(/need your location to calculate Doppler/.test(SAT_PLACE_SERVER_TEXT) && /Nearest town \/ grid square is enough/.test(SAT_PLACE_SERVER_TEXT), 'the app’s words');
ok(/grid square is enough/.test(SAT_PLACE_WEB_TEXT) && /grid square/.test(SAT_PLACE_SERVER_PRIVATE) && /never published/.test(SAT_PLACE_SERVER_PRIVATE)
   && !/never\s+sent to a server/.test(SAT_PLACE_SERVER_PRIVATE), 'the page’s words; the privacy line says it goes to this server (not "never sent")');
ok(!/\b(color|center|meter)\b/i.test(SAT_PLACE_SERVER_TEXT + SAT_PLACE_SERVER_PRIVATE + SAT_PLACE_WEB_TEXT), 'UK English');
const web = read('web/client/src/main.ts'), webSat = read('web/client/src/satellites.ts'), webSpec = read('web/client/src/spectrum.ts');
ok(/satCap:\s+\(\) => satMenuCap\(\)/.test(web) && /add\('sat', 'SATELLITE', [^\n]*satMenuCap\(\)/.test(web), 'web: BOTH SATELLITE keys (the mode menu and the decoder panel) use the selectable cap');
ok(/satPlaceAuto\(\)/.test(web) && /localStorage\.setItem\(satPlaceStoreKey\(location\.host\)/.test(web), 'web: the square kept per server and sent again when the server has none');
ok(/isSecureContext/.test(webSat) && /navigator\.geolocation/.test(webSat) && /hidden = !satGeoUsable\(\)/.test(webSat), 'web: USE THIS DEVICE’S LOCATION only in a secure context (no dead control on http)');
ok(/parseSatPlaceReply\(msg\)/.test(webSpec) && /parseSatPlaceReply\(msg\)/.test(read('src/services/VibeServerClient.ts')), 'web + app: the answer is read before the lock\'s OFF');
const scr3 = read('src/screens/SDRScreen.tsx');
ok(/satPlaceTo\(satCap, satOwnHere\) === 'server'/.test(scr3) && /satPlace\?\.\(p\)/.test(scr3) && /server: !satOwnHere/.test(scr3), 'app: a Simple session prompts and sends over the socket');
ok(/phoneLocationIfAllowed\(\)/.test(scr3.slice(scr3.indexOf('satPlaceServerRef.current = satPlaceTo'))), 'app: an automatic send never prompts for the permission');

(async () => {
console.log('§9 orbit data from this device (b101)');
ok(SAT_DATA_URL === 'https://vibeserver.vibesdr.net/api/sats' && !/celestrak/i.test(SAT_DATA_URL), 'vibesdr.net’s mirror — never CelesTrak');
ok(satCapFrom({ doppler: 1, dopplerWhy: 'NO SAT DATA — x', dopplerData: 'client' })?.data === 'client', 'the cap carries dopplerData');
const { parseSatList } = await import('../src/services/satellites');
ok(parseSatList({ type: 'sat_list', time: 'ok', located: true, sats: [], dataFrom: 'client' })?.dataFrom === 'client', 'sat_list carries dataFrom');
const SATS = JSON.stringify({ satellites: [], orbits: { amateur: { fetched: new Date().toISOString() } } });
const calls: Array<{ url: string; init?: any }> = [];
const fake = (answers: Array<{ status: number; body: string }>) => (async (url: any, init?: any) => {
  calls.push({ url: String(url), init });
  const a = answers.shift() ?? { status: 599, body: '' };
  return { status: a.status, text: async () => a.body, json: async () => JSON.parse(a.body) } as any;
}) as typeof fetch;
calls.length = 0;
let g = await satDataGive('http://192.168.1.20:8073/', fake([{ status: 200, body: SATS }, { status: 200, body: '{"ok":true,"satellites":16}' }]));
ok(g.ok && calls.length === 2 && calls[0].url === SAT_DATA_URL && calls[1].url === 'http://192.168.1.20:8073/vibeserver/sat-data'
   && calls[1].init?.method === 'POST' && calls[1].init?.body === SATS, 'fetched once, POSTed unchanged to the server');
calls.length = 0;
g = await satDataGive('http://h:1', fake([{ status: 503, body: '' }]));
ok(!g.ok && calls.length === 1 && /HTTP 503/.test(g.why), `a refusal from the mirror: ONE request, no retry, the reason (${g.why})`);
calls.length = 0;
g = await satDataGive('http://h:1', fake([{ status: 200, body: '{"satellites":' + ' '.repeat(SAT_DATA_MAX_BYTES) + '}' }]));
ok(!g.ok && calls.length === 1, 'an oversized answer is not handed over');
calls.length = 0;
g = await satDataGive('http://h:1', fake([{ status: 200, body: '<html>captive portal</html>' }]));
ok(!g.ok && calls.length === 1, 'a captive portal’s page is not handed over');
calls.length = 0;
g = await satDataGive('http://h:1', fake([{ status: 200, body: SATS }, { status: 409, body: '{"ok":false,"why":"This server already has fresh satellite data of its own"}' }]));
ok(!g.ok && /fresh satellite data of its own/.test(g.why), 'the server’s refusal in its words');
ok(/satDataFromHere\(\)/.test(read('web/client/src/main.ts')) && /satGiveDone = true/.test(read('web/client/src/main.ts')), 'web: once per connection, on dataFrom');
ok(/satGiveDoneRef\.current = true/.test(read('src/screens/SDRScreen.tsx')), 'app: once per session, on dataFrom');
console.log(`\n${pass} passed, ${fail} failed`);
process.exit(fail ? 1 : 0);
})();
