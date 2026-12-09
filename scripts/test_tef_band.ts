/**
 * The TEF's band snapshot under its dial — src/utils/tefBand.ts (Stuart 12-08), read by the web page and the app alike.
 *
 * Proves: the server's `tefBand` (exactly as vibe_tef_band.h json() writes it, inside dxlog.json) parses, a body without
 * one gives nothing (no DX Log → no bars); the bars in view, the tuned channel's bar from the LIVE level, stale bars
 * marked; AM / out-of-band views draw nothing; the footnote's words: "just now", "N min ago", then the scan's TIME once an
 * hour old (someone listening long), on this device's clock even when the server's clock is off; the live smoothing.
 *
 * Run: node --no-warnings scripts/test_tef_band.ts
 */
import { tefBandPart, tefBandForView, tefFootFit,
  tefBandKeep,
  parseTefBand, tefBandBars, tefBandFootnote, tefBandInView, tefBarFrac, tefLiveEma, TEF_BAR_STALE_S,
} from '../src/utils/tefBand.ts';

let fails = 0, passes = 0;
function ok(what: string, cond: boolean, detail = '') {
  if (cond) passes++; else { fails++; console.log(`FAIL ${what}${detail ? ' — ' + detail : ''}`); }
}

// ── the wire, as vibe_tef_band.h writes it (206 channels; 87.5 read 3.1 dBf by a scan, 96.1 42.5 by a listener) ──
const N = 206;
const lv: string[] = [], age: string[] = []; let src = '';
for (let i = 0; i < N; i++) {
  if (i === 0) { lv.push('3.1'); age.push('70'); src += 'S'; }
  else if (i === 86) { lv.push('42.5'); age.push('5'); src += 'L'; }
  else if (i === 100) { lv.push('20.0'); age.push(String(TEF_BAR_STALE_S + 10)); src += 'S'; }
  else { lv.push('null'); age.push('-1'); src += '-'; }
}
const body = `{"ok":true,"dial":true,"now":2000,"entries":[],"tefBand":{"lo":87500,"step":100,"scanAt":1940,`
  + `"lv":[${lv.join(',')}],"age":[${age.join(',')}],"src":"${src}"}}`;
const gotAt = 1_000_000;
const b = parseTefBand(JSON.parse(body), gotAt);
ok('parses', !!b && b.loKhz === 87500 && b.stepKhz === 100 && b.lv.length === N && b.scanAt === 1940 && b.serverNow === 2000);
ok('no tefBand → null (no DX Log, no bars)', parseTefBand(JSON.parse('{"ok":true,"entries":[]}'), gotAt) === null);
ok('all-null → null', parseTefBand({ tefBand: { lo: 87500, step: 100, lv: [null, null] } }, gotAt) === null);
ok('junk → null', parseTefBand(null, gotAt) === null && parseTefBand({ tefBand: 'x' }, gotAt) === null);

// ── the bars ──
const full = tefBandBars(b!, 87.5e6, 108e6, gotAt, null);
ok('three channels read → three bars', full.length === 3, String(full.length));
ok('bar Hz', full[0].hz === 87.5e6 && full[1].hz === 96.1e6 && full[2].hz === 97.5e6);
ok('stale marked', full[2].stale && !full[0].stale && !full[1].stale);
ok('frac scales to 70 dBf', Math.abs(full[1].frac - 42.5 / 70) < 1e-9 && tefBarFrac(90) === 1 && tefBarFrac(-5) === 0);
const zoom = tefBandBars(b!, 95e6, 97e6, gotAt, null);
ok('zoomed: only the bars in view', zoom.length === 1 && zoom[0].hz === 96.1e6);
const live = tefBandBars(b!, 87.5e6, 108e6, gotAt, { hz: 96.1e6, dbf: 55 });
ok('tuned channel = LIVE level', live.find((x) => x.hz === 96.1e6)!.live && live.find((x) => x.hz === 96.1e6)!.dbf === 55);
const liveEmpty = tefBandBars(b!, 87.5e6, 108e6, gotAt, { hz: 99.0e6, dbf: 12 });
ok('tuned to an unread channel → its live bar appears', liveEmpty.some((x) => x.hz === 99.0e6 && x.live));
const aging = tefBandBars(b!, 87.5e6, 108e6, gotAt + (TEF_BAR_STALE_S + 100) * 1000, null);
ok('bars age on the device clock between fetches', aging.find((x) => x.hz === 87.5e6)!.stale);

