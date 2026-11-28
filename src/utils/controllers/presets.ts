/**
 * ★★ BUILT-IN CONTROLLER PRESETS — DATA ONLY (beta98). Each is exactly the file a user exports and imports
 * (engine.ts ProfileFile): a new controller, or Sloper's firmware's full table, is supported by adding a JSON object
 * here (or importing one) — never by code. `match` is a case-insensitive regular expression tried against the device's
 * name (the MIDI port name; a pad's id); a known device just works with its preset, no setup.
 *
 * Target ids are the receiver's registry ids (web/client/src/controllers.ts registers them; the app the same):
 *   tune · tune:fine (step ÷ 10) · tune:coarse (× 10) · tune:x100 · zoom · audio:volume · audio:squelch · audio:mute ·
 *   noise:nr · mode · step · vfo:swap · nav:up/down/left/right/enter/back/menu · bookmark · freq:entry · ctl:shift …
 *
 * ★ Tested by scripts/test_controllers.ts (every preset passes the importer, and every target id it names is one the
 *   web page registers).
 */
import type { ProfileFile } from './engine';
import { VIBESDR_DISPLAY, MACKIE_LCD } from './output';

export interface Preset extends ProfileFile { id: string; name: string; match?: string; notes?: string }

/**
 * ★★★ SLOPER'S "SDR controller v2" (a Teensy; port name "Teensy MIDI", MIDI channel 1). From his SDR Console v3.4
 * MIDI page (Discord, 11-28): every control is a "Range 0–127" CC, and each wheel speed tier sends on its OWN CC per
 * direction — any arrival is one step that way (the 'pulse' encoding):
 *   Tune Fine ▲ CC 25 · ▼ CC 26 (step ÷ 10)   Tune ▲ CC 35 · ▼ CC 36 (step)   Tune ×10 ▲ CC 46 · ▼ CC 45 (step × 10)
 * ▶ TO FILL when his full list / firmware arrives: the rest of his knobs and buttons (SDR Console also offers Tune ×100,
 *   Audio Mute, Audio Level, Audio ▲ / ▼, Mode ▲ / ▼) — add rows below; and `output` once we know what his screen
 *   takes (the VibeSDR display protocol is offered to him: docs/controllers/VIBESDR-DISPLAY-PROTOCOL.md).
 */
const SLOPER: Preset = {
  kind: 'vibesdr-controller', v: 1, id: 'sloper-teensy', name: 'Sloper SDR controller (Teensy)', match: '^Teensy MIDI',
  notes: 'Sloper\'s DIY two-wheel controller. Wheels: fine / normal / ×10 tuning on separate up and down CCs. '
    + 'Ask him for the rest of the table (or his firmware) to fill in the knobs, buttons and the screen.',
  profile: {
    preset: 'sloper-teensy',
    bindings: [
      { src: 'cc:1:25', target: 'tune:fine', enc: 'pulse', name: 'Wheel fine ▲' },
      { src: 'cc:1:26', target: 'tune:fine', enc: 'pulse', invert: true, name: 'Wheel fine ▼' },
      { src: 'cc:1:35', target: 'tune', enc: 'pulse', name: 'Wheel ▲' },
      { src: 'cc:1:36', target: 'tune', enc: 'pulse', invert: true, name: 'Wheel ▼' },
      { src: 'cc:1:46', target: 'tune:coarse', enc: 'pulse', name: 'Wheel ×10 ▲' },
      { src: 'cc:1:45', target: 'tune:coarse', enc: 'pulse', invert: true, name: 'Wheel ×10 ▼' },
    ],
    controls: [
      { src: 'cc:1:25', src2: 'cc:1:26', type: 'updown', enc: 'pulse', name: 'Wheel (fine)' },
      { src: 'cc:1:35', src2: 'cc:1:36', type: 'updown', enc: 'pulse', name: 'Wheel' },
      { src: 'cc:1:46', src2: 'cc:1:45', type: 'updown', enc: 'pulse', name: 'Wheel (×10)' },
    ],
    output: null,
  },
};

