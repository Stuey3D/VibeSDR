/* meshNets.ts — ★★ beta98 THE MESH MAP's NETWORK FILTER (Stuart 11-29: "a filter to switch between Meshtastic and MeshCore").
 *
 * The server's mesh maps (the live ISM map and the gallery's "stations received" map — web/client/src/main.ts and the app's
 * SDRScreen) draw MeshCore and Meshtastic nodes together. This is a LAYERS pair, as the map control cards draw every other
 * layer (docs/v12/MAP-CONTROL-CARDS.md: "LAYERS card = vertical list of modes with counts, each row a toggle"):
 *   MESHCORE [n]  MESHTASTIC [n]  — both on = ALL; either one alone = that network.
 * ★ AGENTS.md (no control that only works in one scenario): the pair is offered ONLY when both networks have nodes on the
 *   map; with one network there is nothing to switch, no rows are drawn, and nothing is filtered (a remembered "off" never
 *   hides the only network there is).
 * ★ This viewer's own view, remembered per viewer (web localStorage / app AsyncStorage under MESH_NETS_KEY); never sent.
 * ★ Applied to the markers, the list rows, the counts and the routes alike: the host filters its node list once, first. */

export type MeshNet = 'meshcore' | 'meshtastic';
export const MESH_NETS: readonly MeshNet[] = ['meshcore', 'meshtastic'];
export const MESH_NETS_KEY = 'vibesdr.meshNets';
/** The networks' map colours (src/services/ism.ts MAP_COLOURS — the markers' own). */
export const MESH_NET_COLOUR: Record<MeshNet, string> = { meshcore: '#ff9f43', meshtastic: '#67ea94' };
const LABEL: Record<MeshNet, string> = { meshcore: 'MESHCORE', meshtastic: 'MESHTASTIC' };
const WORDS: Record<MeshNet, string> = {
  meshcore: 'Show the MeshCore nodes (your own view: nothing changes on the radio)',
  meshtastic: 'Show the Meshtastic nodes (your own view: nothing changes on the radio)',
};

/** Which networks this viewer shows: both unless remembered otherwise. */
export type MeshNets = Record<MeshNet, boolean>;
export function meshNetsParse(v: string | null | undefined): MeshNets {
  const o: MeshNets = { meshcore: true, meshtastic: true };
  if (!v) return o;
  try {
    const j = JSON.parse(v);
    if (j && typeof j === 'object') for (const n of MESH_NETS) if (j[n] === false) o[n] = false;
  } catch { /* a damaged value: both */ }
  return o;
}
export function meshNetsSerial(n: MeshNets): string { return JSON.stringify({ meshcore: n.meshcore, meshtastic: n.meshtastic }); }

/** The networks present among `devs` (a node's `kind` is its network). */
export function meshNetsPresent(devs: ReadonlyArray<{ kind: string }>): Set<MeshNet> {
  const s = new Set<MeshNet>();
  for (const d of devs) if (d.kind === 'meshcore' || d.kind === 'meshtastic') s.add(d.kind);
  return s;
}
/** ★ Is the pair offered? Only when BOTH networks have nodes. */
export function meshNetsOffered(devs: ReadonlyArray<{ kind: string }>): boolean { return meshNetsPresent(devs).size === 2; }

/** The nodes this viewer shows: every node unless the pair is offered, then the networks switched on (any other kind of
 *  device — a FANET glider, an APRS-over-LoRa station — is never filtered by a mesh network's switch). */
export function meshNetFilter<T extends { kind: string }>(devs: T[], n: MeshNets): T[] {
  if (!meshNetsOffered(devs)) return devs;
  return devs.filter((d) => (d.kind === 'meshcore' || d.kind === 'meshtastic') ? n[d.kind] : true);
}

/** The LAYERS rows (the TrackView / MapOverlay toggle shape): [] when the pair is not offered. Counts = nodes on the map. */
export function meshNetToggles(devs: ReadonlyArray<{ kind: string }>): Array<{ id: MeshNet; label: string; words: string; n: number; colour: string; glyph: 'mesh' | 'meshtastic' }> {
  if (!meshNetsOffered(devs)) return [];
  const count = (k: MeshNet) => devs.filter((d) => d.kind === k).length;
  return MESH_NETS.map((id) => ({ id, label: LABEL[id], words: WORDS[id], n: count(id), colour: MESH_NET_COLOUR[id], glyph: id === 'meshcore' ? 'mesh' as const : 'meshtastic' as const }));
}
/** A toggle pressed: the new choice when `id` is one of the pair, else null (the host's other toggles). */
export function meshNetsToggle(n: MeshNets, id: string, on: boolean): MeshNets | null {
  if (id !== 'meshcore' && id !== 'meshtastic') return null;
  return { ...n, [id]: on };
}
