#!/usr/bin/env python3
"""train.py — ★ V12 12-10 (ft8-nn) the tiny soft-symbol net: matched-filter outputs [79 × 8 complex] → tone posteriors a
symbol (→ bit LLRs for our own LDPC). Labels = the re-encoded tones of our own decodes; hard examples made from them by
feature-domain augmentation (fading, drift, QRM from another real signal, noise to near the threshold).

  python3 train.py --train a.bin b.bin … --val h.bin … --out net.pt [--epochs 20] [--device mps]
Memory: the records are memory-mapped (5 KB each); a batch is built on the fly.
"""
import argparse, time, sys, os
import numpy as np
import torch, torch.nn.functional as F
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import ft8nnlib as L


DAMAGE = 0.0


def batch_aug(c, tones, rng, pool):
    """vectorised augment (ft8nnlib.augment's recipe) over a batch: c [B,79,8] normalised complex, tones [B,79]"""
    B = len(c); c = c.copy()
    sig = np.mean(np.abs(np.take_along_axis(c, tones[:, :, None], 2)[:, :, 0]) ** 2, axis=1)
    fade = rng.random(B) < 0.7
    rho = np.exp(-rng.uniform(0.02, 0.8, B))
    w = (rng.normal(size=(B, 79)) + 1j * rng.normal(size=(B, 79))) / np.sqrt(2)
    g = np.empty((B, 79), np.complex64); z = w[:, 0]
    for s in range(79):
        z = rho * z + np.sqrt(1 - rho * rho) * w[:, s]; g[:, s] = z
    k = rng.uniform(0, 4, B)[:, None]
    g = np.sqrt(k / (k + 1)) + np.sqrt(1 / (k + 1)) * g
    g[~fade] = 1
    c *= g[:, :, None]
    drift = rng.random(B) < 0.5
    s = np.arange(79)[None, :]
    a = rng.uniform(-0.03, 0.03, (B, 1)); b = rng.uniform(-0.2, 0.2, (B, 1))
    ph = np.where(drift[:, None], a * s * s / 2 + b * s, 0)
    c *= np.exp(1j * ph)[:, :, None]
    qrm = rng.random(B) < 0.4
    for i in np.nonzero(qrm)[0]:
        q = pool[rng.integers(len(pool))]
        dt, df = rng.integers(-20, 21), rng.integers(-6, 7)
        q = np.roll(q, dt, axis=0).copy()
        if df > 0: q[:, df:] = q[:, :-df]; q[:, :df] = 0
        elif df < 0: q[:, :df] = q[:, -df:]; q[:, df:] = 0
        c[i] += q * np.sqrt(rng.uniform(0.05, 2.0) * sig[i] / max(np.mean(np.abs(q) ** 2) * 8, 1e-9))
    # ★ 12-20 a ruined stretch: a burst / tune-up over 4-28 symbols (all tones, or 1-3 of them), or the station is not there
    for i in np.nonzero(rng.random(B) < DAMAGE)[0]:
        n = rng.integers(4, 29); a0 = rng.integers(-4, 79 - 4); s0, s1 = max(0, a0), min(79, a0 + n); m = s1 - s0
        if rng.random() < 0.4: c[i, s0:s1] = 0
        if rng.random() < 0.7:
            z = (rng.normal(size=(m, 8)) + 1j * rng.normal(size=(m, 8))) * np.sqrt(sig[i] * 10 ** rng.uniform(-0.5, 1.5) / 2)
            if rng.random() < 0.6: z[:, rng.permutation(8)[rng.integers(1, 4):]] = 0
            c[i, s0:s1] += z
    tgt = 10 ** rng.uniform(0.3, 1.2, B)       # ★ 2–16× the noise bin: FT8's threshold (−21 dB in 2.5 kHz) is ≈ 5 dB a symbol
    n0 = np.maximum(sig / tgt - 1.0, 0.0)[:, None, None]
    c += np.sqrt(n0 / 2) * (rng.normal(size=c.shape) + 1j * rng.normal(size=c.shape))
    c *= np.exp(1j * rng.uniform(0, 2 * np.pi, B))[:, None, None]
    return L.norm(c.astype(np.complex64))


