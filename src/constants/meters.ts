/**
 * meters.ts — the SIGNAL METERS' rules (faceplates brief §4; Deck.mockup `segs`, `edge`, the `L` layout).
 *
 * Everything here is pure (no React, no Skia) so scripts/test_faceplate_meters.ts can check it, and
 * everything the UI thread runs per frame is a `'worklet'` so the meters can call it there.
 *
 * ★★★ WORKLET DEFAULTS — NEVER `param = MODULE_CONSTANT` IN A WORKLET. The worklets Babel plugin
 *   unpacks the captured constants INSIDE the body (`const { PEAK_HOLD_MS } = this.__closure;`), and
 *   a default-parameter initialiser runs BEFORE the body, so on the UI thread it finds nothing:
 *   `ReferenceError: Property 'PEAK_HOLD_MS' doesn't exist`, thrown from a frame callback — a native
 *   abort, not a red box. That was the LED VU crash in 11 B7 (it killed the app on every receiver,
 *   because the meter setting persists). Plain JS on the JS thread runs it happily, so only
 *   scripts/test_worklet_defaults.mjs — which runs the plugin's OUTPUT — can see it. Take the
 *   parameter optional and resolve it in the body (`holdMs ?? PEAK_HOLD_MS`; peakStep itself is gone
 *   since 2026-10-01 — §4.3 below — but the rule stands, e.g. meterTick's `minMs ?? METER_MIN_FRAME_MS`).
 *
 *   §4.1  portraitDeck()    ONE DECK HEIGHT per chassis: a fixed block with the display flexing inside
 *   §4.3  the LED table     ten segments, their colours, thresholds, and the squelch ring's segment
 *   §4.4  edge brightness   Φ((μ − T)/σ), the σ window, the eye filter, the steady-LED hysteresis
 *   §4.5  the needles       scale points, spring ballistics, the peak needle's hold and drift
 *
 * ★★★ THE METERS READ THE MODE BOX (Stuart, build 356: "if I switch signal readout (S-units / dB) does
 *   the analogue and the LED's change their readout to accommodate?"). They used to spread the BAR's
 *   0..1 level evenly under nominal labels, so the mode box said S9+15 while the needle sat past +40.
 *   Now there is ONE chain, used by the mode box's text and by both meters:
 *
 *       meterReading(unit, m) → the number the readout shows, in its unit
 *       formatReading(unit, v) → the mode box's text
 *       meterPos(unit, v)      → the position on THAT unit's printed scale (METER_SCALES)
 *
 *   so the needle sits under the label the mode box names, on every backend, in every unit.
 * ★★ The squelch ring and the red hand go through the SAME chain (§4.3 TRAP: "place the ring with the
 *   same S-unit table the segments use, or it sits one LED off from where audio really opens"): the
 *   screen puts the threshold on the bus in the readout's own quantity (`sqlVal`).
 * ★ The position is in SEGMENT units (0..10): label i sits at i + 0.5, segment i lights once the
 *   reading passes label i, and the needle stands on label i when the readout reads it. The table
 *   (VU_THRESHOLDS) is uniform in POSITION; the non-uniform dB spacing lives in meterPos.
 */

// ── §4.1 One deck height ──────────────────────────────────────────────────────

export type MeterKind = 'bar' | 'vu' | 'edge';


/** Scale-1 sizes from Deck.mockup's portrait `L` + §4.1's table. */
export const DECK = {
  /** The mockup's bar (72) and bar-meter key slot (58): what the fixed block is BUILT from. */
  barH:          72,
  barKey:        58,
  /** Today's bar on the DEFAULT chassis (ControlsBar SIG_H; tablet 62) and today's 44 pt key. */
  todayBarH:     40,
  todayBarHTab:  62,
  todayKey:      44,
  /** LED / analogue keys: 44 (shared 34), legends 88 % (shared 80 %) — Deck.mockup `capH`, `scale()`. */
  compactKey:    44,
  compactKeyShared: 34,
  legendScale:   0.88,
  legendScaleShared: 0.8,
  /** The SHARED TUNER banner above the frequency window, and its gap. */
  bannerH:       18,
  bannerGap:     5,
  /** Frequency window ↔ meter gap (`gap: 6px` in the VU column). */
  meterGap:      6,
  /** LED housing: padding 6 (shared 3) top, 3 bottom; LED 13; 2 gap; label 8 (§4.3). */
  ledPadTop:     6,
  ledPadTopShared: 3,
  ledPadBottom:  3,
  ledH:          13,
  ledLabelGap:   2,
  ledLabel:      8,
  /** Edgewise housing: padding 3 (shared 2) around a 28 pt window (§4.5: 34 pt housing). */
  edgePad:       3,
  edgePadShared: 2,
  edgeWindow:    28,
} as const;

export interface DeckLayout {
  /** Bar meter or the compact LED / analogue display column. */
  compact:     boolean;
  /** The display area's height: the bar frame, or banner + frequency window + meter housing. */
  displayH:    number;
  keySlot:     number;
  /** Legend scale on the keys (1 on the bar deck). */
  legendScale: number;
  /** Compact only (0 otherwise). */
  bannerH:     number;
  bannerGap:   number;
  meterGap:    number;
  housingH:    number;
  /** What the flexing frequency window ends up — derived, never set (the brief: no per-state magic). */
  freqH:       number;
  /** The fixed block: displayH + rowGap + keySlot. The same for every meter × shared on a chassis,
   *  except the default chassis's BAR, which is today's (see portraitDeck). */
  blockH:      number;
  /** ★ The keys were held below this layout's own key size (`maxKey`, phoneBarStack) — draw them as the
   *  compact deck draws its keys (radius, hitSlop into the gaps). Absent = false. */
  keysCompact?: boolean;
}

/** The four keys' legend scale for a slot: full at the layout's own key, 88 % down to the compact 44, 80 % below. */
function legendFor(k: number, own: number, ownScale: number, r: (n: number) => number): number {
  if (k >= own) return ownScale;
  return Math.min(ownScale, k >= r(DECK.compactKey) ? DECK.legendScale : DECK.legendScaleShared);
}

/**
 * ★★★ THE TUNING ROW IS NEVER SMALLER THAN THE MENU ROW (Stuart, 2026-10-16: "the most important controls should
 *  not be smaller than the sub controls for the menus etc."). The four keys (step / audio / cog / chat) are the
 *  MENU row; ‹ › and − + are the TUNING row. With TUNE = keys the tuning keys are the 60 pt well less its padding
 *  (44 pt; 36 under DAB's MUX label), and the menu keys were 44 (58 on silver / black's bar deck) — the menu row
 *  out-sized the controls you actually tune with. `maxKey` caps the menu slot at the tuning key's height. On the
 *  LED / analogue deck the room goes to the frequency window (one deck height holds); on the bar deck it goes
 *  back to the waterfall (the deck is shorter by it), since that window is already the deck's largest.
 */
function capKeys(d: DeckLayout, maxKey: number | undefined, r: (n: number) => number): DeckLayout {
  if (maxKey == null || d.keySlot <= maxKey) return d;
  const k = Math.max(1, Math.floor(maxKey));
  const give = d.keySlot - k;
  const legendScale = legendFor(k, d.keySlot, d.legendScale, r);
  // ★ The bar deck gives the room back to the WATERFALL instead: its window is already the largest the deck draws
  //   (silver / black's 62 pt), and a taller one only stretched the tubes. The LED / analogue window takes it.
  return d.compact
    ? { ...d, keySlot: k, legendScale, displayH: d.displayH + give, freqH: d.freqH + give, keysCompact: true }
    : { ...d, keySlot: k, legendScale, blockH: d.blockH - give, keysCompact: true };
}

