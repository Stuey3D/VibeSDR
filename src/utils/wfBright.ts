/**
 * ★★★ WATERFALL BRIGHTNESS: THE OLD +5 IS THE NEW 0 (Stuart, 2026-12-02, after 8 palettes on the RX888 at 0 vs +5:
 *     "+5 is the sweet spot: being able to see the grain on the noise floor allows the faintest signals to be seen
 *     easier; the clipping risk is minimal as the auto contrast keeps it in check").
 *
 * ★ THE STORED VALUE KEEPS ITS MEANING — `wfBrightness` is still the dB offset the processors add (signalProcessor.ts,
 *   spectrum_processor.cpp, handheld wf_signal.cpp; none of them changed, and the waterfall auto-range is untouched).
 *   Only the DEFAULT moved (0 → WF_BRIGHT_BASE) and what the slider SAYS: the label reads stored − WF_BRIGHT_BASE, so
 *   the default reads 0 and the slider still reads −20…+20 (stored −15…+25). Portable settings (web portable.ts,
 *   directory store.html), settings files and older clients therefore all agree on what a number means.
 *
 * ★★ THE ONE-TIME MIGRATION (wfBrightV = 2, written beside the value wherever it is kept): a stored value of exactly 0
 *    with no marker is the OLD untouched default → WF_BRIGHT_BASE. Any other value was the listener's own choice and is
 *    left alone (their waterfall looks exactly as before; the label just reads 5 lower). No value → the new default.
 *    The marker travels WITH the value (a VIEW_KEY on the web, inside the app's display-prefs blob), so a view written
 *    by an older client — which never writes the marker — is read the old way, and one written here is never migrated
 *    twice (a listener who picks −5 here, stored 0, keeps it).
 *    Mirrors: handheld-ui/src/settings.h (load), android/.../vibedsp/spectrum_processor.h (WF_BRIGHT_BASE),
 *    handheld-ui/src/wf/wf_signal.h, spike/WristSDR/WristSDR/SignalProcessor.swift.
 */
export const WF_BRIGHT_BASE = 5;
/** The marker's key and its current version. */
export const WF_BRIGHT_V_KEY = 'wfBrightV';
export const WF_BRIGHT_V = 2;

/** What a brightness slider SHOWS for a stored value (the default reads 0). */
export function wfBrightShown(stored: number): number { return stored - WF_BRIGHT_BASE; }
/** The stored value for what a slider shows. */
export function wfBrightStored(shown: number): number { return shown + WF_BRIGHT_BASE; }
/** The slider's label: "+3", "0", "−4" style signs as the callers already drew them ("+3" / "-4"). */
export function wfBrightLabel(stored: number): string { const s = wfBrightShown(stored); return (s > 0 ? '+' : '') + s; }

/** ★★ Migrate ONE settings object in place (the app's display-prefs blob, the web page's prefs, a master view, a
 *  settings file's view). Returns true if it changed anything (the caller decides whether to write it back).
 *  Runs once per object: the marker is set whatever the value, so a later stored 0 is the listener's choice. */
export function migrateWfBright(o: Record<string, unknown>): boolean {
  if (o[WF_BRIGHT_V_KEY] === WF_BRIGHT_V) return false;
  if (o.wfBrightness === 0) o.wfBrightness = WF_BRIGHT_BASE;
  o[WF_BRIGHT_V_KEY] = WF_BRIGHT_V;
  return true;
}
/** Like migrateWfBright, but for a view that is only READ here (another client's portable master view): the value is
 *  corrected, the marker is left as found (a copy is returned; the input is not touched). */
export function readWfBrightView<T extends Record<string, unknown>>(o: T): T {
  if (o[WF_BRIGHT_V_KEY] === WF_BRIGHT_V || o.wfBrightness !== 0) return o;
  return { ...o, wfBrightness: WF_BRIGHT_BASE };
}
