/* test_landing_links.ts — ★★ V12 beta98 MAPS AND GALLERY ON THE LANDING SCREEN AND THE DIRECTORY (src/utils/landingLinks.ts, the
 * clients' half of android/app/src/main/cpp/vibe_landing_viewers.h). Every combination of the owner's two dropdowns × the
 * gallery public or not × something to show or not:
 *   · Off → nothing anywhere; Maps only → the map, never the gallery; Maps and gallery → both, the gallery only when public;
 *   · the directory flags only for "Landing screen and VibeSDR.net directory", and never more than the landing shows;
 *   · the landing's gate: false = hidden, absent (an older server) = the offer alone, true = the offer;
 *   · the stored words: unknown = the defaults (maps+gallery, landing), as the server normalises them;
 *   · the note beside the setting and the summary; the ?open= deep link;
 *   · the wiring: web main.ts, the app's chooser, the door parser, the Setup page, the app's Server mode screen.
 * Silent, no network. */
import fs from 'node:fs';
import {
  landingShown, landingButtonOn, directoryLinksOf, landingFlagsOf, landingOpenOf, landingLinksNote, landingLinksSummary, normLandingLinks, normLandingWhere,
  LANDING_LINKS_OPTIONS, LANDING_WHERE_OPTIONS, type LandingLinks, type LandingLinksWhere,
} from '../src/utils/landingLinks';

let pass = 0, fail = 0;
const ok = (c: boolean, what: string) => { c ? pass++ : fail++; console.log(`   ${c ? 'ok  ' : 'FAIL'} ${what}`); };
const read = (p: string) => fs.readFileSync(new URL(`../${p}`, import.meta.url), 'utf8');

console.log('── every combination (what × where × gallery public × gallery has × map has) ──');
const whats: LandingLinks[] = ['off', 'maps', 'maps+gallery'];
const wheres: LandingLinksWhere[] = ['landing', 'landing+directory'];
let combos = 0, bad: string[] = [];
for (const w of whats) for (const wh of wheres) for (const pub of [true, false]) for (const gh of [true, false]) for (const mh of [true, false]) {
  combos++;
  const s = landingShown(w, wh, pub, gh, mh);
  const expMaps = w !== 'off' && mh;
  const expGal = w === 'maps+gallery' && pub && gh;
  const dir = wh === 'landing+directory';
  const exp = { landingMaps: expMaps, landingGallery: expGal, dirMaps: dir && expMaps, dirGallery: dir && expGal };
  if (JSON.stringify(s) !== JSON.stringify(exp)) bad.push(`${w}/${wh}/pub=${pub}/gal=${gh}/map=${mh} → ${JSON.stringify(s)}`);
}
ok(combos === 48 && !bad.length, `48 combinations follow the rule${bad.length ? ': ' + bad.join('; ') : ''}`);
{
  const off = landingShown('off', 'landing+directory', true, true, true);
  ok(!off.landingMaps && !off.landingGallery && !off.dirMaps && !off.dirGallery, 'Off: nothing on the landing, nothing in the directory (whatever Where? says)');
  const mo = landingShown('maps', 'landing', true, true, true);
  ok(mo.landingMaps && !mo.landingGallery && !mo.dirMaps && !mo.dirGallery, 'Maps only, landing only: the map on the landing, no directory links');
  const mod = landingShown('maps', 'landing+directory', true, true, true);
  ok(mod.landingMaps && !mod.landingGallery && mod.dirMaps && !mod.dirGallery, 'Maps only + directory: MAPS in the directory, never GALLERY');
  const mg = landingShown('maps+gallery', 'landing', true, true, true);
  ok(mg.landingMaps && mg.landingGallery && !mg.dirMaps && !mg.dirGallery, 'Maps and gallery, landing only: both buttons, no directory links');
  const mgd = landingShown('maps+gallery', 'landing+directory', true, true, true);
  ok(mgd.landingMaps && mgd.landingGallery && mgd.dirMaps && mgd.dirGallery, 'Maps and gallery + directory: both, both places');
  const priv = landingShown('maps+gallery', 'landing+directory', false, true, true);
  ok(priv.landingMaps && !priv.landingGallery && priv.dirMaps && !priv.dirGallery, 'Maps and gallery with a PRIVATE gallery: the maps only, in both places');
  const empty = landingShown('maps+gallery', 'landing+directory', true, false, false);
  ok(!empty.landingMaps && !empty.landingGallery && !empty.dirMaps && !empty.dirGallery, 'nothing to show: no button and no directory link (never an empty viewer)');
}

