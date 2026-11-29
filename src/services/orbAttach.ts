/**
 * orbAttach.ts — ORBCOMM's attach parameters, in a small file of their own (b100 main.ts split, Stuart 11-29): the web
 * page's decoder code (and satellites.ts's waiting line) asks for them without carrying the whole ORBCOMM view (orbcomm.ts re-exports it — every caller
 * there is unchanged).
 */
/** The attach parameters: the pick's own (so the page JOINS its run), with "max_carriers" when one is set by hand. */
export function orbAttachParams(pick: Record<string, unknown> | null | undefined, maxCarriers: number): Record<string, unknown> {
  const p: Record<string, unknown> = { ...(pick ?? {}) };
  delete p.max_carriers;
  const k = Math.floor(maxCarriers);
  if (k >= 1 && k <= 6) p.max_carriers = k;
  return p;
}
/** The decoder's word before it has said anything. */
export const ORB_LISTENING = 'listening for ORBCOMM carriers';
