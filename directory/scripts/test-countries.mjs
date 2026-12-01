// test-countries.mjs — countryAt(lat, lon), the directory list's country (Stuart 2026-12-01: NickB in Ohio, EN70VN,
// listed under the UK). Run: node directory/scripts/test-countries.mjs
import { countryAt } from '../src/countries.js';
let pass = 0, fail = 0;
const t = (name, lat, lon, want) => {
  const got = countryAt(lat, lon);
  if (got === want) pass++; else { fail++; console.log(`  FAIL ${name}: ${got || '(none)'} want ${want || '(none)'}`); }
};
t('EN70VN, Ohio (NickB on holiday)', 40.896, -84.208, 'US');
t('IO92, Northamptonshire', 52.31, -0.88, 'GB');
t('Malta (small island)', 35.9, 14.45, 'MT');
t('Paris', 48.85, 2.35, 'FR');                   // ISO_A2 is -99 for France in Natural Earth; _EH is used
t('Oslo', 59.91, 10.75, 'NO');                   // likewise Norway
t('Hawaii', 21.3, -157.8, 'US');
t('Isle of Man', 54.2, -4.5, 'IM');
t('offshore, near the Kent coast', 51.25, 1.6, 'GB');   // a coastal square's centre at sea takes the nearest coast
t('mid-Atlantic: no country', 40, -40, '');
t('not a number', NaN, 0, '');
console.log(`\ncountries: ${pass} passed, ${fail} failed`);
process.exit(fail ? 1 : 0);
