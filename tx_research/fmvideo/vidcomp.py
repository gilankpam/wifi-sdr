#!/usr/bin/env python3
"""Compose a --vid-bin field for wsdr_txprobe fwvid (txvid8822b.S run list + byte buffers in DMEM, then IMEM).
Lines are lists of segments; a segment is ('c', n, step) (const run) or ('p', bytes) (pixel run).
Identical pixel segments share one copy. ('P', key, bytes) is a pinned pixel segment: one fixed buffer per key,
placed after everything else in one contiguous region that --vid-frames rewrites while the field plays. Run word: [31:23] n, [22] pixel, [15:0] step | [21:0] address."""
import struct, numpy as np

RUNS = 0x1440
DMEM_END = 0xc000   # DMEM holds data below 0xC000 only (fb.verify read-back, 2026-12-10)
IMEM0, IMEM_END = 0x1000, 0x7000

class Field:
    def __init__(self):
        self.lines = []
    def add(self, segs):
        self.lines.append(segs)
    def build(self, path):
        nruns = sum(len(l) for l in self.lines)
        fb0 = (RUNS + 4 * nruns + 0x3f) & ~0x3f
        dbuf, ibuf, index, runs = bytearray(), bytearray(), {}, []
        pins = {}                                   # key -> bytes, first-use order
        for segs in self.lines:
            for s in segs:
                if s[0] == 'P':
                    pins.setdefault(s[1], bytes(np.asarray(s[2], np.int8).tobytes()))
        for segs in self.lines:                     # shared segments first
            for s in segs:
                if s[0] == 'p':
                    b = bytes(np.asarray(s[1], np.int8).tobytes())
                    if b not in index:
                        assert fb0 + len(dbuf) + len(b) <= DMEM_END, 'out of DMEM'
                        index[b] = 0x200000 + fb0 + len(dbuf); dbuf += b
        while len(dbuf) % 4: dbuf.append(0)
        self.pin_off, self.pin_keys, pin_addr = fb0 + len(dbuf), list(pins), {}
        for k, b in pins.items():
            assert fb0 + len(dbuf) + len(b) <= DMEM_END, 'pinned buffers do not fit in DMEM'
            pin_addr[k] = 0x200000 + fb0 + len(dbuf); dbuf += b
        while len(dbuf) % 4: dbuf.append(0)
        self.pin_len = len(dbuf) - (self.pin_off - fb0)
        for segs in self.lines:
            for s in segs:
                if s[0] == 'P':
                    runs.append((len(pins[s[1]]) << 23) | (1 << 22) | pin_addr[s[1]])
                elif s[0] == 'c':
                    n, st = s[1], int(s[2])
                    assert 1 <= n < 512 and -128 < st < 128
                    runs.append((n << 23) | (st & 0xffff))
                else:
                    b = bytes(np.asarray(s[1], np.int8).tobytes())
                    assert 1 <= len(b) < 512
                    if b not in index:
                        if fb0 + len(dbuf) + len(b) <= DMEM_END:
                            index[b] = 0x200000 + fb0 + len(dbuf); dbuf += b
                        else:
                            assert IMEM0 + len(ibuf) + len(b) <= IMEM_END, 'out of memory'
                            index[b] = IMEM0 + len(ibuf); ibuf += b
                    runs.append((len(b) << 23) | (1 << 22) | index[b])
        with open(path, 'wb') as f:
            f.write(struct.pack('<6I', 0x42444956, len(runs), len(self.lines), fb0, len(dbuf), len(ibuf)))
            f.write(struct.pack(f'<{len(runs)}I', *runs))
            f.write(dbuf); f.write(ibuf)
        return dict(runs=len(runs), lines=len(self.lines), dmem=len(dbuf), imem=len(ibuf), pin_off=self.pin_off,
                    pin_len=self.pin_len, samples=sum(s[1] if s[0] == 'c' else len(s[-1]) for l in self.lines for s in l))
    def frame(self, bufs):
        """One --vid-frames frame: the pinned buffers (key -> bytes, same lengths as built) in region order."""
        b = b''.join(bytes(np.asarray(bufs[k], np.int8).tobytes()) for k in self.pin_keys)
        return b + bytes(self.pin_len - len(b))

def write_frames(path, field, frames, fps, resume, slot, fill):
    """--vid-frames file: header (magic VIDF, DMEM offset, frame bytes, count, fps x 1000, resume run index,
    copy slot in samples, filler step), then the frames."""
    with open(path, 'wb') as f:
        f.write(struct.pack('<8I', 0x46444956, field.pin_off, field.pin_len, len(frames), round(fps * 1000),
                            resume, slot, fill))
        for fr in frames:
            assert len(fr) == field.pin_len
            f.write(fr)
