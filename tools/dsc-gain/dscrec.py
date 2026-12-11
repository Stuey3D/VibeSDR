#!/usr/bin/env python3
"""dscrec.py — record raw IQ (rtl_tcp u8, 48 kHz) of HF DSC channels from a VibeServer, as a listener would (dsc-gain, 12-11; from tools/hfdl-gain/hfdlrec.py).

One listener session per band: tune the session's own VFO (USB) to the band centre, RAW IQ OUT at --rate, the IQ socket
written to <out>/<band>-<utc>.cu8 (rotated every --rotate s) with a .json sidecar (centre Hz, rate, start unix s). The
radio's hardware is never touched: on a locked-range radio a listener's tune moves only its own channel. Clean leave
(IQ out off, bye) on exit. Stops when --max-gb in total is written or the Mac's free disk falls below --min-free-gb.

  python3 dscrec.py --server 192.168.86.73:48000 --radio 0009070201012B2F --out DIR --bands 2187:2187500,8414:8414500

Also snapshots the server's own live DSC log (/vibeserver/gallery/dsc-coast.json) every 10 min into DIR/live/ —
the shipped decoder's calls on the same radio, for corroboration.
"""
import argparse, base64, collections, json, os, random, shutil, signal, socket, string, struct, sys, threading, time


def log(*a):
    print(time.strftime('%H:%M:%S'), *a, flush=True)


class WS:
    """Minimal websocket client: text frames queued, binary dropped, pings answered."""
    def __init__(self, host, port, path):
        self.s = socket.create_connection((host, port), timeout=15)
        key = base64.b64encode(os.urandom(16)).decode()
        self.s.sendall(f'GET {path} HTTP/1.1\r\nHost: {host}:{port}\r\nUpgrade: websocket\r\nConnection: Upgrade\r\n'
                       f'Sec-WebSocket-Key: {key}\r\nSec-WebSocket-Version: 13\r\n\r\n'.encode())
        buf = b''
        while b'\r\n\r\n' not in buf:
            d = self.s.recv(4096)
            if not d: raise ConnectionError('handshake closed')
            buf += d
        if b' 101 ' not in buf.split(b'\r\n', 1)[0]: raise ConnectionError(buf.split(b'\r\n', 1)[0].decode())
        self.buf = buf.split(b'\r\n\r\n', 1)[1]
        self.texts = collections.deque(maxlen=200); self.closed = False; self.wlock = threading.Lock()
        self.s.settimeout(None)
        threading.Thread(target=self._read, daemon=True).start()

    def _frame(self, op, p):
        n = len(p)
        h = bytes([0x80 | op]) + (bytes([0x80 | n]) if n < 126 else bytes([0x80 | 126]) + struct.pack('>H', n) if n < 65536 else bytes([0x80 | 127]) + struct.pack('>Q', n))
        m = os.urandom(4)
        with self.wlock: self.s.sendall(h + m + bytes(b ^ m[i & 3] for i, b in enumerate(p)))

    def send(self, o): self._frame(1, json.dumps(o).encode())

    def _read(self):
        buf = self.buf
        try:
            while True:
                while len(buf) >= 2:
                    op = buf[0] & 15; n = buf[1] & 127; off = 2
                    if n == 126:
                        if len(buf) < 4: break
                        n = struct.unpack('>H', buf[2:4])[0]; off = 4
                    elif n == 127:
                        if len(buf) < 10: break
                        n = struct.unpack('>Q', buf[2:10])[0]; off = 10
                    if len(buf) < off + n: break
                    p = buf[off:off + n]; buf = buf[off + n:]
                    if op == 9: self._frame(10, p)
                    elif op == 1: self.texts.append(p.decode('utf-8', 'replace'))
                    elif op == 8: raise ConnectionError('closed by server')
                d = self.s.recv(65536)
                if not d: raise ConnectionError('closed')
                buf += d
        except Exception:
            self.closed = True

    def wait(self, kind, secs):
        t = time.time() + secs
        while time.time() < t and not self.closed:
            for x in list(self.texts):
                if f'"type":"{kind}"' in x:
                    self.texts.remove(x); return json.loads(x)
            time.sleep(0.1)
        return None

    def close(self):
        try: self._frame(8, b'')
        except Exception: pass
        try: self.s.close()
        except Exception: pass


def leave(ws):
    try:
        if ws and not ws.closed:
            ws.send({'type': 'iqout', 'on': 0}); ws.send({'type': 'bye'}); time.sleep(0.3); ws.close()
    except Exception: pass


TOTAL = [0]
STOP = threading.Event()


