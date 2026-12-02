import sys, numpy as np
sys.path.insert(0, sys.argv[1]); from snrstudy import *
S = sys.argv[1]
B10 = 4.5
def study(name, nfft, f0, bw, snrs, wkhz=20):
    x = load(f'{S}/iq/{name}.cf32')
    binHz = FS/nfft; cb = nfft//2 + int(round(f0/binHz)); hw2 = max(1, int(bw/2/binHz))
    wbins = int(max(wkhz*1e3, 4*bw)/binHz)
    r0 = rows(x, nfft)
    # truth noise per bin: each bin's temporal 10th percentile (its quiet moments) + the noise-only bias, median over the window
    lo, hi = max(0, cb-wbins), min(nfft, cb+wbins+1)
    tn = np.median(np.percentile(r0[:, lo:hi], 10, axis=0)) + B10
    t = np.arange(len(x))/FS
    tone = np.exp(2j*np.pi*f0*t).astype(np.complex64)
    rt = rows(tone, nfft); Pt1 = (10**(rt[:, cb-hw2:cb+hw2+1]/10)).sum(axis=1).mean()   # tone power in channel at amp 1
    Nch = (2*hw2+1)*10**(tn/10)
    occ = np.mean(r0[:, lo:hi] > tn + 6)   # how busy: share of window bins 6 dB over the noise
    print(f'\n{name} nfft {nfft} ({binHz:.0f} Hz bins) ch {f0/1e3:+.1f} kHz bw {bw} → {2*hw2+1} bins, window ±{wbins} bins; truth noise/bin {tn:.1f} dB; window occupancy {occ*100:.0f} %')
    for snr in snrs:
        a = np.sqrt(Nch*(10**(snr/10)-1)/Pt1)   # (S+N)/N = snr
        r = rows(x + a*tone, nfft)
        out = []
        for m in ('binpk-glob', 'chan-glob', 'chan-win', 'chan-win-min'):
            e = est(r, cb, hw2, m, wbins)
            if m == 'chan-glob': e = e - 2.5   # p25 + its bias
            if m.startswith('chan-win'): e = e - B10
            out.append(f'{m} {np.median(e):5.1f}±{np.std(e):4.1f}')
        print(f'  true {snr:4.0f} dB | ' + ' | '.join(out))
for name, f0 in (('cw7020', 12000.0), ('cw7020', -20000.0), ('q18080', 15000.0), ('tb1830', 5000.0)):
    for nfft, bw in ((1024, 500), (1024, 2700), (128, 2700)):
        study(name, nfft, f0, bw, (6, 15, 30))
