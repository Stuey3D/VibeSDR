/** ★★ b101 THE MODE STATUS LINE (Stuart 12-01: "when in SAM mode the sync status makes the whole control deck grow and
 *  shrink … a little box appears above the SNR readout"; then, seeing it above the deck: "above the snr inside the snr bar
 *  together"). #mStat sits in the signal bar's spare height over #mSnr, absolute in #mPill, so its changing text never moves
 *  a control. Shown only while one of its readouts is: SAM's sync line
 *  (#mAmSync, main.ts amSyncSync) or the satellite's Doppler (#mSatDop, mobile.ts). Write-on-change, cheap at 4 Hz. */
export function syncDeckStatus(): void {
  const box = document.getElementById('mStat');
  if (!box) return;
  const a = document.getElementById('mSatDop'), b = document.getElementById('mAmSync');
  const show = !!((a && !a.hidden) || (b && !b.hidden));
  if (box.hidden === show) box.hidden = !show;
  if (!show) return;
  const card = document.getElementById('mPill'), snr = document.getElementById('mSnr');
  if (!card || !snr) return;
  const cr = card.getBoundingClientRect(), sr = snr.getBoundingClientRect();
  if (!sr.width || !cr.width) return;
  // ★ ANCHORED BY ITS RIGHT EDGE, over the SNR's right edge: a longer or shorter line grows / shrinks LEFT by itself, with
  //   no re-measure (a left anchor left a shrunk box stranded until the next poll). max-width keeps it inside the card.
  const v = `${Math.max(0, Math.round(cr.right - sr.right))}px`;
  if (box.style.right !== v) box.style.right = v;
}
