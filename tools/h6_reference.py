# H6 — VibeSDR headphone spatial sound, real-time reference (12-22). Input in8.f32 = the untuned 5.1.2 upmix (VibeUpmix51 top2), 48 kHz.
# VibeH6 (ios/VibeSDR/VibePowerModule.swift) matches this to -78 dB on the Fleetwood Mac test (offset = the upmix latency, 2048).

import numpy as np, subprocess
from scipy.signal import butter, sosfilt, sosfiltfilt, lfilter, bilinear
sr=48000; a=0.0875; c=343.0
x=np.fromfile('in8.f32',np.float32).reshape(-1,8).astype(np.float64)
M=np.array([[1,0],[0,1],[.70710678,.70710678],[0,0],[.70710678,0],[0,.70710678],[.70710678,0],[0,.70710678]])
v0=(x@M)*0.794328
def shadow(th):
    w0=c/a; al=1+np.cos(th); return bilinear([al/(2*w0),1],[1/(2*w0),1],sr)
def delay(s,d):
    n=int(round(d*sr)); return np.concatenate([np.zeros(n),s[:len(s)-n]]) if n>0 else s
back=butter(1,7000,'lp',fs=sr,output='sos')
def place(az,s):   # ear level
    th=np.radians(az); out=[]
    for ear in (-1,1):
        d=abs(ear*90-az); d=d if d<=180 else 360-d
        b,aa=shadow(np.radians(d)); y=lfilter(b,aa,s)
        if (ear<0 and az>0) or (ear>0 and az<0): y=delay(y,a/c*(abs(np.sin(th))+abs(th if abs(th)<np.pi/2 else np.pi-abs(th))))
        out.append(y)
    o=np.stack(out,1)
    return sosfilt(back,o,axis=0)*1.1 if abs(az)>90 else o
def place3d(az,el,s):
    A,E=np.radians(az),np.radians(el); lat=np.cos(E)*np.sin(A); out=[]
    for ear in (-1,1):
        b,aa=shadow(np.arccos(np.clip(ear*lat,-1,1))); y=lfilter(b,aa,s)
        if ear*lat<0: y=delay(y,a/c*(np.arcsin(abs(lat))+abs(lat)))
        out.append(y)
    return np.stack(out,1)
hp150=butter(2,150,'hp',fs=sr,output='sos'); lp150=butter(2,150,'lp',fs=sr,output='sos')
hi=sosfilt(hp150,x,axis=0); bassV1=sosfilt(lp150,x.sum(1))
virt=np.zeros((len(x),2))
for ch,az in [(0,-60),(1,60),(2,0),(4,-130),(5,130)]: virt+=place(az,hi[:,ch])
for ch,az in [(6,-55),(7,55)]: virt+=place3d(az,75,hi[:,ch]*1.412538)
v=(virt+bassV1[:,None])*0.646559
b2=butter(2,80,'lp',fs=sr,output='sos'); h2=butter(2,80,'hp',fs=sr,output='sos'); b200=butter(2,200,'lp',fs=sr,output='sos')
LR=lambda sos,s: sosfilt(sos,sosfilt(sos,s,axis=0),axis=0)        # LR4 = Butterworth² (causal)
top=LR(h2,v); s0=LR(b2,v0); sub=np.repeat(((s0[:,0]+s0[:,1])/2)[:,None],2,1)*1.995262*10**(0.6/20)
band=LR(b200,v0)-s0
# zero-phase metrics (as used on the files)
zl=lambda s: sosfiltfilt(b2,s,axis=0); zb=lambda s: sosfiltfilt(b200,s,axis=0)-zl(s)
db=lambda q:10*np.log10((q**2).mean())
side=lambda y:(lambda t:db((t[:,0]-t[:,1])/2)-db((t[:,0]+t[:,1])/2))(y-zl(y))
def lufs(y):
    y.astype(np.float32).tofile('t.f32')
    return float(subprocess.run(['ffmpeg','-hide_banner','-nostats','-f','f32le','-ar','48000','-ac','2','-i','t.f32','-af','ebur128','-f','null','-'],capture_output=True,text=True).stderr.split('I:')[-1].split('LUFS')[0])
H=np.frombuffer(subprocess.run(['ffmpeg','-v','error','-i','/Users/stuey3d/Desktop/surround-for-discord/FleetwoodMac-B-W60-H6-5.1.2-heights-overhead-no-cue.mp3','-f','f32le','-ac','2','-'],capture_output=True).stdout,np.float32).reshape(-1,2).astype(float)
print(f"H6 file      sub {db(zl(H)):6.1f} 80-200 {db(zb(H)):6.1f} width {side(H):5.1f} LUFS {lufs(H)}")
tb=db(zb(H)); lo,hi_=0.0,4.0
for _ in range(25):
    gb=(lo+hi_)/2; y=top+sub+gb*band
    if db(zb(y))<tb: lo=gb
    else: hi_=gb
y=top+sub+gb*band
print(f"causal (gb={gb:.3f}) sub {db(zl(y)):6.1f} 80-200 {db(zb(y)):6.1f} width {side(y):5.1f} LUFS {lufs(y)} peak {np.abs(y).max():.2f}")
y.astype(np.float32).tofile('h6causal.f32')
