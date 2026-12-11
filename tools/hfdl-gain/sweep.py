#!/usr/bin/env python3
"""sweep.py — hfdl-gain (12-11): run hfdlbench over every recorded CU8 file with a set of switch variants; totals per
variant (bursts, CRC-good LPDUs, named aircraft) and what each variant found beyond the baseline.

  sweep.py --iq DIR --out DIR --bench PATH [--files GLOB] [--jobs 3] VARIANT...
  VARIANT = name=ENV1=v,ENV2=v   (e.g. base=  iter2=HX_ITER=2)
"""
import argparse, collections, glob, json, os, subprocess, sys
from concurrent.futures import ThreadPoolExecutor
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import compare

DIALS = {   # kHz, USB dial (the HFDL frequencies inside each recorded window)
    '10000': [10027, 10060, 10063, 10066, 10075, 10081, 10084, 10093],
    '13300': [13264, 13270, 13276, 13303, 13312, 13315, 13321, 13324, 13342, 13351, 13354],
    '17900': [17901, 17912, 17916, 17919, 17922, 17928, 17934, 17958, 17967, 17985],
    '5600': [5544, 5547, 5583, 5589, 5622, 5652, 5655, 5720],
    '8900': [8825, 8834, 8843, 8885, 8886, 8894, 8912, 8927, 8936, 8942, 8948, 8957, 8977],
    '11300': [11306, 11312, 11318, 11321, 11327, 11348, 11354, 11384, 11387],
}


def run(bench, f, env, outp):
    if os.path.exists(outp) and os.path.getsize(outp) > 0: return outp
    meta = json.load(open(f[:-4] + '.json'))
    band = os.path.basename(f).split('-')[0]
    e = dict(os.environ); e.update(env)
    with open(outp + '.tmp', 'w') as o:
        subprocess.run(['nice', '-n', '10', bench, f, str(meta['rate']), str(meta['centre'])] + [str(k * 1000) for k in DIALS[band]], env=e, stdout=o, check=True)
    os.rename(outp + '.tmp', outp)
    return outp


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--iq', required=True); ap.add_argument('--out', required=True); ap.add_argument('--bench', required=True)
    ap.add_argument('--files', default='*.cu8'); ap.add_argument('--jobs', type=int, default=3)
    ap.add_argument('variants', nargs='+')
    o = ap.parse_args()
    os.makedirs(o.out, exist_ok=True)
    files = sorted(glob.glob(os.path.join(o.iq, o.files)))
    vs = []
    for v in o.variants:
        name, _, envs = v.partition('=')
        env = dict(x.split('=', 1) for x in envs.split(',') if x)
        vs.append((name, env))
    jobs = []
    with ThreadPoolExecutor(o.jobs) as ex:
        for f in files:
            for name, env in vs:
                outp = os.path.join(o.out, os.path.basename(f)[:-4] + '.' + name + '.jsonl')
                jobs.append((f, name, ex.submit(run, o.bench, f, env, outp)))
    res = collections.defaultdict(list); sums = collections.defaultdict(collections.Counter)
    for f, name, fut in jobs:
        p = fut.result()
        res[name] += compare.ours(p)
        for l in open(p):
            if '"sum":1' in l:
                d = json.loads(l); sums[name].update({k: v for k, v in d.items() if isinstance(v, (int, float)) and k != 'sum'})
    base = vs[0][0]
    bA, _ = compare.aircraft(res[base]); bK = collections.Counter(map(compare.key, res[base]))
    def idset(ms):
        out = set()
        for m in ms:
            if m['down']: out |= {x for x in (m['icao'] and 'I:' + m['icao'], m['flight'] and 'F:' + m['flight'], m['reg'] and 'R:' + m['reg']) if x}
        return out
    bI = idset(res[base])
    print(f'{len(files)} files, {sums[base]["sec"] / 3600:.2f} h of band-recordings')
    for name, _ in vs:
        s = sums[name]; A, anon = compare.aircraft(res[name]); K = collections.Counter(map(compare.key, res[name]))
        print(f'{name:>12}: bursts {s["bursts"]:5d} spduOk {s["spduOk"]:4d} hdrOk {s["hdrOk"]:5d} hdrBad {s["hdrBad"]:4d} LPDUs {len(res[name]):5d} '
              f'(+{sum((K - bK).values())} −{sum((bK - K).values())} vs {base}) aircraft {len(A)} ({len(A) - len(bA):+d}) new ids {sorted(idset(res[name]) - bI)[:8]}')


if __name__ == '__main__':
    main()
