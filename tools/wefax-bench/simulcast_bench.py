#!/usr/bin/env python3
"""simulcast_bench.py — the WEFAX SIMULCAST test set: find the sets, score every weaker copy against its reference, and
break the scores down by what the server's clean-up was doing (V12 b101, 12-04). The scorer is simulcast_score.py.

  simulcast_bench.py manifest --listing gallery-items.json --png DIR --out manifest.json
      Groups a gallery listing (a JSON list of gallery.json items, every page) into SIMULTANEOUS SETS: the same station,
      the same chart width, different frequencies, time spans (t … t + lines / 2 s at 120 lpm) overlapping by at least half
      of the shorter. Each set's REFERENCE is its strongest full copy (cq "a" among copies ≥ 80 % of the tallest). Every
      other copy is aligned to it; one that does not match (median block correlation < 0.15) leaves the set.
  simulcast_bench.py score --manifest manifest.json --png DIR --out OUTDIR [--since YYYYMMDD]
      Scores every copy against its reference → OUTDIR/pairs.csv (one row a copy), OUTDIR/bands.csv (32 reference lines a
      row, with the copy's and the reference's strip SNR and clean-up bits: rad = cq "ca" bit 0 the radar canceller,
      trk = bit 1 the tracking filter, each the majority over the band's lines).
"""
from __future__ import annotations

import argparse
import base64
import csv
import json
import os
import re
import sys

import numpy as np

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import simulcast_score as S  # noqa: E402

TITLE = re.compile(r"WEFAX · (.*) ([\d.]+) kHz · (\d+)×(\d+)")
BAND = 32


def ub(s: str | None) -> bytes:
    if not s:
        return b""
    return base64.urlsafe_b64decode(s + "=" * (-len(s) % 4))


def parse(item: dict):
    m = TITLE.match(item.get("title", ""))
    if not m:
        return None
    return m.group(1), float(m.group(2)), int(m.group(3)), int(m.group(4))


def copy_meta(i: dict) -> dict:
    st, fk, w, h = parse(i)
    cq = i.get("cq", {})
    return {"f": i["f"], "t": i["t"], "khz": fk, "w": w, "h": h, "snr": cq.get("a"), "snr_lo": cq.get("lo"), "snr_hi": cq.get("hi"),
            "ca": cq.get("ca"), "st": cq.get("st"), "rows": cq.get("rows", h), "ls": cq.get("ls", 0.0), "hz": i.get("hz")}


def group(items: list[dict]) -> list[dict]:
    """Clusters of one station's copies (same width) whose spans overlap by ≥ half the shorter, chained; then ONE copy a
    frequency — the one overlapping the other frequencies' copies most (a false start of a few lines, or a neighbouring
    chart caught by a long run-on copy, drops out)."""
    rows = []
    for i in items:
        p = parse(i)
        if p and i.get("t"):
            rows.append((p[0], p[2], i["t"], i["t"] + p[3] / 2.0, p[1], i))
    rows.sort(key=lambda r: r[2])

    def ov(x, y):
        o = min(x[3], y[3]) - max(x[2], y[2])
        return o if o >= 0.5 * min(x[3] - x[2], y[3] - y[2]) and o > 0 else 0.0

    clusters: list[list] = []
    for r in rows:
        hit = [c for c in clusters if c[0][0] == r[0] and c[0][1] == r[1] and any(ov(r, m) for m in c)]
        if not hit:
            clusters.append([r])
            continue
        hit[0].append(r)
        for c in hit[1:]:   # r joins two clusters: merge
            hit[0].extend(c)
            clusters.remove(c)
    out = []
    for c in clusters:
        freqs = sorted({m[4] for m in c})
        if len(freqs) < 2:
            continue
        pick = []
        for fq in freqs:
            cand = [m for m in c if m[4] == fq]
            pick.append(max(cand, key=lambda m: sum(ov(m, o) for o in c if o[4] != fq)))
        pick = [m for m in pick if any(ov(m, o) for o in pick if o is not m)]
        if len(pick) < 2:
            continue
        out.append({"station": c[0][0], "w": c[0][1], "t": min(m[2] for m in pick), "copies": [copy_meta(m[5]) for m in pick]})
    out.sort(key=lambda s: s["t"])
    return out


