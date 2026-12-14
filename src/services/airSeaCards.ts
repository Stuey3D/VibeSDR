/**
 * airSeaCards.ts — ★★★ 12-14 THE AIR & SEA MAP CARDS' FACTS the web's asCardsSync works out (main.ts), as data both hosts
 * can use: the MAP card's "Furthest: RYR12K 213 NM SE", the LIST card's line (ships heard with no position, the sources
 * hidden in MAP → SOURCES). ★ PURE: no React Native — node runs it.
 */
import { rangeBearing, compass8 } from './trackBasics';

/** The furthest aircraft drawn (every item carrying an aircraft, `_adsb`), from the receiver: "Furthest: RYR12K 213 NM SE",
 *  '' with no receiver or no placed aircraft. */
export function asFurthestWords(items: ReadonlyArray<{ lat?: unknown; lon?: unknown; _adsb?: unknown }>, rx: { lat: number; lon: number } | null): string {
  if (!rx) return '';
  let far: { nm: number; brg: number; name: string } | null = null;
  for (const it of items) {
    const a = it._adsb as { flight?: unknown; r?: unknown; hex?: unknown } | undefined;
    const lat = Number(it.lat), lon = Number(it.lon);
    if (!a || !Number.isFinite(lat) || !Number.isFinite(lon)) continue;
    const rb = rangeBearing(rx, lat, lon);
    if (!far || rb.nm > far.nm) far = { nm: rb.nm, brg: rb.brg, name: String(a.flight || a.r || a.hex || '').trim() };
  }
  return far ? `Furthest: ${far.name} ${Math.round(far.nm)} NM ${compass8(far.brg)}` : '';
}

/** The LIST card's line: "3 ships heard but not on the map yet (no position) · Hidden in MAP → SOURCES: Pi 500, the aircraft
 *  feeds" — '' when there is nothing to say. `hidden` = the sources' ids ('feed' = the aircraft feeds), `names` their names. */
export function asListNote(o: { clock?: string; acWords?: string; shipNoPos: number; hidden: readonly string[]; names: Readonly<Record<string, string>> }): string {
  const ships = o.shipNoPos > 0 ? `${o.shipNoPos} ship${o.shipNoPos === 1 ? '' : 's'} heard but not on the map yet (no position)` : '';
  const hid = o.hidden.length ? `Hidden in MAP → SOURCES: ${o.hidden.map((id) => (id === 'feed' ? 'the aircraft feeds' : o.names[id] ?? id)).join(', ')}` : '';
  return [o.clock ?? '', o.acWords ?? '', ships, hid].filter(Boolean).join(' · ');
}