/**
 * ★★★ ONE DECK HEIGHT (§4.1): "Make the deck one size so it's not growing or shrinking."
 *
 * The block (display area + row gap + keys) is FIXED per chassis at the mockup's bar deck —
 * 72 + gap + 58 — and every compact layout is carved out of it: the keys take their §4.1 slot, the
 * meter housing and (shared) banner take theirs, and the FREQUENCY WINDOW FLEXES into what is left.
 * The §4.1 window sizes (48 / 38 / 46 / 35) are the result, not an input — the test proves it.
 *
 * ★★ THE ONE PLACE THE BRIEF CANNOT BE MET WHOLE — the default chassis's bar. The mockup draws
 *   "Default (today)" with a 72 pt bar and 58 pt keys; the app's bar is 40 pt (62 on a tablet) with
 *   44 pt keys, and §4.2 / §13.1 require it pixel-identical. Today's 91 pt block cannot hold an LED
 *   strip, a 48 pt window and 44 pt keys, so on the DEFAULT chassis the bar keeps today's height and
 *   the LED / analogue deck is the (taller) fixed block — constant across vu × edge × shared, but not
 *   equal to the bar's. Silver and black follow the mockup exactly: their bar frame is the mockup's
 *   72 pt, so all three meters and both shared states are ONE height.
 *
 * @param cap     the chassis draws cap keys (silver / black) — its bar deck is the mockup's
 * @param rowGap  the gap between the display and the keys (ControlsBar ROW_GAP, already scaled)
 * @param r       the UI scale's rounding (s.r)
 */
export function portraitDeck(o: { cap: boolean; meter: MeterKind; shared: boolean; tablet: boolean;
                                  rowGap: number; r: (n: number) => number;
                                  /** The tuning row's key height when it draws keys (see capKeys). */
                                  maxKey?: number }): DeckLayout {
  return capKeys(portraitDeck0(o), o.maxKey, o.r);
}
function portraitDeck0(o: { cap: boolean; meter: MeterKind; shared: boolean; tablet: boolean;
                            rowGap: number; r: (n: number) => number }): DeckLayout {
  const { r, rowGap } = o;
  const fixedBlock = r(DECK.barH) + rowGap + r(DECK.barKey);
  if (o.meter === 'bar') {
    if (!o.cap) {
      const displayH = r(o.tablet ? DECK.todayBarHTab : DECK.todayBarH);
      const keySlot = r(DECK.todayKey);
      return { compact: false, displayH, keySlot, legendScale: 1, bannerH: 0, bannerGap: 0, meterGap: 0,
               housingH: 0, freqH: 0, blockH: displayH + rowGap + keySlot };
    }
    // ★ Metal: the bar frame is whatever the fixed block leaves above the 58 pt keys (= the mockup's 72;
    //   a tablet's 62 is below it, so the tablet gets the same).
    const keySlot = r(DECK.barKey);
    const displayH = fixedBlock - rowGap - keySlot;
    return { compact: false, displayH, keySlot, legendScale: 1, bannerH: 0, bannerGap: 0, meterGap: 0,
             housingH: 0, freqH: 0, blockH: fixedBlock };
  }
  const keySlot = r(o.shared ? DECK.compactKeyShared : DECK.compactKey);
  const displayH = fixedBlock - rowGap - keySlot;
  const bannerH = o.shared ? r(DECK.bannerH) : 0;
  const bannerGap = o.shared ? r(DECK.bannerGap) : 0;
  const meterGap = r(DECK.meterGap);
  const housingH = o.meter === 'vu'
    ? r(o.shared ? DECK.ledPadTopShared : DECK.ledPadTop) + r(DECK.ledH) + r(DECK.ledLabelGap)
      + r(DECK.ledLabel) + r(DECK.ledPadBottom)
    : 2 * r(o.shared ? DECK.edgePadShared : DECK.edgePad) + r(DECK.edgeWindow);
  const freqH = displayH - bannerH - bannerGap - meterGap - housingH;
  return { compact: true, displayH, keySlot, legendScale: o.shared ? DECK.legendScaleShared : DECK.legendScale,
           bannerH, bannerGap, meterGap, housingH, freqH, blockH: fixedBlock };
}

/**
 * ★ §4.1 TRAP: 34 pt keys are below 44 pt — extend hitSlop into the gaps. Upward it may take the whole
 * row gap (the meter housing above is not a touch target); downward only half (the drums below are
 * drag targets); sideways half the column gap each way, so neighbours never overlap.
 */
export function compactKeyHitSlop(slot: number, rowGap: number, colGap: number) {
  const top = rowGap, bottom = rowGap / 2;
  return { top, bottom, left: colGap / 2, right: colGap / 2, reach: slot + top + bottom };
}

/** The phone bar stack's smallest usable frequency window (the 26 pt the DAB-line rule already called usable). */
export const BAR_STACK_PILL_MIN = 26;

export interface BarStack {
  /** The four main keys' slot, and their legend scale. */
  keySlot:     number;
  legendScale: number;
  /** The keys stepped down from the chassis's bar key — draw them as the compact deck's keys (hitSlop). */
  keysCompact: boolean;
  /** The display column: [banner inside] / the frequency window / the line meter. */
  displayH:    number;
  pillH:       number;
  lineH:       number;
  /** The SHARED TUNER banner inside the column, or as a strip of its own above it (bannerOut adds its
   *  height to the deck — the one case the block cannot hold it with the readout still first). */
  bannerIn:    boolean;
  bannerOut:   boolean;
}

/**
 * ★★★ THE READOUT COMES FIRST (ChicopeeRadio2009's iPhone 12 + Stuart, 2026-10-16: "the main controls are
 *  smaller than the sub controls, it should be the other way around"). The phone's portrait BAR deck — the
 *  default meter — is [banner] / the full-width frequency window / a thin line meter, then the four keys. It
 *  took today's 40 pt bar and 44 pt keys whole, so the frequency window was 30 pt under 44 pt keys at EVERY
 *  phone width (the LED / analogue deck's shared keys step down to 34; the bar's never did). That is not a
 *  width or font-scale breakpoint — it was the meter setting.
 *
 *  Now the deck's block (display + keys) stays EXACTLY today's height and is shared out with one rule: the
 *  frequency window is never smaller than the keys. The keys step down the deck's own ladder — the chassis's
 *  bar key, then the compact 44, then the compact shared 34 (the LED deck's "half height" keys, whose hitSlop
 *  keeps the 44 pt reach) — until the window left over is at least as tall as they are.
 *  ★ A shared server's banner goes INSIDE the column if the readout still comes first there (silver / black:
 *    one deck height, keys 58 → 44); otherwise it is a strip of its own above the column, as it was before
 *    (the default chassis: 40 + 44 cannot hold a 20 pt banner and two equal halves).
 *  ★ `base` comes from portraitDeck with `maxKey` already applied, so the menu keys here never out-size the
 *    tuning keys either (the ladder only steps DOWN from base.keySlot).
 *  ★ Pure, scaled numbers in, so scripts/test_deck_readout_first.ts measures it at every phone width.
 *
 * @param base    portraitDeck's bar layout (its displayH + keySlot is the block)
 * @param bannerH the banner strip's height with its margin (ControlsBar P_BANNER_H)
 * @param thinH   the line meter; dabLineH: the DAB reception line's preferred height while DAB is on, else null
 * @param gap     the gap between the window and the line meter (and the banner)
 */
