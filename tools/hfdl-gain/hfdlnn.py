#!/usr/bin/env python3
"""hfdlnn.py — hfdl-gain (12-11): a small soft-value net for HFDL BPSK bursts, trained on OUR OWN good decodes.

Labels: every wholly CRC-good burst's decoded bits re-encoded into the exact data symbols that were sent (hfdlbench
HX_DUMP 'ref'). Input a symbol: the equaliser's outputs around it (o[i−C … i+C], complex), the window of raw (derotated)
samples the equaliser saw (optional), the segment's probe noise σ² and the probe errors either side. Output: the
symbol's LLR (pre-descrambling). Judged by the decoder's own chain (hfdlnnlib: descramble → deinterleave → Viterbi →
CRC) on bursts of HELD-OUT hours: the CRC-good LPDUs it adds to the shipped soft values.

  hfdlnn.py train --train a.dump … --val b.dump … --out net.pt [--win] [--epochs 8]
  hfdlnn.py eval  --net net.pt --dump h.dump …
"""
import argparse, os, sys, time
import numpy as np
import torch, torch.nn as nn, torch.nn.functional as F
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import hfdlnnlib as L

CTX = 3


def feats(b, win):
    """[n, F] features of one burst's data symbols."""
    o = b['ds'].astype(np.complex64); n = len(o)
    pad = np.concatenate([np.zeros(CTX, np.complex64), o, np.zeros(CTX, np.complex64)])
    ctx = np.stack([pad[CTX + d: CTX + d + n] for d in range(-CTX, CTX + 1)], 1)
    seg = np.arange(n) // L.K_DATA
    se = b['segerr']; nseg = len(se)
    before = np.where(seg > 0, se[np.maximum(seg - 1, 0)], se[0]); after = se[np.minimum(seg, nseg - 1)]
    pos = (np.arange(n) % L.K_DATA) / L.K_DATA
    cols = [ctx.real, ctx.imag, np.log(b['sg'])[:, None], np.log(before + 1e-3)[:, None], np.log(after + 1e-3)[:, None], pos[:, None]]
    if win:
        w = b['win']; r = np.sqrt(np.mean(np.abs(w) ** 2)) + 1e-9
        cols += [w.real / r, w.imag / r]
    return np.concatenate(cols, 1).astype(np.float32)


def load(paths, win, only_good):
    X, Y, keep = [], [], []
    for p in paths:
        for b in L.read_dump(p):
            if L.mode_of(b['mode'])['bps'] != 1: continue
            if only_good and not L.good(b): continue
            X.append(feats(b, win)); Y.append((b['ref'].real > 0).astype(np.float32)); keep.append(b)
    return X, Y, keep


class Net(nn.Module):
    def __init__(self, nin, h=64):
        super().__init__()
        self.f = nn.Sequential(nn.Linear(nin, h), nn.GELU(), nn.Linear(h, h), nn.GELU(), nn.Linear(h, 1))
    def forward(self, x): return self.f(x)[:, 0]


def augment(x, rng, win):
    """add complex noise to the equaliser outputs (and window) and raise σ² by the same: a burst nearer the threshold."""
    B = x.shape[0]; k = 2 * CTX + 1
    v = torch.exp(torch.empty(B, 1, device=x.device).uniform_(np.log(0.02), np.log(1.2)))
    on = (torch.rand(B, 1, device=x.device) < 0.7).float()
    v = v * on
    x = x.clone()
    x[:, :2 * k] += torch.randn(B, 2 * k, device=x.device) * torch.sqrt(v / 2)
    sg = torch.exp(x[:, 2 * k:2 * k + 1])
    x[:, 2 * k:2 * k + 1] = torch.log(sg + v)
    x[:, 2 * k + 1:2 * k + 2] = torch.log(torch.exp(x[:, 2 * k + 1:2 * k + 2]) + v)
    x[:, 2 * k + 2:2 * k + 3] = torch.log(torch.exp(x[:, 2 * k + 2:2 * k + 3]) + v)
    if win:
        nw = (x.shape[1] - (2 * k + 4)) // 2
        x[:, 2 * k + 4:] += torch.randn(B, 2 * nw, device=x.device) * torch.sqrt(v / 2) * 0.5
    return x


