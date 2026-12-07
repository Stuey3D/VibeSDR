// test-setup-order.mjs — b96-bgsplit: STUART'S ORDER of the Setup page's cards (11-26), the server tab and every radio tab.
// The page lays the cards out in DOM order at every width (no CSS `order`, no grid areas — checked here), so the DOM order IS
// the desktop and the phone order. And no script moves a listed card at run time (the locked layout used to pull "Where new
// listeners start" up beside the range). Silent, no browser.   node --max-old-space-size=256 scripts/test-setup-order.mjs
import fs from 'node:fs';
const src = fs.readFileSync(new URL('../android/app/src/main/cpp/vibe_setup_page.h', import.meta.url), 'utf8');
let pass = 0, fail = 0;
const ok = (c, w) => { console.log(`   ${c ? 'ok  ' : 'FAIL'} ${w}`); c ? pass++ : fail++; };
const strip = (s) => s.replace(/<!--[\s\S]*?-->/g, '');
const pane = (id, next) => { const a = src.indexOf(`<div id="${id}">`), b = next ? src.indexOf(`<div id="${next}">`) : src.indexOf('<div id="serialModal"'); return strip(src.slice(a, b)); };
const heads = (html) => [...html.matchAll(/<h2(?: [^>]*)?>([\s\S]*?)<\/h2>/g)].map((m) => m[1].replace(/<[^>]+>/g, '').replace(/&rsquo;/g, "'").replace(/&amp;/g, '&').trim());
const inOrder = (got, want) => { let i = 0; for (const h of got) if (h === want[i]) i++; return i === want.length; };

const radio = heads(pane('radioPane'));
// ★★★ b100 (Stuart 11-30) ONE FLOW: "Hardware/SDR Display settings · Decoders/Background work · Listener settings … sample rate,
//    frame rate, spectrum sharpness, gain, allowed/blocked bands, allowed/blocked modes, background decoding, I want my
//    listeners to land on a map for instance, then they have 30 mins etc"
const wantRadio = ['SDR display name', 'Operating mode', 'Range', 'Listeners', 'Antenna', "This radio's hardware", 'Radio',
  'Gain limits', 'Impulse noise blanker', 'Broadcast FM defaults', 'Where listeners may tune', 'Modes and decoders', 'Raw IQ', 'Background decoding',
  'Where new listeners land', 'PIN, time limit and VFO A/B'];
ok(inOrder(radio, wantRadio), `radio tab: ${radio.join(' · ')}`);
const pos = (h) => radio.indexOf(h);
ok(pos('Where new listeners land') === pos('Background decoding') + 1 && pos('PIN, time limit and VFO A/B') === radio.length - 1,
   'b100: background decoding, then where new listeners land, then the listener options card, last');
const server = heads(pane('serverPane', 'radioPane'));
// ★★★ beta98 b98-setup-groups: location moved out of networking into its own group, after it (Stuart 11-28)
// ★★★ b100 (Stuart 11-30) "Decoders at once" (+ the CPU priority) up with the benchmark and the processor; ONE card "Maps and
//    gallery" (the gallery's storage first, then the air & sea map viewers and the landing screen); no DECODERS group
// ★★★ b100 (Stuart 11-30) "Performance · Networking · sharing · and finally the landing screen message"; "Server name and admin
//    password always at the top" (the page has no admin password card: it is chosen at first setup)
//    ★ later: "Setup admin password, now do you want to show the client or restrict it to app only, then the performance
//      including compressed audio etc" — the phone's Web client card after the name, Audio in PERFORMANCE
const wantServer = ['Server name', 'Web client', 'Radio order', 'Start with Windows',
  'What this box can carry', 'Processor', 'Decoders at once', 'Background decoding priority', 'Frame rate', 'Audio',
  'Wi-Fi', 'Local Network', 'Network port', 'Connections', 'Advertise on VibeSDR.net', 'SSH',
  'Where this receiver is', 'Maps and gallery', 'VibeSDR community map', 'Aircraft feeds from other receivers', 'Share ADS-B with flight trackers', 'PSK Reporter',
  'Shortwave schedule', 'Message on the landing screen'];
