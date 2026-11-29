/**
 * meshRoute.ts — ★★ beta96 THE MESH MAP's shared rules (Stuart, 2026-11-26), ONE copy for the web client and the app
 * (docs/v12/MESH-ROUTE.md):
 *
 *   1. NAMES. A node's advertised name is a stranger's bytes: shown as printable text only (control, private-use,
 *      unpaired-surrogate and replacement characters dropped; emoji and every script kept), 40 characters at most. A
 *      node with no usable name shows its short key id, as an unnamed node always has. "t::1" (the Pi 500's 334 km node,
 *      key 8d76bb29, a repeater on the north Cornwall coast) is a REAL name and stays exactly that.
 *   2. PLAUSIBILITY. One LoRa hop spans ~500 km at the very most (a tropospheric duct); a fix further than 500 km per
 *      hop (first-hand = one hop of air), or 3000 km when the hop count is unknown, is a bad fix: not plotted, never "the
 *      furthest". The server's card applies the same rule (vibe_ism_gallery.h meshPlausibleKm).
 *   3. FURTHEST. The headline is the furthest node heard FIRST-HAND (hops 0 at least once: the aerial's own reach); the
 *      furthest heard only through the mesh is said beside it: "furthest direct: N-Ise repeater NN29 16 km · via mesh:
 *      t::1 334 km". In km or miles: the ISM list's KM/H ↔ MPH switch (one preference drives the list and the maps).
 *   4. THE ROUTE. A MeshCore flood packet carries the relays it passed through (each the first 1-3 bytes of a
 *      repeater's public key, first relay first). Each is matched to the repeaters and room servers this receiver has
 *      heard advertise and ★★ beta98 the ONE most plausible chain is chosen (meshChain): known → solid; a best guess
 *      among several → dashed, "likely"; none in reach → not placed (a dotted jump). Never a fan of every candidate.
 *      meshRoute() also lays out the drawing — every joining segment and hop badge with the tick it lights on — and
 *      MESH_ROUTE_JS plays it on a map, ~300 ms a hop: node → relay 1 → … → this receiver. A REPEATER's card shows
 *      HEARD BY instead (meshHeardBy): the relays that heard it first-hand.
 *  ★★★ PRIVACY: only repeaters and room servers (which advertise themselves to be found) are ever placed on a route; a
 *      person's companion node is never a candidate and keeps its rounded position.
 */

export const MESH_HOP_KM = 500, MESH_UNKNOWN_KM = 3000;
export const MESH_ROUTE_MAX = 64, MESH_CANDS_MAX = 6;

/** A name as it may be shown, or '' when nothing usable is left (the caller then shows the node's id). */
export function meshName(v: unknown, max = 40): string {
  if (typeof v !== 'string') return '';
  // control (C0/C1), private use, lone surrogates, U+FFFD; format characters except the emoji joiner (U+200D)
  let t = v.replace(/[\p{Cc}\p{Co}\p{Cs}�]/gu, '').replace(/\p{Cf}/gu, (c) => (c === '‍' ? c : ''));
  t = t.replace(/\s+/g, ' ').trim();
  const cps = Array.from(t);
  if (cps.length > max) t = cps.slice(0, max).join('').replace(/‍+$/, '').trim();
  return /[\p{L}\p{N}\p{S}\p{P}]/u.test(t) ? t : '';
}

/** Is this position believable for a node `km` away heard by `hops` hops (undefined/negative = unknown)? */
export function meshPlausible(km: number, hops: number | undefined): boolean {
  if (!Number.isFinite(km)) return false;
  return hops !== undefined && hops >= 0 ? km <= MESH_HOP_KM * (hops + 1) : km <= MESH_UNKNOWN_KM;
}

/** Great-circle km between two points. */
export function meshKm(a: { lat: number; lon: number }, lat: number, lon: number): number {
  const r = Math.PI / 180, p1 = a.lat * r, p2 = lat * r, dl = (lon - a.lon) * r;
  const h = Math.sin((p2 - p1) / 2) ** 2 + Math.cos(p1) * Math.cos(p2) * Math.sin(dl / 2) ** 2;
  return 12742 * Math.asin(Math.min(1, Math.sqrt(h)));
}

/** "16 km" / "9.9 km" — or in miles ("10 mi"). Land distances: km or miles, never nautical. */
export function meshDist(km: number, miles = false): string {
  const v = miles ? km / 1.609344 : km;
  return `${v < 10 ? v.toFixed(1) : Math.round(v)} ${miles ? 'mi' : 'km'}`;
}

/** Heard first-hand at least once: the newest packet's hop count is 0, or the server says it ever was (`direct`). */
export function meshIsDirect(d: { hops?: number; direct?: number }): boolean { return d.hops === 0 || d.direct === 1; }
/** The hop count the plausibility rule judges by: 0 when ever heard first-hand. */
export function meshHopsForRule(d: { hops?: number; direct?: number }): number | undefined { return meshIsDirect(d) ? 0 : d.hops; }

