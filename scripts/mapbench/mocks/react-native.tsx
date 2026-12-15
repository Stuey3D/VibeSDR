/* mapbench mock of react-native: host components as plain elements; just enough API for the map components. */
import React from 'react';
const host = (name: string) => { const C = React.forwardRef((p: any, ref: any) => React.createElement(name, { ...p, ref })); C.displayName = name; return C; };
export const View = host('View');
export const Text = host('Text');
export const ScrollView = host('ScrollView');
export const Pressable = host('Pressable');
export const Image: any = host('Image');
Image.resolveAssetSource = (s: any) => (typeof s === 'object' && s ? { uri: s.uri ?? 'asset', scale: s.scale ?? 1 } : { uri: 'asset:' + s, scale: 1 });
export const StyleSheet = { create: <T,>(x: T) => x, absoluteFill: { position: 'absolute', left: 0, right: 0, top: 0, bottom: 0 }, absoluteFillObject: {}, flatten: (x: any) => x, hairlineWidth: 0.5 };
export const PixelRatio = { get: () => 2, roundToNearestPixel: (x: number) => x };
export const Platform = { OS: 'ios', Version: '18', isPad: false, select: (o: any) => (o.ios !== undefined ? o.ios : o.default) };
export const Linking = { openURL: async () => {} };
export const useWindowDimensions = () => ({ width: 1400, height: 900, scale: 2, fontScale: 1 });
export const Dimensions = { get: () => ({ width: 1400, height: 900, scale: 2, fontScale: 1 }), addEventListener: () => ({ remove() {} }) };
type AppStateStatus = 'active' | 'background' | 'inactive';
const asSubs = new Set<(s: AppStateStatus) => void>();
export const AppState = {
  currentState: 'active' as AppStateStatus,
  addEventListener: (_t: string, fn: (s: AppStateStatus) => void) => { asSubs.add(fn); return { remove() { asSubs.delete(fn); } }; },
};
(globalThis as any).__setAppState = (s: AppStateStatus) => { AppState.currentState = s; for (const f of asSubs) f(s); };
export const NativeModules: any = {};
export const InteractionManager = { runAfterInteractions: (fn: () => void) => { fn(); return { cancel() {} }; } };
export function processColor(c: unknown): number | null { if (typeof c !== 'string') return null; let h = 0; for (let i = 0; i < c.length; i++) h = (h * 31 + c.charCodeAt(i)) | 0; return h >>> 0; }
export function findNodeHandle() { return 1; }
export const UIManager = {};
export const TurboModuleRegistry = { get: () => null, getEnforcing: () => ({}) };
export function codegenNativeComponent(name: string) { return name; }
export default { View, Text, Image, StyleSheet, Platform };
