/**
 * avdata.ts — ★★ V12 THE AIRCRAFT DATALINK on the page (docs/v12/AVIATION.md): ACARS and VDL2, a whole-radio mode in
 * AIS's shape — the page covers itself with a TrackView (the map, the list, EXIT). The two BANDS are the top bar's
 * segmented control (the server owns the band: a pick sends it, the next report says where the radio is). Aircraft with a
 * position are on the map — ADS-C, FMS position reports and the airline layouts the server can read (vibe_acars_apps.h),
 * with the altitude and the time of the fix; most ACARS / VDL2 traffic carries none, so the list is the heart of it.
 * ★ The report is parsed by the app's own code (src/services/aviation.ts — one rule, two readers). ★ MESSAGE TEXT shows
 *   only where the server sent it: the owner's opt-in, on the owner's own session — or every listener's when the owner made
 *   it public ("avdata+public", b104). Everything is escaped here.
 */
import { avAge, avAppsText, avRateText, avCard, avDetail, avGainText, avIcon, avKey, avLine, type AvBand, type AvReport, type AvAircraft } from '../../../src/services/aviation';
export { avCard, avIcon, avKey };

function esc(s: unknown): string {
  return String(s ?? '').replace(/[&<>"']/g, (c) => ({ '&': '&amp;', '<': '&lt;', '>': '&gt;', '"': '&quot;', "'": '&#39;' }[c] as string));
}

export function avStatus(r: AvReport | null): string {
  if (!r) return 'taking the receiver to the aircraft datalink…';
  return `${r.bandName} ${(r.hz / 1e6).toFixed(4).replace(/0+$/, '')} MHz · ${r.aircraft.length} aircraft · ${r.msgs} message${r.msgs === 1 ? '' : 's'}${avRateText(r)}`
    + (avAppsText(r) ? ` · ${avAppsText(r)}` : '')
    + avGainText(r) + (r.dropped ? ' · fell behind' : '');
}
/** The map's items: the aircraft that reported a position. */
export function avItems(r: AvReport | null): Array<AvAircraft & { key: string }> {
  if (!r) return [];
  return r.aircraft.map((a, i) => ({ ...a, key: avKey(a, i) })).filter((a) => a.lat != null && a.lon != null);
}
