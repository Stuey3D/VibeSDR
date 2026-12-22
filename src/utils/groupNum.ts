/**
 * groupNum.ts — ★★ 12-21 a whole number with English thousands commas ("4,827"), the same text as
 * n.toLocaleString('en-GB') for any integer, without ICU. Hermes's toLocaleString goes through the full Intl machinery:
 * on the Moto G35's Air & Sea map it was 12.7 % of ALL the JavaScript time (the NDB beacons' LIST rows and map cards,
 * rebuilt with every HFDL / ADS-B update — 194 of 1 903 samples in a 20 s profile). Use it on any per-row, per-update path.
 */
export function groupNum(n: number): string {
  if (!Number.isFinite(n)) return String(n);
  const r = Math.round(n), s = String(Math.abs(r));
  let out = '';
  for (let i = 0; i < s.length; i++) { if (i > 0 && (s.length - i) % 3 === 0) out += ','; out += s[i]; }
  return r < 0 ? '-' + out : out;
}
