# 8812BU FM video: picture quality inside 5 MS/s, goggle compatibility, frame bytes

Date 2026-12-10. Model and reasoning only: no hardware, no `wsdr_*` binary, no repo edit except this file.
Scratch: `/tmp/claude-1000/s/374296351438/scratchpad/fable2/` (`cf2.py` = `colour_field.py` plus the options
tested here, `vidsim.py` with a selectable circle table, `kpcol2`/`kpcol3` decoders, `meas.py` metrics,
`e1.py`..`e9.py` sweeps, `spec.py`, `bph.py`, `circ.py`, `compare-photo.png`, `compare-bars.png`).

Tags: **[M]** measured in the model (vidsim + kepyur), **[S]** read in source, **[H]** inference or guess.
Nothing here was measured on the chip or on a real receiver.

## Answer in short

1. **Two artifacts dominate, and both are inherent to one phase step per 200 ns.** The known 1.42 MHz chroma
   alias, and a **5 MHz pixel-clock ripple** that was not counted before: in the discriminator output it is
   2.2 times the instantaneous offset from 0 Hz, i.e. +-1.87 MHz on 75 % white against 1.65 MHz black to white
   [M]. kepyur's 3 MHz luma filter and 1.2 MHz chroma filter pass part of it; that is the static texture on
   greys, the coloured grain on bright areas and most of the green tint on white.
2. **No composite pre-processing at the transmitter removes either** [M for the ones tried]. Chroma
   low-pass, luma notch at 1.42 MHz, luma low-pass, a separate burst gain and a better IDAC circle each
   changed the decoded picture by less than 0.5 dB. Clamp pre-compensation diverged.
3. **What does work at the transmitter: alternate the alias between fields.** Two 263-line fields with the
   second picture one line lower keep the subcarrier continuous and invert the alias on every screen line each
   field. Time-averaged texture on coloured areas falls from 0.177 to 0.031 rms (of black to white) and the
   time-averaged PSNR rises from 12.1 to 18.0 dB (bars) and 13.8 to 18.2 dB (photo). A single field is
   unchanged, so a screenshot shows no gain; an eye or a field-blending display does [M].
4. **What works at the bench decoder:** a 1.42 MHz notch in luma plus a 5 MHz notch on the discriminator
   output: saturation x0.73 to x0.98, per-frame PSNR 11.7 to 19.4 dB (bars), 13.4 to 20.6 dB (photo) [M].
   Goggles will not have these.
5. **Goggles:** the 5 MHz ripple is the largest risk, then the low deviation, then two unknowns nobody has
   measured (FM polarity, video de-emphasis). The copy slot is a smaller risk but shows as a grey band at the
   top on full-raster displays.
6. **Frame bytes:** delta updates do not pay for camera video. Splitting a frame into two 16 KB copies on
   successive fields does: the slot shrinks to 9 lines and hides in vertical blanking. True 525-line
   interlace would need both subcarrier signs per row, twice the picture memory: it hurts.

## 1. Picture quality inside 5 MS/s

### 1.1 Baseline and metrics [M]

All runs: `--width 258 --share 2 --lines 230`, bars card unless stated, vidsim at CNR 26 dB (about TX gain 20),
kepyur forced NTSC, no comb, 1.5-2 s. `meas.py` registers the decoded frames to the composer's `.card.png`.

- **sat, hue:** complex regression of decoded U/V on the card's, flat areas.
- **tex_col / tex_gry:** static pattern (rms, black to white = 1) left in the mean of all frames on flat
  coloured / grey areas. **tex_col_v2:** the same after averaging adjacent picture lines.
- **noise_gry:** frame-to-frame rms on grey. **psnr:** raw RGB per frame; **psnr_mean:** of the frame mean.

| Case | sat | hue | tex_col | tex_col_v2 | tex_gry | noise_gry | psnr | burst_err |
|---|---|---|---|---|---|---|---|---|
| Today, G 1.3, dev 2.5, zero 30 IRE | x0.73 | +1.5 deg | 0.216 | 0.034 | 0.033 | 0.021 | 11.7 | 0.18 |
| G 1.0 | x0.78 | +1.6 | 0.177 | 0.028 | 0.038 | 0.022 | 11.9 | 0.22 |
| G 0.8 (dev 3.0) | x0.82 | +2.3 | 0.147 | 0.026 | 0.048 | 0.023 | 11.5 | 0.28 |
| G 0.6 (dev 3.0) | x0.80 | +3.0 | 0.118 | 0.025 | 0.068 | 0.029 | 10.6 | 0.38 |

