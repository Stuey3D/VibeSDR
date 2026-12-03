/**
 * rttySpec — the full manual RTTY specification (Stuart, 2026-10-04: "add controls for the entire RTTY specification.
 * Keep the presets and the auto detect as they are but add the full stack of controls"). One table for the app's two
 * menus and the web client, and ONE rule for what goes to the server (`rttyFraming`).
 *
 * ★ Rows appear only where they mean something (AGENTS.md: no dead controls): data bits and parity are ASCII's; unshift
 *   on space is ITA2's; 1.5 stop bits is the 5-bit Baudot case only; SITOR-B (CCIR476) has its own fixed 4-of-7 framing.
 *   There is no AFC or centre row: the decoder follows its tones itself — AUTO finds them, and ★★ b101 manual finds the
 *   pair its own shift describes (decoders/rtty_auto.h RttyCentre; the clients still send center_frequency 1000).
 */
/** ★★ THE WEATHER PRESET — DWD's RTTY (Deutscher Wetterdienst, Pinneberg: DDH47 147.3, DDK2 4583, DDH7 7646, DDK9
 *  10100.8, DDH9 11039, DDH8 14467.3 kHz): 50 Bd, 450 Hz shift, ITA2 (5N1.5), REVERSE as heard in USB 1 kHz below the
 *  carrier. The skin's RPRESETS "weather" row (the app's and the web's RTTY_PRESETS.weather are this object), the one
 *  Stuart decodes 4582 USB with (2026-08-13). One place, so the known-signal labels' DWD preset (knownSignals.ts) and the
 *  RTTY menu's WEATHER key can never disagree. */
export const RTTY_WEATHER = { shift: 450, baud: 50, encoding: 'ITA2', inverted: true } as const;

export const RTTY_SHIFTS = [85, 170, 200, 425, 450, 850] as const;
/** ★★ b101 (Stuart 12-03, decoding DDH47: "the 5 bits has no option") — the ENCODING keys say the code's length: ITA2 IS
 *  the 5-bit (Baudot–Murray) code, ASCII is 7 or 8 bits (its DATA BITS row), SITOR-B is the 7-unit 4-of-7 code. Wording
 *  only: the app's two menus and the web page (index.html #rttyEnc, its own copy, held to this by test-rtty-explain). */
export const RTTY_ENCODING_LABELS: Record<'ITA2' | 'ASCII' | 'CCIR476', string> = { ITA2: 'ITA2 5-BIT', ASCII: 'ASCII 7/8-BIT', CCIR476: 'SITOR-B' };
/** Two rows of baud keys, so nine fit a phone. */
export const RTTY_BAUD_ROWS = [[45.45, 50, 56.88, 75, 100], [110, 150, 200, 300]] as const;
export const RTTY_PARITIES = [['N', 'NONE'], ['E', 'EVEN'], ['O', 'ODD'], ['M', 'MARK'], ['S', 'SPACE']] as const;
export type RttyParity = 'N' | 'E' | 'O' | 'M' | 'S';

export interface RttySpecFields {
  encoding: string;            // 'ITA2' | 'ASCII' | 'CCIR476'
  stop?: 1 | 1.5 | 2;
  dataBits?: 7 | 8;            // ASCII
  parity?: RttyParity;         // ASCII
}

/** Stop-bit keys for this encoding (1.5 is Baudot only; none for SITOR-B). */
export function rttyStops(encoding: string): Array<1 | 1.5 | 2> {
  return encoding === 'CCIR476' ? [] : encoding === 'ASCII' ? [1, 2] : [1, 1.5, 2];
}

/** The framing the server parses (<data><parity><stop>, or SITOR-B's 4/7). Defaults: ITA2 5N1.5, ASCII 7N1. */
export function rttyFraming(s: RttySpecFields): string {
  if (s.encoding === 'CCIR476') return '4/7';
  if (s.encoding === 'ASCII') {
    const stop = s.stop === 2 ? 2 : 1;
    return `${s.dataBits === 8 ? 8 : 7}${s.parity ?? 'N'}${stop}`;
  }
  return `5N${s.stop === 1 ? '1' : s.stop === 2 ? '2' : '1.5'}`;
}
