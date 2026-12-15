/* mapbench mock of @maplibre/maplibre-react-native 11.5.2 — the JS side of the library kept AS IT IS, so its per-render work is
 * measured, and the native side replaced by counters (what would cross to native, and what native would re-apply):
 *  · GeoJSONSource: memo(); JSON.stringify(data) on every render it gets (the library's own line), the string handed to the
 *    native view. A "send" = the string differs from the one last committed (React's prop diff → Fabric → setReactData).
 *  · Layer: useMemo([props]) over mergeStyleProps + transformStyle + getNativeFilter — the library's real functions. A "layer
 *    prop cross" = reactStyle / filter a new object (React's diff sends it; native then deep-compares); "layer apply" = it
 *    really differs (native re-applies the style).
 *  · Map: counted per render (= the map component's renders: every one re-renders Map's children).
 *  · Images: a "send" = a new images object (native adds only the new names).
 * The counters live on globalThis.__mlProbe (reset by the runner). */
import React, { forwardRef, memo, useImperativeHandle, useLayoutEffect, useMemo, useRef, Children, cloneElement } from 'react';
import { transformStyle } from '../../../node_modules/@maplibre/maplibre-react-native/src/utils/StyleValue';
import { mergeStyleProps } from '../../../node_modules/@maplibre/maplibre-react-native/src/utils/convertStyleSpec';
import { getNativeFilter } from '../../../node_modules/@maplibre/maplibre-react-native/src/utils/getNativeFilter';

export interface Probe {
  mapRenders: number; srcRenders: number; stringify: number; strBytes: number; strMs: number;
  sends: Record<string, { n: number; bytes: number }>; layerStyle: number; layerCross: number; layerApply: number;
  imagesSends: number; imagesN: number; rasters: number; mapProps: Record<string, any> | null;
}
export function newProbe(): Probe {
  return { mapRenders: 0, srcRenders: 0, stringify: 0, strBytes: 0, strMs: 0, sends: {}, layerStyle: 0, layerCross: 0, layerApply: 0, imagesSends: 0, imagesN: 0, rasters: 0, mapProps: null };
}
const P = (): Probe => ((globalThis as any).__mlProbe ??= newProbe());

function NativeSrc(p: { id: string; data: string; children?: React.ReactNode }) {
  const last = useRef<string | null>(null);
  useLayoutEffect(() => {
    if (last.current !== p.data) {   // ★ string content compare — what React's diff does before Fabric gets the prop
      const s = (P().sends[p.id] ??= { n: 0, bytes: 0 });
      s.n++; s.bytes += p.data.length;
      last.current = p.data;
    }
  });
  return React.createElement('MLRNGeoJSONSource', { id: p.id }, p.children);
}
export const GeoJSONSource = memo(({ id, data, ref: _ref, ...props }: any) => {
  const pr = P(); pr.srcRenders++;
  let s: string;
  if (typeof data === 'string') s = data;
  else s = JSON.stringify(data);   // ★ counted by mapbench/hook.cjs
  const kids = props.children ? Children.map((Array.isArray(props.children) ? props.children : [props.children]).filter((c: any) => !!c), (c: any) => cloneElement(c, { source: id })) : null;
  return React.createElement(NativeSrc, { id, data: s }, kids);
});

function deepEq(a: any, b: any): boolean {
  if (a === b) return true;
  if (typeof a !== 'object' || typeof b !== 'object' || !a || !b) return false;
  if (Array.isArray(a) !== Array.isArray(b)) return false;
  const ka = Object.keys(a), kb = Object.keys(b);
  if (ka.length !== kb.length) return false;
  for (const k of ka) if (!deepEq(a[k], b[k])) return false;
  return true;
}
function NativeLayer(p: { id: string; reactStyle: unknown; filter: unknown }) {
  const last = useRef<{ s: unknown; f: unknown } | null>(null);
  useLayoutEffect(() => {
    const l = last.current;
    if (!l || l.s !== p.reactStyle || l.f !== p.filter) {
      P().layerCross++;
      if (!l || !deepEq(l.s, p.reactStyle) || !deepEq(l.f, p.filter)) P().layerApply++;
    }
    last.current = { s: p.reactStyle, f: p.filter };
  });
  return null;
}
export const Layer = ({ id, ...props }: any) => {
  const np = useMemo(() => {
    P().layerStyle++;
    const { paint, layout, style, filter } = props;
    return { filter: getNativeFilter(filter), reactStyle: transformStyle(mergeStyleProps(paint, layout, style) as any) };
  }, [props]);   // ★ the library's own dependency: a new props object every render
  return React.createElement(NativeLayer, { id, ...np });
};

export const Images = ({ images }: any) => {
  const last = useRef<unknown>(null);
  const nat = useMemo(() => { const r: Record<string, unknown> = {}; for (const [k, v] of Object.entries(images ?? {})) r[k] = v; return r; }, [images]);
  useLayoutEffect(() => { if (last.current !== nat) { P().imagesSends++; P().imagesN = Object.keys(nat).length; last.current = nat; } });
  return null;
};

export const Map = forwardRef((p: any, ref: any) => {
  const pr = P(); pr.mapRenders++; pr.mapProps = p;
  useImperativeHandle(ref, () => ({
    getViewState: async () => ({ center: [0, 50], zoom: 4 }),
    queryRenderedFeatures: async () => [],
    showAttribution: async () => {},
  }));
  return React.createElement('MLRNMap', null, p.children);
});
export const Camera = forwardRef((_p: any, ref: any) => {
  useImperativeHandle(ref, () => ({ easeTo() {}, jumpTo() {}, flyTo() {}, zoomTo() {}, fitBounds() {} }));
  return null;
});
export type CameraRef = any;
export type MapRef = any;
