// countries.js — which country a position is in, for the directory's list (Stuart 2026-12-01: NickB on holiday in
// Ohio, EN70VN, was on the map in the US but filed under the United Kingdom in the list — the country was only ever
// set at registration, from cf.country, and never followed the locator).
//
// ★ Natural Earth 1:50m outlines (public domain), quantised to 0.01°, generated into countries-data.js by
//   scripts/build-countries.py. Outer rings only.
// ★ A point at sea (a coastal locator's square centre is often offshore) takes the NEAREST country within ~1°, by
//   distance to its outline's vertices; further out than that the answer is '' and the caller keeps what it had.
import { COUNTRIES } from './countries-data.js';

let INDEX = null;   // [{ cc, ring, x0, y0, x1, y1 }] — bounding boxes, built once per isolate
function index() {
  if (INDEX) return INDEX;
  INDEX = [];
  for (const [cc, rings] of COUNTRIES) {
    for (const ring of rings) {
      let x0 = Infinity, y0 = Infinity, x1 = -Infinity, y1 = -Infinity;
      for (let i = 0; i < ring.length; i += 2) {
        const x = ring[i], y = ring[i + 1];
        if (x < x0) x0 = x; if (x > x1) x1 = x; if (y < y0) y0 = y; if (y > y1) y1 = y;
      }
      INDEX.push({ cc, ring, x0, y0, x1, y1 });
    }
  }
  return INDEX;
}

function inside(ring, x, y) {
  let c = false;
  for (let i = 0, j = ring.length - 2; i < ring.length; j = i, i += 2) {
    const xi = ring[i], yi = ring[i + 1], xj = ring[j], yj = ring[j + 1];
    if ((yi > y) !== (yj > y) && x < ((xj - xi) * (y - yi)) / (yj - yi) + xi) c = !c;
  }
  return c;
}

/** ISO 3166 alpha-2 for (lat, lon), or '' when it is not in (or within ~1° of) any country. */
export function countryAt(lat, lon) {
  if (!Number.isFinite(lat) || !Number.isFinite(lon)) return '';
  const x = Math.round(lon * 100), y = Math.round(lat * 100);
  const idx = index();
  for (const r of idx) {
    if (x < r.x0 || x > r.x1 || y < r.y0 || y > r.y1) continue;
    if (inside(r.ring, x, y)) return r.cc;
  }
  // at sea: the nearest outline within 100 hundredths of a degree (~1°), longitude scaled by latitude
  const near = 100, k = Math.max(0.2, Math.cos((lat * Math.PI) / 180));
  let best = '', bestD = near * near;
  for (const r of idx) {
    if (x < r.x0 - near / k || x > r.x1 + near / k || y < r.y0 - near || y > r.y1 + near) continue;
    const ring = r.ring;
    for (let i = 0; i < ring.length; i += 2) {
      const dx = (ring[i] - x) * k, dy = ring[i + 1] - y, d = dx * dx + dy * dy;
      if (d < bestD) { bestD = d; best = r.cc; }
    }
  }
  return best;
}