/** Behringer X-TOUCH MINI in its standard (non-MC) mode, layer A: 8 encoders CC 1–8 (absolute by default), their
 *  push buttons notes 0–7, 16 buttons notes 8–23, the fader CC 9. Encoders set to relative in the editor? Re-learn. */
const XTOUCH_MINI: Preset = {
  kind: 'vibesdr-controller', v: 1, id: 'xtouch-mini', name: 'Behringer X-Touch Mini (standard mode, layer A)', match: 'X-TOUCH MINI',
  profile: {
    preset: 'xtouch-mini',
    bindings: [
      { src: 'cc:11:1', target: 'tune', enc: 'abs', span: 128, name: 'Knob 1' },
      { src: 'cc:11:2', target: 'zoom', enc: 'abs', span: 24, name: 'Knob 2' },
      { src: 'cc:11:3', target: 'audio:volume', enc: 'abs', name: 'Knob 3' },
      { src: 'cc:11:4', target: 'audio:squelch', enc: 'abs', name: 'Knob 4' },
      { src: 'cc:11:5', target: 'noise:nr', enc: 'abs', name: 'Knob 5' },
      { src: 'cc:11:9', target: 'audio:volume', enc: 'abs', name: 'Fader' },
      { src: 'note:11:8', target: 'mode', mode: 'prev', name: 'Button 1' },
      { src: 'note:11:9', target: 'mode', mode: 'next', name: 'Button 2' },
      { src: 'note:11:10', target: 'step', mode: 'prev', name: 'Button 3' },
      { src: 'note:11:11', target: 'step', mode: 'next', name: 'Button 4' },
      { src: 'note:11:12', target: 'audio:mute', name: 'Button 5' },
      { src: 'note:11:13', target: 'vfo:swap', name: 'Button 6' },
      { src: 'note:11:16', target: 'nav:back', name: 'Button 9' },
      { src: 'note:11:17', target: 'nav:enter', name: 'Button 10' },
    ],
  },
};

/** ★ MACKIE CONTROL / HUI-mode surfaces (X-Touch, X-Touch One, iCON, Behringer BCF in MC mode …): the protocol is a
 *  standard, so these map with no setup — the jog wheel (CC 60, sign bit) tunes, V-Pot 1 (CC 16) zooms, fader 1
 *  (pitch bend ch 1) is the volume, fader 2 the squelch, and the transport and channel keys do the obvious. The screen
 *  shows the frequency and the station. */
const MACKIE: Preset = {
  kind: 'vibesdr-controller', v: 1, id: 'mackie', name: 'Mackie Control surface', match: 'mackie|\\bMCU\\b|X-Touch(?! MINI)|iCON|Platform M|HUI',
  profile: {
    preset: 'mackie',
    bindings: [
      { src: 'cc:1:60', target: 'tune', enc: 'signbit', name: 'Jog wheel' },
      { src: 'cc:1:16', target: 'zoom', enc: 'signbit', name: 'V-Pot 1' },
      { src: 'cc:1:17', target: 'audio:volume', enc: 'signbit', name: 'V-Pot 2' },
      { src: 'cc:1:18', target: 'noise:nr', enc: 'signbit', name: 'V-Pot 3' },
      { src: 'pb:1', target: 'audio:volume', name: 'Fader 1' },
      { src: 'pb:2', target: 'audio:squelch', name: 'Fader 2' },
      { src: 'pb:3', target: 'noise:nr', name: 'Fader 3' },
      { src: 'note:1:16', target: 'audio:mute', name: 'Mute 1' },
      { src: 'note:1:91', target: 'mode', mode: 'prev', name: 'Rewind' },
      { src: 'note:1:92', target: 'mode', mode: 'next', name: 'Fast forward' },
      { src: 'note:1:46', target: 'step', mode: 'prev', name: 'Bank ◀' },
      { src: 'note:1:47', target: 'step', mode: 'next', name: 'Bank ▶' },
      { src: 'note:1:96', target: 'nav:up', name: 'Cursor ▲' },
      { src: 'note:1:97', target: 'nav:down', name: 'Cursor ▼' },
      { src: 'note:1:98', target: 'nav:left', name: 'Cursor ◀' },
      { src: 'note:1:99', target: 'nav:right', name: 'Cursor ▶' },
      { src: 'note:1:100', target: 'zoom', mode: 'up', name: 'Zoom' },
      { src: 'note:1:70', target: 'ctl:shift', name: 'Shift' },
    ],
    output: MACKIE_LCD,
    outputOn: true,
  },
};

