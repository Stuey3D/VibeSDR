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
    ap.add_argument('--real-val', default='', help='a REAL set held out (a later recording): its CER is printed each epoch')
    o = ap.parse_args()
    from cwgen import ALPHABET
    dev = 'cuda' if torch.cuda.is_available() else 'mps' if torch.backends.mps.is_available() else 'cpu'   # ★ 12-01 the Lenovo's GTX 1650 (CUDA), the Mac's GPU (MPS)
    tr = np.load(o.train); va = np.load(o.val)
    Xtr = torch.from_numpy(tr['feat']);   # ★ 12-01 kept float16 (half the RAM: 3.4 GB, not 6.9) — float32 per batch on the device
    Ltr = torch.tensor(tr['label'].astype(np.int64)); Ntr = torch.tensor(tr['label_len'].astype(np.int64))
    Xva = torch.from_numpy(va['feat']); vtext = list(va['text'])
    # ★★ 12-01 REAL examples (M9PSY's receiver, labelled by his spots — reallabel.py): appended, repeated --real-rep times
    if o.real:
        Xs, Ls, Ns = [Xtr], [Ltr], [Ntr]
        for f in o.real.split(','):
            rd = np.load(f); n = len(rd['feat'])
            Xs.append(torch.from_numpy(rd['feat']).repeat(o.real_rep, 1, 1))
            Ls.append(torch.tensor(rd['label'].astype(np.int64)).repeat(o.real_rep, 1)); Ns.append(torch.tensor(rd['label_len'].astype(np.int64)).repeat(o.real_rep))
            print(f'real {f}: {n} examples x {o.real_rep}', flush=True)
        w = max(l.shape[1] for l in Ls)
        Ls = [torch.nn.functional.pad(l, (0, w - l.shape[1])) for l in Ls]
        Xtr, Ltr, Ntr = torch.cat(Xs), torch.cat(Ls), torch.cat(Ns); del Xs, Ls, Ns, tr   # ★ one copy, then the parts go
    rv = None
    if o.real_val:
        rd = np.load(o.real_val); rv = (torch.from_numpy(rd['feat']), [t.split('|')[0] for t in rd['text']])
    net = CwNet(bins=Xtr.shape[2], classes=len(ALPHABET) + 1).to(dev)
    if o.init: net.load_state_dict(torch.load(o.init, map_location=dev)); print('initialised from', o.init)
    print(f"params {sum(p.numel() for p in net.parameters()):,} on {dev}; train {len(Xtr)}, val {len(Xva)}", flush=True)
    opt = torch.optim.AdamW(net.parameters(), lr=o.lr, weight_decay=1e-4)
    sched = torch.optim.lr_scheduler.OneCycleLR(opt, max_lr=o.lr, total_steps=o.epochs * ((len(Xtr) + o.batch - 1) // o.batch))
    ctc = nn.CTCLoss(blank=0, zero_infinity=True)
    best = 9.0
    for ep in range(o.epochs):
        net.train(); perm = torch.randperm(len(Xtr)); tl = 0; t0 = time.time()
        for i in range(0, len(Xtr), o.batch):
            idx = perm[i:i + o.batch]
            x = Xtr[idx].to(dev).float(); lp = net(x)                                   # [B, T', C]
            T = lp.shape[1]
            loss = ctc(lp.transpose(0, 1).cpu(), Ltr[idx], torch.full((len(idx),), T, dtype=torch.long), Ntr[idx])
            opt.zero_grad(); loss.backward(); nn.utils.clip_grad_norm_(net.parameters(), 1.0); opt.step(); sched.step()
            tl += loss.item() * len(idx)
        net.eval(); errs = []
        with torch.no_grad():
            for i in range(0, len(Xva), 256):
                lp = net(Xva[i:i + 256].to(dev).float()).cpu()
                for j in range(lp.shape[0]): errs.append(cer(greedy(lp[j], ALPHABET), vtext[i + j]))
        c = float(np.mean(errs))
        if rv is not None:
            re = []
            with torch.no_grad():
                for i in range(0, len(rv[0]), 256):
                    lp = net(rv[0][i:i + 256].to(dev).float()).cpu()
                    for j in range(lp.shape[0]): re.append(greedy(lp[j], ALPHABET) == rv[1][i + j])
            print(f"           real held-out: calls read exactly {100 * float(np.mean(re)):.1f} % of {len(re)}", flush=True)
        print(f"epoch {ep + 1:2d}  loss {tl / len(Xtr):.3f}  val CER {100 * c:5.1f} %  ({time.time() - t0:.0f} s)", flush=True)
        if c < best: best = c; torch.save(net.state_dict(), o.out)
    print(f"best val CER {100 * best:.1f} % → {o.out}")


if __name__ == '__main__':
    main()