- The model's x0.73 matches the hardware x0.75 at gain 20 (README).
- The alias already alternates line to line (tex_col_v2 is 6 times smaller): the sample grid is line-locked
  and the subcarrier flips per line, so the alias flips too. It is a static diamond pattern, identical in
  every field. The earlier review's "-42 deg per line, crawling at 13 Hz" assumed a free-running grid and is
  wrong for this signal.
- Lower G shrinks the alias in proportion but chroma noise and burst error rise; at CNR 14 the colour killer
  trips at G 0.8 and below. G 1.0 is a fair point; G 1.3 to 1.0 is worth 0.2 dB, no more.

### 1.2 The 5 MHz ripple [M]

`spec.py`, discriminator output of the model at 20 MS/s, no noise, per bar:

| Bar | Mean (MHz) | 1.42 MHz | 3.58 MHz | 5.0 MHz | 6.42 MHz |
|---|---|---|---|---|---|
| White 75 % | +0.85 | 0.014 | 0.015 | **1.865** | 0.019 |
| Yellow | +0.70 | 0.66 | 0.63 | 1.51 | 0.59 |
| Cyan | +0.46 | 0.93 | 0.90 | 1.01 | 0.83 |
| Red | -0.03 | 0.93 | 0.91 | 0.07 | 0.80 |
| Blue | -0.26 | 0.66 | 0.63 | 0.58 | 0.58 |

- The 5 MHz line is 2.2 times the level's offset from 0 Hz. A phase that steps once per write makes the
  instantaneous frequency an impulse train; the ripple is its first harmonic. No step sequence avoids it.
- kepyur: the luma filter (3 MHz, 4th order) leaves about -18 dB of it; the chroma filter (1.2 MHz, 4th order)
  sees it 1.42 MHz off the subcarrier and passes 45 %. On white that is several times the burst amplitude,
  rotating at 1.42 MHz: coloured texture on bright greys and a tint after the clamp.
- It also sets the burst error. The back porch sits 30 IRE below the 0 Hz level, so the burst rides on a
  ripple whose phase is fixed to the line while the burst flips: burst_err is 0.08 with blank at 0 Hz, 0.22 at
  30 IRE, 0.38 at 45 IRE, and the colour killer trips near 50 IRE.
- Model against README: "what limits [grain] at gain 20 was not isolated". In the model, on white, the static
  ripple residue (tex_gry 0.033-0.038) is about twice the thermal noise at CNR 26 (0.018 after removing the
  no-noise floor of 0.013). This is a model result; the hardware check is a decode with the 5 MHz notch.

### 1.3 Ideas evaluated

| Idea | Result | Verdict |
|---|---|---|
| Chroma low-pass `--uvlp 0.6` | photo psnr 13.04 to 13.03, sat unchanged | No effect [M] |
| Luma notch at 1.42 +-0.3 MHz, luma low-pass 1.1 MHz | photo psnr within 0.02 dB | No effect; the alias of the picture's own chroma swamps cross-colour [M] |
| Separate burst gain (`--Gb`), G 1.0 / Gb 0.77 | sat x0.92, but clip 33 to 42 %, psnr -0.3 dB, burst_err 0.31 | Raises saturation only; taste, not quality [M] |
| Clamp pre-compensation (solve for the transmitted colour whose clamped mean is right) | Iteration diverged, steps hit +-127, decode lost | Dropped; many targets are unreachable [M] |
| Larger deviation, zero at 30 IRE | see 1.4 | Small gain, safe to 3.0-3.5 [M] |
| Moving the 0 Hz level (`--zero`) | see 1.4 | 30-40 IRE is the optimum; today's 30 is fine [M] |
| Better IDAC table: lattice point with the closest angle, radius 11-17 (rms phase error 1.19 to 0.43 deg) | No change in any picture metric; even an ideal circle only moves the no-noise floor 0.014 to 0.011 | Not worth doing, confirms the first review [M] |
| Sample phase against the subcarrier | The alias magnitude does not depend on it; the line-locked grid already gives the best pattern (line-alternating) | Nothing to gain [M/H] |
| Alias where the decoder notches it | The alias is fixed at 5 - 3.58 = 1.42 MHz. kepyur's 3.58 notch (Q 1.5) takes 0.4 dB there. NTSC-4.43 would put it at 0.57 MHz, worse | Impossible [H] |
| Alias cancellation between fields | see 1.5 | **Works** [M] |

