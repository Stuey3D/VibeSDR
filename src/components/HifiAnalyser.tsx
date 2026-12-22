import { useEffect, useMemo, useRef, useState } from 'react';
import { AppState, NativeEventEmitter, NativeModules, Platform, UIManager, View, requireNativeComponent, type LayoutChangeEvent } from 'react-native';
import { Canvas, Picture, Skia, createPicture, matchFont, type SkPicture } from '@shopify/react-native-skia';
import { useSharedValue } from 'react-native-reanimated';
import {
  SA_BANDS, SA_LABELS, SA_SEGS, LV_SEGS, LV_FLOOR, LV_TOP, hifiInit, hifiStep, saLit, saCap, lvLit, lvCap, segRgb, capRgb,
  paceInit, paceIn, paceOut,
} from '../utils/hifiAnalyser';
import { useMotionEffects } from '../contexts/FaceplateContext';

/**
 * HifiAnalyser — ★★ 12-10 THE TEF SCREEN'S HI-FI SPECTRUM ANALYSER + L/R METERS on the app (the web's tefUi drawSa, rule for rule —
 * feedback_tef_screen_vintage_hifi: "the big analyser + VU + dial ARE the appeal"; never shrunk). One row of L / R level
 * segments meeting in the middle, then two banks (LEFT, RIGHT) of 15 third-octave columns × 22 VFD segments, palette
 * coloured from 30 % up with dim ghosts for the unlit ones and peak-hold caps in the palette's top colour.
 * ★ Drawn as ONE Skia picture per frame into a shared value — the screen never re-renders for it. Native measures only
 *   while this is mounted, the app in the foreground (setAudioAnalyser).
 */
interface Props {
  height: number;
  /** the waterfall palette (256 × RGBA) — the web's segColour; null = the ink */
  lut: Uint8Array | null;
  /** the dial's ink 'r,g,b' (labels; segments without a palette) */
  ink: string;
}
type Bands = { l?: number[]; r?: number[]; pl?: number; pr?: number; t?: number };

const EMPTY_PIC: SkPicture = createPicture(() => {});
const FONT = matchFont({ fontFamily: Platform.select({ ios: 'Menlo', default: 'monospace' }), fontSize: 10, fontWeight: '600' });

/* ★★★ 12-22 NATIVE on iOS / the Mac (VibeHifiView, VibePowerModule.swift — Stuart: 1.7 W on the TEF screen, "the spectrum
 *  analyser and vu meter are still javascript"). The analyser feeds it on the native side; JS mounts it and passes the
 *  palette, the ink and calm — nothing per frame. The Skia version below stays only where the native view is absent. */
const hasHifi = (() => {
  if (Platform.OS !== 'ios') return false;
  try { return !!(UIManager as unknown as { hasViewManagerConfig?: (n: string) => boolean }).hasViewManagerConfig?.('VibeHifi') || !!UIManager.getViewManagerConfig?.('VibeHifi'); }
  catch { return false; }
})();
const NativeHifi = hasHifi
  ? requireNativeComponent<{ lut?: number[]; ink: string; calm: boolean; style?: object; pointerEvents?: 'none' }>('VibeHifi') : null;

export default function HifiAnalyser(props: Props) {
  const calm = !useMotionEffects();
  const lutArr = useMemo(() => (props.lut ? Array.from(props.lut) : []), [props.lut]);
  if (NativeHifi) {
    return (
      <View style={{ height: props.height }} accessibilityLabel="Audio spectrum analyser and left / right level meters">
        <NativeHifi lut={lutArr} ink={props.ink} calm={calm} style={{ flex: 1 }} pointerEvents="none" />
      </View>
    );
  }
  return <SkiaHifi {...props} />;
}

function SkiaHifi({ height, lut, ink }: Props) {
  const [w, setW] = useState(0);
  /* ★★ 12-10 NEVER null: Skia's <Picture> throws on a null picture at the first frame ("Invalid prop value for SkTextBlob"
   *  — its SkPicture converter's message) and took the whole TEF screen down on iOS build 615. Start with an empty one. */
  const pic = useSharedValue<SkPicture>(EMPTY_PIC);
  const st = useRef(hifiInit());
  const pacer = useRef(paceInit());
  const live = useRef({ w: 0, h: height, lut, ink });
  live.current = { w, h: height, lut, ink };
  const inkRgb = useMemo(() => ink.split(',').map((x) => Number(x) || 0) as [number, number, number], [ink]);
  const inkRef = useRef(inkRgb); inkRef.current = inkRgb;
  const calmRef = useRef(false); calmRef.current = !useMotionEffects();   // ★★ 12-12 Motion Effects off = calm bars

  useEffect(() => {
    const mod = NativeModules.VibePowerModule as { setAudioAnalyser?: (on: boolean) => void } | undefined;
    if (!mod?.setAudioAnalyser) return;
    const em = new NativeEventEmitter(NativeModules.VibePowerModule);
    // ★★ 12-12 paced, not latest-wins: each measure drawn at its place in the audio, one a frame (hifiAnalyser.ts paceIn)
    const sub = em.addListener('VibeAudioBands', (b: Bands) => {
      if (b?.l && b?.r) paceIn(pacer.current, { l: b.l, r: b.r, pl: b.pl ?? -200, pr: b.pr ?? -200 }, b.t, Date.now());
    });
    const set = (on: boolean) => mod.setAudioAnalyser!(on);
    set(AppState.currentState === 'active');
    const app = AppState.addEventListener('change', (s) => set(s === 'active'));
    // ~30 fps: the ballistics fall even when no new measure arrives (the web's rAF loop)
    const t = setInterval(() => {
      const { w: W, h: H, lut: L } = live.current;
      if (!W || AppState.currentState !== 'active') return;
      const now = Date.now();
      const m = paceOut(pacer.current, now);
      hifiStep(st.current, m ? [m.l, m.r] : null, m ? [m.pl, m.pr] : null, now, calmRef.current);
      pic.value = draw(st.current, W, H, L, inkRef.current);
    }, 33);
    return () => { clearInterval(t); sub.remove(); app.remove(); set(false); };
  }, []);   // eslint-disable-line react-hooks/exhaustive-deps

  return (
    <View style={{ height }} onLayout={(e: LayoutChangeEvent) => setW(Math.round(e.nativeEvent.layout.width))}
          accessibilityLabel="Audio spectrum analyser and left / right level meters">
      {w > 0 && (
        <Canvas style={{ width: w, height }}>
          <Picture picture={pic as never} />
        </Canvas>
      )}
    </View>
  );
}