ok(inOrder(server, wantServer), `server tab: ${server.join(' · ')}`);
// the moves
const rp = pane('radioPane');
const cardOf = (id) => { const a = rp.indexOf(`id="${id}"`); const c = rp.lastIndexOf('<div class="card', a); return rp.slice(c, c + 200).match(/id="([^"]+)"/)?.[1] || rp.slice(c, rp.indexOf('</h2>', c)); };
ok(rp.indexOf('id="radioUseWrap"') > rp.indexOf('id="usageCard"') && rp.indexOf('id="radioUseWrap"') < rp.indexOf('id="lockedOnly"'), 'Radio use (single mode) sits in Operating mode');
ok(/id="modeSingleUse"/.test(rp) && /Single use/.test(rp), 'the third tile: Single use');
ok(rp.indexOf('id="rawIqRow"') > rp.indexOf('id="rawIqCard"') && rp.indexOf('id="rawIqRow"') < rp.indexOf('id="startCard"'), 'Raw IQ is its own card');
for (const id of ['hwBg', 'hwSatPass', 'hwDx', 'bgModeList', 'bgKindManual'])
  ok(rp.indexOf(`id="${id}"`) > rp.indexOf('id="bgCard"') && rp.indexOf(`id="${id}"`) < rp.indexOf('id="radioPinCard"'), `${id} inside Background decoding`);