def train(o):
    dev = o.device
    Xt, Yt, _ = load(o.train, o.win, True)
    Xv, Yv, _ = load(o.val, o.win, True)
    Xt = torch.from_numpy(np.concatenate(Xt)); Yt = torch.from_numpy(np.concatenate(Yt))
    Xv = torch.from_numpy(np.concatenate(Xv)); Yv = torch.from_numpy(np.concatenate(Yv))
    print(f'train {len(Xt)} symbols, val {len(Xv)}; features {Xt.shape[1]}; {Xt.numel() * 4 / 1e6:.0f} MB', flush=True)
    net = Net(Xt.shape[1]).to(dev)
    opt = torch.optim.AdamW(net.parameters(), 2e-3, weight_decay=1e-4)
    rng = np.random.default_rng(1)
    steps = o.epochs * (len(Xt) // o.batch)
    sched = torch.optim.lr_scheduler.OneCycleLR(opt, 3e-3, total_steps=steps)
    t0 = time.time(); st = 0
    for ep in range(o.epochs):
        perm = torch.randperm(len(Xt))
        net.train()
        for i in range(0, len(Xt) - o.batch + 1, o.batch):
            idx = perm[i:i + o.batch]
            x = Xt[idx].to(dev); y = Yt[idx].to(dev)
            if o.aug: x = augment(x, rng, o.win)
            loss = F.binary_cross_entropy_with_logits(net(x), y)
            opt.zero_grad(); loss.backward(); opt.step(); sched.step(); st += 1
        net.eval()
        with torch.no_grad():
            lv = sum(F.binary_cross_entropy_with_logits(net(Xv[i:i + 65536].to(dev)), Yv[i:i + 65536].to(dev), reduction='sum').item()
                     for i in range(0, len(Xv), 65536)) / len(Xv)
        print(f'epoch {ep + 1}: train loss {loss.item():.4f}, val {lv:.4f} ({time.time() - t0:.0f} s)', flush=True)
    torch.save({'state': net.state_dict(), 'nin': Xt.shape[1], 'win': o.win}, o.out)


def evaluate(o):
    ck = torch.load(o.net, weights_only=False)
    net = Net(ck['nin']); net.load_state_dict(ck['state']); net.eval()
    tot = dict(bursts=0, failed=0, base=0, nn=0, add=0, lost=0, scale=0)
    for p in o.dump:
        for b in L.read_dump(p):
            if L.mode_of(b['mode'])['bps'] != 1: continue
            tot['bursts'] += 1
            base_ok = b['lok'] + (b['kind'] == 1)
            tot['base'] += base_ok
            with torch.no_grad(): llr = net(torch.from_numpy(feats(b, ck['win']))).numpy()
            s = 1 - 2 * L.scrambler(len(llr)).astype(np.float32)
            k, ok, al, lps, _ = L.decode_llr(b['mode'], llr * s)
            nn_ok = ok + (k == 1)
            tot['nn'] += nn_ok
            if not L.good(b):
                tot['failed'] += 1
                if nn_ok > base_ok: tot['add'] += nn_ok - base_ok; print(f'  + {p.split("/")[-1]} t={b["t"]:.1f} {b["khz"]} kHz snr {b["snr"]:.1f}: {base_ok} → {nn_ok}')
            if nn_ok < base_ok: tot['lost'] += base_ok - nn_ok
    print(tot)


def main():
    ap = argparse.ArgumentParser(); sp = ap.add_subparsers(dest='cmd')
    t = sp.add_parser('train'); t.add_argument('--train', nargs='+'); t.add_argument('--val', nargs='+'); t.add_argument('--out')
    t.add_argument('--win', action='store_true'); t.add_argument('--epochs', type=int, default=8); t.add_argument('--batch', type=int, default=4096)
    t.add_argument('--aug', type=int, default=1); t.add_argument('--device', default='mps' if torch.backends.mps.is_available() else 'cpu')
    e = sp.add_parser('eval'); e.add_argument('--net'); e.add_argument('--dump', nargs='+')
    o = ap.parse_args()
    torch.set_num_threads(4)
    train(o) if o.cmd == 'train' else evaluate(o)


if __name__ == '__main__':
    main()