function draw(s: ReturnType<typeof hifiInit>, w: number, h: number, lut: Uint8Array | null, ink: [number, number, number]): SkPicture {
  return createPicture((c) => {
    const p = Skia.Paint();
    const fill = (rgb: [number, number, number], a: number) => { p.setColor(Skia.Color(`rgba(${rgb[0]},${rgb[1]},${rgb[2]},${a})`)); return p; };
    const gap = 24, labH = 18, lvTop = 3, lvRowH = 12;
    const bankW = (w - gap - 16) / 2;
    const lvSegW = bankW / LV_SEGS, lvFillW = Math.max(2, lvSegW * 0.72), lvScale = lvTop + lvRowH + 11;
    const lvX = (ch: number, f: number) => (ch ? w - 8 - f * bankW : 8 + f * bankW);
    const cap = capRgb(lut, ink);
    const text = (t: string, x: number, y: number, a: number, align: 'l' | 'c' | 'r') => {
      const tw = FONT ? FONT.measureText(t).width : t.length * 6;
      const tx = align === 'l' ? x : align === 'r' ? x - tw : x - tw / 2;
      if (FONT) c.drawText(t, tx, y, fill(ink, a), FONT);
    };
    for (let ch = 0; ch < 2; ch++) {
      const lit = lvLit(s.lv[ch]), pseg = lvCap(s.lvPk[ch]);
      const segX = (k: number) => (ch ? lvX(1, k / LV_SEGS) - lvFillW : lvX(0, k / LV_SEGS));
      for (let k = 0; k < LV_SEGS; k++) {
        c.drawRect(Skia.XYWHRect(segX(k), lvTop, lvFillW, lvRowH), fill(segRgb(k / (LV_SEGS - 1), lut, ink), k < lit ? 1 : 0.11));
      }
      if (pseg >= 0 && pseg >= lit - 1) c.drawRect(Skia.XYWHRect(segX(Math.min(LV_SEGS - 1, pseg)), lvTop, lvFillW, lvRowH), fill(cap, 1));
      text(ch ? 'RIGHT' : 'LEFT', lvX(ch, 0), lvScale, 0.75, ch ? 'r' : 'l');
      for (const d of [-36, -24, -12, -6]) text(String(d), lvX(ch, (d - LV_FLOOR) / (LV_TOP - LV_FLOOR)), lvScale, 0.55, 'c');
    }
    text('0', w / 2, lvScale, 0.55, 'c');
    const n = SA_BANDS.length, colW = bankW / n, barW = Math.max(3, colW * 0.68);
    const top = lvScale + 6, bottom = h - labH;
    const segH = (bottom - top) / SA_SEGS, segFill = Math.max(1.5, segH * 0.72);
    // ★ a phone's narrow columns: every 2nd / 3rd label, so they never overprint (the web shows this only ≥ 820 px wide)
    const every = colW >= 22 ? 1 : colW >= 12 ? 2 : 3;
    for (let ch = 0; ch < 2; ch++) {
      const x0 = 8 + ch * (bankW + gap);
      for (let i = 0; i < n; i++) {
        const cx = x0 + i * colW + (colW - barW) / 2;
        const lit = saLit(s.lvl[ch][i]), pSeg = saCap(s.pk[ch][i]);
        for (let k = 0; k < SA_SEGS; k++) {
          const y = bottom - (k + 1) * segH + (segH - segFill) / 2;
          c.drawRect(Skia.XYWHRect(cx, y, barW, segFill), fill(segRgb(k / (SA_SEGS - 1), lut, ink), k < lit ? 1 : 0.11));
        }
        if (pSeg >= 0 && pSeg >= lit - 1) {
          const y = bottom - (pSeg + 1) * segH + (segH - segFill) / 2;
          c.drawRect(Skia.XYWHRect(cx, y, barW, segFill), fill(cap, 1));
        }
        if (i % every === 0) text(SA_LABELS[i], cx + barW / 2, h - 5, 0.6, 'c');
      }
    }
  }, { width: w, height: h });
}
