# SNR estimator study on real IQ (96 kHz UberSDR iq96 captures). Emulates the server's spectrum: FFT of nfft points with a
# Hann window, |X|^2/N^2 in dB, FFT_AVG=4 frames averaged in dB, an averaged row every 50 ms (20 Hz).
import sys, numpy as np
FS = 96000.0
def rows(x, nfft, hop_s=0.0125, avg=4):
    hop = int(FS*hop_s); w = np.hanning(nfft).astype(np.float32)
    n = (len(x)-nfft)//hop
    idx = np.arange(nfft)[None,:] + hop*np.arange(n)[:,None]
    X = np.fft.fftshift(np.fft.fft(x[idx]*w, axis=1), axes=1)
    db = 10*np.log10(np.abs(X)**2/(nfft*nfft) + 1e-30)
    m = (n//avg)*avg
    return db[:m].reshape(-1, avg, nfft).mean(axis=1)   # dB-averaged, like fftAccum
def est(r, cb, hw2, mode, wbins, pct=10, glob=None):
    ch = r[:, cb-hw2:cb+hw2+1]
    P = (10**(ch/10)).sum(axis=1); nb = 2*hw2+1
    if mode == 'binpk-glob':   # today's chan − floor (per-bin peak vs capture-wide 25th pct)
        return ch.max(axis=1) - np.percentile(r[:, ::4], 25, axis=1)
    if mode == 'chan-glob':
        f = np.percentile(r[:, ::4], 25, axis=1)
    else:
        lo, hi = max(0, cb-wbins), min(r.shape[1], cb+wbins+1)
        win = np.concatenate([r[:, lo:cb-hw2], r[:, cb+hw2+1:hi]], axis=1)   # the channel itself excluded
        f = np.percentile(win, pct, axis=1)
        if mode == 'chan-win-min':   # + minimum statistics: the lowest window floor over the last ~2 s, rising ≤1 dB/s
            g = f.copy()
            for i in range(1, len(g)): g[i] = min(f[i], g[i-1] + 0.05)
            f = g
    return 10*np.log10(np.maximum(P/(nb*10**(f/10)), 1e-9))
def load(p, secs=60):
    return np.fromfile(p, dtype=np.complex64)[:int(FS*secs)]
def binmin(r, rise=0.15):
    """per-bin minimum statistics: m = min(v, m + rise) each 50 ms row (rise dB/row)."""
    m = r.copy()
    for i in range(1, len(r)): m[i] = np.minimum(r[i], m[i-1] + rise)
    return m
def est_binmin(r, m, cb, hw2, wbins, pct=50):
    ch = r[:, cb-hw2:cb+hw2+1]; P = (10**(ch/10)).sum(axis=1); nb = 2*hw2+1
    lo, hi = max(0, cb-wbins), min(r.shape[1], cb+wbins+1)
    win = np.concatenate([m[:, lo:cb-hw2], m[:, cb+hw2+1:hi]], axis=1)
    f = np.percentile(win, pct, axis=1)
    return 10*np.log10(np.maximum(P/(nb*10**(f/10)), 1e-9))
