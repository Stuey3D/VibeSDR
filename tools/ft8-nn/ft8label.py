#!/usr/bin/env python3
"""ft8label.py — ★ V12 12-10 (ft8-nn) the hour files ft8tap.py closes → labelled slots, then the hour file is gone.

For every stage/<band>/<hour>.done.f32:
  1. ft8nn decode (the live options of an unloaded server, deep tier on, one book across the hour) → dec.txt + labels.txt
     (every decode RE-ENCODED to its 79 tones: the exact label, free) + labfeat.bin (each decode's
     matched-filter features on the audio as its finding pass saw it: the training example, 5 KB).
  2. Slots with at least one decode are KEPT as 12 kHz s16 WAVs, [slot − 0.5 s, slot + 15 s), peak-normalised:
       train   — at most --cap slots a band an hour, spread over the hour (the hour's labels are all kept regardless);
       heldout — every 7th UTC day (days since 1970 % 7 == 0), every slot with a decode, never trained on.
  3. The hour file: the first --keep-full hours are moved to full/ (the headroom runs need whole hours), else deleted.
Disk: nothing is written below --min-free-gb, and past --max-gb of kept data the oldest TRAIN hours go first.

  python3 ft8label.py --root ~/vibesdr-ml/ft8 --ft8nn ~/vibesdr-ml/ft8nn/ft8nn [--loop]
"""
import argparse, calendar, glob, os, shutil, subprocess, sys, time, wave
import numpy as np

RATE = 12000


def log(*a):
    print(time.strftime('%H:%M:%S'), *a, flush=True)


def du_gb(p):
    t = 0
    for d, _, fs in os.walk(p):
        for f in fs:
            try: t += os.path.getsize(os.path.join(d, f))
            except OSError: pass
    return t / 1e9


def one(o, path):
    band = os.path.basename(os.path.dirname(path))
    hour = os.path.basename(path).split('.')[0]
    H = calendar.timegm(time.strptime(hour, '%Y%m%d%H'))
    split = 'heldout' if (H // 86400) % 7 == 0 else 'train'
    out = os.path.join(o.root, 'data', split, band, hour)
    os.makedirs(out, exist_ok=True)
    r = subprocess.run(['nice', '-n', '10', o.ft8nn, 'decode', path, str(H), '--profile', 'live',
                        '--labels', os.path.join(out, 'labels.txt'), '--labfeat', os.path.join(out, 'labfeat.bin')], capture_output=True, text=True)
    open(os.path.join(out, 'dec.txt'), 'w').write(r.stdout)
    log(f'{band} {hour} ({split}): {r.stderr.strip().splitlines()[-1] if r.stderr.strip() else "?"}')
    per = {}
    for ln in r.stdout.splitlines():
        if ln.startswith('D '): per[float(ln.split()[1])] = per.get(float(ln.split()[1]), 0) + 1
    slots = sorted(per)
    if split == 'train' and len(slots) > o.cap:
        idx = np.linspace(0, len(slots) - 1, o.cap).round().astype(int)
        slots = [slots[i] for i in sorted(set(idx))]
    a = np.memmap(path, dtype=np.float32, mode='r')
    kept = 0
    if shutil.disk_usage(o.root).free / 1e9 >= o.min_free_gb:
        for S in slots:
            i0 = int(round((S - 0.5 - H) * RATE)); i1 = i0 + int(15.5 * RATE)
            if i0 < 0 or i1 > len(a): continue
            x = np.array(a[i0:i1]); pk = float(np.abs(x).max()) or 1.0
            w = wave.open(os.path.join(out, f'{int(S)}.wav'), 'wb')
            w.setnchannels(1); w.setsampwidth(2); w.setframerate(RATE)
            w.writeframes(np.clip(x / pk * 16000, -32767, 32767).astype('<i2').tobytes()); w.close()
            kept += 1
    del a
    full = os.path.join(o.root, 'full')
    os.makedirs(full, exist_ok=True)
    if len(glob.glob(os.path.join(full, '*.f32'))) < o.keep_full:
        shutil.move(path, os.path.join(full, f'{band}_{hour}.f32'))
    else:
        os.remove(path)
    log(f'{band} {hour}: {sum(per.values())} decodes in {len(per)} slots, {kept} slots kept')
    # ★ the cap: oldest train hours first
    data = os.path.join(o.root, 'data')
    while du_gb(data) > o.max_gb:
        hs = sorted(glob.glob(os.path.join(data, 'train', '*', '*')), key=os.path.basename)
        if not hs: break
        log(f'over {o.max_gb} GB: removing {hs[0]}'); shutil.rmtree(hs[0])


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--root', required=True); ap.add_argument('--ft8nn', required=True)
    ap.add_argument('--cap', type=int, default=80); ap.add_argument('--keep-full', type=int, default=9)
    ap.add_argument('--min-free-gb', type=float, default=15.0); ap.add_argument('--max-gb', type=float, default=20.0)
    ap.add_argument('--loop', action='store_true')
    o = ap.parse_args()
    while True:
        for p in sorted(glob.glob(os.path.join(o.root, 'stage', '*', '*.done.f32'))):
            try: one(o, p)
            except Exception as e: log(f'{p}: {e!r}')
        if not o.loop: break
        time.sleep(60)


if __name__ == '__main__':
    main()
