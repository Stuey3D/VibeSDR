/**
 * viewTab.ts — ★★★ THE VIEWER MAPS OPEN IN THEIR OWN TAB (Stuart 11-30: "the air and sea viewer should be opening in a
 * separate tab not over the radio like its doing now, same with the amateur too, only the live tune the radio version opens
 * over the waterfall and stays in the main tab").
 *
 * WHY: on a plain-http LAN page (http://192.168.x.x) the browser offers no AudioWorklet or WebCodecs, so the audio's decode
 * AND its playout run on the page's MAIN thread (audio.ts canWorker). A map drawn in the same page — or in a window.open('')
 * popup, which in Safari shares its opener's process and main thread — stalls that thread while it opens and pans, and the
 * audio hiccups. A tab opened with `noopener` gets its own browsing-context group (its own process where the browser has
 * them), so the map can be as busy as it likes. It is never fed through a window reference: the AIR & SEA viewer reads the
 * server itself, and the Amateur map's live layers come over a same-origin BroadcastChannel (AMAP_CHANNEL), which works
 * across processes.
 *
 * The tab is THIS page's own URL with a marker (?view=airsea / ?view=amateur): the path is kept (a server can sit behind a
 * front door at /r/<id>/), every other query and the hash are dropped (a ?join=1 carried over would start a radio there).
 * A whole-server PIN's proof rides the FRAGMENT (never sent over the network, as the directory's own proof does), under its
 * own names so the radio page's per-radio adoption (main.ts adoptPinProofFromUrl) never takes it.
 */

export type ViewTab = 'airsea' | 'amateur';

/** The Amateur map's live channel (same origin only — the browser never delivers it to another site). */
export const AMAP_CHANNEL = 'vibesdr-amap';

/** Which viewer a page was opened as ('' = an ordinary page). */
export function viewTabOf(search: string): ViewTab | '' {
  try {
    const v = new URLSearchParams(search).get('view');
    return v === 'airsea' || v === 'amateur' ? v : '';
  } catch { return ''; }
}

/** Only the PIN pair of a read-auth query (auth.ts readSuffix may carry more). '' when there is none. */
export function pinPairOf(query: string): string {
  try {
    const q = new URLSearchParams(query);
    const n = q.get('vs_nonce'), a = q.get('vs_auth');
    return n && a ? `vs_nonce=${encodeURIComponent(n)}&vs_auth=${encodeURIComponent(a)}` : '';
  } catch { return ''; }
}

/** The new tab's URL: this page's origin and path, the marker, the viewer's own options, and the PIN proof in the fragment. */
export function viewTabUrl(loc: { origin: string; pathname: string }, view: ViewTab, extra: Record<string, string> = {},
                           readAuth = ''): string {
  const q = new URLSearchParams({ view });
  for (const [k, v] of Object.entries(extra)) if (v) q.set(k, v);
  const pp = pinPairOf(readAuth);
  let frag = '';
  if (pp) {
    const p = new URLSearchParams(pp);
    frag = `#vs_vnonce=${encodeURIComponent(p.get('vs_nonce') || '')}&vs_vauth=${encodeURIComponent(p.get('vs_auth') || '')}`;
  }
  return `${loc.origin}${loc.pathname}?${q.toString()}${frag}`;
}

/** The PIN proof a viewer tab was handed (its fragment), as a read-auth query, and the fragment without it. */
export function viewTabAuthOf(hash: string): { auth: string; rest: string } {
  try {
    const h = new URLSearchParams(hash.replace(/^#/, ''));
    const n = h.get('vs_vnonce'), a = h.get('vs_vauth');
    h.delete('vs_vnonce'); h.delete('vs_vauth');
    const auth = n && a && /^[\x21-\x7e]{1,256}$/.test(n) && /^[\x21-\x7e]{1,256}$/.test(a)
      ? `vs_nonce=${encodeURIComponent(n)}&vs_auth=${encodeURIComponent(a)}` : '';
    return { auth, rest: h.toString() };
  } catch { return { auth: '', rest: '' }; }
}
