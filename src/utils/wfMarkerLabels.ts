/**
 * wfMarkerLabels — the words on the waterfall's two needles, ONE copy for the web canvas (web/client/src/waterfall.ts)
 * and the app (WaterfallView.tsx). ★ Web waterfall = app waterfall (Stuart 12-02): the app said "LISTEN: 648k" where the
 * web said "LISTEN 0.648M" (b101 audit 12-05). Always MHz to three places, no colon.
 */
export function wfMhz(hz: number): string { return `${(hz / 1e6).toFixed(3)}M`; }
export function listenLabel(hz: number): string { return `LISTEN ${wfMhz(hz)}`; }
export function rfCentreLabel(hz: number, note = ''): string { return `RF CENTRE ${wfMhz(hz)}${note}`; }
