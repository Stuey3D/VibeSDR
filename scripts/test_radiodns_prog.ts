/**
 * test_radiodns_prog.ts — RadioDNS programme info in the app for FM-DX + OpenWebRX (src/services/radioDnsProg.ts, 12-12):
 * the FQDN from each server's inputs (with / without ECC), stable-PI gating, the cache and back-off, stop on retune, and the
 * SPI programme-information parser.
 * Run (from the repo root): npx tsx scripts/test_radiodns_prog.ts
 */
import { readFileSync } from 'node:fs';
import { fmFqdn } from '../src/services/radiodns';
import {
  progEcc, eccHex, cleanPi, spiPiUrl, parseSpiSchedule, progAt, isoDurationMs, cleanProgText,
  RadioDnsProgWatcher, _clearProgCache, PI_STABLE_COUNT, type ProgInfo,
} from '../src/services/radioDnsProg';
import { owrxRdsIdentity } from '../src/utils/owrxRds';

let fails = 0, passes = 0;
const ok = (name: string, cond: boolean, extra = '') => {
  if (cond) passes++; else { fails++; console.log(`FAIL ${name} ${extra}`); }
};

// ── the FQDN, from each server's own inputs ──
{
  // FM-DX: pi "C363" (sure), no ECC, transmitter country from the server's database (tx.itu → GB)
  ok('fmdx: no ECC → GB at nibble C = E1', progEcc('C363', null, 'GB', '') === 'E1');
  ok('fmdx: fqdn Heart 96.6', fmFqdn('C363', progEcc('C363', null, 'GB'), 96_600_000) === '09660.c363.ce1.fm.radiodns.org');
  ok('fmdx: transmitted ECC wins', progEcc('C201', 0xE1, 'IE') === 'E1');
  ok('fmdx: ECC as the server\'s hex string', progEcc('D3C2', 'e0', '') === 'E0');
  ok('fmdx: no ECC, no station country → the receiver\'s', progEcc('C201', null, '', 'GB') === 'E1');
  ok('fmdx: nothing known = no name', progEcc('C201', null, '', '') === '' && fmFqdn('C201', '', 99_700_000) === '');
  ok('fmdx: German PI with DE', fmFqdn('D3C2', progEcc('D3C2', null, 'DE'), 87_600_000) === '08760.d3c2.de0.fm.radiodns.org');
  // OWRX / OWRX+ (redsea JSON: "pi":"0xC201", "ecc":"0xe1" — or no ECC)
  const a = owrxRdsIdentity({ pi: '0xC201', ecc: '0xe1' });
  ok('owrx: redsea PI + ECC', a.pi === 'C201' && a.ecc === 0xE1, JSON.stringify(a));
  ok('owrx: fqdn with ECC', fmFqdn(a.pi!, progEcc(a.pi!, a.ecc), 99_700_000) === '09970.c201.ce1.fm.radiodns.org');
  const b = owrxRdsIdentity({ pi: '0xc363' });
  ok('owrx: PI only', b.pi === 'C363' && b.ecc === undefined);
  ok('owrx: no ECC → receiver country (GPS)', fmFqdn(b.pi!, progEcc(b.pi!, b.ecc, '', 'GB'), 96_600_000) === '09660.c363.ce1.fm.radiodns.org');
  ok('owrx: numeric ECC', owrxRdsIdentity({ pi: 'C363', ecc: 225 }).ecc === 225);
  ok('owrx: junk PI ignored', owrxRdsIdentity({ pi: 'zz' }).pi === undefined && owrxRdsIdentity({}).pi === undefined);
  // the pieces
  ok('pi: forms', cleanPi('0xC201') === 'C201' && cleanPi('c201') === 'C201' && cleanPi(0xC201) === 'C201');
  ok('pi: unsure / empty / 0000 = none', cleanPi('C201?') === '' && cleanPi('?') === '' && cleanPi('') === '' && cleanPi('0000') === '');
  ok('ecc: forms', eccHex(0xE1) === 'E1' && eccHex('0xe1') === 'E1' && eccHex('E1') === 'E1' && eccHex(0) === '' && eccHex('zz') === '');
  ok('pi url', spiPiUrl('https://epg.musicradio.com', 'C363', 'E1', 96_600_000, Date.UTC(2026, 11, 12, 10))
     === 'https://epg.musicradio.com/radiodns/spi/3.1/fm/ce1/c363/09660/20261212_PI.xml');
}