def load_many(paths):
    rs = [L.load(p) for p in paths if os.path.getsize(p)]
    return np.concatenate(rs) if rs else np.zeros(0, L.REC)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--train', nargs='+', required=True); ap.add_argument('--val', nargs='+', required=True)
    ap.add_argument('--out', required=True); ap.add_argument('--epochs', type=int, default=20)
    ap.add_argument('--bs', type=int, default=256); ap.add_argument('--width', type=int, default=64)
    ap.add_argument('--aug', type=float, default=0.8, help='share of a batch augmented')
    ap.add_argument('--device', default='mps'); ap.add_argument('--steps', type=int, default=400, help='batches an epoch')
    ap.add_argument('--damage', type=float, default=0.3, help='share of the augmented with a burst or a gap')
    ap.add_argument('--export', default='', help='also write the C++ file (ft8_nn.h)')
    o = ap.parse_args()
    global DAMAGE; DAMAGE = o.damage
    rng = np.random.default_rng(1)
    tr, va = load_many(o.train), load_many(o.val)
    # ★ every decode; features measured on the audio as its finding pass saw it (ft8nn --labfeat). A measurement whose
    #   fine sync found under 4 of 21 Costas symbols is a misplaced one, not a hard example: out.
    tr = tr[((tr['kind'] & 1) == 1) & (tr['sync'] >= 4)]; va = va[((va['kind'] & 1) == 1) & (va['sync'] >= 4)]
    print(f'train {len(tr)} decodes, val {len(va)}', flush=True)
    ctr = L.norm(L.cplx(tr)); cva = L.norm(L.cplx(va))
    ttr = tr['tones'][:, :79].astype(np.int64); tva = tva_ = va['tones'][:, :79].astype(np.int64)
    pool = ctr[tr['snr'] >= -10] if (tr['snr'] >= -10).sum() > 50 else ctr
    # ★ a FIXED augmented validation set: the same hard examples every epoch
    vrng = np.random.default_rng(7)
    cva_aug = batch_aug(cva, tva, vrng, pool) if len(cva) else cva
    dev = torch.device(o.device if (o.device != 'mps' or torch.backends.mps.is_available()) else 'cpu')
    net = make = L.make_net(o.width).to(dev)
    print('params', sum(p.numel() for p in net.parameters()), flush=True)
    opt = torch.optim.AdamW(net.parameters(), lr=2e-3, weight_decay=1e-4)
    sched = torch.optim.lr_scheduler.OneCycleLR(opt, max_lr=2e-3, total_steps=o.epochs * o.steps)

    def evaluate(c, t):
        net.eval(); errs = 0; n = 0; ce = 0.0
        with torch.no_grad():
            for i in range(0, len(c), 1024):
                x = torch.from_numpy(L.features(c[i:i + 1024])).to(dev); y = torch.from_numpy(t[i:i + 1024]).to(dev)
                lo = net(x); ce += F.cross_entropy(lo, y, reduction='sum').item()
                errs += (lo.argmax(1)[:, L.DATA] != y[:, L.DATA]).sum().item(); n += y[:, L.DATA].numel()
        net.train()
        return errs / max(n, 1), ce / max(len(c) * 79, 1)

    def classical_ser(c, t):
        return float((np.abs(c[:, L.DATA, :]).argmax(2) != t[:, L.DATA]).mean())

    print(f'classical one-symbol SER: val {classical_ser(cva, tva):.4f}  val-aug {classical_ser(cva_aug, tva):.4f}', flush=True)
    for ep in range(o.epochs):
        t0 = time.time(); tl = 0.0
        for st in range(o.steps):
            idx = rng.integers(len(ctr), size=o.bs)
            c, t = ctr[idx], ttr[idx]
            na = int(o.bs * o.aug)
            c = np.concatenate([batch_aug(c[:na], t[:na], rng, pool), c[na:]])
            x = torch.from_numpy(L.features(c)).to(dev); y = torch.from_numpy(t).to(dev)
            loss = F.cross_entropy(net(x), y)
            opt.zero_grad(); loss.backward(); opt.step(); sched.step(); tl += loss.item()
        ser, ce = evaluate(cva, tva); sera, cea = evaluate(cva_aug, tva)
        print(f'epoch {ep + 1}: loss {tl / o.steps:.4f}  val SER {ser:.4f}  val-aug SER {sera:.4f} ce {cea:.4f}  {time.time() - t0:.0f}s', flush=True)
        torch.save({'state': net.state_dict(), 'width': o.width}, o.out)
    if o.export: L.export(net.cpu(), o.export)


if __name__ == '__main__':
    main()
