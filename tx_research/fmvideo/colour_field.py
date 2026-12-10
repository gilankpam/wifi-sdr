#!/usr/bin/env python3
"""NTSC colour field for fwvid --vid-bin with the line-to-line subcarrier flip: every line is two pixel
runs [A 77: front porch 20, sync 24, back porch + burst 33][B 236: picture] = 313 samples, 63.2765 us on the
chip (measured), 226.5 subcarrier cycles. 240 picture lines, each its own buffer (its own sign); A shared
(2 variants). 262 equal lines, progressive. Levels as fpv_sim (sync -40, setup 7.5, white 100, burst 20 IRE)."""
import argparse, subprocess, sys
import numpy as np
from PIL import Image, ImageDraw, ImageFont
sys.path.insert(0, __import__('os').path.dirname(__import__('os').path.abspath(__file__)))
from vidcomp import Field, write_frames

ap = argparse.ArgumentParser()
ap.add_argument('--out', required=True)
ap.add_argument('--img')
ap.add_argument('--G', type=float, default=2.0)
ap.add_argument('--dev', type=float, default=2.5, help='sync tip to white, MHz')
ap.add_argument('--zero', type=float, default=30, help='IRE level at the carrier (0 Hz, no phase steps, no 5 MHz ripple)')
ap.add_argument('--bob', action='store_true', help='two 263-line fields, the second one line lower: the 1.42 MHz alias flips from field to field (at most 30 frame updates/s; no visible gain on goggles)')
ap.add_argument('--loop-start', type=int, default=10, choices=(4, 10), help='line the field loop (and a frame copy) starts at: 4 = first broad pulse, so in goggles mode (--zero -40) the copy\'s hold at the sync tip merges with vertical sync; the picture stays at line 10 + slot lines')
ap.add_argument('--label', help='large text in the top left corner of the picture (e.g. a test number)')
ap.add_argument('--invert', action='store_true', help='negative FM polarity (white below the carrier)')
ap.add_argument('--tline', type=float, default=63.2765)
ap.add_argument('--cyc', type=float, default=226.5)
ap.add_argument('--width', type=int, default=236)
ap.add_argument('--lines', type=int, default=240)
ap.add_argument('--uvlp', type=float, default=0, help='U/V low-pass (MHz, 0 = none)')
ap.add_argument('--share', type=int, default=1, help='picture lines per buffer: 2 = lines l and l+2 share one '
                '(same subcarrier phase), halving DMEM so --width 258 (full line) fits')
ap.add_argument('--crop43', action='store_true', help='centre-crop --img / --video to 4:3 before scaling')
ap.add_argument('--video', help='ffmpeg input for --vid-frames ("lavfi:testsrc2" = -f lavfi testsrc2)')
ap.add_argument('--ss', type=float, default=0, help='--video start, s')
ap.add_argument('--fps', type=float, default=10)
ap.add_argument('--nframes', type=int, default=50)
ap.add_argument('--slot-lines', type=int, default=18, help='blank lines after vertical sync that a frame copy replaces '
                '(the picture starts after them); the copy (~1.1 ms for 32 KB) must fit')
ap.add_argument('--slot-trim', type=float, default=6, help='samples taken off the slot for the copy code (calibrated)')
a = ap.parse_args()