console.log('── PINs (Stuart 11-28: a whole-server PIN blocks everything; a radio PIN only its radio) ──');
{
  const sp = landingShown('maps+gallery', 'landing+directory', true, true, true, true);
  ok(!sp.dirMaps && !sp.dirGallery, 'a WHOLE-SERVER PIN: no directory links');
  ok(sp.landingMaps && sp.landingGallery, '…while landingMaps / landingGallery still say what there is (for a page that has the PIN; the landing hides its keys)');
  const none = landingShown('maps+gallery', 'landing+directory', true, true, true, false);
  ok(none.dirMaps && none.dirGallery, 'no server PIN: the links as the owner chose');
  ok(JSON.stringify(directoryLinksOf({ dirMaps: true, dirGallery: true })) === '{"maps":true,"gallery":true}', 'directory row: both');
  ok(JSON.stringify(directoryLinksOf({ dirMaps: false, dirGallery: false })) === '{"maps":false,"gallery":false}', 'a whole-server PIN: the server says false, no links');
  ok(JSON.stringify(directoryLinksOf({ dirMaps: true, dirGallery: true, needsPin: true, pin: true } as any)) === '{"maps":true,"gallery":true}',
     'a one-radio server whose RADIO has a PIN (listing pin true): the server\'s true stands — the viewers take no radio');
  ok((({ maps, gallery, pin }) => maps === true && gallery === true && pin === false)(landingFlagsOf({ landingMaps: true, landingGallery: true, landingPin: false })), 'landingPin read (the whole server\'s PIN)');
  ok(JSON.stringify(directoryLinksOf({ dirMaps: true })) === '{"maps":true,"gallery":false}', 'maps only');
  ok(JSON.stringify(directoryLinksOf({ dirMaps: 'true', dirGallery: 1 })) === '{"maps":false,"gallery":false}' && JSON.stringify(directoryLinksOf({})) === '{"maps":false,"gallery":false}',
     'an older server / non-booleans: none');
}

console.log('── the landing gate ──');
ok(landingButtonOn(undefined, true) && !landingButtonOn(undefined, false), 'an older server (no flag): the offer alone, as before');
ok(!landingButtonOn(false, true), 'the owner said no (false): hidden even with something to show');
ok(landingButtonOn(true, true) && !landingButtonOn(true, false), 'allowed (true): the offer decides');
ok(JSON.stringify(landingFlagsOf({ landingMaps: true, landingGallery: false })) === '{"maps":true,"gallery":false}', 'the flags read from vibeserver.json');
ok(JSON.stringify(landingFlagsOf({ landingMaps: 'yes', landingGallery: 1 })) === '{}' && JSON.stringify(landingFlagsOf(null)) === '{}', 'non-booleans and nothing: absent');

console.log('── the stored words ──');
ok(normLandingLinks('off') === 'off' && normLandingLinks('maps') === 'maps' && normLandingLinks('maps+gallery') === 'maps+gallery', 'the three words kept');
ok(normLandingLinks(undefined) === 'maps+gallery' && normLandingLinks('both') === 'maps+gallery', 'absent / unknown = Maps and gallery (today)');
ok(normLandingWhere('landing+directory') === 'landing+directory' && normLandingWhere(undefined) === 'landing' && normLandingWhere('dir') === 'landing', 'Where?: absent / unknown = landing only');
ok(LANDING_LINKS_OPTIONS.map((o) => o[1]).join('|') === 'Off|Maps only|Maps and gallery', 'the dropdown words (Stuart)');
ok(LANDING_WHERE_OPTIONS.map((o) => o[1]).join('|') === 'Landing screen only|Landing screen and VibeSDR.net directory', 'the Where? words (Stuart)');

console.log('── the note and the summary ──');
ok(/only the maps are shown/.test(landingLinksNote('maps+gallery', false)), 'Maps and gallery + a private gallery: the note says only the maps are shown');
ok(landingLinksNote('maps+gallery', true) === '' && landingLinksNote('maps', false) === '' && landingLinksNote('off', false) === '', 'no note otherwise');
ok(landingLinksSummary('off', 'landing+directory', true) === 'not on the landing screen', 'summary: Off (b100: the end of the Maps and gallery line)');
ok(landingLinksSummary('maps+gallery', 'landing+directory', true) === 'maps and gallery on the landing screen and directory', 'summary: both, both places');
ok(landingLinksSummary('maps+gallery', 'landing', false) === 'maps on the landing screen', 'summary: a private gallery says maps');

console.log('── the deep link (the directory\'s MAPS / GALLERY) ──');
ok(landingOpenOf('?open=map') === 'map' && landingOpenOf('?x=1&open=gallery') === 'gallery', '?open=map / ?open=gallery');
ok(landingOpenOf('?open=admin') === '' && landingOpenOf('') === '', 'anything else: nothing opens');

console.log('── the server\'s rule says the same (vibe_landing_viewers.h) ──');
{
  const h = read('android/app/src/main/cpp/vibe_landing_viewers.h');
  ok(/s\.landingMaps = o\.what != What::Off && mapsHas;/.test(h), 'C++: the map wherever it is not Off and there is something');
  ok(/s\.landingGallery = o\.what == What::MapsGallery && galleryPublic && galleryHas;/.test(h), 'C++: the gallery only for Maps and gallery, public, with something in it');
  ok(/s\.dirMaps = o\.directory && !serverPin && s\.landingMaps;/.test(h) && /s\.dirGallery = o\.directory && !serverPin && s\.landingGallery;/.test(h), 'C++: the directory only for landing+directory, never behind a server PIN, never more than the landing');
  ok(/if \(s == "off"\) return What::Off;/.test(h) && /if \(s == "maps"\) return What::Maps;/.test(h) && /return What::MapsGallery;/.test(h), 'C++: the same words, the same default');
  ok(/return s == "landing\+directory";/.test(h), 'C++: Where? the same');
}

