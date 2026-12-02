#!/usr/bin/env python3
"""avgckpt.py — ★ V12 2026-12-02 (v8) average the weights of several epochs of one run (a cheap SWA: single epochs of a run
spread 122–158 calls on the contest; the average sits in the middle of the basin). BatchNorm statistics are averaged too.

  python3 avgckpt.py --out avg.pt run.ep6.pt run.ep7.pt …
"""
import argparse, torch

ap = argparse.ArgumentParser(); ap.add_argument('--out', required=True); ap.add_argument('ckpts', nargs='+')
o = ap.parse_args()
sds = [torch.load(c, map_location='cpu') for c in o.ckpts]
avg = {}
for k, v in sds[0].items():
    if v.dtype.is_floating_point: avg[k] = sum(sd[k] for sd in sds) / len(sds)
    else: avg[k] = v                                      # num_batches_tracked
torch.save(avg, o.out)
print(f'{len(sds)} checkpoints → {o.out}')
