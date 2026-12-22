#!/usr/bin/env python3
"""export.py — ★★ V12 2026-12-02 a trained CW net (.pt) → the WEIGHTS FILE the C++ engine loads (decoders/cw_nn.h), plus the
BIT-EXACT integer reference of what the engine computes, and the golden vectors that prove the C++ matches it.

WEIGHTS ARE DATA, NOT CODE (Stuart 12-02: "as long as we can keep training the neural decoder to improve it"): retraining is
`train.py` → `export.py` → the gate (docs/v12/CW-NN.md) → drop the .vcwn file in. No code changes while the ARCHITECTURE stays
the same; the file carries an ARCH HASH and the engine refuses a file built for another one.

The quantised model (every step an integer — the C++ is bit-identical on NEON, SSE2 and scalar, and to this file's reference):
  input   the skimmer's patch row: 17 × int8 = round(40·log10(P/μ)), clamped below at −40 (the training clip, x = v/40)
  conv ×3 (BatchNorm folded in): int8 weights (per-output-row scale) · int8 activations → int32;
          y = clamp((acc·M + B + 2^23) >> 24, 0, 127)   — ReLU and requantisation in one, M/B fixed-point per row
  GRU     int8 x (c3) and int16 h (Q15): gate sums in Q12 = (acc·M + B + 2^23) >> 24 per matrix;
          r, z = SIG[(gi+gh+8)>>4]; n = TANH[(gi_n + ((r·gh_n + 2^14)>>15) + 8)>>4]; h = n + ((z·(h−n) + 2^14)>>15)
          SIG/TANH: 4096-entry Q15 tables over ±8 in steps of 1/256 (in the file — no libm difference can creep in)
  output  logit = acc·M + B (int64, no shift); greedy CTC over the argmax
STREAMING, exactly as eval_kiq.py reads a signal: windows of 1122 hops starting every 562, each from a zero state; a window's
frames 140–420 are kept (the first window's 0–420). A frame j of a window is at its hop 2j.

  python3 export.py --model cwnn-v8c.avg6-10.pt --out cw-v8c.vcwn --version v8c.avg6-10 --run "cw-nn-v8 c, init v7, 12-02" \
      --calib a.npz,b.npz [--golden test/fixtures/cw-nn/golden.bin --golden-patch rec.patch] [--check held.npz]
--check: greedy text of the FLOAT model vs the QUANTISED reference on a set of 6-s windows (exact-read rates of both).
"""
import argparse, hashlib, json, os, struct, time, numpy as np, torch
from train import CwNet, greedy
from cwgen import ALPHABET

W, STEP, KEEP0, KEEP1 = 1122, 562, 140, 420
SHIFT = 24
ARCH = (f"CwNet/v2 bins=17 c1=64 c2=96 hid=128 k=5 conv2stride=2 conv3dil=2 classes={len(ALPHABET) + 1} "
        f"alphabet={ALPHABET} win={W} step={STEP} keep={KEEP0}..{KEEP1} S={SHIFT} q=int8w-int8act-q15h-q12gates lut=4096/256")


def fnv1a64(s):
    h = 0xcbf29ce484222325
    for b in s.encode():
        h ^= b; h = (h * 0x100000001b3) & 0xFFFFFFFFFFFFFFFF
    return h


ARCH_HASH = fnv1a64(ARCH)


def fnv1a64_bytes(b):
    h = 0xcbf29ce484222325
    for x in b:
        h ^= x; h = (h * 0x100000001b3) & 0xFFFFFFFFFFFFFFFF
    return h