export interface MeshFar { name: string; km: number; hops?: number }
/** The furthest first-hand node and the furthest heard only via the mesh, each plausible. */
export function meshFurthest<T extends { lat?: number; lon?: number; hops?: number; direct?: number }>(
  nodes: readonly T[], rx: { lat: number; lon: number } | null, label: (d: T) => string,
): { direct: MeshFar | null; mesh: MeshFar | null } {
  let direct: MeshFar | null = null, mesh: MeshFar | null = null;
  if (!rx) return { direct, mesh };
  for (const d of nodes) {
    if (d.lat === undefined || d.lon === undefined || (d as { _sus?: unknown })._sus) continue;   // ★ meshPlausible.ts: a suspect claim never counts
    const km = meshKm(rx, d.lat, d.lon);
    const dir = meshIsDirect(d);
    if (!meshPlausible(km, dir ? 0 : d.hops)) continue;
    if (dir) { if (!direct || km > direct.km) direct = { name: label(d), km, hops: 0 }; }
    else if (!mesh || km > mesh.km) mesh = { name: label(d), km, hops: d.hops };
  }
  return { direct, mesh };
}
/** " · furthest direct: N-Ise repeater NN29 16 km · via mesh: t::1 334 km" ('' when nothing is placed). The via-mesh
 *  half only when it is further than the direct one (otherwise it says nothing the headline did not). */
export function meshFarText(f: { direct: MeshFar | null; mesh: MeshFar | null }, miles = false): string {
  let o = '';
  if (f.direct) o += ` · furthest direct: ${f.direct.name} ${meshDist(f.direct.km, miles)}`;
  if (f.mesh && (!f.direct || f.mesh.km > f.direct.km)) o += ` · ${f.direct ? '' : 'furthest '}via mesh: ${f.mesh.name} ${meshDist(f.mesh.km, miles)}`;
  return o;
}

/* ★★ beta96 THE NODES LIST's ORDER (Stuart 11-26: "meshcore list needs to filter by nearest first and latest first") —
 *  NEAREST | LATEST, the AIR & SEA list's sort key (tracks.ts setSort / TrackLiveList sort). One rule for the web and the
 *  app, the live map and the gallery's: NEAREST = by distance, ties the most recently heard; LATEST = the most recently
 *  heard (`seen`, s ago), ties the nearest. With no receiver position there is no distance: LATEST, and the key is not
 *  offered (meshSortOffered → null — never a NEAREST that does nothing). Default NEAREST (the order before the key). */
export type MeshSort = 'nearest' | 'latest';
export const MESH_SORT_KEY = 'vibesdr.meshListSort';      // web localStorage
export const MESH_SORT_STORE = 'lsv_mesh_list_sort';      // app AsyncStorage
export function meshSortParse(v: unknown): MeshSort { return v === 'latest' ? 'latest' : 'nearest'; }
/** The key's state for the list header: the viewer's pick while a position is known, else null (no key). */
export function meshSortOffered(sort: MeshSort, rx: { lat: number; lon: number } | null | undefined): MeshSort | null {
  return rx ? sort : null;
}
/** Sorts rows in place (`k` = range from the receiver, null when unknown; `d.seen` = s since heard) and returns them. */
export function meshSortRows<T extends { d: { seen: number }; k: { km: number } | null }>(rows: T[], sort: MeshSort, rx: unknown): T[] {
  const byKm = (a: T, b: T) => (a.k?.km ?? Infinity) - (b.k?.km ?? Infinity) || 0;
  const bySeen = (a: T, b: T) => (a.d.seen - b.d.seen) || 0;
  if (rx && sort === 'nearest') return rows.sort((a, b) => byKm(a, b) || bySeen(a, b));
  return rows.sort((a, b) => bySeen(a, b) || byKm(a, b));
}

/** A relays field from the wire or a card ("5a 9f 1c") → hex groups, or undefined. Bounded: 64 hops of 1-3 bytes. */
export function meshRelays(v: unknown): string[] | undefined {
  if (typeof v !== 'string' || v.length > 64 * 7) return undefined;
  const out: string[] = [];
  for (const g of v.trim().toLowerCase().split(/\s+/)) {
    if (!/^(?:[0-9a-f]{2}){1,3}$/.test(g)) return undefined;
    out.push(g);
    if (out.length >= MESH_ROUTE_MAX) break;
  }
  return out.length ? out : undefined;
}

/** A repeater or room server the route may place: its MeshCore id (the key's first bytes, hex), name, position.
 *  ★★ beta98 `seen` = s since this receiver last heard it (recent is likelier), `direct` = this receiver has heard it
 *  first-hand (so it can be the LAST relay of a route that reached here). */
export interface MeshKnown { id: string; name: string; lat: number; lon: number; seen?: number; direct?: boolean }
type LL = [number, number];

/* ★★★ beta98 ONE LIKELY CHAIN, NEVER A FAN (Stuart 11-29, his Pi 500's map: "3 hops has lots of arrows"). A MeshCore path
 *  names each relay by the first byte(s) of its key, so several repeaters this receiver knows can share a code. The old
 *  drawing joined EVERY candidate of every hop — a spider web across England. Now each hop is resolved to the MOST
 *  PLAUSIBLE single chain: one candidate per hop, the shortest total path in which every link is within a realistic LoRa
 *  range (MESH_LINK_KM, plus MESH_LINK_GAP_KM for each relay between two points that cannot be placed), the first relay in
 *  reach of the sender (when its position is believed) and the last in reach of this receiver; recently heard repeaters,
 *  and for the last hop ones this receiver hears first-hand, are preferred. A hop is then:
 *    KNOWN    — the only match, or the only one in reach / clearly the best: solid line, plain badge;
 *    LIKELY   — the best of several close guesses: dashed line, badge "2 likely", the card names the others;
 *    NOT PLACED — no match heard here, or none in reach: no badge; the line jumps over it, dotted (sender → … → next).
 *  The card says it in words for someone who has never met MeshCore (MESH_ROUTE_WHY). */
