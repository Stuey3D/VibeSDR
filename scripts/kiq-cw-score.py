#!/usr/bin/env python3
# kiq-cw-score.py — ★★ V12 11-30 score kiq-cw-replay runs (kiq-old.csv / kiq-new.csv / kiq-scp.csv in the current folder) against
# the UberSDR cluster (ref-cl.csv: /v1/spots?modes=CW&bands=20&from=<unix>&to=<unix>&format=csv&limit=20000) and M9PSY's own
# history (ref-m9.csv: /api/cwskimmer/spots/csv?date=…&from_ts=…&to_ts=…) for the recording's window. Correct = a reference
# heard the same call; bust = one edit from a reference call within 1 kHz (or cluster-flagged); coverage = M9PSY's calls found.
import csv, sys, collections
def lev1(a,b):
    if a==b: return False
    if abs(len(a)-len(b))>1: return False
    if len(a)==len(b): return sum(x!=y for x,y in zip(a,b))==1
    s,l=(a,b) if len(a)<len(b) else (b,a)
    return any(l[:i]+l[i+1:]==s for i in range(len(l)))
cl=[r for r in csv.DictReader(open('ref-cl.csv')) if r.get('band')=='20' and 14000<=float(r['khz'])<=14090]
clgood={}
for r in cl:
    if r['bust']: continue
    clgood.setdefault(r['call'].upper(),[]).append(float(r['khz']))
clbust=set(r['call'].upper() for r in cl if r['bust'])
m9=[r for r in csv.DictReader(open('ref-m9.csv')) if r['band']=='20m' and 14000000<=float(r['frequency'])<=14090000]
m9calls=set(r['callsign'].upper() for r in m9)
print(f"reference: cluster {len(cl)} 20 m CW spots, {len(clgood)} good calls ({len(set(r['skimmer'] for r in cl))} skimmers); M9PSY {len(m9)} spots, {len(m9calls)} calls")
for run in ('old','new','scp'):
    ours=list(csv.DictReader(open(f'kiq-{run}.csv')))
    calls={}
    for r in ours: calls.setdefault(r['call'].upper(), float(r['khz']))
    ok=bust=un=0; busts=[]; unl=[]
    for c,khz in calls.items():
        if c in clgood or c in m9calls: ok+=1; continue
        near=[g for g,f in clgood.items() if lev1(c,g) and min(abs(x-khz) for x in f)<=1.0]
        if near or c in clbust: bust+=1; busts.append(f"{c}~{near[0] if near else '(cluster-flagged)'}")
        else: un+=1; unl.append(c)
    cov=len(m9calls & set(calls))
    print(f"{run:>4}: {len(calls)} calls — correct {ok} ({100*ok/len(calls):.1f} %), busts {bust} ({100*bust/len(calls):.1f} %), untraced {un}; "
          f"found {cov} of M9PSY's {len(m9calls)} ({100*cov/len(m9calls):.0f} %)")
    if busts: print("      busts:", ', '.join(busts[:15]))
    if unl: print("      untraced:", ', '.join(unl[:15]))
