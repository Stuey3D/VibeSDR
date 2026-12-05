// tour.js — ★★ b101 ON TOUR: a server listed away from its normal location (Stuart 12-02, after NickB's holiday server in
// Ohio, EN70VN, was listed under the UK). The owner sets a HOME location beside the current one; the listing says
// "On tour · home <country>" and the map draws the parasol-over-a-radio in the server's state colour.
//
// ★★★ THE RULE LIVES HERE, IN ONE PLACE. A server sends its current grid (as always), its home grid and its manual
//     switch; this decides. No server computes "am I on tour" itself, so every server type — Pi, Mac, Windows, the
//     phone — follows the same threshold, and changing it is one deploy.
//
// ★★★ PRIVACY (Stuart 12-02: "we don't want to dox people"):
//   • The HOME GRID IS NEVER STORED AND NEVER PUBLISHED. It is read from the ping, used for this one comparison and
//     dropped. Only the home COUNTRY is kept (on_tour / home_country, migrations/0012-on-tour.sql), and it is only
//     published while the server is on tour.
//   • MEASURED ON COARSE POSITIONS, NEVER RAW GPS. An exact threshold on precise positions would let somebody watching
//     the flag flip as a phone travels narrow down where its owner lives. Both positions are the CENTRE OF A GRID
//     SQUARE, and the home square is cut to the precision the server PUBLISHES for its current position (a server that
//     lists IO92 compares against a 4-character home, never a 6-character one). So the flag tells nobody anything finer
//     than the grid the listing already shows. The threshold stays 25 km, coarse on purpose — it is not tuned per town.
//   • A 4-character listing therefore reads as "a different square from home" — the coarser the owner chooses to be, the
//     coarser the flag.
import { gridToLatLon, kmBetween } from './grid.js';
import { countryAt } from './countries.js';

/** ★★ Stuart 12-02, final: Milton Keynes (~31 km), Leicester (~40 km) and South Holland → Nottingham (~70 km) are all on
 *  tour from his home; 16 km (Kettering ↔ Rushden) would be too fine to be safe. */
export const TOUR_KM = 25;

/** on_tour values: 0 at home (or not said), 1 on tour by the automatic rule, 2 on tour by the owner's switch. */
export const TOUR_OFF = 0, TOUR_AUTO = 1, TOUR_MANUAL = 2;

const GRID_RE = /^[A-R]{2}[0-9]{2}([A-X]{2})?$/;
const gridOf = (v) => {
  const g = String(v ?? '').replace(/[\x00-\x1f\x7f]/g, '').trim().toUpperCase().slice(0, 6);
  if (GRID_RE.test(g)) return g;
  const g4 = g.slice(0, 4);           // ★ "IO92N" (five characters) is not a square; its first four are
  return GRID_RE.test(g4) ? g4 : '';
};

/**
 * Decide On tour for one server.
 * @param {string} grid      the grid the listing PUBLISHES for the current position (what list() shows)
 * @param {*}      homeGrid  the home grid the server sent (may be absent, junk, longer or shorter than `grid`)
 * @param {*}      manual    the owner's switch — only a strict `true` counts
 * @returns {{ onTour: 0|1|2, homeCountry: string, km: number|null }}  km is for tests and logs only — never published
 */
export function tourOf(grid, homeGrid, manual) {
  const cur = gridOf(grid), home = gridOf(homeGrid);
  let km = null;
  if (cur && home) {
    // ★★★ the coarser of the two precisions, for BOTH squares — see the privacy note above
    const n = Math.min(cur.length, home.length);
    const a = gridToLatLon(cur.slice(0, n)), b = gridToLatLon(home.slice(0, n));
    if (a && b) km = kmBetween(a, b);
  }
  const auto = km !== null && km > TOUR_KM;
  const onTour = manual === true ? TOUR_MANUAL : auto ? TOUR_AUTO : TOUR_OFF;
  // ★ The home country from the home square's centre (the most the owner gave). Published only while on tour; a home
  //   in mid-ocean (no country within ~1°) is simply not named.
  let homeCountry = '';
  if (onTour && home) {
    const p = gridToLatLon(home);
    homeCountry = (p && countryAt(p.lat, p.lon)) || '';
  }
  return { onTour, homeCountry, km };
}

/** What a reader is told: {onTour:true, homeCountry?} while on tour, {onTour:false} otherwise — never the home grid, never
 *  how far, never whether it was the switch or the rule. ★ Always said (false too): the community map MERGES each refresh
 *  into what it had, so a server back home must say false or it would keep its parasol until the page was reloaded. */
export function tourOut(row) {
  if (!row || !(Number(row.on_tour) > 0)) return { onTour: false };
  const hc = typeof row.home_country === 'string' && /^[A-Z]{2}$/.test(row.home_country) ? row.home_country : '';
  return hc ? { onTour: true, homeCountry: hc } : { onTour: true };
}
