/**
 * lazy/seaAreasData.ts — b100 page diet (Stuart 11-29: "an audit of the actual web page … so that it hasnt gotten too big
 * and bloated again"). The SEA AREAS' outlines (src/utils/seaAreas.generated.ts) are 239 KB of polylines — 144 KB of
 * every first visit's gzip, more than all of main.ts' own logic — and only the AIR & SEA map draws them.
 *
 * ★★★ THE WEB BUILD READS THIS FILE IN PLACE OF THE GENERATED ONE (scripts/build-web.mjs LAZY_DATA): src/services/seaAreas.ts
 *     imports `../utils/seaAreas.generated.ts` unchanged (the app keeps the table in its bundle), and esbuild hands it these
 *     bindings instead — EMPTY until loadSeaAreaData() has fetched the real table as its own chunk. They are `let` exports, so
 *     every reader sees the table the moment it lands (ES live bindings).
 *  ★ seaAreas.ts never caches an empty table (seaAreas / seaAreaById), so a map drawn before the chunk arrived simply has
 *    no outlines yet; the map's own render runs again when it lands (main.ts asRender → seaAreasWanted).
 */
import type * as Real from '../../../../src/utils/seaAreas.generated.ts';

export let SEA_AREA_SOURCES: typeof Real.SEA_AREA_SOURCES = {};
export let SEA_AREA_ROWS: typeof Real.SEA_AREA_ROWS = [];

let loading: Promise<void> | null = null;
let ready = false;
/** True once the table is in. */
export function seaAreaDataReady(): boolean { return ready; }
/** Fetch the table (once); resolves when it is in. A failed fetch (a link that dropped) may be retried by the next call. */
export function loadSeaAreaData(): Promise<void> {
  return loading ??= import('../../../../src/utils/seaAreas.generated.ts').then((m) => {
    SEA_AREA_SOURCES = m.SEA_AREA_SOURCES; SEA_AREA_ROWS = m.SEA_AREA_ROWS; ready = true;
  }, (e) => { loading = null; throw e; });
}
