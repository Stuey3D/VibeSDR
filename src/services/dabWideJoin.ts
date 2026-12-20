// dabWideJoin.ts — ★★★ DAB ON A WIDE RANGE OPENS ON THE WHOLE RANGE (Stuart 12-20: the B210 on an iPhone and the Moto — "the
// spectrum is zoomed in and you cannot see anything").
//
// On a listener's own VFO the first `config` is answered with OUR view (_restoreViewOnConfig). A phone new to the radio has
// none, so it asked for the old fallback, 100 Hz a bin = 0.1 MHz of a 56 MHz capture; a phone that had been there once asked
// for that same sliver again, from the remembered place. Then DAB begins and zoom is held (dabHeld), so it stayed. The server
// opens on the whole range and answers a `reset` with it in DAB too (checked on the B210, 12-20).
// ★ Only a capture several multiplexes wide: on an RTL the server owns DAB's view and ignores a reset.
// ★ Never on a shared dial: the view there is the room's.
import { dabWideView } from '../utils/dabBlockView';

export const DAB_WIDEN_RETRY_MS = 3000;
export const DAB_WIDEN_TRIES = 3;

export class DabWideJoin {
  private tries = 0;
  private lastAt = -Infinity;
  /** A DAB session ended, or its socket was replaced: the next one may ask again. */
  clear() { this.tries = 0; this.lastAt = -Infinity; }
  /** With each `dab` report: true = send `reset` now. */
  ask(now: number, captureHz: number, viewHz: number, sharedDial: boolean): boolean {
    if (sharedDial || !dabWideView(captureHz) || !(viewHz > 0)) return false;
    if (viewHz >= captureHz * 0.98) { this.clear(); return false; }
    if (this.tries >= DAB_WIDEN_TRIES || now - this.lastAt < DAB_WIDEN_RETRY_MS) return false;
    this.tries++; this.lastAt = now;
    return true;
  }
}
