# FM analog video from the RTL8812BU (8822B): B/W and colour NTSC

Research notes and tools, 2026-12-10. Radiated bench: ch 161 only, bursts of 10 s or less, TX gain 0 (gain 0..31
in the sweep below, with the owner's OK), TX 8812BU 8-1, RX 8812BU 2-1, about 1 m apart.

## How it works
- With LO injection off, the TX output is the LO-leak IDAC vector, RF 0x58 (I [19:14], Q [13:8]). Writes only
  take effect with RF 0xDF[4]=1. Rotating the vector on a circle gives single-sideband FM.
- The WCPU (`src/fw/txvid8822b.S`) plays a run list. Each sample adds a phase step and writes one LSSI word.
  - Run word: [31:23] n, [22] pixel, then [15:0] step (const run) or [21:0] address (pixel run).
- `wsdr_txprobe fwvid --vid-bin F` plays a field composed on the host (`vidcomp.py`, `colour_field.py`).

## Chip timing (measured on hardware)
- **Writes:** 200.0 ns each (5.000 MS/s), the bus write limit. MCUFW_CTRL [13:12]=1 halves the CPU and slows
  writes; 2 or 3 leave the chip unable to boot firmware until [13:12] is cleared (`fix80.cpp`).
- **Run switches:** const→const costs 0. The const→pixel plus pixel→const pair costs 0.3055 µs. Pixel→pixel
  costs 0.3375 µs. The split of the two pixel→pixel switches inside a line varies by about 25 ns between runs,
  so keep the burst and the picture in one pixel run.
- **IMEM:** pixel bytes cost about 25 ns more each, so IMEM can't hold pixels.
- **DMEM:** holds data below 0xC000 only (48 KB; `fb.verify`); addresses wrap at 64 KiB.
- **Host access:** any host DMEM access during play stretches one line by about 1 µs, so nothing is polled now.

## Colour NTSC (`colour_field.py`)
- **Line:** [A: front porch, sync, breezeway (shared)][B: burst 12, porch 8, picture W (one buffer per line)],
  313 writes, 63.2765 µs measured = 226.5 subcarrier cycles. The subcarrier flips 180° each line, fsc
  3.579528 MHz.
- **Field:** 262 equal lines, progressive, 60.32 Hz.
- **Memory:** test cards dedupe to about 6 KB. Pictures fit at 156 px × 230 lines.
- **Decoding:** kepyur and studio report NTSC, colour, about 94 % of lines locked. Hue is right to within about
  4°, repeatable across runs.
- **Chroma gain G:** saturation is ×0.69 at G=1.3, the best compromise. The 1.42 MHz alias, an inherent 5 MS/s
  image of the 3.58 MHz chroma, drives luma past the decoder's clamp at high G (fable-colour-review.md). Below
  G≈0.7 the burst is too noisy at gain 0 and the colour killer turns colour off.
- **Circle centre:** measured null ≈ I 15.0, Q 20.86 (`--lok-i0 15 --lok-q0 20.86`). The residual carrier
  went from −19 dB to below −32 dB against the tone.

## TX gain (RF 0x00[4:0])
The IDAC tone goes through the TX gain chain. `fwlok` tone (312.5 kHz, radius 14), RX 20 MS/s IGI 0x30, 1 m:

| gain | tone over RX floor | TX noise rise near tone (1-4 MHz) | tone minus noise rise |
|---|---|---|---|
| 0  | 42.7 dB | (below the off reference) | - |
| 6  | 51.8 dB | 0 dB | 52 dB |
| 12 | 54.8 dB | 1.8 dB | 53 dB |
| 16 | 57.1 dB | 2.7 dB | 54.4 dB |
| 20 | 60.1 dB | 4.5 dB | 55.6 dB |
| 24 | 61.2 dB | 5.4 dB | 55.8 dB |
| 28 | 62.0 dB | 8.1 dB | 53.9 dB |
| 31 | 62.2 dB | 9.0 dB | 53.2 dB |

Steps come in pairs (2≈4, 6≈8≈10). Above 24 the TX noise floor rises faster than the tone, so **gain 20 is the
sweet spot**: about +10 dB usable SNR over gain 0. RX peak stayed at 15k of 32k counts (no clipping).

Colour bars (`mg*.vidb`), kpcol + huemeas, 4 s each:

| TX gain, G | burst_err | sat | white-bar luma noise | hue |
|---|---|---|---|---|
| 0, 1.3  | 0.25  | ×0.70 | 0.060 | +3.7° |
| 20, 1.3 | 0.145 | ×0.75 | 0.038 | +4.0° |
| 20, 1.0 | 0.21  | ×0.79 | 0.042 | +4.7° |
| 20, 0.7 | 0.38  | ×0.79 | 0.062 | +5.4° |
| 20, 0.5 | 0.39  | ×0.33 | 0.084 | +9.9° |

Lock stays about 94 % (beacon tears and the line rate, not noise). Lower G no longer kills colour at 0.7, but
the decoder scales chroma by the burst, so a weak burst shows as chroma noise: G 1.0-1.3 stays best. Live in
studio at gain 20 the testsrc2 photo held colour for the whole 9 s burst (it flickered at gain 0):
`results/studio-colour-testsrc2-gain20.png`.

## Full width and moving pictures (2026-12-10, evening)
- **Full width:** the black right part of the screen was front-porch padding, not memory: a 156 px picture left
  ~110 samples of the 313-sample line unused. `--width 258` fills the active line (front porch 8 samples). Such
  a line needs 278 bytes, so `--share 2` lets lines l and l+2 (same subcarrier phase) share one buffer:
  115 buffers, 32 KB, 230 picture lines. Decodes on hardware: NTSC colour, 94 % lock.
- **Input:** any image (`--img`, `--crop43` for the 4:3 screen shape) or any ffmpeg input (`--video FILE` or
  `--video lavfi:testsrc2`, `--fps`, `--nframes`, `--ss`), which writes `X.vidf` next to `X.vidb`.
- **Playback:** `fwvid --vid-bin X.vidb --vid-frames X.vidf`. The field loop starts at line 10 (after vertical
  sync); the picture starts after an 18-line copy slot. Per frame the host stages 32 KB in the packet buffer
  (3.9 ms over USB), then arms DDMA ch0 without OWN; the firmware starts the copy at its next field start
  (1084 us), acks it (CTRL = 0), pads to the slot with a blank-level run of T - 5 * copy_us samples, and resumes
  at line 28. Measured from the capture, the first sync after a slot lands within 1 us of the grid (std 0.4 us).
  Up to 30 frames/s runs with no late frames (one copy per field is the hard limit, 60/s).
- **Stalls:** every host write through the register window stalls the embedded CPU ~5.4 ns per byte (~2.7 us per
  504-byte control transfer, ~173 us per 32 KB frame), wherever it lands. The DDMA into DMEM stalls it for the
  whole copy, which is why the copy sits in the slot. The staging burst (~62 lines) still lands in the picture:
  kepyur loses the line grid where two stalls land in one line, a torn band in some fields.
  | staging | lock (15 fps) |
  |---|---|
  | 504-byte transfers back to back | 87 % |
  | 128-byte transfers | 79 % |
  | 64-byte transfers | 69 % |
  | 504-byte transfers paced 130 / 250 us apart | 72 % / 58 % |
  Spreading the stalls breaks more lines; back to back is least bad. Lock: still 94 %, 15 fps 87 %, 30 fps 79 %.
- **Live:** studio shows the zooming photo at 15 frames/s, NTSC colour, 88 % locked
  (`results/studio-moving-15fps.png`).
- **Bulk staging fixes it (`--vid-bulk`):** the vendor firmware-download path (fable-speed-review.md). One
  bulk-OUT packet per frame (48-byte TX descriptor, QSEL beacon 0x10, first bulk-OUT endpoint 0x05) lands in the
  TX FIFO at beacon head page 0x1E0 (REG 0x0204 = page | 0x8000; 0x0205 bit 7 = valid), with 0x0550 bit 3 off /
  bit 4 on, 0x0101 bit 0 (ENSWBCN) and 0x0422 bit 6 (EN_BCNQ_DL) off; all four are restored at the end. The DDMA
  then copies from 0x1878F030. Staging takes 0.32 ms per frame and adds no measurable stall (field length equals
  a still's).
  | frames/s | register-window staging | bulk staging |
  |---|---|---|
  | still | 94 % | 94 % |
  | 15 | 87 % | 93 % |
  | 30 | 79 % | 92 % |
  | 60 (a new frame every field) | - | 90 % (the 18 slot lines per field have no sync) |
  The torn bands are gone; studio shows the zooming photo at 30 frames/s, NTSC colour, 92 % locked
  (`results/studio-moving-30fps-bulk.png`).

## Limits
- **Grain:** thermal FM noise, about 12 dB CNR at gain 0 and about 26 dB wideband at gain 20. Gain 20 cuts the
  picture noise by about 4 dB, less than the ~10 dB tone gain; what limits it now was not isolated.
- **Deviation:** 2.2 MHz sync tip to white (2.5 MHz with `--mid-grey`) against a real VTX's about 8 MHz.
- **Stripes:** the 1.42 MHz alias shows on coloured areas. Only a faster write clock would cure it, and none was
  found.
- **Goggles:** lock with some tearing and faded colour, only with the sync tip on the carrier (below).
- **5 MHz ripple (model, fable-quality-review.md):** the zero-order hold puts a pixel-clock ripple on the
  discriminator output of 2.2 x the level's offset from 0 Hz; part of the grey texture, coloured grain and green
  white. No transmit-side filtering helped in the model; a 1.42 + 5 MHz notch in a bench decoder took
  saturation from x0.73 to x0.98.

## The library form (2026-12-10)
- `src/vtx.{h,cpp}` (`VideoTx`), `src/ntsc_compose.{h,cpp}` (`NtscComposer`, byte-identical to
  `colour_field.py --G 1.3 --width 258 --lines 230 --share 2 --dev 2.2 --zero -40` on a test frame, also with
  `--invert`, and with `--dev 2.5 --zero 30` for `mid_grey`) and `src/wsdr_vtx.cpp`.
  `wsdr_txprobe fwvid` is now a thin front end over `VideoTx` for `.vidb`/`.vidf` files from the Python composer
  (still gated by `lab/`); its register writes are no longer in txprobe's journal.
- Plan review (fable-plan-review.md) changes taken: `frame()` waits for the pending copy (no drops at 60/s);
  one teardown that halts the CPU before any host DDMA; RF 0x58 bit 1 is no longer set at arming (it radiated
  the carrier until the first circle word); thermal tracking off is checked; DMEM read-back mismatch throws.
- Acceptance on hardware (final code, USB 3, gain 20, 1 m): test card NTSC colour 94.1 % lock; ffmpeg pipe
  at 30 frames/s 90.6 %; unpaced input 303 frames in 303 fields (one copy per field, none failed) 88.8 %; no
  carrier before the first field (carrier bins at background, total power flat until the field starts);
  Ctrl-C: exit 0, status printed, power back to the floor. At USB 2 the DMEM load read back 92 of 33468 bytes
  wrong, so `VideoTx` requires USB 3.

## Goggles (2026-12-10, analog FPV goggles on band A ch 4 = 5805 MHz, ~1 m, gain 20)
Between two IDAC writes the phase stands still, so a fast analog discriminator reads the carrier frequency
(0 Hz) for most of each 200 ns, plus a pulse at each write: a 5 MHz ripple that grows with a level's distance
from the carrier. With mid-grey on the carrier the sync tip rides on a ripple larger than the sync pulse and the
goggles' sync separator cannot find it; our digital decoder filters the ripple and locks. Putting the sync tip
on the carrier (`colour_field.py --zero -40`) gives clean sync pulses.

| Signal (`colour_field.py`) | Goggles |
|---|---|
| mid-grey on carrier (`--zero 30`), colour, dev 2.5 / 3.5, normal or `--invert` | no lock: picture faint under shape-changing noise; 10 dB more signal changed nothing |
| B/W, blanking on carrier (`--zero 0`, dev 3.4) | locked, then lost it (blue screen) |
| **B/W, sync tip on carrier (`--zero -40`), dev 2.3 or 1.6** | **lock, some tearing** (the same at both deviations) |
| the same, `--invert` | breaks up a lot |
| **colour, sync tip on carrier, dev 1.8 / 2.2** | **lock, some tearing, faded colour** |
| the same, `--bob` (two 263-line fields, second picture one line lower) | no visible difference; dropped |
| `wsdr_vtx` moving clip from ffmpeg, 30 frames/s | holds lock, tearing as on the test card |
| the same at 60 frames/s (a copy in every field; 605 copies in 10 s, none failed) | much more tearing |
| colour card, sync tip on carrier, dev 2.2 (the default; burst 1 of the session below) | best overall |
| carrier at -30 IRE, dev 2.2 / dev 1.7 at -40 (fable-goggles-review.md proposals) | no better than the default |
| carrier at -20 IRE, dev 2.2 | black and white: the goggles drop the colour |
| 60 frames/s with the field loop starting at line 4 (`colour_field.py --loop-start 4`) | judders a lot (worse than line 10) |
| 30 frames/s, loop at line 4 | ok, no better than line 10 |

The tearing is not line timing: on our RX the sync edges jitter about 22 ns, but a sync separator with a 1 MHz
low-pass still sees about 44 false sync edges per field (more with a 2.5 MHz low-pass), from the same ripple.

60 frames/s is worse because of the frame copy: while it runs (~1.1 ms) the CPU waits and the output holds
at 0 Hz, which in this mode is the sync tip. Each copy field so gets about 17 lines of continuous sync level
and no line sync right after the equalising pulses; at 30 frames/s only every other field does. **Feed goggles
at most 30 frames/s.** A split copy would not help (a 9-line hold in every field), and starting the copy at
vertical sync so the hold merges with it made the goggles judder (table). Our own decoder also counts each
copy's hold as a second vertical sync at 60 frames/s (108 fields where 54 were sent), and not with the loop at
line 4; that does not help the goggles.

The burst number can be drawn into the picture with `colour_field.py --label N`, which made the session above
readable on goggles.

**Studio can have both (fable-goggles-review.md).** The grain on the goggles signal is the 5 MHz ripple alone
(white sits 140 IRE from the carrier instead of 70). A 5 MHz notch on the decoder's discriminator output
removes it: on hardware captures of the same card, saturation x0.51 -> x0.67 for the goggles signal and
x0.65 -> x0.66 for mid-grey (`results/notch-compare.png`, kepyur with `KP_N5=5.0`). It belongs in the
decoder (wsdr-studio), NTSC only (it would cut PAL's 4.43 MHz chroma).

The library and `wsdr_vtx` therefore default to the sync tip on the carrier with 2.2 MHz (the most that fits
below 2.5 MHz with colour). In wsdr-studio this is grainier and paler (94 % locked, saturation about x0.36 against
x0.73); `wsdr_vtx --mid-grey` (`NtscOpts::mid_grey`) restores the old signal for a digital receiver
(`results/studio-goggles-vs-midgrey.png`: default left, `--mid-grey` right; `results/studio-goggles-moving.png`).

## Next steps
- wsdr-studio: a 5 MHz notch in the NTSC video decoder (above); then the goggles default also suits studio.
- Goggles at 60 frames/s would need line sync during the frame copy (the CPU waits on the DDMA today);
  the split copy and the line-4 loop start did not help.
- Less tearing and better colour on goggles without losing lock (fable-goggles-review.md).

## Tools
- `wsdr_vtx` (src/wsdr_vtx.cpp): the tool; test card or RGB24 frames from ffmpeg; `--mid-grey`, `--invert`.
- `colour_field.py`: the research composer; defaults to the mid-grey signal (`--zero 30 --dev 2.5`) that the
  measurements above it used.
- `vidsim.py`: the chip model.
- `kpcol.cpp`: kepyur offline colour decode; `KPLP_MHZ` sets a channel filter.
- `huemeas.py`: per-bar hue and saturation.
- `colsim.py`: ideal-composite simulation.
- `run_lok.py`: TX plus RX capture.
- `studio_tap.mjs`, `studio_cmd.mjs`: drive a running wsdr-studio.
