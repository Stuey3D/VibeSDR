/**
 * rttyTones — what RTTY is listening for, as the line pinned at the top of the RTTY text box says it (Stuart, 2026-12-03:
 * DDH47 on 147.3 kHz took 30 s to lock and the box sat blank — "a status in the box saying that its searching for tones
 * and tones found at xxxKHz and xxxKHz"). Shared by the app (DecoderClient → DecoderPanel) and the web client.
 *
 * The server's op 0x09 (VibeServer b101, vibe_decoder_host.h sendTones_), 12 bytes:
 *   0x09 | u8 phase | u16 BE low tone | u16 BE high tone | u16 BE shift (AUDIO Hz × 10) | u16 BE baud × 100 | u8 flags
 *   phase 0 searching, 1 a tone pair heard (speed not yet chosen), 2 AUTO locked, 3 MANUAL (the listener's settings,
 *   where the decoder is tuned). flags: 1 reverse, 2 one stop bit.
 * Sent on a change only. An older server never sends it: no line, the box as before.
 *
 * ★ The tones are AUDIO; the line gives them as RF from the dial and the sideband — USB: dial + audio, LSB: dial − audio.
 *   In any other mode the audio pitch has no single RF, so the tones are given in audio Hz. Higher tone first.
 */
export interface RttyTones {
  phase: 0 | 1 | 2 | 3;
  loHz: number;
  hiHz: number;
  shiftHz: number;
  baud: number;
  inverted: boolean;
  oneStop: boolean;
}

export const RTTY_TONES_OP = 0x09;

/** The 0x09 frame, checked; null = not one (too short, or a phase this client does not know). */
export function parseRttyTones(u8: Uint8Array): RttyTones | null {
  if (u8.length < 11 || u8[0] !== RTTY_TONES_OP) return null;
  const phase = u8[1];
  if (phase > 3) return null;
  const u16 = (o: number) => (u8[o] << 8) | u8[o + 1];
  const loHz = u16(2) / 10, hiHz = u16(4) / 10, shiftHz = u16(6) / 10, baud = u16(8) / 100;
  if (phase !== 0 && !(hiHz > 0 && hiHz >= loHz)) return null;
  return { phase: phase as RttyTones['phase'], loHz, hiHz, shiftHz, baud, inverted: (u8[10] & 1) !== 0, oneStop: (u8[10] & 2) !== 0 };
}

function baudWord(b: number): string {
  return Math.abs(b - 45.45) < 0.01 ? '45.45' : Number.isInteger(b) ? String(b) : String(Math.round(b * 100) / 100);
}

/** The tones, higher first: "147.343 / 147.258 kHz" in USB / LSB (dial Hz), "1343 / 1258 Hz audio" otherwise. */
function tonePair(t: RttyTones, dialHz: number, mode: string, joiner: string): string {
  const m = mode.trim().toLowerCase();
  const sign = m === 'usb' ? 1 : m === 'lsb' ? -1 : 0;
  if (!sign || !(dialHz > 0)) {
    return `${Math.round(t.hiHz)}${joiner}${Math.round(t.loHz)} Hz audio`;
  }
  const rf = [dialHz + sign * t.loHz, dialHz + sign * t.hiHz].sort((a, b) => b - a);
  const k = (hz: number) => (hz / 1000).toFixed(3);
  return `${k(rf[0])}${joiner}${k(rf[1])} kHz`;
}

/** The line itself. `dialHz` is the dial the tones were measured against (when the frame arrived). */
export function rttyTonesLabel(t: RttyTones, dialHz: number, mode: string): string {
  if (t.phase === 0) return 'Searching for tones…';
  if (t.phase === 1) return `Tones found at ${tonePair(t, dialHz, mode, ' and ')} · checking speed…`;
  return `Tones ${tonePair(t, dialHz, mode, ' / ')} · ${Math.round(t.shiftHz)} Hz shift · ${baudWord(t.baud)} Bd`;
}
