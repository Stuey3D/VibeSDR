# Stereo → 5.1 (FL FR FC LFE BL BR), Pro Logic II-style in the frequency domain:
#  centre   = what L and R share in level AND phase (Avendano similarity), taken out of L/R so it is not doubled
#  surround = the decorrelated (ambient) part, 12 ms later, low-passed 7 kHz, L/R kept apart (PL II "music")
#  LFE      = (L+R) below ~120 Hz (the renderer's sub feed; the mains keep their bass too, as a bass-managed system would)
import numpy as np
def rd(f):
    b=open(f,'rb').read(); i=b.find(b'data'); n=int.from_bytes(b[i+4:i+8],'little')
    return np.frombuffer(b[i+8:i+8+n],np.int16).reshape(-1,2).astype(np.float64)/32768
sr=48000; x=rd('A-plain.wav'); L,R=x[:,0],x[:,1]
N=2048; H=512; win=np.sqrt(np.hanning(N+1)[:-1])
def stft(s):
    p=np.concatenate([np.zeros(N),s,np.zeros(N)]); fr=1+(len(p)-N)//H
    return np.stack([np.fft.rfft(win*p[k*H:k*H+N]) for k in range(fr)])
def istft(S,n):
    out=np.zeros((S.shape[0]-1)*H+N); 
    for k in range(S.shape[0]): out[k*H:k*H+N]+=win*np.fft.irfft(S[k],N)
    return out[N:N+n]
SL,SR=stft(L),stft(R)
# smoothed cross/auto spectra (time ~70 ms)
a=0.8
def sm(X):
    Y=np.empty_like(X); z=X[0]
    for k in range(len(X)): z=a*z+(1-a)*X[k]; Y[k]=z
    return Y
PLL=sm(np.abs(SL)**2); PRR=sm(np.abs(SR)**2); PLR=sm(SL*np.conj(SR))
coh=np.abs(PLR)/np.sqrt(PLL*PRR+1e-20)                    # 1 = one source (panned), 0 = diffuse
sim=2*np.abs(PLR)/(PLL+PRR+1e-20)                          # 1 = equal in both (centre)
gc=np.clip((sim-0.3)/0.7,0,1)**1.5 * coh                   # centre steering
amb=np.clip(1-coh,0,1)**0.7                                # ambience share
gc=gc*0.8   # D2: centre steering a little lighter
C=gc*0.5*(SL+SR)
SLm=SL-C*1.0; SRm=SR-C*1.0                                 # mains without the centre
f=np.fft.rfftfreq(N,1/sr); lp7=1/(1+(f/7000)**4)
SLs=amb*SL*lp7; SRs=amb*SR*lp7
# ★★★ 12-22 out-of-phase sound → BOTH surrounds, in phase (Pro Logic's rule; Enter Sandman's prayer cancelled in the fronts):
#   the negatively correlated share of S = (L−R)/2 leaves the mains and goes to each surround with the same sign
ng=np.clip(-PLR.real/np.sqrt(PLL*PRR+1e-20),0,1); Sx=ng*0.5*(SL-SR)
SLm=SLm-Sx; SRm=SRm+Sx; SLs=SLs+Sx; SRs=SRs+Sx
n=len(L)
FL=istft(SLm,n); FR=istft(SRm,n); FC=istft(C,n)*np.sqrt(2)
BL=istft(SLs,n); BR=istft(SRs,n)
d=int(0.012*sr); BL=np.concatenate([np.zeros(d),BL[:-d]])*0.7; BR=np.concatenate([np.zeros(d),BR[:-d]])*0.7
# LFE: 4th-order-ish low-pass at 120 Hz (two cascaded 2-pole), from L+R
def lp1(s,fc):
    k=np.exp(-2*np.pi*fc/sr); y=np.empty_like(s); z=0.0
    for i in range(len(s)): z=(1-k)*s[i]+k*z; y[i]=z
    return y
lpm=1/np.sqrt(1+(f/120)**8)                     # D2: zero-phase 120 Hz low-pass (8th-order magnitude), from the STFT
shelf=1+(10**(4/20)-1)/(1+(f/90)**2)             # D2: +4 dB low shelf (~90 Hz) on mains + centre — Apple's tilt
SLm*=shelf; SRm*=shelf; C*=shelf
FL=istft(SLm,n); FR=istft(SRm,n); FC=istft(C,n)*np.sqrt(2)
lfe=istft(0.5*(SL+SR)*lpm,n)*10**(-16/20)          # D2: +3 dB
hp=lambda fc: (f/fc)**2/(1+(f/fc)**2)
def dl(x,ms): d=int(ms*sr/1000); return np.concatenate([np.zeros(d),x[:-d]])
TFL=dl(istft((amb**0.5)*SL*hp(1000),n),8)*1.0; TFR=dl(istft((amb**0.5)*SR*hp(1000),n),8)*1.0
TRL=dl(istft((amb**0.5)*SL*hp(1000),n),17)*0.8; TRR=dl(istft((amb**0.5)*SR*hp(1000),n),17)*0.8
RL=dl(BL,9)*0.8; RR=dl(BR,9)*0.8
BL=BL*0.8; BR=BR*0.8
ch=np.stack([FL,FR,FC,lfe,BL,BR,RL,RR,TFL,TFR,TRL,TRR],1)
ch.astype('<f4').tofile('h714.f32'); print('12ch', ch.shape)
raise SystemExit
pk=np.abs(ch).max(); print('PK',pk, 'scale',min(1,0.95/pk)); ch*=min(1,0.95/pk)
dd=(ch*32767).astype('<i2').tobytes()
# WAVE_FORMAT_EXTENSIBLE, 6 ch, mask FL|FR|FC|LFE|BL|BR = 0x3F
fmt=(0xFFFE).to_bytes(2,'little')+(6).to_bytes(2,'little')+sr.to_bytes(4,'little')+(sr*12).to_bytes(4,'little')+(12).to_bytes(2,'little')+(16).to_bytes(2,'little')+(22).to_bytes(2,'little')+(16).to_bytes(2,'little')+(0x3F).to_bytes(4,'little')+bytes.fromhex('0100000000001000800000aa00389b71')
h=b'RIFF'+(4+8+len(fmt)+8+len(dd)).to_bytes(4,'little')+b'WAVE'+b'fmt '+len(fmt).to_bytes(4,'little')+fmt+b'data'+len(dd).to_bytes(4,'little')
open('D3b.wav','wb').write(h+dd)
for nm,s in zip(['FL','FR','FC','LFE','BL','BR'],ch.T): print(nm,'%.1f dB'%(20*np.log10(np.sqrt((s**2).mean())+1e-9)))
