/**
 * A VibeServer-hosted TEF6686 on the app's FM-DX tuner screen — src/utils/tefVibe.ts (b103, Stuart 12-06).
 *
 * Proves: the hwinfo radio is recognised only by driver "tef"; its reach comes from `ranges`; the `tef` / `tefRds`
 * messages (exactly as local_sdr_shim.cpp tefStatusJson / tefRdsJson write them) become the FM-DX screen's state; stale
 * RDS never outlives a retune or a move to AM; the server's station list names the dial and wins a frequency; the FM
 * step ladder keeps only steps the receiver lands on.
 *
 * Run: node --no-warnings scripts/test_tef_vibe.ts
 */
import {
  tefReadoutRows, fmdxReadoutRows, tefProgUrl, progTextShown, RdsQuality, pctColour,
  isTefRadio, tefReach, parseTefStatus, parseTefRds, tefFmdxState, serverDialFrom, mergeServerDial, tefFmSteps, tefAntennas,
  tefCapsBw, tefBwKeys, tefCurBw, TEF_DEEMPH, tefAgcLabels, tefControlMsg, tefWhy, tefDeckMeter,
} from '../src/utils/tefVibe.ts';

let fails = 0, passes = 0;
function ok(what: string, cond: boolean, detail = '') {
  if (cond) passes++; else { fails++; console.log(`FAIL ${what}${detail ? ' — ' + detail : ''}`); }
}

// ── hwinfo ──
const radio = { driver: 'tef', model: 'TEF6686', tuner: true, noSpectrum: true, ranges: [[144000, 27000000], [64000000, 108000000]] };
ok('tef radio', isTefRadio(radio));
ok('rtl is not', !isTefRadio({ driver: 'rtl' }));
ok('null is not', !isTefRadio(null));
const r = tefReach(radio);
ok('reach', !!r && r.lo === 144000 && r.hi === 108000000, JSON.stringify(r));
ok('no ranges', tefReach({ driver: 'tef' }) === null);

// ── the wire, verbatim shapes ──
const stMsg = JSON.parse('{"type":"tef","freq":96100000,"fm":true,"level":45.5,"stereo":true,"mono":false,"wam":3,"usn":5,'
  + '"bwKhz":236,"bw":0,"eq":true,"ims":false,"deemph":50,"agc":1,"antenna":0,"link":true,"pi":50195,"piDoubt":0,'
  + '"groups":100,"groupsBad":2,"linkWhy":"","audioProblem":""}');
const rdsMsg = JSON.parse('{"type":"tefRds","ps":"BBC R2  ","rt":"Now playing\\u0007 x","pi":50195,"ecc":225,"pty":10,'
  + '"ptyn":"","tp":1,"ta":0,"ms":1,"di":1,"ctMin":600,"ctOff":0,"rtpTitle":"","rtpArtist":"","longPs":"","afList":[88100,90300],"ber":2}');
const st = parseTefStatus(stMsg);
const rd = parseTefRds(rdsMsg);
ok('status freq', st.freq === 96100000 && st.fm && st.level === 45.5 && st.eq && !st.ims);
ok('rds control chars out', !/[\u0000-\u001f]/.test(rd.rt), rd.rt);
const s = tefFmdxState(st, rd, 96100000, 3, (ecc, pi) => (ecc === 225 && pi === 'C413' ? 'GB' : ''));
ok('state freq/sig', s.freqHz === 96100000 && s.sig === 45.5);
ok('state pi hex', s.pi === 'C413', s.pi);
ok('state ps trimmed', s.ps === 'BBC R2', JSON.stringify(s.ps));
ok('state af in Hz', s.af.length === 2 && s.af[0] === 88_100_000);
ok('state tp/ta', s.tp && !s.ta);
ok('state pty', s.pty === 10);
ok('state users', s.users === 3);
ok('state country', s.countryIso === 'GB');
ok('state stereo', s.stereo);
ok('rds flag', s.rds);

// ── stale RDS never survives ──
const moved = tefFmdxState({ ...st, freq: 97000000 }, rd, 96100000, 1);
ok('retune drops RDS', moved.ps === '' && moved.rt === '' && moved.af.length === 0);
ok('retune keeps the status PI', moved.pi === 'C413');
const am = tefFmdxState({ ...st, fm: false, freq: 909000, stereo: true, pi: -1 }, rd, 909000, 1);
ok('AM: no RDS, no stereo, no PI', am.ps === '' && !am.stereo && am.pi === '' && !am.rds);

