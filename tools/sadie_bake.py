# sadie_bake.py — ★★★ 12-23 the SPATIAL SOUND headphone filters (VibeSadie in ios/VibeSDR/VibePowerModule.swift), "DOLBY-14".
#   Stuart's pick, every step loudness- or mids-matched: Dolby 5.1.2 speaker positions — fronts ±30°, centre 0°, surrounds
#   ±110° (+3 dB), heights forward and wider than the fronts ±45° / 55° up (+3 dB), as Dolby's 5.1.2 figure — in a SMALL
#   room of 7 first reflections (≤ 19 ms, scale 1.0; the medium room's late ones echoed on rain). The upmix is VibeUpmix51(flat: true): Pro Logic rear
#   rule, centre steering with the bass held in the centre, no V curve. The bass is NOT in these filters: VibeSadie takes
#   the room side above 100 Hz (+2 dB at 160 Hz) and adds a dry centred sub from the input (+10 dB shelf, roll-off < 30 Hz),
#   then mids at the input's level + 2 dB (fixed gain +1.8 dB). No limiter. Tone EQ (minimum phase) and level frozen over four songs.
#   Needs: the SADIE II D1 (KU100) HRIRs, D1_48K_24bit_256tap_FIR_SOFA.sofa — https://zenodo.org/records/12092466
#   (Copyright 2018, University of York, Apache-2.0); h5py, scipy; the songs' stereo .wav and their flat 5.1.2 upmixes
#   (VibeUpmix51(height:false, top2:true, flat:true), latency removed) as raw f32 ×8.
#   usage: python3 sadie_bake.py <centre dB> <centre elev°> <heights dB> <tag> <fronts°> <surrounds°> <heights az°> <heights elev°> <surrounds dB>
#   shipped: 0 0 3 dolby4s 30 110 45 55 3 → sadie_<tag>.npy [8][2][4096] f32; base64 it into `extension VibeSadie`.
#   Checked: the app's VibeSadie on Enter Sandman matches this chain's render to −134.7 dB.
import h5py, numpy as np, subprocess, sys
CG=float(sys.argv[1]); CEL=float(sys.argv[2]); HG=float(sys.argv[3]); TAG=sys.argv[4]; FR=float(sys.argv[5]); RR=float(sys.argv[6]); HAZ=float(sys.argv[7]); HEL=float(sys.argv[8]); SG=10**(float(sys.argv[9])/20)
from scipy.signal import fftconvolve, welch, firwin2, butter, sosfilt, minimum_phase, freqz
sr=48000
f=h5py.File('sadie/dl/D1_HRIR_SOFA/D1_48K_24bit_256tap_FIR_SOFA.sofa','r'); IR=f['Data.IR'][:]; P=f['SourcePosition'][:]
def hrir(az,el):
    a=np.radians((-az)%360); e=np.radians(el); A=np.radians(P[:,0]); E=np.radians(P[:,1])
    i=int(np.argmax(np.sin(E)*np.sin(e)+np.cos(E)*np.cos(e)*np.cos(A-a))); return IR[i,0].astype(float), IR[i,1].astype(float)
SCALE,BOOST=1.0,0.0
LAYX=[(0,-FR,0,1.0),(1,FR,0,1.0),(2,0,CEL,10**(CG/20)),(4,-RR,0,SG),(5,RR,0,SG),(6,-HAZ,HEL,10**(HG/20)),(7,HAZ,HEL,10**(HG/20))]
FIRST=[(3.1,-14,0,-40),(4.7,-16,0,50),(6.3,-15,+35,0),(8.9,-17,-35,0),(12.4,-19,180,0),(16.8,-21,+110,20),(19.3,-22,-110,20)]
SECOND_UNUSED=[(22.5,-21,+70,-20),(25.8,-22,-70,30),(29.4,-23,+150,10),(33.1,-24,-150,-10),(37.6,-25,+20,60),(42.0,-26,-20,-30)]
imp=np.zeros(1024); imp[0]=1
lpIR=[sosfilt(butter(1,6000,'lp',fs=sr,output='sos'),imp), sosfilt(butter(1,4000,'lp',fs=sr,output='sos'),imp)]
LEN=4096
def brir(az,el,g):
    out=np.zeros((2,LEN+2048)); l,r=hrir(az,el); out[0,:256]+=l*g; out[1,:256]+=r*g
    for k,(d,gdb,daz,el2) in enumerate(FIRST+[]):
        n=int(d*SCALE*sr/1000); hl,hr=hrir(az+daz, el2 if el==0 else max(-40,min(90,el+el2)))
        lp=lpIR[0 if k<len(FIRST) else 1]*g*10**((gdb+BOOST)/20)
        out[0,n:n+256+1023]+=np.convolve(lp,hl); out[1,n:n+256+1023]+=np.convolve(lp,hr)
    return out