// ── the SPI programme-information parser ──
const DOC = `<?xml version="1.0"?><epg><schedule>
<programme shortId="1"><mediumName>Early</mediumName><longName>Early Show</longName>
 <location><time actualDuration="PT2H" actualTime="2026-12-12T08:00:00+00:00" duration="PT2H" time="2026-12-12T08:00:00+00:00"/></location>
 <mediaDescription><longDescription>Waking you &amp; yours</longDescription></mediaDescription>
 <mediaDescription><multimedia height="320" url="http://mediaweb.musicradio.com/a" width="600"/></mediaDescription>
 <mediaDescription><multimedia height="2048" url="http://mediaweb.musicradio.com/big" width="2048"/></mediaDescription>
 <mediaDescription><multimedia height="86" url="http://mediaweb.musicradio.com/tiny" width="86"/></mediaDescription>
</programme>
<programme shortId="2"><longName>Late</longName>
 <location><time time="2026-12-12T10:00:00Z" duration="PT1H30M"/></location>
</programme>
<programme shortId="3"><longName>Broken</longName><location><time time="nonsense" duration="PT1H"/></location></programme>
</schedule></epg>`;
{
  const l = parseSpiSchedule(DOC);
  ok('spi: two good programmes', l.length === 2, String(l.length));
  ok('spi: text = name — description, entities decoded', l[0].text === 'Early Show — Waking you & yours', l[0].text);
  ok('spi: the 600 px slide, not the 2048 or the 86', l[0].img === 'http://mediaweb.musicradio.com/a', l[0].img);
  ok('spi: no image = text only', l[1].img === '' && l[1].text === 'Late');
  ok('spi: times', l[0].start === Date.UTC(2026, 11, 12, 8) && l[1].stop === Date.UTC(2026, 11, 12, 11, 30));
  ok('spi: now', progAt(l, Date.UTC(2026, 11, 12, 9))?.text.startsWith('Early') === true && progAt(l, Date.UTC(2026, 11, 12, 12)) === null);
  ok('spi: durations', isoDurationMs('PT2H') === 7200_000 && isoDurationMs('PT45M30S') === 2730_000 && isoDurationMs('x') === 0);
  ok('spi: text cleaned', cleanProgText(' a\u0007\n  b ') === 'a b');
  ok('spi: oversized refused', parseSpiSchedule('x'.repeat(600 * 1024)).length === 0);
  ok('spi: javascript: image refused', parseSpiSchedule(DOC.replace('http://mediaweb.musicradio.com/a', 'javascript:alert(1)'))[0].img === 'http://mediaweb.musicradio.com/big');
}

// ── the watcher: a fake clock, timers, DNS and HTTP ──
type Timer = { at: number; fn: () => void; id: number };
function rig(opts: { base?: () => { base: string; failed: boolean }; get?: (url: string) => { ok: boolean; status: number; text: string } } = {}) {
  let now = Date.UTC(2026, 11, 12, 9);
  let tid = 0;
  const timers: Timer[] = [];
  const shown: (ProgInfo | null)[] = [];
  const calls = { base: 0, get: [] as string[] };
  const w = new RadioDnsProgWatcher((p) => shown.push(p), {
    now: () => now,
    setTimer: (fn, ms) => { const t = { at: now + ms, fn, id: ++tid }; timers.push(t); return t.id; },
    clearTimer: (id) => { const i = timers.findIndex((t) => t.id === id); if (i >= 0) timers.splice(i, 1); },
    spiBase: async () => { calls.base++; return (opts.base ?? (() => ({ base: 'https://epg.example', failed: false })))(); },
    getText: async (url) => { calls.get.push(url); return (opts.get ?? (() => ({ ok: true, status: 200, text: DOC })))(url); },
  });
  const flush = () => new Promise((r) => setTimeout(r, 0));
  const advance = async (ms: number) => {
    now += ms;
    for (;;) {
      timers.sort((a, b) => a.at - b.at);
      const t = timers[0];
      if (!t || t.at > now) break;
      timers.shift(); t.fn(); await flush(); await flush();
    }
  };
  return { w, shown, calls, timers, flush, advance, setNow: (n: number) => { now = n; }, getNow: () => now };
}
const HEART = { pi: 'C363', freqHz: 96_600_000, stationIso: 'GB' };

