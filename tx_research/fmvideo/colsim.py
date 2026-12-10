#!/usr/bin/env python3
"""Simulate the 8822B IDAC FM video TX in colour (offline, nothing transmitted).
Composite (fpv_sim.composite, NTSC 525 interlaced, line locked to the update clock: fh = fu/N, fsc = 227.5 fh)
sampled at the update rate fu -> FM steps (8-bit phase acc, optional fractional bits) -> rounded IDAC circle
-> held (ZOH) at 40 MS/s -> adapter ~18.4 MHz filter -> /2 -> AWGN at CNR -> cs16 at 20 MS/s."""
import argparse, sys
import numpy as np
sys.path.insert(0, '/home/snokvist/wsdr-studio/scripts')
import fpv_sim as fs_

ap = argparse.ArgumentParser()
ap.add_argument('--out', required=True)
ap.add_argument('--fu', type=float, default=0, help='update rate (0: N * NTSC fh)')
ap.add_argument('--N', type=int, default=318, help='updates per line')
ap.add_argument('--fsc-free', action='store_true', help='fsc = 315/88 MHz exactly instead of 227.5 fh')
ap.add_argument('--G', type=float, default=1.0, help='chroma (and burst) gain')
ap.add_argument('--dev', type=float, default=2.5, help='sync tip to white, MHz')
ap.add_argument('--frac', type=int, default=0, help='fractional phase accumulator bits')
ap.add_argument('--R', type=float, default=14)
ap.add_argument('--ideal', action='store_true', help='no IDAC rounding')
ap.add_argument('--cnr', type=float, default=12.3, help='dB in 20 MHz; 99 = none')
ap.add_argument('--secs', type=float, default=1.0)
ap.add_argument('--sat', type=float, default=0.75, help='colour bar saturation')
a = ap.parse_args()

s = dict(fs_.STD['ntsc'])
fh0 = s['fh']
fu = a.fu or a.N * fh0
s['fh'] = fu / a.N
s['fsc'] = 315e6 / 88 if a.fsc_free else 227.5 * s['fh']
W, H = fs_.WIDTH, s['rows']

# card: 75 % bars (top 60 %), reverse castellations (8 %), bottom: grey ramp + plain red/green/blue blocks
img = np.zeros((H, W, 3), np.float32)
bars = np.array([[1, 1, 1], [1, 1, 0], [0, 1, 1], [0, 1, 0], [1, 0, 1], [1, 0, 0], [0, 0, 1]], np.float32) * a.sat
for i in range(7):
    img[:int(H * .6), i * W // 7:(i + 1) * W // 7] = bars[i]
rev = [6, -1, 4, -1, 2, -1, 0]
for i, b in enumerate(rev):
    img[int(H * .6):int(H * .68), i * W // 7:(i + 1) * W // 7] = bars[b] if b >= 0 else 0
img[int(H * .68):int(H * .84)] = np.linspace(0, 1, W)[None, :, None]
for i, c in enumerate([[.8, .1, .1], [.1, .7, .1], [.1, .2, .8], [.9, .6, .4]]):
    img[int(H * .84):, i * W // 4:(i + 1) * W // 4] = c
grey = np.repeat((img @ np.array([0.299, 0.587, 0.114], np.float32))[..., None], 3, axis=2)
np.save(a.out + '.card.npy', img)

class Still:
    def __init__(self, im): self.im = im
    def get(self, i): return self.im

n = np.arange(int(a.secs * fu))
t = n / fu
v_all = fs_.composite(t, s, Still(img))
s0 = dict(s, burst=0.0)
v_l = fs_.composite(t, s0, Still(grey))
v = v_l + a.G * (v_all - v_l)
k = a.dev * 1e6 / (s['white'] - s['sync'])
f = (v - (s['white'] + s['sync']) / 2) * k            # Hz
lim = fu / 2
print(f'fu {fu/1e6:.6f} MHz  fh {s["fh"]:.2f} Hz  fsc {s["fsc"]/1e6:.6f} MHz  f range {f.min()/1e6:+.3f}..{f.max()/1e6:+.3f} MHz '
      f'(limit +-{lim/1e6:.3f}); clipped {np.mean(np.abs(f) >= lim * 127 / 128) * 100:.2f} %')
one = 256 << a.frac
st = np.clip(np.round(f * one / fu), -(one // 2 - 1), one // 2 - 1).astype(np.int64)
p = (np.cumsum(st) % one) >> a.frac
ph = 2 * np.pi * p / 256
if a.ideal:
    z = a.R * np.exp(1j * ph)
else:
    z = np.round(a.R * np.cos(ph)) + 1j * np.round(a.R * np.sin(ph))
z = z.astype(np.complex64)

FSG = 40e6
h = fs_.lowpass(9.2e6, FSG, 63).astype(np.float32)
M = int(len(z) * FSG / fu)
out = np.empty((M + 1) // 2, np.complex64)
CH = 1 << 21
pad = 64
for m0 in range(0, M, CH):
    lo, hi = max(0, m0 - pad), min(M, m0 + CH + pad)
    idx = np.minimum((np.arange(lo, hi) * fu / FSG).astype(np.int64), len(z) - 1)
    y = z[idx]
    y = np.convolve(y.real, h, 'same') + 1j * np.convolve(y.imag, h, 'same')
    y = y[m0 - lo:m0 - lo + min(CH, M - m0)]
    out[m0 // 2:m0 // 2 + len(y[::2])] = y[::2]
sig = np.mean(np.abs(out) ** 2)
amp = 1500 / np.sqrt(sig)
out *= amp
if a.cnr < 90:
    npow = 1500 ** 2 / 10 ** (a.cnr / 10)
    rng = np.random.default_rng(1)
    out += (rng.standard_normal(len(out)) + 1j * rng.standard_normal(len(out))).astype(np.complex64) * np.sqrt(npow / 2)
iq = np.empty(2 * len(out), np.int16)
iq[0::2] = np.clip(np.round(out.real), -32767, 32767)
iq[1::2] = np.clip(np.round(out.imag), -32767, 32767)
iq.tofile(a.out + '.cs16')
print('wrote', a.out + '.cs16', len(out), 'samples at 20 MS/s')
