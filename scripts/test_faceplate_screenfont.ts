/**
 * ★★★ EVERY BIG ON-SCREEN ELEMENT FOLLOWS THE MAIN DISPLAY'S FONT (Stuart, 2026-10-06, RC18 on Nixie: "the bottom bar
 * and the FM filter message should be in the Nixie font. Whatever font the main display is set to is for all the big
 * on screen elements should follow, only decoder boxes etc need to have the hyperlegible as those have super small
 * text").
 *
 *   1. THE ONE SOURCE — faceplate.ts ScreenText (theme.screen), on every Display × chassis × text colour: the font is
 *      the display's, the deck's banner / mode roles and the VTS agree with it, the status row's type comes from it,
 *      Nixie is neon, one-weight faces are never bold.
 *   2. EVERY ELEMENT READS IT — the source of each listed element is held to the shared reader (a stray fontFamily
 *      is how the bug happened), and the dense small-text places are held to Hyperlegible.
 *   3. screenString() — what each font can draw.
 *   4. THE FONT FILES — Nixie One has every glyph those elements write; ScreenText.charEm is not an under-estimate.
 *   5. NIXIE FITS — the status row in Nixie One (and Atkinson) at every width, metal and default chassis, with the
 *      same drops VCR / DOT use (lib_status_row: statusFit / PortraitStats' order).
 *   6. ★ 2026-10-08 — THE DAB METER'S TWO LINES FILL THEIR HOUSING (meters.ts dabMeterType): at every portrait and
 *      landscape window, SE Display Zoom to a Mac, LED / analogue × shared, on every face — both line boxes fit with
 *      the padding, the ink keeps ≥ 2.5 pt top and bottom, neither line is smaller than before, portrait phones gain,
 *      and the verdict and the advice fit the housing's width unshrunk. Nixie's advice line is brighter than it was
 *      and still dimmer than the verdict.
 *
 * Run: npx tsx scripts/test_faceplate_screenfont.ts
 */
import { readFileSync } from 'node:fs';
import {
  CHASSIS, DISPLAYS, FONT_DOTO, FONT_HYPER, FONT_NIXIE, FONT_SEG14, LED, NEON_TEXT, TEXTS, DEFAULT_SETTINGS,
  resolveFaceplate, screenInk, screenOneWeight, statusDisplayFor, withDisplay,
  type DisplayStyle, type FaceplateSettings,
} from '../src/constants/faceplate.ts';
import { foldForDot, screenString, toSegCells } from '../src/constants/displayText.ts';
import { HYPER, NIXIE, DOTO, SEG14 } from './lib_font_metrics.ts';
import { DAB_TYPE, dabMeterType, landscapeDeck, portraitDeck, type MeterKind } from '../src/constants/meters.ts';
import * as SR from './lib_status_row.ts';
import * as NB from '../src/constants/nrBadge.ts';

let fails = 0, passes = 0;
function eq(what: string, got: unknown, want: unknown) {
  const g = JSON.stringify(got), w = JSON.stringify(want);
  if (g === w) { passes++; return; }
  fails++;
  console.error(`FAIL ${what}\n   got  ${g}\n   want ${w}`);
}
const ok = (what: string, cond: boolean) => eq(what, cond, true);
const src = (rel: string) => readFileSync(new URL(`../${rel}`, import.meta.url), 'utf8');

