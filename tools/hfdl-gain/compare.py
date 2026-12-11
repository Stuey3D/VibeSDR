#!/usr/bin/env python3
"""compare.py — hfdl-gain (12-11): our decoder's messages (hfdlbench JSONL) against dumphfdl's (JSON) and/or another run
of ours, on the same IQ. CRC-good LPDUs, unique aircraft, what each found that the other did not.

  compare.py ours.jsonl [--dh dumphfdl.json] [--vs other-ours.jsonl] [--names A,B]

An LPDU is matched on (kHz, direction, source id, destination id, LPDU type, ICAO, flight, ACARS reg/label/msg no.) —
times are not compared (dumphfdl stamps file input with the wall clock). An AIRCRAFT is an ICAO address, a flight id or
a registration — whichever the message carries — merged per (ground station, aircraft id) so one airframe that logs on
(ICAO) then sends data (flight) is counted once.
"""
import argparse, collections, json


def ours(path):
    out = []
    for l in open(path):
        if '"m":1' not in l: continue
        d = json.loads(l)
        out.append(dict(khz=int(d['khz']), down=d['down'], src=d['src'], dst=d['dst'], type=d['type'],
                        icao=d['icao'] if d['icao'] != '000000' else '', flight=d.get('flight', '').strip('\x00 '),
                        reg=d.get('reg', '').lstrip('.'), label=d.get('label', '').replace('\x7f', 'd'),   # libacars shows _DEL as _d
                         msgno=d.get('msgno', ''), t=d['t']))
    return out


def dh(path):
    out = []
    for l in open(path):
        try: h = json.loads(l)['hfdl']
        except Exception: continue
        p = h.get('lpdu')
        if not p or p.get('err'): continue
        down = 1 if p['src']['type'] == 'Aircraft' else 0
        hn = p.get('hfnpdu') or {}
        ac = hn.get('acars') or {}
        icao = (p.get('ac_info') or {}).get('icao', '')
        out.append(dict(khz=h['freq'] // 1000, down=down, src=p['src']['id'], dst=p['dst']['id'], type=p['type']['id'], icao=icao.upper(),
                        flight=(hn.get('flight_id') or ac.get('flight') or '').strip('\x00 '), reg=ac.get('reg', '').lstrip('.'),
                        label=ac.get('label', ''), msgno=ac.get('msg_num', '') + ac.get('msg_num_seq', '') if ac else '', t=h['t']['sec']))
    return out


def key(m):
    return (m['khz'], m['down'], m['src'], m['dst'], m['type'], m['icao'], m['flight'], m['reg'], m['label'])


def aircraft(ms):
    """unique aircraft: identities merged per (ground station, aircraft id) link."""
    link = collections.defaultdict(set)
    for m in ms:
        if not m['down']: continue
        gs, ac = m['dst'], m['src']
        ids = {x for x in (m['icao'] and 'I:' + m['icao'], m['flight'] and 'F:' + m['flight'], m['reg'] and 'R:' + m['reg']) if x}
        if ac == 255: ids and link[('logon', frozenset(ids))].update(ids)   # logon: no id given yet
        else: link[(gs, ac)].update(ids)
    # union-find over identity strings so the same airframe on two links/frequencies is one
    parent = {}
    def find(x):
        while parent.setdefault(x, x) != x: x = parent[x]
        return x
    for ids in link.values():
        ids = list(ids)
        for a in ids[1:]: parent[find(a)] = find(ids[0])
        if ids: find(ids[0])
    named = {find(x) for x in parent}
    anon = sum(1 for k, v in link.items() if not v)
    return named, anon


def summary(name, ms):
    named, anon = aircraft(ms)
    print(f'{name:>10}: {len(ms)} CRC-good LPDUs ({sum(m["down"] for m in ms)} downlink), {len(named)} named aircraft (+{anon} links with no id)')
    return named


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('ours'); ap.add_argument('--dh'); ap.add_argument('--vs'); ap.add_argument('--names', default='ours,other')
    ap.add_argument('--show', type=int, default=10); ap.add_argument('--timed', action='store_true')
    o = ap.parse_args()
    a = ours(o.ours); na = o.names.split(',')
    other = dh(o.dh) if o.dh else ours(o.vs)
    nb = 'dumphfdl' if o.dh else na[1]
    A = summary(na[0], a); B = summary(nb, other)
    ca, cb = collections.Counter(map(key, a)), collections.Counter(map(key, other))
    onlyA, onlyB = ca - cb, cb - ca
    if o.timed:   # ★ same key AND within 3 s (both stamped with the sample time: our hfdlbench, the patched dumphfdl)
        used = set(); ma = set()
        for j, m in enumerate(other):
            for i, x in enumerate(a):
                if i not in used and key(x) == key(m) and abs(x['t'] - m['t']) < 3: used.add(i); ma.add(j); break
        onlyA = collections.Counter(key(x) for i, x in enumerate(a) if i not in used)
        onlyB = collections.Counter(key(m) for j, m in enumerate(other) if j not in ma)
        o._onlyB_list = [m for j, m in enumerate(other) if j not in ma]
    print(f'LPDUs only {na[0]}: {sum(onlyA.values())}, only {nb}: {sum(onlyB.values())}, both: {len(a) - sum(onlyA.values())}')
    print(f'aircraft only {na[0]}: {len(A - B)} {sorted(A - B)[:o.show]}')
    print(f'aircraft only {nb}: {len(B - A)} {sorted(B - A)[:o.show]}')
    for k, n in list(onlyB.items())[:o.show]: print('   only', nb, n, k)
    if o.dh: why(o.ours, getattr(o, '_onlyB_list', other), onlyB)


def why(ours_path, dhm, onlyB):
    """each LPDU only dumphfdl decoded: what our decoder did with that burst (by time, same frequency, ±2.5 s)."""
    recs = [json.loads(l) for l in open(ours_path) if '"b":1' in l or '"a":1' in l]
    left = collections.Counter(onlyB); cls = collections.Counter()
    for m in dhm:
        k = key(m)
        if left[k] <= 0: continue
        left[k] -= 1
        near = [r for r in recs if int(r['khz']) == m['khz'] and abs(r['t'] - m['t']) < 2.5]
        if not near: cls['no detection'] += 1; continue
        r = min(near, key=lambda r: abs(r['t'] - m['t']))
        if 'a' in r: cls[{1: 'preamble: A coherence low', 2: 'preamble: carrier off', 3: 'preamble: M1 unclear', 4: 'preamble: rescue gated'}[r['why']]] += 1
        elif r['kind'] == 1 or (r['kind'] == 3 and r['lok'] == r['lall']): cls['decoded, LPDU differs'] += 1
        else: cls[f'synced, failed CRC (kind {r["kind"]})'] += 1
    print('why ours missed them:', dict(cls))


if __name__ == '__main__':
    main()
