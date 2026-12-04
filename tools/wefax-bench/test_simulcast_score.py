#!/usr/bin/env python3
"""test_simulcast_score.py — the WEFAX simulcast scorer (simulcast_score.py) holds.

  1. SYNTHETIC (always): a drawn chart, then a copy of it rolled 300 px round the line, slanted 4 px / 1000 lines, three
     lines dropped and one doubled, 50 lines missing at the top, heavy noise — the scorer must find the shift, the slant,
     the offset, the dropped / doubled lines, and still call it the same chart; pure noise must NOT be the same chart;
     the reference against itself scores 1.0 everywhere. The blank-tail port (simulcast_steps.blank_cut_at) cuts a chart
     followed by 600 white rows and leaves the chart alone.
  2. CORPUS (~/VibeSDR-test-audio/wefax-simulcast-2026-12, or VIBE_WEFAX_SIMULCAST): two of 12-04's three-frequency sets
     scored against their references, held to what they measured when the set was made. Exit 3 = NOT RUN without it.
"""
import json
import os
import sys

import numpy as np

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import simulcast_score as S  # noqa: E402
import simulcast_steps as T  # noqa: E402

fails = 0


def check(ok, what):
    global fails
    print(("  ✓ " if ok else "  ✗ ") + what)
    fails += 0 if ok else 1


def chart(h=900, w=1809, seed=3):
    rng = np.random.default_rng(seed)
    a = np.full((h, w), 255.0, np.float32)
    yy, xx = np.mgrid[0:h, 0:w]
    for k in range(14):   # "isobars": thin curves
        cy, cx, r = rng.uniform(0, h), rng.uniform(0, w), rng.uniform(80, 500)
        d = np.abs(np.hypot(yy - cy, (xx - cx) * 0.7) - r)
        a[d < 1.2] = 0
    for k in range(40):   # "text": small dark blocks
        y, x = int(rng.uniform(0, h - 12)), int(rng.uniform(0, w - 40))
        blk = a[y: y + 9, x: x + int(rng.uniform(8, 40))]
        blk[(rng.random(9) < 0.6)] = 0
    a[:, 600:604] = 0     # a meridian
    a[:, :40] = 0         # the margin bar
    return a


def synthetic():
    print("── synthetic")
    rng = np.random.default_rng(1)
    ref = chart()
    t = np.roll(ref, 300, axis=1)[50:]
    t = np.delete(t, [300, 301, 520], axis=0)
    t = np.insert(t, 700, t[700], axis=0)
    for k in range(t.shape[0]):
        t[k] = np.roll(t[k], int(k * 0.004))
    t = np.clip(t + rng.normal(0, 70, t.shape), 0, 255).astype(np.float32)
    r = S.score(ref, t)
    s = r.summary()
    print("   ", json.dumps({k: s[k] for k in ("dy0", "dx0", "slant_px_per_1000", "corr", "dropouts", "path", "same_chart")}))
    check(r.same_chart, "a noisy, shifted, slanted, partial copy is the same chart")
    check(abs(abs(s["dx0"]) - 300) < 4, f"shift found (|dx0| {abs(s['dx0'])} ≈ 300)")
    check(abs(abs(s["slant_px_per_1000"]) - 4) < 1.5, f"slant found ({s['slant_px_per_1000']} ≈ ∓4 px / 1000 lines)")
    check(50 <= s["dy0"] <= 53, f"vertical offset found (dy0 {s['dy0']}: 50 … 53)")
    check(s["path"]["skip"] >= 2 and s["path"]["repeat"] >= 1, f"dropped and doubled lines followed ({s['path']})")
    check(0.97 <= s["coverage"] * 1.0 / ((ref.shape[0] - 50) / ref.shape[0]) <= 1.03, "partial copy covers what it holds")
    check(s["corr"] > 0.5, f"aligned correlation high despite the noise ({s['corr']})")
    same = S.score(ref, ref).summary()
    check(same["corr"] > 0.999 and same["edge_f1"] > 0.999 and same["thin"] > 0.999 and same["dropouts"] == 0 and same["dx0"] == 0,
          "the reference against itself scores 1.0, no dropouts, no shift")
    # ★ two look-alike panels side by side (DWD's North Sea SST, 12-04 09:45): block shifts near 0 and near the line's
    #   length are ONE shift — a plain median of them put the copy half a line out
    half = chart(900, 904, seed=5)
    two = np.concatenate([half, half[:, ::-1][:, :1809 - 904]], axis=1)
    two[:, 300:304] = 0
    t2 = np.clip(np.roll(two, -5, axis=1) + rng.normal(0, 50, two.shape), 0, 255).astype(np.float32)
    s2 = S.score(two, t2).summary()
    check(abs(abs(s2["dx0"]) - 5) <= 2, f"two look-alike panels: the shift is the small one (|dx0| {abs(s2['dx0'])} ≈ 5, not ~900)")
    noise = rng.uniform(0, 255, ref.shape).astype(np.float32)
    rn = S.score(ref, noise)
    check(rn is None or not rn.same_chart, "pure noise is not the same chart")
    # the blank tail port
    tail = np.vstack([chart(400).astype(np.uint8), np.full((600, 1809), 250, np.uint8)])
    cut = T.blank_cut_at(tail)
    check(400 <= cut <= 400 + 8 + 2, f"blank tail cut at the chart's foot ({cut})")
    check(T.blank_cut_at(chart(900).astype(np.uint8)) == 900, "a chart with no tail is not cut")


