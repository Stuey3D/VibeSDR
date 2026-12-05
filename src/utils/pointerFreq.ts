/**
 * pointerFreq — the FREQUENCY AT POINTER label (Kiko, 2026-10-16; the bookmark under it, GitHub #60), the parts both
 * clients share: what the label SAYS and where it SITS. The web (main.ts initPointerFreq) has had it since 10-16; the app
 * gets it in b101 (audit 12-05) for a mouse or trackpad on an iPad, a Mac or an Android device.
 * ★ MOUSE ONLY: a touch has no hover — a label would appear on the press and stay stuck where the finger lifted.
 * ★ The label reads what a click there would tune to (each client passes its own click arithmetic), so they never disagree.
 * Pure: no DOM, no React Native.
 */

/** Remembered under this key in both clients (web prefs, app AsyncStorage `lsv_ptrFreq`). Default ON. */
export const PTR_FREQ_PREF = 'ptrFreq';

export type FreqUnit = 'hz' | 'khz' | 'mhz';

/** The frequency card's own plain reading: "6185.500" kHz; in MHz "6.185" + "50" (100 Hz and 10 Hz) — the fine digits
 *  only when they say something (never "00" beside the mouse; the caller drops them). */
export function pointerFreqParts(hz: number, unit: FreqUnit): { main: string; fine: string; unit: string } {
  if (unit === 'hz') return { main: String(hz), fine: '', unit: 'Hz' };
  if (unit === 'khz') return { main: (hz / 1e3).toFixed(3), fine: '', unit: 'kHz' };
  const main = Math.floor(hz / 1e3) / 1e3;
  const fine = Math.abs(hz) % 1000;
  return { main: main.toFixed(3), fine: String(Math.floor(fine / 10)).padStart(2, '0'), unit: 'MHz' };
}

/** The label as one line of text: "6185.500 kHz", "6.185 50 MHz" shown as main+fine. */
export function pointerFreqText(hz: number, unit: FreqUnit): { main: string; fine: string; unit: string } {
  const p = pointerFreqParts(hz, unit);
  return { ...p, fine: p.fine && p.fine !== '00' ? p.fine : '' };
}

/** Below-right of the tip, clear of the cursor; flipped to the other side near the right or bottom edge. `lw`/`lh` = the
 *  label's size (0 until measured). Whole pixels. */
export const PTR_GAP_X = 14, PTR_GAP_Y = 18;
export function pointerTagPlace(x: number, y: number, W: number, H: number, lw: number, lh: number): { x: number; y: number } {
  let nx = x + PTR_GAP_X, ny = y + PTR_GAP_Y;
  if (lw && nx + lw > W - 2) nx = Math.max(2, x - PTR_GAP_X - lw);
  if (lh && ny + lh > H - 2) ny = Math.max(2, y - 8 - lh);
  return { x: Math.round(nx), y: Math.round(ny) };
}

/** The bookmark half: "BBC World Service +2 more" — '' over no bookmark. */
export function pointerBookmarkText(name: string, more: number): string {
  return name ? `${name}${more > 0 ? ` +${more} more` : ''}` : '';
}
