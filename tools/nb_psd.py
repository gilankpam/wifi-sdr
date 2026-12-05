#!/usr/bin/env python3
"""Noise-floor shape of LA ring dumps taken in the 20 / 10 / 5 MHz widths (wsdr_probe tapscan).

usage: nb_psd.py FS_HZ:LAYOUT:FILE.u64 ...     LAYOUT iq12 (dma 0) or a8x2 (dma 11, two int8 samples per word)

Per file: rms, adjacent-duplicate fraction, and the median PSD (Hann, 256 bins, median over segments so
frames and single bad samples do not count) in 16 equal bands across -fs/2..fs/2, in dB relative to the
two centre bands. A flat row is a band that is as wide as the sample rate or wider (aliased);
a row that falls off inside the span is a filter narrower than the sample rate.
"""
import sys
import numpy as np


def s(x, bits):
    m = 1 << bits
    x = (x & (m - 1)).astype(np.int64)
    return np.where(x >= m // 2, x - m, x).astype(np.float64)


def main():
    for arg in sys.argv[1:]:
        fs, layout, path = arg.split(":", 2)
        fs = float(fs)
        w = np.fromfile(path, dtype="<u8")
        if layout == "a8x2":
            a = s(w >> np.uint64(16), 8) + 1j * s(w >> np.uint64(24), 8)
            b = s(w, 8) + 1j * s(w >> np.uint64(8), 8)
            x = np.stack([a, b], axis=1).reshape(-1)
            pair_same = float(np.mean(a == b))
        else:
            x = s(w, 12) + 1j * s(w >> np.uint64(12), 12)
            pair_same = float("nan")
        n = 256
        win = np.hanning(n)
        segs = np.array([(x[i:i + n] - x[i:i + n].mean()) * win for i in range(0, len(x) - n + 1, n // 2)])
        p = np.median(np.abs(np.fft.fftshift(np.fft.fft(segs, axis=1), axes=1)) ** 2, axis=0)
        p[n // 2 - 1:n // 2 + 2] = np.median(p[n // 2 - 6:n // 2 + 7])  # DC
        bands = 10 * np.log10(p.reshape(16, -1).mean(axis=1))
        bands -= bands[7:9].mean()
        lw = w & np.uint64(0xFFFFFF) if layout == "iq12" else w
        print(f"{path.split('/')[-1]:16s} fs {fs/1e6:5.2f} MS/s rms {np.sqrt(np.mean(np.abs(x - x.mean())**2)):6.1f} "
              f"adjdup {np.mean(lw[1:] == lw[:-1]):.3f} pair_same {pair_same:.3f} | band +-{fs/2e6:.2f} MHz: "
              + " ".join(f"{b:+5.1f}" for b in bands))


if __name__ == "__main__":
    main()
