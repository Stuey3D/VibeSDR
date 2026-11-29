/**
 * wefaxCleanLive.ts — ★★ b100 the app's WEFAX CLEAN switch (Stuart 11-29: "in the gallery/live view for wefax a clean
 * button"). ONE choice for the live picture (DecoderImageCanvas) and the gallery (GalleryOverlay: the server's ?clean=1
 * copy) — remembered on this device, OFF until switched, like MAP OUTLINE (lrptOutlineLive.ts). The filter is
 * src/utils/wefaxClean.ts (shared with the web page and pixel-identical to the server's vibe_wefax_clean.h).
 */
import { useEffect, useState } from 'react';
import AsyncStorage from '@react-native-async-storage/async-storage';
import { CLEAN_PREF_KEY } from '../utils/wefaxClean';

let on = false;
let loaded = false;
const subs = new Set<(v: boolean) => void>();
const emit = () => { for (const f of subs) f(on); };
function load() {
  if (loaded) return;
  loaded = true;
  AsyncStorage.getItem(CLEAN_PREF_KEY).then((v) => { const n = v === '1'; if (n !== on) { on = n; emit(); } }).catch(() => {});
}
/** The switch now (the canvas's painting reads it at every line). */
export function wefaxCleanNow(): boolean { load(); return on; }
export function setWefaxClean(v: boolean) {
  if (v === on) return;
  on = v; emit();
  AsyncStorage.setItem(CLEAN_PREF_KEY, v ? '1' : '0').catch(() => {});
}
/** For a component: the switch and a toggle (re-renders when it changes anywhere). */
export function useWefaxClean(): { on: boolean; toggle: () => void } {
  const [v, setV] = useState(wefaxCleanNow());
  useEffect(() => { load(); subs.add(setV); setV(on); return () => { subs.delete(setV); }; }, []);
  return { on: v, toggle: () => setWefaxClean(!on) };
}
