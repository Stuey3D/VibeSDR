// grid.js — Maidenhead square → position, and the distance between two positions. Shared by the Worker (index.js) and
// the On tour rule (tour.js), so a square means the same place to both.

/**
 * Maidenhead locator to the CENTRE of the square.
 *
 * ★★ The centre, not the corner. A 4-character square is ~70 x 110 km; pinning its south-west
 *    corner would put every marker consistently down-left of where the operator actually is, and
 *    for a coastal square that can be in the sea.
 */
export function gridToLatLon(grid) {
  const g = String(grid || '').trim().toUpperCase();
  if (!/^[A-R]{2}[0-9]{2}([A-X]{2})?$/.test(g)) return null;
  let lon = (g.charCodeAt(0) - 65) * 20 - 180;
  let lat = (g.charCodeAt(1) - 65) * 10 - 90;
  lon += Number(g[2]) * 2;
  lat += Number(g[3]) * 1;
  if (g.length === 6) {
    lon += (g.charCodeAt(4) - 65) * (2 / 24) + (2 / 24) / 2;
    lat += (g.charCodeAt(5) - 65) * (1 / 24) + (1 / 24) / 2;
  } else {
    lon += 1;        // half of 2 degrees
    lat += 0.5;      // half of 1 degree
  }
  return { lat, lon };
}

/** Great-circle distance in km. */
export function kmBetween(a, b) {
  const R = 6371, rad = Math.PI / 180;
  const dLat = (b.lat - a.lat) * rad, dLon = (b.lon - a.lon) * rad;
  const h = Math.sin(dLat / 2) ** 2 + Math.cos(a.lat * rad) * Math.cos(b.lat * rad) * Math.sin(dLon / 2) ** 2;
  return 2 * R * Math.asin(Math.min(1, Math.sqrt(h)));
}