export function phoneBarStack(o: { base: DeckLayout; shared: boolean; bannerH: number; thinH: number;
                                   dabLineH: number | null; gap: number; r: (n: number) => number;
                                   /** The tuning keys' height when the tuning row is keys (capKeys). */
                                   maxKey?: number }): BarStack {
  const { base, r, gap, thinH } = o;
  const cap = o.maxKey == null ? base.keySlot : Math.min(base.keySlot, Math.floor(o.maxKey));
  const ladder = [cap, r(DECK.compactKey), r(DECK.compactKeyShared)]
    .filter((k, i, a) => k <= cap && a.indexOf(k) === i)
    .sort((a, b) => b - a);
  // ★ The window never grows past the bar frame's own (silver / black's 72 pt frame): when capped keys free more
  //   than that, the block itself is shorter — the room goes back to the WATERFALL (a taller window only stretched
  //   the tubes) — and it is the SAME block shared or not, so one deck height still holds on a chassis.
  const block = Math.min(base.displayH + base.keySlot, r(DECK.barH) + ladder[0]);
  const banner = (inside: boolean) => (inside ? o.bannerH : 0);
  // ★ DAB's reception line takes a text line's height out of the window, never below max(26, the keys).
  const lineOf = (displayH: number, inside: boolean, k: number) => o.dabLineH == null ? thinH
    : Math.max(thinH, Math.min(o.dabLineH, displayH - gap - Math.max(BAR_STACK_PILL_MIN, k) - banner(inside)));
  const lay = (k: number, inside: boolean) => {
    const displayH = block - k;
    const lineH = lineOf(displayH, inside, k);
    return { k, displayH, lineH, pillH: displayH - lineH - gap - banner(inside) };
  };
  const pick = (inside: boolean) => ladder.map(k => lay(k, inside)).find(l => l.pillH >= l.k);
  let bannerIn = false;
  let l = o.shared ? pick(true) : undefined;
  if (l) bannerIn = true;
  else l = pick(false) ?? lay(ladder[ladder.length - 1], false);
  const legendScale = legendFor(l.k, base.keySlot, base.legendScale, r);
  return { keySlot: l.k, legendScale, keysCompact: l.k < base.keySlot, displayH: l.displayH, pillH: l.pillH,
           lineH: l.lineH, bannerIn, bannerOut: o.shared && !bannerIn };
}

/**
 * ★ 2026-10-08 — THE DAB METER'S TYPE, SIZED BY ITS SLOT (components/DabMeter.tsx; Stuart, Nixie on an iPhone 17:
 *   "there is a slight bit of space in that bar to make the 2 lines of text slightly bigger and more readable
 *   (especially in portrait)"). The two-line housing used min(11, 0.4 × height): 11 / 10 pt in the 33 pt portrait
 *   housing, 10 / 9 in the 27 pt landscape one — 25 of 33 pt of line boxes, and the cap at 11 left the rest empty.
 *   Now the largest pair whose two line boxes (round(size × 1.2) each, unchanged) fit the housing less DAB_TYPE.padV
 *   top and bottom. That 1 pt is the BOX's padding: the INK keeps ~3 pt more on every face, because a 1.2 line box
 *   puts the cap top a quarter-em below its top and the baseline a fifth-em above its bottom (the faces' own
 *   ascent / cap / descent — test_faceplate_screenfont §6 measures every face at every housing).
 *       portrait iPhone 17 (33 pt) 11 / 10 → 13 / 12 · SE Display Zoom (27) 10 / 9 → 11 / 10 · Pro Max (38) → 15 / 14
 *       landscape iPhone 17 (27)   10 / 9  → 11 / 10 · a Mac window (41) → 15 / 14 (the cap)
 *   The row's height is the slot's, as before — nothing else moves. The one-line slots (the phone's thin line, the
 *   frame, a short housing) keep their sizes: their limit is the width, not the height.
 */
export const DAB_TYPE = {
  /** A housing at least this tall takes two lines (verdict over advice). */
  twoLinesMin: 26,
  /** The line boxes' clearance from the housing's top and bottom (see above: the ink has more). */
  padV:        1,
  /** Line box = round(size × lineK) — DabMeter's lineHeight. */
  lineK:       1.2,
  /** The advice line is this share of the verdict's size (2026-10-07: 0.9). */
  adviceK:     0.9,
  /** Two lines: never larger than this (a Mac window's housing is 41 pt — the mode box's reading is 16 there). */
  maxFont:     15,
  /** One line: the old sizes (≤ 10 pt, height − 2). */
  oneLineMax:  10,
  minFont:     7,
} as const;

export interface DabMeterType {
  twoLines: boolean;
  /** The verdict ("Multiplex strong") — or, on one line, the whole sentence. */
  font1: number;
  /** The advice ("Clear audio"), two-line housings only. */
  font2: number;
  /** Line boxes (lineHeight). */
  lh1: number;
  lh2: number;
  /** The three bars' height. */
  barsH: number;
}

/** DabMeter's sizes for a slot `height` pt tall. Pure. ★ Sizes are BEFORE ScreenText.sizeK (DSEG14's cell). */
export function dabMeterType(height: number, variant: 'line' | 'housing' | 'frame'): DabMeterType {
  const T = DAB_TYPE;
  const lh = (f: number) => Math.round(f * T.lineK);
  const adv = (f: number) => Math.max(T.minFont, Math.round(f * T.adviceK));
  const twoLines = variant === 'housing' && height >= T.twoLinesMin;
  let font1: number;
  if (twoLines) {
    font1 = T.minFont;
    for (let f = T.maxFont; f > T.minFont; f--) {
      if (lh(f) + lh(adv(f)) <= height - 2 * T.padV) { font1 = f; break; }
    }
  } else {
    font1 = Math.max(T.minFont, Math.min(T.oneLineMax, Math.floor(height - 2)));
  }
  const font2 = adv(font1);
  const barsH = Math.max(5, Math.min(twoLines ? height - 10 : height - 2, Math.round(font1 * 1.3)));
  return { twoLines, font1, font2, lh1: lh(font1), lh2: lh(font2), barsH };
}


/** Is the squelch muting? The gate's own verdict when the backend gives one, else bar geometry — the
 *  one rule the bar, the mode box's SQL and the LED / analogue meters all read (MeterValues.gate). */
export function sqlClosedOf(sql: number | undefined, gate: boolean | undefined, level: number): boolean {
  const on = sql != null && sql >= 0;
  return on && (gate ?? (level < (sql as number)));
}

// ── The LED table (§4.3) ──────────────────────────────────────────────────────

export const VU_SEGMENTS = 10;
// ── The calibrated scales: what the readout shows, and where it prints ────────

/** The readout's unit — the DISPLAY SETTINGS signal readout (`snr` / `smeter` / `dbfs`), or FM-DX's own
 *  dBf (the tuner screen, which has no such setting). */
export type MeterUnit = 'snr' | 'smeter' | 'dbfs' | 'dbf';
/** The S-meter's calibration — the mode box's since it was written (HF: S9 = −73 dBm, 6 dB per S-unit).
 *  ★ No VHF (S9 = −93 dBm) convention: the mode box does not use one, and the meters follow it. */
export const S9_DB = -73;
export const DB_PER_S_UNIT = 6;

export interface MeterScale {
  unit:    MeterUnit;
  /** The ten printed labels (one per segment / scale point). */
  labels:  readonly string[];
  /** The reading each label stands for, in the readout's unit — strictly increasing. */
  values:  readonly number[];
  /** The analogue card's red zone begins here (§4.5 "+30 to +60"). */
  redFrom: number;
  /** The small legend on the analogue card. */
  title:   string;
}
const sVal = (n: number) => S9_DB - DB_PER_S_UNIT * (9 - n);
/**
 * ★★★ THE FOUR PRINTED SCALES. Label i sits at scale point i (position i + 0.5).
 *  • S-meter: S1 S3 S5 S7 S9 +10 +20 +30 +40 +60 at their TRUE dB (−121 … −73 in 12 dB steps, then
 *    10 dB steps, then 20 dB to +60) — so S9+15 lands exactly half-way between +10 and +20.
 *  • dB (the dBFS readout — dBm on a Kiwi / OpenWebRX, whose readout says "dB" too): −120 … −40 in
 *    10 dB steps, then −20, the same shape as the S scale (the last division is 20 dB, like +40 → +60),
 *    and −80 / −70 either side of S9 at the top of the green.
 *  • SNR: 3 6 10 15 20 | 25 30 40 | 50 60 dB — 6 dB is where the app calls a signal present, 20 dB
 *    (solid copy) is the top of the green, 50–60 dB is the red-zone monster.
 *  • dBf (FM-DX): 10 … 100 in 10 dB steps — 50 dBf (a good FM signal) the top of the green.
 */