/** ★★ beta98 THE LINK RULE — one place (meshPlausible.ts's MESH_SUSPECT_KM / MESH_SUSPECT_HOP_KM are these): how far one
 *  relay can realistically hear another, and the extra allowed for each relay between two points we cannot place. */
export const MESH_LINK_KM = 300, MESH_LINK_GAP_KM = 250;
/** a guess among several is KNOWN (not "likely") when the next-best choice costs the chain this much more (km) — or half
 *  the chain's length, whichever is more */
export const MESH_CLEAR_KM = 150;
/** a first-hand link seen at least this many times is drawn solid (MeshCore heard-by); a one-off is dashed */
export const MESH_NBR_SOLID = 2;
export const MESH_NBRS_MAX = 16;
export const MESH_ROUTE_WHY = "MeshCore names each relay by a short code, so some relays can't be told apart; the likeliest is shown.";

/** One hop of the route. p KNOWN · g LIKELY (a best guess) · u NOT PLACED. `also` = the other repeaters with that code
 *  (best first, at most MESH_CANDS_MAX; `more` = how many beyond). */
export type MeshHop =
  | { k: 'p'; i: number; h: string; p: LL; n: string; also: string[]; inReach: boolean }
  | { k: 'g'; i: number; h: string; p: LL; n: string; also: string[]; more: number }
  | { k: 'u'; i: number; h: string; also: string[]; more: number };
/** A joining line, lit at tick `t`: from a towards b (the arrowhead's way — towards the receiver; on HEARD BY, towards
 *  the relay that heard it). `dash` = a best guess (LIKELY) or a one-off link; `gap` = it jumps over relays that cannot
 *  be placed, or a link out of reach (dotted, dimmer). */
export interface MeshSeg { t: number; a: LL; b: LL; dash: boolean; gap: boolean; col?: string }
/** ★★★ b98-2 (Stuart 11-29) a repeater's card draws BOTH at once — who heard it first-hand AND its probable route here —
 *  so they are told apart by colour: HEARD BY sky blue, the ROUTE the map's amber (the default when a part has none). */
export const MESH_COL_ROUTE = '#ffd34d', MESH_COL_HEARD = '#6fd3ff';
/** A numbered badge, lit at tick `t`; `g` = a best guess ("likely"); `x` = the badge's text instead of the hop number
 *  (HEARD BY: "×14"). */
export interface MeshMark { t: number; p: LL; i: number; g: boolean; x?: string; col?: string; dn?: boolean }
/* `dn` = the badge sits BELOW its point (HEARD BY's "×N"), so a repeater that is both a hearer and the route's hop 1 shows both */
/** One first-hand hearer of a repeater (HEARD BY). */
export interface MeshLink { h: string; n: number; name: string; p: LL | null; sure: boolean; also: string[] }
export interface MeshRoute {
  /** 'route' = a packet's relays (ROUTE) · 'heard' = which relays heard this repeater first-hand (HEARD BY) */
  kind: 'route' | 'heard'; label: 'ROUTE' | 'HEARD BY';
  o: LL | null; rx: LL | null; hops: MeshHop[]; links: MeshLink[]; seg: MeshSeg[]; marks: MeshMark[]; ticks: number;
  /** ★★ the points the view is fitted to when the route is shown (meshRouteFit) */
  fit: LL[];
  placed: number; likely: number; unknown: number; words: string[];
}

/** "route: 3 hops, 1 known, 2 likely, 1 not placed" */
export function meshRouteHead(n: number, placed: number, likely: number, unknown: number): string {
  const parts = [`${placed} known`];
  if (likely) parts.push(`${likely} likely`);
  if (unknown) parts.push(`${unknown} not placed`);
  return `route: ${n} ${n === 1 ? 'hop' : 'hops'}, ${parts.join(', ')}`;
}

const kmLL = (a: LL, b: LL) => meshKm({ lat: a[0], lon: a[1] }, b[0], b[1]);
/** How much less likely a repeater not heard lately is, as km added to its chain: 0 within the hour, rising to 60 km
 *  a day and more; 30 when unknown. */
export function meshStaleKm(seen: number | undefined): number {
  if (seen === undefined || !Number.isFinite(seen)) return 30;
  return seen <= 3600 ? 0 : Math.min(60, 15 * Math.log2(seen / 3600));
}
const LAST_NOT_DIRECT_KM = 80;   // the last relay is one this receiver heard: one it never hears first-hand is less likely
const GAP_COST = 1e4, BAD_COST = 1e6, CANDS_SOLVE_MAX = 32;
const matches = (known: readonly MeshKnown[], h: string, self: string) =>
  known.filter((k) => k.id.toLowerCase().startsWith(h) && k.id.toLowerCase() !== self);

