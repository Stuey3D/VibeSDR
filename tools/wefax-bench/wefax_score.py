#!/usr/bin/env python3
"""wefax_score.py — how close a decoded WEFAX picture is to the picture that was sent (clean-room, 2026-12-02).

  wefax_score.py truth.png decoded.pgm [--lines 300] [--fit]   → one JSON line

  dx        where the truth's column 0 landed (circular px; 0 = phased exactly) — the LINE-ALIGNMENT ERROR is |dx|
  dy        the decoded line the truth's line 0 landed on
  slant     the picture's lean, px a line (a least-squares line through the best shift of each 25-line band)
  slantRes  RMS of the bands about that line, px (wobble the lean does not explain)
  psnr      dB, the aligned picture against the truth on 0…1 (with --fit: after the best gain + offset — fair to a decoder
            whose grey scale is not the truth's)
  ssim      mean SSIM over 8×8 windows (Wang et al. 2004 constants, box window), same alignment and fit
numpy + Pillow only.
"""
import argparse
import json

import numpy as np
from PIL import Image


def load_pgm(p):
    return np.asarray(Image.open(p).convert('L'), dtype=np.float64) / 255.0


def xcorr_rows(a, b):
    """Σ over rows of the circular cross-correlation of a's rows with b's rows (both mean-removed)."""
    A = np.fft.rfft(a - a.mean(axis=1, keepdims=True), axis=1)
    B = np.fft.rfft(b - b.mean(axis=1, keepdims=True), axis=1)
    return np.fft.irfft((A * np.conj(B)).sum(axis=0), n=a.shape[1])


def ssim(x, y, win=8):
    C1, C2 = (0.01) ** 2, (0.03) ** 2
    H, W = x.shape
    H -= H % win; W -= W % win
    x = x[:H, :W].reshape(H // win, win, W // win, win).transpose(0, 2, 1, 3).reshape(-1, win * win)
    y = y[:H, :W].reshape(H // win, win, W // win, win).transpose(0, 2, 1, 3).reshape(-1, win * win)
    mx, my = x.mean(1), y.mean(1)
    vx, vy = x.var(1), y.var(1)
    cxy = ((x - mx[:, None]) * (y - my[:, None])).mean(1)
    s = ((2 * mx * my + C1) * (2 * cxy + C2)) / ((mx * mx + my * my + C1) * (vx + vy + C2))
    return float(s.mean())


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('truth'); ap.add_argument('decoded')
    ap.add_argument('--lines', type=int, default=300)
    ap.add_argument('--fit', action='store_true')
    ap.add_argument('--maxdy', type=int, default=120)
    a = ap.parse_args()
    D = load_pgm(a.decoded)
    W = D.shape[1]
    im = Image.open(a.truth).convert('L')
    if im.width != W:
        im = im.resize((W, round(im.height * W / im.width)), Image.LANCZOS)
    T = np.asarray(im, dtype=np.float64)[:a.lines] / 255.0
    L = min(a.lines, T.shape[0])
    band = slice(20, L - 20, 3)
    best = (-1e18, 0, 0)
    for dy in range(-20, a.maxdy + 1):
        rows = np.arange(L)[band] + dy
        ok = (rows >= 0) & (rows < D.shape[0])
        if ok.sum() < 10:
            continue
        c = xcorr_rows(D[rows[ok]], T[np.arange(L)[band][ok]])
        k = int(np.argmax(c))
        if c[k] > best[0]:
            best = (c[k], dy, k)
    _, dy, dx = best
    dxs = dx if dx <= W // 2 else dx - W
    # slant: each 25-line band's best shift
    ys, xs = [], []
    for y0 in range(0, L - 25, 25):
        rows = np.arange(y0, y0 + 25)
        dr = rows + dy
        ok = (dr >= 0) & (dr < D.shape[0])
        if ok.sum() < 20:
            continue
        seg = T[rows[ok]]
        if seg.std() < 0.02:
            continue
        c = xcorr_rows(D[dr[ok]], seg)
        k = int(np.argmax(c)); k = k if k <= W // 2 else k - W
        ys.append(y0 + 12); xs.append(k)
    slant, res = 0.0, 0.0
    if len(ys) >= 3:
        p = np.polyfit(ys, np.unwrap(np.array(xs, dtype=float), period=W), 1)
        slant = float(p[0])
        res = float(np.sqrt(np.mean((np.polyval(p, ys) - np.unwrap(np.array(xs, dtype=float), period=W)) ** 2)))
    # aligned picture
    rows = np.arange(L) + dy
    ok = (rows >= 0) & (rows < D.shape[0])
    X = np.roll(D[rows[ok]], -dx, axis=1)
    Y = T[ok]
    if a.fit:
        A = np.vstack([X.ravel(), np.ones(X.size)]).T
        g, o = np.linalg.lstsq(A, Y.ravel(), rcond=None)[0]
        X = np.clip(X * g + o, 0, 1)
    mse = float(np.mean((X - Y) ** 2))
    psnr = 10 * np.log10(1.0 / max(mse, 1e-12))
    print(json.dumps({'dx': dxs, 'dy': int(dy), 'lines': int(ok.sum()), 'slant': round(slant, 4), 'slantRes': round(res, 2),
                      'psnr': round(psnr, 2), 'ssim': round(ssim(X, Y), 4)}))


if __name__ == '__main__':
    main()
