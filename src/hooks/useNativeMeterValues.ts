/**
 * ★★★ 12-17 THE NATIVE METER, READ BY JS ONLY WHILE SOMETHING ON SCREEN NEEDS IT (native-everything).
 * With the native meter on, SDRScreen no longer emits per-frame readings on the JS bus. A panel that is open only for
 * a while — AudioSheet's squelch rows — reads the native board once per display frame instead, and re-renders only
 * when the core published a new step (the seq moved). `enabled` false = no frames at all.
 */
import { useEffect, useState } from 'react';
import { meterBoard } from '../services/nativeMeter';
import type { MeterValues } from '../components/ControlsBar';

export function useNativeMeterValues(enabled: boolean): MeterValues | null {
  const [v, setV] = useState<MeterValues | null>(null);
  useEffect(() => {
    if (!enabled) return;
    let seq = -1, raf = 0, live = true;
    const tick = () => {
      if (!live) return;
      const b = meterBoard(seq);
      if (b === null) { if (seq !== -2) { seq = -2; setV(null); } }
      else if (b && typeof b === 'object') { seq = b.seq; setV(b as unknown as MeterValues); }
      raf = requestAnimationFrame(tick);
    };
    raf = requestAnimationFrame(tick);
    return () => { live = false; cancelAnimationFrame(raf); };
  }, [enabled]);
  return v;
}
