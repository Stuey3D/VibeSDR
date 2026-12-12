/**
 * useRadioDnsProg — the RadioDNS programme on air for one receiver's tuned FM station (services/radioDnsProg.ts), as React
 * state. Feed it the station each render; null = not on broadcast FM. `enabled` false = no watcher, no requests, null out.
 * ★ 12-12 ready for OWRX's display (not designed yet — OWRX_RADIODNS_PROG); FM-DX runs its own watcher in TunerScreen.
 */
import { useEffect, useRef, useState } from 'react';
import { RadioDnsProgWatcher, type ProgInfo, type ProgInput } from '../services/radioDnsProg';

export function useRadioDnsProg(input: ProgInput | null, enabled: boolean): ProgInfo | null {
  const [prog, setProg] = useState<ProgInfo | null>(null);
  const watch = useRef<RadioDnsProgWatcher | null>(null);
  useEffect(() => {
    if (!enabled) return;
    let live = true;
    const w = new RadioDnsProgWatcher((p) => { if (live) setProg(p); });
    watch.current = w;
    return () => { live = false; w.stop(); watch.current = null; setProg(null); };
  }, [enabled]);
  // ★ Keyed on the parts that matter, so a re-render with the same station asks the watcher nothing new.
  const key = input ? `${input.pi ?? ''}|${input.sure !== false}|${input.ecc ?? ''}|${input.stationIso ?? ''}|${input.receiverIso ?? ''}|${input.freqHz}` : '';
  useEffect(() => { watch.current?.update(input); }, [key, enabled]);   // eslint-disable-line react-hooks/exhaustive-deps
  return enabled ? prog : null;
}
