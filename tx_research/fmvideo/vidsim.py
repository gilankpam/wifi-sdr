#!/usr/bin/env python3
"""Play a --vid-bin through a model of the chip: 200 ns per write, boundary holds (c->c 0, c->p + p->c 0.3055 us,
p->p 0.3375 us split evenly), 8-bit phase accumulator, rounded radius-R IDAC circle, held at 40 MS/s, ~18.4 MHz
RX filter, /2, AWGN at CNR -> cs16 at 20 MS/s."""
import os, sys, struct, numpy as np
sys.path.insert(0, os.environ.get('WSDR_STUDIO_SCRIPTS', os.path.expanduser('~/wsdr-studio/scripts')))
import fpv_sim as fs_
path, out, secs, cnr = sys.argv[1], sys.argv[2], float(sys.argv[3]), float(sys.argv[4])
R = 14
d = open(path, 'rb').read()
mag, nr, nl, fb0, dl, il = struct.unpack_from('<6I', d, 0)
runs = struct.unpack_from(f'<{nr}I', d, 24)
dm = d[24 + 4 * nr:24 + 4 * nr + dl]; im = d[24 + 4 * nr + dl:]
def seg(w):
    n = w >> 23
    if (w >> 22) & 1:
        a = w & 0x3fffff
        b = dm[a - 0x200000 - fb0:][:n] if a >= 0x200000 else im[a - 0x1000:][:n]
        return 'p', np.frombuffer(b, np.int8).astype(np.int64)
    st = w & 0xffff; st = st - 0x10000 if st & 0x8000 else st
    return 'c', np.full(n, st, np.int64)
segs = [seg(w) for w in runs]
COST = {('c', 'c'): 0.0, ('c', 'p'): 0.3055 / 2, ('p', 'c'): 0.3055 / 2, ('p', 'p'): 0.3375}
steps, dur = [], []           # per write: step and how long its value is held (us)
for i, (k, v) in enumerate(segs):
    nk = segs[(i + 1) % len(segs)][0]
    hold = np.full(len(v), 0.2); hold[-1] += COST[(k, nk)]
    steps.append(v); dur.append(hold)
steps = np.concatenate(steps); dur = np.concatenate(dur)
field_us = dur.sum()
print(f'field {field_us:.3f} us, line {field_us / nl:.4f} us')
nf = int(np.ceil(secs * 1e6 / field_us))
steps = np.tile(steps, nf); dur = np.tile(dur, nf)
p = np.cumsum(steps) % 256
ph = 2 * np.pi * p / 256
z = (np.round(R * np.cos(ph)) + 1j * np.round(R * np.sin(ph))).astype(np.complex64)
tend = np.cumsum(dur) * 1e-6
FSG = 40e6
M = int(secs * FSG)
h = fs_.lowpass(9.2e6, FSG, 63).astype(np.float32)
outv = np.empty((M + 1) // 2, np.complex64)
CH, pad = 1 << 21, 64
for m0 in range(0, M, CH):
    lo, hi = max(0, m0 - pad), min(M, m0 + CH + pad)
    idx = np.searchsorted(tend, np.arange(lo, hi) / FSG, side='right')
    y = z[np.minimum(idx, len(z) - 1)]
    y = np.convolve(y.real, h, 'same') + 1j * np.convolve(y.imag, h, 'same')
    y = y[m0 - lo:m0 - lo + min(CH, M - m0)]
    outv[m0 // 2:m0 // 2 + len(y[::2])] = y[::2]
amp = 1500 / np.sqrt(np.mean(np.abs(outv) ** 2)); outv *= amp
if cnr < 90:
    rng = np.random.default_rng(1)
    outv += (rng.standard_normal(len(outv)) + 1j * rng.standard_normal(len(outv))).astype(np.complex64) * np.sqrt(1500 ** 2 / 10 ** (cnr / 10) / 2)
iq = np.empty(2 * len(outv), np.int16)
iq[0::2] = np.clip(np.round(outv.real), -32767, 32767); iq[1::2] = np.clip(np.round(outv.imag), -32767, 32767)
iq.tofile(out)
