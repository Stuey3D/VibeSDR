/* mapbench mock of nativemap/iconRaster: a picture per id is a short data: URI (the real one rasterises the SVG in Skia;
 *  the probe counts the calls — each one is a real rasterisation in the app). */
const P = () => (globalThis as any).__mlProbe;
const r = (id: string, scale: number) => { const p = P(); if (p) p.rasters++; return { uri: 'data:image/png;base64,' + id, scale }; };
export function acRaster(id: string, _svg: string, _rgb: string, _glow: boolean, scale: number) { return r(id, scale); }
export function itemRaster(sp: { id?: string } | any, scale: number, sel: boolean) { return r(String(sp?.id ?? 'it') + (sel ? '-s' : ''), scale); }
export function svgRaster(id: string, _svg: string, _w: number, _h: number, scale: number) { return r(id, scale); }
export async function assetAsData() { return null; }
