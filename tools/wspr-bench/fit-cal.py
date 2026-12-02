#!/usr/bin/env python3
"""fit-cal.py — fit the WSPR reported SNR's calibration (kCal0, kCalBusy, kCalSpread in decoders/digimodes/wspr_decoder.cpp)
to what WSPRnet reporters published for the same stations in the same slots.

The reported figure is   snr = measured + kCal0 + kCalBusy * busy + kCalSpread * spread
where `measured` is the definition (the signal on its own track over the masked-band floor), `busy` the share of the
±100 Hz band the slot's decoded signals cover and `spread` the floor cells' median over their 10th percentile (dB, 0 on
Gaussian noise). All three come out of `wspr_bench wav FILE START DIAL --cal` as lines

    C <slotUtc> <pass> <measured> <busy> <refSnr|NA> <message_with_underscores> <spread> <reported>

THE REFERENCE is the MEDIAN SNR of the WSPRnet reporters within --km of the receiver for the same transmitter and slot,
from wspr.live (the public ClickHouse mirror of WSPRnet). Fetch it once and keep it beside the recording:

  fit-cal.py fetch --from '2026-12-02 15:54:00' --to '2026-12-02 16:30:00' --band 7 --at 52.312 -0.875 --km 300 > ref40.tsv

then fit on some recordings (or some slots) and test on the rest:

  fit-cal.py fit --cal A.cal B.cal --ref ref40.tsv ref20.tsv [--hold-odd-slots] [--terms busy,spread] [--today A.today ...]
              [--offset 3.08 -2.26] [--no-fit]

A receiver is not the median receiver: its antenna and site put its reports above or below its neighbours' by a
steady amount per band and time of day. `history` measures that from the receiver's own past WSPRnet reports
(e.g. STUEY3D, the same RX888 and antenna, while it ran wsprd), and --offset adds it to the reference, so the target
is "what a WSPRnet reporter on THIS antenna would have said":

  fit-cal.py history --reporter STUEY3D --since '2026-11-10 00:00:00' --minutes 954 990 --at 52.312 -0.875

--today takes the D lines of another build's `wspr_bench wav` over the same recordings (a black box: only its printed
figures are read) and reports it against the same reference. Nothing here is fitted to another decoder's numbers — only
to what reporters published.
"""
import argparse, math, statistics, sys, time, urllib.parse, urllib.request
from datetime import datetime, timezone

UA = 'wspr-cal-harness'


def fetch(a):
    q = ("SELECT toUnixTimestamp(time), band, rx_sign, rx_lat, rx_lon, tx_sign, snr FROM wspr.rx "
         "WHERE time >= '%s' AND time < '%s' AND band = %d AND greatCircleDistance(rx_lon, rx_lat, %f, %f) < %d "
         "ORDER BY time FORMAT TSV" % (a.frm, a.to, a.band, a.at[1], a.at[0], int(a.km * 1000)))
    url = 'https://db1.wspr.live/?query=' + urllib.parse.quote(q)
    body = urllib.request.urlopen(urllib.request.Request(url, headers={'User-Agent': UA}), timeout=60).read().decode()
    sys.stdout.write('# wspr.live wspr.rx, band %d, within %.0f km of %.3f %.3f, %s … %s, fetched %s\n'
                     % (a.band, a.km, a.at[0], a.at[1], a.frm, a.to, datetime.now(timezone.utc).isoformat(timespec='seconds')))
    sys.stdout.write('# unix_time\tband\trx_sign\trx_lat\trx_lon\ttx_sign\tsnr\n')
    sys.stdout.write(body)


def history(a):
    q = ("WITH s AS (SELECT time, band, tx_sign, snr FROM wspr.rx WHERE rx_sign = '{r}' AND time >= '{t}' "
         "AND toHour(time) * 60 + toMinute(time) BETWEEN {m0} AND {m1}), "
         "o AS (SELECT time, band, tx_sign, median(snr) AS m, count() AS c FROM wspr.rx WHERE time >= '{t}' "
         "AND rx_sign != '{r}' AND greatCircleDistance(rx_lon, rx_lat, {lon}, {lat}) < {d} "
         "GROUP BY time, band, tx_sign HAVING c >= 3) "
         "SELECT band, count(), median(s.snr - o.m), round(avg(s.snr - o.m), 2), round(stddevPop(s.snr - o.m), 2), "
         "uniqExact(toDate(time)) FROM s INNER JOIN o USING (time, band, tx_sign) GROUP BY band ORDER BY band FORMAT TSV"
         ).format(r=a.reporter, t=a.since, m0=a.minutes[0], m1=a.minutes[1], lat=a.at[0], lon=a.at[1], d=int(a.km * 1000))
    url = 'https://db1.wspr.live/?query=' + urllib.parse.quote(q)
    body = urllib.request.urlopen(urllib.request.Request(url, headers={'User-Agent': UA}), timeout=180).read().decode()
    print('band\tspots\tmedian\tmean\tsd\tdays   (%s minus the median of reporters within %.0f km)' % (a.reporter, a.km))
    sys.stdout.write(body)


