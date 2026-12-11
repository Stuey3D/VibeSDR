import { useCallback, useEffect, useRef, useState } from 'react';
import { SERVERS_CHIP_AUTO_TUCK_MS, SERVERS_CHIP_INTRO_MS } from '../utils/serversChipCollapse';

/**
 * ★★ 12-10 the ServersChip's timed tuck (serversChipCollapse.ts). ★★ 12-11 (Stuart: "extremely easy to miss") THE ARRIVAL
 * (chipIntroPhase): the full button BREATHES for SERVERS_CHIP_INTRO_MS, then tucks to its tab, which breathes as long again,
 * then settles. Tappable throughout; a tap opens the menu and ends the arrival at once. While the menu is open nothing
 * tucks; when it closes the full button shows again (no breath) and tucks after SERVERS_CHIP_AUTO_TUCK_MS. Wire
 * `onExpandedChange` and `breathe` to the chip (it honours Reduce Motion: the same times, no pulse).
 */
export function useServersChipAutoTuck(): { compact: boolean; breathe: boolean; onExpandedChange: (open: boolean) => void } {
  const [compact, setCompact] = useState(false);
  const [breathe, setBreathe] = useState(true);
  const timers = useRef<Array<ReturnType<typeof setTimeout>>>([]);
  const clear = useCallback(() => { timers.current.forEach(clearTimeout); timers.current = []; }, []);
  const arm = useCallback(() => {
    clear();
    timers.current.push(setTimeout(() => setCompact(true), SERVERS_CHIP_AUTO_TUCK_MS));
  }, [clear]);
  useEffect(() => {
    timers.current.push(setTimeout(() => setCompact(true), SERVERS_CHIP_INTRO_MS));
    timers.current.push(setTimeout(() => setBreathe(false), 2 * SERVERS_CHIP_INTRO_MS));
    return clear;
  }, [clear]);
  const wasOpen = useRef(false);
  const onExpandedChange = useCallback((open: boolean) => {
    if (open) { wasOpen.current = true; clear(); setBreathe(false); return; }   // ★ a tap: straight to the settled chip
    if (!wasOpen.current) return;          // the mount's own "closed" report
    wasOpen.current = false;
    setCompact(false);                     // the full button again…
    arm();                                 // …for another 4 s
  }, [arm, clear]);
  return { compact, breathe, onExpandedChange };
}
