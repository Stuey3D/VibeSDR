# real audio primes the book for 5 min, then 5 min that can hold no message: noise, or the band played BACKWARDS; counts what is "decoded" there
import numpy as np,sys,subprocess,collections
R=12000; opts=sys.argv[2:]; kind=sys.argv[1]   # noise | back; with N: every N slots instead of 20 (N = 2: what is empty always follows what is real, for 'combine')
import os; N=int(os.environ.get('EVERY','20')); BIN=os.environ.get('BIN','bin3')
GR=os.environ.get('GROUPS_','n40-12200026 n80-12200026').split()
rng=np.random.default_rng(5); P=[]
for g in GR:
    x=np.fromfile(g+'.f32',np.float32); a,b=open(g+'.t0').read().split(); t0=float(a)-int(b)/8/48000
    k=int((np.ceil(t0/15)*15-t0)*R); x=x[k:]; n=len(x)//(15*R); S=N*15*R; out=[]; fake=[]
    for i in range(0,n-N,N):
        seg=x[i*15*R:i*15*R+S]; out.append(seg)
        out.append((rng.standard_normal(S)*np.median(np.abs(seg))/0.67).astype(np.float32) if kind=='noise' else seg[::-1])
    f=f'fa-{kind}-{N}-{BIN}-{g[:3]}-{os.getpid()}.f32'; np.concatenate(out).astype(np.float32).tofile(f)
    P.append((g,f,subprocess.Popen(['/Users/stuey3d/vibesdr-ml/ft8/'+BIN+'/ft8nn','decode',f,'1800000000','--profile','live']+opts,stdout=subprocess.PIPE,stderr=subprocess.DEVNULL,text=True)))
for g,f,p in P:
    real=fk=0; ex=[]; slots=set()
    for l in p.communicate()[0].split('\n'):
        q=l.split(None,6)
        if len(q)==7 and q[0]=='D':
            s=int(round(float(q[1])-1800000000))//15
            if (s//N)%2: fk+=1; ex.append((s%N,q[3],q[4],q[6]))
            else: real+=1
    print(kind,'every',N,' '.join(opts)[-40:],g[:3],'real part',real,'| FALSE',fk,ex[:8])
    os.remove(f)