// ── the edge fade (Stuart 12-08: "shadowing on the edges … more off screen") ──
ok('full band: no fade (nothing off screen)', full.every((x) => x.edge === 1));
// 87.5 sits on the LEFT edge of a view starting at the band's own end → sharp; 96.1 near the right edge of 87.5–96.2 → faded
const lowEnd = tefBandBars(b!, 87.5e6, 96.2e6, gotAt, null);
ok('at the band end: the bar stays sharp', lowEnd.find((x) => x.hz === 87.5e6)!.edge === 1);
ok('band continues right: the bar by the right edge fades', lowEnd.find((x) => x.hz === 96.1e6)!.edge < 0.5);
const mid = tefBandBars(b!, 94e6, 98e6, gotAt, null);
ok('mid-view bar not faded', mid.find((x) => x.hz === 96.1e6)!.edge === 1);
ok('fade never vanishes a bar outright', lowEnd.every((x) => x.edge >= 0.08));
ok('the live bar never fades', tefBandBars(b!, 96.05e6, 99e6, gotAt, { hz: 96.1e6, dbf: 40 }).find((x) => x.live)!.edge === 1);

// ── in view ──
ok('FM view in view', tefBandInView(b, 88e6, 90e6));
ok('AM view not', !tefBandInView(b, 0.5e6, 1.7e6));
ok('OIRT 65–74 not', !tefBandInView(b, 65e6, 74e6));
ok('null not', !tefBandInView(null, 88e6, 108e6));

// ── the footnote ──
const clock = (d: Date) => `${String(d.getUTCHours()).padStart(2, '0')}:${String(d.getUTCMinutes()).padStart(2, '0')}`;
ok('one minute → "1 min ago"', tefBandFootnote(b!, gotAt, clock) === 'Spectrum snapshot from the DX scan 1 min ago',
   tefBandFootnote(b!, gotAt, clock));
const fresh = { ...b!, scanAt: 1990 };
ok('"just now"', tefBandFootnote(fresh, gotAt, clock) === 'Spectrum snapshot from the DX scan just now');
ok('minutes count on between fetches', tefBandFootnote(b!, gotAt + 20 * 60_000, clock) === 'Spectrum snapshot from the DX scan 21 min ago');
// an hour on: the scan's time instead — scanAt 1940 on the server = 32:20 UTC-epoch seconds; our clock = server's here
const longB = { ...b!, serverNow: 1940 + 2 * 3600, scanAt: 1940, gotAtMs: (1940 + 2 * 3600) * 1000 };
ok('an hour+ old → the TIME of the scan', tefBandFootnote(longB, longB.gotAtMs, clock) === 'Spectrum snapshot from the DX scan at 00:32',
   tefBandFootnote(longB, longB.gotAtMs, clock));
// the server's clock 10 minutes fast: the time is shown on OUR clock
const skew = { ...longB, gotAtMs: longB.gotAtMs - 600_000 };
ok('server clock skew corrected', tefBandFootnote(skew, skew.gotAtMs, clock) === 'Spectrum snapshot from the DX scan at 00:22',
   tefBandFootnote(skew, skew.gotAtMs, clock));
ok('no scan yet', tefBandFootnote({ ...b!, scanAt: 0 }, gotAt, clock) === 'Spectrum snapshot: waiting for the DX scan');

// ── live smoothing ──
ok('EMA first = value', tefLiveEma(null, 40) === 40);
ok('EMA moves 30 %', Math.abs(tefLiveEma(40, 50) - 43) < 1e-9);

