"""ft8nnlib.py — ★ V12 12-10 (ft8-nn) shared pieces: ft8nn's record, the FT8 frame, the net, feature-domain augmentation.

Rec (ft8nn.cpp, 5,176 bytes): slot f8, dt hz start f0 f4, snr kind pass syncHits i4, tones u1[80], re f4[632], im f4[632].
re/im = the second look's matched filter, [symbol][tone], phase-referenced to the slot (so symbol groups add coherently).
"""
import numpy as np

REC = np.dtype([('slot', '<f8'), ('dt', '<f4'), ('hz', '<f4'), ('start', '<f4'), ('f0', '<f4'),
                ('snr', '<i4'), ('kind', '<i4'), ('pass', '<i4'), ('sync', '<i4'), ('tones', 'u1', 80),
                ('re', '<f4', 632), ('im', '<f4', 632)])
assert REC.itemsize == 5176
GRAY = np.array([0, 1, 3, 2, 5, 6, 4, 7])               # kFT8_Gray_map: 3 codeword bits (MSB first) → tone
INV = np.argsort(GRAY)                                   # tone → the 3-bit value
DATA = np.r_[7:36, 43:72]                                # the 58 data symbols, codeword order
COSTAS = np.array([3, 1, 4, 0, 6, 5, 2])
SYNC = np.r_[0:7, 36:43, 72:79]
# BITS[t] = the 3 bits a tone carries; MASK[b][t] = 1 where bit b of tone t is 1
BITS = np.array([[(INV[t] >> 2) & 1, (INV[t] >> 1) & 1, INV[t] & 1] for t in range(8)])


def load(path):
    return np.fromfile(path, dtype=REC)


def cplx(r):
    """records → complex [n, 79, 8]"""
    return (r['re'] + 1j * r['im']).reshape(-1, 79, 8).astype(np.complex64)


def norm(c):
    """scale each signal by the median bin power (≈ the noise: 7 of a symbol's 8 bins hold none)"""
    p = np.median(np.abs(c.reshape(len(c), -1)) ** 2, axis=1)
    return c / np.sqrt(np.maximum(p, 1e-12))[:, None, None]


def tone_llr_to_bits(logp):
    """tone log-posteriors [n, 79, 8] → 174 bit LLRs log p(1)/p(0), codeword order"""
    lp = logp[:, DATA, :]                                       # [n, 58, 8]
    out = np.empty((len(lp), 58, 3), np.float32)
    for b in range(3):
        one = BITS[:, b] == 1
        out[:, :, b] = np.logaddexp.reduce(lp[:, :, one], axis=2) - np.logaddexp.reduce(lp[:, :, ~one], axis=2)
    return out.reshape(len(lp), 174)


def classical_llr(c):
    """the one-symbol noncoherent max-log detector (FtxFine::llrGroup(1)): sqrt(max |x|² over bit=1) − (bit=0)"""
    m = np.abs(c[:, DATA, :])
    out = np.empty((len(c), 58, 3), np.float32)
    for b in range(3):
        one = BITS[:, b] == 1
        out[:, :, b] = m[:, :, one].max(2) - m[:, :, ~one].max(2)
    return out.reshape(len(c), 174)


def ft8lib_scale(L):
    """ft8_lib's normalisation: each codeword's LLRs scaled to variance 24"""
    v = L.var(axis=1, keepdims=True)
    return L * np.sqrt(24.0 / np.maximum(v, 1e-12))


# ── feature-domain augmentation (strong decodes → hard examples, the label unchanged) ───────────────────────────────
def augment(c, tones, rng, pool=None):
    """c [79,8] complex (normalised), tones [79]. Noise, fading, drift (phase), QRM — each at random."""
    c = c.copy()
    sig = np.mean(np.abs(c[np.arange(79), tones]) ** 2)
    if rng.random() < 0.7:                                      # fading: a smooth complex gain (Rayleigh/Rician)
        rho = np.exp(-rng.uniform(0.02, 0.8))                   # per symbol: Doppler ~0.02–1.5 Hz at 6.25 Bd
        g = np.empty(79, np.complex64); z = (rng.normal() + 1j * rng.normal()) / np.sqrt(2)
        for s in range(79):
            z = rho * z + np.sqrt(1 - rho * rho) * (rng.normal() + 1j * rng.normal()) / np.sqrt(2); g[s] = z
        k = rng.uniform(0, 4)                                   # Rician K: 0 = pure Rayleigh
        g = (np.sqrt(k / (k + 1)) + np.sqrt(1 / (k + 1)) * g)
        c *= g[:, None]
    if rng.random() < 0.5:                                      # drift: a residual frequency ramp (phase only)
        a = rng.uniform(-0.03, 0.03); s = np.arange(79)
        c *= np.exp(1j * (a * s * s / 2 + rng.uniform(-0.2, 0.2) * s))[:, None]
    if pool is not None and rng.random() < 0.4:                 # QRM: another real signal, shifted in tone and time
        q = pool[rng.integers(len(pool))].copy()
        dt, df = rng.integers(-20, 21), rng.integers(-6, 7)
        q = np.roll(q, dt, axis=0)
        if df > 0: q[:, df:] = q[:, :-df]; q[:, :df] = 0
        elif df < 0: q[:, :df] = q[:, -df:]; q[:, df:] = 0
        c += q * np.sqrt(rng.uniform(0.05, 2.0) * sig / max(np.mean(np.abs(q) ** 2) * 8, 1e-9))
    # noise last: down to near the threshold (signal bins ~ 0.3–3 × the noise bin)
    tgt = 10 ** rng.uniform(-0.6, 0.6)
    n0 = max(sig / tgt - 1.0, 0.0)
    c += np.sqrt(n0 / 2) * (rng.normal(size=c.shape) + 1j * rng.normal(size=c.shape))
    c *= np.exp(1j * rng.uniform(0, 2 * np.pi))
    return c


def features(c):
    """complex [n,79,8] (normalised) → net input [n, 24, 79]: re, im, log power per tone"""
    p = np.log1p(np.abs(c) ** 2)
    x = np.concatenate([c.real, c.imag, p], axis=2)             # [n, 79, 24]
    return np.ascontiguousarray(x.transpose(0, 2, 1)).astype(np.float32)


def make_net(width=64):
    import torch.nn as nn
    class Net(nn.Module):
        """Tiny: 24 → width, 4 dilated conv layers over the 79 symbols (a ±31-symbol view), → 8 tone logits a symbol."""
        def __init__(self):
            super().__init__()
            L = []; ch = 24
            for d in (1, 1, 2, 4, 8):
                L += [nn.Conv1d(ch, width, 5, padding=2 * d, dilation=d), nn.GELU()]; ch = width
            L += [nn.Conv1d(width, 8, 1)]
            self.f = nn.Sequential(*L)
        def forward(self, x): return self.f(x)        # [n, 8, 79]
    return Net()
