#!/usr/bin/env python3
# ctdiff.py A.log B.log: the transfers that differ between two ctlog.c logs. A transfer is compared as
# (kind, direction, request, address, index, length, and for writes the first 4 bytes and the payload hash).
import sys, difflib
def load(p):
    out = []
    for l in open(p):
        k, d, rq, a, i, n, v, h, rc = l.split()
        w = d == 'W'
        out.append((k, d, rq, a[2:], i[2:], n[2:], v[2:] if w else '', h[2:] if w else ''))
    return out
A, B = load(sys.argv[1]), load(sys.argv[2])
sm = difflib.SequenceMatcher(None, A, B, autojunk=False)
for tag, i1, i2, j1, j2 in sm.get_opcodes():
    if tag == 'equal': continue
    print(f"--- {tag} A[{i1}:{i2}] B[{j1}:{j2}]")
    for x in A[i1:i2][:40]: print("  -", *x)
    for x in B[j1:j2][:40]: print("  +", *x)