# ── folding and float reference ─────────────────────────────────────────────────────────────────────────────────────
def fold(sd):
    """BatchNorm (eval) folded into each conv: w' = w·γ/σ, b' = (b − μ)·γ/σ + β."""
    out = {}
    for i in (1, 2, 3):
        w = sd[f'c{i}.c.weight'].double(); b = sd[f'c{i}.c.bias'].double()
        g = sd[f'b{i}.weight'].double(); be = sd[f'b{i}.bias'].double()
        mu = sd[f'b{i}.running_mean'].double(); var = sd[f'b{i}.running_var'].double()
        k = g / torch.sqrt(var + 1e-5)
        out[f'c{i}w'] = (w * k[:, None, None]).numpy(); out[f'c{i}b'] = ((b - mu) * k + be).numpy()
    for n in ('weight_ih_l0', 'weight_hh_l0', 'bias_ih_l0', 'bias_hh_l0'): out[n] = sd[f'gru.{n}'].double().numpy()
    out['ow'] = sd['out.weight'].double().numpy(); out['ob'] = sd['out.bias'].double().numpy()
    return out


def float_acts(f, x):
    """Float forward of the folded net on x [B, T, 17] (already v/40, clipped): the three conv outputs (for calibration)."""
    def conv(h, w, b, stride=1, dil=1):
        k = w.shape[2]; pad = (k - 1) * dil
        hp = np.pad(h, ((0, 0), (pad, 0), (0, 0)))
        T = (hp.shape[1] - (k - 1) * dil - 1) // stride + 1
        cols = np.stack([hp[:, j * dil: j * dil + (T - 1) * stride + 1: stride, :] for j in range(k)], 2)   # [B,T,k,cin]
        return np.maximum(0, np.einsum('btkc,ock->bto', cols, w) + b)
    a1 = conv(x, f['c1w'], f['c1b']); a2 = conv(a1, f['c2w'], f['c2b'], stride=2); a3 = conv(a2, f['c3w'], f['c3b'], dil=2)
    return a1, a2, a3


# ── quantisation ─────────────────────────────────────────────────────────────────────────────────────────────────────
def qrows(w):
    """Per-row symmetric int8: w ≈ q · s[row]."""
    s = np.maximum(np.abs(w).max(1), 1e-12) / 127.0
    return np.clip(np.round(w / s[:, None]), -127, 127).astype(np.int8), s


def r64(x): return np.round(np.asarray(x, np.float64)).astype(np.int64)


def quantise(f, a1, a2, a3):
    """Integer tensors (conv weights laid out tap-major: column = tap·cin + channel; tap 0 = the oldest input)."""
    T = {}
    def conv(name, w, b, sx, sy):
        cout, cin, k = w.shape
        wq, sw = qrows(w.transpose(0, 2, 1).reshape(cout, k * cin))
        T[name + '.w'] = wq
        T[name + '.M'] = r64(sw * sx / sy * 2 ** SHIFT).astype(np.int32)
        T[name + '.B'] = r64(b / sy * 2 ** SHIFT)
    conv('c1', f['c1w'], f['c1b'], 1 / 40.0, a1)
    conv('c2', f['c2w'], f['c2b'], a1, a2)
    conv('c3', f['c3w'], f['c3b'], a2, a3)
    wq, s = qrows(f['weight_ih_l0']); T['gru.wih'] = wq
    T['gru.Mih'] = r64(s * a3 * 2 ** (12 + SHIFT)).astype(np.int32); T['gru.Bih'] = r64(f['bias_ih_l0'] * 2 ** (12 + SHIFT))
    wq, s = qrows(f['weight_hh_l0']); T['gru.whh'] = wq
    T['gru.Mhh'] = r64(s * 2 ** (12 + SHIFT - 15)).astype(np.int32); T['gru.Bhh'] = r64(f['bias_hh_l0'] * 2 ** (12 + SHIFT))
    wq, s = qrows(f['ow']); T['out.w'] = wq
    T['out.M'] = r64(s * 2 ** (12 + SHIFT - 15)).astype(np.int32); T['out.B'] = r64(f['ob'] * 2 ** (12 + SHIFT))
    i = np.arange(-2048, 2048) / 256.0
    T['lut.sig'] = np.round(32767 / (1 + np.exp(-i))).astype(np.int16)
    T['lut.tanh'] = np.round(32767 * np.tanh(i)).astype(np.int16)
    for k, v in T.items():
        if v.dtype == np.int32: assert np.all(np.abs(v.astype(np.int64)) < 2 ** 31 - 1), k
    return T


