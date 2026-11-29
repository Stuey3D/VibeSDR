/* ★★★ beta97 TUNING INSIDE A SATELLITE PASS — one set of rules for the web page (main.ts) and the app (SDRScreen).
 *
 *  Stuart, beta96, RS-44's transponder in SATELLITE with AUTO DOPPLER on: "can't manually move the VFO in a linear
 *  transponder window; I wanted to see if a signal was RTTY or something." The Doppler lock was never the wall — the
 *  server's Engine::nudge (vibe_sat_engine.h) already re-bases the lock on any tune inside the passband. Three things in
 *  front of it were:
 *
 *   1. THE STEP. It was still 100 kHz from WFM, so every waterfall tap snapped to a 100 kHz grid point — past the
 *      signal, usually out of the 60 kHz passband, and that ENDED the lock. SatStepKeeper: the satellite view sets a
 *      500 Hz step for every satellite (Stuart: "may as well switch ALL satellites to 500 Hz"), puts the listener's own
 *      step back on the way out, and leaves a step they choose meanwhile alone for the rest of that visit.
 *   2. THE FRAME. While the lock is live the DIAL is the satellite-frame frequency (the server's nominal) and the channel
 *      sits at dial + the lock's shift; the waterfall is the real received spectrum (the marker is drawn at dial + shift).
 *      A tap sent the frequency under the finger as the DIAL, so the channel landed a whole Doppler shift away (up to
 *      ±10 kHz at 70 cm) from the signal tapped. satClickDialHz takes the shift off first.
 *   3. THE EDGE. A tap inside the passband never snaps out of it (the snap is clamped to the passband) — a tap outside
 *      it is the listener's own choice and goes where they asked (the server ends the lock: a tune outside the passband).
 *  (The server's half — a demodulator change KEEPS the lock — is in local_sdr_shim.cpp.) */
import { snapToStep } from '../utils/airband';

/** The step the satellite view tunes in (Hz). */
export const SAT_STEP_HZ = 500;

/** The listener's own step, held while the satellite view has the radio. Pure: the caller applies what it returns. */
export class SatStepKeeper {
  private saved: number | null = null;
  /** In the satellite view (or it is in already). Returns the step to set now, or null to leave the step alone. */
  enter(curStep: number): number | null {
    if (this.saved != null) return null;          // ★ already in: a step chosen since then stands
    this.saved = curStep;
    return curStep === SAT_STEP_HZ ? null : SAT_STEP_HZ;
  }
  /** Out of the satellite view. Returns the listener's own step to put back, or null when there is nothing to do. */
  leave(curStep: number): number | null {
    const s = this.saved;
    this.saved = null;
    return s != null && s > 0 && s !== curStep ? s : null;
  }
  /** The step before the satellite view took over, while it has the radio; null outside it. */
  get held(): number | null { return this.saved; }
}

export interface SatPassband { lo: number; hi: number }

/** The picked downlink's passband in the satellite frame (a linear transponder: hz…hiHz), else null. */
export function satPassbandOf(tx: { hz: number; hiHz?: number } | null | undefined): SatPassband | null {
  return tx && tx.hiHz != null && tx.hiHz > tx.hz ? { lo: tx.hz, hi: tx.hiHz } : null;
}

/**
 * Where a tap on the waterfall at `rawRfHz` puts the DIAL.
 *  `markerShiftHz` — the lock's shift less the finder's follow (satMarkerShiftHz: the marker is drawn at dial + this);
 *  0 with no live lock, and the answer is the ordinary snapped tap.
 *  `snap` — the listener's SNAP WATERFALL TUNING TO STEP switch.
 *  `passband` — the picked transponder's (satPassbandOf), or null.
 */
