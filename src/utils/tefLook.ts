/**
 * tefLook.ts — ★★ HOW THE TEF / FM-DX SCREEN LOOKS, THE LISTENER'S OWN CHOICE (Stuart 12-08 / 12-10). The app's twin of the
 * web's MENU › DISPLAY TEF rows (web/client/index.html .tefOnlyRow, portable.ts VIEW_KEYS tef*): the dial, local / DX
 * station, band-bar (colour + mode), station name, now-playing and RDS stats colours, and the dial's LOCAL · DX · BOTH switch.
 *
 * ★★★ NEVER THE SERVER'S. A server owner never dictates how this screen looks (feedback_tef_view_is_users_choice) — saved on
 *     THIS DEVICE (AsyncStorage, one choice for every server: the app's settings travel with the app, no portable store).
 * ★ Unset (null) = the screen's own look, exactly as before: the faceplate's display colour, the bars' blue, the needle red
 *   (TEF_NEEDLE_DEFAULT).
 * ★ AGENTS.md — no dead controls: `lookRows` says which rows a screen draws. An FM-DX server has no DX Log, so no band bars
 *   and no DX catches: those rows are not offered there.
 * Pure (no React Native) — scripts/test_tef_look.ts.
 */

export type TefBarMode = '' | 'pal' | 'snr';
export type TefDxShow = 'both' | 'local' | 'dx';

export interface TefLook {
  /** ★★ 12-12 the VFO: the dial's needle, its IF panels and the tuned station's box (null = the dial's own red) — the web's
   *  NEEDLE COLOUR (vfoColor) over the DIAL COLOUR row (Stuart: "also the VFO colour is missing here") */
  needle: string | null;
  /** the dial's scale, ticks, MHz figures and band label */
  dial: string | null;
  /** station names on the dial (locals on a TEF) */
  stn: string | null;
  /** DX catches on the dial — names and pointers (null = the stations' colour) */
  dx: string | null;
  /** the band snapshot's bars (null = the default blue) */
  bar: string | null;
  /** the bars' colouring: one colour, the waterfall palette by height, or SNR over the band's floor */
  barMode: TefBarMode;
  /** Advanced RDS: the station name */
  ps: string | null;
  /** Advanced RDS: radiotext, RT+, Long PS, RadioDNS NOW */
  np: string | null;
  /** Advanced RDS: signal and the other RDS stats */
  rt: string | null;
  /** the dial's LOCAL · DX · BOTH switch */
  dxShow: TefDxShow;
}

export const TEF_LOOK_KEY = 'lsv_tef_look_v1';
/** The 12-08 bar-colour key (r,g,b) — read once into `bar` so nobody loses the colour they picked. */
export const TEF_LOOK_LEGACY_BAR_KEY = 'lsv_tef_bar_rgb';
/** The dial's own needle red (FmdxDial's RED_RGB 245,50,30) — what an unset VFO NEEDLE COLOUR draws. */
export const TEF_NEEDLE_DEFAULT = '#f5321e';
/** The web's TEF_BAR_DEFAULT. */
export const TEF_BAR_DEFAULT = '#3a9fd8';

export const TEF_LOOK_DEFAULT: TefLook = {
  needle: null, dial: null, stn: null, dx: null, bar: null, barMode: '', ps: null, np: null, rt: null, dxShow: 'both',
};

/** The colours offered — a swatch row, as the app has no colour picker. The web's defaults are among them. */
export const TEF_SWATCHES: Array<{ name: string; hex: string }> = [
  { name: 'Amber', hex: '#ffb833' }, { name: 'Orange', hex: '#ff7a2e' }, { name: 'Red', hex: '#ff4a3d' },
  { name: 'Pink', hex: '#d65ab0' }, { name: 'Purple', hex: '#9a6ae0' }, { name: 'Blue', hex: '#3a9fd8' },
  { name: 'Cyan', hex: '#36c9c6' }, { name: 'Green', hex: '#4cc46a' }, { name: 'Lime', hex: '#b6e04a' },
  { name: 'White', hex: '#ffffff' },
];

const HEX = /^#[0-9a-f]{6}$/i;
const hexOr = (v: unknown): string | null => (typeof v === 'string' && HEX.test(v) ? v.toLowerCase() : null);

