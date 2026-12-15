#!/usr/bin/env python3
"""ft8tap.py — ★ V12 12-10 (ft8-nn) the FT8 sub-bands out of the CW collector's EXISTING raw IQ streams.

cwcollect.py live --ft8-tap SOCK offers every IQ byte its skimmers read to a unix datagram socket, non-blocking (no
reader = dropped). This process — SEPARATE, so it can stop, crash or restart without touching the collector or the
RSP1B — binds that socket and, per band:

  u8 IQ at 192 kHz (rtl_tcp, "RTL0" header) → mixed so the FT8 dial + 2 kHz sits at 0 Hz → one long FIR (Kaiser, ±2.05
  kHz) by FFT overlap-save → every 16th sample (12 kHz complex) → back up 2 kHz, real part = USB audio 50–4,000 Hz
  → float32 into an HOUR FILE (stage/<band>/<YYYYmmddHH>.f32), each sample written at its own UTC position.

Time: a datagram's arrival bounds when its samples were made (they cannot arrive before they exist), so the stream's
start is the MINIMUM over the last two minutes of (arrival − samples so far / rate) — the server's least latency, which
the decodes' DT then shows (ft8label.py reports the median DT). A lost datagram is zeros (ft8nn skips silent slots);
a stream that restarts (its byte offset goes back to 0) starts the band's state again.

An hour file is closed 60 s after its hour and renamed .done for ft8label.py. Raw IQ never touches the disk.

  python3 ft8tap.py --sock ~/vibesdr-ml/ft8/tap.sock --out ~/vibesdr-ml/ft8 [--min-free-gb 15]
"""
import argparse, collections, os, queue, shutil, signal, socket, struct, threading, time
import numpy as np

TAP = struct.Struct('<4sqdii')
DIALS = {'80m': 3573000, '40m': 7074000, '30m': 10136000, '20m': 14074000, '60m': 5357000}
AUDIO = 12000
SHIFT = 2000.0                      # ★ audio 2 kHz at baseband 0: the passband ±2.05 kHz = audio −50 … 4,050 Hz


def log(*a):
    print(time.strftime('%H:%M:%S'), *a, flush=True)


def lowpass(rate, cutoff, ntap=2049, beta=8.0):
    n = np.arange(ntap) - (ntap - 1) / 2
    h = np.sinc(2 * cutoff / rate * n) * np.kaiser(ntap, beta)
    return (h / h.sum()).astype(np.complex64)


