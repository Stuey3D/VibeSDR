#!/usr/bin/env python3
"""simulcast_score.py — score a WEFAX picture against the SAME chart received on another frequency (V12 b101, 12-04).

★★★ WHY (Stuart 12-04). Northwood GYA (2618.5 / 4610 / 8040 / 11086.5 kHz) and Pinneberg DWD (3855 / 7880 / 13882.5 kHz) —
    and Boston NMF — send the identical chart on several frequencies at the same moment. The RX888 server's gallery decodes
    each one on its own, so the strongest copy is GROUND TRUTH for the weaker ones, which came through a different path and
    different noise. Anything we do to a picture (tracking filter, radar canceller, bad-line repair, bar alignment, blank-tail
    trim, any future clean-up) can then be scored objectively: closer to the strong copy = better.

★★ HOW. Pure numpy + PIL (nothing to install).
    1. ALIGN the test copy to the reference. A WEFAX line is circular (where it starts is only the phasing), so the
       horizontal shift wraps. Blocks of 32 test lines are located in the reference by 2-D FFT normalised cross-correlation
       on a 4× column-averaged picture (row means removed, so fades do not matter) — any vertical offset, any shift. A second
       pass keeps each block within ±60 lines of the copy's median offset (a repetitive chart cannot pull a block onto the
       wrong map). Each block's shift is then refined at full resolution (sub-pixel, parabolic). The per-line map is a
       Viterbi path: each test line goes to reference line t + dy ± 3, the step between lines 1 (normal), 0 (a repeated
       line) or 2 (a dropped one) — so lost and doubled lines are followed, not smeared. Partial copies (a copy that began
       late or ended early) simply cover part of the reference.
    2. LEVELS: the test's 2nd/98th percentiles are mapped onto the reference's (papers differ in grey).
    3. MEASURE per reference line, then pooled per band and overall:
       corr      Pearson correlation of the line (and over the whole overlap)
       mae       mean |test − ref| / 255 after the level map
       speckle   isolated dark pixels in the test (dark, all 8 neighbours light) where the reference is light all round —
                 per million light-reference pixels ("false speckle")
       dropouts  reference lines inside the copy's span with no test line, or a test line that does not match at all
                 (corr < ¼ of the local median, or flat) while the reference line has content
       edge_f1   binarised edges (mid-grey of the reference) agreeing within 1 px: precision × recall — rewards keeping
                 thin lines and text, punishes noise edges
       thin      CONTRAST of the reference's THIN dark strokes (runs ≤ 4 px across, either direction) in the test: (paper
                 within 3 px − stroke) in the test ÷ the same in the reference. 1 = strokes as plain as in the reference,
                 0 = gone into the paper. (thin_recall — strokes dark in the test within 1 px — is also given, but noise
                 darkens everything, so it rises on a WORSE copy: do not use it alone.)
    A copy that is not the same chart (median block match < 0.15) is reported as such (same_chart false).

Usage:  simulcast_score.py REF TEST [--band 64] [--json out.json] [--csv rows.csv] [--png side_by_side.png]
        REF / TEST: PNG or PGM (8 or 16 bit). A TEST of another width is resampled to the reference's.
Module: score(ref, test) -> Result  (arrays: see Result), Result.bands(64), Result.summary().
"""
from __future__ import annotations

import argparse
import json
import math
import sys
from dataclasses import dataclass, field

import numpy as np

try:
    from PIL import Image
except ImportError:  # pragma: no cover
    Image = None

BLOCK = 32
DS = 4


# ── loading ──────────────────────────────────────────────────────────────────────────────────────────────────────────
def load_grey(path: str) -> np.ndarray:
    """A picture as float32 grey 0…255 (PNG, PGM 8/16 bit, any PIL mode)."""
    im = Image.open(path)
    if im.mode in ("I;16", "I;16B", "I;16L", "I", "F"):
        a = np.asarray(im, dtype=np.float64)
        mx = a.max() if a.size else 1.0
        return (a * (255.0 / (65535.0 if mx > 255 else 255.0))).astype(np.float32)
    return np.asarray(im.convert("L"), dtype=np.float32)