def read_ref(paths, exclude):
    """(slot, tx_sign) → (median snr, number of reporters)."""
    per = {}
    for p in paths:
        for line in open(p):
            if line.startswith('#') or not line.strip():
                continue
            t, band, rx, la, lo, tx, snr = line.rstrip('\n').split('\t')
            if rx in exclude:
                continue
            per.setdefault((int(t), tx.upper()), {})[rx] = float(snr)   # one report per reporter
    return {k: (statistics.median(v.values()), len(v)) for k, v in per.items()}


def call_of(msg):
    return msg.split()[0].strip('<>').upper()


def read_cal(path):
    rows = []
    for line in open(path):
        if not line.startswith('C '):
            continue
        p = line.split()
        rows.append({'slot': int(float(p[1])), 'pass': int(p[2]), 'measured': float(p[3]), 'busy': float(p[4]),
                     'msg': p[6].replace('_', ' '), 'spread': float(p[7]) if len(p) > 7 else 0.0,
                     'reported': int(p[8]) if len(p) > 8 else None, 'file': path})
    return rows


def read_today(path, start_utc_by_file=None):
    """D lines: 'D HHMM pass snr (true) dt freq drift message…' with the slot from the S lines' order — keyed by
    (HHMM, call). Returns {(hhmm, call): snr}."""
    out = {}
    for line in open(path):
        if not line.startswith('D '):
            continue
        p = line.replace('( ', '(').replace('( ', '(').split()   # "( -1.5)" is one field
        if p[2] == 'ref':
            continue
        msg = ' '.join(p[8:]).replace('OURS ONLY', '').strip()
        out[(p[1], call_of(msg))] = int(p[3])
    return out


def hhmm(slot):
    return datetime.fromtimestamp(slot, timezone.utc).strftime('%H%M')


def solve(rows, terms):
    """Least squares for ref − measured = c0 + Σ c_t·x_t."""
    cols = ['1'] + terms
    X = [[1.0] + [r[t] for t in terms] for r in rows]
    y = [r['ref'] - r['measured'] for r in rows]
    n = len(cols)
    A = [[sum(X[k][i] * X[k][j] for k in range(len(X))) for j in range(n)] for i in range(n)]
    b = [sum(X[k][i] * y[k] for k in range(len(X))) for i in range(n)]
    for i in range(n):                      # Gauss–Jordan, tiny system
        piv = max(range(i, n), key=lambda r: abs(A[r][i]))
        A[i], A[piv] = A[piv], A[i]; b[i], b[piv] = b[piv], b[i]
        if abs(A[i][i]) < 1e-12:
            return None
        for r in range(n):
            if r != i:
                f = A[r][i] / A[i][i]
                A[r] = [A[r][c] - f * A[i][c] for c in range(n)]; b[r] -= f * b[i]
    return {c: b[i] / A[i][i] for i, c in enumerate(cols)}


def predict(r, k):
    return round(r['measured'] + k.get('1', 0) + sum(k.get(t, 0) * r[t] for t in ('busy', 'spread')))


def stats(d):
    if not d:
        return 'no matched spots'
    return ('n=%3d  median %+5.2f  mean %+5.2f dB  sd %4.2f  within ±3 dB %3.0f %%  worst %+.1f'
            % (len(d), statistics.median(d), statistics.mean(d), statistics.pstdev(d) if len(d) > 1 else 0,
               100.0 * sum(abs(x) <= 3 for x in d) / len(d), max(d, key=abs)))


