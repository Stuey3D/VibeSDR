"""abpair.py OFF.png ON.png OUT_PREFIX [crop_w crop_h] — the tracking filter A/B's pictures (test-iq-holes --ab, 12-04).
Aligns ON to OFF (line offset + circular column shift, as wfcmp), then writes
  OUT_PREFIX_full.png  off | on, each downscaled to 900 px wide (labelled)
  OUT_PREFIX_1to1.png  off | on, a crop at 1:1 — the region of OFF with the most fine detail (edges), same place in ON
and prints the crop's position plus a few numbers on it (edge density, plain-area grain)."""
import os, sys, numpy as np
from PIL import Image, ImageDraw

def load(p): return np.asarray(Image.open(p).convert('L')).astype(np.float32)

def align(ref, v):
    H = min(ref.shape[0], v.shape[0]); W = ref.shape[1]; best = (-2, 0, 0)
    for dl in range(-20, 21):
        a = ref[max(0, dl):H + min(0, dl)]; b = v[max(0, -dl):H + min(0, -dl)]
        n = min(len(a), len(b)); a = a[:n]; b = b[:n]
        A = np.fft.rfft(a - a.mean(1, keepdims=True), axis=1); B = np.fft.rfft(b - b.mean(1, keepdims=True), axis=1)
        xc = np.fft.irfft((A * np.conj(B)).sum(0), n=W); k = int(np.argmax(xc))
        c = xc[k] / (np.sqrt(((a - a.mean(1, keepdims=True)) ** 2).sum() * ((b - b.mean(1, keepdims=True)) ** 2).sum()) + 1e-9)
        if c > best[0]: best = (c, dl, k)
    c, dl, k = best
    return dl, (-(W - k) if k > W // 2 else k), c

def label(img, text):
    im = Image.fromarray(np.clip(img, 0, 255).astype(np.uint8)).convert('RGB')
    d = ImageDraw.Draw(im); d.rectangle([0, 0, 8 * len(text) + 10, 18], fill=(255, 255, 0)); d.text((5, 3), text, fill=(0, 0, 0))
    return im

def side(a, b, la, lb, gap=12):
    A = label(a, la); B = label(b, lb)
    out = Image.new('RGB', (A.width + B.width + gap, max(A.height, B.height)), (200, 0, 0)); out.paste(A, (0, 0)); out.paste(B, (A.width + gap, 0))
    return out

off, on = load(sys.argv[1]), load(sys.argv[2]); pre = sys.argv[3]
cw = int(sys.argv[4]) if len(sys.argv) > 4 else 700; chh = int(sys.argv[5]) if len(sys.argv) > 5 else 600
dl, sh, c = align(off, on)
on2 = np.roll(on, sh, 1)
H = min(off.shape[0], on2.shape[0]); a = off[max(0, dl):H + min(0, dl)]; b = on2[max(0, -dl):H + min(0, -dl)]
n = min(len(a), len(b)); a = a[:n]; b = b[:n]
print('aligned: dLine %d dCol %d xcorr %.3f, %d common lines (off %d, on %d)' % (dl, sh, c, n, off.shape[0], on.shape[0]))
W = a.shape[1]; s = 900 / W
def small(x): return np.asarray(Image.fromarray(x.astype(np.uint8)).resize((900, max(1, int(x.shape[0] * s))), Image.LANCZOS)).astype(np.float32)
LA, LB = os.environ.get('LABELS', 'TRACKER OFF|TRACKER ON (auto)').split('|')
side(small(a), small(b), LA, LB).save(pre + '_full.png')
# the most detailed region of OFF: local edge density (horizontal + vertical gradient), skipping 40 px top rows and the margin bar
chh = min(chh, n - 41); cw = min(cw, W)
g = np.abs(np.diff(a, axis=1, prepend=a[:, :1])) + np.abs(np.diff(a, axis=0, prepend=a[:1]))
# integral image
I = np.pad(g, ((1, 0), (1, 0))).cumsum(0).cumsum(1)
best = (-1, 0, 0)
for y in range(40, n - chh, 25):
    for x in range(0, max(1, W - cw), 25):
        v = I[y + chh, x + cw] - I[y, x + cw] - I[y + chh, x] + I[y, x]
        # avoid regions dominated by solid black (the margin bar / black areas): penalise dark fraction
        if v > best[0]:
            blk = (a[y:y + chh, x:x + cw] < 60).mean()
            if blk < 0.35: best = (v, y, x)
_, y, x = best
import os
if os.environ.get('CROP'): x, y = map(int, os.environ['CROP'].split(','))   # a fixed place (e.g. the clean chart's most detailed)
ca, cb = a[y:y + chh, x:x + cw], b[y:y + chh, x:x + cw]
side(ca, cb, 'OFF 1:1 x%d y%d' % (x, y), 'ON 1:1').save(pre + '_1to1.png')
def med3(z): return np.median(np.stack([np.roll(np.roll(z, dy, 0), dx, 1) for dy in (-1, 0, 1) for dx in (-1, 0, 1)]), 0)
for nm, z in (('off', ca), ('on', cb)):
    gz = np.abs(np.diff(z, axis=1)); grain = (z - med3(z))[(z > 180)].std()
    print('crop %-3s: mean |dx| %.2f, dark px %.1f %%, grain on white paper (σ of px − 3×3 median) %.2f' % (nm, gz.mean(), 100 * (z < 128).mean(), grain))
print('crop at x %d y %d (%dx%d)' % (x, y, cw, chh))
# the grain's SHAPE over the whole common chart: autocorrelation of (px − 9×9 box mean) along the line (x) and across lines (y),
# and the mean length of dark runs along the line — a tracker that smears dots into dashes raises the x figures, not the y
def boxmean(z, r=4):
    I = np.pad(z, ((r + 1, r), (r + 1, r)), mode='edge').cumsum(0).cumsum(1); k = 2 * r + 1
    return (I[k:, k:] - I[:-k, k:] - I[k:, :-k] + I[:-k, :-k]) / (k * k)
for nm, z in (('off', a), ('on', b)):
    d = z - boxmean(z); d = d - d.mean()
    ac = lambda dx, dy: (d[dy:, dx:] * d[:d.shape[0] - dy, :d.shape[1] - dx]).mean() / (d * d).mean()
    dk = z < 128; runs = []
    for row in dk[::3]:
        e = np.diff(np.concatenate([[0], row.astype(np.int8), [0]])); st = np.where(e == 1)[0]; en = np.where(e == -1)[0]; runs.extend(en - st)
    runs = np.array(runs)
    print('grain %-3s: autocorr along line lag1 %.2f lag3 %.2f lag6 %.2f | across lines lag1 %.2f lag2 %.2f | dark runs along line: mean %.1f px, ≥8 px %.1f %%' % (
        nm, ac(1, 0), ac(3, 0), ac(6, 0), ac(0, 1), ac(0, 2), runs.mean(), 100 * (runs >= 8).mean()))