def match_width(test: np.ndarray, w: int) -> np.ndarray:
    if test.shape[1] == w:
        return test
    src = np.linspace(0, test.shape[1], w, endpoint=False) + 0.5 * test.shape[1] / w - 0.5
    xs = np.arange(test.shape[1])
    return np.stack([np.interp(src, xs, r, period=test.shape[1]) for r in test]).astype(np.float32)


# ── alignment ────────────────────────────────────────────────────────────────────────────────────────────────────────
def _down(a: np.ndarray) -> np.ndarray:
    w4 = a.shape[1] // DS
    d = a[:, : w4 * DS].reshape(a.shape[0], w4, DS).mean(axis=2)
    return d - d.mean(axis=1, keepdims=True)


def _next_pow2(n: int) -> int:
    return 1 << max(0, int(math.ceil(math.log2(max(1, n)))))


@dataclass
class Block:
    t0: int
    dy: int = 0
    dx: float = 0.0
    ncc: float = 0.0
    ok: bool = False


def _coarse(ref_d: np.ndarray, test_d: np.ndarray, centre: int | None, span: int, most: int = 0) -> list[Block]:
    hr, w = ref_d.shape
    ht = test_d.shape[0]
    if hr < BLOCK or ht < BLOCK:
        return []
    if centre is not None:
        return _coarse_local(ref_d, test_d, centre, span)
    ny = _next_pow2(hr + BLOCK)
    rp = np.zeros((ny, w), np.float64)
    rp[:hr] = ref_d
    rf = np.fft.rfft2(rp)
    row_e = (ref_d.astype(np.float64) ** 2).sum(axis=1)
    ce = np.concatenate([[0.0], np.cumsum(row_e)])
    win_e = ce[BLOCK: hr + 1] - ce[: hr - BLOCK + 1]  # rows y … y+B−1
    out = []
    starts = list(range(0, ht - BLOCK + 1, BLOCK))
    if most and len(starts) > most:   # ★ the first pass only needs the copy's offset: a spread of blocks will do
        starts = [starts[int(round(i))] for i in np.linspace(0, len(starts) - 1, most)]
    for t0 in starts:
        blk = test_d[t0: t0 + BLOCK].astype(np.float64)
        nrm = math.sqrt(float((blk ** 2).sum()))
        b = Block(t0)
        if nrm < 3.0 * math.sqrt(blk.size):  # flat block (paper, or a hold) — says nothing
            out.append(b)
            continue
        tp = np.zeros((ny, w), np.float64)
        tp[:BLOCK] = blk
        c = np.fft.irfft2(rf * np.conj(np.fft.rfft2(tp)), s=(ny, w))[: hr - BLOCK + 1]
        c = c / (np.sqrt(np.maximum(win_e, 1e-9))[:, None] * nrm)
        if centre is not None:
            ys = np.arange(c.shape[0]) - t0
            c[np.abs(ys - centre) > span] = -1.0
        y, x = np.unravel_index(int(np.argmax(c)), c.shape)
        b.dy, b.dx, b.ncc = int(y) - t0, float(x) * DS, float(c[y, x])
        out.append(b)
    return out


