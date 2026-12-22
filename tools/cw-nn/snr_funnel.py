#!/usr/bin/env python3
"""snr_funnel.py <run> [run…] — ★ V12 12-03 WHERE M9PSY'S CALLS ARE LOST, by HIS SNR (≤3, 3–6, 6–9, 9–12, 12–15, >15 dB), on
MadPsy's CQ WW 20 m recording. <run> = the path without extension of a kiq-cw-replay run made with VIBE_CW_SIGLOG=1
VIBE_CW_WORDLOG=1 VIBE_CW_IDLOG=1 (<run>.csv = spots, <run>.log = stderr). Columns: det (any signal ±80 Hz, ±60 s of one of
his spots), conf (a CONFIRMED one), word (the call read as a word ±300 Hz, any lane / either reader), ID (identified in a
spotting context), spot; then our spots judged as contest_score.py does (refs + weekend archive), bucketed by his SNR
(or ours when he never spotted the call). Env: GATE (dir with ref-cl.csv, ref-m9.csv), ARC (the weekend archive)."""
import sys, os, csv, collections, statistics, datetime
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from contest_score import lev1, archive_counts
G = os.environ.get('GATE', os.path.expanduser('~/VibeSDR-ml/gate')); ARC = os.environ.get('ARC', os.path.expanduser('~/VibeSDR-test-audio/m9psy-cw/reference/cqww-cw-2026'))
BK = [(-99, 3, '<=3'), (3, 6, '3-6'), (6, 9, '6-9'), (9, 12, '9-12'), (12, 15, '12-15'), (15, 99, '>15')]
def bucket(x):
    for lo, hi, n in BK:
        if lo < x <= hi: return n
    return '>15'
def ts(s): return datetime.datetime.strptime(s, '%Y-%m-%dT%H:%M:%SZ' if 'Z' in s and '.' not in s else '%Y-%m-%dT%H:%M:%S.%fZ').replace(tzinfo=datetime.timezone.utc).timestamp()
T0, T1 = 1795971198, 1795971198 + 42 * 60 + 30
m9 = collections.defaultdict(list)
for r in csv.DictReader(open(f'{G}/ref-m9.csv')):
    if r['band'] != '20m' or not (14000000 <= float(r['frequency']) <= 14090000): continue
    m9[r['callsign'].upper()].append((ts(r['timestamp']), float(r['frequency']), float(r['snr'])))
msnr = {c: statistics.median(x[2] for x in v) for c, v in m9.items()}
cl = [r for r in csv.DictReader(open(f'{G}/ref-cl.csv')) if r.get('band') == '20' and 14000 <= float(r['khz']) <= 14090]
good = collections.defaultdict(list)
for r in cl:
    if not r['bust']: good[r['call'].upper()].append(float(r['khz']))
clbust = set(r['call'].upper() for r in cl if r['bust'])
arc = archive_counts(ARC)
def judge(c, k):
    if c in good or c in m9: return 'ok'
    if c in clbust or any(lev1(c, g) and min(abs(x - k) for x in fs) <= 1.0 for g, fs in good.items()): return 'bust'
    return 'ok' if arc.get(c, 0) >= 3 else 'wrong'
def load(name):
    sig = {}; words = collections.defaultdict(list); ids = collections.defaultdict(list)
    for l in open(name + '.log'):
        p = l.rstrip('\n').split(',')
        if p[0] == 'SG':
            t, i, rf, ev = int(p[1]) / 1e3, int(p[2]), float(p[3]), p[4]
            d = sig.setdefault(i, {'rf': rf, 'b': t, 'c': None, 'd': T1 + 99, 'snr': float(p[5])})
            if ev == 'C': d['c'] = t; d['rf'] = rf
            if ev == 'D': d['d'] = t
        elif p[0] in ('W', 'WN'):
            t = int(p[1]) / 1e3; rf = float(p[4] if p[0] == 'W' else p[3]); w = p[-1]
            words[w].append((t, rf, p[0]))
        elif p[0] in ('ID', 'IDN'):
            ids[p[2]].append((int(p[1]) / 1e3, float(p[3]), int(p[4]), int(p[5]), p[6], float(p[11]), p[0]))
    spots = {}
    for r in csv.DictReader(open(name + '.csv')): spots.setdefault(r['call'].upper(), (float(r['khz']), float(r['snr']), r['reader']))
    return sig, words, ids, spots
def stages(name):
    sig, words, ids, spots = load(name)
    sl = list(sig.values())
    tab = collections.defaultdict(collections.Counter)
    for c, v in m9.items():
        b = bucket(msnr[c]); st = tab[b]; st['m9'] += 1
        det = conf = False
        for (t, f, _) in v:
            for s in sl:
                if abs(s['rf'] - f) <= 80 and s['b'] - 60 <= t and s['d'] + 60 >= t:
                    det = True
                    if s['c'] is not None and s['c'] - 60 <= t: conf = True
        wd = any(abs(rf - f) <= 300 for (t2, rf, _) in words.get(c, []) for (t, f, _) in v)
        idd = c in ids
        sp = c in spots
        st['det'] += det; st['conf'] += conf; st['word'] += wd; st['id'] += idd; st['spot'] += sp
        st['spot_notid'] += sp and not idd
        if idd and not sp: st['id_nospot'] += 1
    acc = collections.defaultdict(collections.Counter)
    for c, (k, snr, rd) in spots.items():
        b = bucket(msnr[c]) if c in msnr else bucket(snr)
        acc[b]['n'] += 1; acc[b][judge(c, k)] += 1
        acc['all']['n'] += 1; acc['all'][judge(c, k)] += 1
    return tab, acc
def report(name):
    tab, acc = stages(name)
    print(f"== {name}")
    print(f"{'bucket':7} {'M9':>4} {'det':>4} {'conf':>4} {'word':>4} {'ID':>4} {'spot':>4} {'cov%':>5} | {'ours':>4} {'bust':>4} {'wrng':>4} {'acc%':>6}")
    T = collections.Counter()
    for _, _, b in BK:
        s = tab[b]; a = acc[b]; T.update(s)
        print(f"{b:7} {s['m9']:4d} {s['det']:4d} {s['conf']:4d} {s['word']:4d} {s['id']:4d} {s['spot']:4d} {100*s['spot']/max(1,s['m9']):5.1f} | {a['n']:4d} {a['bust']:4d} {a['wrong']:4d} {100*a['ok']/max(1,a['n']):6.1f}")
    a = acc['all']
    print(f"{'all':7} {T['m9']:4d} {T['det']:4d} {T['conf']:4d} {T['word']:4d} {T['id']:4d} {T['spot']:4d} {100*T['spot']/max(1,T['m9']):5.1f} | {a['n']:4d} {a['bust']:4d} {a['wrong']:4d} {100*a['ok']/max(1,a['n']):6.1f}")
if __name__ == '__main__':
    for n in sys.argv[1:]: report(n)
