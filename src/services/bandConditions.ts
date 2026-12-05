/**
 * bandConditions — a VibeServer's /vibeserver/conditions, cached for the band-crossing announcement.
 *
 * ★★ Held, not fetched on the crossing: a band change should say something IMMEDIATELY, and a fetch would either
 *    delay the announcement or arrive after it had gone (the web's reasoning, main.ts refreshBandConditions).
 * ★★★ NEVER MORE OFTEN THAN THE WEB (Cloudflare Workers are paid per request): one read per server per
 *     BAND_CONDITIONS_REFRESH_MS at most, and only when something asks — connecting, or a crossing. No timer.
 * ★ A server change drops the previous server's figures at once, so one receiver's conditions never show on another.
 */
import { parseBandConditions, BAND_CONDITIONS_REFRESH_MS, type BandConditions } from '../utils/bandCrossing';
import { withReadAuth } from './vibeAuth';

let cache: BandConditions | null = null;
let cacheBase = '';
let cacheAt = 0;

export function refreshVibeConditions(base: string, readAuth = ''): void {
  const b = base.replace(/\/+$/, '');
  if (!b) return;
  if (b === cacheBase && Date.now() - cacheAt <= BAND_CONDITIONS_REFRESH_MS) return;
  if (b !== cacheBase) cache = null;
  cacheBase = b;
  cacheAt = Date.now();          // debounce concurrent refreshes; a failure also waits the full period
  const ctrl = new AbortController();
  const t = setTimeout(() => ctrl.abort(), 8000);
  fetch(withReadAuth(`${b}/vibeserver/conditions`, readAuth), { signal: ctrl.signal })
    .then(r => (r.ok ? r.json() : null))
    .then(j => {
      const c = parseBandConditions(j);
      if (c && cacheBase === b) cache = c;      // a stale reading beats none; a failure keeps the last one
    })
    .catch(() => {})
    .finally(() => clearTimeout(t));
}

/** The cached reading for this server (refreshing it when due), or null when there is none yet. */
export function getVibeConditions(base: string, readAuth = ''): BandConditions | null {
  refreshVibeConditions(base, readAuth);
  return cacheBase === base.replace(/\/+$/, '') ? cache : null;
}
