#!/usr/bin/env python3
"""heldout_score.py --start <unix s> run… — ★ V12 12-03 (the replay: kiq-cw-replay x --cf32 <capture> --rate 96000 --start S
--lo 13997000 --hi 14093000) the held-out 20 m day capture: coverage of M9PSY's calls by his SNR, and our spots judged against
his whole day of spots (every band) + the CQ WW weekend archive; 'bust' = one edit from one of his calls within 1 kHz."""
import sys, os, json, csv, collections, statistics
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from contest_score import lev1, archive_counts
from snr_funnel import BK, bucket
if sys.argv[1] != '--start': sys.exit('usage: heldout_score.py --start <unix s> run…')
T0 = float(sys.argv[2]); T1 = T0 + 10200; RUNS = sys.argv[3:]
d = json.load(open(os.environ.get('SPOTS', os.path.expanduser('~/VibeSDR-ml/m9iq/spots.json'))))['theirs'].values()
day = set(x['call'].upper() for x in d)
m9 = collections.defaultdict(list)
for x in d:
    if T0 <= x['t'] <= T1 + 300 and 13997000 <= x['hz'] <= 14093000: m9[x['call'].upper()].append((x['hz'], float(x['snr'] or 0)))
msnr = {c: statistics.median(s for _, s in v) for c, v in m9.items()}
arc = archive_counts(os.path.expanduser('~/VibeSDR-test-audio/m9psy-cw/reference/cqww-cw-2026'))
def judge(c, khz):
    if c in day: return 'ok'
    if any(lev1(c, g) and min(abs(h / 1e3 - khz) for h, _ in v) <= 1.0 for g, v in m9.items()): return 'bust'
    return 'ok' if arc.get(c, 0) >= 3 else 'unver'
print(f"held-out 20 m 12-02 13:19, 170 min: M9PSY {len(m9)} calls")
for name in RUNS:
    sp = {}
    for r in csv.DictReader(open(f'{name}.csv')): sp.setdefault(r['call'].upper(), (float(r['khz']), float(r['snr'])))
    print(f"== {name}\n{'bucket':7} {'M9':>4} {'spot':>4} {'cov%':>5} | {'ours':>4} {'bust':>4} {'unver':>5} {'acc%':>6}")
    tot = collections.Counter()
    for _, _, b in BK + [(0, 0, 'all')]:
        m = [c for c in m9 if b == 'all' or bucket(msnr[c]) == b]
        o = [c for c in sp if b == 'all' or bucket(msnr[c] if c in msnr else sp[c][1]) == b]
        j = collections.Counter(judge(c, sp[c][0]) for c in o)
        cov = sum(c in sp for c in m)
        print(f"{b:7} {len(m):4d} {cov:4d} {100*cov/max(1,len(m)):5.1f} | {len(o):4d} {j['bust']:4d} {j['unver']:5d} {100*j['ok']/max(1,len(o)):6.1f}")
    bad = [c for c in sp if judge(c, sp[c][0]) != 'ok']
    print('   not verified:', ' '.join(bad[:30]))