def choose_ref(copies: list[dict]) -> dict:
    hmax = max(c["h"] for c in copies)
    full = [c for c in copies if c["h"] >= 0.8 * hmax]
    return max(full, key=lambda c: (c["snr"] if c["snr"] is not None else -99))


def cmd_manifest(a):
    items = json.load(open(a.listing))
    if isinstance(items, dict):
        items = items.get("items", [])
    sets = group(items)
    out = []
    for n, s in enumerate(sets):
        ref = choose_ref(s["copies"])
        rp = os.path.join(a.png, ref["f"])
        if not os.path.exists(rp):
            continue
        refimg = S.load_grey(rp)
        kept = [ref | {"role": "ref"}]
        for c in s["copies"]:
            if c is ref:
                continue
            tp = os.path.join(a.png, c["f"])
            if not os.path.exists(tp):
                continue
            r = S.score(refimg, S.load_grey(tp))
            if r is None or not r.same_chart:
                print(f"  {s['station']} {c['f']}: not the same chart as {ref['f']} (ncc {None if r is None else round(r.block_ncc, 3)})")
                continue
            kept.append(c | {"role": "test", "align": {"dy0": r.dy0, "dx0": round(r.dx0, 2), "slant": round(r.slant, 3),
                                                       "ncc": round(r.block_ncc, 3), "coverage": round(float(r.covered.mean()), 3)}})
        if len(kept) >= 2:
            sid = f"{s['station'].split()[0].lower()}-{os.path.basename(ref['f'])[:15]}"
            out.append({"id": sid, "station": s["station"], "w": s["w"], "t": s["t"], "ref": ref["f"], "copies": kept})
            print(f"{sid}: {len(kept)} copies " + " ".join(f"{c['khz']}({c['snr']})" for c in kept), flush=True)
    json.dump({"made": "simulcast_bench.py manifest", "source": os.path.basename(a.listing), "sets": out}, open(a.out, "w"), indent=1)
    print(f"{len(out)} sets → {a.out}")


