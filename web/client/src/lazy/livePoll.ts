/**
 * ★★ 12-10 A LIVE READOUT'S REFRESH (the gallery's PSK REPORTER "currently sending" and AMATEUR SPOTS "decoding now"):
 * every `floorMs` at most (floored here, whatever is asked), ONLY while `alive()` (its tab open, the gallery open) and the
 * page is visible — hidden, nothing is asked until it is seen again; not alive, it stops for good. The caller's `get`
 * goes straight to this server over its own tunnel, never the directory Worker.
 */
export function startPoll<T>(paint: (j: T | null) => void, get: () => Promise<T | null>, alive: () => boolean, floorMs: number, everyMs = floorMs): () => void {
  const every = Math.max(floorMs, everyMs, 1000);
  let timer: ReturnType<typeof setTimeout> | null = null, stopped = false, busy = false, last = 0;
  const stop = () => { stopped = true; if (timer) clearTimeout(timer); timer = null; document.removeEventListener('visibilitychange', onVis); };
  const tick = async () => {
    timer = null;
    if (stopped) return;
    if (!alive()) { stop(); return; }
    if (document.hidden) return;   // ★ seen again → onVis
    busy = true; last = Date.now();
    const j = await get().catch(() => null);
    busy = false;
    if (stopped) return;
    if (!alive()) { stop(); return; }
    paint(j);
    if (!document.hidden) timer = setTimeout(tick, every);
  };
  const onVis = () => {
    if (stopped || document.hidden || timer || busy) return;
    timer = setTimeout(tick, Math.max(0, every - (Date.now() - last)));   // ★ the floor holds across a hide / show
  };
  document.addEventListener('visibilitychange', onVis);
  void tick();
  return stop;
}
