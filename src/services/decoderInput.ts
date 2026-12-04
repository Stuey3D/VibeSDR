/**
 * ★★★ b101-iq-decoders2 WHERE A DECODER RUNS, AND ON WHAT (docs/v12/IQ-DECODERS.md; Stuart 12-02).
 *
 * THE RULE: on a VibeServer the only processing the app does itself is on-device transcription / translation. Every
 * decoder runs on the server — and on an updated VibeServer it reads the radio's IQ (the decoder tap), not the
 * listener's audio, so the listener's AUTO bandwidth, AGC, (Adaptive) NR, notch and squelch are theirs alone.
 *
 *   server type                      path            what decodes
 *   VibeServer, advertises decoderInput   'server-iq'     the server, on the decoder tap (this decoder on this dial mode)
 *   VibeServer, advertises it, but this decoder / dial mode is not served (an FM dial for an SSB data mode)
 *                                         'server-audio'  the server, on the listener's audio before NR / notch / squelch
 *   VibeServer too old to advertise it    'server-audio'  the server, on the listener's audio (the behaviour up to b101)
 *   the phone's own radio, rtl_tcp, SpyServer — the app's in-process VibeServer engine: as a VibeServer
 *   UberSDR, OpenWebRX                    'server-own'    the server's OWN decoders — the app is only a view (unchanged)
 *   KiwiSDR / Web-888                     'device-audio'  the app's on-device decoders on the Kiwi's audio (Kiwi's own
 *                                                         decoders could not be made to work with us)
 *   FM-DX                                 'none'          no decoders
 *
 * No user setting: the server's capability decides. The capability is versioned (`v`); an unknown future version with the
 * same fields is read the same way.
 */
import type { BackendType } from './sdrTypes';

export interface DecoderInputCaps {
  v: number;
  /** Server extension names that read IQ on a mode they serve. */
  iq: Set<string>;
  /** Dial modes on which the tap's AUDIO decoders (WEFAX, RTTY, CW, PSK, spots …) read the tap. */
  tapModes: Set<string>;
  /** The HF data decoders (HFDL, DSC, SITOR-A, NAVTEX, SELCAL): the tap on any dial mode but FM. */
  hf: Set<string>;
}

const name = (x: unknown): string | null => (typeof x === 'string' && /^[a-z0-9-]{1,16}$/.test(x) ? x : null);
const setOf = (a: unknown, max = 64): Set<string> => {
  const s = new Set<string>();
  if (Array.isArray(a)) for (const x of a.slice(0, max)) { const n = name(x); if (n) s.add(n); }
  return s;
};

/** hwinfo's / vibeserver.json's `decoderInput`, or null (an older server, or not a VibeServer). */
export function parseDecoderInput(j: unknown): DecoderInputCaps | null {
  const d = j && typeof j === 'object' ? (j as Record<string, unknown>).decoderInput : undefined;
  if (!d || typeof d !== 'object') return null;
  const o = d as Record<string, unknown>;
  const v = typeof o.v === 'number' && Number.isFinite(o.v) && o.v >= 1 ? Math.floor(o.v) : 0;
  if (!v) return null;
  return { v, iq: setOf(o.iq), tapModes: setOf(o.tapModes, 16), hf: setOf(o.hf, 16) };
}

/** The app's decoder name → the server's extension name (the wire's `extension_name`). */
export function serverExtOf(decoder: string, opts?: { cwSkim?: boolean; pskSkim?: boolean; rttySkim?: boolean }): string {
  if (decoder === 'rtty') return opts?.rttySkim ? 'rttyskim' : 'fsk';
  if (decoder === 'cw') return opts?.cwSkim ? 'cwskim' : 'cw';
  if (decoder === 'psk') return opts?.pskSkim ? 'pskskim' : 'psk';
  return decoder;
}

export type DecoderPath = 'server-iq' | 'server-audio' | 'server-own' | 'device-audio' | 'none';

/** Backends whose decoders are a VibeServer's — a remote one, or the app's in-process engine (local radio, rtl_tcp, SpyServer). */
export function isVibeEngine(backend: BackendType | string | undefined): boolean {
  return backend === 'vibeserver' || backend === 'rtltcp' || backend === 'spyserver';
}