export const METER_SCALES: Record<MeterUnit, MeterScale> = {
  smeter: { unit: 'smeter', labels: ['S1', 'S3', 'S5', 'S7', 'S9', '+10', '+20', '+30', '+40', '+60'],
            values: [sVal(1), sVal(3), sVal(5), sVal(7), sVal(9), S9_DB + 10, S9_DB + 20, S9_DB + 30, S9_DB + 40, S9_DB + 60],
            redFrom: 7, title: 'SIGNAL' },
  dbfs:   { unit: 'dbfs', labels: ['-120', '-110', '-100', '-90', '-80', '-70', '-60', '-50', '-40', '-20'],
            values: [-120, -110, -100, -90, -80, -70, -60, -50, -40, -20], redFrom: 7, title: 'SIGNAL dB' },
  snr:    { unit: 'snr', labels: ['3', '6', '10', '15', '20', '25', '30', '40', '50', '60'],
            values: [3, 6, 10, 15, 20, 25, 30, 40, 50, 60], redFrom: 7, title: 'SNR dB' },
  dbf:    { unit: 'dbf', labels: ['10', '20', '30', '40', '50', '60', '70', '80', '90', '100'],
            values: [10, 20, 30, 40, 50, 60, 70, 80, 90, 100], redFrom: 7, title: 'SIGNAL dBf' },
};
/** The S-meter's printed scale — S9 is the top of the green (§4.3). */
export const VU_LABELS = METER_SCALES.smeter.labels;

/** Which scale a screen's readout is on: FM-DX says dBf (it passes its own label); everywhere else the
 *  signal readout setting. */
export function meterUnitOf(signalMode: 'snr' | 'smeter' | 'dbfs' | undefined, fmdx: boolean): MeterUnit {
  return fmdx ? 'dbf' : (signalMode ?? 'snr');
}

/** The number the readout shows: SNR in SNR mode, the absolute level (the bus's `dbfs` — dBFS, a Kiwi's /
 *  OpenWebRX's dBm, FM-DX's dBf) otherwise. Visual trim included — it is on the bus already. */
export function meterReading(unit: MeterUnit, m: { dbfs: number; snr: number }): number {
  'worklet';
  return unit === 'snr' ? m.snr : m.dbfs;
}

/** The S-reading of an absolute level: "S5", "S9", "S9+15" (S9 = −73, 6 dB per S-unit). */
export function sMeterText(db: number): string {
  if (db >= S9_DB) {
    const over = Math.round(db - S9_DB);
    return over > 0 ? `S9+${over}` : 'S9';
  }
  return `S${Math.max(1, 9 - Math.ceil((S9_DB - db) / DB_PER_S_UNIT))}`;
}

/** The mode box's text for a reading — the one formatter (the phone, the watch, the audio sheet). */
export function formatReading(unit: MeterUnit, v: number): string {
  if (unit === 'smeter') return sMeterText(v);
  if (unit === 'dbfs')   return `${Math.round(v)}dB`;
  if (unit === 'dbf')    return `${Math.round(v)} dBf`;
  return isFinite(v) ? `${Math.round(v)}db` : '';
}

/**
 * ★★★ A READING → its POSITION on the unit's printed scale (0..10, segment units).
 * Piecewise-linear through (values[i], i + 0.5): AT a label the needle stands on that label and the
 * label's LED is exactly on its threshold. Below the first label it runs on at the first division's
 * rate to 0; above the top label at the last division's rate to 10 — the needle PEGS half a division
 * past the top label and never leaves the card.
 */
export function meterPos(unit: MeterUnit, v: number): number {
  'worklet';
  const vals = METER_SCALES[unit].values;
  const n = vals.length;
  if (!(v === v)) return 0;                                   // NaN: no reading
  let p: number;
  if (v <= vals[0]) p = 0.5 + (v - vals[0]) / (vals[1] - vals[0]);
  else if (v >= vals[n - 1]) p = n - 0.5 + (v - vals[n - 1]) / (vals[n - 1] - vals[n - 2]);
  else {
    let i = 0;
    while (v > vals[i + 1]) i++;
    p = i + 0.5 + (v - vals[i]) / (vals[i + 1] - vals[i]);
  }
  return Math.max(0, Math.min(n, p));
}

/** The values on the meter bus this chain reads (structural, so this file stays React-free). */
export interface MeterBusValues {
  level: number; peak: number; snr: number; dbfs: number; raw?: number;
  sql?: number; gate?: boolean;
  /** The squelch threshold in the READOUT's quantity (the same unit as meterReading). */
  sqlVal?: number;
}
export interface ScaledMeterState { lvl: number; init: boolean }
export function makeScaledMeterState(): ScaledMeterState { return { lvl: 0, init: false }; }
/**
 * ★★★ The bus values the LED VU and the analogue meter draw from, re-expressed on the CALIBRATED scale:
 * `raw` / `level` / `peak` / `sql` become position / 10, so the meters' own uniform table (vuPos,
 * VU_THRESHOLDS, ringSegment, needleX) lands on the printed labels. Everything else passes through.
 *  • raw   = the readout, unsmoothed (the needle springs from it, §4.5 TRAP).
 *  • level = the same, with the bar's own meter ballistics (0.85 up / 0.35 down per update) — the LEDs'
 *            μ (§4.4). Smoothed in position, which the mapping keeps monotone.
 *  • sql   = the threshold on the SAME scale, or −1 (off, or not stated in the readout's unit — never a
 *            ring in the wrong place).
 */
export function scaleMeterValues<T extends MeterBusValues>(m: T, unit: MeterUnit, st: ScaledMeterState): T {
  const p = meterPos(unit, meterReading(unit, m));
  if (!st.init) { st.lvl = p; st.init = true; }
  else st.lvl += (p > st.lvl ? 0.85 : 0.35) * (p - st.lvl);
  const on = m.sql != null && m.sql >= 0 && m.sqlVal != null && Number.isFinite(m.sqlVal);
  return { ...m, raw: p / VU_SEGMENTS, level: st.lvl / VU_SEGMENTS, peak: Math.max(p, st.lvl) / VU_SEGMENTS,
           sql: on ? meterPos(unit, m.sqlVal as number) / VU_SEGMENTS : -1 };
}

export type LedColourName = 'green' | 'orange' | 'red';
/** 5 green / 3 orange / 2 red. ★ Never either colour setting — these are the LEDs' own colours. */
export function ledColourOf(i: number): LedColourName {
  return i < 5 ? 'green' : i < 8 ? 'orange' : 'red';
}

/** §4.3 hot / hi / base / dark / offCentre / offEdge, and the glow (Deck.mockup COLS). */
export const LED_SPEC: Record<LedColourName, { hot: string; hi: string; base: string; dark: string;
    offCentre: string; offEdge: string; glow: string; glowRgb: string }> = {
  green:  { hot: '#e9ffe9', hi: '#7dff9c', base: '#22d24e', dark: '#0c7a26', offCentre: '#1d3a23', offEdge: '#0b170e',
            glow: 'rgba(47,224,90,0.70)',  glowRgb: '47,224,90' },
  orange: { hot: '#fff3dc', hi: '#ffc36b', base: '#ff8a12', dark: '#a34a05', offCentre: '#3d2811', offEdge: '#170f06',
            glow: 'rgba(255,148,22,0.70)', glowRgb: '255,148,22' },
  red:    { hot: '#fff0ee', hi: '#ff8a80', base: '#f2231a', dark: '#8d0c07', offCentre: '#3e1613', offEdge: '#180807',
            glow: 'rgba(255,45,34,0.75)',  glowRgb: '255,45,34' },
};
/** The squelch ring: green open, red closed, full strength always (§4.3). */
export const RING_OPEN = '#3dff72';
export const RING_CLOSED = '#ff3a2e';

