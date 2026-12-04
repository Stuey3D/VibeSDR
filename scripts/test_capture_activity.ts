// test_capture_activity.ts — ★★ b101 THE GALLERY'S ACTIVITY BAR (src/utils/captureQuality.ts actRuns / actWords; Stuart
// 12-04): beside the SNR strip, where the radar canceller (violet) was working, from the record's "ca" (a byte per strip
// group: bit 0 the canceller — vibe_capture_quality.h). Bit 1 was the FM tracking filter, removed 12-04: the server never
// sends it now, but an OLDER item that has it must still render (teal), so it stays covered here. An older item (no "ca")
// or one nothing touched shows no bar; both clients and the server wired.
//   node --no-warnings scripts/test_capture_activity.ts
import { readFileSync } from 'node:fs';
import { ACT_RADAR, ACT_TRACK, actRuns, actWords, captureOf } from '../src/utils/captureQuality.ts';

let pass = 0, fail = 0;
const ok = (c: boolean, what: string) => { c ? pass++ : fail++; console.log(`   ${c ? 'ok  ' : 'FAIL'} ${what}`); };
const B64 = 'ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789-_';
const b64 = (v: number[]) => { let o = ''; for (let i = 0; i < v.length; i += 3) { const x = (v[i] << 16) | ((v[i + 1] ?? 0) << 8) | (v[i + 2] ?? 0);
  o += B64[(x >> 18) & 63] + B64[(x >> 12) & 63]; if (i + 1 < v.length) o += B64[(x >> 6) & 63]; if (i + 2 < v.length) o += B64[x & 63]; } return o; };

// 200 groups (a 400-line chart, 2 lines a group): the canceller on groups 50–99, the tracker 150–174, both 160–164
const groups = Array.from({ length: 200 }, (_, i) => (i >= 50 && i < 100 ? 1 : 0) | (i >= 150 && i < 175 ? 2 : 0) | (i >= 160 && i < 165 ? 1 : 0));
const base = { v: 1, sm: 'wefax', a: 12, st: b64(Array(200).fill(52)), rows: 400 };
const q = captureOf({ cq: { ...base, ca: b64(groups) } })!;
ok(!!q && !!q.act && q.act.length === 200, 'the record\'s "ca" parses to a value per strip group');
const runs = actRuns(q);
ok(runs.length === 4, `runs of one state, inactive left out (${runs.length})`);
ok(runs[0].radar && !runs[0].track && Math.abs(runs[0].top - 0.25) < 1e-9 && Math.abs(runs[0].height - 0.25) < 1e-9, 'the canceller: lines 101–200 of 400 (a quarter, from a quarter down)');
ok(runs[1].track && !runs[1].radar && runs[2].track && runs[2].radar && runs[3].track && !runs[3].radar, 'the tracker, then both, then the tracker');
ok(actWords(q, 0.3) === 'Lines 121–122: the radar canceller was active' && actWords(q, 0.81).startsWith('Lines 325–326: the radar canceller and the tracking filter'),
   'a tap names the lines and what worked');
ok(actWords(q, 0.05).endsWith('no clean-up was needed'), '…and where nothing did');
ok(captureOf({ cq: base })!.act === null && actRuns(captureOf({ cq: base })).length === 0, 'an older item (no "ca"): no bar');
ok(captureOf({ cq: { ...base, ca: b64(Array(200).fill(0)) } })!.act === null, 'all zero: no bar');
ok(ACT_RADAR !== ACT_TRACK, 'two colours');
ok(/cleanupToTap\(int bits\) \{\s*bits &= 1;/.test(readFileSync(new URL('../android/app/src/main/cpp/vibe_decoder_host.h', import.meta.url), 'utf8')),
   'the server never sends bit 1 now (the tracking filter is removed)');

const web = readFileSync(new URL('../web/client/src/galleryPanel.ts', import.meta.url), 'utf8');
const dom = readFileSync(new URL('../web/client/src/captureQualityDom.ts', import.meta.url), 'utf8');
const html = readFileSync(new URL('../web/client/index.html', import.meta.url), 'utf8');
const app = readFileSync(new URL('../src/components/GalleryOverlay.tsx', import.meta.url), 'utf8');
const cq = readFileSync(new URL('../android/app/src/main/cpp/vibe_capture_quality.h', import.meta.url), 'utf8');
const host = readFileSync(new URL('../android/app/src/main/cpp/vibe_decoder_host.h', import.meta.url), 'utf8');
const bg = readFileSync(new URL('../android/app/src/main/cpp/vibe_bgdecode.h', import.meta.url), 'utf8');
ok(html.includes('id="galCapAct"') && dom.includes('export function paintAct') && web.includes("paintAct($('galCapAct')"), 'web: the bar beside the strip');
ok(app.includes('<CaptureActivity') && app.includes('captureHasActivity(openQ)'), 'app: the bar beside the strip');
ok(cq.includes('"ca"') && cq.includes('void active(uint8_t bits)'), 'the server records it ("ca")');
ok(host.includes('void cleanupToTap(int bits)') && bg.includes('op == 0x0C') && bg.includes('cleanupToTap('), 'the host (listener) and the background runner tell the tap');

console.log(`\n${pass} passed, ${fail} failed`);
process.exit(fail ? 1 : 0);