F=np.zeros((8,2,LEN+2048))
for c,az,el,g in LAYX: F[c]=brir(az,el,g)
F[3,0,0]=1; F[3,1,0]=1                     # LFE: straight to both ears, as in the files
hp=butter(2,80,'hp',fs=sr,output='sos'); lp=butter(2,80,'lp',fs=sr,output='sos')
LR=lambda sos,s: sosfilt(sos,sosfilt(sos,s,axis=0),axis=0)
def run(u,Fx):   # the runtime maths: ears = Σ u_c * F_c, then the 80 Hz split with the mono sub +6 dB
    e=np.zeros((len(u),2))
    for c in range(8):
        for k in (0,1): e[:,k]+=fftconvolve(u[:,c],Fx[c,k])[:len(u)]
    return LR(hp,e)+LR(lp,(e[:,0]+e[:,1])/2)[:,None]*1.995262
rd=lambda p: np.frombuffer(subprocess.run(['ffmpeg','-v','error','-i',p,'-f','f32le','-ac','2','-ar','48000','-'],capture_output=True).stdout,np.float32).reshape(-1,2).astype(float)
songs=[('fm.wav','radio/fm8.f32'),('vinyl/stink.wav','vinyl/stink.8.f32'),('vinyl/es.wav','vinyl/es.8.f32'),('vinyl/lf.wav','vinyl/lf.8.f32')]
data=[]
for w,u8 in songs:
    x=rd(w); u=np.fromfile(u8,np.float32).reshape(-1,8).astype(float); n=min(len(x),len(u)); data.append((x[:n],u[:n]))
# ── the tone EQ, frozen over BOTH songs (the +0 dB sub version, as the files) ──
ratios=[]
for x,u in data:
    e=np.zeros((len(u),2))
    for c in range(8):
        for k in (0,1): e[:,k]+=fftconvolve(u[:,c],F[c,k])[:len(u)]
    y0=LR(hp,e)+LR(lp,(e[:,0]+e[:,1])/2)[:,None]
    fq,px=welch(x,sr,nperseg=8192,axis=0); _,py=welch(y0,sr,nperseg=8192,axis=0); ratios.append(px.sum(1)/py.sum(1))
g2=np.exp(np.mean(np.log(ratios),0))      # geometric mean of the two songs' power ratios
gs=g2.copy()
for i,fc in enumerate(fq):
    m=(fq>=fc/2**(1/6))&(fq<=fc*2**(1/6)); gs[i]=np.mean(g2[m]) if m.any() else g2[i]
gs[0]=gs[1]; gs=np.clip(gs,0.0025,64)      # power
hlin=firwin2(4097,fq/24000,gs,fs=2)       # magnitude² → minimum_phase(homomorphic) gives |H| ≈ sqrt → the amplitude
hmin=minimum_phase(hlin,method='homomorphic')
w,H=freqz(hmin,worN=fq,fs=sr); err=20*np.log10(np.abs(H)+1e-12)-10*np.log10(gs)
band=(fq>40)&(fq<16000); print('min-phase EQ vs target: max %.2f dB, rms %.2f dB, taps %d'%(np.abs(err[band]).max(),np.sqrt((err[band]**2).mean()),len(hmin)))
FE=np.zeros((8,2,LEN+2048+len(hmin)-1))
for c in range(8):
    for k in (0,1): FE[c,k]=np.convolve(F[c,k],hmin)
# ── the level: mids (300 Hz–3 kHz) as the original's, averaged over both songs ──
bp=butter(4,[300,3000],'bandpass',fs=sr,output='sos'); mids=lambda s: 10*np.log10((sosfilt(bp,s,axis=0)**2).mean())
K=np.mean([mids(x)-mids(run(u,FE)) for x,u in data]); FE*=10**(K/20); print('level K %.2f dB'%K)
# trim the tail: where is the energy?
tot=(FE**2).sum(axis=(0,1)); cum=np.cumsum(tot)/tot.sum(); L=int(np.searchsorted(cum,1-10**(-80/10)))+1
print('taps to keep −80 dB of the energy: %d'%L)
LKEEP=6144; FE=FE[:,:,:LKEEP]
FE=FE[:,:,:4096]; np.save(f'bake/sadie_{TAG}.npy',FE.astype(np.float32))
# ★ 12-23 (the app's directB64) the DIRECT sound alone (no reflections), same EQ and level — the reflections are FE − FD
FD=np.zeros((8,2,LEN+2048))
for c,az,el,g in LAYX:
    l,r=hrir(az,el); FD[c,0,:256]=l*g; FD[c,1,:256]=r*g
FDE=np.zeros((8,2,LEN+2048+len(hmin)-1))
for c in range(8):
    for k in (0,1): FDE[c,k]=np.convolve(FD[c,k],hmin)
FDE*=10**(K/20); np.save(f'bake/sadie_{TAG}_D.npy',FDE[:,:,:4096].astype(np.float32)); print('saved direct-only')
print('baked',TAG)

print('baked',TAG)