/** dB per segment: every printed scale's divisions are ~10 dB (the S scale 12 below S9 and 10 above; dB
 *  and dBf 10; SNR 3–10). It sets what "σ floor 1.5 dB", "~1 dB hysteresis" and the peak needle's
 *  "6 dB/s" mean in segment units. */
export const DB_PER_SEG = 10;

/** Each segment's threshold, in segment units: its CENTRE (i + 0.5), which is where the bar's squelch
 *  line sits for a ring on that segment (Deck.mockup `sqlPct: (sq + 0.5) × 10 %`). */
export const VU_THRESHOLDS: readonly number[] = Array.from({ length: VU_SEGMENTS }, (_, i) => i + 0.5);

/** A meter-bus fraction (0..1 — on the LED / analogue meters, the CALIBRATED position / 10 that
 *  scaleMeterValues puts there) → segment position (0..10). */
export function vuPos(norm: number): number {
  'worklet';
  return 10 * Math.max(0, Math.min(1, norm));
}

/**
 * The squelch ring's segment: the one whose THRESHOLD is nearest the squelch position — the LED that
 * is half-lit at the level where the gate opens. −1 = squelch off (−1 on the bus): no ring.
 * ★ Reads VU_THRESHOLDS, the table the segments light from, so the two can never disagree.
 */
export function ringSegment(sqlNorm: number | undefined | null, thresholds?: readonly number[]): number {
  'worklet';
  const th = thresholds ?? VU_THRESHOLDS;   // ★ not a default parameter — see WORKLET DEFAULTS above
  if (sqlNorm == null || !(sqlNorm >= 0)) return -1;
  const p = vuPos(sqlNorm);
  let best = 0, bestD = Infinity;
  for (let i = 0; i < th.length; i++) {
    const d = Math.abs(th[i] - p);
    if (d < bestD) { bestD = d; best = i; }
  }
  return best;
}

/* ★★ §4.3 HAD A PEAK HOLD (one segment above the level, ~1 s — `peakStep`, the worklet whose default
 *  parameter was the 11 B7 crash above). REMOVED, Stuart 2026-10-01: "no peak hold on the LED, it's
 *  too confusing" — the held LED one above the live edge made the LED BELOW it look like the one
 *  dimming first. The analogue meter's peak NEEDLE (§4.5) stays; he likes it. */

// ── §4.4 The edge LED: partial brightness ─────────────────────────────────────

/** Φ, the standard normal CDF (Abramowitz & Stegun 7.1.26, |ε| < 1.5e-7). */
export function phi(x: number): number {
  'worklet';
  const z = Math.abs(x) / Math.SQRT2;
  const t = 1 / (1 + 0.3275911 * z);
  const y = 1 - (((((1.061405429 * t - 1.453152027) * t) + 1.421413741) * t - 0.284496736) * t + 0.254829592) * t * Math.exp(-z * z);
  return x >= 0 ? 0.5 * (1 + y) : 0.5 * (1 - y);
}

/** σ's floor: 1.5 dB (§4.4). A steady carrier gets a crisp edge, never an infinitely sharp one. */
export const SIGMA_FLOOR_DB = 1.5;
/** The running window for σ: ~0.5 s. */
export const SIGMA_WINDOW_MS = 500;

/** A running window of samples (ms, value). Mutated in place; the meter keeps one per mount. */
export interface SampleWindow { t: number[]; v: number[] }
export function makeWindow(): SampleWindow { return { t: [], v: [] }; }
/** Add a sample, drop what is older than `spanMs`; returns the window's population std-dev. */
export function pushSample(w: SampleWindow, tMs: number, v: number, spanMs = SIGMA_WINDOW_MS): number {
  w.t.push(tMs); w.v.push(v);
  while (w.t.length > 1 && tMs - w.t[0] > spanMs) { w.t.shift(); w.v.shift(); }
  const n = w.v.length;
  let m = 0;
  for (const x of w.v) m += x;
  m /= n;
  let s = 0;
  for (const x of w.v) s += (x - m) * (x - m);
  return Math.sqrt(s / n);
}

/**
 * brightness(T) = Φ((μ − T) / σ): the fraction of time a signal of mean μ and spread σ spends above
 * the threshold — which is what the eye sees of a real LM3915 LED switching fully on and off (§4.4).
 * All in dB; σ is floored. ★ No linear ramp between thresholds (§4.4 TRAP): a steady carrier between
 * two thresholds lights the lower one fully and the upper one not at all.
 */
export function edgeBrightness(muDb: number, thresholdDb: number, sigmaDb: number): number {
  'worklet';
  const s = Math.max(SIGMA_FLOOR_DB, sigmaDb);
  return phi((muDb - thresholdDb) / s);
}

/** §4.4 eye filter: exponential, τ ≈ 100 ms, and at most 0.35 change per frame. ★ The ONLY easing. */
export const EYE_TAU_MS = 100;
export const EYE_MAX_STEP = 0.35;
export function eyeStep(b: number, target: number, dtMs: number, tauMs?: number, maxStepArg?: number): number {
  'worklet';
  // ★ not default parameters — see WORKLET DEFAULTS above
  const tau = tauMs ?? EYE_TAU_MS, maxStep = maxStepArg ?? EYE_MAX_STEP;
  const dt = Math.max(0, Math.min(250, dtMs));   // a stalled frame must not become one giant jump
  let d = (target - b) * (1 - Math.exp(-dt / tau));
  if (d > maxStep) d = maxStep; else if (d < -maxStep) d = -maxStep;
  return b + d;
}

/**
 * ★★★ THE LED STRIP STEPS AT ≤ 60 Hz, NOT AT THE DISPLAY RATE. A Reanimated frame callback fires on
 * EVERY display frame — 120 a second on a ProMotion iPhone (Info.plist CADisableMinimumFrameDurationOnPhone)
 * — and each step that moves a brightness re-records and re-presents the strip's Skia canvas. The
 * strip has NOTHING that moves across the screen: every frame is ten brightnesses easing with τ =
 * 100 ms (eyeStep), so the 120 Hz half of those frames changes a brightness by ≤ 4 % — a step no eye
 * resolves, at twice the GPU and UI-thread cost. Every phone without ProMotion has always drawn it at
 * 60. ★ The easing is TIME-based (dt), so the look is identical — only how often it
 * is drawn changes. Power audit 2026-10-01.
 * ★ 12 ms, not 16.7: a 60 Hz panel's frames (16.7 ms) all pass, a 120 Hz panel's alternate (8.3 → skip,
 *   16.7 → step), and frame jitter around either cannot halve a 60 Hz panel to 30.
 */
export const METER_MIN_FRAME_MS = 12;
export interface MeterCadence { acc: number }
/** Add one display frame's time; returns the elapsed ms to step the meter by, or 0 = skip this frame
 *  (the time is carried, so nothing is lost). */
export function meterTick(st: MeterCadence, dtMs: number, minMs?: number): number {
  'worklet';
  const min = minMs ?? METER_MIN_FRAME_MS;   // ★ not a default parameter — see WORKLET DEFAULTS above
  st.acc += Math.max(0, dtMs);
  if (st.acc < min) return 0;
  const d = st.acc;
  st.acc = 0;
  return d;
}

/** "Steady LEDs": solid on / off with ~1 dB of hysteresis — on above T + ½, off below T − ½. */
export const STEADY_HYST_DB = 1;
export function steadyLit(wasLit: boolean, muDb: number, thresholdDb: number, hystDb?: number): boolean {
  'worklet';
  const h = hystDb ?? STEADY_HYST_DB;   // ★ not a default parameter — see WORKLET DEFAULTS above
  return wasLit ? muDb > thresholdDb - h / 2 : muDb > thresholdDb + h / 2;
}

