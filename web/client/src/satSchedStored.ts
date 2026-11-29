/** ★★★ beta96 a schedule is stored for this server — main.ts makes the panel at start-up so it runs with the mode off.
 *  ★★ b100 page diet: out of satellites.ts (which satellites.ts re-exports) so the start-up check does not need the panel's
 *     own code, which is fetched the first time SATELLITE is used (lazy/satLazy.ts). */
import { SAT_SCHED_KEY, SatSchedule } from '../../../src/services/satSchedule';
export function satSchedStored(server: string): boolean {
  try { return SatSchedule.fromJSON(localStorage.getItem(SAT_SCHED_KEY), Date.now() / 1000).all(server).length > 0; } catch { return false; }
}
