#!/usr/bin/env python3
"""score.py — how much of the known text a decode got right (synthetic signals from synth_rtty.py).
   score.py decoded.txt reference.txt  →  % of reference characters recovered in order, and garbage chars."""
import sys, difflib
d = open(sys.argv[1]).read().replace('\r', ''); r = open(sys.argv[2]).read().replace('\r', '')
import os
# ★ SCORE_EDITS=1 (b101 12-02): the EDIT DISTANCE of the decode against the best-matching stretch of the reference
#   (semi-global: the decode may start and end anywhere in it), printed as "edits N of M decoded". On text that
#   repeats (synth_rtty.py sends one bulletin 40 times) difflib's matching can latch onto the wrong copy after one
#   slip and call hundreds of correct characters "garbage" — a measure of the matcher, not the decoder.
if os.environ.get('SCORE_EDITS') == '1':
    n, m = len(d), len(r); prev = [0] * (m + 1)
    for i in range(1, n + 1):
        cur = [i] + [0] * m; di = d[i - 1]
        for j in range(1, m + 1):
            cur[j] = min(prev[j] + 1, cur[j - 1] + 1, prev[j - 1] + (di != r[j - 1]))
        prev = cur
    print(f'edits {min(prev)} of {n} decoded'); sys.exit(0)
# ★ SCORE_FULL=1 (2026-10-05): score against the whole reference. By default it is trimmed to the decode's length + 200,
#   which suits a short test run but lets a decoder that prints LESS off the missing tail.
if os.environ.get('SCORE_FULL') != '1':
    r = r[:max(len(d) + 200, 1)] if len(d) < len(r) else r
sm = difflib.SequenceMatcher(None, r, d, autojunk=False)
ok = sum(b.size for b in sm.get_matching_blocks())
# character error rate: edit operations to turn the reference (as long as the decode) into the decode
import itertools
ref = r[:len(d)] if len(d) else r
ops = sum(max(i2 - i1, j2 - j1) for tag, i1, i2, j1, j2 in sm.get_opcodes() if tag != 'equal')
print(f'CER {100 * ops / max(1, len(r)):.1f} %  ', end='')
print(f'recovered {100 * ok / max(1, min(len(r), len(d) + 50)):.1f} %   garbage {len(d) - ok} of {len(d)} decoded')
