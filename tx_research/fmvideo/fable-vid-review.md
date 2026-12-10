# 8812BU FM video (fwvid): review and ranked improvements

Date 2026-12-10. Read-only: no hardware, no `wsdr_*` binary, no repo edit.
New here: an offline analysis of the existing capture
`/tmp/claude-1000/s/374296351438/scratchpad/vid3.cs16` (20 MS/s, IGI 0x30, ch 161, radiated).
Scripts are in `/tmp/claude-1000/s/374296351438/scratchpad/rev/` (`a2.py` … `a14.py`, numpy/scipy).

Tags: **[M]** measured in vid3.cs16 by those scripts, **[S]** read in source, **[H]** hypothesis.

## 1. What the capture says (new measurements)

| Quantity | Value | Script |
|---|---|---|
| (S+N)/N over the full 20 MHz | 15.0 dB (20.2 dB inside ±2.5 MHz) | a2 |
| Video noise on black lines, kepyur's chain (no channel filter, 3 MHz luma LP) | 149 kHz rms = 22.4 dB below the 1.95 MHz black-to-white swing | a14 |
| Same with a ±2.6 MHz channel filter before the discriminator | 107 kHz rms = 25.2 dB; outliers beyond 0.6 MHz drop from 17172 to 15 (of 2.8 M samples) | a14 |
| Thermal FM-noise prediction from the 15 dB CNR (N0/S · B³/3, B = 3 MHz) | 119 kHz rms | a9 |
| Residual carrier at the LO (null error) on black lines | −21.8 dBc | a9 |
| Hold images on black (f = −0.70 MHz) | −18.2 dBc at f−5, −16.9 dBc at f+5, −25.8 dBc at f+10 | a9 |
| Opposite sideband and every other spur on black | below −36 dBc | a9 |
| Blank / VBI line period (two const runs) | 63.6005 µs = 318 × 200 ns exactly | a5 |
| Picture line period (four runs, one a pixel run) | 63.9007 µs; pixel pitch is exact (32 px = 6.40 µs), the extra 0.30 µs sits in the front porch | a5, a12, a13 |
| Line stretched by +1.0 to +1.1 µs | 70 times in 3.9 s, every 50.27 ms; sometimes a second +0.3 µs one about 0.2 ms later | a5 |
| Wideband bursts, about 350 µs long, out-of-band amplitude ×4, envelope nulls | every 102.4 ms; 6 of them broke picture lines in 3.9 s | a6, a7 |

What follows from these:

1. **The grain is thermal FM noise, not quantisation.** [M] The measured noise matches the thermal
   prediction, rises with video frequency, and the constellation is clean (no spur above −36 dBc).
   The signal is weak (15 dB CNR) and the deviation small, so the video SNR is about 22–25 dB.
2. **Part of the speckle is the decoder's own doing.** [M] At 20 MS/s kepyur has no channel filter
   (the halfband only runs at ≥ 40 MS/s, `third_party/kepyur/video.cpp` FrontEnd ctor), so the
   discriminator works at 15 dB CNR, close to FM threshold, and clicks.