interface Cand { k: MeshKnown; p: LL; pen: number }
/** ★★ THE CHAIN SOLVER. Layer 0 = the sender (null = position unknown / not believed: any first relay will do), layers
 *  1…n the hops' candidates (an empty layer = unknown), layer n+1 the receiver (null = unknown). Each hop is placed (one
 *  candidate) or skipped (a gap, GAP_COST — so a hop is always placed when any chain allows it); a link between placed
 *  points costs its km, or BAD_COST more when it is out of reach (LINK + GAP per skipped hop). Exact dynamic programming
 *  over "the last placed point" (≤ 64 hops × 32 candidates — trivial). Returns the best pick per hop (-1 = gap), its
 *  cost and, for every candidate, the best chain cost THROUGH it (to judge how clear the choice was). */
export function meshChain(o: LL | null, layers: ReadonlyArray<ReadonlyArray<{ p: LL; pen: number; id?: string }>>, rx: LL | null):
    { pick: number[]; cost: number; gaps: number; through: number[][] } {
  const n = layers.length, L = n + 2;
  const pts: Array<Array<{ p: LL | null; pen: number; id?: string }>> = [[{ p: o, pen: 0 }], ...layers.map((c) => c.map((x) => ({ p: x.p, pen: x.pen, id: x.id }))), [{ p: rx, pen: 0 }]];
  const link = (j: number, a: number, k: number, b: number): number => {
    const A = pts[j][a], B = pts[k][b];
    const skip = k - j - 1;
    let c = GAP_COST * skip;
    if (k === j + 1 && A.id && B.id && A.id === B.id) return c + BAD_COST;   // one repeater does not relay to itself
    if (!A.p || !B.p) return c;
    const d = kmLL(A.p, B.p);
    c += d;
    return d <= MESH_LINK_KM + MESH_LINK_GAP_KM * skip ? c : c + BAD_COST;
  };
  const F: number[][] = pts.map((l) => l.map(() => Infinity)), B: number[][] = pts.map((l) => l.map(() => Infinity));
  const P: Array<Array<[number, number]>> = pts.map((l) => l.map(() => [-1, -1] as [number, number]));
  F[0][0] = 0;
  for (let k = 1; k < L; k++) for (let b = 0; b < pts[k].length; b++) {
    let best = Infinity, arg: [number, number] = [-1, -1];
    for (let j = 0; j < k; j++) for (let a = 0; a < pts[j].length; a++) {
      if (F[j][a] === Infinity) continue;
      const c = F[j][a] + link(j, a, k, b);
      if (c < best) { best = c; arg = [j, a]; }
    }
    F[k][b] = best + pts[k][b].pen; P[k][b] = arg;
  }
  B[L - 1][0] = 0;
  for (let j = L - 2; j >= 0; j--) for (let a = 0; a < pts[j].length; a++) {
    let best = Infinity;
    for (let k = j + 1; k < L; k++) for (let b = 0; b < pts[k].length; b++) {
      if (B[k][b] === Infinity) continue;
      const c = link(j, a, k, b) + pts[k][b].pen + B[k][b];
      if (c < best) best = c;
    }
    B[j][a] = best;
  }
  const pick = Array(n).fill(-1) as number[];
  let cur: [number, number] = [L - 1, 0], gaps = 0;
  while (cur[0] > 0) {
    const pr = P[cur[0]][cur[1]];
    if (pr[0] < 0) break;
    gaps += cur[0] - pr[0] - 1;
    if (pr[0] > 0) pick[pr[0] - 1] = pr[1];
    cur = pr;
  }
  const through = layers.map((c, j) => c.map((_, a) => F[j + 1][a] + B[j + 1][a]));
  return { pick, cost: F[L - 1][0], gaps, through };
}

/** Match each relay to the known repeaters, resolve the ONE likely chain and lay out its drawing. `node.node` = the node's
 *  own id (never its own relay); `node.trusted` false = its reported position is not believed (meshPlausible.ts suspect)
 *  — the chain is solved as if it were unknown and the line from it is dotted. A node with no position still has a route
 *  (it starts at the first placed relay). Null when the node carries no route (heard first-hand, a direct-routed packet,
 *  Meshtastic). */