TS, FU = 0.2e-6, 5e6
H = a.lines
W = a.width
NA = 313 - (20 + W)                          # A: front porch + sync 24 + breezeway 3 (shared); B: burst 12, porch 8, picture W
FP = NA - 27
fsc = a.cyc / (a.tline * 1e-6)
def crop43(im):
    w, h = im.size
    if w * 3 > h * 4: x = (w - h * 4 // 3) // 2; return im.crop((x, 0, x + h * 4 // 3, h))
    y = (h - w * 3 // 4) // 2; return im.crop((0, y, w, y + w * 3 // 4))
def video_frames():
    vin = ['-f', 'lavfi', '-i', a.video[6:]] if a.video.startswith('lavfi:') else ['-ss', str(a.ss), '-i', a.video]
    vf = (['crop=min(iw\\,ih*4/3):min(ih\\,iw*3/4)'] if a.crop43 else []) + [f'fps={a.fps}', f'scale={W}:{H}:flags=lanczos']
    raw = subprocess.run(['ffmpeg', '-v', 'error', *vin, '-vf', ','.join(vf), '-frames:v', str(a.nframes),
                          '-pix_fmt', 'rgb24', '-f', 'rawvideo', '-'], check=True, capture_output=True).stdout
    fr = np.frombuffer(raw, np.uint8).reshape(-1, H, W, 3).astype(np.float32) / 255
    assert len(fr), 'ffmpeg gave no frames'
    return fr
frames = None
if a.video:
    frames = video_frames(); img = frames[0]
elif a.img:
    im = Image.open(a.img).convert('RGB')
    img = np.asarray((crop43(im) if a.crop43 else im).resize((W, H), Image.LANCZOS), np.float32) / 255
else:
    img = np.zeros((H, W, 3), np.float32)
    bars = np.array([[1, 1, 1], [1, 1, 0], [0, 1, 1], [0, 1, 0], [1, 0, 1], [1, 0, 0], [0, 0, 1]], np.float32) * .75
    xs = np.linspace(0, 7, W, endpoint=False).astype(int)
    img[:120] = bars[xs]
    rev = np.array([6, -1, 4, -1, 2, -1, 0])[xs]
    img[120:136] = np.where(rev[:, None] >= 0, bars[np.maximum(rev, 0)], 0)
    img[136:172] = np.linspace(0, 1, W)[:, None]
    blocks = np.array([[.8, .1, .1], [.1, .7, .1], [.1, .2, .8], [.9, .6, .4]], np.float32)
    img[172:] = blocks[np.linspace(0, 4, W, endpoint=False).astype(int)]
    im = Image.fromarray((img * 255).astype(np.uint8)); d = ImageDraw.Draw(im)
    d.rectangle([50, 196, 186, 222], fill=(0, 0, 0)); d.text((62, 204), '8812BU  COLOUR', fill=(255, 255, 255))
    img = np.asarray(im, np.float32) / 255
def stamp(x):                                   # --label: white on a black box, top left
    im = Image.fromarray((x * 255).astype(np.uint8)); d = ImageDraw.Draw(im)
    try: font = ImageFont.truetype('DejaVuSans-Bold.ttf', 56)
    except OSError: font = ImageFont.load_default()
    l, t, r, b = d.textbbox((12, 6), a.label, font=font)
    d.rectangle([l - 8, t - 6, r + 8, b + 6], fill=(0, 0, 0)); d.text((12, 6), a.label, font=font, fill=(255, 255, 255))
    return np.asarray(im, np.float32) / 255
if a.label:
    img = stamp(img)
    if frames is not None: frames = np.stack([stamp(f) for f in frames])
Image.fromarray((img * 255).astype(np.uint8)).save(a.out + '.card.png')

k = a.dev * 1e6 / 140.0
def step(ire):
    st = np.clip(np.round((np.asarray(ire, float) - a.zero) * k * 256 / FU), -127, 127).astype(np.int8)
    return -st if a.invert else st

# sample n of a line (0..312), time from the line's sync leading edge: t = (n - (313 - 20 - a.width - 27)) * TS
n = np.arange(313)
t = (n - (313 - 20 - a.width - 27)) * TS
def wline(l):                                   # subcarrier phase, continuous: 226.5 cycles per line
    return 2 * np.pi * fsc * t + np.pi * (l % 2)
def lp(x, mhz):
    if not mhz: return x
    m = np.arange(-8, 9); h = np.sinc(2 * mhz * 1e6 * TS * m) * np.hamming(17); h /= h.sum()
    return np.convolve(np.pad(x, 8, mode='edge'), h, 'valid')
def line(l, kind, rgb=None):
    v = np.zeros(313)
    if kind == 'eq':
        for c in (FP, FP + 156): v[c:(c + 12)] = -40
    elif kind == 'broad':
        for c in (FP, (FP + 156)): v[c:min(c + 135, 313)] = -40
    else:
        v[FP:FP + 24] = -40
        w = wline(l)
        bw = (n >= NA) & (n < NA + 12)
        v[bw] = a.G * 20 * -np.sin(w[bw])
        if kind == 'pic':
            y = rgb @ np.array([.299, .587, .114], np.float32)
            u, vv = lp(.492 * (rgb[:, 2] - y), a.uvlp), lp(.877 * (rgb[:, 0] - y), a.uvlp)
            P0 = NA + 20
            wa = w[P0:P0 + W]
            v[P0:P0 + W] = 7.5 + 92.5 * (y + a.G * (u * np.sin(wa) + vv * np.cos(wa)))
    st = step(v)
    return [('p', st[:NA]), ('p', st[NA:])]
F = Field()
S = max(1, a.share)
def key(i):                                     # picture line i -> its buffer; lines i, i+2, .. i+2(S-1) share one
    return (i // (2 * S)) * 2 + i % 2
def rows(i):                                    # image rows a buffer shows (averaged)
    b = (i // (2 * S)) * 2 * S + i % 2
    return [r for r in range(b, b + 2 * S, 2) if r < H]
def pic_bufs(im):                               # buffer key -> line B bytes for one picture
    out = {}
    for i in range(H):
        if key(i) not in out:
            out[key(i)] = line(10 + a.slot_lines + i, 'pic', im[rows(i)].mean(0))[1][1]
    return out
bufs = pic_bufs(img)
# The field loop starts at line 10 (right after vertical sync; --loop-start 4: at its first broad pulse). The
# firmware runs a frame copy at the loop start, then resumes slot-lines later after a filler, so the copy
# replaces the slot's lines; the picture starts at P0L.
P0L = 10 + a.slot_lines
assert P0L + H + a.bob <= 263, 'picture plus copy slot do not fit in 262 lines'
assert a.loop_start + a.slot_lines <= P0L
def field(off, shift, last):                    # off: line offset for the subcarrier phase; shift: picture lines down
    p0 = P0L + shift
    for l in list(range(a.loop_start, last + 1)) + list(range(1, a.loop_start)):
        if l <= 3 or 7 <= l <= 9: F.add(line(l + off, 'eq'))
        elif l <= 6: F.add(line(l + off, 'broad'))
        elif l < p0 or l >= p0 + H: F.add(line(l + off, 'blank'))
        else: F.add([line(l + off, 'blank')[0], ('P', key(l - p0), bufs[key(l - p0)])])
if a.bob:  # 263 x 226.5 cycles: the subcarrier inverts from field to field; the same buffers serve both fields
    field(0, 0, 263); field(263, 1, 263)
else:
    field(0, 0, 262)
RESUME = 2 * a.slot_lines                       # run index of the line after the slot (two runs per line)
SLOT = round(a.slot_lines * a.tline / (TS * 1e6) - a.slot_trim)
FILL = int(step(0)) & 0xffffffff                # blank level
info = F.build(a.out + '.vidb')
print(dict(info, fsc_hz=round(fsc, 1), front_porch_samples=FP))
if frames is not None:
    write_frames(a.out + '.vidf', F, [F.frame(pic_bufs(f)) for f in frames], a.fps, RESUME, SLOT, FILL)
    Image.fromarray((frames[len(frames) // 2] * 255).astype(np.uint8)).save(a.out + '.mid.png')
    print(dict(vidf=a.out + '.vidf', frames=len(frames), fps=a.fps, frame_bytes=F.pin_len, resume_run=RESUME,
               slot_samples=SLOT))
