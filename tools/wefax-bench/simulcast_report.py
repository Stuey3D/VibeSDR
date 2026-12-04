#!/usr/bin/env python3
"""simulcast_report.py — the markdown summary of a simulcast bench run (V12 b101, 12-04).

  simulcast_report.py --manifest M --run OUTDIR [--steps STEPSDIR] [--radar radar_events.json] > report.md

Reads OUTDIR/pairs.csv + bands.csv (simulcast_bench.py score) and, when given, STEPSDIR/repair.csv + blanktail.csv
(simulcast_steps.py run). The clean-up comparisons are SNR-MATCHED inside one pair: a band where the copy's radar canceller
(or tracker) was engaged is compared with the same pair's bands where it was not, whose copy SNR and reference SNR are both
within ±1.5 dB of it — so a fade on either path is not blamed on the clean-up.
"""
from __future__ import annotations

import argparse
import collections
import csv
import json
import os
import statistics as st

F = lambda v: float(v) if v not in ("", None) else None


def rows(path):
    return list(csv.DictReader(open(path))) if os.path.exists(path) else []


def med(xs):
    xs = [x for x in xs if x is not None]
    return st.median(xs) if xs else None


def fmt(x, n=3):
    return "—" if x is None else f"{x:.{n}f}"


def matched(bands, flag, other):
    """For each band with `flag` set (and `other` clear), the SNR-matched controls in its own pair → paired deltas."""
    by = collections.defaultdict(list)
    for b in bands:
        by[(b["set"], b["khz"])].append(b)
    out = []
    for key, bs in by.items():
        on = [b for b in bs if b[flag] == "1" and b[other] == "0"]
        off = [b for b in bs if b[flag] == "0" and b[other] == "0" and b["corr"]]
        for b in on:
            if not b["corr"] or not b["t_snr"] or not b["r_snr"]:
                continue
            ts, rs = F(b["t_snr"]), F(b["r_snr"])
            ctl = [c for c in off if c["t_snr"] and c["r_snr"] and abs(F(c["t_snr"]) - ts) <= 1.5 and abs(F(c["r_snr"]) - rs) <= 1.5]
            if len(ctl) < 2:
                continue
            d = {"key": key, "t_snr": ts}
            for m in ("corr", "edge_f1", "thin", "speckle_ppm"):
                cv = med([F(c[m]) for c in ctl])
                if F(b[m]) is not None and cv is not None:
                    d[m] = F(b[m]) - cv
            out.append(d)
    return out


def matched_global(bands, flag, other):
    """As matched(), but the controls come from ANY pair of the same station (other days' copies of the same schedule):
    copy SNR within ±1 dB, reference SNR within ±2 dB, neither clean-up engaged. For a clean-up that is on for a whole chart."""
    pool = collections.defaultdict(list)
    for b in bands:
        if b[flag] == "0" and b[other] == "0" and b["corr"] and b["t_snr"] and b["r_snr"]:
            pool[b["station"]].append(b)
    out = []
    for b in bands:
        if b[flag] != "1" or b[other] != "0" or not b["corr"] or not b["t_snr"] or not b["r_snr"]:
            continue
        ts, rs = F(b["t_snr"]), F(b["r_snr"])
        ctl = [c for c in pool[b["station"]] if abs(F(c["t_snr"]) - ts) <= 1 and abs(F(c["r_snr"]) - rs) <= 2]
        if len(ctl) < 5:
            continue
        d = {"key": (b["set"], b["khz"]), "t_snr": ts}
        for m in ("corr", "edge_f1", "thin", "speckle_ppm"):
            cv = med([F(c[m]) for c in ctl])
            if F(b[m]) is not None and cv is not None:
                d[m] = F(b[m]) - cv
        out.append(d)
    return out


