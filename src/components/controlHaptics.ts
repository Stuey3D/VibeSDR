/**
 * The ONE controls-haptics switch (menu ✦ HAPTICS) — read by the drums' ratchet, the tuner keys and
 * every dome key (faceplates §5: "Gate every key haptic on the existing controls-haptics setting").
 *
 * ★ Its own module, not DrumWheel's: DomeKey needs it, and DrumWheel now draws its well face with
 *   DomeKey's shared texture (§6.1) — the switch living in DrumWheel made that an import cycle.
 *   DrumWheel re-exports both functions, so existing callers are unchanged.
 * Module-level so SDRScreen can flip it without threading a prop through ControlsBar's layouts
 * into every drum and key.
 */
let _hapticsOn = true;
export function setDrumHaptics(on: boolean) { _hapticsOn = on; }
/** Same switch, read by every control that shares the setting. */
export function getControlHaptics() { return _hapticsOn; }
/** ★★ 12-11 the FINE THUMP (components/fineIndicator) owns the Taptic Engine for THUMP_QUIET_MS: the drum's own ticks
 *  (DrumWheel detentTick / fineTick) hold off meanwhile, so a Light tick fired a few ms later can never mask it. */
export const THUMP_QUIET_MS = 120;
let _thumpAt = -1e9;
export function noteThump() { _thumpAt = Date.now(); }
export function thumpQuiet(): boolean { return Date.now() - _thumpAt < THUMP_QUIET_MS; }