(async () => {
  // ── stable-PI gating ──
  _clearProgCache();
  {
    const r = rig();
    r.w.update(HEART); await r.flush();
    ok('gate: one sighting asks nothing', r.calls.base === 0 && r.calls.get.length === 0);
    r.w.update(HEART); await r.flush(); await r.flush();
    ok(`gate: ${PI_STABLE_COUNT} sightings ask once`, r.calls.base === 1 && r.calls.get.length === 1, JSON.stringify(r.calls));
    ok('gate: the right file', r.calls.get[0] === 'https://epg.example/radiodns/spi/3.1/fm/ce1/c363/09660/20261212_PI.xml', r.calls.get[0]);
    ok('gate: shows the programme', r.shown.at(-1)?.text === 'Early Show — Waking you & yours');
    for (let i = 0; i < 20; i++) r.w.update(HEART);
    await r.flush();
    ok('gate: more sightings ask nothing more', r.calls.get.length === 1);
    r.w.stop();
  }
  _clearProgCache();
  {
    const r = rig();
    r.w.update({ ...HEART, pi: 'C363?' }); r.w.update({ ...HEART, pi: 'C363?' }); r.w.update({ ...HEART, sure: false }); r.w.update({ ...HEART, sure: false });
    await r.flush();
    ok('gate: an unsure PI is never looked up', r.calls.base === 0);
    r.w.update(HEART); r.w.update({ ...HEART, pi: 'C364' }); r.w.update(HEART);
    await r.flush();
    ok('gate: flapping PIs never reach 2 in a row', r.calls.base === 0);
    r.w.update({ ...HEART, stationIso: '' }); r.w.update({ ...HEART, stationIso: '' });
    await r.flush();
    ok('gate: no ECC derivable = no lookup', r.calls.base === 0);
    r.w.stop();
  }

  // ── the cache ──
  _clearProgCache();
  {
    const r1 = rig();
    r1.w.update(HEART); r1.w.update(HEART); await r1.flush(); await r1.flush();
    r1.w.stop();
    const r2 = rig();
    r2.w.update(HEART); r2.w.update(HEART); await r2.flush(); await r2.flush();
    ok('cache: a second screen on the same station asks nothing', r2.calls.get.length === 0 && r2.shown.at(-1)?.text.startsWith('Early') === true);
    // ★ the hand-over to the next programme is local: no request at 10:00
    await r2.advance(3600_000 + 1000);
    ok('cache: next programme from the same document', r2.shown.at(-1)?.text === 'Late' && r2.calls.get.length === 0, JSON.stringify(r2.shown.at(-1)));
    // after the schedule runs out: one refetch (today + the neighbour), then a miss for an hour
    await r2.advance(90 * 60_000);
    ok('cache: schedule ran out → asks again', r2.calls.get.length === 2, String(r2.calls.get.length));
    ok('cache: nothing on → row cleared', r2.shown.at(-1) === null);
    await r2.advance(30 * 60_000);
    ok('cache: a miss is kept (no storm)', r2.calls.get.length === 2, String(r2.calls.get.length));
    r2.w.stop();
  }
  _clearProgCache();
  {
    const r = rig({ get: () => ({ ok: false, status: 404, text: '' }) });
    r.w.update(HEART); r.w.update(HEART); await r.flush(); await r.flush();
    const n = r.calls.get.length;
    ok('miss: 404 tries today + the neighbouring day only', n === 2, String(n));
    await r.advance(59 * 60_000);
    ok('miss: nothing more for an hour', r.calls.get.length === n);
    await r.advance(2 * 60_000);
    ok('miss: asked again after the hour', r.calls.get.length > n);
    r.w.stop();
  }
  _clearProgCache();
  {
    // back-off: the DNS cannot be reached — 1, 2, 4 … minutes
    const r = rig({ base: () => ({ base: '', failed: true }) });
    r.w.update(HEART); r.w.update(HEART); await r.flush(); await r.flush();
    ok('backoff: first try', r.calls.base === 1);
    await r.advance(30_000);
    ok('backoff: not before a minute', r.calls.base === 1);
    await r.advance(31_000);
    ok('backoff: retry at 1 min', r.calls.base === 2, String(r.calls.base));
    await r.advance(61_000);
    ok('backoff: not at the next minute', r.calls.base === 2, String(r.calls.base));
    await r.advance(60_000);
    ok('backoff: retry at 2 min', r.calls.base === 3, String(r.calls.base));
    await r.advance(30 * 3600_000);
    ok('backoff: capped (≤ 30 min apart → a bounded count over a day)', r.calls.base < 3 + 30 * 2 + 10 && r.calls.base > 3, String(r.calls.base));
    r.w.stop();
  }
  _clearProgCache();
  {
    // a 5xx is a failure (back off), not a verdict
    const r = rig({ get: () => ({ ok: false, status: 503, text: '' }) });
    r.w.update(HEART); r.w.update(HEART); await r.flush(); await r.flush();
    const n = r.calls.get.length;
    await r.advance(61_000);
    ok('5xx: retried after a minute, not an hour', r.calls.get.length > n);
    r.w.stop();
  }

  // ── stop on retune ──
  _clearProgCache();
  {
    const r = rig();
    r.w.update(HEART); r.w.update(HEART); await r.flush(); await r.flush();
    ok('retune: showing', !!r.shown.at(-1));
    r.w.update({ ...HEART, freqHz: 97_100_000 });
    ok('retune: cleared at once', r.shown.at(-1) === null);
    ok('retune: its timer dropped', r.timers.length === 0, String(r.timers.length));
    r.w.update({ ...HEART, pi: '' });   // weak moment back on 96.6 — nothing
    r.w.update(HEART);
    ok('retune: a new station waits for its own stable PI', r.shown.at(-1) === null);
    r.w.stop();
  }
  _clearProgCache();
  {
    // a weak moment on the SAME frequency holds the row (no flicker)
    const r = rig();
    r.w.update(HEART); r.w.update(HEART); await r.flush(); await r.flush();
    const before = r.shown.length;
    r.w.update({ ...HEART, pi: 'C363?' }); r.w.update({ ...HEART, pi: '' });
    ok('weak: an unsure PI on the same frequency holds', r.shown.length === before && !!r.shown.at(-1));
    r.w.update({ ...HEART, pi: 'C201' });
    ok('weak: a different sure PI lets go', r.shown.at(-1) === null);
    r.w.stop();
  }
  _clearProgCache();
  {
    // a late answer for a station we left is thrown away
    let release: (v: { ok: boolean; status: number; text: string }) => void = () => {};
    const r = rig();
    (r.w as any).d.getText = (url: string) => { r.calls.get.push(url); return new Promise((res) => { release = res; }); };
    r.w.update(HEART); r.w.update(HEART); await r.flush(); await r.flush();
    r.w.update({ ...HEART, freqHz: 88_100_000, pi: 'C202' });
    release({ ok: true, status: 200, text: DOC });
    await r.flush(); await r.flush();
    ok('late: the old station\'s answer is not shown', r.shown.every((p) => p === null), JSON.stringify(r.shown));
    r.w.update(null);
    ok('late: null lets go, no timers', r.timers.length === 0);
    r.w.stop();
  }
  _clearProgCache();
  {
    const r = rig();
    r.w.update(HEART); r.w.update(HEART); await r.flush(); await r.flush();
    r.w.stop();
    r.w.update(HEART); r.w.update(HEART); await r.flush();
    ok('stop: dead after stop', r.timers.length === 0 && r.shown.at(-1) === null && r.calls.get.length === 1);
  }

// ── wiring (source checks): FM-DX + OWRX feed the watcher; VibeServer keeps its server path ──
{
  const ts = readFileSync('src/screens/TunerScreen.tsx', 'utf8');
  ok('wire: FM-DX screen runs the watcher (not on a VibeServer TEF)', ts.includes('new RadioDnsProgWatcher') && /vt \? \(st\?\.piSure \? st\.prog : null\) : fmdxProg/.test(ts));
  const ad = readFileSync('src/services/FmdxAdapter.ts', 'utf8');
  ok('wire: FM-DX adapter marks the PI sure / unsure and passes the ECC', ad.includes('piSure:') && ad.includes('ecc:'));
  const sd = readFileSync('src/screens/SDRScreen.tsx', 'utf8');
  ok('wire: OWRX asks only while its RDS box is open', sd.includes('const owrxProgOn = isOwrx && OWRX_RADIODNS_PROG && advRdsOpen') && sd.includes('useRadioDnsProg(owrxProgInput, owrxProgOn)'));
  ok('wire: OWRX shows it in the RDS box, the strip untouched', !sd.includes('NOW · ${owrxProg') && sd.includes('progImg={owrxProg?.img} progText={owrxProg?.text}') && sd.includes('const rt = liveStation.text || undefined;'));
  ok('wire: the OWRX switch is ON', /export const OWRX_RADIODNS_PROG = true;/.test(readFileSync('src/services/radioDnsProg.ts', 'utf8')));
  const ow = readFileSync('src/services/OwrxAdapter.ts', 'utf8');
  ok('wire: OWRX reads PI / ECC regardless of the switch (strip PI + logos)', ow.includes('const id = owrxRdsIdentity(v);') && !ow.includes('OWRX_RADIODNS_PROG')
     && ow.includes("badge: this.rdsPs || this.rdsPi ? 'RDS' : undefined") && ow.includes('pi: this.rdsPi || undefined'));
}

  console.log(`${passes} passed, ${fails} failed`);
  process.exit(fails ? 1 : 0);
})();
