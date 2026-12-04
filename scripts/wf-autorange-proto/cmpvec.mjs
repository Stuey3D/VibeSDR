import { readFileSync } from 'node:fs';
const [a, b] = process.argv.slice(2).map((p) => readFileSync(p));
let o = 0, fr = 0, diff = [], rowOnly = 0;
while (o < a.length) { const n = a.readInt32LE(o); const len = 4 + 16 + n + 8 * n;
  const sa = a.subarray(o, o + len), sb = b.subarray(o, o + len);
  if (!sa.equals(sb)) { diff.push(fr); if (sa.subarray(0, 20).equals(sb.subarray(0, 20)) && sa.subarray(20 + n).equals(sb.subarray(20 + n))) rowOnly++; }
  o += len; fr++; }
console.log(`frames=${fr} differ=${diff.length} (waterfall row only: ${rowOnly}) first=${diff.slice(0, 8)} last=${diff.slice(-3)}`);