class Band:
    def __init__(self, name, rate, centre, out, min_free):
        self.name, self.rate, self.centre, self.out, self.min_free = name, rate, centre, out, min_free
        self.dec = rate // AUDIO
        assert self.dec * AUDIO == rate, 'rate must be a multiple of 12 kHz'
        self.h = lowpass(rate, SHIFT + 50.0)
        self.L = len(self.h); self.N = 1 << 15; self.B = self.N - self.L + 1
        self.H = np.fft.fft(self.h, self.N).astype(np.complex64)
        self.f_mix = DIALS[name] + SHIFT - centre            # baseband Hz of (dial + 2 kHz)
        self.reset()
        self.files = {}                                       # hour → fd
        self.stats = collections.Counter()

    def reset(self):
        self.hist = np.zeros(self.L - 1, np.complex64)
        self.pend = np.zeros(0, np.complex64)
        self.n_in = 0           # complex samples pushed (global index of the next one)
        self.n_flt = 0          # global index of the first filtered sample not yet produced
        self.hdr = None         # bytes before sample 0 (the "RTL0" header)
        self.next_off = 0
        self.odd = b''
        self.anchor = collections.deque()                     # (second, min of arrival − n/rate)
        self.t0 = None

    def _anchor(self, arrival, n_end):
        a = arrival - n_end / self.rate
        sec = int(arrival)
        if self.anchor and self.anchor[-1][0] == sec: self.anchor[-1] = (sec, min(self.anchor[-1][1], a))
        else: self.anchor.append((sec, a))
        while self.anchor and self.anchor[0][0] < sec - 120: self.anchor.popleft()
        self.t0 = min(x[1] for x in self.anchor)

    def feed(self, off, arrival, data):
        if off < self.next_off or (off == 0 and self.next_off):       # ★ a new stream: start again
            if self.n_in: log(f'{self.name}: stream restarted — band state reset'); self.stats['restarts'] += 1
            self.reset()
        if self.hdr is None:
            if off != 0: return                                       # joined mid-stream: wait for a restart
            self.hdr = 12 if data[:4] == b'RTL0' else 0
            data = data[self.hdr:]; off = self.hdr
            self.next_off = off
        if off > self.next_off:                                       # ★ datagrams lost: zeros, the I/Q alignment kept
            self.stats['lost bytes'] += off - self.next_off
            rel = off - self.hdr
            self._push(np.zeros((rel + 1) // 2 - self.n_in, np.complex64))
            data = data[rel % 2:]; off += rel % 2; self.odd = b''
        self.next_off = off + len(data)
        d = self.odd + data
        k = len(d) // 2 * 2
        self.odd = d[k:]
        u = np.frombuffer(d[:k], np.uint8).astype(np.float32)
        x = ((u[0::2] - 127.5) + 1j * (u[1::2] - 127.5)).astype(np.complex64) / 128.0
        self._push(x)
        self._anchor(arrival, self.n_in)

    def _push(self, x):
        if len(x) == 0: return
        n = self.n_in + np.arange(len(x), dtype=np.float64)
        ph = np.mod(n * (self.f_mix / self.rate), 1.0)
        x = x * np.exp(-2j * np.pi * ph).astype(np.complex64)
        self.n_in += len(x)
        self.pend = np.concatenate([self.pend, x])
        while len(self.pend) >= self.B:
            blk = np.concatenate([self.hist, self.pend[:self.B]])
            y = np.fft.ifft(np.fft.fft(blk) * self.H)[self.L - 1:].astype(np.complex64)   # filtered samples n_flt … +B
            self.hist = blk[-(self.L - 1):]
            self.pend = self.pend[self.B:]
            g0 = self.n_flt
            first = (-g0) % self.dec
            z = y[first::self.dec]
            m0 = (g0 + first) // self.dec                             # audio index of z[0]
            self.n_flt += self.B
            self._audio(m0, z)

    def _audio(self, m0, z):
        if self.t0 is None: return
        m = m0 + np.arange(len(z))
        a = np.real(z * np.exp(2j * np.pi * np.mod(m * (SHIFT / AUDIO), 1.0))).astype(np.float32)
        # ★ the FIR's group delay: filtered sample g is the input at g − (L−1)/2
        t_first = self.t0 + (m0 * self.dec - (self.L - 1) / 2) / self.rate
        hour = int(t_first // 3600) * 3600
        idx = int(round((t_first - hour) * AUDIO))
        n_this = min(len(a), max(0, 3600 * AUDIO - idx))
        if n_this > 0: self._write(hour, idx, a[:n_this])
        if n_this < len(a): self._write(hour + 3600, idx + n_this - 3600 * AUDIO, a[n_this:])
        self._close_old(t_first)

    def _write(self, hour, idx, a):
        if idx < 0: a = a[-idx:]; idx = 0
        if not len(a): return
        fd = self.files.get(hour)
        if fd is None:
            if shutil.disk_usage(self.out).free / 1e9 < self.min_free:
                self.stats['not written: disk'] += len(a); return
            d = os.path.join(self.out, 'stage', self.name); os.makedirs(d, exist_ok=True)
            path = os.path.join(d, time.strftime('%Y%m%d%H', time.gmtime(hour)) + '.f32')
            fd = self.files[hour] = os.open(path, os.O_WRONLY | os.O_CREAT, 0o644)
            log(f'{self.name}: hour file {path}')
        os.pwrite(fd, a.tobytes(), idx * 4)
        self.stats['samples'] += len(a)

    def _close_old(self, now, all_=False):
        for hour in list(self.files):
            if all_ or now > hour + 3600 + 60:
                fd = self.files.pop(hour); os.close(fd)
                d = os.path.join(self.out, 'stage', self.name)
                p = os.path.join(d, time.strftime('%Y%m%d%H', time.gmtime(hour)) + '.f32')
                if not all_: os.rename(p, p[:-4] + '.done.f32')
                log(f'{self.name}: hour {time.strftime("%Y-%m-%d %H", time.gmtime(hour))} closed ({"partial, left as is" if all_ else "ready"}); {dict(self.stats)}')


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--sock', required=True); ap.add_argument('--out', required=True)
    ap.add_argument('--min-free-gb', type=float, default=15.0)
    o = ap.parse_args()
    os.makedirs(o.out, exist_ok=True)
    try: os.unlink(o.sock)
    except FileNotFoundError: pass
    s = socket.socket(socket.AF_UNIX, socket.SOCK_DGRAM)
    try: s.setsockopt(socket.SOL_SOCKET, socket.SO_RCVBUF, 4 << 20)
    except OSError: pass
    s.bind(o.sock); s.settimeout(1.0)
    log(f'listening on {o.sock} (rcvbuf {s.getsockopt(socket.SOL_SOCKET, socket.SO_RCVBUF)})')
    q = queue.Queue(maxsize=2000)
    stop = threading.Event()
    signal.signal(signal.SIGTERM, lambda *a: stop.set()); signal.signal(signal.SIGINT, lambda *a: stop.set())
    drops = collections.Counter()

    def rx():                                   # ★ the socket drained by its own thread: the DSP never makes the queue wait
        while not stop.is_set():
            try: d = s.recv(65536)
            except socket.timeout: continue
            except OSError: break
            try: q.put_nowait(d)
            except queue.Full: drops['queue full'] += 1
    threading.Thread(target=rx, daemon=True).start()
    bands = {}
    last = time.time()
    while not stop.is_set():
        try: d = q.get(timeout=1.0)
        except queue.Empty: continue
        b, off, arr, centre, rate = TAP.unpack_from(d)
        name = b.decode().strip()
        if name not in DIALS: continue
        bd = bands.get(name)
        if bd is None or bd.centre != centre or bd.rate != rate:
            if bd: bd._close_old(0, all_=True)
            bd = bands[name] = Band(name, rate, centre, o.out, o.min_free_gb)
            log(f'{name}: centre {centre / 1e6:.4f} MHz, {rate} Hz — FT8 dial {DIALS[name] / 1e6:.3f} at {bd.f_mix / 1e3:+.1f} kHz')
        bd.feed(off, arr, d[TAP.size:])
        if time.time() - last > 600:
            last = time.time()
            for bd in bands.values(): log(f'{bd.name}: {dict(bd.stats)} anchor {bd.t0 and round(bd.t0, 3)}')
            if drops: log(f'reader: {dict(drops)}')
    for bd in bands.values(): bd._close_old(0, all_=True)
    log('stopped')


if __name__ == '__main__':
    main()