### 1.4 Deviation and the 0 Hz level [M]

G 1.0, CNR 26 (psnr / tex_gry / burst_err / max |step|):

| zero (IRE) | dev 2.5 | dev 3.0 | dev 3.5 | dev 4.0 |
|---|---|---|---|---|
| 0  | 9.4 / 0.068 / 0.08 / 91 | 9.5 / 0.067 / 0.07 / 110 | 9.0 / 0.070 / 0.06 / 127 | 8.1 / 0.070 / 0.06 / 127 |
| 15 | 10.7 / 0.051 / 0.10 / 78 | 10.7 / 0.054 / 0.12 / 93 | 10.7 / 0.053 / 0.12 / 109 | 10.6 / 0.053 / 0.14 / 124 |
| 30 | 11.9 / 0.038 / 0.22 / 64 | 11.9 / 0.037 / 0.24 / 77 | 11.9 / 0.037 / 0.26 / 90 | 11.9 / 0.036 / 0.29 / 102 |
| 45 | 12.3 / 0.027 / 0.38 / 78 | 12.4 / 0.031 / 0.40 / 93 | 12.4 / 0.027 / 0.46 / 109 | lock 47 % |

Thermal noise on grey at zero 30 (noise_gry, CNR 20 / 14): dev 2.5 0.035 / 0.062, dev 3.0 0.031 / 0.054,
dev 3.5 0.029 / 0.049, dev 4.0 0.027 / 0.049 (lock falls to 93 % at CNR 14).

- Deviation buys thermal noise only, roughly in proportion (-2 dB at dev 3.5). The alias and the ripple scale
  with it, so at gain 20 the picture hardly changes.
- The limit is the sync tip, not the picture: at |step| near 127 the phase jumps almost half a turn and the
  direction is ambiguous. Tip at -2.0 MHz (step -102) still locks at CNR 20; tip at -2.3 MHz does not.
  Keep the tip step at 90 or below: **dev 3.5 at zero 30**, or dev 3.0 for margin (100 % yellow then peaks at
  step 111, not clipped).
- Moving zero up trades grey texture for burst error; above 45 IRE colour is lost. Moving it to blanking
  (clean burst, and the frozen copy slot would show as black) costs 2.4 dB of psnr. Leave it at 30.

### 1.5 Field-alternating alias (`--bob`) [M]

- **Why one line count works and the others do not.** A buffer holds one subcarrier sign. A buffer may only
  be shown at stream lines of its own parity, so the distance between two showings must be an even number of
  lines. A 263-line field flips the parity of every screen line, so in the second field each screen line must
  show a buffer of the other parity: the picture one line lower. Two such fields are 526 lines, even, so the
  run list repeats every two fields with nothing new in memory.
- **Effect.** On each screen line the chroma sign, and with it the alias, inverts every field.

| Case (CNR 26) | sat | tex_col (frame mean) | psnr per frame | psnr of the mean | lock | burst_err |
|---|---|---|---|---|---|---|
| Bars, G 1.3, today | x0.73 | 0.217 | 11.7 | 11.9 | 96.6 % | 0.18 |
| Bars, G 1.0 dev 3.0 `--bob` | x0.79 | 0.030 | 11.8 | **18.0** | 96.6 % | 0.24 |
| Photo, G 1.3, today | x0.61 | 0.212 | 13.4 | 13.6 | 96.6 % | 0.17 |
| Photo, G 1.0 dev 3.0 `--bob` | x0.63 | 0.028 | 13.5 | **18.2** | 96.6 % | 0.26 |
| Same two at CNR 14 (bars) | x0.68 / x0.74 | 0.212 / 0.029 | 10.9 / 11.0 | 12.1 / 17.5 | 96.6 % | 0.25 / 0.29 |

- kepyur decodes 263-line fields as NTSC colour with unchanged hue and lock.
- **Costs.** The picture moves one line (of 230) at 30 Hz: about one line of vertical blur and twitter on
  horizontal edges. The alias now flickers at 30 Hz at full amplitude (temporal rms 0.18 on colours); how
  visible that is on a given display is a guess [H]. Saturation and the lifted darks do not improve: the clamp
  acts per field. Field rate becomes 60.09 Hz, closer to 59.94. Frame copies: one loop start per two fields,
  so at most 30 updates per second.
