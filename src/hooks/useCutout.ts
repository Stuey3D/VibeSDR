/**
 * ★★ ANDROID: THE CAMERA CUT-OUT'S REAL RECTS for the edge tabs (Stuart 12-21, Moto G35 landscape, hole-punch on the
 *  RIGHT: the collapsed health and time tabs stuck out ~51 dp further than on the other side). Android's safe-area
 *  inset for a cut-out covers the whole edge; the hole-punch is a dot halfway down it. VibeCutoutModule.kt gives the
 *  cut-out's own rects (window dp) — the same input the iPhone Duo's reserved regions give edgeChipGeometry — and
 *  `barInset`, what is left of the right inset once the cut-out's share is taken out (a 3-button navigation bar).
 *  ★ Asked again whenever the window or the insets change: the 180° flip moves no window size, but it swaps the
 *    insets' sides, so it is caught. null on iOS, on Android before 9 and until the first answer: today's rule.
 */
import { useEffect, useState } from 'react';
import { NativeModules, Platform, useWindowDimensions } from 'react-native';
import { useSafeAreaInsets } from 'react-native-safe-area-context';

export interface Cutout { rects: { x: number; y: number; w: number; h: number }[]; barInset: number }

const M: { getCutout?(): Promise<any> } | undefined =
  Platform.OS === 'android' ? (NativeModules as any).VibeCutout : undefined;

export function useCutout(): Cutout | null {
  const [cut, setCut] = useState<Cutout | null>(null);
  const { width, height } = useWindowDimensions();
  const ins = useSafeAreaInsets();
  useEffect(() => {
    if (!M?.getCutout) return;
    let live = true;
    M.getCutout().then((b) => {
      if (!live || !b || !Array.isArray(b.rects)) return;
      const rects = b.rects.map((r: any) => ({ x: +r.x, y: +r.y, w: +r.w, h: +r.h }))
        .filter((r: any) => [r.x, r.y, r.w, r.h].every(Number.isFinite) && r.w > 0 && r.h > 0);
      const safeRight = Number(b.safeRight) || 0;
      /* ★ TRUST ONLY A CONSISTENT ANSWER: a cut-out inset on the right with no rect on the right half is a phone
       *  misreporting — keep today's rule (the whole inset) rather than risk a tab under the camera. */
      if (safeRight > 0 && !rects.some((r: any) => r.x + r.w / 2 >= width / 2)) { setCut(null); return; }
      // the inset that is NOT the hole: a 3-button navigation bar, and a curved screen edge
      const barInset = Math.max(0, ins.right - safeRight) + Math.max(0, Number(b.waterfallRight) || 0);
      setCut((p) => (p && JSON.stringify(p) === JSON.stringify({ rects, barInset }) ? p : { rects, barInset }));
    }).catch(() => {});
    return () => { live = false; };
  }, [width, height, ins.left, ins.right, ins.top, ins.bottom]);
  return cut;
}