/**
 * One segment's TARGET brightness this frame (before the eye filter).
 * • steady (setting, or OS Reduce Motion): hysteresis, 0 / 1.
 * • squelch muting: the dim level only — no σ shimmer under the red ring (§4.4) — so the plain
 *   threshold, 0 / 1.
 * • otherwise: Φ((μ − T)/σ).
 */
export function segmentTarget(i: number, muPos: number, sigmaPos: number, steady: boolean, muting: boolean,
                              wasLit: boolean, thresholds?: readonly number[]): number {
  'worklet';
  // ★ not a default parameter — see WORKLET DEFAULTS above
  const mu = muPos * DB_PER_SEG, T = (thresholds ?? VU_THRESHOLDS)[i] * DB_PER_SEG;
  if (steady) return steadyLit(wasLit, mu, T) ? 1 : 0;
  if (muting) return mu > T ? 1 : 0;
  return edgeBrightness(mu, T, sigmaPos * DB_PER_SEG);
}

// ── §4.5 The edgewise needles ─────────────────────────────────────────────────

/** Scale inset each side (§4.5 "scale points at 8 + (i + 0.5) × (width − 16) / 10"). */
export const EDGE_INSET = 8;
/** x of a scale point `i` (label / major tick) in a window `w` wide. */
export function scalePointX(i: number, w: number): number {
  return EDGE_INSET + (i + 0.5) * (w - 2 * EDGE_INSET) / VU_SEGMENTS;
}
/** x of a segment POSITION (0..10) — the same table: position T_i lands on scale point i. */
export function needleX(pos: number, w: number): number {
  'worklet';
  const p = Math.max(0, Math.min(VU_SEGMENTS, pos));
  return EDGE_INSET + p * (w - 2 * EDGE_INSET) / VU_SEGMENTS;
}

export interface SpringParams { mass: number; stiffness: number; damping: number }
/** ★★★ 103-2 THE NEEDLE GLIDES FOR AS LONG AS ITS READINGS ARE APART (Stuart 12-07, iPhone: "analogue VU style SNR meter has
 *  lost its smoothness and is jerking"). Since b101 a VibeServer's meter shows its DISPLAY SNR (sig.snrPk), a new reading
 *  every ~0.75 s (SnrPeakMeter kFramesPerUpdate): a 300 ms VU swing then sat still for half a second — step, glide, freeze
 *  (measured off his recording: 25–35 frames still, ~10 moving). The settle time follows the smoothed gap between
 *  readings: a 10-a-second feed keeps the 300 ms VU movement, a 0.75 s feed glides ~0.7 s and is still moving when the
 *  next one lands. Capped at 0.9 s — a meter slower than that misreads a fade. */
export function needleSettleS(gapMs: number): number {
  if (!Number.isFinite(gapMs) || gapMs <= 0) return 0.3;
  return Math.max(0.3, Math.min(0.9, (gapMs / 1000) * 0.95));
}
/**
 * Signal ballistics (§4.5): a real VU movement — 99 % in 300 ms with ~1 % overshoot; with Reduce
 * Motion, CRITICALLY damped (no overshoot, same 300 ms). Mass 1, so ω = √k and ζ = c / 2ω.
 *   ζ = 0.82 → overshoot e^(−ζπ/√(1−ζ²)) ≈ 1.1 %; ω chosen so the envelope is inside 1 % at 300 ms.
 *   ζ = 1   → (1 + ωt)·e^(−ωt) = 0.01 at ωt ≈ 6.64.
 */
export function needleSpring(reduceMotion: boolean, settleS = 0.3): SpringParams {
  const t = Math.max(0.3, settleS);
  if (reduceMotion) {
    const w = 6.64 / t;
    return { mass: 1, stiffness: w * w, damping: 2 * w };
  }
  const z = 0.82;
  const w = Math.log(100 / Math.sqrt(1 - z * z)) / (z * t);
  return { mass: 1, stiffness: w * w, damping: 2 * z * w };
}

/** Peak needle: holds ~1 s, then drifts down ~6 dB/s, EASING IN (the drift speeds up over ~0.3 s). */
export const PEAK_NEEDLE_HOLD_MS = 1000;
export const PEAK_NEEDLE_DB_PER_S = 6;
export const PEAK_NEEDLE_EASE_MS = 300;
export interface PeakNeedle { pos: number; heldMs: number }
/**
 * One frame of the peak needle. ★ It is PUSHED by the signal needle's ON-SCREEN position (§4.5:
 * `peak = max(peak, signalNeedleAnimatedPos)`), never the raw level, so it can never jump ahead.
 */
export function peakNeedleStep(p: PeakNeedle, needlePos: number, dtMs: number): number {
  'worklet';
  const dt = Math.max(0, Math.min(250, dtMs));
  if (needlePos >= p.pos) { p.pos = needlePos; p.heldMs = 0; return p.pos; }
  p.heldMs += dt;
  if (p.heldMs <= PEAK_NEEDLE_HOLD_MS) return p.pos;
  const since = p.heldMs - PEAK_NEEDLE_HOLD_MS;
  const ease = Math.min(1, since / PEAK_NEEDLE_EASE_MS);
  const rate = (PEAK_NEEDLE_DB_PER_S / DB_PER_SEG) * ease * ease;   // segment units per second
  p.pos = Math.max(needlePos, p.pos - rate * dt / 1000);
  return p.pos;
}

// ── §9 Landscape ──────────────────────────────────────────────────────────────

/**
 * Deck.mockup's landscape `L` (scale 1): grid `minmax(0,1fr) 62 360 62 minmax(0,1fr)`, rows 28 / 28 /
 * auto, column gap 8, row gap 6 — a 62 pt control band — and the display column's LED strip (padding
 * 3 6 2, LEDs 9, labels 6.5) or edgewise window (padding 2, window 24 with the 28 pt print shifted up
 * 2). `today*` are TODAY's LandscapeBar (ControlsBar: DRUM_H 44, SIG_H 40 / tablet 62, BTN_W 56, the
 * 340 pt display, GAP 6).
 */