// ★★ 12-08 a page keeps its own settled reading (the noise-floor bar vanished on tuning away)
{
  const b = { loKhz: 87500, stepKhz: 100, lv: [null, null, null] as Array<number | null>, age: [-1, -1, -1], src: '---', scanAt: 0, serverNow: 0, gotAtMs: 1_000_000 };
  ok('keep: on the raster', tefBandKeep(b, 87600, 8.5, 1_060_000) === true);
  ok('keep: level set', b.lv[1] === 8.5 && b.lv[0] === null && b.lv[2] === null);
  ok('keep: reads as 0 s old now', Math.abs(b.age[1] + (1_060_000 - b.gotAtMs) / 1000 - 0) < 1e-9);
  ok('keep: marked listener', b.src === '-L-');
  ok('keep: off raster refused', tefBandKeep(b, 87650, 9, 1_060_000) === false && tefBandKeep(b, 88000, 9, 1_060_000) === false);
  const bars = tefBandBars(b, 87.45e6, 87.75e6, 1_060_000);
  ok('keep: shows as a bar, not stale', bars.some((x) => x.hz === 87.6e6 && !x.stale));
}

// ★★ 12-09 OIRT / extended strips ride in "more"
{
  const lvO = Array(274).fill(null); lvO[140] = 20;
  const lvM = Array(206).fill(null); lvM[122] = 45;
  const j = { now: 1000, tefBand: { lo: 87500, step: 100, scanAt: 900, lv: lvM, age: lvM.map(() => 0), src: '',
    more: [{ lo: 65810, step: 30, scanAt: 900, lv: lvO, age: lvO.map(() => 0), src: '' }] } };
  const b = parseTefBand(j, 0)!;
  ok('more parsed: one OIRT strip', b.more?.length === 1 && b.more[0].stepKhz === 30);
  ok('the part for 70.01 is OIRT, for 99.7 the main band', tefBandPart(b, 70010)?.loKhz === 65810 && tefBandPart(b, 99700)?.loKhz === 87500);
  ok('75.0 (between ranges) has no strip', tefBandPart(b, 75000) === null);
  ok('a view over 68–72 MHz draws OIRT', tefBandForView(b, 68e6, 72e6)?.loKhz === 65810);
  ok('a keep on OIRT 70.01 lands in its strip', tefBandKeep(b, 70040, 33, 0) && b.more![0].lv[141] === 33);
  const only = parseTefBand({ now: 1, tefBand: { lo: 87500, step: 100, scanAt: 0, lv: Array(206).fill(null), age: [], src: '',
    more: [{ lo: 65810, step: 30, scanAt: 1, lv: lvO, age: [], src: '' }] } }, 0);
  ok('only OIRT readings yet: the OIRT strip stands in', only?.loKhz === 65810);
}
{ // ★★ 12-09 the footnote fitted before the LOCAL · DX · BOTH switch (Stuart's phone: it ran under it)
  const m = (t: string) => t.length * 6.6;
  const full = 'Spectrum snapshot from the DX scan just now';
  ok('room enough: the whole sentence + names', tefFootFit(full, 36, 2000, m) === full + ' \u00b7 36 more names \u2014 zoom in');
  ok('no names hidden: nothing added', tefFootFit(full, 0, 2000, m) === full);
  const phone = tefFootFit(full, 36, 300, m);
  ok('a phone: the short form, still counting the names', phone.startsWith('Snapshot just now') && phone.includes('36') && m(phone) <= 300);
  const tiny = tefFootFit(full, 36, 80, m);
  ok('very narrow: cut with an ellipsis, never wider than the room', tiny.endsWith('\u2026') && m(tiny) <= 80);
  ok('no room: nothing drawn', tefFootFit(full, 3, 0, m) === '');
  for (const r of [40, 120, 200, 260, 340, 420]) ok(`room ${r}: fits`, m(tefFootFit(full, 12, r, m)) <= r);
}
console.log(`${passes} passed, ${fails} failed`);
if (fails) process.exit(1);