export function meshRoute(node: { lat?: number; lon?: number; relays?: string[]; node?: string; trusted?: boolean },
                          known: readonly MeshKnown[], rx: { lat: number; lon: number } | null): MeshRoute | null {
  const rel = node.relays;
  if (!rel || !rel.length) return null;
  const self = (node.node || '').toLowerCase();
  const hasPos = Number.isFinite(node.lat) && Number.isFinite(node.lon);
  const o: LL | null = hasPos ? [node.lat as number, node.lon as number] : null;
  const rxp: LL | null = rx ? [rx.lat, rx.lon] : null;
  const list = rel.slice(0, MESH_ROUTE_MAX);
  const n = list.length;
  const cands: Cand[][] = list.map((h, j) => matches(known, h, self)
    .sort((a, b) => (a.seen ?? 1e9) - (b.seen ?? 1e9)).slice(0, CANDS_SOLVE_MAX)
    .map((k) => ({ k, p: [k.lat, k.lon] as LL, pen: meshStaleKm(k.seen) + (j === n - 1 && rxp && !k.direct ? LAST_NOT_DIRECT_KM : 0) })));
  const layers = cands.map((c) => c.map((x) => ({ p: x.p, pen: x.pen, id: x.k.id.toLowerCase() })));
  // the sender's position is believed unless told otherwise — and unless believing it costs the chain: no chain can
  // reach it, or without it more hops are placed (its first relay is out of reach of where it says it is — meshSuspect's
  // own test). Then it is probably an old or joke position: solved without it, and the line from it dotted.
  let oSolve: LL | null = node.trusted === false ? null : o;
  let sol = meshChain(oSolve, layers, rxp);
  if (oSolve) {
    const s2 = meshChain(null, layers, rxp);
    if (s2.cost < BAD_COST && (sol.cost >= BAD_COST || s2.gaps < sol.gaps)) { sol = s2; oSolve = null; }
  }
  const oDoubt = !!o && !oSolve;
  const realLen = sol.cost < BAD_COST ? sol.cost - sol.gaps * GAP_COST : 0;
  const hops: MeshHop[] = [], words: string[] = [];
  let placed = 0, likely = 0, unknown = 0, multi = false;
  const names = (xs: Cand[]) => xs.slice(0, MESH_CANDS_MAX).map((x) => x.k.name);
  list.forEach((h, j) => {
    const i = j + 1, cs = cands[j], q = sol.pick[j], th = sol.through[j];
    const all = matches(known, h, self).length;
    if (all > 1) multi = true;
    const order = cs.map((c, a) => ({ c, t: th[a] })).sort((a, b) => a.t - b.t);
    if (q < 0) {
      const others = order.map((x) => x.c);
      hops.push({ k: 'u', i, h, also: names(others), more: Math.max(0, all - Math.min(others.length, MESH_CANDS_MAX)) }); unknown++;
      words.push(all ? `${i} · ${h} · not placed: none of its ${all === 1 ? 'one match' : `${all} matches`} is in reach (${names(others).join(', ')}${all > MESH_CANDS_MAX ? ', …' : ''})`
                     : `${i} · ${h} · unknown repeater 0x${h} (not heard advertising here)`);
      return;
    }
    const c = cs[q], rest = order.filter((x) => x.c !== c);
    const second = rest.length ? rest[0].t : Infinity;
    const margin = second - th[q];
    const inReach = second >= th[q] + GAP_COST / 2;   // every other match needs a gap or an impossible link
    const also = names(rest.map((x) => x.c)), more = Math.max(0, all - 1 - also.length);
    if (all === 1 || inReach || margin >= Math.max(MESH_CLEAR_KM, 0.5 * realLen)) {
      hops.push({ k: 'p', i, h, p: c.p, n: c.k.name, also, inReach }); placed++;
      words.push(all === 1 ? `${i} · ${h} · ${c.k.name}`
        : `${i} · ${h} · ${c.k.name} (${inReach ? 'the only one in reach' : 'by far the likeliest'}; same code: ${also.join(', ')}${more ? ` +${more} more` : ''})`);
    } else {
      hops.push({ k: 'g', i, h, p: c.p, n: c.k.name, also, more }); likely++;
      words.push(`${i} · ${h} · likely ${c.k.name}; could also be: ${also.join(', ')}${more ? ` (+${more} more)` : ''}`);
    }
  });
  // the drawing: sender → each placed hop → receiver, one line per pair, lit as its far end lights
  const seg: MeshSeg[] = [], marks: MeshMark[] = [];
  type Pt = { j: number; p: LL; g: boolean };
  const chain: Pt[] = [];
  if (o) chain.push({ j: 0, p: o, g: false });
  for (const hp of hops) if (hp.k !== 'u') { chain.push({ j: hp.i, p: hp.p, g: hp.k === 'g' }); marks.push({ t: hp.i, p: hp.p, i: hp.i, g: hp.k === 'g' }); }
  const ticks = n + 1;
  if (rxp) chain.push({ j: ticks, p: rxp, g: false });
  for (let x = 1; x < chain.length; x++) {
    const A = chain[x - 1], Bp = chain[x], skip = Bp.j - A.j - 1;
    const out = kmLL(A.p, Bp.p) > MESH_LINK_KM + MESH_LINK_GAP_KM * skip;
    seg.push({ t: Bp.j, a: A.p, b: Bp.p, dash: A.g || Bp.g, gap: skip > 0 || out || (A.j === 0 && oDoubt) });
  }
  const why: string[] = [];
  if (multi) why.push(MESH_ROUTE_WHY);
  if (unknown) why.push('A relay that could not be placed is jumped over (dotted line).');
  if (oDoubt) why.push('Its reported position is out of reach of the relays, so the line from it is dotted.');
  return { kind: 'route', label: 'ROUTE', o, rx: rxp, hops, links: [], seg, marks, ticks, placed, likely, unknown,
           fit: meshRouteFit(o, hops, rxp), words: [meshRouteHead(n, placed, likely, unknown), ...(why.length ? [why.join(' ')] : []), ...words] };
}

/** ★★ beta98 HEARD BY's evidence from the wire: "5d:14:120 82:2:3600" — each first relay seen on this repeater's adverts
 *  (its key code : how many packets : s since last), most first. Bounded. */
