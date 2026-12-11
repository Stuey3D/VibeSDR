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
                        reg=d.get('reg', '').lstrip('.'), label=d.get('label', ''), msgno=d.get('msgno', ''), t=d['t']))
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
    ap.add_argument('--show', type=int, default=10)
    o = ap.parse_args()
    a = ours(o.ours); na = o.names.split(',')
    other = dh(o.dh) if o.dh else ours(o.vs)
    nb = 'dumphfdl' if o.dh else na[1]
    A = summary(na[0], a); B = summary(nb, other)
    ca, cb = collections.Counter(map(key, a)), collections.Counter(map(key, other))
    onlyA, onlyB = ca - cb, cb - ca
    print(f'LPDUs only {na[0]}: {sum(onlyA.values())}, only {nb}: {sum(onlyB.values())}, both: {sum((ca & cb).values())}')
    print(f'aircraft only {na[0]}: {len(A - B)} {sorted(A - B)[:o.show]}')
    print(f'aircraft only {nb}: {len(B - A)} {sorted(B - A)[:o.show]}')
    for k, n in list(onlyB.items())[:o.show]: print('   only', nb, n, k)


if __name__ == '__main__':
    main()
