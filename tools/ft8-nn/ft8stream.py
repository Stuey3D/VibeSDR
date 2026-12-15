#!/usr/bin/env python3
"""ft8stream.py — ★ V12 12-11 (ft8-nn) the RSP1B's raw IQ for FT8 only: no skimmer, no CW crops, no cluster.

Stuart 12-11 01:50: stop the CW work, keep the FT8 net going. This replaces `cwcollect.py live --ft8-tap` as the source
of ft8tap.py's datagrams: the same listener sessions (one per band, tuned to the band's middle, RAW IQ OUT at 192 kHz —
the centres are cwcollect's, so ft8tap's band state carries on), the IQ socket read here and every chunk offered to the
tap's unix datagram socket, non-blocking (no reader = dropped). Session handling — the websocket, the clean leave
(IQ out off, {"type":"bye"}, close: the places are released at once), the backoff — is cwcollect's own, imported.

  python3 ft8stream.py --server 192.168.86.13:48000 --radio 240513CA60 --tap ~/vibesdr-ml/ft8/tap.sock [--bands 80m,40m,30m]
"""
import argparse, os, random, signal, socket, string, sys, threading, time
here = os.path.dirname(os.path.abspath(__file__))
for p in (os.path.join(here, '..', 'cw-nn', 'collect'), os.path.expanduser('~/vibesdr-ml/cw-nn/collect')):
    if os.path.exists(os.path.join(p, 'cwcollect.py')): sys.path.insert(0, p); break
import cwcollect as cc                    # WS, leave, TAP, BANDS, log — nothing of the CW pipeline runs

CENTRES = {b: (lo + hi) // 2 for b, (lo, hi) in cc.BANDS.items()}   # ★ cwcollect's centres: 80 m 3.535, 40 m 7.020, 30 m 10.115


class Stream(threading.Thread):
    def __init__(self, o, band):
        super().__init__(daemon=True)
        self.o, self.band, self.centre = o, band, CENTRES[band]
        self.ws = None; self.stopping = False
        self.sent = self.dropped = 0

    def stop(self):
        self.stopping = True
        cc.leave(self.ws)

    def run(self):
        backoff = 30
        while not self.stopping:
            t0 = time.time()
            why = self.once()
            if self.stopping: break
            cc.log(f'{self.band}: session ended ({why}); again in {backoff} s')
            time.sleep(backoff)
            backoff = 30 if time.time() - t0 > 600 else min(600, backoff * 2)

    def once(self):
        o = self.o
        host, port = o.server.rsplit(':', 1); port = int(port)
        sid = 'ft8' + ''.join(random.choice(string.ascii_lowercase + string.digits) for _ in range(9))
        ws = aud = iq = None
        tx = socket.socket(socket.AF_UNIX, socket.SOCK_DGRAM); tx.setblocking(False)
        b = self.band.encode()[:4].ljust(4, b' ')
        try:
            ws = self.ws = cc.WS(host, port, f'/r/{o.radio}/ws/user-spectrum?user_session_id={sid}&bins=256')
            time.sleep(1.0)
            ws.send({'type': 'tune', 'frequency': self.centre, 'mode': 'usb'})
            time.sleep(1.5)
            ws.send({'type': 'iqout', 'on': 1, 'rate': o.rate})
            r = ws.wait('iqout', 10)
            if r and not r.get('on') and 'no channel' in r.get('why', ''):
                aud = cc.WS(host, port, f'/r/{o.radio}/ws/audio?user_session_id={sid}')
                time.sleep(1.5); ws.send({'type': 'iqout', 'on': 1, 'rate': o.rate}); r = ws.wait('iqout', 10)
            if not r or not r.get('on'): return f'raw IQ out refused: {r and r.get("why")}'
            if int(r.get('rate', 0)) != o.rate: return f'raw IQ out at {r.get("rate")} Hz, not {o.rate}'
            iq = socket.create_connection((r.get('host') or host, int(r['port'])), timeout=15)
            iq.settimeout(5)
            cc.log(f'{self.band}: raw IQ out on — {r.get("host")}:{r["port"]} at {r["rate"]} Hz, tuned {self.centre / 1e6:.4f} MHz (FT8 only)')
            off = 0; last = time.time()
            while not self.stopping:
                try: d = iq.recv(32768)
                except socket.timeout: d = None
                if d == b'': return 'the IQ socket closed'
                if d:
                    try: tx.sendto(cc.TAP.pack(b, off, time.time(), int(self.centre), int(o.rate)) + d, o.tap); self.sent += 1
                    except OSError: self.dropped += 1
                    off += len(d)
                if time.time() - last > 5:
                    last = time.time()
                    for x in list(ws.texts):
                        if '"session_expired"' in x or '"type":"kick' in x: return 'the server ended the session: ' + x[:120]
                    if ws.closed: return 'the session socket closed'
            return 'stopping'
        except Exception as e:
            return repr(e)
        finally:
            cc.leave(ws)
            for c in (iq, ws, aud, tx):
                try: c and c.close()
                except Exception: pass


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--server', required=True); ap.add_argument('--radio', required=True); ap.add_argument('--tap', required=True)
    ap.add_argument('--bands', default='80m,40m,30m'); ap.add_argument('--rate', type=int, default=192000)
    o = ap.parse_args()
    stop = threading.Event()
    signal.signal(signal.SIGTERM, lambda *a: stop.set()); signal.signal(signal.SIGINT, lambda *a: stop.set())
    ss = []
    for b in o.bands.split(','):
        ss.append(Stream(o, b)); ss[-1].start()
        if stop.wait(5): break
    t = time.time()
    while not stop.wait(5):
        if time.time() - t >= 600:
            t = time.time()
            cc.log('streams: ' + ', '.join(f'{s.band} sent {s.sent} dropped {s.dropped}' for s in ss))
    cc.log('stopping — leaving the radio cleanly')
    for s in ss: s.stop()
    for s in ss: s.join(5)
    cc.log('stopped')


if __name__ == '__main__':
    main()