export interface MeshNbr { h: string; n: number; ago?: number }
export function meshNbrs(v: unknown): MeshNbr[] | undefined {
  if (typeof v !== 'string' || v.length > MESH_NBRS_MAX * 24) return undefined;
  const out: MeshNbr[] = [];
  for (const g of v.trim().toLowerCase().split(/\s+/)) {
    const m = /^((?:[0-9a-f]{2}){1,3}):(\d{1,7})(?::(\d{1,9}))?$/.exec(g);
    if (!m) continue;
    const n = Number(m[2]);
    if (n > 0) out.push({ h: m[1], n, ago: m[3] !== undefined ? Number(m[3]) : undefined });
    if (out.length >= MESH_NBRS_MAX) break;
  }
  return out.length ? out.sort((a, b) => b.n - a.n) : undefined;
}

/** ★★★ beta98 HEARD BY (Stuart 11-29: "change the arrows to which other repeaters heard that one first hand"). A
 *  repeater's own adverts reach here through the mesh; the FIRST relay on each copy's path heard the repeater itself,
 *  first-hand. Over the receiver's 24 h store (`nbrs`, vibe_lora_track.h), those first relays are its neighbours; and a
 *  copy with no relays at all means THIS RECEIVER heard it first-hand (`dirN` copies, or `direct`). Each neighbour code is
 *  resolved like a route hop — the matches within MESH_LINK_KM of the repeater, the nearest and most recently heard first;
 *  "likely" when another is about as good. Lines go from the repeater to each hearer: solid when the link was seen
 *  MESH_NBR_SOLID times or more and the hearer is known, dashed for a one-off or a guess; a code nothing in reach
 *  answers is listed but not drawn. Without the server's `nbrs` (an older server, the gallery's day card) the newest
 *  packet's first relay is the one observation. Null when there is no evidence at all. */
export function meshHeardBy(rep: { lat: number; lon: number; node?: string; nbrs?: MeshNbr[]; dirN?: number; relays?: string[]; direct?: boolean },
                            known: readonly MeshKnown[], rx: { lat: number; lon: number } | null): MeshRoute | null {
  if (!Number.isFinite(rep.lat) || !Number.isFinite(rep.lon)) return null;
  const self = (rep.node || '').toLowerCase();
  const fromServer = !!rep.nbrs?.length;
  const ev: MeshNbr[] = fromServer ? rep.nbrs!.slice(0, MESH_NBRS_MAX) : rep.relays?.length ? [{ h: rep.relays[0], n: 1 }] : [];
  const dirN = rep.dirN && rep.dirN > 0 ? rep.dirN : rep.direct ? 0 : -1;   // -1 never first-hand · 0 yes, count unknown
  if (!ev.length && dirN < 0) return null;
  const o: LL = [rep.lat, rep.lon], rxp: LL | null = rx ? [rx.lat, rx.lon] : null;
  const links: MeshLink[] = [], seg: MeshSeg[] = [], marks: MeshMark[] = [], fit: LL[] = [o];
  let t = 0, guess = false, likely = 0, placed = 0, unknown = 0;
  for (const e of ev) {
    const ms = matches(known, e.h, self);
    if (ms.length > 1) guess = true;
    const reach = ms.map((k) => ({ k, d: kmLL(o, [k.lat, k.lon]) })).filter((x) => x.d <= MESH_LINK_KM)
      .map((x) => ({ ...x, s: x.d + meshStaleKm(x.k.seen) })).sort((a, b) => a.s - b.s);
    if (!reach.length) { links.push({ h: e.h, n: e.n, name: '', p: null, sure: false, also: ms.slice(0, MESH_CANDS_MAX).map((k) => k.name) }); unknown++; continue; }
    // sure: the only one in reach, or clearly the nearest — the next at least twice as far (+30 km) and 50 km further
    //   (a first-hand link is short: 23 km vs 80 km is a clear answer; 20 km vs 22 km is not)
    const best = reach[0], sure = reach.length === 1 || reach[1].s >= Math.max(2 * best.s + 30, best.s + 50);
    const p: LL = [best.k.lat, best.k.lon];
    links.push({ h: e.h, n: e.n, name: best.k.name, p, sure, also: reach.slice(1, 1 + MESH_CANDS_MAX).map((x) => x.k.name) });
    if (sure) placed++; else likely++;
    t++;
    seg.push({ t, a: o, b: p, dash: !sure || e.n < MESH_NBR_SOLID, gap: false, col: MESH_COL_HEARD });
    marks.push({ t, p, i: t, g: !sure, x: `×${e.n}`, col: MESH_COL_HEARD, dn: true });
    fit.push(p);
  }
  if (dirN >= 0 && rxp) {
    t++;
    seg.push({ t, a: o, b: rxp, dash: dirN > 0 && dirN < MESH_NBR_SOLID, gap: false, col: MESH_COL_HEARD });
    if (dirN > 0) marks.push({ t, p: rxp, i: t, g: false, x: `×${dirN}`, col: MESH_COL_HEARD, dn: true });
    fit.push(rxp);
  }
  const said = links.map((l) => l.p
    ? `${l.sure ? '' : 'likely '}${l.name} ×${l.n}${!l.sure && l.also.length ? ` (or ${l.also.join(', ')})` : ''}`
    : `0x${l.h} ×${l.n} (${l.also.length ? 'no match in reach' : 'not heard advertising here'})`);
  if (dirN >= 0) said.push(`this receiver${dirN > 0 ? ` ×${dirN}` : ''}`);
  const who = links.length + (dirN >= 0 ? 1 : 0);
  const words = [`heard first-hand by ${who === 1 ? 'one station' : `${who} stations`} (${fromServer ? 'its packets over the last 24 h' : 'its newest packet'}): ${said.join(', ')}`];
  if (guess) words.push(MESH_ROUTE_WHY);
  return { kind: 'heard', label: 'HEARD BY', o, rx: rxp, hops: [], links, seg, marks, ticks: Math.max(1, t), fit,
           placed, likely, unknown, words };
}