// ── the server's stations on the dial ──
const sd = serverDialFrom([
  { frequency: 96_100_000, name: 'BBC R2', mode: 'wfm', pi: 50195 },
  { frequency: 909_000, name: 'R5L', mode: 'am' },
  { frequency: 100_000_000, name: 'Owner pick' },
  { frequency: 7_100_000, name: 'Ham', mode: 'lsb' },
]);
ok('server dial FM only', sd.length === 2 && sd[0].freqHz === 96_100_000 && sd[0].pi === 'C413', JSON.stringify(sd));
const merged = mergeServerDial(sd, [
  { freqHz: 96_100_000, name: 'OLD NAME', pi: '1234' },
  { freqHz: 98_500_000, name: 'Mine' },
]);
ok('server wins its frequency', merged.filter((d) => Math.abs(d.freqHz - 96_100_000) < 5000).length === 1
   && merged.find((d) => d.freqHz === 96_100_000)?.name === 'BBC R2');
ok('mine kept elsewhere', merged.some((d) => d.name === 'Mine'));
ok('empty server list = mine as is', mergeServerDial([], [{ freqHz: 1, name: 'x' }]).length === 1);

// ── steps ──
ok('no 1 kHz FM step', JSON.stringify(tefFmSteps([1000, 10000, 50000, 100000, 1000000])) === '[10000,50000,100000,1000000]');

// ── antennas: the external switch's names ──
ok('unnamed indexes = no row', tefAntennas({ antennas: [0, 1] }).length === 0);
ok('names', JSON.stringify(tefAntennas({ antennas: ['Loop', 'Dipole'] })) === '[{"id":0,"name":"Loop"},{"id":1,"name":"Dipole"}]');
ok('one name = no row', tefAntennas({ antennas: ['Only'] }).length === 0);
ok('no list = no row', tefAntennas({ driver: 'tef' }).length === 0);

// ── ★★★ 103-2 the ADVANCED RDS readout = the web's renderRds rows ──
{
  const st = parseTefStatus({ freq: 96_300_000, fm: true, level: 30, bwKhz: 72, bw: 0, wam: 4, usn: 12, pi: 0xC363, piDoubt: 0, groups: 200, groupsBad: 10 });
  const rds = parseTefRds({ ps: 'HEART   ', rt: 'Heart Radio', pi: 0xC363, ecc: 0xE1, pty: 10, tp: 1, ta: 0, ms: 1, di: 1, ctMin: 15 * 60 + 7, ctOff: 0,
                            rtpTitle: 'Song', rtpArtist: 'Band', longPs: '' });
  const rows = tefReadoutRows(st, rds, 96_300_000);
  const v = (k: string) => rows.find((r) => r.k === k)?.v;
  ok('readout: the web\'s row order', rows.map((r) => r.k).join('|') ===
    'PS|RADIOTEXT|RT+ · NOW PLAYING|SIGNAL|MULTIPATH · ULTRASONIC NOISE|IF BANDWIDTH|PTY|M/S|ECC|DI|CLOCK TIME (CT)|BLER');
  // ★★ 12-14 PI / TP / TA are the header row's (the web's d8b942e59) — never repeated in the readout
  ok('readout: no PI row', v('PI') === undefined && !rows.some((x) => /TP|TA/.test(x.k)));
  ok('readout: PTY name', v('PTY') === '10 · Pop Music');
  ok('readout: M/S', v('M/S') === 'Music');
  ok('readout: CT', v('CLOCK TIME (CT)') === '15:07 UTC');
  ok('readout: BLER', v('BLER') === '\u2007\u20075\u00a0% of \u2007\u2007200 groups');
  ok('readout: IF auto', v('IF BANDWIDTH') === '\u200772\u00a0kHz (auto)');
  ok('readout: RT+', v('RT+ · NOW PLAYING') === 'Band \u2014 Song');
  ok('readout: wide rows', rows.filter((r) => r.wide).map((r) => r.k).join('|') === 'PS|RADIOTEXT|RT+ · NOW PLAYING');
  ok('readout: row kinds (the listener\'s colours)', rows.filter((r) => r.kind).map((r) => `${r.k}:${r.kind}`).join('|') === 'PS:ps|RADIOTEXT:np|RT+ · NOW PLAYING:np');
  ok('readout: the % bars ride the multipath row', JSON.stringify(rows.find((r) => r.k === 'MULTIPATH · ULTRASONIC NOISE')?.pct) === '[4,12]');
  ok('readout: the RDS SIGNAL meter rides PS', rows[0].rdsq?.groups === 200 && rows[0].rdsq?.bad === 10);
  ok('readout: another frequency\'s RDS never shown', tefReadoutRows(st, rds, 96_600_000).find((r) => r.k === 'PS')?.v === '\u2014');
  ok('readout: AM = signal rows only', tefReadoutRows({ ...st, fm: false }, rds, 96_300_000).length === 3);
  ok('readout: no level yet', tefReadoutRows({ ...st, level: -99 }, null, 0).find((r) => r.k === 'SIGNAL')?.v === '\u2014');
}