# ── the integer reference (what decoders/cw_nn.h computes) ───────────────────────────────────────────────────────────
def rq(acc, M, B):
    """(acc·M + B + 2^23) >> 24, int64 arithmetic shift (floor), as the C++."""
    return (acc.astype(np.int64) * M.astype(np.int64) + B + (1 << (SHIFT - 1))) >> SHIFT


def iconv(T, name, h, stride=1, dil=1):
    """h [B, T, cin] int → int [B, T', cout], zero left padding (causal), ReLU + requantise."""
    w = T[name + '.w'].astype(np.int64); cout = w.shape[0]; k = 5; cin = w.shape[1] // k
    pad = (k - 1) * dil
    hp = np.pad(h.astype(np.int64), ((0, 0), (pad, 0), (0, 0)))
    Tn = (hp.shape[1] - (k - 1) * dil - 1) // stride + 1
    cols = np.concatenate([hp[:, j * dil: j * dil + (Tn - 1) * stride + 1: stride, :] for j in range(k)], 2)   # [B,T,k*cin] tap-major
    acc = cols @ w.T
    return np.clip(rq(acc, T[name + '.M'], T[name + '.B']), 0, 127)


def lut(table, q12):
    return table[np.clip((q12 + 8) >> 4, -2048, 2047) + 2048].astype(np.int64)


def iforward(T, v):
    """Integer forward of one or more WINDOWS from a zero state: v int [B, T, 17] (raw patch bytes) → logits int64 [B, T', 43]."""
    x = np.maximum(v.astype(np.int64), -40)
    a1 = iconv(T, 'c1', x); a2 = iconv(T, 'c2', a1, stride=2); a3 = iconv(T, 'c3', a2, dil=2)
    Bn, Tn, _ = a3.shape
    wih = T['gru.wih'].astype(np.int64); whh = T['gru.whh'].astype(np.int64); wo = T['out.w'].astype(np.int64)
    gi_all = rq(a3 @ wih.T, T['gru.Mih'], T['gru.Bih'])            # [B,T,384] Q12
    sig, tnh = T['lut.sig'], T['lut.tanh']
    h = np.zeros((Bn, 128), np.int64); out = np.zeros((Bn, Tn, wo.shape[0]), np.int64)
    for t in range(Tn):
        gi = gi_all[:, t]; gh = rq(h @ whh.T, T['gru.Mhh'], T['gru.Bhh'])
        r = lut(sig, gi[:, :128] + gh[:, :128]); z = lut(sig, gi[:, 128:256] + gh[:, 128:256])
        n = lut(tnh, gi[:, 256:] + ((r * gh[:, 256:] + (1 << 14)) >> 15))
        h = np.clip(n + ((z * (h - n) + (1 << 14)) >> 15), -32768, 32767)
        out[:, t] = (h @ wo.T) * T['out.M'].astype(np.int64) + T['out.B']
    return out


def istream(T, v):
    """The ENGINE'S STREAM over one signal's rows v [T, 17]: windows every STEP hops, the kept frames, greedy CTC.
    → (kept [(hop, class)], chars [(hop, char)], logits of the kept frames int64 [K, 43])."""
    n = len(v); kept = []; logs = []
    k = 0
    while STEP * k < n:
        a0 = STEP * k; seg = v[a0:a0 + W]
        lg = iforward(T, seg[None])[0]
        lo = 0 if k == 0 else KEEP0
        for j in range(lo, min(KEEP1 + 1, len(lg))):
            kept.append((a0 + 2 * j, int(np.argmax(lg[j])))); logs.append(lg[j])
        if a0 + 2 * KEEP1 + 2 >= n: break                                   # the next window's kept frames lie past the end
        k += 1
    chars = []; prev = 0
    for hop, b in kept:
        if b != prev and b != 0: chars.append((hop, ALPHABET[b - 1]))
        prev = b
    return kept, chars, (np.stack(logs) if logs else np.zeros((0, 43), np.int64))