// ── 1. The one source ─────────────────────────────────────────────────────────
const FONT_OF: Record<DisplayStyle, string> = { hyper: FONT_HYPER, nixie: FONT_NIXIE, dot: FONT_DOTO, seg: FONT_SEG14 };
for (const display of DISPLAYS) for (const chassis of CHASSIS) for (const text of TEXTS) {
  const s: FaceplateSettings = { ...withDisplay({ ...DEFAULT_SETTINGS, chassis }, display), text };
  const fp = resolveFaceplate(s);
  const sc = fp.screen;
  const tag = `${display}/${chassis}/${text}`;
  eq(`${tag}: the display's font`, sc.font, FONT_OF[display]);
  eq(`${tag}: style`, sc.style, display);
  eq(`${tag}: VCR / DOT draw cells, the others text`, sc.face, display === 'seg' || display === 'dot' ? display : null);
  eq(`${tag}: the SHARED TUNER banner takes it`, fp.deck.bannerFont, sc.font);
  // The mode box: its own cells on VCR (modeFont never reaches the glass there); the display's font everywhere else.
  if (display !== 'seg') eq(`${tag}: the mode box takes it`, fp.deck.modeFont, sc.font);
  eq(`${tag}: the VTS strip agrees`, fp.vts.font, sc.font);
  eq(`${tag}: one weight unless Hyperlegible`, sc.oneWeight, display !== 'hyper');
  eq(`${tag}: no bold asked of a one-weight face`, screenOneWeight(sc), display === 'hyper' ? null : { fontWeight: 'normal' });
  if (display === 'nixie') {
    // ★★★ THE NIXIE RULE (§2): anything in Nixie One is neon — whatever colour the element asked for.
    eq(`${tag}: Nixie One is neon`, [sc.color, sc.glow, sc.rgb], [NEON_TEXT.core, NEON_TEXT.glow, LED.neon.rgb]);
    eq(`${tag}: an element's own colour gives way to neon`, screenInk(sc, '#ffd479'), NEON_TEXT.core);
    eq(`${tag}: the mode box is neon`, [fp.deck.mode, fp.deck.reading], [NEON_TEXT.mode, NEON_TEXT.reading]);
  } else if (display === 'hyper') {
    eq(`${tag}: Hyperlegible keeps the element's own colour`, screenInk(sc, '#ffd479'), '#ffd479');
  } else {
    eq(`${tag}: a one-colour VFD lights everything in its text colour`, screenInk(sc, '#ffd479'), fp.text.core);
  }
  // The status row: the display's font and colour on every faceplate; only the default deck on HYPER is today's footer.
  const metal = chassis !== 'default';
  const sd = statusDisplayFor(sc, metal, 12, 8);
  if (!metal && display === 'hyper') eq(`${tag}: default deck + Hyperlegible keeps today's footer`, sd, null);
  else {
    ok(`${tag}: the status row has a type`, sd !== null);
    eq(`${tag}: the status row is in the display's font`, sd?.font, sc.font);
    eq(`${tag}: …its colour and glow`, [sd?.color, sd?.glow], [sc.color, sc.glow]);
    eq(`${tag}: …its cells`, sd?.face, sc.face);
    ok(`${tag}: …never Doto unless the display is DOT (the RC18 bug)`, sd?.font !== FONT_DOTO || display === 'dot');
  }
}
{
  const nx = resolveFaceplate({ ...withDisplay({ ...DEFAULT_SETTINGS, chassis: 'black' }, 'nixie') }).screen;
  eq('Nixie on metal: §8.1\'s 12 pt, 10 pt floor', [statusDisplayFor(nx, true, 12, 8)?.size, statusDisplayFor(nx, true, 6, 8)?.size],
     [12, 10]);
  eq('Nixie on the default deck: the footer\'s own size (the bar does not grow)', statusDisplayFor(nx, false, 12, 8)?.size, 8);
  const dot = resolveFaceplate(withDisplay(DEFAULT_SETTINGS, 'dot')).screen;
  eq('DOT cells on the default deck keep the 10 pt floor', statusDisplayFor(dot, false, 12, 8)?.size, 10);
}