// ── ★★★ 103-2 the same card on an FM-DX server: its own fields, no TEF-only rows ──
{
  const st = { sig: 40, stereo: true, pi: 'C363', ps: 'HEART', rt: 'Hello', pty: 10, tp: true, ta: false,
               tx: { tx: 'Heart East', city: 'Peterborough', itu: 'G', erp: 5, pol: 'h', dist: 46, azi: 110 } };
  const rows = fmdxReadoutRows(st);
  const k = rows.map((r) => r.k).join('|');
  ok('fmdx readout: its rows', k === 'PS|RADIOTEXT|SIGNAL|STEREO|PI|PTY|TP · TA|TRANSMITTER|ERP · POLARISATION|DISTANCE · BEARING');
  ok('fmdx readout: no TEF-only rows', !/BLER|CLOCK|MULTIPATH|IF BANDWIDTH|DI\b/.test(k));
  ok('fmdx readout: transmitter', rows.find((r) => r.k === 'TRANSMITTER')?.v === 'Heart East · Peterborough (G)');
  ok('fmdx readout: distance', rows.find((r) => r.k === 'DISTANCE · BEARING')?.v === '46 km · 110° (from receiver)');
  ok('fmdx readout: no tx = no tx rows', !fmdxReadoutRows({ ...st, tx: undefined }).some((r) => r.k === 'TRANSMITTER'));
  ok('fmdx readout: same SIGNAL text as a TEF', rows.find((r) => r.k === 'SIGNAL')?.v === tefReadoutRows(parseTefStatus({ fm: true, level: 40 }), null, 0).find((r) => r.k === 'SIGNAL')?.v);
}

// ── ★★ 12-08 RadioDNS prog on tefRds, the RDS SIGNAL meter ──
{
  const r = parseTefRds({ ps: 'BBC R2', pi: 0xC202, prog: { img: 'http://static.bbci.co.uk/x.jpg', text: 'Now: Song' } });
  ok('prog: parsed', r.prog?.img === 'http://static.bbci.co.uk/x.jpg' && r.prog?.text === 'Now: Song');
  ok('prog: absent = null', parseTefRds({ ps: 'X' }).prog === null);
  ok('prog: not a URL = no image', parseTefRds({ prog: { img: 'javascript:alert(1)', text: '' } }).prog === null);
  ok('prog: https for the BBC', tefProgUrl('http://static.bbci.co.uk/x.jpg') === 'https://static.bbci.co.uk/x.jpg');
  ok('prog: others untouched', tefProgUrl('http://example.com/x.jpg') === 'http://example.com/x.jpg');
  ok('prog: same as RT hidden', !progTextShown('Heart  radio', 'heart radio', '') && progTextShown('News at 6', 'Heart', ''));
  const st = parseTefStatus({ freq: 96_300_000, fm: true, level: 30, pi: 0xC202, piDoubt: 0 });
  ok('state: prog + piSure carried', tefFmdxState(st, r, 96_300_000, 1).prog?.text === 'Now: Song' && tefFmdxState(st, r, 96_300_000, 1).piSure === true);
  ok('state: a doubtful PI is not sure', tefFmdxState({ ...st, piDoubt: 2 }, r, 96_300_000, 1).piSure === false);
  const q = new RdsQuality();
  q.push(96_300_000, 0, 0, 0);
  let lit = 0; for (let i = 1; i <= 20; i++) lit = q.push(96_300_000, i * 10, 0, i * 100);
  ok('rds meter: clean groups = 5 bars', lit === 5);
  ok('rds meter: retune empties it', q.push(96_400_000, 210, 0, 2200) === 0);
  ok('pct colours', pctColour(10) === '#3fd45a' && pctColour(30) === '#ffb833' && pctColour(60) === '#ff4a3d');
}

