#!/usr/bin/env python3
"""cw-adif-replay.py — the evidence behind decoders/cw_callbook.h's numbers (b100, 2026-11-29), replayed from PSK Reporter
ADIF exports: REFERENCE.adif (a receiver taken as truth — the owner's RX888 + UberSDR) and OURS.adif (a VibeServer).

  1. the 2 / 3 / 4 tiers the Pi's CW calls would get (known = OUR CRC-mode calls; common = >= 3 calls share the pattern
     in the shipped table + ours), split into calls the reference also heard and calls it never heard;
  2. the busted rule replayed ONLINE over OUR CW reports (only the past known, report counts standing in for copies) at
     several frequency/time windows: never-heard calls lost entirely vs reference-heard calls lost.

usage: nice python3 -I scripts/cw-adif-replay.py REFERENCE.adif OURS.adif android/app/src/main/cpp/decoders/cw_patterns_builtin.h
"""
import collections, datetime, re, sys

def load(p):
    recs = []; t = open(p, errors='replace').read(); t = t[t.lower().index('<eoh>') + 5:]
    for r in re.split(r'<eor>', t, flags=re.I):
        f = {}
        for m in re.finditer(r'<(\w+):(\d+)(?::\w)?>', r):
            f[m.group(1).upper()] = r[m.end():m.end() + int(m.group(2))]
        if 'CALL' in f and 'FREQ' in f: recs.append(f)
    return recs
def ts(f):
    d = f['QSO_DATE']; t = f['TIME_ON']
    return datetime.datetime(int(d[:4]), int(d[4:6]), int(d[6:]), int(t[:2]), int(t[2:4]), int(t[4:6])).timestamp()
A = load(sys.argv[1]); B = load(sys.argv[2])
tab={}
for m in re.finditer(r'\{"([^"]+)",(\d+)\}', open(sys.argv[3]).read()): tab[m.group(1)]=int(m.group(2))
KB={'CW','RTTY','PSK','JTTY'}
def core(c): return max(c.split('/'),key=len)
def pat(c): c=core(c); return c[:3]+''.join('#' if ch.isdigit() else '@' for ch in c[3:])
known={f['CALL'] for f in B if f.get('MODE') not in KB}
live=collections.Counter(pat(c) for c in known)
rx_any={f['CALL'] for f in A}
cw=collections.Counter(f['CALL'] for f in B if f.get('MODE')=='CW')
def tier(c):
    if c in known or core(c) in known: return 2
    return 3 if tab.get(pat(c),0)+live[pat(c)]>=3 else 4
for name,S in (('RX888-heard',[c for c in cw if c in rx_any]),('never heard',[c for c in cw if c not in rx_any])):
    t=collections.Counter(tier(c) for c in S); n=len(S)
    print(f'{name:12} {n:5} calls: need 2: {t[2]} ({100*t[2]/n:.1f} %), 3: {t[3]} ({100*t[3]/n:.1f} %), 4: {t[4]} ({100*t[4]/n:.1f} %)')

KB={'CW','RTTY','PSK','JTTY'}
rx_any={f['CALL'] for f in A}
crc={f['CALL'] for f in B if f.get('MODE') not in KB}   # the Pi's own CRC-checked calls only (what the server would know)
def ed1(a,b):
    if abs(len(a)-len(b))>1 or a==b: return False
    if len(a)==len(b): return sum(x!=y for x,y in zip(a,b))==1
    if len(a)>len(b): a,b=b,a
    return any(b[:i]+b[i+1:]==a for i in range(len(b)))
cw=sorted(((ts(f),float(f['FREQ'])*1e6,f['CALL']) for f in B if f.get('MODE')=='CW'))
allc=collections.Counter(c for _,_,c in cw)
real={c for c in allc if c in rx_any}; fake={c for c in allc if c not in rx_any}
print(f'Pi CW: {len(cw)} reports, {len(allc)} calls ({len(real)} RX888-heard, {len(fake)} never heard)')
for HZ in (100,150,200,300):
  for SEC in (600,900,1800):
    seen=collections.Counter(); recent=collections.deque(); dropped=set(); droppedRep=[0,0]; kept=set()
    for t,hz,c in cw:
        while recent and t-recent[0][0]>SEC: recent.popleft()
        bust=False
        if c not in crc:
            for t2,hz2,c2 in recent:
                if c2!=c and abs(hz2-hz)<=HZ and ed1(c,c2) and (seen[c2]>seen[c]+0 or (c2 in crc)):
                    bust=True; break
        if bust:
            droppedRep[c in real]+=1; continue   # a busted report is not validated: it never becomes Y
        seen[c]+=1; kept.add(c); recent.append((t,hz,c))
    lostR=len(real-kept); lostF=len(fake-kept)
    print(f'±{HZ:3} Hz, {SEC//60:2} min: calls lost entirely: never-heard {lostF}/{len(fake)} ({100*lostF/len(fake):.0f} %), RX888-heard {lostR}/{len(real)} ({100*lostR/len(real):.1f} %); reports dropped never-heard {droppedRep[0]}, heard {droppedRep[1]}')
