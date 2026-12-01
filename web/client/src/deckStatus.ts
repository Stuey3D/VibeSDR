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
  const v = `${Math.ceil(w + pad + 4)}px`;
  if (pill.style.minWidth !== v) pill.style.minWidth = v;
}

/** ★★ b101 the readings beside the frequency share one outline (#mReads): shown while any of them is. */
export function syncReads(): void {
  const g = document.getElementById('mReads');
  if (!g) return;
  const any = ['mAmSync', 'mChan', 'mSatDop'].some((id) => { const e = document.getElementById(id); return !!e && !e.hidden; });
  if (g.hidden === any) g.hidden = !any;
}