ok(!/id="mapKeep"/.test(rp), 'no keep-running tick under the landing any more (it is the background choice)');
ok(/id="landKindPlain"/.test(rp) && /id="landKindDab"/.test(rp) && /id="landKindMap"/.test(rp), 'the landing: frequency / DAB station / map');
// layout rules
ok(!/[;{\s]order\s*:\s*-?\d/.test(src.replace(/<!--[\s\S]*?-->/g, '').replace(/\/\*[\s\S]*?\*\//g, '').replace(/\/\/[^\n]*/g, '')), 'no CSS order: phone width keeps the DOM order');
ok(!/insertBefore\(start, range\.nextSibling\)/.test(src), 'a locked radio no longer moves the landing card');

// ── ★★★ beta98 b98-setup-groups THE GROUPS (Stuart 11-28, the Pi 500: "needs options grouping such as reverse proxy, mDNS,
//    advertise on vibesdr — these go under networking"). Every card of both panes sits under exactly one group heading; the
//    groups are in order; each holds its cards; the names match the app's SERVER_GROUPS / RADIO_GROUPS (same order). ──
const unent = (t) => t.replace(/<[^>]+>/g, '').replace(/&rsquo;/g, "'").replace(/&amp;/g, '&').trim();
/** The pane's direct `.setGrp` children: [{ id, title, cards:[h2…] }], plus any card title (h2) found OUTSIDE a group. */
function groupsOf(html) {
  const out = [], loose = [];
  let depth = 0, grp = null, grpDepth = -1;
  const stack = [];   // ★ one title per card: its FIRST h2 (the Wi-Fi card's inner "own hotspot" / "Finish" headings are not cards)
  const re = /<(\/?)(div|section|details)\b([^>]*)>|<h2(?: [^>]*)?>([\s\S]*?)<\/h2>|<h3 class="grpHead">([\s\S]*?)<\/h3>/g;
  for (let m; (m = re.exec(html)); ) {
    if (m[2]) {
      if (m[1]) { depth--; stack.pop(); if (grp && depth === grpDepth) grp = null; continue; }
      stack.push({ card: /class="card\b/.test(m[3]), titled: false });
      if (depth === 1 && /class="setGrp"/.test(m[3])) { grp = { id: (m[3].match(/id="([^"]+)"/) || [])[1], title: '', cards: [] }; out.push(grp); grpDepth = depth; }
      depth++;
    } else if (m[5] !== undefined) { if (grp && !grp.title) grp.title = unent(m[5]); else loose.push('h3:' + unent(m[5])); }
    else {
      const c = [...stack].reverse().find((x) => x.card);
      if (c && c.titled) continue;
      if (c) c.titled = true;
      (grp ? grp.cards : loose).push(unent(m[4]));
    }
  }
  return { out, loose };
}
const SG = groupsOf(pane('serverPane', 'radioPane')), RG = groupsOf(pane('radioPane'));
const WANT_SG = [
  ['This server', ['Server name', 'Web client', 'Radio order', 'Start with Windows']],
  ['Performance', ['What this box can carry', 'Processor', 'Decoders at once', 'Background decoding priority', 'Frame rate', 'Audio']],
  ['Networking', ['Wi-Fi', 'Local Network', 'Network port', 'Connections', 'Advertise on VibeSDR.net', 'SSH']],
  ['Sharing & maps', ['Where this receiver is', 'Maps and gallery', 'VibeSDR community map', 'Aircraft feeds from other receivers', 'Share ADS-B with flight trackers', 'PSK Reporter']],
  ['For listeners', ['Shortwave schedule', 'Message on the landing screen']],
];
const WANT_RG = [
  ['Basics', ['SDR display name', 'Operating mode', 'Range', 'Listeners', 'Antenna']],
  // ★ b101 Antenna ports (5c5bd1355, Stuart 12-03: "Hardware > Antenna ports") opens HARDWARE & DISPLAY
  // ★ b103 the TEF6686 receiver's card sits beside the Icom's (only one is ever shown — by the radio's driver)
  ['Hardware & display', ['Antenna ports', 'Icom transceiver', 'TEF6686 receiver', "This radio's hardware", 'Radio', 'Gain limits', 'Impulse noise blanker', 'Broadcast FM defaults', 'Where listeners may tune']],
  ['Decoders & background', ['Modes and decoders', 'Raw IQ', 'Background decoding']],
  ['Listener options', ['Where new listeners land', 'PIN, time limit and VFO A/B']],
];
for (const [label, G, WANT] of [['server', SG, WANT_SG], ['radio', RG, WANT_RG]]) {
  ok(G.loose.length === 0, `${label} tab: every card sits under a group heading${G.loose.length ? ' — loose: ' + G.loose.join(', ') : ''}`);
  ok(G.out.map((g) => g.title).join('|') === WANT.map((w) => w[0]).join('|'), `${label} tab: groups in order — ${G.out.map((g) => g.title).join(' · ')}`);
  ok(G.out.every((g) => g.title && g.cards.length), `${label} tab: every group has a heading and at least one card`);
  for (const [t, cards] of WANT) { const g = G.out.find((x) => x.title === t); ok(!!g && g.cards.join('|') === cards.join('|'), `${label} · ${t.toUpperCase()}: ${g ? g.cards.join(' · ') : '(missing)'}`); }
  ok(new Set(G.out.map((g) => g.id)).size === G.out.length && G.out.every((g) => /^grp-(server|radio)-[a-z-]+$/.test(g.id || '')), `${label} tab: each group has its own id`);
}
// the networking ones Stuart named, explicitly
{ const net = SG.out.find((g) => g.title === 'Networking'); ok(!!net && ['Local Network', 'Connections', 'Advertise on VibeSDR.net'].every((c) => net.cards.includes(c)), 'reverse proxy, mDNS (On your network) and Advertise on VibeSDR.net are under NETWORKING'); }
// ★★★ beta98 THE GALLERY'S OWN CARD (Stuart 11-28: he could not find the size) — its controls in it, by their ids, and gone from the proxy card
{
  const sp = pane('serverPane', 'radioPane');
  // ★★★ b100 MAPS AND GALLERY (#galleryCard): it ends where the community map begins
  const gc = sp.indexOf('id="galleryCard"'), gEnd = sp.indexOf('id="communityCard"');
  // ★★★ b100 (Stuart 11-30: "decoders at once needs to go up with the processor governor and benchmark"): the limits and the
  //    CPU priority's home straight after the Processor card, in THIS SERVER; no DECODERS group left
  const dl = sp.indexOf('id="decoderLimitsCard"'), home = sp.indexOf('id="bgPrioHome"'), proc = sp.indexOf('<h2>Processor</h2>');
  const thisSrv = sp.indexOf('id="grp-server-performance"'), netGrp = sp.indexOf('id="grp-server-networking"');
  for (const id of ['decoderMax', 'rttySkimWorkers'])
    ok(sp.indexOf(`id="${id}"`) > dl && sp.indexOf(`id="${id}"`) < home && (src.match(new RegExp(`id="${id}"`, 'g')) || []).length === 1, `#${id} is in Decoders at once, once`);
  ok(thisSrv < proc && proc < dl && home > dl && home < sp.indexOf('id="fpsDefaultCard"') && sp.indexOf('id="audioCard"') > sp.indexOf('id="fpsDefaultCard"') && sp.indexOf('id="audioCard"') < netGrp && sp.indexOf('<h2>What this box can carry</h2>') < proc,
     'Decoders at once and #bgPrioHome sit in PERFORMANCE, straight after the benchmark and the processor (b100)');
  ok(!sp.includes('id="grp-server-decoders"'), 'no DECODERS group any more (b100)');
  // ★★ b100 (Stuart 11-30) the proxy and the per-browser limit are ONE card, CONNECTIONS (id perBrowserCard), in NETWORKING
  const pb = sp.indexOf('id="perBrowserCard"'), adv = sp.indexOf('<h2>Advertise on VibeSDR.net</h2>');
  ok(pb > 0 && pb < adv && sp.indexOf('<h2>Connections</h2>') > pb && ['trustedProxies', 'maxRadiosPerIp'].every((id) => sp.indexOf(`id="${id}"`) > pb && sp.indexOf(`id="${id}"`) < adv)
     && !sp.includes('<h2>Behind a reverse proxy</h2>') && !sp.includes('<h2>Connections from one browser</h2>'),
     'CONNECTIONS: the trusted proxies AND the per-browser limit in one card in NETWORKING (b100 — Stuart: "these can be grouped together")');
  for (const id of ['galleryMb', 'galleryDisk', 'galleryPublic', 'gallerySaveLive'])
    ok(sp.indexOf(`id="${id}"`) > gc && sp.indexOf(`id="${id}"`) < gEnd && (src.match(new RegExp(`id="${id}"`, 'g')) || []).length === 1, `#${id} is in Maps and gallery, once`);
  // ★★★ b100 (Stuart 11-30) ONE card: the gallery's storage AT THE TOP (the main setting), then the optional map viewers and landing screen
  { const at = (id) => sp.indexOf(`id="${id}"`);
    ok(gc > sp.indexOf('id="grp-server-sharing"') && at('galleryMb') < at('airSeaCard') && at('airSeaCard') < at('mapViewers') && at('mapTimeMin') < at('landingLinksCard')
       && at('landingLinksCard') < at('landingLinks') && at('landingLinksWhere') < gEnd && ['mapViewers', 'mapTimeMin', 'mapCostHint', 'landingLinks', 'landingLinksWhere', 'landingLinksNote'].every((id) => at(id) > gc && at(id) < gEnd),
       'MAPS AND GALLERY: gallery storage first, then the air & sea map viewers, then the landing screen — one card, first in SHARING & MAPS');
    ok(!/<h2>(Gallery storage|Air &amp; sea map|Maps and gallery on the landing screen)<\/h2>/.test(sp), 'the three old cards are gone (their parts are h3s inside the one card)');
    ok(!/class="card/.test(sp.slice(gc + 5, sp.lastIndexOf("<div", gEnd))), 'no card inside the card (its parts are plain anchors)'); }
  // ★★ b100 the community map stays its OWN card, directly above the ADS-B feeds and PSK Reporter
  ok(gEnd > gc && sp.indexOf('id="feedsCard"') > gEnd && sp.indexOf('id="adsbFeedCard"') > sp.indexOf('id="feedsCard"') && sp.indexOf('id="pskrCard"') > sp.indexOf('id="adsbFeedCard"')
     && !/<h2>/.test(strip(sp.slice(sp.indexOf('<h2>', gEnd) + 4, sp.indexOf('id="feedsCard"')))), 'VibeSDR community map: its own card, directly above the aircraft feeds / ADS-B and PSK Reporter');
  const connCard = sp.slice(pb, adv);
  ok(!/gallery|decoderMax|rttySkimWorkers/i.test(connCard.replace(/<!--[\s\S]*?-->/g, '')), 'nothing but the proxy and the per-browser limit in CONNECTIONS');
  ok(/"server:maps-and-gallery": \(\) =>/.test(src) && !/"server:(gallery-storage|air-sea-map|maps-and-gallery-on-the-landing-screen)":/.test(src), 'one header line: the size, who sees it and where it shows');
}
// every card keeps its id (links, tests and the section memory use them)
for (const id of ['orderCard', 'benchCard', 'wifiCard', 'sshCard', 'communityCard', 'airSeaCard', 'feedsCard', 'adsbFeedCard', 'pskrCard', 'fpsDefaultCard',
                  'androidDevCard', 'androidSrvCard', 'winAutoCard', 'usageCard', 'rangeCard', 'icomCard', 'radioStartCard', 'radioHwCard', 'nbCard', 'listenerOptsCard', 'timeLimitPart',
                  'bandCard', 'gainCard', 'modeCard', 'rawIqCard', 'startCard', 'bgCard', 'radioPinCard', 'fmDefCard', 'galleryCard'])
  ok((src.match(new RegExp(`id="${id}"`, 'g')) || []).length === 1, `#${id} still there, once`);
// ★★★ b100 THE TOP OF THE PAGE AND OF THE SERVER TAB (Stuart 11-30)
{
  const page = src.slice(src.indexOf('id="sdrChangesWrap"') - 10);
  ok(src.indexOf('id="sdrChangesWrap"') < src.indexOf('id="radioTabsWrap"') && src.indexOf('id="radioTabsWrap"') < src.indexOf('<div id="serverPane">'),
     'newly detected radios, then the tab switcher, then the tabs');
  const sp = pane('serverPane', 'radioPane');
  ok(heads(sp)[0] === 'Server name' && sp.indexOf('id="name"') > sp.indexOf('id="serverNameCard"') && sp.indexOf('id="name"') < sp.indexOf('id="orderCard"')
     && (src.match(/id="name"/g) || []).length === 1, 'the server name first on the server tab (its own card, the one #name)');
  ok(SG.out.at(-1).cards.at(-1) === 'Message on the landing screen', 'the landing screen message last');
  ok(sp.indexOf('id="androidSrvCard"') > sp.indexOf('id="serverNameCard"') && sp.indexOf('id="androidSrvCard"') < sp.indexOf('id="orderCard"')
     && /class="card androidOnly" id="androidSrvCard"/.test(sp) && !/function androidSrvCard\(\)[\s\S]{0,800}card\.appendChild\(lab\)/.test(src),
     'the phone\'s Web client card straight after the server name (phone only), and Uncompressed audio stays in Audio (PERFORMANCE)');
  ok(!src.includes('id="grp-server-location"'), 'no LOCATION group: Where this receiver is opens SHARING & MAPS');
  void page;
}
// ★★★ b100 THE RADIO TAB (Stuart 11-30)
{
  const at = (id) => rp.indexOf(`id="${id}"`);
  ok(at('zoomSpectrum') > at('radioHwCard') && at('zoomSpectrum') > at('maxFps') && at('zoomSpectrum') < at('radioStartCard') && !/<h2>Spectrum detail<\/h2>/.test(rp),
     'Spectrum detail is a row of "This radio\'s hardware", after the span and the waterfall rate ("goes with the sample rate and fps settings")');
  ok(at('radioStartCard') > at('radioHwCard') && at('radioStartCard') < at('gainCard') && /id="rfNotch"[\s\S]{0,200}Broadcast notch/.test(src) && /if \(drv === "sdrplay"\) \{\n    el\.innerHTML = `/.test(src),
     'the RSP notches (#hw, RSP only) sit straight before the gain limits ("the sdrplay notch filters go with the gain")');
  ok(at('nbCard') > at('gainCard') && at('nbWide') > at('nbCard') && at('fmDefCard') > at('nbCard') && at('bandCard') > at('fmDefCard') && at('bandCard') < at('grp-radio-modes'),
     'HARDWARE & DISPLAY ends: gain limits, the impulse noise blanker, the FM defaults, where listeners may tune');
  ok(at('startCard') > at('bgCard') && at('startCard') > at('grp-radio-listeners') && at('listenerOptsCard') > at('startCard'),
     'Where new listeners land opens LISTENER OPTIONS, after background decoding');
  const lo = rp.slice(at('listenerOptsCard'));
  ok(['radioPinCard', 'radioPin', 'sessionLimit', 'sessionLimitMode', 'idleKick', 'vfoBRow', 'vfoB'].every((id) => lo.includes(`id="${id}"`)) && !/id="(nbWide|fmDeemph|rawIqOn)"/.test(lo),
     'one LISTENER OPTIONS card: the PIN, the time limit (with its meaning and the gone-away disconnect) and VFO A/B — nothing else');
  ok(/id="rawIqShared">Not available in shared mode &mdash; set users to 1 to enable\.<\/div>/.test(rp) && !/Set Listeners to 1, or lock\s+the centre, to offer it/.test(rp)
     && /\$\("rawIqSingle"\)\.style\.display = \(single \|\| shared\)/.test(src) && /t\.checked = false; t\.disabled = true;/.test(src),
     'Raw IQ on a shared dial: the tick shown greyed with one short line, the long paragraph gone');
  ok(/"radio:pin-time-limit-and-vfo-a-b": \(\) =>/.test(src) && /"radio:impulse-noise-blanker": \(\) =>/.test(src) && !/"radio:(spectrum-detail|time-limit|pin-for-this-radio)":/.test(src),
     'the radio tab\'s header lines follow the new cards');
}
// the app draws the same groups, same names, same order (a group the page has no card for — Security, Power — is the app's own)
{
  const ts = fs.readFileSync(new URL('../src/utils/setupSections.ts', import.meta.url), 'utf8');
  const appTitles = (name) => { const a = ts.indexOf(`export const ${name}`); const b = ts.indexOf('];', a); return [...ts.slice(a, b).matchAll(/title: '([^']+)'/g)].map((m) => m[1]); };
  const sub = (page, app) => { let i = 0; for (const t of app) if (t === page[i]) i++; return i === page.length; };
  const as = appTitles('SERVER_GROUPS'), ar = appTitles('RADIO_GROUPS');
  ok(as.length && sub(SG.out.map((g) => g.title), as), `app SERVER_GROUPS has the page's groups in the page's order (${as.join(' · ')})`);
  ok(ar.length && sub(RG.out.map((g) => g.title), ar), `app RADIO_GROUPS has the page's groups in the page's order (${ar.join(' · ')})`);
}
// the Wi-Fi-first hotspot page still shows ONLY the Wi-Fi card, now it sits in a group
ok(/body\.wifiFirst #serverPane > \*:not\(#grp-server-networking\), body\.wifiFirst #grp-server-networking > \*:not\(#wifiCard\)/.test(src), 'Wi-Fi first: only the Wi-Fi card (its group, nothing else in it)');
ok(/function grpRefresh\(\)/.test(src) && /secEnsure\(\);\n  grpRefresh\(\);/.test(src), 'an empty group (nothing shown on this server) draws no heading: grpRefresh, every pass');

console.log(`\n${pass} passed, ${fail} failed`);
process.exit(fail ? 1 : 0);
