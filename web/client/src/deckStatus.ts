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
  const key = `${narrow}|${window.innerWidth}|${texts.join('|')}`;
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
  const v = `${Math.ceil(Math.max(w + pad + 4, worstRowWidth(pin)))}px`;
  if (pill.style.minWidth !== v) pill.style.minWidth = v;
}

/** ★★ b101 the readings beside the frequency share one outline (#mReads): shown while any of them is. */
export function syncReads(): void {
  const g = document.getElementById('mReads');
  if (!g) return;
  const any = ['mAmSync', 'mChan', 'mSatDop'].some((id) => { const e = document.getElementById(id); return !!e && !e.hidden; });
  if (g.hidden === any) g.hidden = !any;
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