// ── 2. Every listed element reads the shared source ───────────────────────────
{
  const cb = src('src/components/ControlsBar.tsx');
  const well = cb.slice(cb.indexOf('function StatusWell('), cb.indexOf('// ── PORTRAIT'));
  ok('StatusWell: the status type is statusDisplayFor(fp.screen …)', /statusDisplayFor\(screen,/.test(well) && /fp\.screen/.test(well));
  ok('StatusWell: no hard-wired Doto (the RC18 bug)', !/FONT_DOTO/.test(well));
  const text = cb.slice(cb.indexOf('function StatusText('), cb.indexOf('function GainArrow('));
  ok('StatusText: draws in sd.font', /fontFamily: sd\.font/.test(text));
  // Each SHARED TUNER banner: the banner font, the string made drawable, no bold on a one-weight face.
  const banners = cb.match(/<Text style=\{\[(?:pm\.sharedTxt|cd\.bannerTxt)[\s\S]*?<\/Text>/g) ?? [];
  eq('three SHARED TUNER banners in the deck', banners.length, 3);
  for (const [i, b] of banners.entries()) {
    ok(`banner ${i}: bannerFont`, /bannerFont/.test(b));
    ok(`banner ${i}: screenString`, /screenString\(/.test(b));
    ok(`banner ${i}: screenOneWeight`, /screenOneWeight\(fp\.screen\)/.test(b));
    ok(`banner ${i}: sizeK`, /fp\.screen\.sizeK/.test(b));
  }
  const mode = cb.slice(cb.indexOf('function ModeReadout('), cb.indexOf('const sharedBannerFont'));
  // ★ b101: four readings — mode, SQL, OVER (the ADC overload word under the LED VU / ANALOGUE) and the S / SNR reading.
  ok('the mode box draws in dk.modeFont', (mode.match(/fontFamily: dk\.modeFont/g) ?? []).length === 4);
  ok('the mode box never asks a one-weight face for bold', /oneWeight = dot \|\| dk\.style === 'nixie'/.test(mode)
     && !/fontWeight: dot \?/.test(mode));
  ok('the mode box is sized for Nixie One (modeBox face)', /dk\.style === 'nixie' \? 'nixie'/.test(cb));
  const dab = src('src/components/DabMeter.tsx');
  ok('DabMeter: fontFamily is the display\'s', /fontFamily: screen\.font/.test(dab) && /const screen = fp\.screen/.test(dab));
  ok('DabMeter: strings made drawable', (dab.match(/screenString\(screen\.style/g) ?? []).length === 2);
  ok('DabMeter: no hard-wired font', !/FONT_(DOTO|HYPER|NIXIE)/.test(dab));
  const ant = src('src/components/AntennaBandNotice.tsx');
  ok('AntennaBandNotice: through DisplayFontText', /<DisplayFontText/.test(ant) && !/fontFamily/.test(ant) && !/FONT_DOTO/.test(ant));
  const dft = src('src/components/DisplayFontText.tsx');
  ok('DisplayFontText: font, ink, weight and string all from fp.screen', /useFaceplate\(\)\.screen/.test(dft)
     && /fontFamily: sc\.font/.test(dft) && /screenInk\(sc/.test(dft) && /screenOneWeight\(sc\)/.test(dft)
     && /screenString\(sc\.style/.test(dft));
  const sdr = src('src/screens/SDRScreen.tsx');
  // ★ Stuart 2026-10-06: "only the main controls and VTS need this, the rest of the menus etc can be standard" —
  //   the idle-terms pill and the rotate hints are NOT controls, so they stay in the standard font.
  ok('SDRScreen: the idle-terms notice stays standard',
     /<Text style=\{\[styles\.powersavePillText/.test(sdr) && !/<DisplayFontText wrap style=\{\[styles\.powersavePillText/.test(sdr));
  eq('SDRScreen: both rotate hints stay standard',
     (sdr.match(/<Text style=\{styles\.rotateBannerText\}>/g) ?? []).length, 2);
  const vts = src('src/components/VTSBar.tsx');
  ok('VTSBar: the strip draws in its resolved font (COL.font = vts.font)', /fontFamily: COL\.font/.test(vts));

  // ★ LEFT ON HYPERLEGIBLE, on purpose: dense small text (brief §10).
  for (const f of ['src/components/DecoderShell.tsx', 'src/components/DecoderPanel.tsx', 'src/components/DabPanel.tsx',
                   'src/components/MenuSheet.tsx']) {
    let t = '';
    try { t = src(f); } catch { continue; }
    ok(`${f}: stays off the display font`, !/\.screen\b|DisplayFontText|bannerFont|statusDisplayFor/.test(t));
  }
}

// ── 3. screenString ───────────────────────────────────────────────────────────
eq('hyper: as written', screenString('hyper', 'FM band-stop filter fitted'), 'FM band-stop filter fitted');
eq('nixie: as written', screenString('nixie', 'Outside this antenna’s range — reception reduced'), 'Outside this antenna’s range — reception reduced');
eq('dot: Doto keeps its dash and curly quote', screenString('dot', 'antenna’s — range'), 'antenna’s — range');
eq('dot: exactly the VTS\'s fold', screenString('dot', 'Rádio Ω — ok'), foldForDot('Rádio Ω — ok'));
eq('seg: the cells, upper case', screenString('seg', 'FM band-stop'), toSegCells('FM band-stop'));
ok('seg: no lower case reaches DSEG14', !/[a-z]/.test(screenString('seg', 'Shared tuner · free to tune')));
eq('seg + wrap: a break after every blank cell, none after a pointed one', screenString('seg', 'A B. C', { wrap: true }),
   toSegCells('A B. C').replace(/!(?!\.)/g, '!​'));
eq('seg + wrap: the same cells, only break points added', screenString('seg', 'FM band-stop filter fitted', { wrap: true })
   .replace(/​/g, ''), toSegCells('FM band-stop filter fitted'));

// ── 4. The font files ─────────────────────────────────────────────────────────
{
  const N = NIXIE(), H = HYPER(), D = DOTO();
  // Everything the status row and the notices WRITE as text (the logos ⛛ ⚡ ⚿ ↑ ↓ are drawn — SectionIcon, GainArrow).
  const written = [SR.WORST.utc, SR.WORST.srv, SR.WORST.srvShort, SR.WORST.rec, 'SHARED TUNER · ASK TO TUNE · 12/20',
    SR.WORST.rate, '· GAIN 44.5dB (held)', SR.WORST.if, 'Direct Sample', 'Admin Mode', 'STORMS', 'NR NB AN',
    'FM band-stop filter fitted — reception here is deliberately reduced', 'Outside this antenna’s range',
    'This receiver disconnects idle listeners after 5 min — it will ask first', 'ROTATE TO PORTRAIT TO VIEW DECODER',
    'Multiplex moderate · Expect occasional audio break-ups · 14 % frames lost', 'WFM: WHISPER USB: RTTY S9+40 -120 dBf SQL'];
  for (const t of written) {
    eq(`Nixie One draws every glyph of "${t.slice(0, 30)}…"`, N.missing(t), []);
    eq(`Atkinson draws every glyph of "${t.slice(0, 30)}…"`, H.missing(t), []);
  }
  // ScreenText.charEm: what DabMeter plans with. An under-estimate means a sentence it thought fitted is shrunk.
  const dabLines = ['Multiplex weak · No or heavily broken audio · 14 % frames lost',
    'Multiplex moderate · Expect occasional audio break-ups', 'Multiplex strong · Clear audio', 'No signal · Searching for the multiplex',
    'Weak · 14 % frames lost', 'Moderate · 2 % frames lost'];
  const per = (f: typeof N, ls: number) => Math.max(...dabLines.map(l => (f.width(l, 10, ls) / 10) / [...l].length));
  const screens = Object.fromEntries(DISPLAYS.map(d => [d, resolveFaceplate(withDisplay(DEFAULT_SETTINGS, d)).screen]));
  // RN draws Atkinson bold synthesised (~ +8 %, modeBox ATKINSON_BOLD_K); Nixie / Doto one weight, spacing 0.4 at 10 pt.
  const nix = per(N, 0.4), hyp = per(H, 0.2) * 1.08, dot = per(D, 0.4);
  console.log(`  charEm measured (worst DAB line): Nixie ${nix.toFixed(3)} · Atkinson bold ${hyp.toFixed(3)} · Doto ${dot.toFixed(3)}`);
  ok(`Nixie charEm ${screens.nixie.charEm} ≥ measured ${nix.toFixed(3)}`, screens.nixie.charEm >= nix);
  ok(`Atkinson charEm ${screens.hyper.charEm} ≥ measured ${hyp.toFixed(3)}`, screens.hyper.charEm >= hyp);
  ok(`Doto charEm ${screens.dot.charEm} ≥ measured ${dot.toFixed(3)}`, screens.dot.charEm >= dot);
  ok('DSEG14 charEm ≥ its 0.816 em cell + spacing', screens.seg.charEm >= 0.816);
  ok('…and none wildly over (a sentence dropped that would have fitted)', DISPLAYS.every(d => screens[d].charEm <= 0.9));
}

// ── 5. The status row in Nixie One (and Atkinson) fits at every width ─────────
for (const face of ['nixie', 'hyper'] as const) for (const chassis of ['metal', 'default'] as const) {
  if (face === 'hyper' && chassis === 'default') continue;           // today's footer, untouched
  const name = `${face === 'nixie' ? 'NIXIE' : 'HYPER'} ${chassis}`;
  for (const W of SR.LANDSCAPE_WIDTHS) {
    const f = SR.landscapeFit(face, W, chassis);
    ok(`${name} landscape ${W} pt: the row fits after its drops`, f.fits);
    ok(`${name} landscape ${W} pt: the recording timer is never dropped`, !f.hidden.includes('rec'));
    console.log(`  ${name} landscape ${W} pt (status ${f.size.toFixed(1)} pt): drops ${f.hidden.length ? f.hidden.join(', ') : 'nothing'}${f.sharedShort ? ' (SHARED TUNER → SHARED)' : ''}`);
  }
  ok(`${name}: a full-screen Mac shows everything`, SR.landscapeFit(face, 1920, chassis).hidden.length === 0);
  for (const W of SR.PORTRAIT_WIDTHS) {
    const p = SR.portraitStatsFit(face, W, chassis), c = SR.portraitClockRow(face, W, chassis);
    ok(`${name} portrait ${W} pt: the stats line fits after its drops`, p.fits);
    ok(`${name} portrait ${W} pt: clocks + recording + three DSP badges fit row 4 (${c.need.toFixed(0)} of ${c.avail}${c.nrPlain ? `, NR level trimmed from ${c.needFull.toFixed(0)}` : ''})`, c.need <= c.avail);
    // ★★ b101 the narrow-row rule: the NR level is trimmed ONLY when the 3-digit badge cannot fit, never otherwise.
    ok(`${name} portrait ${W} pt: NR keeps its level whenever it fits`, c.nrPlain === c.needFull > c.avail);
    if (W >= 375) ok(`${name} portrait ${W} pt: a phone from 375 pt up keeps the NR level`, !c.nrPlain);
    console.log(`  ${name} portrait ${W} pt (status ${p.size.toFixed(1)} pt): stats line drops ${p.hidden.length ? p.hidden.join(', ') : 'nothing'}; row 4 ${c.need.toFixed(0)} of ${c.avail}${c.nrPlain ? ` (NR100 → NR; ${c.needFull.toFixed(0)} with the level)` : ''}`);
  }
}
{
  // ★★ b101 THE NARROW-ROW RULE: the 320 pt SE on metal Nixie / Hyperlegible is where it bites (303 / 294 of 288 with
  //   NR100) — the fallback is asserted, the width is not loosened.
  for (const face of ['nixie', 'hyper'] as const) {
    const c = SR.portraitClockRow(face, 320, 'metal');
    ok(`${face} metal 320 pt: NR100 does not fit (${c.needFull.toFixed(0)} of ${c.avail})`, c.needFull > c.avail);
    ok(`${face} metal 320 pt: the NR badge drops its level to plain NR`, c.nrPlain);
    ok(`${face} metal 320 pt: and then the row fits (${c.need.toFixed(0)} of ${c.avail})`, c.need <= c.avail);
  }
  // The pure parts the app uses (constants/nrBadge): the twin measures three digits; plain trims the level; the server
  // case has no level and is left alone; on the glass plain NR keeps the five-cell box (its digit cells dark).
  eq('nrBadgeWorst: three digits', NB.nrBadgeWorst('NR7'), 'NR100');
  eq('nrBadgeWorst: the server mark stays', NB.nrBadgeWorst(NB.SERVER_NR), NB.SERVER_NR);
  eq('nrBadgeNoLevel: plain', NB.nrBadgePlain(NB.nrBadgeNoLevel('NR72')), 'NR');
  eq('nrBadgeNoLevel: the server mark stays', NB.nrBadgeNoLevel(NB.SERVER_NR), NB.SERVER_NR);
  eq('glass: plain NR is NR and three dark cells', NB.nrGlassTag(NB.nrBadgeNoLevel('NR72')), 'NR   ');
  for (const face of ['seg', 'dot'] as const) {
    const cells = (t: string) => NB.dspGlassParts(t, ['NB', 'AN'], face).parts.map(p => typeof p === 'string' ? p.length : 2)
      .reduce((a, b) => a + b, 0);
    eq(`${face}: plain NR keeps the badge's box`, cells(NB.nrBadgeNoLevel('NR100')), cells('NR100'));
  }
  ok('nrPlainInRow: only when it cannot fit', NB.nrPlainInRow({ need: 289, avail: 288 }) && !NB.nrPlainInRow({ need: 288, avail: 288 })
     && !NB.nrPlainInRow({ need: 400, avail: 0 }));
  // The app: row 4's twin measures the worst badge, and the drawn badge takes the trimmed level when told.
  const cb4 = src('src/components/ControlsBar.tsx');
  ok('ControlsBar: row 4 measures the badge at three digits', /<DspBadges[^>]*nrWorst \/>/.test(cb4));
  ok('ControlsBar: row 4 draws the badge with nrPlain', /nrPlain=\{nrPlain4\}/.test(cb4) && /nrPlainInRow\(/.test(cb4));
  ok('DspBadges: nrPlain trims the level, nrWorst measures NR100',
     /nrWorst \? nrBadgeWorst\(nrStore\) : nrPlain \? nrBadgeNoLevel\(nrStore\)/.test(cb4));
}
{
  // ★ Against what RC18 drew under the Nixie tubes — the Doto run at the same size: Nixie One is the narrower face, so
  //   the row drops nothing it did not drop before.
  for (const W of [...SR.LANDSCAPE_WIDTHS]) {
    const n = SR.landscapeFit('nixie', W), d = SR.landscapeFit('doto', W);
    ok(`landscape ${W} pt: Nixie drops no more than the RC18 Doto run (${n.hidden.length} ≤ ${d.hidden.length})`,
       n.hidden.length <= d.hidden.length);
  }
  for (const W of SR.PORTRAIT_WIDTHS) {
    ok(`portrait ${W} pt: Nixie's row 4 no wider than the RC18 Doto run`,
       SR.portraitClockRow('nixie', W).needFull <= SR.portraitClockRow('doto', W).needFull);   // font against font: both with NR100
  }
}

// ── 6. The DAB meter's two lines fill their housing (★ 2026-10-08) ───────────────
{
  // What DabMeter drew before (2026-10-07): min(11, floor(0.4 × h)) over round(0.9 ×) of it.
  const before = (h: number) => { const f1 = Math.max(7, Math.min(11, Math.floor(h * 0.40))); return { f1, f2: Math.max(7, Math.round(f1 * 0.9)) }; };
  // The faces as DabMeter sets them: font, sizeK, letter-spacing (0.4 one-weight, 0.2 Atkinson drawn bold ~ +8 %).
  type Face = { name: string; style: DisplayStyle; m: ReturnType<typeof NIXIE>; k: number; ls: number; boldK: number };
  const FACES: Face[] = [
    { name: 'Nixie', style: 'nixie', m: NIXIE(), k: 1, ls: 0.4, boldK: 1 },
    { name: 'Hyper', style: 'hyper', m: HYPER(), k: 1, ls: 0.2, boldK: 1.08 },
    { name: 'DOT',   style: 'dot',   m: DOTO(),  k: 1, ls: 0.4, boldK: 1 },
    { name: 'VCR',   style: 'seg',   m: SEG14(), k: 0.66, ls: 0.4, boldK: 1 },
  ];
  // Ink inside a line box of `lh` holding a `fs` pt face (iOS centres the face's natural ascent + descent in it).
  const inkTop = (f: Face, fs: number, lh: number) => (lh - (f.m.ascent + f.m.descent) * fs) / 2 + (f.m.ascent - f.m.capHeight) * fs;
  const baseBelow = (f: Face, fs: number, lh: number) => (lh - (f.m.ascent + f.m.descent) * fs) / 2 + f.m.descent * fs;
  // A line's width: the TTF's advances for the proportional faces; DSEG14 in its fixed cells (SegLowerDText).
  const width = (f: Face, t: string, size: number) => f.style === 'seg'
    ? [...t].length * (0.816 * size * f.k + f.ls)
    : f.m.width(t, size * f.k, f.ls) * f.boldK;
  const LABELS = ['Multiplex moderate', 'Multiplex strong', 'Multiplex weak', 'No signal'];
  const ADVICE = ['Expect occasional audio break-ups', 'No or heavily broken audio', 'Searching for the multiplex',
                  'Locked, but nothing decodes', 'Clear audio'];
  const check = (where: string, h: number, housingW: number, padH: number) => {
    const t = dabMeterType(h, 'housing');
    if (!t.twoLines) return null;
    const b = before(h);
    ok(`${where}: both line boxes fit (${t.lh1} + ${t.lh2} ≤ ${h} − 2 × ${DAB_TYPE.padV})`, t.lh1 + t.lh2 <= h - 2 * DAB_TYPE.padV);
    ok(`${where}: no line smaller than before (${b.f1}/${b.f2} → ${t.font1}/${t.font2})`, t.font1 >= b.f1 && t.font2 >= b.f2);
    ok(`${where}: the advice a step under the verdict`, t.font2 < t.font1 || t.font1 === DAB_TYPE.minFont);
    const pad = (h - t.lh1 - t.lh2) / 2;
    const room = housingW - 2 * padH - (3 * Math.max(2, Math.round(t.barsH * 0.24)) + 2 * Math.max(1, Math.round(Math.max(2, Math.round(t.barsH * 0.24)) * 0.55))) - 6;
    for (const f of FACES) {
      const top = pad + inkTop(f, t.font1 * f.k, t.lh1), bottom = pad + baseBelow(f, t.font2 * f.k, t.lh2);
      ok(`${where} ${f.name}: the ink keeps ≥ 2.5 pt top (${top.toFixed(1)}) and under the baseline (${bottom.toFixed(1)})`,
         top >= 2.5 && bottom >= 2.5);
      for (const l of LABELS) ok(`${where} ${f.name}: "${l}" fits unshrunk at ${t.font1} pt`, width(f, l, t.font1) <= room);
      for (const a of ADVICE) ok(`${where} ${f.name}: "${a}" fits unshrunk at ${t.font2} pt`, width(f, a, t.font2) <= room);
    }
    return { b, t };
  };
  const seen: string[] = [];
  // Portrait: portraitDeck's housing; the display spans the window less ~26 pt a side (screen 8 + the plate's
  // padding, measured 22 on Stuart's iPhone 17 screenshot — erring narrow); DabMeter's padH s.r(8).
  for (const [W, tablet] of [[320, false], [375, false], [390, false], [402, false], [430, false], [440, false],
                             [768, true], [1024, true]] as [number, boolean][]) {
    const scale = Math.max(0.75, Math.min(1.45, W / 390)), r = (n: number) => Math.round(n * scale);
    for (const meter of ['vu', 'edge'] as MeterKind[]) for (const shared of [false, true]) for (const cap of [false, true]) {
      const dl = portraitDeck({ cap, meter, shared, tablet, rowGap: r(6), r });
      const res = check(`DAB portrait ${W} pt ${meter}${shared ? ' shared' : ''}${cap ? ' metal' : ''} (${dl.housingH} pt)`,
                        dl.housingH, W - 2 * (8 + r(16) + 2), r(8));
      if (!res) continue;
      // ★ "especially in portrait": every phone from an iPhone up gains a size on both lines.
      if (W >= 390 && !tablet) ok(`DAB portrait ${W} pt ${meter}${shared ? ' shared' : ''}: both lines bigger (${res.b.f1}/${res.b.f2} → ${res.t.font1}/${res.t.font2})`,
                                  res.t.font1 > res.b.f1 && res.t.font2 > res.b.f2);
      if (cap) seen.push(`portrait ${W} ${meter}${shared ? '+sh' : ''} h${dl.housingH}: ${res.b.f1}/${res.b.f2} → ${res.t.font1}/${res.t.font2}`);
    }
  }
  // Landscape: landscapeDeck's housing, as wide as the display column (dispW), padH ledPadX; phones to a Mac window.
  for (const [W, H, tablet] of [[568, 320, false], [667, 375, false], [740, 360, false], [844, 390, false], [852, 393, false],
                                [874, 402, false], [932, 430, false], [956, 440, false], [1024, 768, true], [1366, 1024, true],
                                [1920, 1080, true]] as [number, number, boolean][]) {
    const scale = Math.max(0.58, Math.min(1.45, W / 926)), r = (n: number) => Math.round(n * scale);
    for (const meter of ['vu', 'edge'] as MeterKind[]) for (const plate of [null, { screws: true, gloss: false }]) {
      const lay = landscapeDeck({ plate, meter, tablet, W, H, scale, r, display: 'nixie' });
      if (lay.meter !== meter) continue;
      const res = check(`DAB landscape ${W}×${H} ${meter}${plate ? ' metal' : ''} (${lay.housingH} pt)`, lay.housingH, lay.dispW, lay.ledPadX);
      if (res && plate) seen.push(`landscape ${W}×${H} ${meter} h${lay.housingH}: ${res.b.f1}/${res.b.f2} → ${res.t.font1}/${res.t.font2}`);
    }
  }
  ok('DAB: the two-line housing was exercised in both orientations', seen.some(x => x.startsWith('portrait')) && seen.some(x => x.startsWith('landscape')));
  for (const x of seen) console.log(`  DAB meter ${x}`);
  // One-line slots are unchanged (their limit is the width).
  for (const h of [8, 10, 12, 14, 21, 25]) for (const v of ['line', 'frame', 'housing'] as const) {
    eq(`DAB one-line ${v} ${h} pt keeps its size`, dabMeterType(h, v).font1, Math.max(7, Math.min(10, Math.floor(h - 2))));
  }
  // ★ Nixie's advice line: brighter than the neon base it was, still a step under the verdict (relative luminance on black).
  const lum = (c: string) => {
    const m = c.startsWith('#') ? [1, 3, 5].map(i => parseInt(c.slice(i, i + 2), 16)).concat(1)
      : (c.match(/[\d.]+/g) ?? []).map(Number);
    const [R, G, B] = m.slice(0, 3).map(v => v * (m[3] ?? 1) / 255).map(v => v <= 0.04045 ? v / 12.92 : ((v + 0.055) / 1.055) ** 2.4);
    return 0.2126 * R + 0.7152 * G + 0.0722 * B;
  };
  const was = lum(`rgba(${LED.neon.rgb},0.9)`), now = lum(NEON_TEXT.advice), label = lum(NEON_TEXT.reading);
  console.log(`  DAB Nixie advice luminance ${was.toFixed(3)} → ${now.toFixed(3)} (verdict ${label.toFixed(3)})`);
  ok('DAB Nixie advice: brighter than before', now > was * 1.25);
  ok('DAB Nixie advice: still dimmer than the verdict', now < label * 0.85);
  const dab = src('src/components/DabMeter.tsx');
  ok('DabMeter: Nixie\'s advice is NEON_TEXT.advice; the other faces keep theirs',
     /const dim = nixie \? NEON_TEXT\.advice : lit \? rgba\(litRgb, 0\.9\) : 'rgba\(255,255,255,0\.86\)'/.test(dab));
  ok('DabMeter: sizes and line boxes from dabMeterType', /dabMeterType\(height, variant\)/.test(dab)
     && /lineHeight: lh1/.test(dab) && /lineHeight: lh2/.test(dab));
}

console.log(`${fails ? 'FAIL' : 'ok'}  faceplate screen font: ${passes} passed, ${fails} failed`);
if (fails) process.exit(1);