/** ★★★ b98-2 A REPEATER's LINES (Stuart 11-29: HEARD BY "yes that is what i thought was built", the probable route "yes if
 *  possible"): who heard it first-hand (meshHeardBy, sky blue, "×N" badges) AND the ONE likely route its newest advert took
 *  to this receiver (meshRoute, amber, numbered hops; a hop with no known position jumped over by a dotted line), drawn
 *  together and fitted together. Either part may be missing; null when both are. The card's words: HEARD BY first, then
 *  the route's, each saying its colour. Its key keeps the HEARD BY word (the lines a repeater is about). */
export function meshNodeLines(heard: MeshRoute | null, route: MeshRoute | null): MeshRoute | null {
  if (!heard || !route) return heard ?? route;
  // the route's first leg usually IS a first-hand link (its first relay heard it): drawn once, in HEARD BY's blue — an amber
  // line on top of it hid it (the hop's number badge stays)
  const same = (a: LL, b: LL) => a[0] === b[0] && a[1] === b[1];
  const rseg = route.seg.filter((x) => !(heard.o && same(x.a, heard.o) && heard.seg.some((h) => same(h.a, x.a) && same(h.b, x.b))));
  const fit: LL[] = [...heard.fit];
  for (const p of route.fit) if (!fit.some((q) => q[0] === p[0] && q[1] === p[1])) fit.push(p);
  return { kind: 'heard', label: 'HEARD BY', o: heard.o, rx: heard.rx ?? route.rx, hops: route.hops, links: heard.links,
           seg: [...heard.seg, ...rseg], marks: [...heard.marks, ...route.marks], ticks: Math.max(heard.ticks, route.ticks), fit,
           placed: heard.placed, likely: heard.likely, unknown: heard.unknown,
           words: [`${heard.words[0]} (blue lines)`, ...heard.words.slice(1).filter((w) => w !== MESH_ROUTE_WHY),
                   `probable route here: ${route.words[0].replace(/^route: /, '')} (amber line, numbered hops)`, ...route.words.slice(1)] };
}

/** ★★ (Stuart 11-26, the refinement) THE ROUTE IS A BUTTON ON THE CARD: a tap on a node opens its card and zooms to it;
 *  ROUTE (only on a node whose packet carried relays — no dead control) draws the route and fits the whole path; ROUTE
 *  again, or the card closing, clears it. The button's HTML (the card's host escapes the key) — one look on every map. */
export const MESH_ROUTE_BTN_STYLE = 'margin-top:6px;font:700 11px/1 ui-monospace,Menlo,Consolas,monospace;letter-spacing:.04em;padding:6px 10px;'
  + 'border-radius:5px;border:1px solid #ffd34d;background:transparent;color:#ffd34d;cursor:pointer;min-height:28px';
/** The button for a card: `keyAttr` is the attribute (data-rtk on the ISM maps, data-amk on the AMATEUR map), `keyEsc` the
 *  node's key ALREADY escaped for an attribute. */
export function meshRouteButtonHtml(keyAttr: 'data-rtk' | 'data-amk', keyEsc: string, label: 'ROUTE' | 'HEARD BY' = 'ROUTE'): string {
  return `<div class="vmrRow"><button type="button" class="vmrBtn" ${keyAttr}="${keyEsc}" data-lbl="${label}" aria-pressed="false" style="${MESH_ROUTE_BTN_STYLE}">${label}</button></div>`;
}

/** ★★ (Stuart 11-26) A ROUTE SHOWN FITS THE VIEW TO THE WHOLE PATH: the node, every hop drawn (known and likely) and
 *  this receiver. ★★ beta98 alternatives are never drawn, so they never widen the view. */
export const MESH_FIT_MIN_DEG = 0.2;
export function meshRouteFit(o: LL | null, hops: readonly MeshHop[], rx: LL | null): LL[] {
  const base: LL[] = o ? [o] : [];
  for (const h of hops) if (h.k !== 'u') base.push(h.p);
  if (rx) base.push(rx);
  return base;
}

/* ★★ THE DRAWING, AS PAGE TEXT — one copy for every map that shows a route: the web's track view (tracks.ts runs it),
 *  the app's WebView map page (MapOverlay carries it) and the AMATEUR map's pages (beside AMATEUR_JS). Written against
 *  the slice of Leaflet that vibemapgl-compat.js also answers (polyline + dashArray, marker + divIcon). ES5; no
 *  backticks, no backslashes, no template holes, no closing script tag.
 *    var h = meshRouteDraw(map, L, route);   // route = meshRoute(...) — lights tick by tick (300 ms), then holds
 *    h.clear();                              // gone
 *  JOINING LINES (Stuart 11-26; ★★ beta98 ONE CHAIN): node → relay 1 → … → receiver, each segment as its hop lights:
 *  solid between known hops; dashed to and from a LIKELY hop (its badge "2 likely", outlined); dotted and dimmer across
 *  relays that cannot be placed; a small arrowhead mid-segment pointing on. HEARD BY uses the same drawing (badges
 *  "×14"). Nothing from the air reaches HTML here: badges are numbers / our own short text (filtered), the rest geometry. */