def rowbits(c: dict, nrows: int):
    """Per picture row: the strip's SNR (dB, NaN none), rad and trk bits."""
    st, ca = ub(c.get("st")), ub(c.get("ca"))
    rows = c.get("rows") or nrows
    snr = np.full(nrows, np.nan)
    rad = np.zeros(nrows, bool)
    trk = np.zeros(nrows, bool)
    if st:
        g = np.minimum((np.arange(nrows) * len(st)) // max(1, rows), len(st) - 1)
        v = np.frombuffer(st, np.uint8)[g]
        snr = np.where((v & 0x7F) != 0, (v & 0x7F).astype(float) - 40, np.nan)
    if ca:
        g = np.minimum((np.arange(nrows) * len(ca)) // max(1, rows), len(ca) - 1)
        v = np.frombuffer(ca, np.uint8)[g]
        rad, trk = (v & 1) != 0, (v & 2) != 0
    return snr, rad, trk


def cmd_score(a):
    man = json.load(open(a.manifest))
    os.makedirs(a.out, exist_ok=True)
    pf = open(os.path.join(a.out, "pairs.csv"), "w", newline="")
    bf = open(os.path.join(a.out, "bands.csv"), "w", newline="")
    pk = ["set", "station", "ref_khz", "ref_snr", "khz", "snr", "ref_h", "h", "dy0", "dx0", "slant", "ncc", "coverage", "corr", "mae",
          "speckle_ppm", "dropouts", "edge_f1", "thin", "skip", "repeat", "rad_rows", "trk_rows", "ref_rad_rows", "ref_trk_rows"]
    bk = ["set", "station", "ref_khz", "khz", "y0", "y1", "corr", "mae", "speckle_ppm", "dropouts", "edge_f1", "thin",
          "t_snr", "r_snr", "t_rad", "t_trk", "r_rad", "r_trk"]
    pw, bw = csv.DictWriter(pf, pk), csv.DictWriter(bf, bk)
    pw.writeheader()
    bw.writeheader()
    for s in man["sets"]:
        if a.since and os.path.basename(s["ref"])[:8] < a.since:
            continue
        ref = next(c for c in s["copies"] if c["role"] == "ref")
        refimg = S.load_grey(os.path.join(a.png, ref["f"]))
        hr = refimg.shape[0]
        r_snr, r_rad, r_trk = rowbits(ref, hr)
        for c in s["copies"]:
            if c["role"] != "test":
                continue
            timg = S.load_grey(os.path.join(a.png, c["f"]))
            res = S.score(refimg, timg)
            if res is None:
                continue
            t_snr0, t_rad0, t_trk0 = rowbits(c, timg.shape[0])
            tr = res.test_row
            have = tr >= 0
            t_snr = np.full(hr, np.nan); t_rad = np.zeros(hr, bool); t_trk = np.zeros(hr, bool)
            t_snr[have], t_rad[have], t_trk[have] = t_snr0[tr[have]], t_rad0[tr[have]], t_trk0[tr[have]]
            sm = res.summary()
            pw.writerow({"set": s["id"], "station": s["station"], "ref_khz": ref["khz"], "ref_snr": ref["snr"], "khz": c["khz"],
                         "snr": c["snr"], "ref_h": hr, "h": timg.shape[0], "dy0": sm["dy0"], "dx0": sm["dx0"],
                         "slant": sm["slant_px_per_1000"], "ncc": sm["block_ncc"], "coverage": sm["coverage"], "corr": sm["corr"],
                         "mae": sm["mae"], "speckle_ppm": sm["speckle_ppm"], "dropouts": sm["dropouts"], "edge_f1": sm["edge_f1"],
                         "thin": sm["thin"], "skip": sm["path"]["skip"], "repeat": sm["path"]["repeat"],
                         "rad_rows": int(t_rad.sum()), "trk_rows": int(t_trk.sum()),
                         "ref_rad_rows": int((r_rad & res.covered).sum()), "ref_trk_rows": int((r_trk & res.covered).sum())})
            for y0 in range(0, hr, BAND):
                sl = slice(y0, min(hr, y0 + BAND))
                d = res.pooled(sl)
                if not d.get("matched"):
                    continue
                cv = have[sl]
                bw.writerow({"set": s["id"], "station": s["station"], "ref_khz": ref["khz"], "khz": c["khz"], "y0": y0,
                             "y1": sl.stop, "corr": d["corr"], "mae": d["mae"], "speckle_ppm": d["speckle_ppm"],
                             "dropouts": d["dropouts"], "edge_f1": d["edge_f1"], "thin": d["thin"],
                             "t_snr": _m(t_snr[sl][cv]), "r_snr": _m(r_snr[sl]),
                             "t_rad": int(t_rad[sl][cv].mean() > 0.5), "t_trk": int(t_trk[sl][cv].mean() > 0.5),
                             "r_rad": int(r_rad[sl].mean() > 0.5), "r_trk": int(r_trk[sl].mean() > 0.5)})
            print(f"{s['id']} {c['khz']} vs {ref['khz']}: corr {sm['corr']} edgeF1 {sm['edge_f1']} dx0 {sm['dx0']}", flush=True)
            pf.flush()
            bf.flush()
    pf.close()
    bf.close()


def _m(v):
    v = v[np.isfinite(v)]
    return round(float(v.mean()), 1) if v.size else ""


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    sp = ap.add_subparsers(dest="cmd", required=True)
    m = sp.add_parser("manifest")
    m.add_argument("--listing", required=True)
    m.add_argument("--png", required=True)
    m.add_argument("--out", required=True)
    s = sp.add_parser("score")
    s.add_argument("--manifest", required=True)
    s.add_argument("--png", required=True)
    s.add_argument("--out", required=True)
    s.add_argument("--since", default="")
    a = ap.parse_args()
    {"manifest": cmd_manifest, "score": cmd_score}[a.cmd](a)


if __name__ == "__main__":
    main()
