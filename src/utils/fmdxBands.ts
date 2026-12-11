/**
 * fmdxBands.ts — MW / SW ON AN FM-DX SERVER, and when to offer them at all (GitHub discussion #80, Stuart 12-06).
 *
 * An FM-DX Webserver's TEF668x tuner does AM too: the tuner firmware (kkonradpl/FM-DX-Tuner, TEF668X.cpp
 * setFrequency) takes 144–27 000 kHz as AM and 64/65–108 MHz as FM, and switches demodulator by itself. The
 * webserver passes `T<kHz>` straight through (server/index.js) and only refuses it when the OWNER has switched on
 * a tuning limit. Its own browser client tunes there on 9 kHz (LW/MW) and 5 kHz (SW) steps (web/js/api.js tuneUp).
 *
 * ★★★ "DON'T OFFER IT TO EVERYBODY AND PROVIDE DEAD CONTROLS" (Stuart 12-06). The webserver announces NO capability
 *     field — not in /static_data, /api or the /text frame (checked against fm-dx-webserver 1.4.2, 26ca0d2,
 *     2026-11-18). What a client CAN read, safest first:
 *       1. The owner's tuning LIMIT — `bwLimit` in the fm-dx.org directory (server/fmdx_list.js), or for an unlisted
 *          server the "Limit: X MHz - Y MHz" line its own index page renders (web/index.ejs, only when the limit is
 *          on). A limit that reaches below 30 MHz says AM is allowed; one that starts above it says it is NOT — the
 *          server drops those tunes in silence, so nothing would ever work there.
 *       2. LEARNED: the server has been SEEN on a frequency below 30 MHz (someone else tuned it, or it was parked
 *          there) — remembered per server on this device, like the dial's RDS names.
 *       3. The DEVICE the server says it drives (directory `tuner`, or the index page's "Device" line): a TEF668x or
 *          a Sony XDR (SAF7730) has AM in its silicon — only when the server reports NO limit at all, so the owner
 *          has not ruled AM out.
 *     Nothing else (an SDR or Si47xx backend, an unknown or unreachable server) offers MW/SW until it is learned.
 *     ✗ NEVER PROBE by tuning: the tuner is SHARED, a test tune moves the dial for every listener.
 *
 * Pure (no imports) so scripts/test_fmdx_bands.ts runs it under plain node.
 */

export interface HzRange { lo: number; hi: number }
export type FmdxBand = 'fm' | 'mw' | 'sw';

/** Everything below this is AM on an FM-DX tuner; everything above is FM. */
export const FMDX_AM_TOP = 30_000_000;
/** Where the MW dial ends and the SW dial begins (the top of the Region 2 MW band). LW sits on the MW dial. */
export const FMDX_MW_SW_SPLIT = 1_710_000;

/** AM reach of the hardware, from the tuner firmware itself (FM-DX-Tuner: TEF668X.hpp minHfFreq/maxHfFreq,
 *  SAF7730/TEF6730.cpp's LW…11 m table). Keyed by the webserver's `device` id. */
export const FMDX_AM_HW: Readonly<Record<string, HzRange>> = {
  tef: { lo: 144_000, hi: 27_000_000 },
  xdr: { lo: 100_000, hi: 30_000_000 },
};
/** A server whose device we do not know, once it has PROVED AM: the TEF668x's reach (by far the commonest). */
export const FMDX_AM_DEFAULT: HzRange = { lo: 144_000, hi: 27_000_000 };
/** Devices whose silicon has AM — the device rule (3) above. An SDR / Si47xx backend is not assumed. */
const AM_DEVICES = new Set(['tef', 'xdr']);

