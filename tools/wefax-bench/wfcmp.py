"""wfcmp.py <ref.pgm> <name=variant.pgm>... — WEFAX chart fidelity against the reference (variant a: NR off, fixed BW).
Per variant: alignment (line offset, column shift, found by cross-correlation), then on the overlap:
  corr / MAE / PSNR vs ref, grey-level map (least-squares slope + offset), mean level on the ref's white / black areas,
  edge sharpness (mean |horizontal gradient| on the ref's strongest edges, as a % of the ref's own),
  noise in plain areas (std of pixel - 3x3 median where the ref is flat), ref's own plain-area noise for scale."""
import sys, numpy as np

def readpgm(p):
    b = open(p, 'rb').read()
    parts = b.split(b'\n', 3)
    w, h = map(int, parts[1].split()); return np.frombuffer(parts[3][:w * h], np.uint8).reshape(h, w).astype(np.float32)

def med3(a):
    s = np.stack([np.roll(np.roll(a, dy, 0), dx, 1) for dy in (-1, 0, 1) for dx in (-1, 0, 1)])
    return np.median(s, 0)

def align(ref, v):
    # column shift: circular xcorr of the mean-removed column profiles of many lines; line offset: row profiles
    H = min(ref.shape[0], v.shape[0]); W = ref.shape[1]
    best = (-2, 0, 0)
    for dl in range(-20, 21):
        a = ref[max(0, dl):H + min(0, dl)]; b = v[max(0, -dl):H + min(0, -dl)]
        n = min(len(a), len(b)); a = a[:n]; b = b[:n]
        A = np.fft.rfft(a - a.mean(1, keepdims=True), axis=1); B = np.fft.rfft(b - b.mean(1, keepdims=True), axis=1)
        xc = np.fft.irfft((A * np.conj(B)).sum(0), n=W)
        k = int(np.argmax(xc)); c = xc[k] / (np.sqrt(((a - a.mean(1, keepdims=True)) ** 2).sum() * ((b - b.mean(1, keepdims=True)) ** 2).sum()) + 1e-9)
        if c > best[0]: best = (c, dl, k)
    _, dl, k = best
    sh = -(W - k) if k > W // 2 else k
    return dl, sh

def main():
    ref = readpgm(sys.argv[1])
    W = ref.shape[1]
    g = np.abs(np.diff(ref, axis=1)); edge = g > np.percentile(g, 98)
    loc = np.abs(ref - med3(ref)); flat = (med3(loc) < 6)
    # local flatness: 5x5 window std low
    pad = np.pad(ref, 2, mode='edge')
    win = np.stack([pad[dy:dy + ref.shape[0], dx:dx + W] for dy in range(5) for dx in range(5)])
    flat = win.std(0) < np.percentile(win.std(0), 30)
    white = ref > 200; black = ref < 55
    refnoise = (ref - med3(ref))[flat].std()
    print('ref %s: %dx%d, plain-area noise %.2f, edges %d px, white %.1f %%, black %.1f %%' % (sys.argv[1], W, ref.shape[0], refnoise, edge.sum(), 100 * white.mean(), 100 * black.mean()))
    print('%-14s %5s %5s %6s %6s %6s %7s %7s %7s %7s %8s %8s' % ('variant', 'dLine', 'dCol', 'corr', 'MAE', 'PSNR', 'slope', 'offset', 'white', 'black', 'edge%', 'noise'))
    rows = []
    for arg in sys.argv[2:]:
        name, p = arg.split('=', 1)
        v = readpgm(p)
        dl, sh = align(ref, v)
        vv = np.roll(v, sh, 1)
        H = min(ref.shape[0], v.shape[0])
        a = ref[max(0, dl):H + min(0, dl)]; b = vv[max(0, -dl):H + min(0, -dl)]
        n = min(len(a), len(b)); a = a[:n]; b = b[:n]
        e = edge[max(0, dl):][:n]; fl = flat[max(0, dl):][:n]; wh = white[max(0, dl):][:n]; bl = black[max(0, dl):][:n]
        corr = np.corrcoef(a.ravel(), b.ravel())[0, 1]
        mae = np.abs(a - b).mean(); mse = ((a - b) ** 2).mean(); psnr = 10 * np.log10(255 ** 2 / max(mse, 1e-9))
        A = a.ravel().astype(np.float64); B = b.ravel().astype(np.float64); slope = np.cov(A, B)[0, 1] / A.var(); off = B.mean() - slope * A.mean()
        gb = np.abs(np.diff(b, axis=1)); ga = np.abs(np.diff(a, axis=1))
        edgepct = 100 * gb[e].mean() / ga[e].mean()
        noise = (b - med3(b))[fl].std()
        print('%-14s %5d %5d %6.4f %6.2f %6.2f %7.3f %7.2f %7.1f %7.1f %8.1f %8.2f' % (name, dl, sh, corr, mae, psnr, slope, off, b[wh].mean(), b[bl].mean(), edgepct, noise))
    print('(ref white mean %.1f, black mean %.1f)' % (ref[white].mean(), ref[black].mean()))

main()