export const LAND = {
  band:          62,
  keyW:          62,
  dispW:         360,
  colGap:        8,
  rowGap:        6,
  todayDrum:     44,
  todayBar:      40,
  todayBarTab:   62,
  todayKeyW:     56,
  todayDispW:    340,
  todayGap:      6,
  /** Frequency window ↔ meter gap (the VU column's `gap: 6px`), and the squeezed one. */
  meterGap:      6,
  meterGapTight: 3,
  ledPadTop:     3,
  ledPadBottom:  2,
  /** Without the labels the strip keeps a symmetric 3 pt below the LEDs. */
  ledPadBottomBare: 3,
  ledPadX:       6,
  ledH:          9,
  ledLabelGap:   2,
  ledLabel:      6.5,
  edgePad:       2,
  edgeWindow:    24,
  /** The print is designed on a 28 pt card and drawn 2 pt up in the 24 pt window (`svgTop: -2px`). */
  edgePrint:     28,
  edgePrintTop:  -2,
  /** Below this the frequency window is not worth having: the tube stack's floor is 18 (MIN_GLASS 8 +
   *  pip, collar, clearances), and the digits need a little air over it. */
  minFreq:       20,
  /** Below this an edgewise card is only ticks — show the bar instead. */
  minEdgeWindow: 14,
  /** §9 TRAP: below ~740 pt the LED strip loses its labels and the analogue meter becomes the bar. */
  smallW:        740,
  /** Hyperlegible digits 25; mode box 15 / 11 in a 70 pt box (as portrait). */
  digit:         25,
  modeBox:       70,
  modeFont:      15,
  readingFont:   11,
  /** Legibility floors for the mode box (absolute pt — a floor does not scale down). */
  minModeFont:   9,
  minReadingFont: 7,
  /** §9 legends 78 % (the mockup's `transform: scale(0.78)`), on the cap keys. */
  legendScale:   0.78,
  /** Black's gloss panel: padding 4 — drawn OUTSIDE the display column, in the gaps, so it costs no
   *  height (see landscapeDeck). */
  glossPad:      4,
  /** ★★ The band GROWS with the window's height (build 356, the 17 Pro Max): today's band up to the
   *  SE's 375 pt, the mockup's 62 pt from 430 pt — the height of the phone the mockup was drawn on (a
   *  Pro Max, 932 × 430) — and a straight line between. In POINTS, never pixels: the SE (2x) and the
   *  17 Pro Max (3x) lay out in points of about the same physical size. */
  growFromH:     375,
  /** ★ …and every PHONE deck that is not the untouched default gets at least this much over today's
   *  (B8, Stuart on the SE in Display Zoom, 568 × 320: "landscape has a little room to spare height
   *  wise, its portrait that was tight"). A floor, not a new curve: the mid phones and the Pro Max are
   *  where the curve already puts them; the SE gains 6 pt. Never on a tablet (its today is already 62). */
  phoneLift:     6,
  /** ★★★ …and NO PHONE BAND BELOW 40 pt, in absolute points (Stuart, 2026-10-03, the SE in Display Zoom:
   *  "the icons on the buttons are blurry blobs … in landscape mode you have room to make the control bar
   *  slightly higher"). The width-scaled band was 27 pt there (r(44) at 0.61), so each key was 12 pt and its
   *  icon 10 — a floor, because scaling the band with the WIDTH is what shrank the keys below legibility.
   *  Applies to every phone deck, the untouched default bar included; tablets are already well over it. */
  phoneFloor:    40,
  /** ★ …and no phone KEY narrower than 40 pt (2026-10-03, emulator at the SE's 568 pt less Android's navigation
   *  bar: r(56) at 0.565 = 32 pt, and SET read "SE", 100k read "100"). The drums give the width back. */
  phoneKeyMinW:  40,
  growToH:       430,
  /** ★★★ …and on past the mockup on a TALLER PHONE (Stuart, 2026-10-11, the Moto G35 — 1129 × 508 dp in landscape:
   *  "make the landscape controls slightly taller to make the nixies a bit larger as they are difficult to read").
   *  The 62 pt band was drawn for the tallest iPhone (440 pt in landscape); an Android phone at 508 dp held to it
   *  gave the analogue deck a 22 dp frequency window. From tallFromH the band grows again, to tallBand at tallToH.
   *  From 440 so no iPhone moves; phones only (a tablet's band is already its own). */
  tallFromH:     440,
  tallToH:       500,
  tallBand:      74,
  /** SDRScreen `pillWrap`: 8 pt each side of the bar. */
  screenMargin:  8,
  /** ControlsBar's drum columns: `minWidth: s.r(80)`. */
  drumMin:       80,
} as const;

export interface LandscapeLayout {
  /** The control band — see landscapeBand: today's on the SE and on the default chassis's bar, growing
   *  with the window's height to the mockup's 62 pt on a large phone. One height across meter × shared
   *  on a chassis (except the default chassis's bar, which is today's, as in portrait §4.1). */
  bandH:       number;
  /** Every key is exactly this tall (§11): half the band less the row gap. */
  keyH:        number;
  rowGap:      number;
  colGap:      number;
  keyW:        number;
  dispW:       number;
  /** Each drum column's width (the `minmax(0,1fr)` tracks), for the geometry test. */
  drumW:       number;
  /** The plate's side padding (silver 24 so the screws clear the drums, §9). */
  padH:        number;
  /** The meter actually drawn — the setting, or the bar where the analogue card cannot fit (§9 TRAP). */
  meter:       MeterKind;
  /** The bar frame's height (bar meter only): today's on the default chassis, the whole band on metal. */
  barH:        number;
  /** Compact (LED / analogue) column; zeros on the bar. */
  freqH:       number;
  meterGap:    number;
  housingH:    number;
  ledPadTop:   number;
  ledPadBottom: number;
  ledPadX:     number;
  ledH:        number;
  /** 0 = the strip has no labels (small screens, §9 TRAP). */
  labelH:      number;
  labelGap:    number;
  edgePad:     number;
  edgeWindow:  number;
  /** The edgewise print's design height and its offset in the window (the mockup's 28 at −2 in 24). */
  edgePrintH:  number;
  edgePrintTop: number;
  digit:       number;
  modeFont:    number;
  readingFont: number;
  /** Key legend scale: today's on the default deck, 78 % on the cap keys. */
  legendScale: number;
  /** Black: the gloss panel's reach beyond the display column on every side. */
  glossOut:    number;
}

/**
 * ★★★ THE LANDSCAPE BAND'S HEIGHT (§9, revised for build 356).
 *
 * §9 held the band to TODAY's — the taller of the 44 pt drum and the bar frame, both scaled with the
 * WIDTH (r) — and that is 32 pt on the SE but only 45 pt on a 17 Pro Max, whose 440 pt of height could
 * carry the mockup's 62: Stuart, "the Nixies are tiny in landscape on a 17 Pro Max". So the band grows
 * with the window's HEIGHT in points:
 *
 *     t    = clamp((H − 375) / (430 − 375), 0, 1)
 *     band = max(today, round(today + (62 − today) × t))
 *
 *   SE 667 × 375 ........ t 0    → 40 (the phone floor; today's was 32)
 *   SE Display Zoom 320 .. t 0    → 40 (the phone floor; today's was 27)
 *   iPhone 14 844 × 390 .. t .27  → 46   (today 40)
 *   iPhone 16 852 × 393 .. t .33  → 47   (today 40)
 *   iPhone 17 874 × 402 .. t .49  → 52   (today 42)
 *   Pro Max 932 × 430 .... t 1    → 62   (today 44) — the mockup's own frame
 *   17 Pro Max 956 × 440 . t 1    → 62   (today 45)
 *   tablets .............. today's r(62) is already ≥ 62 — unchanged
 *
 * ★★ The default chassis's BAR keeps today's band everywhere (§3.1 / §13.1: pixel for pixel) — the one
 *   exception, exactly as in portrait §4.1, where the default bar keeps today's and the LED / analogue
 *   deck is the taller block.
 * ★ No PixelRatio anywhere: points are the same physical size on a 2x and a 3x screen.
 */
export function landscapeBand(o: { plate: unknown; meter: MeterKind; tablet: boolean; H?: number;
                                   r: (n: number) => number; display?: string }): number {
  const today = Math.max(o.r(LAND.todayDrum), o.r(o.tablet ? LAND.todayBarTab : LAND.todayBar));
  // ★ Only the UNTOUCHED deck (default chassis, bar meter, Hyperlegible) keeps today's band for pixel parity.
  //   Any other Display grows too — Nixie tubes on the default chassis were the ones "tiny in landscape on a
  //   17 Pro Max" (Stuart, 2026-09-30). `display` absent = treated as Hyperlegible (today's callers/tests).
  const untouched = !o.plate && o.meter === 'bar' && (o.display == null || o.display === 'hyper');
  if (o.H == null) return today;
  // ★ The phone floor (LAND.phoneFloor) — the untouched default bar included (Stuart's SE screenshot was it).
  const floor = o.tablet ? 0 : LAND.phoneFloor;
  if (untouched) return Math.max(today, floor);
  const t = Math.max(0, Math.min(1, (o.H - LAND.growFromH) / (LAND.growToH - LAND.growFromH)));
  const lifted = o.tablet ? today : Math.min(LAND.band, today + LAND.phoneLift);
  const tall = o.tablet || o.H <= LAND.tallFromH ? 0 : Math.round(LAND.band + (LAND.tallBand - LAND.band)
    * Math.max(0, Math.min(1, (o.H - LAND.tallFromH) / (LAND.tallToH - LAND.tallFromH))));
  return Math.max(today, lifted, floor, tall, Math.round(today + (LAND.band - today) * t));
}