/** What is known about this server. */
export interface FmdxAmEvidence {
  /** The owner's tuning limit is KNOWN (directory listing, or the index page read) — whether or not one is set. */
  limitKnown: boolean;
  /** The limit itself (null = none configured). Meaningful only with limitKnown. */
  limit: HzRange | null;
  /** The webserver's device id: 'tef' | 'xdr' | 'sdr' | 'si47xx' | '' (unknown). */
  device: string;
  /** Lowest/highest AM frequency this server has been SEEN on (stored per server), or null. */
  learned: HzRange | null;
  /** Seen on AM in THIS session — beats a limit that says otherwise (the owner has changed it since). */
  liveAm: boolean;
}

export type FmdxAmSource = 'limit' | 'learned' | 'device';
export interface FmdxAmReach { range: HzRange; source: FmdxAmSource }

/** ★★★ THE RULE. The AM range to offer on this server, or null = no MW/SW controls at all. */
export function fmdxAmReach(e: FmdxAmEvidence): FmdxAmReach | null {
  const hw = FMDX_AM_HW[e.device] ?? FMDX_AM_DEFAULT;
  const learnedReach = (): FmdxAmReach | null => {
    if (!e.learned) return null;
    const lo = Math.min(hw.lo, e.learned.lo), hi = Math.min(FMDX_AM_TOP, Math.max(hw.hi, e.learned.hi));
    return hi > lo ? { range: { lo, hi }, source: 'learned' } : null;
  };
  if (e.limitKnown && e.limit) {
    if (e.limit.lo < FMDX_AM_TOP) {
      // (1) The owner's limit reaches AM: offer exactly what it allows, within what the hardware can do.
      const lo = Math.max(e.limit.lo, Math.min(hw.lo, e.learned?.lo ?? hw.lo));
      const hi = Math.min(e.limit.hi, FMDX_AM_TOP, Math.max(hw.hi, e.learned?.hi ?? 0));
      if (hi > lo) return { range: { lo, hi }, source: 'limit' };
      return null;
    }
    // The limit starts above AM: every AM tune would be dropped. Only a sighting THIS session overrules it.
    return e.liveAm ? learnedReach() : null;
  }
  // (2) Seen there.
  const l = learnedReach();
  if (l) return l;
  // (3) The device has AM and the owner has set no limit.
  if (e.limitKnown && !e.limit && AM_DEVICES.has(e.device)) {
    return { range: { ...hw }, source: 'device' };
  }
  return null;
}

/** Widen a learned AM range by a frequency the server reported. Non-AM / nonsense → unchanged (same object). */
export function learnAm(prev: HzRange | null, hz: number): HzRange | null {
  if (!(hz > 0) || hz >= FMDX_AM_TOP) return prev;
  if (prev && hz >= prev.lo && hz <= prev.hi) return prev;
  return prev ? { lo: Math.min(prev.lo, hz), hi: Math.max(prev.hi, hz) } : { lo: hz, hi: hz };
}

/** Which dial a frequency belongs on. */
export function fmdxBandOf(hz: number): FmdxBand {
  if (hz >= FMDX_AM_TOP) return 'fm';
  return hz < FMDX_MW_SW_SPLIT ? 'mw' : 'sw';
}

/** A band's dial extent within the AM reach (FM is the caller's own), or null when the reach does not cover it. */
export function amBandRange(band: 'mw' | 'sw', am: HzRange | null): HzRange | null {
  if (!am) return null;
  const r = band === 'mw'
    ? { lo: am.lo, hi: Math.min(am.hi, FMDX_MW_SW_SPLIT) }
    : { lo: Math.max(am.lo, FMDX_MW_SW_SPLIT), hi: am.hi };
  return r.hi - r.lo >= 50_000 ? r : null;
}

/** MW channel raster for the receiver's ITU region (1/3: 9 kHz, 2 — the Americas: 10 kHz; unknown: 9). */
export function mwStepFor(region: number): number {
  return region === 2 ? 10_000 : 9_000;
}

