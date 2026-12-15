#!/usr/bin/env python3
"""score.py — ★ V12 12-10 (ft8-nn) the offline scorer: EXTRA valid decodes a net's LLRs give through OUR LDPC/OSD.

  python3 score.py --ft8nn BIN --hour HOUR.f32 --start UTC [--net net.pt] [--jt9 jt9.txt] [--work DIR]

1. ft8nn decode --profile live (the server's decoder, unloaded, deep tier) with --fails: every candidate the second look
   could not decode, its matched-filter features.
2. LLRs for every fail: the CLASSICAL one-symbol detector (a control — it should find ~nothing: those already failed) and
   the NET (tone posteriors → bit LLRs), each raw and on ft8_lib's scale.
3. ft8nn llr: our BP (25, stall 5) → OSD (24 errors, pairs over 40, near misses ≤ 12) → CRC-14 → the unpack check →
   ft8OsdPlausible for OSD. A message ours did not decode in that slot = EXTRA.
4. Corroboration: an extra whose calls the hour heard elsewhere (ours, any slot) or jt9 decoded in that slot.
"""
import argparse, collections, os, re, subprocess, sys
import numpy as np
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import ft8nnlib as L

TOK = re.compile(r'^(R|R?[-+]\d\d|[A-R]{2}\d\d|RRR|RR73|73|CQ|DE|QRZ|DX|TEST|POTA|<\.\.\.>|\?)$')


def norm(m):
    return ' '.join('<H>' if x.startswith('<') else x for x in m.split())


def calls(m):
    return [x for x in m.replace('<', '').replace('>', '').split() if not TOK.match(x)]


def read_d(path):
    per = collections.defaultdict(set)
    for ln in open(path):
        p = ln.split(None, 6)
        if p and p[0] == 'D' and len(p) == 7: per[float(p[1])].add(norm(p[6].strip()))
    return per


def read_jt9(path, t0):
    """jt9's own output (headroom.sh's .jt9raw): slot from hhmmss on the day of t0; AP-tagged lines kept here (a corroboration)"""
    import calendar, time
    day = time.strftime('%Y-%m-%d', time.gmtime(t0)); per = collections.defaultdict(set)
    for l in open(path):
        m = re.match(r'^(\d{6})\s+(-?\d+)\s+(-?[\d.]+)\s+(\d+)\s+~\s+(.*?)\s*$', l)
        if not m: continue
        msg = re.sub(r'(\s+\?)?(\s+a\d)?$', '', m.group(5)).strip()
        per[float(calendar.timegm(time.strptime(day + ' ' + m.group(1), '%Y-%m-%d %H%M%S')))].add(norm(msg))
    return per


def run_llr(ft8nn, Lm, path):
    Lm.astype('<f4').tofile(path)
    out = subprocess.run([ft8nn, 'llr', path], capture_output=True, text=True).stdout.splitlines()
    res = []
    for ln in out:
        p = ln.split(None, 3)
        res.append((p[2], p[3].strip() if len(p) > 3 else ''))
    return res


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--ft8nn', required=True); ap.add_argument('--hour', required=True); ap.add_argument('--start', required=True)
    ap.add_argument('--net', default=''); ap.add_argument('--jt9', default=''); ap.add_argument('--work', default='.')
    ap.add_argument('--device', default='cpu'); ap.add_argument('--profile', default='live')
    o = ap.parse_args()
    os.makedirs(o.work, exist_ok=True)
    tag = os.path.basename(o.hour).split('.')[0]
    dec, fails = os.path.join(o.work, tag + '.dec.txt'), os.path.join(o.work, tag + '.fails.bin')
    if not os.path.exists(fails):
        with open(dec, 'w') as f:
            subprocess.run(['nice', '-n', '10', o.ft8nn, 'decode', o.hour, o.start, '--profile', o.profile, '--fails', fails], stdout=f, check=True)
    ours = read_d(dec)
    heard = set(c for s in ours.values() for m in s for c in calls(m))
    jt = read_jt9(o.jt9, float(o.start)) if o.jt9 else {}
    heard |= set(c for s_ in jt.values() for m in s_ for c in calls(m))   # ★ a call jt9 heard in any slot of the hour
    r = L.load(fails)
    c = L.norm(L.cplx(r))
    print(f'{tag}: ours {sum(len(s) for s in ours.values())} decodes in {len(ours)} slots; {len(r)} failed candidates '
          f'(sync ≥ 8 of 21: {(r["sync"] >= 8).sum()})')
    sets = {'classical 1-sym': L.classical_llr(c)}
    sets['classical 1-sym ft8lib-scale'] = L.ft8lib_scale(sets['classical 1-sym'])
    if o.net:
        import torch
        ck = torch.load(o.net, map_location='cpu'); net = L.make_net(ck['width']); net.load_state_dict(ck['state']); net.eval()
        lp = []
        with torch.no_grad():
            for i in range(0, len(c), 2048):
                lp.append(torch.log_softmax(net(torch.from_numpy(L.features(c[i:i + 2048]))), 1).numpy().transpose(0, 2, 1))
        lp = np.concatenate(lp) if lp else np.zeros((0, 79, 8), np.float32)
        Ln = L.tone_llr_to_bits(lp)
        sets['net'] = Ln; sets['net ft8lib-scale'] = L.ft8lib_scale(Ln)
        for k in (0.5, 2.0): sets[f'net x{k}'] = Ln * k
    for name, Lm in sets.items():
        res = run_llr(o.ft8nn, Lm, os.path.join(o.work, tag + '.llr.f32'))
        extra = {}
        for i, (how, text) in enumerate(res):
            if how == '-': continue
            S = float(r['slot'][i]); m = norm(text)
            if m in ours.get(S, ()): continue
            extra.setdefault((S, m), (how, int(r['sync'][i]), float(r['hz'][i])))
        corr = sum(1 for (S, m) in extra if all(x in heard for x in calls(m)) or m in jt.get(S, ()))
        injt = sum(1 for (S, m) in extra if m in jt.get(S, ()))
        sy = np.array([v[1] for v in extra.values()]) if extra else np.zeros(0)
        print(f'  {name:30s} extra {len(extra):4d}  corroborated {corr:4d}' + (f'  in jt9 {injt}' if jt else '') +
              f'   by Costas hits: <8 {(sy < 8).sum()}, 8-11 {((sy >= 8) & (sy < 12)).sum()}, ≥12 {(sy >= 12).sum()}')
        for (S, m), v in sorted(extra.items(), key=lambda kv: all(x in heard for x in calls(kv[0][1])) or kv[0][1] in jt.get(kv[0][0], ()))[:12]:
            print(f'      {S:.0f} {v[0]:3s} sync {v[1]:2d} {v[2]:7.1f} Hz  {m}' + ('' if all(x in heard for x in calls(m)) or m in jt.get(S, ()) else '   ← UNCORROBORATED'))


if __name__ == '__main__':
    main()