# ── the file ─────────────────────────────────────────────────────────────────────────────────────────────────────────
DT = {np.dtype(np.int8): 1, np.dtype(np.int16): 2, np.dtype(np.int32): 3, np.dtype(np.int64): 4}
ORDER = ['c1.w', 'c1.M', 'c1.B', 'c2.w', 'c2.M', 'c2.B', 'c3.w', 'c3.M', 'c3.B', 'gru.wih', 'gru.Mih', 'gru.Bih',
         'gru.whh', 'gru.Mhh', 'gru.Bhh', 'out.w', 'out.M', 'out.B', 'lut.sig', 'lut.tanh']


def write(path, T, meta):
    """'VCWN' · u32 format 1 · u64 arch hash · u32 json length · json (version, run, scales…, informational) · tensors:
    char name[24] · u8 dtype (1 i8, 2 i16, 3 i32, 4 i64) · u8 ndim · u16 0 · u32 dims[3] · u32 bytes · data, padded to 8."""
    js = json.dumps(meta, sort_keys=True).encode()
    with open(path, 'wb') as f:
        f.write(b'VCWN' + struct.pack('<IQI', 1, ARCH_HASH, len(js)) + js)
        f.write(b'\0' * ((-f.tell()) % 8))
        for name in ORDER:
            a = np.ascontiguousarray(T[name]); dims = list(a.shape) + [1] * (3 - a.ndim)
            f.write(name.encode().ljust(24, b'\0') + struct.pack('<BBHIIII', DT[a.dtype], a.ndim, 0, *dims, a.nbytes))
            f.write(a.astype(a.dtype.newbyteorder('<')).tobytes()); f.write(b'\0' * ((-a.nbytes) % 8))
        f.write(b'END'.ljust(24, b'\0') + struct.pack('<BBHIIII', 0, 0, 0, 0, 0, 0, 0))


