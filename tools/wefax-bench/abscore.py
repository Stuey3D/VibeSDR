"""abscore.py REF.png name=VARIANT.png ... [--band N] — score decodes of the SAME chart (another frequency's copy, or the
same recording another way) against a ground-truth decode. Global alignment (line offset + column shift, FFT xcorr), then
per band of N rows (default 160) a local column re-alignment (±6 px — slant / drift between copies) and corr / MAE there.
Prints one table: whole-chart corr / MAE / edge% / then per-band corr."""
import sys, numpy as np
from PIL import Image
def load(p): return np.asarray(Image.open(p).convert('L')).astype(np.float32)
def xshift(a, b, W):
    A = np.fft.rfft(a - a.mean(1, keepdims=True), axis=1); B = np.fft.rfft(b - b.mean(1, keepdims=True), axis=1)
    xc = np.fft.irfft((A * np.conj(B)).sum(0), n=W); k = int(np.argmax(xc)); return (-(W - k) if k > W // 2 else k), xc[k]
def align(ref, v):
    H = min(len(ref), len(v)); W = ref.shape[1]; best = (-1e30, 0, 0)
    for dl in range(-40, 41):
        a = ref[max(0, dl):H + min(0, dl)]; b = v[max(0, -dl):H + min(0, -dl)]; n = min(len(a), len(b))
        sh, c = xshift(a[:n], b[:n], W)
        c /= np.sqrt(((a[:n] - a[:n].mean(1, keepdims=True)) ** 2).sum() * ((b[:n] - b[:n].mean(1, keepdims=True)) ** 2).sum()) + 1e-9
        if c > best[0]: best = (c, dl, sh)
    return best[1], best[2]
args = [a for a in sys.argv[1:] if not a.startswith('--')]; band = 160
if '--band' in sys.argv: band = int(sys.argv[sys.argv.index('--band') + 1]); args = [a for a in args if a != str(band)]
ref = load(args[0]); W = ref.shape[1]
g = np.abs(np.diff(ref, axis=1)); edge = g > np.percentile(g, 98)
rows = []
for arg in args[1:]:
    nm, p = arg.split('=', 1); v = load(p)
    if v.shape[1] != W: print(nm, 'width differs'); continue
    dl, sh = align(ref, v); v = np.roll(v, sh, 1)
    H = min(len(ref), len(v)); a = ref[max(0, dl):H + min(0, dl)]; b = v[max(0, -dl):H + min(0, -dl)]; n = min(len(a), len(b)); a = a[:n]; b = b[:n]
    e = edge[max(0, dl):][:n]
    # ★ a FRACTIONAL row shift (linear interpolation, -0.9…+0.9): two decodes whose line clocks started a fraction of a line
    #   apart (the canceller's fixed 0.3 s delay, a phasing pulse read 0.3 % later) sample the page on different row
    #   boundaries — worth ~0.01 corr on its own, which would swamp what is being measured
    bestf = (-2, 0.0, b)
    for f in np.arange(-0.9, 0.91, 0.1):
        if f >= 0: bf = (1 - f) * b + f * np.vstack([b[1:], b[-1:]])
        else: bf = (1 + f) * b - f * np.vstack([b[:1], b[:-1]])
        c = np.corrcoef(a.ravel(), bf.ravel())[0, 1]
        if c > bestf[0]: bestf = (c, f, bf)
    b = bestf[2]; frac = bestf[1]
    bands = []; bb = b.copy()
    for y in range(0, n, band):
        ra, rb = a[y:y + band], b[y:y + band]
        best = (-2, 0)
        for d in range(-6, 7):
            c = np.corrcoef(ra.ravel(), np.roll(rb, d, 1).ravel())[0, 1]
            if c > best[0]: best = (c, d)
        bb[y:y + band] = np.roll(rb, best[1], 1); bands.append(best[0])
    corr = np.corrcoef(a.ravel(), bb.ravel())[0, 1]; mae = np.abs(a - bb).mean()
    edg = 100 * np.abs(np.diff(bb, axis=1))[e[:, :-1] if e.shape[1] == W else e].mean() / np.abs(np.diff(a, axis=1))[e[:, :-1] if e.shape[1] == W else e].mean() if False else \
          100 * np.abs(np.diff(bb, axis=1))[e].mean() / np.abs(np.diff(a, axis=1))[e].mean()
    rows.append((nm, dl + frac, sh, corr, mae, edg, bands))
print('ref %s %dx%d; bands of %d rows (each re-aligned ±6 px)' % (args[0], W, len(ref), band))
print('%-22s %5s %5s %6s %6s %6s  per-band corr' % ('variant', 'dLine', 'dCol', 'corr', 'MAE', 'edge%'))
for nm, dl, sh, c, m, e, bs in rows:
    print('%-22s %5.1f %5d %6.4f %6.2f %6.1f  %s' % (nm, dl, sh, c, m, e, ' '.join('%.3f' % x for x in bs)))
