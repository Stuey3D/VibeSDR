/**
 * test_tef_app_screen.ts — the app's TEF / FM-DX screen parity pieces (12-10): the listener's look (tefLook.ts), the
 * dial's name placement (tefDialLayout.ts — the web's tefNamesPaint rules), the shared station list (tefDial.ts), and
 * FM-DX Adaptive NR's SNR (fmdxNr.ts).
 * Run: node --no-warnings scripts/test_tef_app_screen.ts
 */
import { parseTefLook, serialiseTefLook, TEF_LOOK_DEFAULT, lookRows, lookLabel, hexToRgbStr, barColour, barFloor } from '../src/utils/tefLook.ts';
import { tefDialLayout, dxAgeHours, pointerAlpha, dialRowsFit, dialHeightFor } from '../src/utils/tefDialLayout.ts';
import { tefDialList, tefDxStatusText } from '../src/utils/tefDial.ts';
import { hifiInit, hifiStep, saLit, saCap, SA_FLOOR, SA_TOP, SA_SEGS, paceInit, paceIn, paceOut, PACE_HOLD_MS, type BandsMeasure } from '../src/utils/hifiAnalyser.ts';
import { fmdxSnrFromSig, FmdxSnrAverager, snrWorthSending, webTefGFactor, phoneFmSdrFactor, fmdxFmSdrArg, fmdxNrSettledPct,
  fmdxNrOldPct, FMDX_ASIDE_SNR_DB } from '../src/utils/fmdxNr.ts';
import { readFileSync } from 'node:fs';
import { progArtFit, tefMediaCol } from '../src/utils/tefVibe.ts';

let fails = 0, passes = 0;
const ok = (name: string, cond: boolean, extra = '') => {
  if (cond) passes++; else { fails++; console.log(`FAIL ${name} ${extra}`); }
};