def _coarse_local(ref_d: np.ndarray, test_d: np.ndarray, centre: int, span: int) -> list[Block]:
    """The second pass: each block searched only within ±span lines of t0 + centre — a small FFT on that window."""
    hr, w = ref_d.shape
    ht = test_d.shape[0]
    win = 2 * span + BLOCK
    ny = _next_pow2(win + BLOCK)
    out = []
    for t0 in range(0, ht - BLOCK + 1, BLOCK):
        b = Block(t0)
        blk = test_d[t0: t0 + BLOCK].astype(np.float64)
        nrm = math.sqrt(float((blk ** 2).sum()))
        y0 = max(0, t0 + centre - span)
        y1 = min(hr, t0 + centre + span + BLOCK)
        if nrm < 3.0 * math.sqrt(blk.size) or y1 - y0 < BLOCK:
            out.append(b)
            continue
        seg = ref_d[y0:y1].astype(np.float64)
        rp = np.zeros((ny, w))
        rp[: y1 - y0] = seg
        tp = np.zeros((ny, w))
        tp[:BLOCK] = blk
        n = y1 - y0 - BLOCK + 1
        c = np.fft.irfft2(np.fft.rfft2(rp) * np.conj(np.fft.rfft2(tp)), s=(ny, w))[:n]
        ce = np.concatenate([[0.0], np.cumsum((seg ** 2).sum(axis=1))])
        c = c / (np.sqrt(np.maximum(ce[BLOCK: BLOCK + n] - ce[:n], 1e-9))[:, None] * nrm)
        y, x = np.unravel_index(int(np.argmax(c)), c.shape)
        b.dy, b.dx, b.ncc = int(y) + y0 - t0, float(x) * DS, float(c[y, x])
        out.append(b)
    return out


def _wrap(d: np.ndarray | float, w: int):
    return (np.asarray(d) + w / 2) % w - w / 2


