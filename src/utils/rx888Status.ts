/**
 * ★ V12 RX888: the AGC STATUS line (Stuart 11-30, "like ubersdr did") — one rule for the web's SDR HARDWARE row (main.ts
 * applyRx888Status) and the app's hardware panel (LocalHardwarePanel, via SDRScreen). From the card's live figures in
 * hwinfo (radio.rx888) and the once-a-second rx888stat (vibe_rx888_caps.h capsJson).
 * ★★ b101 the loop steers the band's RMS (target −18 dBFS by default) with an over-range BUDGET: a few over-ranges are
 * normal and are not acted on, so the line shows the RMS against its target, over-ranges a second and in the last minute,
 * and how long since the last one — amber only past the budget's own rate (≥ 18 clipping windows a minute = 3 in 10 s).
 * Pure: no DOM, no React. `prev` carries the running clip total for an older server that sends no ovrPerSec.
 */
export type Rx888ClipMark = { n: number; t: number } | null;

export function rx888StatusLine(rx: any, prev: Rx888ClipMark, nowMs: number): { text: string; amber: boolean; mark: Rx888ClipMark } {
  const n = (v: unknown, d = 1) => (typeof v === 'number' && Number.isFinite(v) ? v.toFixed(d) : '—');
  const peak = typeof rx?.peakDbfs === 'number' && rx.peakDbfs > -150 ? `${n(rx.peakDbfs)} dBFS` : '—';
  const drops = (Number(rx?.usbDrops) || 0) + (Number(rx?.convDrops) || 0);
  /* ★ OVER-RANGES A SECOND, not the running total (Stuart's screenshot 11-30: "clips 30362667" told nothing about NOW) —
   *  the server's own figure since b101, worked out from the total for an older server */
  const tot = Number(rx?.clips) || 0;
  let rate = 0;
  if (typeof rx?.ovrPerSec === 'number') rate = rx.ovrPerSec;
  else if (prev && tot >= prev.n && nowMs > prev.t) rate = (tot - prev.n) * 1000 / (nowMs - prev.t);
  const mark = { n: tot, t: nowMs };
  const perMin = Number(rx?.clipWinPerMin);
  const stable = Number(rx?.stableS);
  const stableTxt = !Number.isFinite(stable) ? '' : stable < 0 ? ' · none yet'
    : stable < 120 ? ` · last ${Math.round(stable)} s ago` : stable < 7200 ? ` · none for ${Math.round(stable / 60)} min` : ` · none for ${Math.round(stable / 3600)} h`;
  const level = typeof rx?.rmsDbfs === 'number' && rx.rmsDbfs > -150
    ? ` · level ${n(rx.rmsDbfs)} dBFS${rx.agc && Number.isFinite(Number(rx.agcTarget)) ? ` (target ${Number(rx.agcTarget)})` : ''}` : '';
  /* ★★ b101 ON A USB 2 LINK the radio runs a reduced rate (vibe_rx888_caps.h usbRateNote) — the line says so first, with
   *  the span, so nobody reads a 0–8.1 MHz waterfall as a fault; "stepped down" when even that lost samples (amber).
   *  ★★ b101 on USB 3 a reduced rate is a CPU saver the owner chose (Stuart 12-05 "offer all rates") — the span is said
   *  the same way, without "USB 2". `dropping` = the judge fired and the owner's automatic step-down is off: the line
   *  says LOSING SAMPLES (amber) — the warning half of the owner's choice, beside the health pill's USB icon. */
  const adc = Number(rx?.adcRate);
  const dropping = rx?.dropping === true;
  const stepped = !dropping && (rx?.stepped === true || (typeof rx?.stepNote === 'string' && rx.stepNote !== ''));   // stat | hwinfo
  const reduced = Number.isFinite(adc) && adc > 0 && adc < 20e6;
  const span = reduced ? `ADC ${+(adc / 1e6).toFixed(2)} MS/s, 0–${+(adc / 2e6).toFixed(2)} MHz` : '';
  const link = (rx?.linkLimited === true && Number.isFinite(adc) && adc > 0
    ? `USB 2 · ADC ${+(adc / 1e6).toFixed(2)} MS/s, 0–${+(adc / 2e6).toFixed(2)} MHz${stepped ? ' (stepped down)' : ''} · `
    : reduced ? `${span}${stepped ? ' (stepped down)' : ' (CPU saver)'} · `
    : stepped ? 'stepped down · ' : '')
    + (dropping ? 'LOSING SAMPLES · ' : '');
  const text = link + `${rx?.agc ? 'VibeAGC' : 'MANUAL'} · ATT −${n(rx?.att)} dB · VGA ${n(rx?.vga)} dB${level} · peak ${peak}`
    + ` · over-ranges ${rate >= 1 ? Math.round(rate).toLocaleString('en-GB') + '/s' : '0/s'}`
    + (Number.isFinite(perMin) ? `, ${perMin}/min` : '') + stableTxt + (drops ? ` · drops ${drops}` : '');
  return { text, amber: (Number.isFinite(perMin) ? perMin >= 18 : rate >= 1) || stepped || dropping, mark };
}