// ── the look ──
{
  ok('look: default from nothing', JSON.stringify(parseTefLook(null)) === JSON.stringify(TEF_LOOK_DEFAULT));
  ok('look: garbage = default', JSON.stringify(parseTefLook('{oops')) === JSON.stringify(TEF_LOOK_DEFAULT));
  const l = parseTefLook(JSON.stringify({ dial: '#FF0000', stn: 'red', barMode: 'snr', dxShow: 'dx', np: '#00ff00' }));
  ok('look: hex kept (lower case)', l.dial === '#ff0000' && l.np === '#00ff00');
  ok('look: not a hex = unset', l.stn === null);
  ok('look: mode + switch', l.barMode === 'snr' && l.dxShow === 'dx');
  ok('look: round trip', serialiseTefLook(parseTefLook(serialiseTefLook(l))) === serialiseTefLook(l));
  ok('look: the 12-08 bar colour migrates', parseTefLook(null, '58,159,216').bar === '#3a9fd8');
  ok('look: a saved look wins over the old key', parseTefLook('{}', '214,90,176').bar === null);
  ok('rgb str', hexToRgbStr('#3a9fd8') === '58,159,216' && hexToRgbStr('nope') === null);
  // ★ AGENTS.md: rows that change nothing are not offered
  ok('rows: TEF with a DX Log', lookRows({ bars: true, dx: true, rds: true }).join() === 'needle,dial,stn,dx,bar,ps,np,rt');
  ok('rows: FM-DX = no bars, no DX', lookRows({ bars: false, dx: false, rds: true }).join() === 'needle,dial,stn,ps,np,rt');
  ok('label: no DX Log = plain station names', lookLabel('stn', false) === 'STATION NAMES COLOUR' && lookLabel('stn', true) === 'LOCAL STATIONS COLOUR');
  ok('bars: single colour', barColour('', 40, 0.5, 0, [1, 2, 3], null).join() === '1,2,3');
  ok('bars: SNR red at the floor', barColour('snr', 10, 0.1, 10, [1, 2, 3], null)[0] === 230);
  ok('bars: SNR green well over it', barColour('snr', 50, 0.7, 10, [1, 2, 3], null)[1] === 230);
  // ★★ 12-12 VFO NEEDLE COLOUR (the web's vfoColor row over DIAL COLOUR — Stuart: "also the VFO colour is missing here")
  ok('needle: kept, unset by default, reset by ALL COLOURS TO DEFAULT', parseTefLook('{"needle":"#36C9C6"}').needle === '#36c9c6'
    && TEF_LOOK_DEFAULT.needle === null);
  { const sheet = readFileSync(new URL('../src/components/TefLookSheet.tsx', import.meta.url), 'utf8');
    const scr = readFileSync(new URL('../src/screens/TunerScreen.tsx', import.meta.url), 'utf8');
    const dial = readFileSync(new URL('../src/components/FmdxDial.tsx', import.meta.url), 'utf8');
    ok('needle: both dials draw it', (scr.match(/needleRgb=\{lookRgb\(look\.needle\)\}/g) ?? []).length === 2
      && /const vfoRgb = needleRgb \?\? RED_RGB;/.test(dial) && !/rgba\(\$\{RED_RGB\}/.test(dial));
    // ★★ 12-12 the header row went: DRUMS / KEYS and the tour live in the cog's MENU, the name + ♥ in the SERVERS chip
    ok('header: no header row on the TEF screen', !/styles\.header\b/.test(scr) && !/fmdxTourBtn/.test(scr));
    ok('menu: TUNE WITH drums / keys', /TUNE WITH/.test(sheet) && /onToggleKeys=\{toggleKeys\}/.test(scr));
    ok('menu: REPLAY THE TOUR (closes the sheet, then the tour)', /REPLAY THE TOUR/.test(sheet)
      && /setLookOpen\(false\); setTimeout\(\(\) => tunerTour\.restart\(\)/.test(scr));
    ok('menu: pad-navigable (usePanelNav)', /usePanelNav\(visible/.test(sheet) && /NavCtx\.Provider/.test(sheet));
    ok('dial: sized without the reclaimed header (it goes below the dial)', /fmdxLayout\(\s*scrollBox\.w - padL - padR,\s*sizeH - 14/.test(scr));
    // ★★ 12-12 THE FINE KEY on the TEF screens (Stuart: "the Fine button is missing … between the tune buttons")
    const keys = readFileSync(new URL('../src/components/TunerKeys.tsx', import.meta.url), 'utf8');
    ok('fine key: passed where the step has a finer one', /vfoFine=\{fineOffered \? fineKey : null\}/.test(scr) && /const fineOffered = tefFineHz > 0;/.test(scr));
    ok('fine key: latched, the keys step the fine step and re-arm', /if \(fs > 0\) fineRun\(\(l, n\) => l\.keep\(n\)\);\s*const sHz = fs > 0 \? fs : step;/.test(scr));
    ok('fine key: the step button shows FINE while latched', /fineStep=\{fineOn && fineOffered \? tefFineHz : null\}/.test(scr));
    ok('fine key: unlit when off, lit when on', /color: on && !lampOff \? \(fp\.controls\.hot \?\? fp\.controls\.core\) : LAMP_OFF_INK/.test(keys)
      && /lightReach=\{lampOff \|\| !on \? 0 : keyLightReach\(4\)\}/.test(keys));
    ok('fine key: on the pad / keyboard highlight', /screenNavRef\('fineKey'/.test(keys));
    ok('fine key: the radio glyph hides only for the A/B key', /\{!abKey && <Path path=\{glyphPath\}/.test(keys) && !/fineKey && !abKey \?/.test(keys));
    ok('tail: never hangs beside the deck through the station strip', /const tailCredit = !tabletop && !vtsH && deckBox/.test(scr));
    ok('fine key: never wider than the gap', /Math\.max\(Math\.min\(26, gapW - 2\)/.test(keys));
    ok('listeners: the SHARED TUNER banner on both kinds (no vt gate)', /sharedDial=\{st && st\.users > 0 && !paused/.test(scr)); }
  ok('bars: floor = 10th percentile', barFloor([50, 1, 2, 3, 4, 5, 6, 7, 8, 9]) === 2);
}

// ── the dial's names (the web's tefNamesPaint rules) ──
{
  const W = 400, lo = 96e6, hi = 100e6;
  const x = (hz: number) => ((hz - lo) / (hi - lo)) * W;
  const m = (t: string) => t.length * 7;
  const base = { x, w: W, tunedHz: 0, fit: 6, measureName: m, measureTag: m };
  const L = tefDialLayout({ ...base, items: [{ hz: 96.5e6, name: 'Left', src: 'rds' }, { hz: 99.5e6, name: 'Right', src: 'rds' }] });
  ok('dial: left half reads right', L.blocks.find((b) => b.hz === 96.5e6)?.flip === false);
  ok('dial: right half reads left', L.blocks.find((b) => b.hz === 99.5e6)?.flip === true);
  const E = tefDialLayout({ ...base, items: [{ hz: 96.02e6, name: 'A very long station name indeed', src: 'rds' }] });
  ok('dial: at the left edge it still reads right', E.blocks[0].flip === false);
  // saved ones get a row before locals and other names
  const crowd = [96.9e6, 96.95e6, 97.0e6].map((hz, i) => ({ hz, name: `Name${i}`, src: 'rds' as const }));
  const T = tefDialLayout({ ...base, fit: 1, items: [...crowd, { hz: 96.97e6, name: 'Saved', src: 'user' }] });
  ok('dial: a SAVED station wins the only row', T.blocks.some((b) => b.lines[0].name === 'Saved'), JSON.stringify(T.blocks.map((b) => b.lines[0].name)));
  ok('dial: the rest are counted, not silently gone', T.hidden === 3);
  const tuned = tefDialLayout({ ...base, fit: 1, tunedHz: 96.9e6, items: [...crowd, { hz: 96.97e6, name: 'Saved', src: 'user' }] });
  ok('dial: the tuned one always shows, drawn last', tuned.blocks[tuned.blocks.length - 1].hz === 96.9e6 && tuned.blocks[tuned.blocks.length - 1].tuned);
  // co-channel block
  const C = tefDialLayout({ ...base, items: [{ hz: 97e6, name: 'One', tag: '(DX 2|3h)', src: 'rds' }, { hz: 97e6, name: 'Two', tag: '(L)', src: 'rds' }] });
  ok('dial: co-channel = one block of two lines', C.blocks.length === 1 && C.blocks[0].lines.length === 2);
  // a bare DX PI is a pointer, not a row
  const P = tefDialLayout({ ...base, items: [{ hz: 98e6, name: 'PI: C201', tag: '(DX 1|5h)', src: 'rds' }] });
  ok('dial: nameless DX = pointer', P.blocks.length === 0 && P.pointers.length === 1 && Math.abs(P.pointers[0].ageH - 5) < 1e-9);
  const PT = tefDialLayout({ ...base, tunedHz: 98e6, items: [{ hz: 98e6, name: 'PI: C201', tag: '(DX 1|5h)', src: 'rds' }] });
  ok('dial: …a label again when tuned', PT.blocks.length === 1 && PT.pointers.length === 0);
  // ★★ 12-11 an UNIDENTIFIED (no RDS) catch is a pointer too — never a row of text; tuned, its label returns
  const U = tefDialLayout({ ...base, items: [{ hz: 97.3e6, name: 'UNIDENTIFIED', tag: '(DX 65|10m)', src: 'rds' }, { hz: 99e6, name: 'Smooth', tag: '(DX 2|1h)', src: 'rds' }] });
  ok('dial: UNIDENTIFIED DX = pointer', U.pointers.length === 1 && U.blocks.length === 1 && U.blocks[0].lines[0].name === 'Smooth');
  const UT = tefDialLayout({ ...base, tunedHz: 97.3e6, items: [{ hz: 97.3e6, name: 'UNIDENTIFIED', tag: '(DX 65|10m)', src: 'rds' }] });
  ok('dial: …UNIDENTIFIED labelled when tuned', UT.blocks.length === 1 && UT.pointers.length === 0);
  ok('dial: ages', dxAgeHours('(DX 3|now)') === 0 && dxAgeHours('(DX 3|30m)') === 0.5 && dxAgeHours('(DX 3|2d)') === 48);
  ok('dial: fresh pointer solid + glowing', pointerAlpha(0).fillA === 1 && pointerAlpha(0).glow);
  ok('dial: 12 h = outline only', pointerAlpha(12).fillA === 0 && !pointerAlpha(12).glow);
  ok('dial: a day old dims to 0.4', Math.abs(pointerAlpha(24).lineA - 0.4) < 1e-9);
  // the switch, only while the key shows
  const items = [{ hz: 97e6, name: 'Loc', tag: '(L)', src: 'rds' as const }, { hz: 98e6, name: 'Far', tag: '(DX 1|1h)', src: 'rds' as const }];
  ok('dial: LOCAL hides DX', tefDialLayout({ ...base, tunedHz: 99.9e6, items, dxShow: 'local', keyShown: true }).blocks.map((b) => b.lines[0].name).join() === 'Loc');
  ok('dial: DX hides locals', tefDialLayout({ ...base, tunedHz: 99.9e6, items, dxShow: 'dx', keyShown: true }).blocks.map((b) => b.lines[0].name).join() === 'Far');
  ok('dial: no key = no filter', tefDialLayout({ ...base, items, dxShow: 'dx', keyShown: false }).blocks.length === 2);
  ok('dial: rows fit', dialRowsFit(34, 200, 26) === 8);
  ok('dial: height follows rows, capped', dialHeightFor(3, 26, 100, 200, 400) === 226 && dialHeightFor(24, 26, 100, 200, 300) === 300);
}

// ── the shared station list (moved from the web chunk) ──
{
  const now = Date.now() / 1000;
  const list = tefDialList([{ frequency: 96.3e6, name: 'Heart', manual: false }, { frequency: 107.8e6, name: 'Inspiration', manual: true }],
    [{ frequency: 99e6, name: 'Mine' }], [], () => false,
    [{ freqKhz: 96300, ps: 'Heart', pi: 'C363', class: 'local', timesHeard: 9, lastHeard: now },
     { freqKhz: 101100, pi: 'C201', class: 'dx', timesHeard: 2, lastHeard: now - 3 * 3600 }], new Date());
  ok('list: learnt = rds, owner = server, mine = user', list.find((s) => s.name === 'Heart')?.src === 'rds'
     && list.find((s) => s.name === 'Inspiration')?.src === 'server' && list.find((s) => s.name === 'Mine')?.src === 'user');
  ok('list: local tagged (L)', list.find((s) => s.name === 'Heart')?.tag === '(L)');
  ok('list: a nameless DX catch', list.some((s) => s.name === 'PI: C201' && s.tag === '(DX 2|3h)'));
  ok('status: learning', tefDxStatusText({ entries: [], bootstrap: true, ends: 3600 * 5, now: 0, at: Date.now() }, Date.now()).startsWith('DX Log learning'));
  ok('status: the key', tefDxStatusText({ entries: [], bootstrap: false, ends: 0, now: 0, at: 0 }, 0).startsWith('(L)'));
}

// ── FM-DX Adaptive NR's SNR (the server's TEF FM level rule, averaged) ──
{
  ok('snr: 15 dBf = 13 dB (the whole slider; +5 cleaner stream, 12-14)', fmdxSnrFromSig(15) === 13 && fmdxNrSettledPct(fmdxSnrFromSig(15), 75) === 75);
  ok('snr: 27 dBf and up stand aside (12-14)', fmdxNrSettledPct(fmdxSnrFromSig(27), 75) === 0 && fmdxNrSettledPct(fmdxSnrFromSig(26), 75) > 0);
  ok('snr: 27 dBf runs light (Stuart 12-12: NR72 on a clean station)', fmdxNrSettledPct(fmdxSnrFromSig(27), 75) < 50);
  ok('snr: clamped', fmdxSnrFromSig(-20) === 0 && fmdxSnrFromSig(200) === 60);
  ok('snr: no reading = NaN', Number.isNaN(fmdxSnrFromSig(NaN)) && Number.isNaN(fmdxSnrFromSig(-99)));
  // a weak station flickering ±6 dBf at 5 Hz: the average barely moves (never pumps)
  const a = new FmdxSnrAverager();
  let v = 0, minV = 99, maxV = -99;
  for (let i = 0; i < 200; i++) {
    v = a.push(20 + (i % 2 ? 6 : -6), 96.3e6, i * 200);
    if (i > 50) { minV = Math.min(minV, v); maxV = Math.max(maxV, v); }
  }
  ok('avg: ±6 dBf flicker → under 1 dB of swing', maxV - minV < 1, `${minV.toFixed(2)}..${maxV.toFixed(2)}`);
  ok('avg: settles on the mean', Math.abs(v - fmdxSnrFromSig(20)) < 0.6, v.toFixed(2));
  ok('avg: a retune starts afresh', Math.abs(a.push(50, 97e6, 41_000) - fmdxSnrFromSig(50)) < 1e-9);
  // a step: takes seconds, not a frame
  const b = new FmdxSnrAverager();
  for (let i = 0; i < 50; i++) b.push(15, 96.3e6, i * 200);
  const after1s = (() => { let r = 0; for (let i = 50; i < 55; i++) r = b.push(45, 96.3e6, i * 200); return r; })();
  ok('avg: a 30 dB jump moves it < 1/3 in a second', after1s - 8 < (fmdxSnrFromSig(45) - 8) / 3, after1s.toFixed(2));
  ok('send: half a dB or more', snrWorthSending(10, 10.6) && !snrWorthSending(10, 10.3) && snrWorthSending(NaN, 3) && !snrWorthSending(3, NaN));
}

// ── ★★★ 12-12 FM-DX Adaptive = the web's TEF rule (G on two ears, aside at full quieting) ──
{
  let worst = 0;
  for (let snr = 0; snr <= 60; snr += 0.25) for (const st of [0.5, 0.9375, 1.25, 2.0]) {
    worst = Math.max(worst, Math.abs(phoneFmSdrFactor(fmdxFmSdrArg(snr), st) - webTefGFactor(snr, st)));
  }
  ok('G: the phones\' fmSdrFactor on (snr − 3.1)/1.6 IS the web\'s TEF G curve', worst < 1e-5, worst.toExponential(2));
  ok('G: unknown figure = the whole slider', fmdxNrSettledPct(NaN, 75) === 75);
  ok('aside: 27 dBf and up = NR00 (12-14)', fmdxSnrFromSig(27) >= FMDX_ASIDE_SNR_DB && fmdxNrSettledPct(fmdxSnrFromSig(40), 75) === 0);
  ok('aside: a 60 dBf local = NR00 (627 held NR15)', fmdxNrSettledPct(fmdxSnrFromSig(60), 75) === 0 && Math.round(fmdxNrOldPct(fmdxSnrFromSig(60), 75)) === 15);
  ok('weak: 15 dBf = the whole slider', Math.round(fmdxNrSettledPct(fmdxSnrFromSig(15), 75)) === 75);
  ok('never above the slider', [0, 10, 20, 30, 39].every((d) => fmdxNrSettledPct(fmdxSnrFromSig(d), 75) <= 75 + 1e-9));
  // the native readers carry the same numbers
  const sw = readFileSync(new URL('../ios/VibeSDR/VibePowerModule.swift', import.meta.url), 'utf8');
  const kt = readFileSync(new URL('../android/app/src/main/java/com/vibesdr/app/VibeFmdxNr.kt', import.meta.url), 'utf8');
  // ★★★ 12-12 two ears run G ITSELF (vibe_fmg_* = vnr_side, test_fm_g_nr.cpp bit-identical), fed the figure as is — not the
  //     linked VoiceNR at G's level ("underwater"); aside = strength 0
  ok('iOS: G engine on two ears, figure as is + aside', sw.includes('vibe_fmg_process(g, l, r, Int32(n), st, fxNrAuto ? 1 : 0, snr)') && sw.includes('fxNrSnr >= 32')
     && !/if stereo \{ vibe_voicenr_process_linked/.test(sw));
  ok('Android: same', kt.includes('g.process(l, r, n, st, auto, snr)') && kt.includes('snrDb >= 32f') && !kt.includes('processLinked'));
  // ★★★ the badge on FM: the TEF screen opts out of ControlsBar's broadcast-FM rule
  const cb = readFileSync(new URL('../src/components/ControlsBar.tsx', import.meta.url), 'utf8');
  const ts = readFileSync(new URL('../src/screens/TunerScreen.tsx', import.meta.url), 'utf8');
  ok('badge: ControlsBar lets a screen keep it on WFM', /bcastFm = [^;]*&& !dspOnBroadcastFm/.test(cb));
  ok('badge: the TEF screen does', /dspNr=\{tefNrOn\}[\s\S]{0,600}dspOnBroadcastFm\n/.test(ts));
  ok('badge: holds the last level on a gap', !ts.includes('if (!Number.isFinite(live)) { if (shown !== -1)'));
  if (process.env.FMDX_NR_TABLE) {
    console.log('dBf  figure  627(slider75)  web-TEF/now(75)  627(100)  now(100)');
    for (const d of [5, 10, 15, 20, 25, 28, 30, 32, 35, 38, 40, 45, 50, 60, 70]) {
      const f = fmdxSnrFromSig(d);
      console.log(`${String(d).padStart(3)}  ${f.toFixed(1).padStart(6)}  NR${String(Math.round(fmdxNrOldPct(f, 75))).padStart(2, '0')}           NR${String(Math.round(fmdxNrSettledPct(f, 75))).padStart(2, '0')}             NR${String(Math.round(fmdxNrOldPct(f, 100))).padStart(2, '0')}      NR${String(Math.round(fmdxNrSettledPct(f, 100))).padStart(2, '0')}`);
    }
  }
}

// ── ★★★ 12-12 a VIBESERVER TEF's two ears on the phone = the web's G (Stuart: "all TEF radios to perform the same") ──
{
  const sw = readFileSync(new URL('../ios/VibeSDR/VibePowerModule.swift', import.meta.url), 'utf8');
  const kt = readFileSync(new URL('../android/app/src/main/java/com/vibesdr/app/VibeClientNr.kt', import.meta.url), 'utf8');
  ok('TEF iOS: G on kClientFx two ears, figure mapped', sw.includes('let fmSdr = twoEars && side.flags & ClientNrSide.serverNotch == 0')
     && sw.includes('fx ? (side.snrDb - 3.1) / 1.6 : side.snrDb'));
  ok('TEF Android: same', kt.includes('setFmSdr(twoEars && (side.flags and F_SERVER_NOTCH) == 0, if (fx) (side.snrDb - 3.1f) / 1.6f else side.snrDb)'));
  // ★★★ 12-12 …and the ENGINE is G's (Stuart: the app "more compressed, underwater" at the same level): FM's two ears (no
  //     kServerNotch) through vibe_fmg_*, only AM stereo / Binaural AM (kServerNotch) LINKED
  ok('TEF iOS: FM two ears run G, linked only with kServerNotch', sw.includes('vibe_fmg_process(g, l, r, Int32(n), cnrStrength, cnrAuto ? 1 : 0, gSnr)')
     && /if side\.flags & ClientNrSide\.serverNotch == 0 \{[\s\S]{0,700}\} else if let h = cnrEngine\(sr, side, twoEars: true\) \{ vibe_voicenr_process_linked/.test(sw)
     && sw.includes('let gSnr: Float = fx || !side.snrDb.isFinite ? side.snrDb : min(60, max(0, 3.1 + 1.6 * side.snrDb))'));
  ok('TEF Android: same', kt.includes('val lv = g.process(f, bufR, n, strength, auto, gSnr)')
     && /if \(\(side\.flags and F_SERVER_NOTCH\) == 0\) \{[\s\S]{0,700}\} else \{ nrEngine\(rate, side, twoEars = true\)\.processLinked/.test(kt)
     && kt.includes('if ((side.flags and F_CLIENT_FX) != 0) side.snrDb else (3.1f + 1.6f * side.snrDb).coerceIn(0f, 60f)'));
  ok('TEF: aside skips the NR + NR00 on both', /!\(cnrAuto && side\.flags & ClientNrSide\.autoAside != 0\)/.test(sw) && /!\(auto && \(side\.flags and F_AUTO_ASIDE\) != 0\)/.test(kt));
  // the app's settled level on a TEF frame (figure from the server, USN included; aside = the server's flag at >= 40 dBf)
  const pctOf = (st: number) => (st <= 1 ? st * 80 : 80 + (st - 1) * 20);
  const strOf = (p: number) => (p <= 80 ? p / 80 : 1 + (p - 80) / 20);
  const app = (snr: number, sl: number, aside: boolean) => aside ? 0 : pctOf(strOf(sl) * phoneFmSdrFactor(fmdxFmSdrArg(snr), strOf(sl)));
  const web = (snr: number, sl: number, aside: boolean) => aside ? 0 : pctOf(strOf(sl) * webTefGFactor(snr, strOf(sl)));
  const old = (snr: number, sl: number, aside: boolean) => aside ? 0 : fmdxNrOldPct(snr, sl);
  let worst = 0;
  for (let snr = 0; snr <= 60; snr += 0.5) for (const sl of [25, 50, 75, 100]) worst = Math.max(worst, Math.abs(app(snr, sl, false) - web(snr, sl, false)));
  ok('TEF: app = web at every figure 0–60 dB, sliders 25–100', worst < 1e-3, worst.toExponential(2));
  if (process.env.FMDX_NR_TABLE) {
    console.log('\nVibeServer TEF, two ears — server figure (dB) → settled NR (old app | app now | web)');
    const rows: Array<[string, number, boolean]> = [['96.3 13.6 dBf USN 12 % (~14)', 14, false],
      ['figure 10', 10, false], ['figure 18', 18, false], ['Smooth 27 dBf USN 5 %', 25.8, false], ['figure 22', 22, false],
      ['figure 26', 26, false], ['figure 30', 30, false], ['figure 34', 34, false], ['local ≥ 40 dBf (kAutoAside)', 40, true]];
    for (const sl of [75, 100]) for (const [nm, f, a] of rows) {
      const r = (fn: typeof app) => `NR${String(Math.round(fn(f, sl, a))).padStart(2, '0')}`;
      console.log(`slider ${sl}  ${nm.padEnd(30)} ${f.toFixed(1).padStart(5)}  ${r(old)} | ${r(app)} | ${r(web)}`);
    }
  }
}

// ── ★★★ 12-12 the programme picture: fitted to its own shape in the logo's column, right edge shared ──
{
  const a = progArtFit(4 / 3, 168, 200);
  ok('art: 4:3 takes the column width', a.w === 168 && a.h === 126, JSON.stringify(a));
  const b = progArtFit(4 / 3, 320, 110);
  ok('art: the height cap stops it first', b.h === 110 && b.w === 147, JSON.stringify(b));
  ok('art: unknown shape = the whole box', JSON.stringify(progArtFit(0, 96, 96)) === JSON.stringify({ w: 96, h: 96 }));
  const ts = readFileSync(new URL('../src/screens/TunerScreen.tsx', import.meta.url), 'utf8');
  ok('art: logo frame + picture share the column width', ts.includes('const logoW = progArt ? card.colW : logoSz') && ts.includes('artSize={card.colW}'));
  ok('logo: no frame (the web frames neither), fitted to its shape, right-aligned', !ts.includes('styles.idLogo,') && ts.includes('progArtFit(logoAr, logoW, progArt || !card.wide ? logoSz : card.colH)')
     && /idLogoBare: \{ alignItems: 'flex-end'/.test(ts));
  // ★★★ 12-12 THE PICTURE IS THE BIG ONE, the logo shrinks (Stuart, Mac, Radio 2 + Pick of the Pops) — the web's shares
  const m = tefMediaCol(320);
  ok('col: web at 320 — logo 150 tall with a picture, picture up to 240, column 398', m.logoArtH === 150 && m.artH === 240 && m.colH === 398, JSON.stringify(m));
  for (const W of [96, 150, 178, 240, 320]) {
    const c = tefMediaCol(W);
    const slide = progArtFit(320 / 240, W, c.artH), logo169 = progArtFit(16 / 9, W, c.logoArtH), logoAlone = progArtFit(16 / 9, W, c.colH);
    ok(`col ${W}: a RadioVIS 4:3 slide fills the big slot (full width)`, slide.w === W && Math.abs(slide.h - c.artH) <= 1, JSON.stringify(slide));
    ok(`col ${W}: the picture outsizes the shrunk logo (16:9) both ways`, slide.w > logo169.w && slide.h > logo169.h, JSON.stringify([slide, logo169]));
    ok(`col ${W}: with no picture the logo grows back to the full width`, logoAlone.w === W && logoAlone.w > logo169.w, JSON.stringify(logoAlone));
    ok(`col ${W}: the column's height is the same with or without`, c.logoArtH + 8 + c.artH === c.colH);
  }
  ok('col: the card uses the web shares, no readings cap on the picture', ts.includes('const mc = tefMediaCol(colW)') && !ts.includes('cardMainH - logoArt')
     && ts.includes('artH={card.artH}'));
  const ar = readFileSync(new URL('../src/components/AdvRdsReadout.tsx', import.meta.url), 'utf8');
  ok('art: the same 6 pt radius as the logo, right-aligned', ar.includes('height: fit.h, borderRadius: 6') && ar.includes("artBox: { alignItems: 'flex-end'"));
}

// ── the hi-fi analyser's ballistics (the web's drawSa) ──
{
  const st = hifiInit();
  const loud = Array(15).fill(SA_TOP);
  hifiStep(st, [loud, loud], [0, 0], 1000);
  ok('ana: fast attack — full scale in one frame', st.lvl[0][3] === SA_TOP && saLit(st.lvl[0][3]) === SA_SEGS);
  const quiet = Array(15).fill(-200);
  hifiStep(st, [quiet, quiet], [-200, -200], 1100);
  ok('ana: falls, not drops', st.lvl[0][3] < SA_TOP && st.lvl[0][3] > SA_FLOOR);
  for (let t = 1133; t <= 1600; t += 33) hifiStep(st, [quiet, quiet], [-200, -200], t);
  ok('ana: full scale gone in ~0.45 s', st.lvl[0][3] === SA_FLOOR);
  ok('ana: the peak cap still held under 0.9 s', st.pk[0][3] === SA_TOP && saCap(st.pk[0][3]) === SA_SEGS - 1);
  for (let t = 1633; t <= 3200; t += 33) hifiStep(st, [quiet, quiet], [-200, -200], t);
  ok('ana: then the cap falls too', st.pk[0][3] < SA_TOP);
  ok('ana: the meters fall the same way', st.lv[0] === -48);
}

// ── 12-12 FM-DX FLICKER: bursty audio (MP3 in ~200 ms chunks) must draw like a steady stream ──
{
  // music-ish: every band around −30 dB, ±3 dB of wobble, one measure per 1/30 s of AUDIO
  let seed = 7; const rnd = () => ((seed = (seed * 1103515245 + 12345) & 0x7fffffff) / 0x7fffffff);
  const meas = (): BandsMeasure => { const b = Array.from({ length: 15 }, () => -30 + (rnd() - 0.5) * 6); return { l: b, r: b.slice(), pl: -6, pr: -6 }; };
  /** Run 3 s at 30 fps; returns band 5's mean |step| and its biggest single step (a re-rise after a collapse), in segments. */
  const run = (feed: (now: number) => void, pick: (now: number) => BandsMeasure | null, calm = false) => {
    const st = hifiInit(); let prev = NaN, sum = 0, n = 0, worst = 0;
    for (let now = 0; now <= 3000; now += 33) {
      feed(now);
      const m = pick(now);
      hifiStep(st, m ? [m.l, m.r] : null, m ? [m.pl, m.pr] : null, now, calm);
      const lit = saLit(st.lvl[0][5]);
      if (now > 500 && Number.isFinite(prev)) { const d = lit - prev; sum += Math.abs(d); n++; worst = Math.max(worst, Math.abs(d)); }
      prev = lit;
    }
    return { mean: sum / n, drop: worst };
  };
  // BEFORE: one measure per 200 ms chunk (native measured once per buffer), latest-wins, a frame without one = silence
  let latest: BandsMeasure | null = null, nextChunk = 0;
  const before = run((now) => { if (now >= nextChunk) { latest = meas(); nextChunk += 200; } },
                     () => { const m = latest; latest = null; return m; });
  // AFTER: six measures per chunk with their place in it (t), paced
  const p = paceInit(); nextChunk = 0;
  const after = run((now) => { if (now >= nextChunk) { for (let k = 1; k <= 6; k++) paceIn(p, meas(), k * 33.3, now); nextChunk += 200; } },
                    (now) => paceOut(p, now));
  // REFERENCE: a VibeServer's steady stream, one measure every 33 ms
  const steady = run(() => {}, () => meas());
  console.log(`   bars, mean |step| / biggest step (segments): before ${before.mean.toFixed(2)} / ${before.drop}, after ${after.mean.toFixed(2)} / ${after.drop}, steady ${steady.mean.toFixed(2)} / ${steady.drop}`);
  ok('fmdx: before = the bars collapse between chunks and snap back (the bug, reproduced)', before.drop >= 6);
  ok('fmdx: after = no collapse — biggest step no worse than a steady stream + 1', after.drop <= steady.drop + 1);
  ok('fmdx: after = movement like a steady stream', after.mean <= steady.mean * 1.5 + 0.2);
  // an older native build (no t): still no collapse — held, not dropped
  const p2 = paceInit(); nextChunk = 0;
  const oldNative = run((now) => { if (now >= nextChunk) { paceIn(p2, meas(), undefined, now); nextChunk += 100; } }, (now) => paceOut(p2, now));
  ok('fmdx: an older native build (no t, 10 a second) is held, not dropped', oldNative.drop <= steady.drop + 1);
  // the audio stops: the hold ends and the bars fall
  const p3 = paceInit(); paceIn(p3, meas(), 0, 0);
  ok('pace: a measure is held while fresh', paceOut(p3, 0) !== null && paceOut(p3, PACE_HOLD_MS - 10) !== null);
  ok('pace: then released (silence falls)', paceOut(p3, PACE_HOLD_MS + 50) === null);
  // a backlog never shows late
  const p4 = paceInit(); for (let k = 0; k < 100; k++) paceIn(p4, meas(), 0, 0);
  ok('pace: a backlog is capped', p4.q.length <= 602);
  // CALM (Motion Effects off): smaller steps still
  const p5 = paceInit(); nextChunk = 0;
  const calm = run((now) => { if (now >= nextChunk) { for (let k = 1; k <= 6; k++) paceIn(p5, meas(), k * 33.3, now); nextChunk += 200; } },
                   (now) => paceOut(p5, now), true);
  console.log(`   calm: mean |step| ${calm.mean.toFixed(2)} / biggest step ${calm.drop}`);
  ok('calm: steps smaller than the normal ballistics', calm.mean < after.mean && calm.drop <= after.drop);
  const sc = hifiInit(); const loud = Array(15).fill(SA_TOP);
  hifiStep(sc, [loud, loud], [0, 0], 1000, true); hifiStep(sc, [loud, loud], [0, 0], 1033, true);
  ok('calm: a rise is eased, not a jump', sc.lvl[0][3] < SA_TOP && sc.lvl[0][3] > SA_FLOOR);
}

console.log(`${passes} passed, ${fails} failed`);
if (fails) process.exit(1);