export const MESH_ROUTE_JS = `
function meshRouteDraw(map,L,rt){
  var layers=[],timers=[],dead=false,COL='#ffd34d';
  var reduce=false;try{reduce=!!(window.matchMedia&&window.matchMedia('(prefers-reduced-motion: reduce)').matches);}catch(e){}
  var STEP=reduce?0:300;
  function num(v){v=Number(v);return isFinite(v)?v:0;}
  function ll(p){return (p&&p.length===2)?[num(p[0]),num(p[1])]:null;}
  function add(l){if(dead)return l;try{l.addTo(map);layers.push(l);}catch(e){}return l;}
  function merc(p){var r=Math.PI/180;return [p[1]*r,Math.log(Math.tan(Math.PI/4+Math.max(-1.5,Math.min(1.5,p[0]*r))/2))];}
  function col(c){return (typeof c==='string'&&/^#[0-9a-f]{6}$/i.test(c))?c:COL;}
  function arrow(a,b,dim,c){var A=merc(a),B=merc(b);var ang=Math.atan2(-(B[1]-A[1]),B[0]-A[0])*180/Math.PI;
    var html='<svg width="12" height="12" viewBox="0 0 12 12" style="display:block;transform:rotate('+ang.toFixed(1)+'deg);opacity:'+(dim?0.5:1)+'"><path d="M2 2 L10 6 L2 10 Z" fill="'+c+'" stroke="#1a1200" stroke-width="1"/></svg>';
    add(L.marker([(a[0]+b[0])/2,(a[1]+b[1])/2],{icon:L.divIcon({className:'vmr-ar',html:html,iconSize:[12,12],iconAnchor:[6,6]}),interactive:false,keyboard:false}));}
  function seg(s){var a=ll(s.a),b=ll(s.b);if(!a||!b)return;var c=col(s.col);var st={color:c,weight:s.gap?2:3,opacity:s.gap?0.6:0.95,fill:false};
    if(s.gap)st.dashArray='2 7';else if(s.dash)st.dashArray='8 6';
    add(L.polyline([a,b],st));arrow(a,b,!!s.gap,c);}
  function badge(m){var p=ll(m.p);if(!p)return;
    var tx=(m.x!=null)?String(m.x).replace(/[^0-9a-z ×?]/gi,'').slice(0,12):String(Math.round(num(m.i)));if(m.g)tx+=' likely';
    var w=Math.max(18,8+tx.length*6.2),c=col(m.col);
    var html='<span style="display:block;white-space:nowrap;min-width:16px;height:16px;padding:0 4px;box-sizing:border-box;border-radius:8px;background:'+(m.g?'#1a1200':c)+';color:'+(m.g?c:'#111')+';border:'+(m.g?'1.5px dashed '+c:'0')+';font:700 10px/'+(m.g?'13px':'16px')+' ui-monospace,Menlo,Consolas,monospace;text-align:center;box-shadow:0 0 0 1.5px #0b1420">'+tx+'</span>';
    add(L.marker(p,{icon:L.divIcon({className:'vmr-bd',html:html,iconSize:[w,16],iconAnchor:[w/2,m.dn?-8:24]}),interactive:false,keyboard:false}));}
  var segs=(rt&&rt.seg)||[],marks=(rt&&rt.marks)||[],n=Math.min(70,Math.max(1,Math.round(num(rt&&rt.ticks))));
  function tick(t){if(dead)return;var i;for(i=0;i<segs.length&&i<600;i++)if(segs[i].t===t)seg(segs[i]);for(i=0;i<marks.length&&i<400;i++)if(marks[i].t===t)badge(marks[i]);}
  /* the view: the WHOLE PATH (rt.fit — meshRouteFit), a moment after the press so it follows (and replaces) the layer's
   *  own fly to the node; one glide, then the person's */
  var fit=[],fi;for(fi=0;fi<((rt&&rt.fit)||[]).length&&fi<200;fi++){var fp=ll(rt.fit[fi]);if(fp)fit.push(fp);}
  if(fit.length>1&&map.flyToBounds&&L.latLngBounds)timers.push(setTimeout(function(){if(dead)return;
    try{var pd={x:48,y:48};map.flyToBounds(L.latLngBounds(fit),{paddingTopLeft:pd,paddingBottomRight:pd,maxZoom:11,duration:reduce?0:0.8});}catch(e){console.error('mesh route fit',e);}},60));
  for(var t=1;t<=n;t++)(function(t){if(!STEP||t===1)tick(t);else timers.push(setTimeout(function(){tick(t);},(t-1)*STEP));})(t);
  return {clear:function(){dead=true;for(var q=0;q<timers.length;q++)clearTimeout(timers[q]);timers=[];
    for(var k=0;k<layers.length;k++){try{layers[k].remove();}catch(e){}}layers=[];}};
}
`;
