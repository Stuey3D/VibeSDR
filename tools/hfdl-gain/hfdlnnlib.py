"""hfdlnnlib.py — hfdl-gain (12-11): read hfdlbench's HX_DUMP, and the HFDL coding layers in numpy (descramble,
deinterleave, rate-¼ pair sum, K=7 Viterbi, the frame checks) so a soft-value net is judged by the same Viterbi + CRC as
the decoder. Mirrors vibe_hfdl.h exactly; check_chain() proves it reproduces the C++ decode bit for bit."""
import struct
import numpy as np

K_DATA = 30


def read_dump(path):
    out = []
    with open(path, 'rb') as f:
        while True:
            h = f.read(32)
            if len(h) < 32: break
            magic, mode, kind, lall, lok, taps, n, khz = struct.unpack('<8i', h)
            assert magic == 0x48464431
            t, = struct.unpack('<d', f.read(8)); snr, = struct.unpack('<f', f.read(4))
            ds = np.frombuffer(f.read(8 * n), np.complex64)
            sg = np.frombuffer(f.read(4 * n), np.float32)
            win = np.frombuffer(f.read(8 * n * taps), np.complex64).reshape(n, taps)
            nb, = struct.unpack('<i', f.read(4))
            bits = np.frombuffer(f.read(nb), np.uint8)
            ref = np.frombuffer(f.read(8 * n), np.complex64)
            seg = n // K_DATA
            se = np.frombuffer(f.read(4 * seg), np.float32)
            out.append(dict(mode=mode, kind=kind, lall=lall, lok=lok, taps=taps, n=n, khz=khz, t=t, snr=snr, ds=ds, sg=sg, win=win,
                            bits=bits, ref=ref, segerr=se))
    return out


def good(b):
    return b['kind'] == 1 or (b['kind'] == 3 and b['lok'] == b['lall'])


def mode_of(m):
    bps = 1 if (m & 3) in (0, 1) else 2 if (m & 3) == 2 else 3
    return dict(bps=bps, segments=72 if m < 4 else 168, rate=4 if (m & 3) == 0 else 2, colshift=17 if m < 4 else 23)


_scr_cache = {}
def scrambler(n):
    if n not in _scr_cache:
        out = np.zeros(n, np.int8); hist = 0x4D4B; used = 0
        for i in range(n):
            if used == 120: hist = 0x4D4B; used = 0
            b = (hist ^ (hist >> 14)) & 1
            hist = ((hist << 1) | b) & 0x7FFF; used += 1; out[i] = b
        _scr_cache[n] = out
    return _scr_cache[n]


_dil_cache = {}
def deinterleave_order(n, colshift):
    key = (n, colshift)
    if key not in _dil_cache:
        rows, step = 40, 9; cols = n // rows
        cell = np.zeros(n, np.int64)
        for i in range(n):
            c = ((i // rows) - colshift * i) % cols
            cell[(i % rows) * cols + c] = i
        k = np.arange(n)
        _dil_cache[key] = cell[((step * k) % rows) * cols + k // rows]
    return _dil_cache[key]


_OUTS = np.array([(bin(r & 0x6D).count('1') & 1) | ((bin(r & 0x4F).count('1') & 1) << 1) for r in range(128)])


def viterbi27(soft):
    """soft[2i], soft[2i+1] = the pair for bit i, positive = 0. Same tie rule as the C++ (m1 > m0 picks the high state)."""
    nb = len(soft) // 2
    s = np.asarray(soft, np.float64).reshape(nb, 2)
    ns = np.arange(64); b = ns & 1; p0 = ns >> 1; p1 = p0 | 32
    o0 = _OUTS[((p0 << 1) | b) & 127]; o1 = _OUTS[((p1 << 1) | b) & 127]
    pm = np.full(64, -1e30); pm[0] = 0
    dec = np.zeros((nb, 64), bool)
    for i in range(nb):
        s0, s1 = s[i]
        bm = np.array([s0 + s1, -s0 + s1, s0 - s1, -s0 - s1])
        m0 = pm[p0] + bm[o0]; m1 = pm[p1] + bm[o1]
        d = m1 > m0; dec[i] = d; pm = np.where(d, m1, m0)
    bits = np.zeros(nb, np.uint8); st = 0
    for i in range(nb - 1, -1, -1):
        bits[i] = st & 1
        hi = int(dec[i, st]); st = (st >> 1) | (hi << 5)
    return bits


def fcs16(b):
    c = 0xFFFF
    for x in b:
        c ^= int(x)
        for _ in range(8): c = (c >> 1) ^ 0x8408 if c & 1 else c >> 1
    return (~c) & 0xFFFF


def crc_ok(b, n):
    return len(b) >= n + 2 and fcs16(b[:n]) == (int(b[n]) | int(b[n + 1]) << 8)


def judge(by):
    """(kind, lpdus ok, lpdus all, list of good LPDU byte strings) — as classify_ + parseMpdu."""
    if len(by) < 66: return 4, 0, 0, []
    if not by[0] & 1: return (1 if crc_ok(by, 64) else 2), 0, 0, []
    down = (by[0] & 2) != 0
    lp = []
    if down:
        L = (by[0] >> 2) & 15; hdr = 6 + L
        if len(by) < hdr + 2: return 4, 0, L, []
        lp = [int(by[6 + i]) + 1 for i in range(L)]
    else:
        A = ((by[0] >> 4) & 7) + 1; at = 2
        for _ in range(A):
            if at + 2 > len(by): return 4, 0, len(lp), []
            La = by[at + 1] >> 4; at += 2
            if at + La > len(by): return 4, 0, len(lp), []
            lp += [int(by[at + i]) + 1 for i in range(La)]; at += La
        hdr = at
    if not crc_ok(by, hdr): return 4, 0, len(lp), []
    at = hdr + 2; ok = []
    for ln in lp:
        if at + ln > len(by): break
        if ln >= 3 and crc_ok(by[at:at + ln], ln - 2): ok.append(bytes(by[at:at + ln]))
        at += ln
    return 3, len(ok), len(lp), ok


def decode_llr(mode, coded_llr):
    """coded LLRs in received order (after descrambling; + = bit 0) → (kind, ok, all, good LPDUs, bits)."""
    md = mode_of(mode)
    v = np.asarray(coded_llr)[deinterleave_order(len(coded_llr), md['colshift'])]
    if md['rate'] == 4: v = v[0::2] + v[1::2]
    bits = viterbi27(v)
    nby = (len(bits) + 7) // 8
    by = np.zeros(nby, np.uint8)
    for i, x in enumerate(bits): by[i // 8] |= int(x) << (i % 8)
    k, ok, al, lps = judge(by)
    return k, ok, al, lps, bits


def bpsk_llr(b, sym=None):
    """the decoder's own BPSK soft values: 2·Re(o)/σ², descrambled."""
    o = b['ds'] if sym is None else sym
    s = 1 - 2 * scrambler(len(o)).astype(np.float32)
    return 2 * (o.real * s) / b['sg']


def check_chain(bursts):
    """our numpy chain on the C++ soft values must give the C++ verdict exactly (BPSK modes)."""
    same = tot = 0
    for b in bursts:
        if mode_of(b['mode'])['bps'] != 1: continue
        k, ok, al, _, bits = decode_llr(b['mode'], bpsk_llr(b))
        tot += 1; same += (k == b['kind'] and ok == b['lok'] and np.array_equal(bits, b['bits']))
    return same, tot
