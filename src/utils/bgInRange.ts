/**
 * ★★★ b101-setup-parity (Stuart 12-05: "The setup screens need full feature parity regardless if on the phone tv or web")
 * DECODE EVERYTHING IN RANGE — the Setup page's PURE logic (vibe_setup_page.h, b101-bg-in-range), for the phone's own server
 * screen (components/BgInRangeSetup.tsx). ONE RULE, TWO READERS: every function below is the page's, word for word (the
 * page is an inline script in a C++ header, so it cannot import this file); scripts/test_bg_in_range_native.ts lifts the
 * page's copies out of vibe_setup_page.h and runs both on the same inputs — an edit to one that is not made to the other
 * FAILS there. The plan itself is the SERVER's (vibe_bg_everything.h build): GET /vibeserver/bgplan on the page, the same
 * planner through JNI on the phone (LocalSdrShim::bgPlanJson — the screen is drawn while the server is stopped).
 *
 * Saved inside bgDecode as everything / skip / famCentre / famRate (services/bgDecode.ts carries them in `keep`) and
 * lockedWait (the model's own) — exactly what the page saves.
 */
/* eslint-disable */
export const BG_FAM_ROWS: Record<string, string[]> = { dsc: ["dec_dsc"], navtex: ["dec_navtex"], band: ["dec_ft8band", "dec_cwskim", "dec_rttyskim", "dec_pskskim", "dec_jtty"],
                      ft8: ["dec_ft8band"], ft4: [], wspr: [], fst4: [], js8: [], ft2: [], jtty: ["dec_jtty"], psk: ["dec_pskskim"],
                      q65: [], msk144: [], cw: ["dec_cwskim"], rttyham: ["dec_rttyskim"],
                      hfdl: ["dec_hfdl"], wefax: ["dec_wefax"], rtty: ["dec_rtty"], ndb: ["dec_ndb"], sstv: ["dec_sstv"], aprs: [] };
export const BG_MODE_FAMS: string[] = ["ft8", "ft4", "wspr", "fst4", "js8", "ft2", "jtty", "psk", "q65", "msk144", "cw", "rttyham"];
export const BG_FAM_NAMES: Record<string, string> = { dsc: "DSC", navtex: "NAVTEX", hfdl: "HFDL", wefax: "WEFAX", rtty: "Weather RTTY", ndb: "NDB skimmer", sstv: "SSTV",
                       aprs: "APRS", band: "All band skimmers" };