- **Composer change** (in `cf2.py`, `--bob`): wrap the field loop in `field(off, shift, last)`, call
  `field(0, 0, 263); field(263, 1, 263)`; `line()` gets `l + off` for the subcarrier parity, the picture test
  uses `P0L + shift`. Run list 1052 words (+2.1 KB of DMEM, fits). `RESUME`, `SLOT`, `FILL` unchanged. The
  firmware must accept a 526-line run list [not checked in `txvid8822b.S`].

### 1.6 Bench decoder (studio), for the demo only [M]

`kpcol3` is kepyur with three optional filters (env `KP_NA`, `KP_N5`, `KP_CLP`):

| Decoder | sat | tex_col | tex_gry | psnr bars | psnr photo |
|---|---|---|---|---|---|
| Stock | x0.73 | 0.216 | 0.033 | 11.7 | 13.4 |
| + 5 MHz notch on the discriminator output (Q 4) | x0.74 | 0.219 | 0.021 | 13.0 | - |
| + 1.42 MHz notch in luma (Q 2.5) | x0.93 | 0.032 | 0.040 | 14.6 | - |
| + both | **x0.98** | 0.027 | 0.037 | **19.4** | **20.6** |
| + both + chroma low-pass 0.6 MHz | x1.10 | 0.026 | 0.033 | 18.2 | - |

White comes out white with both notches (`compare-photo.png`, right panel), so the green tint is ripple and
alias through the clamp, not a level error. These belong in a "this transmitter" profile, not in the general
decoder: a real VTX has neither artifact.

### 1.7 Recommended composer settings

`--G 1.0 --dev 3.0 --zero 30 --width 258 --share 2 --lines 230`, plus `--bob` for a display that is watched
rather than screenshotted. `--zero` is one line in `step()`: `(ire - a.zero)` in place of `(ire - 30.0)`.
Expect on hardware [H, from the model]: thermal grain about -1 dB, alias -2.3 dB, saturation x0.75 to about x0.8; with `--bob`
the visible stripes go on colours.

## 2. Goggles and real receivers

All [H] unless marked: general knowledge of analog receivers, no measurement on one.

