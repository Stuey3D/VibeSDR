"""cu8_usb.py — b101: a VibeServer RAW IQ OUT capture (iqgrab.mjs: u8 I,Q, 0 Hz = the USB dial) to the 48 kHz mono WAV a USB
receiver plays (positive frequencies lo..hi Hz, real part), for rtty_wav.  cu8_usb.py in.cu8 out.wav [lo=250] [hi=3000]"""
import sys, numpy as np, wave
src, out = sys.argv[1], sys.argv[2]; lo = float(sys.argv[3]) if len(sys.argv) > 3 else 250; hi = float(sys.argv[4]) if len(sys.argv) > 4 else 3000
raw = np.fromfile(src, dtype=np.uint8).astype(np.float32)
x = ((raw[0::2] - 127.5) + 1j * (raw[1::2] - 127.5)) / 127.5
FS = 48000; N = len(x)
# USB: keep +lo..+hi Hz (FFT-domain brick wall with short ramps), real part = the audio a USB receiver plays
X = np.fft.fft(x); f = np.fft.fftfreq(N, 1 / FS)
H = np.clip((f - lo + 50) / 100, 0, 1) * np.clip((hi + 50 - f) / 100, 0, 1)
y = np.real(np.fft.ifft(X * H))
# spectrum peak report around 1100-1500 Hz
P = np.abs(X[(f > 1000) & (f < 1600)]) ** 2; ff = f[(f > 1000) & (f < 1600)]
k = np.argsort(P)[-1]; print('strongest 1000-1600 Hz:', round(ff[k], 1))
y = y / (np.max(np.abs(y)) + 1e-9) * 0.8
with wave.open(out, 'wb') as w:
    w.setnchannels(1); w.setsampwidth(2); w.setframerate(FS); w.writeframes((y * 32767).astype('<i2').tobytes())
print('wrote', out, N / FS, 's')
