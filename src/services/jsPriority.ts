/**
 * jsPriority.ts — ★★ 12-18 JS AND ITS GARBAGE COLLECTOR OFF THE S-CORES WHILE NOBODY IS TOUCHING THE APP.
 *
 * Stuart 12-17/18 (M5 Pro, SDR screen, 7038): "less than 30% total CPU use at 0.61w on the SDR screen but all on the super
 * cores whilst the P cores sleep". Measured: JS 0.69 s + the collector ("hades") 0.39 s of every 10 s. React Native runs
 * the JS thread at USER_INTERACTIVE, and macOS sends that class to the fastest cores however little work it carries.
 *
 * The rule: IDLE_MS after the last touch / key / pad press the JS thread drops to UTILITY (the other cores); the next input
 * (utils/inputSource — every touch, key and pad report passes it) puts it straight back to USER_INTERACTIVE, so a gesture,
 * a tune, a menu runs at full class. The collector's thread is set to UTILITY for good at start — it marks memory in the
 * background and nothing waits on it frame by frame. The audio, the spectrum and the drawing are native threads of their
 * own and are untouched.
 * Apple only (spectrum_jsi.cpp __vibeQos); a no-op elsewhere. vibesdr://dev/qos?auto=0|1 switches it for an A/B, and
 * writes Documents/qos.json (what the collector call did, read back).
 */
import { inputSource } from '../utils/inputSource';

const IDLE_MS = 2500;
type Q = (w: string, k: string) => unknown;
const qos = (): Q | undefined => (globalThis as unknown as { __vibeQos?: Q }).__vibeQos;

let enabled = true, low = false, started = false;
let timer: ReturnType<typeof setTimeout> | null = null;
export const jsPriorityState = { gc: '', lows: 0, highs: 0 };

function goLow() {
  timer = null;
  if (!enabled || low) return;
  try { qos()?.('js', 'ut'); low = true; jsPriorityState.lows++; } catch { /* */ }
}
/** An input arrived: full class now, and the idle clock restarts. */
export function jsActive() {
  if (!started) return;
  if (low) { try { qos()?.('js', 'ui'); } catch { /* */ } low = false; jsPriorityState.highs++; }
  if (timer) clearTimeout(timer);
  timer = enabled ? setTimeout(goLow, IDLE_MS) : null;
}
export function startJsPriority() {
  if (started || !qos()) return;
  started = true;
  try { jsPriorityState.gc = String(qos()!('gc', 'ut')); } catch (e) { jsPriorityState.gc = 'threw ' + String(e); }
  inputSource.activity = jsActive;
  jsActive();
}
export function setJsPriorityEnabled(on: boolean) {
  enabled = on;
  if (!started) return;
  if (on) { try { jsPriorityState.gc = String(qos()!('gc', 'ut')); } catch { /* */ } jsActive(); return; }
  if (timer) { clearTimeout(timer); timer = null; }
  try { qos()?.('js', 'ui'); jsPriorityState.gc = String(qos()!('gc', 'ui')); } catch { /* */ }
  low = false;
}