| # | Property | Ours | Risk | Fix or test |
|---|---|---|---|---|
| 1 | 5 MHz ripple in the demodulated video | +-2.2 x offset from 0 Hz [M]: +-2.75 MHz on the sync tip, +-1.2 MHz on the back porch, +-1.9 MHz on 75 % white, against 1.65 MHz black to white | **High.** A receiver with 5-6 MHz video bandwidth passes most of it (a 5th-order 4.2 MHz filter still leaves 39 %). The back porch then dips below the mean sync tip. A sync separator or clamp without a low-pass in front may chatter or clamp to the ripple peaks. On screen: vertical lines at pixel pitch, lifted blacks after clipping | Cannot be removed at the transmitter. First goggle test: bars, look for sync and for the line pattern. A B/W card at 50 % grey (near 0 Hz) should look clean if this is the cause |
| 2 | Deviation | 2.5 MHz tip to white, real VTX about 8 MHz (studio docs) | **High.** Video is 10 dB low; a display AGC may not reach | `--dev 3.5` gives +2.9 dB. No more is available |
| 3 | FM polarity | Sync tip at the low frequency | **Unknown.** kepyur detects the sign; goggles do not. The studio docs list real transmitters' polarity as unmeasured | Add `--invert` (negate every step) and try both |
| 4 | Video de-emphasis | None sent | **Unknown.** If the receiver de-emphasises (CCIR 405 style, about 13 dB less gain at high frequencies), chroma and sync edges arrive weak: no colour, soft picture. If it does, pre-emphasis here would also cut the ripple, because the carrier would stay nearer 0 Hz | Send bars with and without a pre-emphasis shelf (`cf2.py --preemph -10` exists, untested) |
| 5 | 1.42 MHz alias | G x chroma, in luma | Medium. Visible diamond texture, and the washed colours kepyur shows | `--bob`, G 1.0 |
| 6 | Copy slot | 1.1 ms with no sync at the frozen level (30 IRE), lines 10-27, on fields with a frame update | Medium-low. Flywheels coast over 17 lines. But lines 22-27 are visible on a full-raster display (kepyur's first row is line 22 [S]): a grey band at the top flashing at the frame rate. The 0.4 us scatter of the first sync after the slot may bend the top lines on a fast H-PLL | Section 3: 16 KB copies end at line 19. Fixed filler count per copy length instead of a measured one, if the copy time is repeatable |
| 7 | Line and field timing | 63.2765 us (+0.44 %), 262 lines progressive, 60.32 Hz | Low. "240p" is widely accepted. A DVR at 59.94 Hz drops a field every 2.6 s | 263 lines (`--bob`) gives 60.09 Hz; 264 lines 59.86 Hz |
| 8 | Subcarrier | 3.579528 MHz, 226.5 cycles per line, same phase every field | Low. Decoders that test the fsc/fH ratio fall back from comb to notch, which is harmless here | - |
| 9 | Sync and burst | Sync 4.8 us, front porch 1.6 us, burst at 5.4 us, 8.6 cycles, 40 IRE p-p at G 1.0, setup 7.5 IRE, equalising and broad pulses present [S] | Low. Standard at G 1.0. Do not lower the burst separately below about -3 dB | - |
| 10 | Audio | No subcarrier. The chroma image at 6.42 MHz is 0.6-0.8 MHz of deviation on saturated colours [M], inside a 6.5 MHz sound IF | Cosmetic: buzz | Mute |
| 11 | Channel | ch 161 = 5805 MHz = Boscam A band channel 4 | - | Select A4 on the goggles |

Interlace does not help compatibility: receivers take 262-line progressive, and true interlace is not
available (section 3).

## 3. Moving pictures: bytes per frame

- **Delta updates: no for video** [M on one clip]. `testsrc2` at 15 fps: 92 of 116 buffers change by more
  than 2 steps per frame, and the changed ones span 107 buffers. The copy is one contiguous region, so nearly
  the whole frame goes anyway. Camera video with noise is worse. Worth having only for stills with an overlay.
- **Split the frame across two fields: yes** [H, from the README's timings]. Order the pinned buffers as all
  even-parity keys, then all odd-parity keys (`vidcomp.py`: sort `pins` by `(key % 2, key)`), and give each
  `.vidf` record an offset and a length. Each copy is 16 KB.
  - Copy 542 us = 8.6 lines: the slot ends at line 19, before the first visible line. `--slot-lines 9`
    returns 9 lines to the picture (239 lines) or removes the grey band.
  - Half the missing syncs, half the staging stall per field (about 31 lines instead of 62).
  - Motion is updated at twice the rate at half the vertical detail, as interlace does: 15 frames/s of bytes
    gives 30 half-updates/s. Moving edges show a two-line comb.
  - Host and file format only, if the firmware pads from the measured copy time as the README says.
- **Lower vertical resolution for motion: no.** `--share 4` leaves 58 distinct lines. Bytes cannot be shared
  horizontally in colour: the subcarrier is in every byte.
- **525-line interlace: hurts.** Every interlaced frame has an odd number of lines, so each row needs its
  buffer in both subcarrier signs within the four-field sequence: twice the memory and twice the bytes. A
  half-line field offset alone puts the reused buffers 90 deg off the subcarrier. The 263 + 263 scheme of
  1.5 is the only one that reuses the buffers, and it changes nothing in bytes per frame.

## 4. Other points

- **The earlier colour review's stripe-cancelling idea (extra run switches in the vertical interval) cannot
  work** [H]: the pattern is fixed by the buffer contents relative to sync, whatever the field length. Only
  showing the other-parity buffer changes it, which is what `--bob` does.
- **The grey ramp's bright end shows colour in every decode.** That is the ripple in the chroma channel, not
  noise. It is the quickest visual check of any ripple change.
- **Hue is +1.5 deg in the model** with the current boundary costs; nothing here changes it by more than 2 deg.
- **Model limits.** vidsim has an ideal IDAC, an ideal 9.2 MHz receive filter and white noise. It has no TX
  noise floor, no beacons and no stalls. The decoder is kepyur only. Every goggle statement is unverified.

## 5. Facts and guesses

- **Measured in the model:** all tables in section 1; the 5 MHz and 6.42 MHz amplitudes; burst error against
  the 0 Hz level; the null result for the circle table and the prefilters; `--bob` decoding and its numbers;
  the decoder notches; the changed-buffer count.
- **Inferred:** the visibility of 30 Hz alias flicker; everything about goggles; the two-copy scheme's
  timings; that the firmware takes a 526-line run list.
- **Not done:** any hardware run; a goggle-like wideband sync separator model; pre-emphasis; a stable clamp
  pre-compensation.