/** Akai LPD8 / MPD (program 1): pads notes 36–43 on ch 10, knobs CC 1–8 absolute. */
const AKAI_PADS: Preset = {
  kind: 'vibesdr-controller', v: 1, id: 'akai-pads', name: 'Akai LPD8 / MPD (program 1)', match: 'LPD8|MPD\\d',
  profile: {
    preset: 'akai-pads',
    bindings: [
      { src: 'cc:1:1', target: 'audio:volume', enc: 'abs', name: 'Knob 1' },
      { src: 'cc:1:2', target: 'audio:squelch', enc: 'abs', name: 'Knob 2' },
      { src: 'cc:1:3', target: 'noise:nr', enc: 'abs', name: 'Knob 3' },
      { src: 'cc:1:4', target: 'tune', enc: 'abs', span: 128, name: 'Knob 4' },
      { src: 'note:10:36', target: 'mode', mode: 'prev', name: 'Pad 1' },
      { src: 'note:10:37', target: 'mode', mode: 'next', name: 'Pad 2' },
      { src: 'note:10:38', target: 'audio:mute', name: 'Pad 3' },
      { src: 'note:10:39', target: 'vfo:swap', name: 'Pad 4' },
      { src: 'note:10:40', target: 'tune', mode: 'down', name: 'Pad 5' },
      { src: 'note:10:41', target: 'tune', mode: 'up', name: 'Pad 6' },
      { src: 'note:10:42', target: 'zoom', mode: 'down', name: 'Pad 7' },
      { src: 'note:10:43', target: 'zoom', mode: 'up', name: 'Pad 8' },
    ],
  },
};

/** A generic DJ controller's jog wheels: the commonest layout (two's complement on CC 0x21 / 0x22 per deck). Not
 *  matched automatically — offered in the list. */
const DJ_JOGS: Preset = {
  kind: 'vibesdr-controller', v: 1, id: 'dj-jogs', name: 'Generic DJ controller (two jog wheels)',
  profile: {
    preset: 'dj-jogs',
    bindings: [
      { src: 'cc:1:33', target: 'tune', enc: 'twos', name: 'Left jog' },
      { src: 'cc:2:33', target: 'zoom', enc: 'twos', name: 'Right jog' },
      { src: 'cc:1:34', target: 'tune', enc: 'twos', name: 'Left jog (touch)' },
      { src: 'cc:2:34', target: 'zoom', enc: 'twos', name: 'Right jog (touch)' },
    ],
  },
};

/** A DIY screen with the VibeSDR display protocol and nothing else learnt yet. */
const DIY_DISPLAY: Preset = {
  kind: 'vibesdr-controller', v: 1, id: 'diy-display', name: 'DIY controller with a VibeSDR display',
  profile: { preset: 'diy-display', bindings: [], output: VIBESDR_DISPLAY, outputOn: true },
};

export const PRESETS: Preset[] = [SLOPER, MACKIE, XTOUCH_MINI, AKAI_PADS, DJ_JOGS, DIY_DISPLAY];

/** The preset for a device by its name, or null (a known device just works). */
export function presetFor(devName: string): Preset | null {
  for (const p of PRESETS) {
    if (!p.match) continue;
    try { if (new RegExp(p.match, 'i').test(devName)) return p; } catch { /* a bad pattern in a preset: skip it */ }
  }
  return null;
}

/** A fresh copy of a preset's profile (never the shared object). */
export function presetProfile(p: Preset) { return JSON.parse(JSON.stringify(p.profile)); }
