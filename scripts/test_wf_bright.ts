// test_wf_bright.ts — the waterfall brightness move (Stuart 12-02: "+5 is the sweet spot" → the old +5 reads 0).
// src/utils/wfBright.ts: the stored dB keeps its meaning; the label reads stored − 5; a ONE-TIME migration moves only the
// old untouched default (0, no wfBrightV marker) to 5. Also checks every default site agrees on WF_BRIGHT_BASE.
//   node --no-warnings scripts/test_wf_bright.ts
import { readFileSync } from 'node:fs';
import { WF_BRIGHT_BASE, WF_BRIGHT_V, migrateWfBright, readWfBrightView, wfBrightLabel, wfBrightShown } from '../src/utils/wfBright.ts';
import { DEFAULT_PROCESSOR_SETTINGS } from '../src/assets/signalProcessor.ts';

let pass = 0, fail = 0;
const ok = (c: boolean, what: string) => { c ? pass++ : fail++; console.log(`   ${c ? 'ok  ' : 'FAIL'} ${what}`); };

ok(WF_BRIGHT_BASE === 5, 'the base is 5 dB');
ok(DEFAULT_PROCESSOR_SETTINGS.wfBrightness === WF_BRIGHT_BASE, 'signalProcessor DEFAULTS start at the base');
ok(wfBrightShown(5) === 0 && wfBrightLabel(5) === '0' && wfBrightLabel(8) === '+3' && wfBrightLabel(0) === '-5',
   'labels read stored − 5 (5 → 0, 8 → +3, 0 → -5)');
ok(wfBrightShown(-15) === -20 && wfBrightShown(25) === 20, 'stored −15…+25 reads −20…+20');

// ── the migration ──
const a: Record<string, unknown> = { wfBrightness: 0, palette: 'Jet' };
ok(migrateWfBright(a) && a.wfBrightness === 5 && a.wfBrightV === WF_BRIGHT_V, 'old untouched 0 → 5, marker set');
const b: Record<string, unknown> = { wfBrightness: 7 };
ok(migrateWfBright(b) && b.wfBrightness === 7, "7 is the listener's own and stays 7");
const c: Record<string, unknown> = { wfBrightness: -3 };
migrateWfBright(c); ok(c.wfBrightness === -3, '-3 stays -3');
const d: Record<string, unknown> = {};
migrateWfBright(d); ok(d.wfBrightness === undefined && d.wfBrightV === WF_BRIGHT_V, 'absent stays absent (the default, 5, applies)');
// runs once: a listener who now picks −5 (stored 0) keeps it
a.wfBrightness = 0;
ok(!migrateWfBright(a) && a.wfBrightness === 0, 'runs once — a later stored 0 (shown −5) is kept');
// a round trip through JSON (the app's blob, the web prefs) keeps the marker
const e = JSON.parse(JSON.stringify(a)); ok(!migrateWfBright(e) && e.wfBrightness === 0, 'the marker survives JSON');

// ── a master view only READ here ──
const mv = { wfBrightness: 0 };
const r = readWfBrightView(mv);
ok(r.wfBrightness === 5 && mv.wfBrightness === 0 && !('wfBrightV' in r), "an older page's master 0 reads 5; the store's copy is not touched");
const mv2 = { wfBrightness: 0, wfBrightV: 2 };
ok(readWfBrightView(mv2).wfBrightness === 0, 'a marked master 0 stays 0');
ok(readWfBrightView({ wfBrightness: 9 }).wfBrightness === 9, 'a master 9 stays 9');

// ── every default site (source text: they are C++, Swift and HTML) ──
const src = (p: string) => readFileSync(new URL('../' + p, import.meta.url), 'utf8');
ok(/constexpr double WF_BRIGHT_BASE = 5;/.test(src('android/app/src/main/cpp/vibedsp/spectrum_processor.h'))
   && /double wfBrightness\s+= WF_BRIGHT_BASE;/.test(src('android/app/src/main/cpp/vibedsp/spectrum_processor.h')), 'Android processor default');
ok(/"wfBrightness", vibedsp::WF_BRIGHT_BASE\)/.test(src('android/app/src/main/cpp/spectrum/spectrum_jsi.cpp')), 'JSI fallback');
ok(/constexpr double WF_BRIGHT_BASE = 5;/.test(src('handheld-ui/src/settings.h')), 'handheld settings default');
ok(/double wfBrightness = 5;/.test(src('handheld-ui/src/wf/wf_signal.h')), 'handheld processor default');
ok(/static let wfBrightBaseDb: Double = 5/.test(src('spike/WristSDR/WristSDR/SignalProcessor.swift')), 'Jr processor base');
ok(/id="bright" min="-15" max="25" value="5"/.test(src('web/client/index.html')), 'web slider holds stored −15…+25, default 5');
ok(/id="demoBright" type="range" min="-15" max="25"/.test(src('website/index.html')), 'website demo slider');
const pt = src('web/client/src/portable.ts'), st = src('directory/public/store.html');
ok(/'wfBrightV'/.test(pt) && /'wfBrightV'/.test(st), 'the marker travels (portable.ts VIEW_KEYS and store.html)');

console.log(`wf brightness: ${pass} passed, ${fail} failed`);
process.exit(fail ? 1 : 0);