/** The STEP button's choices on an AM band. 9 AND 10 kHz both on MW: a Region 1 DXer chasing the Americas needs 10. */
export function amSteps(band: 'mw' | 'sw'): number[] {
  return band === 'mw' ? [1_000, 9_000, 10_000] : [1_000, 5_000, 10_000];
}
/** ★★ 12-11 What the receiver can really land on, per band — the grid a fine step must sit on (fineBySpeed.tunerFineStep).
 *  The XDR tune command is `T<kHz>` (FmdxAdapter.tune, tef_xdr.h cmdTune), so AM tunes to 1 kHz. On FM the TEF668x lands
 *  on 10 kHz whatever kHz it is sent (verified 12-06 on a VibeServer TEF: T96105 stays on 96.100 — tefVibe.tefFmSteps),
 *  and FM-DX webservers are TEF668x receivers too, so FM's grid is 10 kHz on both: a 5 kHz "fine" step would tune nowhere. */
export function fmdxTuneResHz(band: FmdxBand): number {
  return band === 'fm' ? 10_000 : 1_000;
}
export function amDefaultStep(band: 'mw' | 'sw', region: number): number {
  return band === 'mw' ? mwStepFor(region) : 5_000;
}

/** Keep a frequency inside what the server can reach: the FM range, plus the AM range when there is one —
 *  snapped to the NEARER of the two when it falls in the gap between them. */
export function clampToReach(hz: number, fm: HzRange, am: HzRange | null): number {
  const inFm = Math.min(fm.hi, Math.max(fm.lo, hz));
  if (!am) return inFm;
  const inAm = Math.min(am.hi, Math.max(am.lo, hz));
  return Math.abs(inAm - hz) < Math.abs(inFm - hz) ? inAm : inFm;
}

/** The readout everywhere on the FM-DX screen: kHz on LW/MW, MHz to the kHz on SW, MHz to 3 places on FM. */
export function fmtFmdxFreq(hz: number): string {
  if (hz > 0 && hz < FMDX_MW_SW_SPLIT) return `${Math.round(hz / 1000)} kHz`;
  if (hz > 0 && hz < FMDX_AM_TOP) return `${(hz / 1e6).toFixed(3)} MHz`;
  return `${(hz / 1e6).toFixed(hz % 100_000 === 0 ? 1 : 3)} MHz`;
}

const DEVICE_LABELS: Record<string, string> = { 'tef668x': 'tef', 'sony xdr': 'xdr', 'sdr': 'sdr', 'si47xx': 'si47xx' };

/**
 * ★ What an FM-DX Webserver's OWN INDEX PAGE says about its limit and device (web/index.ejs): the "Device" block
 * (present since 57b276e, 2024-05) and, only when the owner has a limit on, "Limit: <span …>X MHz - Y MHz</span>".
 * Used only for a server the fm-dx.org directory does not list. null = not a page we recognise (an older webserver,
 * a proxy's error page): then the limit is NOT known, because a missing Limit line means nothing on a page we cannot
 * read. Recognised with no Limit line = known to have no limit.
 */
export function parseFmdxIndex(html: string): { limit: HzRange | null; device: string } | null {
  if (typeof html !== 'string' || !html) return null;
  const dev = /<span[^>]*>\s*Device\s*<\/span>\s*<br\s*\/?>\s*<span[^>]*>\s*([A-Za-z0-9 ]+?)\s*<\/span>/i.exec(html);
  if (!dev) return null;
  const device = DEVICE_LABELS[dev[1].trim().toLowerCase()] ?? '';
  const lim = /Limit:\s*<span[^>]*>\s*(\d+(?:\.\d+)?)\s*MHz\s*-\s*(\d+(?:\.\d+)?)\s*MHz/i.exec(html);
  let limit: HzRange | null = null;
  if (lim) {
    const lo = Math.round(parseFloat(lim[1]) * 1e6), hi = Math.round(parseFloat(lim[2]) * 1e6);
    if (Number.isFinite(lo) && Number.isFinite(hi) && hi > lo) limit = { lo, hi };
  }
  return { limit, device };
}