/**
 * ★★★ THE LANDSCAPE DECK (§9). One band of controls — `[VFO drum] [step / cog] [display] [audio / chat]
 * [zoom drum]` — then the status row. The band's height is landscapeBand's: today's on the SE, growing
 * with the window's height to the mockup's 62 pt on a large phone.
 *
 * ★★ WHERE THE BRIEF CANNOT BE MET WHOLE: the mockup's band is 62 pt and it calls that "today". It is
 *   today's band on a TABLET (the 62 pt bar frame), but on a phone today's band is 44 pt (the 44 pt drum
 *   over a 40 pt bar), scaled with the width — 32 pt on the SE. §9 held every phone to today's; build
 *   356 showed what that costs on a 17 Pro Max (tiny tubes in 440 pt of height), so the band now grows
 *   with the height (landscapeBand), and wherever it is still short the mockup's column is FITTED into
 *   it: the frequency window flexes (as in portrait), the gap tightens, the LED labels go, and last —
 *   where the mode box could no longer be read (the SE's 32 pt band) — the meter gives way to the bar,
 *   §9's own "or the bar". On a tablet and on a Pro Max every mockup number comes out exactly.
 *
 * Columns: the default chassis keeps today's (56 / 340 / 6), so its bar deck is pixel-for-pixel today's
 * and switching meter moves nothing sideways; silver and black take the mockup's grid (62 / 360 / 8).
 *
 * @param plate  null on the default chassis; silver has screws, black the gloss panel
 * @param W      the window width (pt)
 * @param scale  the UI scale's factor (the 6.5 pt label is not rounded); `r` its rounding (s.r)
 */
export function landscapeDeck(o: { plate: { screws: boolean; gloss: boolean } | null; meter: MeterKind;
                                   tablet: boolean; W: number; scale: number; r: (n: number) => number;
                                   singleDrum?: boolean;
                                   /** The window's height (pt) — the band grows with it (landscapeBand).
                                    *  Absent = today's band. */
                                   H?: number;
                                   /** The Display (faceplate §7) — any but Hyperlegible lets the default bar deck grow. */
                                   display?: string }): LandscapeLayout {
  const { r, plate } = o;
  const bandH = landscapeBand({ plate, meter: o.meter, tablet: o.tablet, H: o.H, r, display: o.display });
  const rowGap = r(LAND.rowGap);
  const keyH = (bandH - rowGap) / 2;
  const colGap = r(plate ? LAND.colGap : LAND.todayGap);
  const keyW = Math.max(r(plate ? LAND.keyW : LAND.todayKeyW), o.tablet ? 0 : LAND.phoneKeyMinW);
  const dispW = r(plate ? LAND.dispW : LAND.todayDispW);
  const padH = !plate ? r(12) : r(plate.screws ? 24 : 12);
  const inner = o.W - 2 * LAND.screenMargin - 2 * padH;
  const drums = o.singleDrum ? 1 : 2;
  const drumW = (inner - 2 * keyW - dispW - (drums + 2) * colGap) / drums;
  const small = o.W < LAND.smallW;
  const minFreq = r(LAND.minFreq);
  const zero = { freqH: 0, meterGap: 0, housingH: 0, ledPadTop: 0, ledPadBottom: 0, ledPadX: 0, ledH: 0,
                 labelH: 0, labelGap: 0, edgePad: 0, edgeWindow: 0, edgePrintH: 0, edgePrintTop: 0 };
  const base = { bandH, keyH, rowGap, colGap, keyW, dispW, drumW, padH,
                 legendScale: plate ? LAND.legendScale : 1, glossOut: plate?.gloss ? r(LAND.glossPad) : 0 };
  // The window's type: capped at the mockup's sizes, shrunk to the window. The mode box stacks the mode
  // over the reading, so the reading takes what the mode's line leaves.
  // (ModeReadout sets each line at round(size × 1.15).)
  const lh = (n: number) => Math.round(n * 1.15);
  const fit = (cap: number, room: number) => { let v = cap; while (v > 1 && lh(v) > room) v--; return v; };
  const fonts = (freqH: number) => {
    const modeFont = fit(Math.min(r(LAND.modeFont), Math.floor(freqH * 0.5)), freqH - lh(LAND.minReadingFont));
    return {
      digit:       Math.min(r(LAND.digit), Math.floor((freqH - 2) / 1.12)),
      modeFont,
      readingFont: fit(r(LAND.readingFont), freqH - lh(modeFont)),
    };
  };
  /** ★ Legible, or not drawn: a mode box below 9 / 7 pt cannot be read, and the bar (today's, which
   *  has room for both) is the honest fallback — §9's own "or the bar". */
  const legible = (f: { modeFont: number; readingFont: number }) =>
    f.modeFont >= LAND.minModeFont && f.readingFont >= LAND.minReadingFont;
  const bar = (): LandscapeLayout => ({
    ...base, ...zero, meter: 'bar', digit: 0, modeFont: 0, readingFont: 0,
    // ★ Default: today's frame, top-aligned in the band. Metal: the bar fills the band (the mockup's
    //   `barH: 62px` = its band).
    barH: plate ? bandH : r(o.tablet ? LAND.todayBarTab : LAND.todayBar),
  });
  if (o.meter === 'bar') return bar();

  if (o.meter === 'vu') {
    const padTop = r(LAND.ledPadTop), ledH = r(LAND.ledH), ledPadX = r(LAND.ledPadX);
    const labelled = r(LAND.ledPadBottom) + r(LAND.ledLabelGap) + LAND.ledLabel * o.scale;
    let meterGap = r(LAND.meterGap);
    const labels = !small && bandH - meterGap - (padTop + ledH + labelled) >= minFreq;
    const housingH = padTop + ledH + (labels ? labelled : r(LAND.ledPadBottomBare));
    if (bandH - meterGap - housingH < minFreq) meterGap = r(LAND.meterGapTight);
    const freqH = bandH - meterGap - housingH;
    const f = fonts(freqH);
    if (freqH < minFreq || !legible(f)) return bar();
    return { ...base, ...zero, meter: 'vu', barH: 0, freqH, meterGap, housingH,
             ledPadTop: padTop, ledPadBottom: labels ? r(LAND.ledPadBottom) : r(LAND.ledPadBottomBare), ledPadX, ledH,
             labelH: labels ? LAND.ledLabel * o.scale : 0, labelGap: labels ? r(LAND.ledLabelGap) : 0,
             ...f };
  }

  // Analogue. ★ §9 TRAP: below ~740 pt the card cannot be read — the bar, not a smear of ticks.
  if (small) return bar();
  const edgePad = r(LAND.edgePad);
  let meterGap = r(LAND.meterGap);
  let edgeWindow = r(LAND.edgeWindow);
  if (bandH - meterGap - 2 * edgePad - edgeWindow < minFreq) {
    meterGap = r(LAND.meterGapTight);
    edgeWindow = Math.min(edgeWindow, bandH - meterGap - 2 * edgePad - minFreq);
  }
  if (edgeWindow < r(LAND.minEdgeWindow)) return bar();
  const housingH = 2 * edgePad + edgeWindow;
  const freqH = bandH - meterGap - housingH;
  const f = fonts(freqH);
  if (!legible(f)) return bar();
  const k = edgeWindow / LAND.edgeWindow;
  return { ...base, ...zero, meter: 'edge', barH: 0, freqH, meterGap, housingH, edgePad, edgeWindow,
           edgePrintH: LAND.edgePrint * k, edgePrintTop: LAND.edgePrintTop * k, ...f };
}