def summarise_deltas(ds, label):
    if not ds:
        return f"| {label} | 0 | — | — | — | — | — |\n"
    n = len(ds)
    pairs = len({d["key"] for d in ds})
    worse = sum(1 for d in ds if d.get("corr", 0) < -0.02) / n
    return (f"| {label} | {n} ({pairs} copies) | {fmt(med([d.get('corr') for d in ds]))} | {fmt(med([d.get('edge_f1') for d in ds]))} | "
            f"{fmt(med([d.get('thin') for d in ds]))} | {fmt(med([d.get('speckle_ppm') for d in ds]), 0)} | {worse:.0%} |\n")


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--manifest", required=True)
    ap.add_argument("--run", required=True)
    ap.add_argument("--steps")
    ap.add_argument("--radar")
    a = ap.parse_args()
    man = json.load(open(a.manifest))
    pairs = rows(os.path.join(a.run, "pairs.csv"))
    bands = rows(os.path.join(a.run, "bands.csv"))
    o = []
    # ── 1. the sets ──
    sets = man["sets"]
    o.append(f"## Sets\n\n{len(sets)} simultaneous sets in the manifest ({sum(len(s['copies']) for s in sets)} copies), "
             f"{min(s['ref'][:8] for s in sets)} … {max(s['ref'][:8] for s in sets)}.\n\n")
    o.append("| station | sets of 2 | sets of 3+ | copies scored | reference − copy SNR, median (range) dB |\n|---|---|---|---|---|\n")
    bystn = collections.defaultdict(list)
    for s in sets:
        bystn[s["station"]].append(s)
    for stn, ss in sorted(bystn.items()):
        spread = []
        for s in ss:
            ref = next(c for c in s["copies"] if c["role"] == "ref")
            for c in s["copies"]:
                if c["role"] == "test" and ref["snr"] is not None and c["snr"] is not None:
                    spread.append(ref["snr"] - c["snr"])
        o.append(f"| {stn} | {sum(len(s['copies']) == 2 for s in ss)} | {sum(len(s['copies']) >= 3 for s in ss)} | {len(spread)} | "
                 f"{fmt(med(spread), 1)} ({fmt(min(spread), 1) if spread else '—'} … {fmt(max(spread), 1) if spread else '—'}) |\n")
    # ── 2. the pairs ──
    o.append("\n## Every copy against its reference\n\n")
    o.append("| set | ref kHz (dB) | copy kHz (dB) | lines | corr | edge F1 | thin | speckle ppm | dropouts | dx0 px | slant px/1000 | canceller / tracker rows |\n"
             "|---|---|---|---|---|---|---|---|---|---|---|---|\n")
    for p in pairs:
        o.append(f"| {p['set']} | {p['ref_khz']} ({p['ref_snr']}) | {p['khz']} ({p['snr']}) | {p['h']} | {p['corr']} | {p['edge_f1']} | "
                 f"{p['thin']} | {p['speckle_ppm']} | {p['dropouts']} | {p['dx0']} | {p['slant']} | {p['rad_rows']} / {p['trk_rows']} |\n")
    # corr vs copy SNR
    o.append("\n### Agreement against the copy's SNR (all pairs)\n\n| copy SNR | n | median corr | median edge F1 | median thin |\n|---|---|---|---|---|\n")
    bins = [(-99, 0), (0, 5), (5, 10), (10, 15), (15, 99)]
    for lo, hi in bins:
        ps = [p for p in pairs if p["snr"] and lo <= F(p["snr"]) < hi and p["corr"]]
        o.append(f"| {lo if lo > -99 else '<'} … {hi if hi < 99 else ''} dB | {len(ps)} | {fmt(med([F(p['corr']) for p in ps]))} | "
                 f"{fmt(med([F(p['edge_f1']) for p in ps]))} | {fmt(med([F(p['thin']) for p in ps]))} |\n")
    # ── 3. canceller / tracker ──
    o.append("\n## Clean-up rows against SNR-matched rows of the same copy\n\n"
             "Paired deltas (band minus the median of its controls); negative corr / edge / thin = worse, positive speckle = worse.\n\n"
             "| rows | bands | Δ corr | Δ edge F1 | Δ thin | Δ speckle ppm | bands worse (Δcorr < −0.02) |\n|---|---|---|---|---|---|---|\n")
    o.append(summarise_deltas(matched(bands, "t_rad", "t_trk"), "copy's radar canceller engaged"))
    o.append(summarise_deltas(matched(bands, "r_rad", "t_rad"), "reference's canceller engaged (copy clean)"))
    o.append(summarise_deltas(matched(bands, "t_trk", "t_rad"), "copy's tracking filter engaged"))
    o.append(summarise_deltas(matched(bands, "r_trk", "t_trk"), "reference's tracker engaged (copy not)"))
    o.append(summarise_deltas(matched_global(bands, "t_rad", "t_trk"), "canceller — controls from any day, same station"))
    o.append(summarise_deltas(matched_global(bands, "t_trk", "t_rad"), "tracker — controls from any day, same station"))
    # per copy for the canceller
    o.append("\n### Canceller bands by copy\n\n| copy | bands | Δ corr | Δ edge F1 |\n|---|---|---|---|\n")
    per = collections.defaultdict(list)
    for d in matched(bands, "t_rad", "t_trk") + [dict(x, key=(x["key"][0], "ref of " + x["key"][1])) for x in matched(bands, "r_rad", "t_rad")]:
        per[d["key"]].append(d)
    for k, ds in sorted(per.items()):
        o.append(f"| {k[0]} {k[1]} | {len(ds)} | {fmt(med([d.get('corr') for d in ds]))} | {fmt(med([d.get('edge_f1') for d in ds]))} |\n")
    # ── 4. alignment ──
    o.append("\n## Auto-alignment: do the copies of one chart end up with the same shift?\n\n"
             "| copy SNR | n | |dx0| ≤ 3 px | 3 … 20 px | > 20 px (split differently) | median |slant diff| px/1000 |\n|---|---|---|---|---|---|\n")
    for lo, hi in bins:
        ps = [p for p in pairs if p["snr"] and lo <= F(p["snr"]) < hi and p["dx0"]]
        if not ps:
            continue
        dx = [abs(F(p["dx0"])) for p in ps]
        o.append(f"| {lo if lo > -99 else '<'} … {hi if hi < 99 else ''} dB | {len(ps)} | {sum(x <= 3 for x in dx) / len(dx):.0%} | "
                 f"{sum(3 < x <= 20 for x in dx) / len(dx):.0%} | {sum(x > 20 for x in dx) / len(dx):.0%} | {fmt(med([abs(F(p['slant'])) for p in ps]), 2)} |\n")
    # ── 5. steps ──
    if a.steps:
        rep = rows(os.path.join(a.steps, "repair.csv"))
        if rep:
            o.append("\n## Bad-line repair re-run offline (changed rows only, before → after, against the reference)\n\n"
                     "| variant | copies changed | rows changed | median Δ corr | median Δ edge F1 | median Δ thin | copies better / worse (Δcorr ±0.01) |\n|---|---|---|---|---|---|---|\n")
            for v in dict.fromkeys(r["variant"] for r in rep):
                rs = [r for r in rep if r["variant"] == v and r["rows_changed"] not in ("", "0") and r["corr_before"] and r["corr_after"]]
                dc = [F(r["corr_after"]) - F(r["corr_before"]) for r in rs]
                de = [F(r["edge_after"]) - F(r["edge_before"]) for r in rs if r["edge_after"] and r["edge_before"]]
                dt = [F(r["thin_after"]) - F(r["thin_before"]) for r in rs if r["thin_after"] and r["thin_before"]]
                o.append(f"| {v} | {len(rs)} of {sum(r['variant'] == v for r in rep)} | {sum(int(r['rows_changed']) for r in rs)} | {fmt(med(dc))} | "
                         f"{fmt(med(de))} | {fmt(med(dt))} | {sum(x > 0.01 for x in dc)} / {sum(x < -0.01 for x in dc)} |\n")
        bt = rows(os.path.join(a.steps, "blanktail.csv"))
        if bt:
            cut = [r for r in bt if int(r["cut"]) < int(r["h"])]
            o.append(f"\n## Blank-tail cut (b101-wefax-white-tail rule) on every copy\n\n{len(bt)} pictures, {len(cut)} would be cut.\n\n")
            if cut:
                o.append("| set | kHz | role | lines | cut at | reference line there | reference content lines below the cut (false trim if > 0) |\n|---|---|---|---|---|---|---|\n")
                for r in cut:
                    o.append(f"| {r['set']} | {r['khz']} | {r['role']} | {r['h']} | {r['cut']} | {r['cut_ref_row']} | {r['ref_content_rows_below_cut']} |\n")
    # ── 6. radar log ──
    if a.radar and os.path.exists(a.radar):
        ev = json.load(open(a.radar))
        o.append("\n## Radar-canceller engagements in the server log, by station and frequency\n\n"
                 "| station | engagements | Hz (min … max) | |R| median | IQ power taken, dB median | held s, median |\n|---|---|---|---|---|---|\n")
        g = collections.defaultdict(list)
        for e in ev:
            g[e["station"]].append(e)
        for k, es in sorted(g.items(), key=lambda kv: -len(kv[1])):
            hz = [e["hz"] for e in es]
            o.append(f"| {k} | {len(es)} | {min(hz):.3f} … {max(hz):.3f} | {fmt(med([e['R'] for e in es]), 2)} | "
                     f"{fmt(med([e['db'] for e in es]), 1)} | {fmt(med([e['dur'] for e in es if e['dur'] is not None]), 0)} |\n")
    print("".join(o))


if __name__ == "__main__":
    main()
