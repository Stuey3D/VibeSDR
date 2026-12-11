/**
 * test_dxlog_search.ts — the DX Log's SEARCH (src/utils/dxLog.ts dxMatches + dxQuery's q=), web and app alike (Stuart 12-11:
 * "need a way to search frequency"). The SAME table as vibeserver/test-dxlog-search.cpp (the server's dxMatch).
 * Run: node --no-warnings scripts/test_dxlog_search.ts
 */
import { dxMatches, dxQuery, type DxEntry } from '../src/utils/dxLog.ts';

const base = { id: 1, key: '', class: 'dx', firstHeard: 0, lastHeard: 0, timesHeard: 1, presence: 0, openings: 1, live: false, peakSnrDb: 0 } as const;
const E: Record<string, DxEntry> = {
  lab: { ...base, band: 'FM', freqKhz: 97100, pi: '0000', rds: false, ps: '', unid: true },
  heart: { ...base, band: 'FM', freqKhz: 107100, pi: 'C363', ps: 'Heart', psVariants: ['Heart', 'Gold'] },
  oirt: { ...base, band: 'FM', freqKhz: 65810, pi: '0000', rds: false, ps: '', range: 'oirt' },
  dab: { ...base, band: 'DAB', freqKhz: 225648, block: '12B', ensemble: 'BBC National DAB', eid: 'CE15', services: [{ sid: 0xC224, label: 'BBC Radio 4' }] },
  nb: { ...base, band: 'FM', freqKhz: 104200, pi: 'C201', ps: 'BBC NHAM' },
};
const cases: [string, string, boolean][] = [
  ['lab', "97.1", true],
  ['lab', "97.10", true],
  ['lab', "97.100", true],
  ['lab', "971", true],
  ['lab', "97", true],
  ['lab', "9710", true],
  ['lab', "97100", true],
  ['lab', "97.15", false],
  ['lab', "97.2", false],
  ['lab', "971000", false],
  ['lab', "unident", true],
  ['lab', "Unidentified", true],
  ['lab', "no rds", false],
  ['lab', "97.1 MHz", true],
  ['lab', "  97.1  ", true],
  ['lab', "107.1", false],
  ['lab', "1071", false],
  ['lab', "", true],
  ['lab', ".", false],
  ['lab', "97.", true],
  ['heart', "107.1", true],
  ['heart', "1071", true],
  ['heart', "97.1", false],
  ['heart', "971", false],
  ['heart', "heart", true],
  ['heart', "HEA", true],
  ['heart', "c363", true],
  ['heart', "PI C363", true],
  ['heart', "10", true],
  ['heart', "gold", true],
  ['heart', "0000", false],
  ['oirt', "65.81", true],
  ['oirt', "65.8", true],
  ['oirt', "6581", true],
  ['oirt', "65.810", true],
  ['oirt', "65.82", false],
  ['oirt', "no rds", true],
  ['oirt', "unidentified", false],
  ['dab', "12b", true],
  ['dab', "bbc", true],
  ['dab', "radio 4", true],
  ['dab', "ce15", true],
  ['dab', "EId CE15", true],
  ['dab', "12", true],
  ['dab', "97.1", false],
  ['dab', "heart", false],
  ['nb', "104.2", true],
  ['nb', "1042", true],
  ['nb', "104.20", true],
  ['nb', "104.2000", true],
  ['nb', "104.21", false],
  ['nb', "104.201", false],
];
let fails = 0;
for (const [e, q, want] of cases) {
  const got = dxMatches(E[e], q);
  if (got !== want) { fails++; console.log(`FAIL ${e} ~ "${q}": got ${got}, want ${want}`); }
}
const qs = dxQuery({ q: '  97.1 MHz ', page: 2 });
if (!qs.includes('q=97.1%20MHz') || !qs.includes('offset=25')) { fails++; console.log('FAIL dxQuery q:', qs); }
if (dxQuery({ q: '   ' }).includes('q=')) { fails++; console.log('FAIL dxQuery blank q sent'); }
console.log(`${cases.length} cases + 2 query checks: ${fails ? 'FAILED' : 'ALL PASS'}`);
if (fails) process.exit(1);
