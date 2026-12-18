/** ★ 12-17 (dev) the frame gate's own story, for vibesdr://dev/gate's file — last values win, events counted. */
export function gateDiag(o: Record<string, unknown>): void {
  const g = globalThis as unknown as { __vibeGateDiag?: Record<string, unknown> };
  const d = g.__vibeGateDiag ?? (g.__vibeGateDiag = {});
  for (const [k, v] of Object.entries(o)) d[k] = v;
  d.events = ((d.events as number) ?? 0) + 1;
}