/**
 * Where `ext` (a server extension name, serverExtOf) decodes on `backend` with the dial in `mode`.
 * `caps` = parseDecoderInput of that server (null = an older VibeServer, or not a VibeServer).
 */
export function decoderPath(backend: BackendType | string | undefined, caps: DecoderInputCaps | null,
                            ext: string, mode: string | undefined): DecoderPath {
  if (backend === 'kiwi' || backend === 'web888') return 'device-audio';
  if (backend === 'ubersdr' || backend === 'owrx') return 'server-own';
  if (!isVibeEngine(backend)) return 'none';
  if (!caps || !caps.iq.has(ext)) return 'server-audio';
  const md = (mode || '').toLowerCase();
  if (caps.hf.has(ext)) return md.includes('fm') ? 'server-audio' : 'server-iq';
  // ★ a decoder with an IQ slice of its own (skimmers, LRPT, ORBCOMM, VOR …) is IQ whatever the dial says
  const tapAudio = TAP_AUDIO.has(ext);
  if (!tapAudio) return 'server-iq';
  return caps.tapModes.has(md) || (md === 'cwu' || md === 'cwl' ? caps.tapModes.has('cw') : false) ? 'server-iq' : 'server-audio';
}

/** The extensions that read the tap through the server's fixed receiver (TapAudio) — SSB / CW dials only. */
const TAP_AUDIO = new Set(['fsk', 'wefax', 'sstv', 'time', 'msf', 'dcf77', 'rwm', 'wwv', 'wwvb', 'jjy', 'tdf', 'cw', 'psk', 'mfsk',
  'olivia', 'thor', 'hell', 'jtty', 'ncdxf', 'balloon', 'tones', 'ale', 'same', 'aprs', 'fctlm', 'spots']);

/** The server's own word for one attach (`audio_extension_attached.input` / `decoder_input.input`) — authoritative. */
export function parseInputWord(x: unknown): 'iq' | 'audio' | null {
  return x === 'iq' || x === 'audio' ? x : null;
}

/** One line for the protocol log (no UI: the decoder box looks and behaves the same either way). */
export function describePath(p: DecoderPath): string {
  switch (p) {
    case 'server-iq': return 'decoded by the server on the radio’s IQ (not the listener’s audio)';
    case 'server-audio': return 'decoded by the server on the listener’s audio (before NR, notch and squelch)';
    case 'server-own': return 'decoded by the server’s own decoders (the app is a view)';
    case 'device-audio': return 'decoded on this device from the receiver’s audio';
    default: return 'no decoders on this receiver';
  }
}

/** ★★★ b101 THE CLEAN-UP STATUS (`{"type":"decoder_note","on":true,"active":true,"note":"radar 40 Hz −16 dB"}`) — the
 *  server's own stages on the decoder's copy of the IQ (the OTH-radar canceller, vibe_periodic_cancel.h). on = this decoder
 *  has them (the strip under a WEFAX picture shows); active = one is taking something off now; note = what, or
 *  "radar detected — locking…" while it confirms. An older server never sends it (no strip); an older client ignores it. */
export interface CleanupStatus { on: boolean; active: boolean; note: string }
export function parseCleanup(m: unknown): CleanupStatus | null {
  if (!m || typeof m !== 'object') return null;
  const o = m as Record<string, unknown>;
  // eslint-disable-next-line no-control-regex
  const note = typeof o.note === 'string' ? o.note.replace(/[\u0000-\u001f\u007f]/g, ' ').trim().slice(0, 80) : '';
  return { on: o.on !== false, active: o.active === true, note };
}
/** The strip's words (Stuart 12-04, exactly these on web and app): "Auto Interference Removal Active · radar 40 Hz −16 dB",
 *  "Auto Interference Removal Standing By" (· "radar detected — locking…" while it confirms); "" = no strip. */
export function cleanupStripText(c: CleanupStatus | null): string {
  if (!c || !c.on) return '';
  if (c.active) return 'Auto Interference Removal Active' + (c.note ? ` · ${c.note}` : '');
  return 'Auto Interference Removal Standing By' + (c.note ? ` · ${c.note}` : '');
}