/** From the stored JSON (and the 12-08 bar key, 'r,g,b'). Anything unreadable is the default — never a throw. */
export function parseTefLook(json: string | null | undefined, legacyBarRgb?: string | null): TefLook {
  let o: Record<string, unknown> = {};
  try { const p = json ? JSON.parse(json) : null; if (p && typeof p === 'object') o = p as Record<string, unknown>; } catch { /* default */ }
  const look: TefLook = {
    needle: hexOr(o.needle), dial: hexOr(o.dial), stn: hexOr(o.stn), dx: hexOr(o.dx), bar: hexOr(o.bar),
    barMode: o.barMode === 'pal' || o.barMode === 'snr' ? o.barMode : '',
    ps: hexOr(o.ps), np: hexOr(o.np), rt: hexOr(o.rt),
    dxShow: o.dxShow === 'local' || o.dxShow === 'dx' ? o.dxShow : 'both',
  };
  if (!json && legacyBarRgb) {
    const m = /^(\d{1,3}),(\d{1,3}),(\d{1,3})$/.exec(legacyBarRgb.trim());
    if (m) look.bar = '#' + [m[1], m[2], m[3]].map((x) => Math.min(255, Number(x)).toString(16).padStart(2, '0')).join('');
  }
  return look;
}
export function serialiseTefLook(l: TefLook): string { return JSON.stringify(l); }

/** '#rrggbb' → 'r,g,b' (the dial's ink form), or null. */
export function hexToRgbStr(hex: string | null | undefined): string | null {
  const m = hex ? /^#([0-9a-f]{6})$/i.exec(hex) : null;
  if (!m) return null;
  const x = parseInt(m[1], 16);
  return `${(x >> 16) & 255},${(x >> 8) & 255},${x & 255}`;
}
export function hexToRgb(hex: string | null | undefined): [number, number, number] | null {
  const s = hexToRgbStr(hex);
  return s ? (s.split(',').map(Number) as [number, number, number]) : null;
}

export type TefLookRow = 'needle' | 'dial' | 'stn' | 'dx' | 'bar' | 'ps' | 'np' | 'rt';
/** The rows this screen draws (AGENTS.md: a row that changes nothing is not offered).
 *  @p bars — a band snapshot exists (a VibeServer TEF with a DX Log); @p dx — the DX Log tags catches; @p rds — the
 *  Advanced RDS block shows station name / now-playing / stats rows (every FM screen). */
export function lookRows(o: { bars: boolean; dx: boolean; rds: boolean }): TefLookRow[] {
  const r: TefLookRow[] = ['needle', 'dial', 'stn'];
  if (o.dx) r.push('dx');
  if (o.bars) r.push('bar');
  if (o.rds) r.push('ps', 'np', 'rt');
  return r;
}
export const TEF_LOOK_LABEL: Record<TefLookRow, string> = {
  needle: 'VFO NEEDLE COLOUR', dial: 'DIAL COLOUR', stn: 'LOCAL STATIONS COLOUR', dx: 'DX STATIONS COLOUR', bar: 'BAND BARS COLOUR',
  ps: 'STATION NAME COLOUR', np: 'NOW PLAYING COLOUR', rt: 'RDS STATS COLOUR',
};
/** On a screen with no DX Log every name is just a station — the row says so (no "local" with nothing to contrast). */
export function lookLabel(row: TefLookRow, dx: boolean): string {
  return row === 'stn' && !dx ? 'STATION NAMES COLOUR' : TEF_LOOK_LABEL[row];
}

/** ★★ 12-08 the bar colouring (the web's tefBandPaint): 'pal' — a palette LUT (256 × RGBA) by the bar's height from a
 *  quarter up; 'snr' — by its height over the band's floor (10th percentile of the bars in view): red under ~10 dB,
 *  amber to 25, green above 35; '' — the chosen colour. */
export function barColour(mode: TefBarMode, dbf: number, frac: number, floor: number, rgb: [number, number, number],
                          lut: Uint8Array | null): [number, number, number] {
  if (mode === 'pal' && lut && lut.length >= 1024) {
    const i = Math.round(64 + Math.max(0, Math.min(1, frac)) * 191) * 4;
    return [lut[i], lut[i + 1], lut[i + 2]];
  }
  if (mode === 'snr') {
    const t = Math.max(0, Math.min(1, (dbf - floor - 5) / 30));
    return t < 0.5 ? [230, Math.round(60 + 340 * t), 40] : [Math.round(230 - 380 * (t - 0.5)), 230, Math.round(40 + 40 * (t - 0.5))];
  }
  return rgb;
}
/** The 10th-percentile floor of the bars in view (the SNR mode's reference). */
export function barFloor(dbfs: number[]): number {
  if (!dbfs.length) return 0;
  const s = [...dbfs].sort((a, b) => a - b);
  return s[Math.floor(s.length * 0.1)];
}