export function satClickDialHz(rawRfHz: number, markerShiftHz: number, step: number, snap: boolean,
                               passband: SatPassband | null = null): number {
  const raw = rawRfHz - (Number.isFinite(markerShiftHz) ? markerShiftHz : 0);
  let hz = snap ? snapToStep(raw, step) : Math.round(raw);
  if (passband && raw >= passband.lo && raw <= passband.hi)
    hz = Math.max(Math.ceil(passband.lo), Math.min(Math.floor(passband.hi), hz));   // ★ a tap inside never snaps out
  return hz;
}

/* ★★★ beta97 THE DIAL BESIDE THE SATELLITE BOX, NOT UNDER IT (Stuart, desktop, JO-97 on the XCover: the SATELLITE card
 *  covers the left ~half of the waterfall and the dial line and the passband sat under or at its edge). On a wide layout,
 *  while the box is open (not minimised), the view is centred so the channel's line sits in the MIDDLE OF THE UNCOVERED
 *  AREA to the box's right, and kept there as the Doppler moves the channel (the spectrum scrolls under it). Phone /
 *  narrow layouts (the box covers differently there) and a minimised box: the ordinary centring. */
export const SAT_ANCHOR_MIN_VIEW_PX = 900;     ///< narrower than this = a phone / narrow layout: leave the view alone
export const SAT_ANCHOR_MAX_COVER = 0.7;       ///< a box covering more than this share of the view: nothing sensible to do
export const SAT_ANCHOR_TOL_PX = 8;            ///< the line may wander this far before the view is moved again
/** The x (px from the view's left) the line belongs at: the middle of what the box leaves uncovered — null = no anchor. */
export function satAnchorX(viewW: number, coverRightPx: number): number | null {
  if (!(viewW >= SAT_ANCHOR_MIN_VIEW_PX) || !(coverRightPx > 0) || coverRightPx > viewW * SAT_ANCHOR_MAX_COVER) return null;
  return (coverRightPx + viewW) / 2;
}
/** The view centre (Hz) that puts `lineHz` at x = `anchorX` in a view `spanHz` wide and `viewW` px across. */
export function satAnchorCentreHz(lineHz: number, spanHz: number, viewW: number, anchorX: number): number {
  return Math.round(lineHz - (anchorX - viewW / 2) * (spanHz / viewW));
}
/** Whether the view must move: the line is more than SAT_ANCHOR_TOL_PX from where it belongs. */
export function satAnchorStale(curCentreHz: number, wantCentreHz: number, spanHz: number, viewW: number): boolean {
  return spanHz > 0 && viewW > 0 && Math.abs(curCentreHz - wantCentreHz) * (viewW / spanHz) > SAT_ANCHOR_TOL_PX;
}

/* ★★★ b100 THE VIEW AND THE LINE AGREE — THE LISTENER'S LOCKED / FREE WINS (Stuart 11-29, XCover JO-97 U/v, AUTO DOPPLER,
 *  stepping the dial: "the off centre vfo is fighting the centred vfo setting in satellite mode"). Every step the view
 *  went TWICE, in opposite directions: the step's follow (LOCKED: the view centred on the DIAL) put the line in the middle
 *  of the view, under the box, and a second later the anchor above pulled it back beside the box — the waterfall slid one
 *  way and then the other on every press. Now there is one place the view belongs and both ask the same question:
 *   • LOCKED (the view follows the dial — "centred"): the follow point is the LINE (dial + the lock's shift, the channel
 *     you hear), at the anchor beside the box (satAnchorX) or the view's middle when there is no anchor. A step's own
 *     follow goes straight there (satFollowCentreHz — the clients' tune() asks it), so nothing is left to correct, and the
 *     Doppler carrying the line on moves the view after it in small eased steps (SAT_ANCHOR_TOL_PX).
 *   • FREE (off-centre): the view stays put. A step or the Doppler moves the LINE, not the view, until the line nears an
 *     edge of the area it can be seen in (the box's right edge on a wide layout, else the view's left; the view's right);
 *     then the view rides it at that edge. A line hidden altogether (behind the box, off the view) is put back at the
 *     anchor once. Nothing ever recentres a FREE view on its own.
 *  PURE — scripts/test_sat_tune.ts; web main.ts satViewAnchor + spectrum.ts tune(), app SDRScreen + VibeServerWsClient. */
