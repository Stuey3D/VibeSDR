# real audio primes the book for 5 min, then 5 min that can hold no message: noise, or the band played BACKWARDS; counts what is "decoded" there
import numpy as np,sys,subprocess,collections
R=12000; opts=sys.argv[2:]; kind=sys.argv[1]
rng=np.random.default_rng(5); P=[]
for g in('n40-12200026','n80-12200026'):
    x=np.fromfile(g+'.f32',np.float32); a,b=open(g+'.t0').read().split(); t0=float(a)-int(b)/8/48000
    k=int((np.ceil(t0/15)*15-t0)*R); x=x[k:]; n=len(x)//(15*R); S=20*15*R; out=[]; fake=[]
    for i in range(0,n-20,20):
        seg=x[i*15*R:i*15*R+S]; out.append(seg)
        out.append((rng.standard_normal(S)*np.median(np.abs(seg))/0.67).astype(np.float32) if kind=='noise' else seg[::-1])
    f=f'fa-{kind}-{g[:3]}.f32'; np.concatenate(out).astype(np.float32).tofile(f)
    P.append((g,subprocess.Popen(['/Users/stuey3d/vibesdr-ml/ft8/bin3/ft8nn','decode',f,'1800000000','--profile','live']+opts,stdout=subprocess.PIPE,stderr=subprocess.DEVNULL,text=True)))
for g,p in P:
    real=fk=0; ex=[]; slots=set()
    for l in p.communicate()[0].split('\n'):
        q=l.split(None,6)
        if len(q)==7 and q[0]=='D':
            s=int(round(float(q[1])-1800000000))//15
            if (s//20)%2: fk+=1; ex.append((s%20,q[3],q[4],q[6]))
            else: real+=1
    print(kind,' '.join(opts)[-40:],g[:3],'real part',real,'| FALSE',fk,ex[:8])
