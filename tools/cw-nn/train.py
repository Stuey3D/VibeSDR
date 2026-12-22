#!/usr/bin/env python3
"""train.py — ★★ V12 2026-12-01 train the CW neural decoder (memory: cw_neural_decoder_plan) on cwgen.py's data.

The model is built for ARM first (Stuart: "most of our user base is on arm SBC's or android phones"): STREAMING and CAUSAL —
each new 5.33 ms spectrum step only moves the state forward (left-padded convolutions, a one-way GRU), so the cost per signal
is flat and nothing waits for the future. ~90 k parameters; ≈ 7–8 M multiply-adds per signal per second.

  input  [batch, time, 17]   log power over the noise, 17 bins of 46.875 Hz around the signal (the skimmer's own spectrum)
  conv   17→48  k5           causal
  conv   48→64  k5 stride 2  causal — 10.7 ms steps from here
  conv   64→64  k5 dil 2     causal
  GRU    64→96               one way
  linear 96→43               CTC: blank + space + 41 characters

  python3 train.py --train train.npz --val val.npz --out cwnn.pt [--epochs 30]
"""
import argparse, time, numpy as np, torch, torch.nn as nn, torch.nn.functional as Fn


class CausalConv(nn.Module):
    def __init__(self, cin, cout, k, stride=1, dil=1):
        super().__init__()
        self.pad = (k - 1) * dil
        self.c = nn.Conv1d(cin, cout, k, stride=stride, dilation=dil)
    def forward(self, x):                       # x [B, C, T]
        return self.c(Fn.pad(x, (self.pad, 0)))


class CwNet(nn.Module):
    """v2 (12-01): BatchNorm after each conv (folds into the conv's weights at export — free at run time), wider. Still causal,
    still streaming. width/hidden pick the size: v1 = 48/64/96 (91 k params), v2 = 64/96/128 (~170 k)."""
    def __init__(self, bins=17, classes=43, c1=64, c2=96, hid=128, bn=True):
        super().__init__()
        self.c1 = CausalConv(bins, c1, 5); self.b1 = nn.BatchNorm1d(c1) if bn else nn.Identity()
        self.c2 = CausalConv(c1, c2, 5, stride=2); self.b2 = nn.BatchNorm1d(c2) if bn else nn.Identity()
        self.c3 = CausalConv(c2, c2, 5, dil=2); self.b3 = nn.BatchNorm1d(c2) if bn else nn.Identity()
        self.gru = nn.GRU(c2, hid, batch_first=True)
        self.out = nn.Linear(hid, classes)
    def forward(self, x):                       # x [B, T, bins]
        h = x.transpose(1, 2)
        h = Fn.relu(self.b1(self.c1(h))); h = Fn.relu(self.b2(self.c2(h))); h = Fn.relu(self.b3(self.c3(h)))
        h, _ = self.gru(h.transpose(1, 2))
        return Fn.log_softmax(self.out(h), dim=-1)  # [B, T', classes]


def greedy(lp, alphabet):
    """CTC greedy decode of one sequence's log-probs [T, C] → text."""
    best = lp.argmax(-1).tolist(); out = []; prev = 0
    for b in best:
        if b != prev and b != 0: out.append(alphabet[b - 1])
        prev = b
    return ''.join(out).strip()


