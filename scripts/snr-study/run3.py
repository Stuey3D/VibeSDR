import sys, numpy as np
sys.path.insert(0, sys.argv[1]); from snrstudy import *
S = sys.argv[1]; B10 = 4.5
_n = rows((np.random.default_rng(2).standard_normal(1920000)+1j*np.random.default_rng(3).standard_normal(1920000)).astype(np.complex64), 1024)
BM = 10*np.log10(np.mean(10**(_n/10))) - np.median(np.percentile(binmin(_n)[100:], 50, axis=1)); print('binmin p50 bias', round(BM,2))
_n = rows((np.random.default_rng(2).standard_normal(1920000)+1j*np.random.default_rng(3).standard_normal(1920000)).astype(np.complex64), 128)
print('binmin p50 bias @128', round(10*np.log10(np.mean(10**(_n/10))) - np.median(np.percentile(binmin(_n)[100:], 50, axis=1)),2))
rng = np.random.default_rng(7)
def crowd(x, f0, bw, ncar, avoid, ssb=0):
    """ncar keyed CW carriers (random 60 ms elements, ~50 % duty) or ssb voice-like (band-limited noise bursts) around f0."""
    t = np.arange(len(x))/FS; y = x.copy()
    el = int(0.06*FS)
    for k in range(ncar):
        f = f0 + rng.uniform(-20000, 20000)
        if abs(f - f0) < avoid: continue
        a = 10**(rng.uniform(-50, -30)/20)
        key = np.repeat(rng.random(len(x)//el + 1) < 0.5, el)[:len(x)]
        if ssb:
            n = rng.standard_normal(len(x)) + 1j*rng.standard_normal(len(x))
            spec = np.fft.fft(n); fr = np.fft.fftfreq(len(x), 1/FS)
            spec[(fr < 300) | (fr > 2700)] = 0
            sig = np.fft.ifft(spec) * np.exp(2j*np.pi*f*t)
            y += (a*sig/np.std(sig)*np.repeat(rng.random(len(x)//(el*5)+1) < 0.7, el*5)[:len(x)]).astype(np.complex64)
        else:
            y += (a*np.exp(2j*np.pi*f*t)*key).astype(np.complex64)
    return y
def study(name, nfft, f0, bw, ncar, ssb=0):
    x = load(f'{S}/iq/{name}.cf32', 30)
    binHz = FS/nfft; cb = nfft//2 + int(round(f0/binHz)); hw2 = max(1, int(bw/2/binHz))
    wbins = int(max(20e3, 4*bw)/binHz); lo, hi = max(0, cb-wbins), min(nfft, cb+wbins+1)
    r0 = rows(x, nfft); tn = np.median(np.percentile(r0[:, lo:hi], 10, axis=0)) + B10
    xb = crowd(x, f0, bw, ncar, avoid=bw/2 + 2*binHz, ssb=ssb)
    rb = rows(xb, nfft); occ = np.mean(rb[:, lo:hi] > tn + 6)
    t = np.arange(len(x))/FS; tone = np.exp(2j*np.pi*f0*t).astype(np.complex64)
    rt = rows(tone, nfft); Pt1 = (10**(rt[:, cb-hw2:cb+hw2+1]/10)).sum(axis=1).mean(); Nch = (2*hw2+1)*10**(tn/10)
    print(f'\n{name}+{ncar} {"SSB" if ssb else "CW"} signals, nfft {nfft} ({binHz:.0f} Hz bins), bw {bw}: window occupancy {occ*100:.0f} % (bins 6 dB over noise)')
    for snr in (6, 15, 30):
        a = np.sqrt(Nch*(10**(snr/10)-1)/Pt1); r = rows(xb + a*tone, nfft); out = []
        mm = binmin(r)
        for rise in (): pass
        for m, pct, c in (('chan-glob', 25, 2.5), ('chan-win-min', 10, B10), ('binmin', 50, BM)):
            e = est_binmin(r, mm, cb, hw2, wbins, pct) if m == 'binmin' else est(r, cb, hw2, m, wbins, pct=pct)
            if c is None:   # p5 bias measured on noise
                c = 5.9
            e = e - c
            out.append(f'{m}/p{pct} {np.median(e):5.1f}±{np.std(e):4.1f}')
        print(f'  true {snr:4.0f} | ' + ' | '.join(out))
for ncar in (40, 150, 400):
    study('cw7020', 1024, 12000.0, 500, ncar)
study('cw7020', 128, 12000.0, 2700, 150); study('cw7020', 128, 12000.0, 2700, 400)
study('cw7020', 1024, 12000.0, 2700, 12, ssb=1); study('cw7020', 1024, 12000.0, 2700, 30, ssb=1)
