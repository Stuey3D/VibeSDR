/** ★★ b101 ONE ISLAND SIZE (Stuart 12-01: "one unified control size sized for the largest element, so in this case the
 *  shared VFO text … the unified size applies to shared vfo, single user, locked range etc"). The control island used to
 *  close up around whatever it held, so a changing reading (SAM's sync figure) made it grow and shrink, and a radio with
 *  the shared-tuner banner was wider than one without. The pill's minimum width is now the banner's own longest standard
 *  wording (measured in its own type from #mSharedSizer, in the listener's language), whether the banner shows or not.
 *  Desktop only: below 900 px the island already takes the whole width. Cached; re-measured when the window or the
 *  wording changes. */
import { sharedTunerText } from '../../../src/services/dialChat';

let lastKey = '';
export function sizeIsland(): void {
  const pill = document.getElementById('mPill'), pin = document.getElementById('mPillIn'), sz = document.getElementById('mSharedSizer');
  if (!pill || !pin || !sz) return;
  const narrow = window.matchMedia('(max-width: 900px)').matches;
  const texts = [sharedTunerText(true, 1, 1), sharedTunerText(false, -1, 0), sharedTunerText(false, 99, 99)];
  // ★ the room the other columns leave is part of the key: a card measured before it was drawn, or a dial tucked away,
  //   is measured again when that changes (not only on a resize)
  const room = narrow ? 0 : islandRoomForPill(pill);
  const key = `${narrow}|${window.innerWidth}|${Math.round(room)}|${texts.join('|')}`;
  if (key === lastKey) return;
  lastKey = key;
  if (narrow) { if (pill.style.minWidth) pill.style.minWidth = ''; return; }
  let w = 0;
  for (const t of texts) { sz.textContent = t; w = Math.max(w, sz.scrollWidth); }
  const cs = getComputedStyle(pin);
  const pad = parseFloat(cs.paddingLeft) + parseFloat(cs.paddingRight);
  /* ★★ b101 (Stuart 12-01, the RX888 still narrower than the Lenovo on airband: "controls are not the fixed size yet") — the
   *  banner is not always the widest thing: an airband channel's row is ("128591.667 kHz" + its channel line). So the WORST
   *  frequency row is measured too, from an invisible copy of the real row in its own type (the longest readout, two reading
   *  lines, the longest mode name, the widest SNR), and the island takes the wider of the two. */
  /* ★★★ b101 (Stuart 12-01 "broken control deck", RX888 at a 1190 px window): …but never wider than the island has ROOM for.
   *  The worst row came to 552 px there; with the tune / zoom dials and the two key stacks that is ~1200 px, past the card's
   *  1100 px cap — the grid squeezed the pill's track and the pill, held at its min-width, slid UNDER the speaker and CHAT
   *  keys. The floor is now the space the other four columns leave inside the cap: the island still never changes size
   *  between radios and modes, it is just as wide as it can be rather than wider than it can be. */
  const v = `${Math.floor(Math.min(room, Math.ceil(Math.max(w + pad + 4, worstRowWidth(pin)))))}px`;
  if (pill.style.minWidth !== v) pill.style.minWidth = v;
}

/** ★★ b101 the readings beside the frequency share one outline (#mReads): shown while any of them is. */
export function syncReads(): void {
  const g = document.getElementById('mReads');
  if (!g) return;
  const any = ['mAmSync', 'mChan', 'mSatDop'].some((id) => { const e = document.getElementById(id); return !!e && !e.hidden; });
  if (g.hidden === any) g.hidden = !any;
}

/** The pill's share of the island's cap: min(96vw, 1100px) (index.html #mcard) less the card's padding and border and the
 *  other columns of #mMain as drawn (a tucked dial measures 0) with their margins. */
function islandRoomForPill(pill: HTMLElement): number {
  const card = document.getElementById('mcard');
  const cap = Math.min(window.innerWidth * 0.96, 1100);
  if (!card) return cap;
  const cs = getComputedStyle(card);
  let used = parseFloat(cs.paddingLeft) + parseFloat(cs.paddingRight) + parseFloat(cs.borderLeftWidth) + parseFloat(cs.borderRightWidth);
  for (const id of ['mVfoDial', 'mStackL', 'mStackR', 'mZoomDial']) {
    const e = document.getElementById(id);
    if (!e || e.offsetParent === null) continue;
    const es = getComputedStyle(e);
    used += e.getBoundingClientRect().width + parseFloat(es.marginLeft) + parseFloat(es.marginRight);
  }
  const ps = getComputedStyle(pill);
  used += parseFloat(ps.marginLeft) + parseFloat(ps.marginRight);
  return Math.max(0, cap - used - 1);
}

/** The width of the frequency row at its widest (see sizeIsland), measured from an invisible copy of #mPillIn. */
function worstRowWidth(pin: HTMLElement): number {
  const c = pin.cloneNode(true) as HTMLElement;
  c.classList.remove('shared');
  const q = (id: string) => c.querySelector<HTMLElement>(`#${id}`);
  q('mShared')?.remove(); q('mSharedSizer')?.remove();
  const set = (id: string, t: string) => { const e = q(id); if (e) { e.textContent = t; e.hidden = false; } };
  set('mFreq', '128591.667'); set('mFreqFine', ''); set('mUnit', 'kHz');
  const r = q('mReads'); if (r) r.hidden = false;
  set('mAmSync', 'SYNC \u2212123.4 Hz'); set('mChan', 'CH 128.590\n8.33 kHz'); q('mSatDop')?.remove();
  set('mMode', 'ECSS-U');
  const snr = q('mSnr'); if (snr) { const v = snr.querySelector<HTMLElement>('#mSnrVal'); (v ?? snr).textContent = 'SNR -99 dB'; }
  // ★ the copy shares the real row's ids for this one synchronous measure (getElementById finds the real one first) and is gone
  //   before anything paints
  c.style.cssText += ';position:absolute;visibility:hidden;left:0;top:0;width:max-content;pointer-events:none;';
  pin.parentElement?.appendChild(c);
  const w = c.scrollWidth;
  c.remove();
  return w;
}

/** ★★ b101 the passband readout (Stuart 12-01): "5K L|U 5K" (AM ±5 kHz), "50Hz L|U 2.4K" (USB 50–2400 Hz) — each edge's
 *  distance from the dial, below (L) and above (U); under 1 kHz in Hz, else kHz to one place without a trailing ".0". */
export function bwEdgeText(hz: number): string {
  const a = Math.abs(Math.round(hz));
  if (a < 1000) return `${a}Hz`;
  return `${(a / 1000).toFixed(1).replace(/\.0$/, '')}K`;
}
export function bwReadText(low: number, high: number): string {
  if (!Number.isFinite(low) || !Number.isFinite(high)) return '';
  return `${bwEdgeText(low)} L|U ${bwEdgeText(high)}`;
}