def cer(a, b):
    import difflib
    return 1 - difflib.SequenceMatcher(None, a, b).ratio()


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--train', required=True); ap.add_argument('--val', required=True); ap.add_argument('--out', required=True)
    ap.add_argument('--epochs', type=int, default=30); ap.add_argument('--init', default='', help='start from these weights (fine-tune)'); ap.add_argument('--batch', type=int, default=64); ap.add_argument('--lr', type=float, default=2e-3)
    ap.add_argument('--real', default='', help='comma-separated REAL example sets (reallabel.py) mixed into the training data')
    ap.add_argument('--real-rep', type=int, default=8, help='each real example is repeated this many times (a few hundred beside 90 k synthetic)')
    ap.add_argument('--real-val', default='', help='REAL sets held out (comma-separated, later recordings): calls read exactly, each epoch')
    ap.add_argument('--save-by', choices=['val', 'real'], default='val', help='keep the epoch with the best synthetic val CER, or the best real held-out (ties → lower CER)')
    ap.add_argument('--keep-epochs', action='store_true', help='also save every epoch as <out>.epN.pt (to score a few on the full contest)')
    ap.add_argument('--real-min-elem', type=float, default=0.9, help='v8 spot-labelled sets (spotlabel.py): keep examples with at least this share of elements matching the keying')
    ap.add_argument('--mmap', action='store_true', help='v9: write each set\'s features once as <set>.feat.npy and read them through a memory map (host RAM capped)')
    ap.add_argument('--syn-frac', type=float, default=1.0, help='v9: use this share of the synthetic train set (a fixed random subset, seed 9)')
    ap.add_argument('--start-epoch', type=int, default=0, help='v9: resume — with --init the last saved epoch N, run epochs N+1… on the same lr schedule (the optimiser state restarts)')
    ap.add_argument('--sleep-frac', type=float, default=0.0, help='after each batch sleep this fraction of its time — a duty cycle that keeps the Lenovo (a live server) cool and quiet')
    o = ap.parse_args()
    from cwgen import ALPHABET
    dev = 'cuda' if torch.cuda.is_available() else 'mps' if torch.backends.mps.is_available() else 'cpu'   # ★ 12-01 the Lenovo's GTX 1650 (CUDA), the Mac's GPU (MPS)
    va = np.load(o.val)
    Xva = torch.from_numpy(va['feat']); vtext = list(va['text'])
    # ★★ V12 12-03 (v9) HOST RAM CAPPED — the Lenovo is a live server (16 GB) and v9d (train3 3.4 GB + two 40 k synthetic sets
    # 1.5 GB each + the real sets, all in RAM) was OOM-killed beside a deb build. Every set's features are now read through a
    # MEMORY MAP when a "<set>.feat.npy" sits beside it (--mmap writes it once): file-backed pages the kernel can drop, so the
    # resident set stays ~1–2 GB whatever the data. Labels (small) stay in RAM. Without the .npy a set loads as before.
    import os
    def feat_of(path):
        side = path[:-4] + '.feat.npy' if path.endswith('.npz') else path + '.feat.npy'
        if not os.path.exists(side) and o.mmap:
            np.save(side, np.load(path)['feat']); print('wrote', side, flush=True)
        return np.load(side, mmap_mode='r') if os.path.exists(side) else np.load(path)['feat']
    tr = np.load(o.train)
    srcs = [feat_of(o.train)]; sels = [np.arange(len(srcs[0]))]
    if o.syn_frac < 1.0: sels[0] = np.sort(np.random.default_rng(9).permutation(len(srcs[0]))[:int(o.syn_frac * len(srcs[0]))])
    Ltr = torch.tensor(tr['label'][sels[0]].astype(np.int64)); Ntr = torch.tensor(tr['label_len'][sels[0]].astype(np.int64))
    Nsyn = len(sels[0]); nreal = 0
    # ★★ 12-01 REAL examples (M9PSY's receiver, labelled by his spots — reallabel.py), seen --real-rep times per epoch, kept ONCE
    # and repeated by INDEX (12-02 v7).
    if o.real:
        Ls, Ns, reps = [Ltr], [Ntr], []
        for f in o.real.split(','):
            # ★ v8: "set.npz@10" repeats that set 10 times an epoch (the context windows are worth more than isolated crops)
            f, rep = (f.rsplit('@', 1)[0], int(f.rsplit('@', 1)[1])) if '@' in f else (f, o.real_rep)
            rd = np.load(f)
            # ★ v8: a spot-labelled set carries the labeller's quality per example — keep the ones whose keying matched the call
            k = (rd['elem_ok'] >= o.real_min_elem) if 'elem_ok' in rd else np.ones(len(rd['label']), bool)
            n = int(k.sum())
            srcs.append(feat_of(f)); sels.append(np.nonzero(k)[0])
            Ls.append(torch.tensor(rd['label'][k].astype(np.int64))); Ns.append(torch.tensor(rd['label_len'][k].astype(np.int64)))
            reps.append(torch.full((n,), rep, dtype=torch.long)); nreal += n
            print(f'real {f}: {n} examples x {rep}' + (f' (of {len(k)})' if n < len(k) else ''), flush=True)
        w = max(l.shape[1] for l in Ls)
        Ls = [torch.nn.functional.pad(l, (0, w - l.shape[1])) for l in Ls]
        Ltr, Ntr = torch.cat(Ls), torch.cat(Ns); del Ls, Ns
        reps = torch.cat(reps); nre = int(reps.sum())
        print(f'real share of each epoch: {100 * nre / (Nsyn + nre):.1f} %', flush=True)
    del tr
    offs = np.cumsum([0] + [len(x) for x in sels])
    order = torch.cat([torch.arange(Nsyn)] + ([torch.repeat_interleave(torch.arange(Nsyn, Nsyn + nreal), reps)] if nreal else []))
    def batch_x(idx):
        idx = idx.numpy(); x = np.empty((len(idx),) + tuple(srcs[0].shape[1:]), dtype=np.float16)
        for si in range(len(srcs)):
            m = (idx >= offs[si]) & (idx < offs[si + 1])
            if m.any():
                loc = sels[si][idx[m] - offs[si]]; srt = np.argsort(loc)
                g = np.asarray(srcs[si][loc[srt]]); x[np.nonzero(m)[0][srt]] = g
        return torch.from_numpy(x)
    rv = None
    if o.real_val:
        rds = [np.load(f) for f in o.real_val.split(',')]
        rv = (torch.cat([torch.from_numpy(rd['feat']) for rd in rds]), [t.split('|')[0] for rd in rds for t in rd['text']])
    net = CwNet(bins=srcs[0].shape[2], classes=len(ALPHABET) + 1).to(dev)
    if o.init: net.load_state_dict(torch.load(o.init, map_location=dev)); print('initialised from', o.init)
    print(f"params {sum(p.numel() for p in net.parameters()):,} on {dev}; train {len(order)} per epoch, val {len(Xva)}", flush=True)
    opt = torch.optim.AdamW(net.parameters(), lr=o.lr, weight_decay=1e-4)
    sched = torch.optim.lr_scheduler.OneCycleLR(opt, max_lr=o.lr, total_steps=o.epochs * ((len(order) + o.batch - 1) // o.batch))
    ctc = nn.CTCLoss(blank=0, zero_infinity=True)
    best = (9.0,)
    steps = (len(order) + o.batch - 1) // o.batch
    for _ in range(o.start_epoch * steps): sched.step()     # ★ v9 resume: the one-cycle schedule where epoch N left it
    for ep in range(o.start_epoch, o.epochs):
        net.train(); perm = order[torch.randperm(len(order))]; tl = 0; t0 = time.time()
        for i in range(0, len(perm), o.batch):
            idx = perm[i:i + o.batch]
            x = batch_x(idx).to(dev).float(); lp = net(x)                                   # [B, T', C]
            T = lp.shape[1]
            loss = ctc(lp.transpose(0, 1).cpu(), Ltr[idx], torch.full((len(idx),), T, dtype=torch.long), Ntr[idx])
            opt.zero_grad(); loss.backward(); nn.utils.clip_grad_norm_(net.parameters(), 1.0); opt.step(); sched.step()
            tl += loss.item() * len(idx)
            if o.sleep_frac > 0:
                if dev == 'cuda': torch.cuda.synchronize()
                tb = time.time(); time.sleep(o.sleep_frac * (tb - getattr(main, '_tb', tb))); main._tb = time.time()
        net.eval(); errs = []
        with torch.no_grad():
            for i in range(0, len(Xva), 256):
                lp = net(Xva[i:i + 256].to(dev).float()).cpu()
                for j in range(lp.shape[0]): errs.append(cer(greedy(lp[j], ALPHABET), vtext[i + j]))
        c = float(np.mean(errs)); rx = 0.0
        if rv is not None:
            re = []
            with torch.no_grad():
                for i in range(0, len(rv[0]), 256):
                    lp = net(rv[0][i:i + 256].to(dev).float()).cpu()
                    for j in range(lp.shape[0]): re.append(greedy(lp[j], ALPHABET) == rv[1][i + j])
            rx = float(np.mean(re))
            print(f"           real held-out: calls read exactly {100 * rx:.1f} % of {len(re)}", flush=True)
        print(f"epoch {ep + 1:2d}  loss {tl / len(perm):.3f}  val CER {100 * c:5.1f} %  ({time.time() - t0:.0f} s)", flush=True)
        if o.keep_epochs: torch.save(net.state_dict(), f'{o.out[:-3] if o.out.endswith(".pt") else o.out}.ep{ep + 1}.pt')
        key = (-rx, c) if o.save_by == 'real' else (c,)
        if key < best: best = key; torch.save(net.state_dict(), o.out); print(f'           saved (epoch {ep + 1})', flush=True)
    print(f"best {'real held-out ' + format(-100 * best[0], '.1f') + ' %, ' if o.save_by == 'real' else ''}val CER {100 * best[-1]:.1f} % → {o.out}")


if __name__ == '__main__':
    main()