export const SAT_EDGE_FRAC = 0.08;   ///< FREE: the share of the visible area at each side where the line starts to ride the edge
export const SAT_EDGE_MIN_PX = 24;   ///< …and never less than this
/** LOCKED's view centre: `lineHz` at `anchorX` (null = the view's middle). */
export function satFollowCentreHz(lineHz: number, spanHz: number, viewW: number, anchorX: number | null): number {
  if (!(spanHz > 0) || !(viewW > 0)) return Math.round(lineHz);
  return satAnchorCentreHz(lineHz, spanHz, viewW, anchorX ?? viewW / 2);
}
export interface SatViewIn {
  /** The listener's LOCKED (the view follows the dial); false = FREE. */
  locked: boolean;
  /** Where the channel's line is drawn: the dial + the lock's shift (satMarkerShiftHz). */
  lineHz: number;
  /** The view's centre and span now (Hz), and its width (px). */
  centreHz: number; spanHz: number; viewW: number;
  /** satAnchorX — the line's place beside the box; null = none (narrow layout, box minimised or shut). */
  anchorX: number | null;
  /** The box's right edge over the view (px from its left) while it covers it; 0 = nothing covers it. */
  coverRightPx?: number;
}
/** The view centre (Hz) to move to now, or null: leave the view where it is. */
export function satViewMove(i: SatViewIn): number | null {
  const { lineHz, centreHz, spanHz, viewW } = i;
  if (!(spanHz > 0) || !(viewW > 0) || !(lineHz > 0) || !Number.isFinite(centreHz)) return null;
  if (i.locked) {
    const want = satFollowCentreHz(lineHz, spanHz, viewW, i.anchorX);
    return satAnchorStale(centreHz, want, spanHz, viewW) ? want : null;
  }
  const x = (lineHz - centreHz) * (viewW / spanHz) + viewW / 2;
  const left = i.anchorX != null ? Math.max(0, Math.min(viewW, i.coverRightPx ?? 0)) : 0;
  if (x < left || x > viewW) return satFollowCentreHz(lineHz, spanHz, viewW, i.anchorX);   // ★ out of sight: back once
  const margin = Math.max(SAT_EDGE_MIN_PX, (viewW - left) * SAT_EDGE_FRAC);
  let atX: number | null = null;
  if (x < left + margin) atX = left + margin;
  else if (x > viewW - margin) atX = viewW - margin;
  if (atX == null) return null;                                // ★ FREE: the line moves, the view does not
  const want = satAnchorCentreHz(lineHz, spanHz, viewW, atX);
  return satAnchorStale(centreHz, want, spanHz, viewW) ? want : null;   // ride the edge in steps, never a twitch
}

/* ★★★ beta97 SPOTS VIA A SATELLITE (vibe_decoder_host.h setSatVia): a digital spot decoded on a channel with a live Doppler
 *  lock carries "via" (the bird's catalogue id, "JO-97") and "norad". The band column shows the BIRD instead of the
 *  downlink's band ("2m" would claim a terrestrial reception), and the detail line says "via JO-97". The server holds these
 *  spots back from PSK Reporter. */
/** The bird a spot was heard through, off the wire: printable, short, '' = none (an ordinary spot or an older server). */
export function parseSpotVia(v: unknown): string {
  return typeof v === 'string' ? v.replace(/[^0-9A-Za-z ()/+-]/g, '').trim().slice(0, 24) : '';
}
/** "via JO-97", or '' for an ordinary spot. */
export function spotViaText(via: string | undefined | null): string {
  return via ? `via ${via}` : '';
}
/** What a spot row's band column shows: the bird for a spot via a satellite, else the band. */
export function spotBandCell(band: string, via: string | undefined | null): string {
  return via ? via : band;
}