console.log('── the wiring ──');
{
  const m = read('web/client/src/main.ts');
  ok(/b\.hidden = !landingButtonOn\(landingFlags\.maps, !!o\?\.show\)/.test(m), 'web: AIR & SEA MAP gated by landingMaps');
  ok(/b\.hidden = !landingButtonOn\(landingFlags\.gallery, !!o\?\.show\)/.test(m), 'web: GALLERY gated by landingGallery');
  ok(/if \(as\) \{ as\.hidden = true;/.test(m) && /if \(gb\) \{ gb\.hidden = true;/.test(m), 'web: behind a whole-server PIN, no keys at all');
  ok(/serverPin = !g_vsSecret\.empty\(\)/.test(read('android/app/src/main/cpp/local_sdr_shim.cpp')), 'server: the whole-server PIN (g_vsSecret, not the radio\'s) turns the directory flags off');
  ok(/landingOpenFromLink\(true\)/.test(m) && /landingOpenFromLink\(false\)/.test(m), 'web: the ?open= link handled on both paths');
  const a = read('src/screens/SDRScreen.tsx');
  ok(/setAsOffer\(landingButtonOn\(door\?\.landingMaps, o\.show\)/.test(a) && /setGalOffer\(landingButtonOn\(door\?\.landingGallery, o\.show\)/.test(a), 'app: the chooser\'s AIR & SEA MAP and GALLERY gated by the door\'s flags');
  const d = read('src/services/vibeserverRadios.ts');
  ok(/typeof j\.landingMaps === 'boolean'/.test(d) && /typeof j\.landingGallery === 'boolean'/.test(d), 'app: the door parser keeps the two flags (booleans only)');
  const sp = read('android/app/src/main/cpp/vibe_setup_page.h');
  ok(/id="landingLinks"/.test(sp) && /id="landingLinksWhere"/.test(sp) && /id="landingLinksWhereRow"/.test(sp) && /id="landingLinksNote"/.test(sp), 'Setup page: the two dropdowns, the Where? row and the note');
  ok(/Show maps and gallery on the landing screen and directory\?/.test(sp), 'Setup page: Stuart\'s question');
  const sm = read('src/screens/ServerModeScreen.tsx');
  ok(/secBody_landingLinks/.test(sm) && /landingLinks !== 'off'/.test(sm), 'app Server mode: the card, Where? only when not Off');
  ok(/landingLinks: live\.current\.landingLinks, landingLinksWhere: live\.current\.landingLinksWhere/.test(sm), 'app Server mode: both carried to the engine');
  const pk = read('src/screens/InstancePickerScreen.tsx');
  ok(/const dl = directoryLinksOf\(inst\);/.test(pk) && /openAirSeaScreen\(navigation, \{ baseUrl: inst\.url/.test(pk) && /setDirGallery\(\{ base: inst\.url/.test(pk),
     'app directory list: MAPS opens the AIR & SEA screen, GALLERY the gallery, from the row\'s flags');
  ok(/<GalleryOverlay visible=\{!!dirGallery\}/.test(pk) && /onNodesMap=\{null\} onNavtexMap=\{null\} onShipMap=\{null\} onDigiMap=\{null\}/.test(pk), 'app directory list: the gallery with no MAP keys (no radio)');
  const dd = read('src/services/directories.ts');
  ok(/s\.dirMaps === true \? \{ dirMaps: true \}/.test(dd) && /s\.dirGallery === true \? \{ dirGallery: true \}/.test(dd), 'app directory parse: strict booleans');
  const boot = read('android/app/src/main/java/com/vibesdr/app/VibeServerBoot.kt');
  ok(/VibeLocalSDR\.setLandingLinks\(cfg\.s\("landingLinks"\)/.test(boot), 'Android: VibeServerBoot applies them');
  const tun = read('android/app/src/main/java/com/vibesdr/app/VibeTunnel.kt');
  ok(/out\.put\("dirMaps"/.test(tun) && /out\.put\("dirGallery"/.test(tun), 'Android: the listing carries dirMaps / dirGallery');
  const dc = read('vibeserver/directory.cpp');
  ok(/,\\"dirMaps\\":/.test(dc) && /,\\"dirGallery\\":/.test(dc), 'Linux: the listing carries dirMaps / dirGallery');
  const sh = read('android/app/src/main/cpp/local_sdr_shim.cpp');
  ok((sh.match(/vsLandingLinksJson\(\)/g) || []).length >= 3, 'the server publishes them in vibeserver.json AND hwinfo');
  ok(/j \+= LocalSdrShim::landingLinksJson\(\);/.test(read('vibeserver/main.cpp')), 'the front door\'s /vibeserver/radios carries them');
}

console.log(`\n${pass} passed, ${fail} failed`);
process.exit(fail ? 1 : 0);