def main_fit(a):
    ref = read_ref(a.ref, set(a.exclude))
    off = dict(zip(a.cal, a.offset or [0.0] * len(a.cal)))
    rows = [r for f in a.cal for r in read_cal(f)]
    for r in rows:
        hit = ref.get((r['slot'], call_of(r['msg'])))
        r['ref'], r['nref'] = (hit if hit else (None, 0))
        if r['ref'] is not None:
            r['ref'] += off[r['file']]   # what THIS station reports above the nearby median (history), if given
    rows = [r for r in rows if r['ref'] is not None and r['nref'] >= a.min_reporters]
    if a.hold_odd_slots:
        fit_rows = [r for r in rows if (r['slot'] // 120) % 2 == 0]
        hold = {'odd slots': [r for r in rows if (r['slot'] // 120) % 2 == 1]}
    else:
        fit_rows = [r for r in rows if r['file'] not in a.hold]
        hold = {f: [r for r in rows if r['file'] == f] for f in a.hold}
    terms = [t for t in a.terms.split(',') if t]
    k = ({'1': 0.0} if a.no_fit else solve(fit_rows, terms)) if len(fit_rows) >= 15 else None
    if not k:
        sys.exit('only %d matched spots to fit on' % len(fit_rows))
    print('fitted on %d spots (≥ %d reporters each): ' % (len(fit_rows), a.min_reporters)
          + '  '.join('%s %+.3f' % (c, v) for c, v in k.items()))
    zero = {}
    today = {}
    for f in a.today:
        today.update({(f2, key): v for f2 in [f] for key, v in read_today(f).items()})
    groups = [('fit set', fit_rows)] + list(hold.items())
    by_file = {}
    for r in rows:
        by_file.setdefault(r['file'], []).append(r)
    groups += [('file ' + f.split('/')[-1], v) for f, v in sorted(by_file.items())]
    for name, rs in groups:
        print('%s' % name)
        print('   fitted     ' + stats([predict(r, k) - r['ref'] for r in rs]))
        print('   definition ' + stats([round(r['measured']) - r['ref'] for r in rs]))
        if today:
            d = []
            for r in rs:
                for (f, key), v in today.items():
                    if key == (hhmm(r['slot']), call_of(r['msg'])) and f.split('/')[-1].split('.')[0] == r['file'].split('/')[-1].split('.')[0]:
                        d.append(v - r['ref'])
            print('   today      ' + stats(d))
    print('\nconstexpr double kCal0      = %.2f;\nconstexpr double kCalBusy   = %.2f;\nconstexpr double kCalSpread = %.2f;'
          % (k.get('1', 0), k.get('busy', 0), k.get('spread', 0)))


if __name__ == '__main__':
    ap = argparse.ArgumentParser()
    sub = ap.add_subparsers(dest='cmd', required=True)
    f = sub.add_parser('fetch')
    f.add_argument('--from', dest='frm', required=True)
    f.add_argument('--to', required=True)
    f.add_argument('--band', type=int, required=True, help='wspr.live band (MHz, integer): 7, 14 …')
    f.add_argument('--at', nargs=2, type=float, required=True, metavar=('LAT', 'LON'))
    f.add_argument('--km', type=float, default=300)
    g = sub.add_parser('fit')
    g.add_argument('--cal', nargs='+', required=True)
    g.add_argument('--ref', nargs='+', required=True)
    g.add_argument('--hold', nargs='*', default=[])
    g.add_argument('--hold-odd-slots', action='store_true')
    g.add_argument('--terms', default='busy,spread')
    g.add_argument('--today', nargs='*', default=[], help='D-line output of another build over the same recordings, named like the .cal')
    g.add_argument('--exclude', nargs='*', default=[], help='reporters to leave out of the median (e.g. our own)')
    g.add_argument('--min-reporters', type=int, default=3)
    g.add_argument('--offset', nargs='*', type=float, help='per --cal file: this receiver\'s usual report minus the nearby median '
                   '(fit-cal.py history), so the reference is "what a WSPRnet reporter on THIS antenna would say"')
    g.add_argument('--no-fit', action='store_true', help='report the constants as they are (0), fit nothing')
    h = sub.add_parser('history', help='a reporter\'s usual offset from the nearby median, per band, in a daily time window')
    h.add_argument('--reporter', required=True)
    h.add_argument('--since', required=True)
    h.add_argument('--minutes', nargs=2, type=int, required=True, metavar=('FROM', 'TO'), help='minutes after midnight UTC')
    h.add_argument('--at', nargs=2, type=float, required=True, metavar=('LAT', 'LON'))
    h.add_argument('--km', type=float, default=300)
    a = ap.parse_args()
    {'fetch': fetch, 'fit': main_fit, 'history': history}[a.cmd](a)