3. **The torn or kinked lines have two proven causes.**
   - The host poll. `wsdr_txprobe.cpp:1279-1284` reads DMEM every 50 ms; each read stalls the
     CPU about 1 µs, so one line gets 1 µs longer and the following lines shift. [M: the period
     is 50.27 ms, the poll's sleep plus its transfers.]
   - A Wi-Fi beacon on ch 161 (100 TU period), as strong as our signal, wipes 2–6 lines. [M]
     This is the torn band in `fm-video-first-light.png`. It is external, not a chip fault.
4. **"95.4 % locked" is near this decoder's ceiling.** [H] The 9 equalising/broad lines per field
   never count as locked in kepyur (pulse width outside 3.0–6.5 µs), so about 96.6 % is the
   maximum. Lock % no longer measures quality; use noise on a flat patch and outlier counts.
5. **The task brief says the rate is set by a spin on the µs counter. It is not.** [S]
   `txvid8822b.S` has no spin. Three different loops (4, 9–11 and 11 instructions:
   `txbench8822b.S`, `txvid8822b.S`, `txlok8822b.S`) all give 200 ns per write, so the BB
   register write itself sets the rate. [H] This matters for every "write faster" idea below.

## 2. Why kepyur's auto-detect says PAL

**It is the line period only.** [S] `video.cpp`, `acquire()`: the median interval between
hsync-width pulses is compared with 63.5556 µs (NTSC) and 64.0 µs (PAL) and the nearer wins:

```
const VideoStd &s = std::fabs(Tus - kNtsc.T_us) < std::fabs(Tus - kPal.T_us) ? kNtsc : kPal;
```

Our picture lines are 63.90 µs [M], 0.10 µs from PAL and 0.34 µs from NTSC; the decision point
is 63.78 µs. Line count, the missing half line and the equalising pulses play no part: kepyur
never counts lines per field for the standard. The offline `kpdec` forced NTSC (`std_force = 1`).

Side effects of the PAL label: a 576-row frame with 288 active lines per field and 22 lines
skipped at the top, and the PAL subcarrier notch (4.43 MHz) in luma.

A second point for the studio: every field of ours starts with the broad pulse at line phase 0,
so kepyur calls every field "odd". With `fields = true` (default) that is fine. With woven
frames (`fields = false`) no frame is ever emitted, because `haveB` never becomes true. [S]

**What to change so it reads as NTSC** (host side, the run list in `wsdr_txprobe.cpp:1217-1231`):

1. **Line period.** The pixel-run line costs 0.30 µs more than its sample count [M].
   - Picture line: 24 sync + 24 back porch + 256 picture + 12 front porch = 316 samples.
     Expected 63.50 µs (−0.09 % from NTSC; today −0.51 % slow at 15 654 Hz vs 15 734 Hz).
   - 317 samples (63.70 µs) also classifies as NTSC, with less margin.
2. **Make all lines the same length.** Today VBI lines are 63.60 µs and picture lines 63.90 µs:
   22 lines × 0.30 µs = 6.6 µs of line-phase slip every field. A fast line PLL (kepyur) hides
   it; a slow one (TV-style) bends the top of the picture. [H for goggles]
   - Best: build blank lines like picture lines (a pixel run over one extra all-black row at
     DMEM 0xA000, below the 0xC000 stack top), so they carry the same overhead.
   - Minimum: picture 316 samples, VBI lines 318 samples: mismatch 0.10 µs, 0.9 µs per field.
   - Re-measure after the change; the 0.30 µs is empirical (see item 9 for the likely cause).
3. **Field.** 262 equal lines of 63.50 µs give 60.1 Hz progressive ("240p"), which composite
   decoders generally accept. For true 525-line interlace make the frame two fields of 262.5
   lines:
   - Field 1 as now (6 equalising, 6 broad, 6 equalising half-lines, 11 blank lines, picture),
     but its last picture line is cut to a half line (159 samples).
   - Field 2: the same 18 half-line VBI, then one half line of black with no sync pulse, then
     blank and picture lines.
   - The run list doubles to about 2044 words, more than the 1264 that fit between 0x1440 and
     0x2800, so move the frame buffer up (0x4000..0xB800 still clears the stack top).
   - This also fixes the "every field odd" point above.
4. **Pulse widths are already right.** [S] Sync 4.8 µs, equalising 2.4 µs, broad 27.0 µs with
   4.8 µs serrations, back porch 4.8 µs. The front porch (2.8 + 0.3 µs) is longer than NTSC's
   1.5 µs and the active width (51.2 µs) is a little short of 52.6 µs; both are harmless.
5. **Sync proportion.** Sync depth is 0.55 MHz against 1.95 MHz of picture (28 %); the
   standard is 40:100. Goggles' sync separators and AGC key on sync depth, so restore the
   ratio when the deviation is re-mapped (item 4 below).

## 3. Ranked improvements

Effects are for the present bench (kepyur judge) unless goggles are named.

### 1. Stop the host from touching the chip while a field plays
- **Mechanism [M]:** each DMEM poll stalls the CPU about 1 µs (20 per second).
- **Change:** in `fwvid`, when there is no field limit, sleep to the deadline and read the
  block once at the end; with a limit, poll far less often.
- **Effect:** removes every 1 µs line kink (70 in 3.9 s). No cost.
- **Test:** rerun, then `rev/a5.py`: the "big (>0.3us)" count should fall from 70 to about 0.
- **Consequence for moving pictures:** every host transfer during play will kink a line. Find
  out which accesses stall (a MAC read, a DMEM read, a DMEM write) with `fwlok` and one kind of
  host access at a time, before designing the frame update.

### 2. More output power
- **Mechanism [M]:** video SNR follows CNR dB for dB, and CNR is 15 dB. Nothing else has this
  much headroom; +20 dB would give about 45 dB video SNR.
- **Options, by likely yield:**
  - **RF 0x00[4:0] gain index** (`--gain`, held at 0 so far). [H] The IDAC adds at the mixer
    input, so the PAD/PA part of the gain should scale the leak dB for dB and leave the null
    where it is; the TXBB part should do nothing. Not measured. Needs the owner's OK (radiated).
  - **RF 0x58[6:4] IDAC range** (reads 5; the RF table uses 3 and 5). [H, low-medium] If it is
    a full-scale select, a larger setting moves the null toward mid-scale in codes and allows a
    bigger circle. Today I0 = 14 limits the radius to 14 codes.
  - **RF 0x56 direct** (TXBB/PAD word, with 0xDF[11] = 1, [1] = 1 and RF 0x65 = 0x09000 as the
    vendor LOK does, `halrf_iqk_8822b.c:585-596`, `:672`). [H] A way to force PAD/PA gain if the
    0x00 index does not scale the leak.
  - PA bias (RF 0x51/0x52, `hal_mp.c:89-109`): a dB or two at best. [H]
  - Both paths at once: not useful; path A's null near (8, 15) allows radius 8 only, and the
    write bus is shared (item 3).
- **Test:** `fwlok --lok-n 16` (a 312 kHz tone), sweep gain 0, 4, 8, … at IGI 0x30, read the
  tone level and the residual carrier line. Then the same for 0x58[6:4] = 3, 5, 6, 7 with the
  static `lok` mode. Two short runs each.

### 3. A faster sample clock: the CPU clock select
- **Mechanism [S/H]:** `REG_MCUFW_CTRL` 0x80[13:12] is `CPU_CLK_SEL`
  (`halmac_bit_8822b.h:1634`); `wsdr_probe.cpp:642` already sets it for `packbench`, and the
  ac54 notes saw it change CPU speed (`notes/ac54-analysis.md:517`). The 200 ns write is either
  a fixed number of CPU/bus cycles or a separate BB bus clock; nobody has measured which.
  `MAC_CLK_SEL` (`halmac_bit_8822b.h:449`) is a second candidate.
- **Effect if the write halves to 100 ns:** 10 MS/s. Then ±2.5 MHz deviation (5 MHz p-p, twice
  today's) at today's image level, images 10 MHz away instead of 5, and +6 dB video SNR.
- **Test:** `fwbench` on 0x0E90 with `CPU_CLK_SEL` 0..3 (pure timing, LO injection off), then
  `fwlok` to check that every LSSI word still lands (clean tone, no skipped codes).
- **Also benchmark, same run:** alternating 0x0C90/0x0E90 writes (are the two LSSI ports
  serialised? [H] yes, since 0x1bcc also costs 200 ns), `sh`/`sb` partial writes, and one MAC
  register, to learn where the 200 ns comes from.
- If none of this moves the rate, ±2.5 MHz is a hard ceiling for this method.

### 4. Use more of the ±2.5 MHz that exists, with standard sync proportion
- **Facts:** a real VTX swings about 8 MHz sync tip to white (`wsdr-studio/docs/FPV.md:89`,
  `scripts/fpv_sim.py:297`). Ours is 2.5 MHz, so goggles would output about 10 dB less video.
  (The handover's "~4.5 MHz" is too low.)
- **Constraint [M matches theory]:** the nearest hold image is at |f|/(5 − |f|): −9.5 dB at
  1.25 MHz, −7.4 dB at 1.5 MHz, −4.4 dB at 1.875 MHz. Only |f| matters, so a mapping symmetric
  about 0 is optimal, as now.
- **Proposals** (`--vid-*-khz`, steps in brackets):
  - Moderate: sync −1.5 (−77), blank −0.64 (−33), white +1.5 (+77). Picture +0.8 dB, sync
    depth +3.9 dB.
  - Wide: sync −1.875 (−96), blank −0.80 (−41), white +1.875 (+96). Picture +2.8 dB, sync
    depth +5.8 dB, 3.75 MHz p-p.
- **Effect:** for our RX the images are filtered or alias onto the signal, so wider is simply
  better until the RX filter edge. For goggles it is a trade against item 5.
- **Test:** one run per mapping at 20 MS/s; `rev/a14.py` for noise on black, `rev/a9.py` for
  image levels.

### 5. Judge the signal the way goggles will see it
- **Mechanism [H, from theory]:** the phase steps instantly every 200 ns, so a wide
  discriminator (goggles' IF is about 20 MHz) outputs the video plus a 5 MHz ripple locked to
  the pixel clock. With an image at −9.5 dB the ripple is about 3.7 MHz p-p against 2.5 MHz of
  video. kepyur's 3 MHz luma filter removes most of it; goggles pass baseband to beyond 6 MHz
  (audio subcarriers), so their sync separator and display see it. This is the largest unknown
  for real goggles, larger than the grain.
- **Change (analysis only):** add a goggles-like demod to the bench: no channel filter, 20 MHz
  wide, video low-pass at 5–6 MHz, then sync detection.
- **Test:** on vid3.cs16 today; then per mapping from item 4. If the ripple breaks sync, the
  fixes are item 3 (faster clock) or less deviation, not more.

### 6. A channel filter in front of the discriminator (decoder side)
- **Mechanism [M]:** ±2.6 MHz before the discriminator gives +2.8 dB and removes almost all
  clicks (17172 → 15 outliers).
- **Change:** in the scratch `kpdec`, low-pass the shifted IQ before `fe.feed`. For the studio
  (separate repo) the width would have to follow the detected deviation, since a real VTX needs
  about ±8 MHz; propose it there, do not hard-code it.
- **Effect:** bench picture only; goggles have their own IF filter.
- **Test:** `rev/a14.py` already shows it; decode with the filter and compare frames.

### 7. Trim the carrier null with RX feedback
- **Mechanism [M]:** the residual carrier is −21.8 dBc. It beats with the FM signal at the
  instantaneous frequency: about 40 kHz rms ripple on black and 70 kHz rms on white, inside the
  luma band, at a phase that changes line to line, so it looks like texture. That is 12 % of
  the noise power on black and roughly 30 % on white.
- **Cause [S]:** the centre (I0, Q0) is whatever the LOK left in RF 0x58 at bring-up
  (`wsdr_txprobe.cpp:1248-1249`; it was 14 on one run and 15 on another), not a measured null.
- **Change:** the 256 table points are rounded one by one, so the centre can be offset by
  fractions of a code. Add `--lok-di/--lok-dq`, minimise the carrier line seen by the RX.
- **Effect:** about 0.5 dB on black, 1.5 dB on white, and the texture goes. More important
  after a power increase, when thermal noise no longer hides it.
- **Test:** `fwlok --lok-n 16`, step the offset over ±2 codes in 0.5 steps, read the line at
  the LO in `rev/a9.py` style. Recheck when warm; the leak drifts.

### 8. A clean channel
- **Mechanism [M]:** an AP beacons on ch 161 every 102.4 ms at about our level.
- **Change:** another allowed channel without an AP, or the cabled bench.
- **Effect:** removes the 2–6 line tears (about 1.5 per second that hit picture lines).
  More power (item 2) also wins this by capture effect.
- **Test:** `rev/a6.py` lists the events; they should vanish.

### 9. Equal line lengths and NTSC line rate
- See section 2. Effect: studio auto-detects NTSC; removes 6.6 µs of line-phase slip per field.
- **Likely cause of the 0.30 µs [H]:** the store only blocks while the previous write is in
  flight, so run-boundary code normally hides in the 200 ns; after a pixel run something takes
  longer, probably data-cache refills (the 256 frame-buffer bytes evict the header or run-list
  lines). Check by reading data through uncached KSEG1 (0xA020xxxx) or by moving the frame
  buffer, and by timing 240 picture lines against 240 blank lines with the µs counter.
- **Test:** `rev/a5.py` prints both line classes.

### 10. Interlace (262.5 lines)
- See section 2 item 3. No SNR effect. It doubles vertical resolution only if there were
  240 distinct rows, and 256 × 240 bytes does not fit in DMEM, so the real gains are standard
  conformance and woven-frame decoding. Do it after items 1–9.

### Not worth doing now
- **Per-point calibrated circle, dithering:** [M] the opposite sideband and all quantisation
  spurs are already below −36 dBc; the predicted quantisation noise is about 23 kHz rms against
  110–150 kHz thermal. Revisit only after +15 dB of power.
- **Larger radius alone:** limited to 14 by I0 = 14 on path B; an off-centre circle adds
  carrier. Only via 0x58[6:4] (item 2).
- **Pre-emphasis:** it trades low-frequency deviation for high, and we have no deviation to
  spare. Whether goggles de-emphasise is not established here (the studio tests treat
  pre-emphasised VTXs as one variant, `tests/test_core.cpp:1327`, `:1523`); kepyur does not.
- **Images on purpose:** the lines at f ± 5 MHz move with the wanted line, so they add no
  deviation; a capture-effect receiver follows the strongest line, which flips sign past
  ±2.5 MHz.
- **Two paths interleaved:** [H] with a shared 200 ns bus each path gets 2.5 MS/s and the
  summed spectrum has the same relative image; it also needs the two antennas phase-aligned at
  the receiver. Only worth a look if the benchmark in item 3 shows the ports are independent.
- **Colour burst:** 3.58 MHz is above the 2.5 MHz Nyquist of a 5 MS/s update. Conceivable at
  10 MS/s with host-computed steps, but the subcarrier must be right to about 100 ppm and the
  write rate measured −69 ppm from nominal, so it needs calibration. Black and white is fine
  for goggles.
- **IGI 0x50 giving 77 %:** [H] ADC clipping (the signal is only about 94 LSB rms of 2047 at
  IGI 0x30, so +32 steps may clip if a step is 1 dB). Check the sample histogram of that
  capture if it still exists; otherwise stay at 0x30.

## 4. Is there a better TX path?

- **No true-IQ path is known.** [S] `tx_research/LOG.md` and `fm-register-research.md` closed
  the NCTL tone (one-shot), the 0x914 modes (a comb, not steerable cleanly), the CFIR (needs TX
  samples) and synth/crystal words (inside the PLL, slow). Nothing read for this review
  reopens them.
- **OFDM payload emulation** (the BlueFi/WEBee idea: choose 802.11 payload bits so the OFDM
  symbols approximate the wanted waveform) would give full PA power and 20 MHz of bandwidth.
  [H] Poor fit for video: each 4 µs symbol repeats 0.4–0.8 µs as cyclic prefix, so 10–20 % of
  every line is wrong, in 16 stripes per line, and there is a preamble gap between packets.
  It worked for 1 MHz GFSK because that signal barely changes in 0.8 µs. Not recommended.
- **So the IDAC rotation stays**, and its two real limits are power (item 2) and the 200 ns
  write (item 3). Those two experiments decide how far this can go.

## 5. Suggested order

1. Item 1 (no polling) and item 9 (316-sample picture lines): host-only edits, one run.
2. Item 2 gain sweep and item 3 clock benchmark: four short runs, they set the ceiling.
3. Item 7 null trim, then item 4 mapping, judged with items 5 and 6.
4. Item 10 interlace, then goggles.

## 6. Caveats

- All measurements are from one 3.9 s capture at 1 m, radiated, with ambient Wi-Fi.
- The goggles statements (IF width, baseband to 6 MHz, sync separator behaviour, AGC range) are
  general knowledge of analog FPV receivers, not measured here.
- An early version of my demod script duplicated 128 samples per 200 ms chunk and produced a
  false 200 ms artefact; it was fixed and all numbers above are from the corrected run.