CORPUS_SETS = [
    # ref, test, what they scored when the set was made (12-04): bounds, not exact values
    ("20261204-110009-wefax-8038k1-7c2a.png", "20261204-110009-wefax-4608k1-52d9.png", {"corr": (0.85, 1), "edge_f1": (0.7, 1), "dx": 3}),
    ("20261204-110009-wefax-8038k1-7c2a.png", "20261204-110020-wefax-11084k6-7ffa.png", {"corr": (0.2, 0.5), "edge_f1": (0.2, 0.5), "dx": 5}),
    ("20261204-105004-wefax-7878k1-c144.png", "20261204-105004-wefax-13880k6-e414.png", {"corr": (0.75, 1), "edge_f1": (0.6, 1), "dx": 6}),
]


def corpus(root):
    print(f"── corpus {root}")
    png = os.path.join(root, "png")
    for ref, test, want in CORPUS_SETS:
        rp, tp = os.path.join(png, ref), os.path.join(png, test)
        if not (os.path.exists(rp) and os.path.exists(tp)):
            print(f"  NOT RUN: {test} or {ref} missing")
            return False
        s = S.score(S.load_grey(rp), S.load_grey(tp)).summary()
        print(f"    {test} vs {ref}: corr {s['corr']} edgeF1 {s['edge_f1']} thin {s['thin']} dx0 {s['dx0']} dropouts {s['dropouts']}")
        check(s["same_chart"], f"{test}: same chart as {ref}")
        check(want["corr"][0] <= s["corr"] <= want["corr"][1], f"corr {s['corr']} in {want['corr']}")
        check(want["edge_f1"][0] <= s["edge_f1"] <= want["edge_f1"][1], f"edge F1 {s['edge_f1']} in {want['edge_f1']}")
        check(abs(s["dx0"]) <= want["dx"], f"copies aligned the same (|dx0| {abs(s['dx0'])} ≤ {want['dx']} px)")
    return True


if __name__ == "__main__":
    synthetic()
    root = os.environ.get("VIBE_WEFAX_SIMULCAST", os.path.expanduser("~/VibeSDR-test-audio/wefax-simulcast-2026-12"))
    ran = os.path.isdir(root) and corpus(root)
    if fails:
        print(f"test_simulcast_score: {fails} FAILED")
        sys.exit(1)
    if not ran:
        print("test_simulcast_score: synthetic passed; corpus NOT RUN (no ~/VibeSDR-test-audio/wefax-simulcast-2026-12)")
        sys.exit(3)
    print("test_simulcast_score: all passed")