def _global_dx(ref: np.ndarray, test: np.ndarray, blocks: list) -> float | None:
    """The circular shift that best matches every good block's lines at once (full resolution)."""
    hr, w = ref.shape
    acc = np.zeros(w // 2 + 1, complex)
    e_r = e_t = 0.0
    for b in blocks:
        r0 = b.t0 + b.dy
        lo, hi = max(0, -r0), min(BLOCK, hr - r0, test.shape[0] - b.t0)
        if hi <= lo:
            continue
        tt = test[b.t0 + lo: b.t0 + hi].astype(np.float64)
        rr = ref[r0 + lo: r0 + hi].astype(np.float64)
        tt -= tt.mean(axis=1, keepdims=True)
        rr -= rr.mean(axis=1, keepdims=True)
        acc += (np.fft.rfft(rr, axis=1) * np.conj(np.fft.rfft(tt, axis=1))).sum(axis=0)
    xc = np.fft.irfft(acc, n=w)
    return float(int(np.argmax(xc)))


def _fine_dx(ref: np.ndarray, test: np.ndarray, b: Block) -> tuple[float, float]:
    """Full-resolution circular shift of one block at its dy (ref col = test col + dx)."""
    hr, w = ref.shape
    r0 = b.t0 + b.dy
    rows = [(b.t0 + i, r0 + i) for i in range(BLOCK) if 0 <= r0 + i < hr and b.t0 + i < test.shape[0]]
    if len(rows) < BLOCK // 2:
        return b.dx, 0.0
    tt = test[[t for t, _ in rows]].astype(np.float64)
    rr = ref[[r for _, r in rows]].astype(np.float64)
    tt -= tt.mean(axis=1, keepdims=True)
    rr -= rr.mean(axis=1, keepdims=True)
    xc = np.fft.irfft((np.fft.rfft(rr, axis=1) * np.conj(np.fft.rfft(tt, axis=1))).sum(axis=0), n=w)
    xc /= max(1e-9, math.sqrt(float((tt ** 2).sum() * (rr ** 2).sum())))
    c0 = int(round(b.dx)) % w
    idx = (c0 + np.arange(-2 * DS, 2 * DS + 1)) % w
    k = idx[int(np.argmax(xc[idx]))]
    y0, y1, y2 = xc[(k - 1) % w], xc[k], xc[(k + 1) % w]
    den = y0 - 2 * y1 + y2
    frac = 0.5 * (y0 - y2) / den if abs(den) > 1e-12 else 0.0
    return float(k + max(-0.5, min(0.5, frac))), float(y1)


def _rowcorr(a: np.ndarray, b: np.ndarray) -> np.ndarray:
    a = a - a.mean(axis=-1, keepdims=True)
    b = b - b.mean(axis=-1, keepdims=True)
    den = np.sqrt((a * a).sum(axis=-1) * (b * b).sum(axis=-1))
    with np.errstate(invalid="ignore", divide="ignore"):
        r = (a * b).sum(axis=-1) / den
    r[den < 1e-6] = np.nan
    return r


def _shift_rows(test: np.ndarray, dx_rows: np.ndarray) -> np.ndarray:
    """Each test row rolled so that ref col x = test col (x − dx): out[x] = test[(x − dx) mod w] (integer dx)."""
    h, w = test.shape
    xs = np.arange(w)[None, :]
    idx = (xs - np.round(dx_rows).astype(np.int64)[:, None]) % w
    return np.take_along_axis(test, idx, axis=1)


@dataclass
class Result:
    ref: np.ndarray                      # reference (float grey)
    aligned: np.ndarray                  # test aligned into the reference's frame (NaN rows where none)
    test_row: np.ndarray                 # per reference row: the test row drawn there (−1 = none)
    corr: np.ndarray                     # per reference row
    mae: np.ndarray
    speck: np.ndarray                    # false speckles per row
    light: np.ndarray                    # light-reference pixels per row (speckle denominator)
    e_tp_p: np.ndarray                   # edge counts per row (precision side / recall side)
    e_nt: np.ndarray
    e_tp_r: np.ndarray
    e_nr: np.ndarray
    thin_hit: np.ndarray
    thin_n: np.ndarray
    thin_sum: np.ndarray                 # test grey summed over the reference's thin strokes
    ring_sum: np.ndarray                 # …and over the light paper round them (≤ 3 px)
    ring_n: np.ndarray
    ref_thin_sum: np.ndarray
    ref_ring_sum: np.ndarray
    dropout: np.ndarray                  # bool per reference row
    content: np.ndarray                  # bool per reference row: the reference line has something on it
    covered: np.ndarray                  # bool per reference row inside the test's span
    blocks: list = field(default_factory=list)
    dy0: int = 0
    dx0: float = 0.0
    slant: float = 0.0                   # px per 1000 lines (test relative to reference)
    dx_steps: int = 0                    # jumps of > 3 px between neighbouring good blocks
    block_ncc: float = 0.0
    same_chart: bool = True
    path_steps: dict = field(default_factory=dict)

    # ── pooled metrics over a set of reference rows ──
    def pooled(self, rows: np.ndarray | slice | None = None) -> dict:
        sel = np.zeros(self.ref.shape[0], bool)
        sel[rows if rows is not None else slice(None)] = True
        cov = sel & self.covered
        have = cov & (self.test_row >= 0)
        d = {"rows": int(cov.sum()), "matched": int(have.sum())}
        if not have.any():
            return d | {"corr": None, "mae": None, "speckle_ppm": None, "dropouts": int((self.dropout & sel).sum()),
                        "edge_f1": None, "thin": None}
        a = self.aligned[have].ravel()
        r = self.ref[have].ravel()
        ok = ~np.isnan(a)
        cc = np.corrcoef(a[ok], r[ok])[0, 1] if ok.sum() > 10 and a[ok].std() > 0 and r[ok].std() > 0 else float("nan")
        tp_p, nt, tp_r, nr = (float(x[have].sum()) for x in (self.e_tp_p, self.e_nt, self.e_tp_r, self.e_nr))
        p = tp_p / nt if nt else float("nan")
        rc = tp_r / nr if nr else float("nan")
        f1 = 2 * p * rc / (p + rc) if nt and nr and (p + rc) > 0 else float("nan")
        lt = float(self.light[have].sum())
        tn = float(self.thin_n[have].sum())
        rn = float(self.ring_n[have].sum())
        thin_c = None
        if tn and rn:
            tc = float(self.ring_sum[have].sum()) / rn - float(self.thin_sum[have].sum()) / tn
            rc_ = float(self.ref_ring_sum[have].sum()) / rn - float(self.ref_thin_sum[have].sum()) / tn
            thin_c = _r(tc / rc_) if rc_ > 1 else None
        return d | {
            "corr": _r(cc), "mae": _r(float(np.nanmean(self.mae[have]))),
            "speckle_ppm": _r(1e6 * float(self.speck[have].sum()) / lt, 1) if lt else None,
            "dropouts": int((self.dropout & sel).sum()),
            "edge_f1": _r(f1), "edge_p": _r(p), "edge_r": _r(rc),
            "thin_recall": _r(float(self.thin_hit[have].sum()) / tn) if tn else None,
            "thin": thin_c,
        }

    def summary(self) -> dict:
        s = self.pooled()
        s.update({"dy0": self.dy0, "dx0": _r(self.dx0, 2), "slant_px_per_1000": _r(self.slant, 3), "dx_steps": self.dx_steps,
                  "block_ncc": _r(self.block_ncc), "same_chart": self.same_chart,
                  "coverage": _r(float(self.covered.mean())), "ref_rows": int(self.ref.shape[0]),
                  "path": self.path_steps})
        return s

    def bands(self, band: int = 64) -> list[dict]:
        out = []
        for y0 in range(0, self.ref.shape[0], band):
            d = self.pooled(slice(y0, min(self.ref.shape[0], y0 + band)))
            if d["rows"]:
                out.append({"y0": y0, "y1": min(self.ref.shape[0], y0 + band)} | d)
        return out


def _r(x, n=4):
    if x is None:
        return None
    x = float(x)
    return None if math.isnan(x) else round(x, n)


def align(ref: np.ndarray, test: np.ndarray, k_win: int = 3):
    """Returns (test_row per ref row, dx per test row, blocks, info)."""
    hr, w = ref.shape
    ht = test.shape[0]
    rd, td = _down(ref), _down(test)
    blocks = _coarse(rd, td, None, 0, most=16)
    good = [b for b in blocks if b.ncc > 0.12]
    if not good:
        good = sorted(blocks, key=lambda b: -b.ncc)[:3]
    if not good:
        return None
    wts = np.array([b.ncc for b in good])
    order = np.argsort([b.dy for b in good])
    cw = np.cumsum(wts[order])
    dy_med = good[order[int(np.searchsorted(cw, cw[-1] / 2))]].dy
    blocks = _coarse(rd, td, dy_med, 60)   # second pass: near the copy's own offset
    nccs = np.array([b.ncc for b in blocks if b.ncc != 0.0]) if blocks else np.array([0.0])
    med_ncc = float(np.median(nccs)) if nccs.size else 0.0
    thr = max(0.08, 0.35 * float(np.percentile(nccs, 90))) if nccs.size else 1.0
    # ★ the shift ANCHOR from the whole overlap at full resolution: a chart of two look-alike panels side by side (DWD's
    #   North Sea SST, 12-04 09:45) matches block by block half a line out on the 4× picture; the whole page does not
    okb0 = [b for b in blocks if b.ncc >= thr]
    anchor = _global_dx(ref, test, okb0) if okb0 else None
    for b in blocks:
        b.ok = b.ncc >= thr
        if b.ok:
            if anchor is not None:
                b.dx = anchor
            b.dx, c = _fine_dx(ref, test, b)
    okb = [b for b in blocks if b.ok]
    if not okb:
        return None
    # ★ dx per block, unwrapped round the median, then median-of-3 (steps kept, single outliers dropped)
    # ★ a CIRCULAR median: shifts of −5 and +1804 are the same shift (a plain median of them is ~900 — half a line out)
    a0 = anchor if anchor is not None else okb[0].dx
    ref_dx = a0 + float(np.median(_wrap(np.array([b.dx for b in okb]) - a0, w)))
    for b in okb:
        b.dx = ref_dx + float(_wrap(b.dx - ref_dx, w))
    ys = np.array([b.t0 + BLOCK / 2 for b in okb])
    dxs = np.array([b.dx for b in okb])
    dys = np.array([b.dy for b in okb], float)
    if len(dxs) >= 3:
        sm = dxs.copy()
        for i in range(1, len(dxs) - 1):
            sm[i] = np.median(dxs[i - 1: i + 2])
        dxs_s = sm
    else:
        dxs_s = dxs
    # Theil–Sen slant
    slant = 0.0
    if len(ys) >= 3:
        i, j = np.triu_indices(len(ys), 1)
        dyy = ys[j] - ys[i]
        m = dyy > 0
        if m.any():
            slant = float(np.median((dxs[j][m] - dxs[i][m]) / dyy[m]))
    steps = int((np.abs(np.diff(dxs_s)) > 3).sum()) if len(dxs_s) > 1 else 0
    trow = np.arange(ht)
    dx_row = np.interp(trow, ys, dxs_s)
    dy_row = np.interp(trow, ys, dys)
    # ★ Viterbi: ref row = t + round(dy_row) + k
    ts = _shift_rows(test, dx_row)
    base = trow + np.round(dy_row).astype(int)
    ks = np.arange(-k_win, k_win + 1)
    cand = base[:, None] + ks[None, :]
    valid = (cand >= 0) & (cand < hr)
    sc = np.zeros(cand.shape)
    for j in range(len(ks)):
        v = valid[:, j]
        rr = _rowcorr(ts[v], ref[cand[v, j]])
        s = np.nan_to_num(rr, nan=0.0)
        sc[v, j] = s
    sc[~valid] = -5.0
    pen = {0: 0.35, 1: 0.0, 2: 0.35}
    nk = len(ks)
    acc = sc[0].copy()
    back = np.zeros((ht, nk), np.int8)
    for t in range(1, ht):
        new = np.full(nk, -1e18)
        bi = np.zeros(nk, np.int8)
        for j in range(nk):
            for i in range(nk):
                step = cand[t, j] - cand[t - 1, i]
                if step in pen:
                    v = acc[i] - pen[step]
                    if v > new[j]:
                        new[j], bi[j] = v, i
        acc = new + sc[t]
        back[t] = bi
    path = np.zeros(ht, int)
    path[-1] = int(np.argmax(acc))
    for t in range(ht - 1, 0, -1):
        path[t - 1] = back[t, path[t]]
    rmap = cand[trow, path]
    rsc = sc[trow, path]
    steps_n = np.diff(rmap)
    test_row = np.full(hr, -1, int)
    best = np.full(hr, -9.0)
    for t in range(ht):
        r = rmap[t]
        if 0 <= r < hr and rsc[t] > best[r]:
            best[r], test_row[r] = rsc[t], t
    info = {"dy0": int(round(float(np.median(dys)))), "dx0": float(_wrap(ref_dx, w)), "slant": 1000.0 * slant,
            "dx_steps": steps, "block_ncc": med_ncc, "rmap": rmap,
            "path": {"repeat": int((steps_n == 0).sum()), "skip": int((steps_n == 2).sum())}}
    return test_row, ts, blocks, info


# ── measures ─────────────────────────────────────────────────────────────────────────────────────────────────────────
def _pct_map(test: np.ndarray, ref: np.ndarray) -> np.ndarray:
    t2, t98 = np.nanpercentile(test, [2, 98])
    r2, r98 = np.nanpercentile(ref, [2, 98])
    if t98 - t2 < 1:
        return test.copy()
    return (test - t2) * ((r98 - r2) / (t98 - t2)) + r2


def _dil(b: np.ndarray) -> np.ndarray:
    o = b.copy()
    o[1:] |= b[:-1]
    o[:-1] |= b[1:]
    p = o.copy()
    p[:, 1:] |= o[:, :-1]
    p[:, :-1] |= o[:, 1:]
    return p


def _edges(b: np.ndarray) -> np.ndarray:
    e = np.zeros_like(b)
    hx = b[:, 1:] != b[:, :-1]
    e[:, 1:] |= hx
    vy = b[1:] != b[:-1]
    e[1:] |= vy
    return e


def _runlen(b: np.ndarray, axis: int) -> np.ndarray:
    """Length of the dark run each dark pixel sits in, along `axis` (0 for light pixels)."""
    a = np.moveaxis(b, axis, -1)
    n = a.shape[-1]
    idx = np.arange(n)
    start = np.where(~a, idx, -1)
    start = np.maximum.accumulate(start, axis=-1)          # last light index at or before
    end = np.where(~a, idx, n)[..., ::-1]
    end = np.minimum.accumulate(end, axis=-1)[..., ::-1]    # next light index at or after
    rl = np.where(a, end - start - 1, 0)
    return np.moveaxis(rl, -1, axis)


def score(ref: np.ndarray, test: np.ndarray) -> Result | None:
    ref = ref.astype(np.float32)
    test = match_width(test.astype(np.float32), ref.shape[1])
    al = align(ref, test)
    hr, w = ref.shape
    if al is None:
        return None
    test_row, ts, blocks, info = al
    rmap = info["rmap"]
    lo = max(0, int(rmap.min()))
    hi = min(hr - 1, int(rmap.max()))
    covered = np.zeros(hr, bool)
    covered[lo: hi + 1] = True
    have = test_row >= 0
    aligned = np.full(ref.shape, np.nan, np.float32)
    aligned[have] = ts[test_row[have]]
    aligned = np.where(np.isnan(aligned), np.nan, _pct_map(aligned, ref))
    corr = np.full(hr, np.nan)
    corr[have] = _rowcorr(aligned[have], ref[have])
    mae = np.full(hr, np.nan)
    mae[have] = np.abs(aligned[have] - ref[have]).mean(axis=1) / 255.0
    rp10, rp90 = np.percentile(ref, [10, 90])
    mid = (rp10 + rp90) / 2
    rb = ref < mid
    tb = np.where(np.isnan(aligned), False, aligned < mid)
    # speckle: test dark with all 8 neighbours light; reference light in the 3×3
    cnt = np.zeros(tb.shape, np.int16)
    pad = np.pad(tb, 1).astype(np.int16)
    for dy in (-1, 0, 1):
        for dx in (-1, 0, 1):
            if dy or dx:
                cnt += pad[1 + dy: 1 + dy + hr, 1 + dx: 1 + dx + w]
    iso = tb & (cnt == 0)
    rdil = _dil(rb)
    speck = (iso & ~rdil).sum(axis=1)
    light = (~rdil).sum(axis=1)
    er, et = _edges(rb), _edges(tb)
    # rows without a test line give no test edges — and must not count; restrict to have rows
    erd, etd = _dil(er), _dil(et)
    e_tp_p = (et & erd).sum(axis=1)
    e_nt = et.sum(axis=1)
    e_tp_r = (er & etd).sum(axis=1)
    e_nr = er.sum(axis=1)
    thin = rb & ((_runlen(rb, 1) <= 4) | (_runlen(rb, 0) <= 4))
    thin_hit = (thin & _dil(tb)).sum(axis=1)
    thin_n = thin.sum(axis=1)
    ring = _dil(_dil(_dil(thin))) & ~rdil
    a0 = np.nan_to_num(aligned, nan=0.0)
    thin_sum = np.where(thin, a0, 0).sum(axis=1)
    ring_sum = np.where(ring, a0, 0).sum(axis=1)
    ring_n = ring.sum(axis=1)
    ref_thin_sum = np.where(thin, ref, 0).sum(axis=1)
    ref_ring_sum = np.where(ring, ref, 0).sum(axis=1)
    content = ref.std(axis=1) > 10
    # dropouts
    loc = np.full(hr, np.nan)
    cc = np.where(have & content, corr, np.nan)
    for y in range(hr):
        win = cc[max(0, y - 32): y + 33]
        if np.isfinite(win).sum() >= 8:
            loc[y] = np.nanmedian(win)
    tflat = np.zeros(hr, bool)
    tflat[have] = np.nanstd(aligned[have], axis=1) < 2
    bad = have & content & (tflat | (np.nan_to_num(corr, nan=0) < np.maximum(0.05, 0.25 * np.nan_to_num(loc, nan=0))))
    dropout = covered & content & (~have | bad)
    # rows not covered never count anywhere
    for a in (corr, mae):
        a[~covered] = np.nan
    res = Result(ref=ref, aligned=aligned, test_row=np.where(covered, test_row, -1), corr=corr, mae=mae, speck=speck,
                 light=light, e_tp_p=e_tp_p, e_nt=e_nt, e_tp_r=e_tp_r, e_nr=e_nr, thin_hit=thin_hit, thin_n=thin_n, thin_sum=thin_sum, ring_sum=ring_sum, ring_n=ring_n,
                 ref_thin_sum=ref_thin_sum, ref_ring_sum=ref_ring_sum,
                 dropout=dropout, content=content, covered=covered, blocks=blocks, dy0=info["dy0"], dx0=info["dx0"],
                 slant=info["slant"], dx_steps=info["dx_steps"], block_ncc=info["block_ncc"],
                 same_chart=info["block_ncc"] >= 0.15, path_steps=info["path"])
    return res


# ── pictures ─────────────────────────────────────────────────────────────────────────────────────────────────────────
def side_by_side(res: Result, path: str, rows: slice | None = None, labels=("reference", "test aligned", "difference"),
                 scale: float = 0.5, marks: np.ndarray | None = None, cols: slice | None = None):
    """REF | ALIGNED TEST | DIFF (grey = agree, dark = test darker, light = test lighter); `marks` (bool per ref row) draws
    a red tick down the left of the aligned copy."""
    sl = rows or slice(0, res.ref.shape[0])
    cs = cols or slice(0, res.ref.shape[1])
    r = res.ref[sl, cs]
    a = res.aligned[sl, cs]
    miss = np.isnan(a)
    a2 = np.where(miss, 128, a)
    d = np.clip(128 + (a2 - r) / 2, 0, 255)
    d[miss] = 128
    gap = np.full((r.shape[0], 12), 255, np.float32)
    img = np.concatenate([r, gap, a2, gap, d], axis=1).clip(0, 255).astype(np.uint8)
    rgb = np.stack([img] * 3, axis=-1)
    if marks is not None:
        m = marks[sl]
        x0 = r.shape[1] + 12
        rgb[m, x0: x0 + 10] = (220, 30, 30)
    im = Image.fromarray(rgb)
    if scale != 1:
        im = im.resize((max(1, int(im.width * scale)), max(1, int(im.height * scale))), Image.LANCZOS)
    im.save(path)


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("ref")
    ap.add_argument("test")
    ap.add_argument("--band", type=int, default=64, help="reference lines per band (default 64)")
    ap.add_argument("--json", help="write the summary + bands as JSON here")
    ap.add_argument("--csv", help="write per-band rows as CSV here")
    ap.add_argument("--png", help="write reference | aligned test | difference here")
    ap.add_argument("--quiet", action="store_true")
    a = ap.parse_args(argv)
    res = score(load_grey(a.ref), load_grey(a.test))
    if res is None:
        print(json.dumps({"error": "no alignment found"}))
        return 2
    s = res.summary()
    bands = res.bands(a.band)
    if a.json:
        with open(a.json, "w") as f:
            json.dump({"summary": s, "bands": bands}, f, indent=1)
    if a.csv:
        keys = ["y0", "y1", "rows", "matched", "corr", "mae", "speckle_ppm", "dropouts", "edge_f1", "edge_p", "edge_r", "thin", "thin_recall"]
        with open(a.csv, "w") as f:
            f.write(",".join(keys) + "\n")
            for b in bands:
                f.write(",".join("" if b.get(k) is None else str(b.get(k)) for k in keys) + "\n")
    if a.png:
        side_by_side(res, a.png)
    if not a.quiet:
        print(json.dumps(s))
        for b in bands:
            print(f"  rows {b['y0']:5d}-{b['y1']:5d}  corr {b['corr']}  mae {b['mae']}  speckle {b['speckle_ppm']}  "
                  f"drop {b['dropouts']}  edgeF1 {b['edge_f1']}  thin {b['thin']}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
