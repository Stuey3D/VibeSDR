import { useCallback, useEffect, useRef, useState } from 'react';
import { SERVERS_CHIP_AUTO_TUCK_MS } from '../utils/serversChipCollapse';

/**
 * ★★ 12-10 the ServersChip's timed tuck (serversChipCollapse.ts SERVERS_CHIP_AUTO_TUCK_MS): `compact` false on arrival —
 * the full button — then true after 4 s. While the chip's menu is open nothing tucks; when it closes the full button
 * shows again and the 4 s start over. Wire `onExpandedChange` to the chip.
 */
export function useServersChipAutoTuck(): { compact: boolean; onExpandedChange: (open: boolean) => void } {
  const [compact, setCompact] = useState(false);
  const timer = useRef<ReturnType<typeof setTimeout> | null>(null);
  const arm = useCallback(() => {
    if (timer.current) clearTimeout(timer.current);
    timer.current = setTimeout(() => { timer.current = null; setCompact(true); }, SERVERS_CHIP_AUTO_TUCK_MS);
  }, []);
  useEffect(() => { arm(); return () => { if (timer.current) clearTimeout(timer.current); }; }, [arm]);
  const wasOpen = useRef(false);
  const onExpandedChange = useCallback((open: boolean) => {
    if (open) { wasOpen.current = true; if (timer.current) { clearTimeout(timer.current); timer.current = null; } return; }
    if (!wasOpen.current) return;          // the mount's own "closed" report
    wasOpen.current = false;
    setCompact(false);                     // the full button again…
    arm();                                 // …for another 4 s
  }, [arm]);
  return { compact, onExpandedChange };
}
