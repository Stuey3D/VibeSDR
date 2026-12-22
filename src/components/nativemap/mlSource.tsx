/**
 * mlSource.tsx — ★★★ 12-15 THE NATIVE MAPS' SOURCE AND LAYER, WITHOUT THE PER-RENDER WORK (measured: scripts/bench_native_maps_render.ts).
 *
 * MapLibre RN 11.5's GeoJSONSource is memo()'d, but its children (the Layers) and an onPress are new on every render, so the
 * memo never holds: EVERY render of a map ran JSON.stringify over EVERY source's data — the 900 sea areas, 10 000 spots, the
 * night — even when nothing had changed (React then compared the equal strings and sent nothing). Its Layer re-ran
 * transformStyle on every render too (useMemo keyed on a fresh props object) and sent each style object across again.
 *
 *  · Src: the data object's JSON is made ONCE per object (a WeakMap) — the maps already keep the same object while the
 *    drawing is the same (fcSig / keepSame / memo), so a re-render hands MapLibre the very same string: nothing is
 *    stringified, nothing crosses. A new object is stringified once, exactly as before.
 *    ★ RULE: a GeoJSON object handed to a map is never changed afterwards (build a new one) — every map already does so.
 *  · Lyr: Layer, re-rendered only when its props really change (small objects, compared by value) — the same style, the
 *    same filter = no transformStyle, nothing sent. A changed paint (the HFDL glow's breath) goes through as before.
 * Nothing drawn changes: the same strings and the same styles reach MapLibre.
 */
/* eslint-disable @typescript-eslint/no-explicit-any */
import React, { memo, useRef } from 'react';
import { GeoJSONSource, Layer } from '@maplibre/maplibre-react-native';
import { probeOn, probeSend, probeStringify } from '../../mapkit/mapProbe';
import { useFaceplateSettings } from '../../contexts/FaceplateContext';
import { frameRateCapHz } from '../../constants/faceplate';

const json = new WeakMap<object, string>();
/** the data's JSON, made once per object */
export function geoJsonOf(d: unknown): string {
  if (typeof d === 'string') return d;
  if (!d || typeof d !== 'object') return JSON.stringify(d ?? null);
  let s = json.get(d as object);
  if (s === undefined) { s = JSON.stringify(d); json.set(d as object, s); probeStringify(s.length); }
  return s;
}

type SrcProps = React.ComponentProps<typeof GeoJSONSource>;
export function Src(p: SrcProps): React.ReactElement {
  const data = geoJsonOf(p.data);
  const last = useRef<string | null>(null);
  if (probeOn() && last.current !== data) { last.current = data; probeSend(String(p.id ?? '?'), data.length); }
  return <GeoJSONSource {...p} data={data} />;
}

function same(a: unknown, b: unknown): boolean {
  if (a === b) return true;
  if (typeof a !== 'object' || typeof b !== 'object' || !a || !b) return false;
  if (Array.isArray(a) !== Array.isArray(b)) return false;
  const ka = Object.keys(a as object), kb = Object.keys(b as object);
  if (ka.length !== kb.length) return false;
  for (const k of ka) if (!same((a as any)[k], (b as any)[k])) return false;
  return true;
}
/** Layer's props compared by value (a layer's props are a few small objects) */
export function layerPropsSame(a: Record<string, unknown>, b: Record<string, unknown>): boolean {
  const ka = Object.keys(a), kb = Object.keys(b);
  if (ka.length !== kb.length) return false;
  for (const k of ka) if (!same(a[k], b[k])) return false;
  return true;
}
export const Lyr = memo(Layer as React.ComponentType<any>, layerPropsSame) as unknown as typeof Layer;

/** ★★★ 12-21 THE MAPS FOLLOW FRAME RATE (Stuart: "the map needs to run at the chosen frame rate so if the app is set to 30,
 *  30 — if it's set to auto, which on the Mac or iPhone is 120, then it should be at least 60"). Until now the setting never
 *  reached MapLibre (the Moto G35 map glided at 60 with 30 set). 30 → 30 · 60 → 60 · MAX → the panel's · AUTO → what AUTO
 *  runs at, never under 60 (the panel's own maximum until AUTO steps down). Every native map: Android setMaximumFps, iOS
 *  preferredFramesPerSecond. Always a number — the Android wrapper hands -1 straight to setMaximumFps. */
export function useMapFps(): number {
  const { settings, frameRateAutoHz, maxRefreshHz } = useFaceplateSettings();
  const panel = maxRefreshHz && maxRefreshHz > 0 ? maxRefreshHz : 60;
  switch (settings.frameRate) {
    case '30': return 30;
    case '60': return Math.min(60, panel);
    case 'max': return panel;
    default: return Math.min(panel, Math.max(60, frameRateCapHz(settings, frameRateAutoHz) || panel));
  }
}