export const BG_BAND_ORDER: string[] = ["2200m", "630m", "160m", "80m", "60m", "40m", "30m", "20m", "17m", "15m", "12m", "10m", "6m", "4m", "2m", "70cm", "23cm"];
export function bgInRangeFlow(ctx: any): any {
  const c = ctx || {};
  const drv = String(c.driver || "");
  if (drv === "icom") return { show: false, ask: "" };
  if (c.locked) {
    const rate = Number(c.lockRate) > 0 ? Number(c.lockRate) : Number(c.rate) || 0;
    return { show: true, centreRO: true, centre: Number(c.lockFreqHz) || 0, rateRO: true, rate,
             rateWhy: "the locked range’s span — set under This radio’s hardware", ask: "locked" };
  }
  const fixed = !!c.rateFixed || drv === "airspyhf";
  const rateRO = !!c.rateLock || fixed;
  const rate = rateRO ? Number(c.rate) || 0 : (Number(c.famRate) > 0 ? Number(c.famRate) : Number(c.rate) || 0);
  return { show: true, centreRO: false, centre: Number(c.famCentre) || 0, rateRO, rate,
           rateWhy: c.rateLock ? "the rate is locked under This radio’s hardware" : fixed ? "an Airspy HF+ keeps its own rate — background decoding never changes it" : "",
           ask: "inrange" };
}
export function bgSkipHas(skip: any, fam: any, key: any): any {
  const s = skip || [];
  if (s.indexOf(key) >= 0 || s.indexOf(fam + ":*") >= 0) return true;
  if (BG_MODE_FAMS.indexOf(fam) >= 0) { const b = String(key).split(":")[1]; if (s.indexOf("band:*") >= 0 || (b && s.indexOf("band:" + b) >= 0)) return true; }
  return false;
}
export function bgItemOn(skip: any, cat: any, it: any): any { return !bgSkipHas(skip, cat.id, it.k); }
export function bgItemSet(skip: any, cat: any, key: any, on: any): any {
  const items = (cat && cat.items) || [];
  let s = (skip || []).slice();
  if (on) {
    if (s.indexOf(cat.id + ":*") >= 0) {   // ★ the group was off as one key: every OTHER member stays off, one by one
      s = s.filter((k: any) => k !== cat.id + ":*");
      for (const it of items) if (it.k !== key && s.indexOf(it.k) < 0) s.push(it.k);
    }
    return s.filter((k: any) => k !== key);
  }
  if (s.indexOf(key) < 0) s.push(key);
  // ★ every member off: one key for the group
  if (items.length && items.every((it: any) => s.indexOf(it.k) >= 0 || s.indexOf(cat.id + ":*") >= 0)) {
    s = s.filter((k: any) => !items.some((it: any) => it.k === k));
    if (s.indexOf(cat.id + ":*") < 0) s.push(cat.id + ":*");
  }
  return s;
}
export function bgGroupSet(skip: any, cat: any, on: any): any {
  const items = (cat && cat.items) || [];
  const inKeys = items.filter((it: any) => it.in).map((it: any) => it.k);
  let s = (skip || []).slice();
  if (on) {
    if (s.indexOf(cat.id + ":*") >= 0) {   // ★ off as one key: the members outside the range stay off, one by one
      s = s.filter((k: any) => k !== cat.id + ":*");
      for (const it of items) if (!it.in && s.indexOf(it.k) < 0) s.push(it.k);
    }
    return s.filter((k: any) => inKeys.indexOf(k) < 0);
  }
  if (items.length && items.every((it: any) => it.in)) return s.filter((k: any) => !items.some((it: any) => it.k === k) && k !== cat.id + ":*").concat([cat.id + ":*"]);
  if (s.indexOf(cat.id + ":*") >= 0) return s;
  for (const k of inKeys) if (s.indexOf(k) < 0) s.push(k);
  return s;
}
export function bgStationSet(skip: any, cat: any, station: any, on: any): any {
  let s = (skip || []).slice();
  for (const it of (cat.items || [])) if (it.in && Array.isArray(it.s) && it.s.indexOf(station) >= 0) s = bgItemSet(s, cat, it.k, on);
  return s;
}
export function bgGroupState(skip: any, cat: any, station?: any): any {
  const items = ((cat && cat.items) || []).filter((it: any) => it.in && (!station || (Array.isArray(it.s) && it.s.indexOf(station) >= 0)));
  const nOn = items.filter((it: any) => bgItemOn(skip, cat, it)).length;
  return { nIn: items.length, nOn, all: items.length > 0 && nOn === items.length };
}
export function bgStationsOf(cat: any): any {
  const out = [];
  for (const it of (cat.items || [])) if (it.in && Array.isArray(it.s)) for (const st of it.s) if (out.indexOf(st) < 0) out.push(st);
  return out;
}
export function bgLowEnd(bench: any, cost: any): any {
  if (!bench || !Array.isArray(bench.rows) || !bench.rows.length) return null;
  const cores = Number(bench.cores) || 0;
  const rec = Number(bench.decoders && bench.decoders.recommend) || 0;
  if (cost && cost.notRec) return { low: true, why: "by its benchmark this box is short of CPU for what is ticked" };
  if (cores > 0 && cores <= 2) return { low: true, why: "by its benchmark this box has " + cores + " core" + (cores === 1 ? "" : "s") };
  if (rec > 0 && rec < 8) return { low: true, why: "by its benchmark this box runs about " + rec + " decoders at once" };
  return { low: false, why: "" };
}
export function bgAskAdviceText(low: any, kind: any): any {
  const wait = kind === "locked" ? "waiting until listeners leave" : "leaving this unticked";
  if (low === null) return "Not measured yet: run the quick benchmark (Server → Performance). On a low-end box (a Pi or similar) " + wait + " is recommended — it saves CPU for listeners.";
  if (low.low) return "Recommended here: " + wait + " — " + low.why + ", and it saves CPU for listeners.";
  return "This box has room by its benchmark — either works; listeners always come first for the CPU.";
}
export function bgPlanCost(cats: any, bench: any, slots: any, vfosTotal?: any): any {
  const rows = (bench && bench.rows) || [];
  const rowPct = (id: string) => { const r = rows.find((x: any) => x && x.id === id); return r && r.grade !== "none" && Number(r.pct) >= 0 ? Number(r.pct) : null; };
  let corePct = 0, measured = false, decoders = 0, vfos = 0;
  for (const c of (cats || [])) {
    if (!c || !(c.decoders > 0)) continue;
    decoders += c.decoders; vfos += c.vfos || 0;
    let per = 0, any = false;
    for (const rid of (BG_FAM_ROWS[c.id] || [])) { const v = rowPct(rid); if (v != null) { per += v; any = true; } }
    if (any) { measured = true; corePct += per * c.decoders; }
  }
  if (vfosTotal >= 0 && vfosTotal !== undefined && vfosTotal !== null) vfos = vfosTotal;
  const cores = Math.max(1, Number(bench && bench.cores) || 1);
  const budget = 70 * Math.max(1, cores - 1);
  const machinePct = corePct / cores;
  const slotsShort = slots > 0 && vfos > slots;
  const tooHot = measured && corePct > budget;
  const bits = [];
  if (tooHot) bits.push("by the benchmark’s figures it needs about " + Math.round(corePct) + "% of one core, and this box keeps about "
    + Math.round(budget) + "% (" + cores + " core" + (cores === 1 ? "" : "s") + ", one left for the radio) for decoders");
  if (slotsShort) bits.push("it needs " + vfos + " decoder slots and this server has " + slots + " — the lowest-ranked wait");
  return { measured, corePct, machinePct, budget, cores, decoders, vfos, notRec: tooHot || slotsShort,
           reason: bits.length ? "Not recommended on this box: " + bits.join("; ") + ". It still runs if you choose it." : "" };
}
export function bgBandRows(cats: any): any {
  const rows = [];
  for (const c of cats) for (const it of (c.items || [])) {
    if (!it.in) continue;
    const b = String(it.k).split(":")[1];
    if (b && rows.indexOf(b) < 0) rows.push(b);
  }
  return rows.sort((a, b) => BG_BAND_ORDER.indexOf(a) - BG_BAND_ORDER.indexOf(b));
}
export function bgBandRowState(skip: any, cats: any, band: any): any {
  let nIn = 0, nOn = 0;
  for (const c of cats) for (const it of (c.items || [])) if (it.in && it.k === c.id + ":" + band) { nIn++; if (bgItemOn(skip, c, it)) nOn++; }
  return { nIn, nOn, all: nIn > 0 && nOn === nIn };
}
export function bgBandRowSet(skip: any, cats: any, band: any, on: any): any {
  let s = (skip || []).slice();
  for (const c of cats) for (const it of (c.items || [])) if (it.in && it.k === c.id + ":" + band) s = bgItemSet(s, c, it.k, on);
  return s;
}
export function bgAllSet(skip: any, cats: any, on: any): any { let s = (skip || []).slice(); for (const c of cats) s = bgGroupSet(s, c, on); return s; }
