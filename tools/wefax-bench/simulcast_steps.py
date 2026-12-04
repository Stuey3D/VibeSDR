#!/usr/bin/env python3
"""simulcast_steps.py — the image-domain clean-up steps, ported line for line so they can be re-run OFFLINE on saved
gallery charts and scored against the simulcast reference (V12 b101, 12-04).

  repair_bad_lines   android/app/src/main/cpp/vibe_wefax_clean.h  repairBadLines (b101 bad-line repair), with its two
                     constants exposed (ratio — 2.5 × the page's median grain — and max_run 8) so variants can be tried
  blank_cut_at       decoders/radiofax_blank.h  wefaxblank::cutAt (branch b101-wefax-white-tail) — the row a blank tail
                     is cut at, or h

  simulcast_steps.py run --manifest M --png DIR --out OUTDIR [--since YYYYMMDD]
      For each copy (reference excluded): repair at the shipping constants and at looser ones, scored on the CHANGED rows
      against the reference (before / after); the blank-tail cut of every copy (reference included) with whether the
      reference has content below the copy's cut (a false trim) and whether copies of one set cut at the same chart line.
"""
from __future__ import annotations

import argparse
import csv
import json
import os
import sys

import numpy as np

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import simulcast_score as S  # noqa: E402


# ── vibe_wefax_clean.h repairBadLines ────────────────────────────────────────────────────────────────────────────────
def repair_bad_lines(px: np.ndarray, ratio: float = 2.5, max_run: int = 8, floor: float = 120.0) -> tuple[np.ndarray, np.ndarray]:
    """Returns (repaired copy, bool per row: replaced). px uint8 h × w."""
    h, w = px.shape
    out = px.copy()
    rep = np.zeros(h, bool)
    if w < 16 or h < 5:
        return out, rep
    hist = np.bincount(px[:, ::4].ravel(), minlength=256)
    tot = hist.sum()
    cum = np.cumsum(hist)
    pct = lambda q: int(np.searchsorted(cum, q * tot))  # first v with acc ≥ q·tot
    mid = (pct(0.10) + pct(0.90)) // 2
    d = px < mid
    fl = (d[:, 1:] != d[:, :-1]).sum(axis=1).astype(np.float32)
    med = float(np.sort(fl)[len(fl) // 2])
    thr = max(ratio * med, floor * w / 1809.0)
    bad = fl > thr
    y = 0
    while y < h:
        if not bad[y]:
            y += 1
            continue
        e = y
        while e < h and bad[e]:
            e += 1
        a, b = y - 1, e
        if e - y <= max_run and a >= 0 and b < h and not bad[a] and not bad[b]:
            A, B = px[a].astype(np.float64), px[b].astype(np.float64)
            for k in range(y, e):
                t = (k - a) / (b - a)
                out[k] = np.floor((1 - t) * A + t * B + 0.5).astype(np.uint8)
                rep[k] = True
        y = e
    return out, rep


# ── decoders/radiofax_blank.h ────────────────────────────────────────────────────────────────────────────────────────
K_END, K_CONTENT, K_GAP, K_MARGIN, K_BINDEV, K_COLDEV, K_TAILMARKS = 400, 100, 4, 8, 20.0, 6.0, 16


def _bins(px: np.ndarray) -> np.ndarray:
    h, w = px.shape
    nb = max(16, min(200, w // 4))
    edges = [(i * w) // nb for i in range(nb + 1)]
    c = np.concatenate([np.zeros((h, 1)), np.cumsum(px.astype(np.float64), axis=1)], axis=1)
    return np.stack([(c[:, edges[i + 1]] - c[:, edges[i]]) / (edges[i + 1] - edges[i]) for i in range(nb)], axis=1).astype(np.float32)


def blank_cut_at(px: np.ndarray) -> int:
    h = px.shape[0]
    if h == 0:
        return h
    b = _bins(px)
    nb = b.shape[1]
    med = np.sort(b, axis=1)[:, nb // 2]
    blank = np.abs(b - med[:, None]).max(axis=1) <= K_BINDEV
    row = content = content_before = run_from = run_len = marks = gap = blank_n = 0
    in_run = False
    col = None
    over = False
    frm = at = tail_marks = 0
    for y in range(h):
        if blank[y]:
            if not in_run:
                in_run, run_from, run_len, marks, blank_n, content_before = True, row, 0, 0, 0, content
                col = np.zeros(nb)
            gap = 0
            run_len += 1
            blank_n += 1
            col += b[y]
        else:
            content += 1
            if in_run:
                gap += 1
                marks += 1
                run_len += 1
                if gap > K_GAP or marks * 10 > run_len + 20:
                    in_run = False
        row += 1
        if over:
            tail_marks += not blank[y]
        else:
            ended = False
            if in_run and run_len >= K_END and content_before >= K_CONTENT and blank_n:
                lv = col.sum() / (nb * blank_n)
                ended = bool(np.all(np.abs(col / blank_n - lv) <= K_COLDEV))
            if ended:
                over, frm, at = True, run_from, y
    if not over or tail_marks > K_TAILMARKS + (h - 1 - at) // 10:
        return h
    return min(h, frm + K_MARGIN)


# ── the run ──────────────────────────────────────────────────────────────────────────────────────────────────────────
VARIANTS = [("ship 2.5x/8", 2.5, 8), ("2.0x/8", 2.0, 8), ("1.6x/8", 1.6, 8), ("1.6x/16", 1.6, 16), ("1.3x/16", 1.3, 16)]


def cmd_run(a):
    man = json.load(open(a.manifest))
    os.makedirs(a.out, exist_ok=True)
    rf = open(os.path.join(a.out, "repair.csv"), "w", newline="")
    rw = csv.writer(rf)
    rw.writerow(["set", "station", "khz", "snr", "variant", "rows_changed", "corr_before", "corr_after", "edge_before", "edge_after",
                 "thin_before", "thin_after", "mae_before", "mae_after"])
    tf = open(os.path.join(a.out, "blanktail.csv"), "w", newline="")
    tw = csv.writer(tf)
    tw.writerow(["set", "station", "khz", "role", "h", "cut", "cut_ref_row", "ref_content_rows_below_cut"])
    for s in man["sets"]:
        if a.since and os.path.basename(s["ref"])[:8] < a.since:
            continue
        ref = next(c for c in s["copies"] if c["role"] == "ref")
        if not os.path.exists(os.path.join(a.png, ref["f"])):
            continue
        refimg = S.load_grey(os.path.join(a.png, ref["f"]))
        rcut = blank_cut_at(refimg.astype(np.uint8))
        tw.writerow([s["id"], s["station"], ref["khz"], "ref", refimg.shape[0], rcut, rcut, ""])
        rcontent = refimg.std(axis=1) > 10
        for c in s["copies"]:
            if c["role"] != "test":
                continue
            raw = np.asarray(S.Image.open(os.path.join(a.png, c["f"])).convert("L"))
            base = S.score(refimg, raw.astype(np.float32))
            if base is None:
                continue
            # blank tail: where the cut lands in the reference's lines
            cut = blank_cut_at(raw)
            if cut < raw.shape[0]:
                tr = base.test_row
                rows = np.where((tr >= cut))[0]
                cref = int(rows.min()) if rows.size else -1
                below = int(rcontent[cref:].sum()) if cref >= 0 else 0
                # content in the reference after the cut, beyond the chart's end in the reference's own cut
                below = int(rcontent[cref:rcut].sum()) if cref >= 0 else 0
            else:
                cref, below = -1, 0
            tw.writerow([s["id"], s["station"], c["khz"], "test", raw.shape[0], cut, cref, below])
            for name, ratio, mr in [v for v in VARIANTS if not a.variants or v[0] in a.variants.split(",")]:
                fixed, rep = repair_bad_lines(raw, ratio, mr)
                if not rep.any():
                    rw.writerow([s["id"], s["station"], c["khz"], c["snr"], name, 0] + [""] * 8)
                    continue
                after = S.score(refimg, fixed.astype(np.float32))
                if after is None:
                    continue
                # the reference rows those test rows were drawn at (the baseline alignment)
                rr = np.isin(base.test_row, np.where(rep)[0])
                b, f = base.pooled(rr), after.pooled(rr)
                rw.writerow([s["id"], s["station"], c["khz"], c["snr"], name, int(rep.sum()), b["corr"], f["corr"], b["edge_f1"],
                             f["edge_f1"], b["thin"], f["thin"], b["mae"], f["mae"]])
            rf.flush()
            tf.flush()
            print(f"{s['id']} {c['khz']}: tail cut {cut}/{raw.shape[0]}", flush=True)
    rf.close()
    tf.close()


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    sp = ap.add_subparsers(dest="cmd", required=True)
    r = sp.add_parser("run")
    r.add_argument("--manifest", required=True)
    r.add_argument("--png", required=True)
    r.add_argument("--out", required=True)
    r.add_argument("--since", default="")
    r.add_argument("--variants", default="", help="comma list of variant names (default all): " + ",".join(v[0] for v in VARIANTS))
    a = ap.parse_args()
    cmd_run(a)


if __name__ == "__main__":
    main()