// ── ★★ 12-14 the receiver's own controls on a VibeServer TEF (the web's tefBwRow / renderControls) ──
{
  const caps = tefCapsBw({ driver: 'tef', fmBw: [56000, 64000, 72000, 84000], amBw: [3000, 4000, 6000, 8000] });
  ok('caps: filters', caps.fmBw.length === 4 && caps.amBw[2] === 6000);
  ok('caps: none on an older server', tefCapsBw({ driver: 'tef' }).fmBw.length === 0);
  const fmKeys = tefBwKeys(true, caps.fmBw, caps.amBw);
  ok('bw keys: AUTO first on FM, then kHz', fmKeys.map((k) => k.label).join(',') === 'AUTO,56,64,72,84' && fmKeys[0].w === 0);
  ok('bw keys: no AUTO on AM', tefBwKeys(false, caps.fmBw, caps.amBw).map((k) => k.label).join(',') === '3,4,6,8');
  ok('bw keys: none without a list (no dead row)', tefBwKeys(true, [], []).length === 0);
  ok('bw lit: FM = its set filter (AUTO 0)', tefCurBw(true, 0, 236, caps.fmBw) === 0 && tefCurBw(true, 72000, 72, caps.fmBw) === 72000);
  ok('bw lit: AM by the set filter, else the width', tefCurBw(false, 4000, 4, caps.amBw) === 4000 && tefCurBw(false, 0, 6.2, caps.amBw) === 6000);
  ok('bw lit: AM none matches', tefCurBw(false, 0, 12, caps.amBw) === -1);
  ok('deemph: 50 / 75 / OFF', TEF_DEEMPH.map((d) => `${d.us}:${d.label}`).join(',') === '50:50 µs,75:75 µs,0:OFF');
  ok('agc labels: FM / AM', tefAgcLabels(true)[0] === '92 dBµV' && tefAgcLabels(false)[3] === '94 dBµV');
  // the web's sendTefControl: {type:'tef_control', ...f} — the fields exactly as main.ts h.control sends them
  ok('msg: bw', JSON.stringify(tefControlMsg({ bw: 0 })) === '{"type":"tef_control","bw":0}');
  ok('msg: deemph', JSON.stringify(tefControlMsg({ deemph: 75 })) === '{"type":"tef_control","deemph":75}');
  ok('msg: agc', JSON.stringify(tefControlMsg({ agc: 2 })) === '{"type":"tef_control","agc":2}');
}
// ── ★★ 12-14 link / audio notice + the deck meter (the web's renderReadout why + icomSignal TEF branch) ──
{
  const down = parseTefStatus({ freq: 96_300_000, fm: true, level: -99, link: false, linkWhy: '', audioProblem: '' });
  ok('why: link down, no reason', tefWhy(down) === 'The TEF receiver is not answering');
  ok('why: link down, reason', tefWhy(parseTefStatus({ link: false, linkWhy: 'USB unplugged' })) === 'USB unplugged');
  ok('why: audio', tefWhy(parseTefStatus({ link: true, audioProblem: 'no line-in level' })) === 'Audio: no line-in level');
  ok('why: all well', tefWhy(parseTefStatus({ link: true })) === '');
  ok('state carries the why + controls', (() => { const s2 = tefFmdxState({ ...down, deemph: 75, agc: 1, bw: 0 }, null, 0, 1);
    return !!s2.tef && s2.tef.why === 'The TEF receiver is not answering' && s2.tef.deemph === 75 && s2.tef.agc === 1 && !s2.tef.link; })());
  ok('nrSnr: parsed', parseTefStatus({ link: true, nrSnr: 23.4 }).nrSnr === 23.4);
  ok('nrSnr: absent = NaN', Number.isNaN(parseTefStatus({ link: true }).nrSnr));
  ok('meter: blank on link loss', !tefDeckMeter(40, true, false, 20).known);
  ok('meter: blank with no level', !tefDeckMeter(-99, true, true, 20).known);
  // FM S9 = −93 dBm: dBm = dBf − 10.875 − 10·log10(75) − 90 → 30 dBf ≈ −89.6 dBm = S9+3 → the app scale (S9 −73) −69.6
  const m = tefDeckMeter(30, true, true, 18.5);
  ok('meter: FM S on the VHF scale', m.known && Math.abs(m.hfDb - (-69.63)) < 0.05, String(m.hfDb));
  ok('meter: SNR = nrSnr', m.snr === 18.5);
  ok('meter: AM on the HF scale', Math.abs(tefDeckMeter(30, false, true, NaN).hfDb - (-89.63)) < 0.05);
  ok('meter: no estimate = NaN SNR', Number.isNaN(tefDeckMeter(30, true, true, NaN).snr));
}

console.log(`${passes} passed, ${fails} failed`);
if (fails) process.exit(1);