class Band(threading.Thread):
    def __init__(self, o, name, centre):
        super().__init__(daemon=True)
        self.o, self.name, self.centre = o, name, centre
        self.ws = None

    def run(self):
        backoff = 20
        while not STOP.is_set():
            why = self.once()
            if STOP.is_set(): break
            log(f'{self.name}: ended ({why}); again in {backoff} s')
            STOP.wait(backoff); backoff = min(300, backoff * 2)

    def once(self):
        o = self.o
        host, port = o.server.rsplit(':', 1); port = int(port)
        sid = 'dscg' + ''.join(random.choice(string.ascii_lowercase + string.digits) for _ in range(8))
        ws = aud = iq = f = None
        try:
            ws = self.ws = WS(host, port, f'/r/{o.radio}/ws/user-spectrum?user_session_id={sid}&bins=256')
            time.sleep(1.0)
            ws.send({'type': 'tune', 'frequency': self.centre, 'mode': 'usb'})
            time.sleep(1.5)
            ws.send({'type': 'iqout', 'on': 1, 'rate': o.rate})
            r = ws.wait('iqout', 10)
            if r and not r.get('on') and 'no channel' in r.get('why', ''):
                aud = WS(host, port, f'/r/{o.radio}/ws/audio?user_session_id={sid}')
                time.sleep(1.5); ws.send({'type': 'iqout', 'on': 1, 'rate': o.rate}); r = ws.wait('iqout', 10)
            if not r or not r.get('on'): return f'refused: {r and r.get("why")}'
            if int(r.get('rate', 0)) != o.rate: return f'rate {r.get("rate")}'
            iq = socket.create_connection((r.get('host') or host, int(r['port'])), timeout=15); iq.settimeout(5)
            log(f'{self.name}: IQ on {r.get("host")}:{r["port"]} {o.rate} Hz, centre {self.centre}')
            hdr = b''; f = None; t0 = 0; last = time.time(); pend = b''
            while not STOP.is_set():
                try: d = iq.recv(65536)
                except socket.timeout: d = None
                if d == b'': return 'IQ socket closed'
                if d:
                    if len(hdr) < 12:
                        need = 12 - len(hdr); hdr += d[:need]; d = d[need:]
                    d = pend + d; k = len(d) & ~1; pend = d[k:]; d = d[:k]
                    if f is None or time.time() - t0 >= o.rotate:
                        if f: f.close()
                        t0 = time.time(); stamp = time.strftime('%Y%m%dT%H%M%SZ', time.gmtime(t0))
                        base = os.path.join(o.out, f'{self.name}-{stamp}')
                        json.dump({'centre': self.centre, 'rate': o.rate, 'start': t0, 'band': self.name, 'format': 'cu8'}, open(base + '.json', 'w'))
                        f = open(base + '.cu8', 'wb')
                    f.write(d); TOTAL[0] += len(d)
                if time.time() - last > 5:
                    last = time.time()
                    for x in list(ws.texts):
                        if '"session_expired"' in x or '"type":"kick' in x: return 'server ended: ' + x[:120]
                    if ws.closed: return 'session socket closed'
            return 'stopping'
        except Exception as e:
            return repr(e)
        finally:
            leave(ws)
            for c in (iq, ws, aud, f):
                try: c and c.close()
                except Exception: pass


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--server', required=True); ap.add_argument('--radio', required=True); ap.add_argument('--out', required=True)
    ap.add_argument('--bands', required=True, help='name:centreHz,…'); ap.add_argument('--rate', type=int, default=48000)
    ap.add_argument('--rotate', type=int, default=3600); ap.add_argument('--hours', type=float, default=3.0)
    ap.add_argument('--max-gb', type=float, default=6.0); ap.add_argument('--min-free-gb', type=float, default=50.0)
    o = ap.parse_args()
    os.makedirs(o.out, exist_ok=True)
    signal.signal(signal.SIGTERM, lambda *a: STOP.set()); signal.signal(signal.SIGINT, lambda *a: STOP.set())
    bs = []
    for spec in o.bands.split(','):
        n, c = spec.split(':'); bs.append(Band(o, n, int(c))); bs[-1].start(); time.sleep(3)
    end = time.time() + o.hours * 3600; lastlog = 0
    while not STOP.wait(10):
        free = shutil.disk_usage(o.out).free / 1e9
        if time.time() > end: log('time up'); break
        if TOTAL[0] > o.max_gb * 1e9: log('data cap'); break
        if free < o.min_free_gb: log('disk low'); break
        if time.time() - lastlog > 600:
            lastlog = time.time(); log(f'written {TOTAL[0] / 1e9:.2f} GB, free {free:.0f} GB')
            try:
                import urllib.request
                os.makedirs(os.path.join(o.out, 'live'), exist_ok=True)
                d = urllib.request.urlopen(f'http://{o.server}/vibeserver/gallery/dsc-coast.json', timeout=10).read()
                open(os.path.join(o.out, 'live', time.strftime('coast-%Y%m%dT%H%M%SZ.json', time.gmtime())), 'wb').write(d)
            except Exception as e: log('live snapshot failed', e)
    STOP.set()
    for b in bs: leave(b.ws)
    for b in bs: b.join(5)
    log(f'stopped: {TOTAL[0] / 1e9:.2f} GB')


if __name__ == '__main__':
    main()
