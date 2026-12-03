#!/usr/bin/env python3
"""npz2npy.py set.npz [more.npz …] — ★ V12 12-03 (v9) write each set's features as <set>.feat.npy for train.py --mmap, STREAMED
from the zip in 64 MB pieces: resident memory stays small (train.py --mmap's own first-time write loads the whole array, 3.4 GB
for train3 — too much inside the Lenovo's 3.5 GB training cgroup)."""
import sys, os, zipfile, numpy as np
for path in sys.argv[1:]:
    side = path[:-4] + '.feat.npy'
    if os.path.exists(side): print('have', side); continue
    with zipfile.ZipFile(path) as z, z.open('feat.npy') as f:
        ver = np.lib.format.read_magic(f)
        rd = np.lib.format.read_array_header_1_0 if ver == (1, 0) else np.lib.format.read_array_header_2_0
        shape, fortran, dtype = rd(f)
        out = np.lib.format.open_memmap(side + '.part', mode='w+', dtype=dtype, shape=shape, fortran_order=fortran)
        flat = out.reshape(-1); step = (64 << 20) // dtype.itemsize; i = 0
        while i < flat.size:
            n = min(step, flat.size - i); flat[i:i + n] = np.frombuffer(f.read(n * dtype.itemsize), dtype=dtype); i += n
        out.flush(); del out, flat
    os.replace(side + '.part', side); print('wrote', side, shape, dtype, flush=True)