def read(path):
    """The file back (the gate and the tests use it, so they score exactly what ships)."""
    b = open(path, 'rb').read()
    assert b[:4] == b'VCWN'; fmt, ah, jl = struct.unpack_from('<IQI', b, 4); assert fmt == 1
    if ah != ARCH_HASH: raise SystemExit(f'{path}: arch hash {ah:016x} ≠ this tool\'s {ARCH_HASH:016x} — a different architecture')
    meta = json.loads(b[20:20 + jl]); o = 20 + jl; o += (-o) % 8; T = {}
    inv = {v: k for k, v in DT.items()}
    while True:
        name = b[o:o + 24].rstrip(b'\0').decode(); dt, nd, _, d0, d1, d2, nb = struct.unpack_from('<BBHIIII', b, o + 24); o += 44
        if name == 'END': break
        a = np.frombuffer(b, inv[dt].newbyteorder('<'), nb // inv[dt].itemsize, o).astype(inv[dt]).reshape([d0, d1, d2][:nd])
        T[name] = a; o += nb + (-nb) % 8
    return T, meta


def load_rows(paths, limit):
    """Raw patch bytes from npz sets (feat = v/40 as float16 → back to int8)."""
    out = []
    for p in paths:
        d = np.load(p); x = d['feat'][:limit].astype(np.float32)
        out.append(np.clip(np.round(x * 40), -128, 127).astype(np.int8))
    return np.concatenate(out)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--model', required=True); ap.add_argument('--out', required=True)
    ap.add_argument('--version', required=True); ap.add_argument('--run', default='')
    ap.add_argument('--calib', required=True, help='npz sets (comma-separated) whose windows set the activation scales')
    ap.add_argument('--calib-n', type=int, default=400, help='windows taken from each calibration set')
    ap.add_argument('--golden', default='', help='write golden vectors (test/fixtures/cw-nn/…) for the C++ test')
    ap.add_argument('--golden-patch', default='', help='a patch dump: the golden input is its longest signal (else a calib window chain)')
    ap.add_argument('--check', default='', help='npz set(s): float vs quantised greedy text on its windows')
    o = ap.parse_args()
    sd = torch.load(o.model, map_location='cpu'); f = fold(sd)
    rows = load_rows(o.calib.split(','), o.calib_n)
    x = np.clip(rows.astype(np.float64) / 40.0, -1.0, 5.0)
    acts = []
    for i in range(0, len(x), 64): acts.append([np.percentile(a, 99.99) for a in float_acts(f, x[i:i + 64])])
    a1, a2, a3 = (float(np.max([a[k] for a in acts])) / 127.0 for k in range(3))
    T = quantise(f, a1, a2, a3)
    meta = {'version': o.version, 'run': o.run, 'arch': ARCH, 'source': os.path.basename(o.model),
            'source_sha256': hashlib.sha256(open(o.model, 'rb').read()).hexdigest(),
            'created': time.strftime('%Y-%m-%dT%H:%M:%SZ', time.gmtime()), 'act_scales': [a1, a2, a3],
            'calib': [os.path.basename(p) for p in o.calib.split(',')], 'calib_windows': int(len(rows))}
    write(o.out, T, meta)
    T2, _ = read(o.out)
    for k in T: assert np.array_equal(T[k], T2[k]), k
    print(f'{o.out}: {os.path.getsize(o.out):,} bytes, arch {ARCH_HASH:016x}, scales {a1:.4f} {a2:.4f} {a3:.4f}')

    if o.check:
        net = CwNet(classes=len(ALPHABET) + 1); net.load_state_dict(sd); net.eval()
        cx = load_rows(o.check.split(','), 100000)
        labels = []
        for p in o.check.split(','): labels += [t.split('|')[0] for t in np.load(p)['text']]
        fr = qr = same = 0
        for i in range(0, len(cx), 64):
            v = cx[i:i + 64]
            with torch.no_grad(): lpf = net(torch.from_numpy(np.clip(v.astype(np.float32) / 40, -1, 5)))
            lq = iforward(T, v)
            for j in range(len(v)):
                a = greedy(lpf[j], ALPHABET); b = greedy(torch.from_numpy(lq[j].astype(np.float64)), ALPHABET)
                fr += a == labels[i + j]; qr += b == labels[i + j]; same += a == b
        n = len(cx)
        print(f'check {n} windows: float reads {100 * fr / n:.1f} % exactly, quantised {100 * qr / n:.1f} %; same text {100 * same / n:.1f} %')

    if o.golden:
        if o.golden_patch:
            from eval_kiq import REC, REC1
            sz = os.path.getsize(o.golden_patch)
            r = np.memmap(o.golden_patch, dtype=REC if sz % 37 == 0 else REC1, mode='r')[:3_000_000]
            ids, cnt = np.unique(np.asarray(r['id']), return_counts=True)
            sid = ids[np.argmax(cnt)]; v = np.asarray(r['v'][np.asarray(r['id']) == sid])[:4000]
        else:
            v = rows[:4].reshape(-1, 17)[:4000]
        kept, chars, logs = istream(T, v)
        hb = struct.pack('<Q', fnv1a64_bytes(logs.astype('<i8').tobytes()))   # ★ FNV-1a over the kept logits' bytes
        os.makedirs(os.path.dirname(o.golden) or '.', exist_ok=True)
        with open(o.golden, 'wb') as g:
            g.write(b'VCWG' + struct.pack('<III', 1, len(v), len(kept)))
            g.write(v.astype(np.int8).tobytes())
            g.write(np.array([c for _, c in kept], np.int8).tobytes())
            g.write(np.array([h for h, _ in kept], np.int32).astype('<i4').tobytes())
            g.write(hb)
        txt = ''.join(c for _, c in chars)
        print(f'golden {o.golden}: {len(v)} hops, {len(kept)} kept frames, {len(chars)} chars: {txt[:120]!r}')


if __name__ == '__main__':
    main()
