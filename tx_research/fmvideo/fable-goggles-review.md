# 8812BU FM video: one signal for goggles and for studio?

Date 2026-12-10. Model and reasoning only: no hardware, no `wsdr_*` binary, no repo edit except this file.
Scratch: `/tmp/claude-1000/s/374296351438/scratchpad/fable3/` (`x1.py`, `x2.py` studio sweeps on the earlier
`vidsim` + kepyur chain; `gog.py`, `g2.py`..`g4.py` a goggles-like analog receiver; `hw/` four test fields).

Tags: **[M]** measured in the model, **[S]** read in source, **[H]** inference. No goggle statement is verified.

## Answer in short

1. **At the transmitter it is inherent.** One phase step per 200 ns makes the instantaneous frequency an
   impulse train, whose spectrum repeats every 5 MHz. The 5 MHz ripple on any level is therefore twice that
   level's distance from the carrier, whatever the step sequence, deviation or IDAC circle [M]. The only
   transmit knob is which level sits on the carrier. Goggles need the sync there; a decoder without a 5 MHz
   filter wants mid-grey there. No level map satisfies both.
2. **Best of both is available at the receiver we own.** A 5 MHz notch on kepyur's discriminator output
   (one biquad, already prototyped as `KP_N5` in `kpcol3`) brings the goggles signal back to the old picture in
   the model: saturation x0.53 to x0.72, grey texture 0.090 to 0.032, PSNR 7.9 to 12.4 dB (old signal, stock
   decoder: x0.73, 0.033, 11.7 dB) [M]. The transmitter stays as the goggles like it.
3. **Studio's grain with the sync on the carrier is the ripple and nothing else** [M]: not the IDAC circle,
   not the lower deviation, not thermal noise, not the tip at 0 Hz.
4. **Small transmit-side trims are worth four bursts** (section 4), but the model says they buy studio at most
   1 dB without the notch. If the notch is not wanted, `--mid-grey` per receiver is the honest answer.

## 1. Why studio is grainier with the sync on the carrier [M]

Bars, `--G 1.3 --width 258 --share 2 --lines 230`, vidsim, kepyur stock, 1.5 s. Metrics as in
fable-quality-review.md (texture and noise are rms, black to white = 1).

| Signal | CNR | sat | tex_gry (static) | noise_gry (thermal) | PSNR | clipped | burst_err |
|---|---|---|---|---|---|---|---|
| zero 30, dev 2.5 (old) | none | x0.73 | 0.033 | 0.014 | 11.8 | 33 % | 0.18 |
| zero -40, dev 2.2 (new) | none | x0.53 | 0.091 | 0.027 | 7.9 | 54 % | 0.15 |
| new, ideal circle (no code rounding) | none | x0.53 | 0.091 | 0.027 | 7.9 | 54 % | 0.15 |
| zero 30, dev 2.2 (deviation alone) | 26 | x0.72 | 0.033 | 0.025 | 11.6 | 33 % | 0.18 |
| old | 26 | x0.73 | 0.033 | 0.021 | 11.7 | 33 % | 0.18 |
| new | 26 | x0.53 | 0.090 | 0.033 | 7.9 | 54 % | 0.16 |
| new, decoder 5 MHz notch | 26 | x0.72 | 0.032 | 0.023 | 12.4 | 27 % | 0.10 |

- **The damage is there with no noise at all**, so it is deterministic. It is a static pattern (tex_gry x2.8),
  and the "noise" figure rises without noise too: the pattern beats with the frame grid.
- **Ripple, by elimination.** White sits 140 IRE from the carrier instead of 70, so its ripple doubles: about
  +-4.8 MHz on a 1.57 MHz black-to-white range. kepyur's 3 MHz luma filter leaves about -18 dB of it and the
  chroma filter passes 45 %. The excursions hit the decoder's 0..1 clamp (54 % of pixels), which is what
  washes the colour out. A 5 MHz notch alone restores everything.
- **Circle quantisation: none.** An ideal circle gives the same numbers to three digits.
- **Deviation 2.5 to 2.2: thermal only**, noise_gry 0.021 to 0.025 (+1.5 dB); texture and saturation unchanged.
- **Tip at 0 Hz: harmless.** kepyur measures tip and blank after its filters; lock is 96.6 % in every row.
- **Model against hardware:** the model says x0.53, the bench x0.36. Something on the chip adds to it. One
  candidate [H]: at 112..125 steps per write the IDAC vector jumps almost across the circle, the envelope
  collapses between writes (table in section 2), and any IDAC settling error lands where the signal is
  weakest. vidsim has an ideal IDAC.

## 2. What a goggles-like receiver sees [M for the model, H for its relevance]

Model (`gog.py`): the step stream on the rounded circle at 80 MS/s, 20 MHz IF, limiter and discriminator,
5th-order video low-pass, then a sync path with its own RC.

**Composite video out of a 5 MHz video filter, in IRE (`g2.png`):**

| Signal | Sync tip | Back porch (approx.) | Picture (bars) |
|---|---|---|---|
| zero 30 (old) | -141 .. +64 | -105 .. +50 | -107 .. +225 |
| zero -20 | -75 .. -9 | -49 .. +30 | -88 .. +295 |
| zero -40 (new) | -40.5 .. -39.8 | -73 .. +55 | -114 .. +324 |

- With mid-grey on the carrier the sync tip itself swings through 200 IRE at 5 MHz. A sync-tip clamp catches
  the troughs and the slicer chatters on the tip: no lock, as seen.
- With the sync on the carrier the tip is flat, but everything else dips below it 5 million times a second.
  The goggles can only lock because their sync path has its own low-pass.

**Slicing window** (lowest porch or picture level minus highest tip level, IRE; positive = a threshold exists),
video filter 5 MHz, by sync-path RC:

| Sync RC | zero 30 | zero 0 | zero -20 | zero -30 | zero -40 | zero -40 B/W dev 2.3 | zero 0 B/W dev 3.4 |
|---|---|---|---|---|---|---|---|
| none | -170 | -87 | -79 | -77 | -74 | -61 | -69 |
| 2 MHz | -57 | -25 | -3 | +3 | 0 | 0 | +15 |
| 1 MHz | -17 | +1 | +9 | +10 | +10 | +22 | +27 |
| 0.5 MHz | +10 | +18 | +23 | +21 | +18 | +24 | +33 |

- The order matches the bench for colour: 30 fails, 0 is marginal, -40 works with a thin margin (10 of 40 IRE).
- **The margin is the same from -40 to -20**, and it does not depend on deviation (all levels and ripples scale
  together). That fits "narrowing the deviation did not change the tearing".
- In colour the window is set by the 1.42 MHz alias of the burst and of saturated chroma, which a sync RC
  passes. B/W has twice the window, yet the owner saw tearing in B/W too. So the tearing is probably not a
  level problem at all [H]. Candidate: the AP beacon on ch 161 every 102.4 ms (fable-vid-review.md section 8),
  which also costs studio lines. **Eye check: beacon tears wander down the screen about ten times a second;
  ripple tears sit still on the picture content.**
- **The model fails on one bench result:** B/W with blanking on the carrier at dev 3.4 has the widest window
  but lost lock. Its white is 124 steps per write, which the next table explains.

**Large steps** (constant step, 20 MHz IF, `g4.py`):

| Step per write | Nominal MHz | Envelope minimum | Ideal discriminator, CNR 15 dB | Quadrature detector (25 ns) |
|---|---|---|---|---|
| 32 (blank, new) | 0.63 | 0.92 | 0.63 | 0.61 |
| 64 | 1.25 | 0.69 | 1.25 | 1.12 |
| 90 (old sync tip) | 1.76 | 0.41 | 1.76 | 1.33 |
| 100 | 1.95 | 0.31 | 1.94 | 1.30 |
| 112 (white, new) | 2.19 | 0.17 | 1.88 | 1.16 |
| 120 | 2.34 | 0.07 | 1.24 | 0.98 |
| 124 (colour peaks; white at dev 3.4) | 2.42 | 0.02 | 0.68 | 0.86 |

- Past about 90 steps (127 degrees) the vector cuts across the circle: the envelope falls to 0.17 on white and
  to nothing at 124. A real limiter-discriminator then either clicks (noise picks the direction) or, if its
  characteristic is sine-like, **folds back: brighter reads darker**. Whites that read as grey are a "faded"
  picture, and at dev 3.4 the white of the card read near sync level: blue screen. [H: the detector type in
  the goggles is unknown; the envelope figures are geometry.]
- The new default puts 13 % of the bar card's samples above 100 steps, peak 123.

## 3. Ideas that cannot work

| Idea | Why not |
|---|---|
| Step patterns, dither (+a, -a), uneven steps | The frequency is an impulse train at 5 MS/s; its spectrum is periodic, so the 5 MHz line always equals twice the local mean. Checked: steps 56+-0 / +-20 / +-56 give a 5 MHz line of 2.15 / 2.15 / 2.14 MHz and add a 2.5 MHz line of 0 / 0.77 / 2.18 MHz, inside the video band [M] |
| Different carrier level for sync and for picture | That is a DC shift between two parts of one FM signal: the same thing as moving the levels |
| Compressed sync (tip on carrier, sync only 20 IRE deep) | Equal to zero -20 for the picture, but kepyur and most video chips scale the picture by sync depth: twice too bright. Non-standard for no gain over zero -20 |
| Pre-emphasis | It raises the high-frequency steps; the ripple follows the instantaneous level, which gets larger, not smaller |
| Lower deviation | Ripple and levels scale together (rows "new" and "dev 1.8" in `x2.py` differ only in thermal noise) |
| Better circle, larger radius | Phase-only effect; the ideal circle changes nothing (section 1). The null at I 15 caps the radius at about 15 anyway |
| Chip headroom | Nothing new. Write rate, clock select and the two LSSI ports sharing one bus are closed in fable-speed-review.md. I and Q travel in one word, so they cannot be written at different instants |

## 4. Ranked proposals

| # | Proposal | Physical argument | Model [M] | Hardware test |
|---|---|---|---|---|
| 1 | **5 MHz notch in studio's decoder** (discriminator output, Q 4; `KP_N5` in `fable2/kp3/video.cpp` lines 73-74). Transmitter unchanged | The ripple is a single line at the write clock; the decoder can remove what no transmit map can | New signal: sat x0.53 to x0.72, tex_gry 0.090 to 0.032, PSNR 7.9 to 12.4 (bars), 8.2 to 13.6 (photo). At CNR 20 / 14: 7.8 to 11.9 / 7.6 to 10.5. It also helps the old signal (11.7 to 13.0) | No goggles needed. One 6 s capture of the current default, decoded twice: `kpcol3 F 20e6 -64e3 OUT 1 0` with and without `KP_N5=5.0`, then `huemeas.py`. Expect sat about x0.36 to about x0.7 |
| 2 | **Keep `--mid-grey` as the per-receiver switch** (as now) | The inherent answer if the decoder is left alone | - | None |
| 3 | **Peak step at or below about 95**: dev 1.7 at zero -40, in the goggles profile only | Above 90 steps the envelope collapses and a real discriminator clicks or folds. Costs studio 2 dB of thermal noise, nothing else | Studio at dev 1.8: all metrics equal to dev 2.2 except noise_gry 0.033 to 0.036 | Burst 4 against burst 1: are whites brighter and colours stronger in the goggles? If yes, the fold is real and 1.7 is the better goggles default |
| 4 | **Zero at -30** (not -20) | Halves nothing, but takes 10 IRE of ripple off every picture level and 8 steps off the peak for 10 IRE of ripple on the tip | Slicing window unchanged (+10 IRE). Studio stock: PSNR 7.9 to 8.3, burst_err 0.16 to 0.12; with the notch: no difference | Bursts 2 and 3 against burst 1: does the lock hold, does the tearing change? If the tearing is unchanged at all three, it is not a level problem (beacons) |
| 5 | **Burst gain below chroma gain** (`--Gb 1.0` with `--G 1.3`; one line in `line()`), only together with #1 | Every burst-referenced decoder scales chroma by 1 / burst: +2.3 dB saturation in studio and in goggles | With notch: sat x0.72 to x0.86, PSNR 12.4 to 12.7, burst_err 0.10 to 0.14. Without notch it hurts (7.9 to 7.5) | After #1 is in: one burst, judge saturation on the goggles |

Zero -20 is listed in the test only to find the edge. It should not become a default: during a frame copy the
output holds 0 Hz, which at zero -20 is exactly the slicing level (section 5).

**The four bursts** (colour card, gain 20, 10 s each; fields ready in
`/tmp/claude-1000/s/374296351438/scratchpad/fable3/hw/`, made with the repo's `colour_field.py`
`--G 1.3 --width 258 --lines 230 --share 2`):

| Burst | File | zero | dev | Peak step | Look for |
|---|---|---|---|---|---|
| 1 | `t1_zm40_d22.vidb` | -40 | 2.2 | 123 | Reference. Do the tears wander (beacons) or sit still? Capture this one for proposal 1 |
| 2 | `t2_zm30_d22.vidb` | -30 | 2.2 | 115 | Lock, tearing against burst 1 |
| 3 | `t3_zm20_d22.vidb` | -20 | 2.2 | 107 | Lock at all? Tearing |
| 4 | `t4_zm40_d17.vidb` | -40 | 1.7 | 95 | Brighter whites, stronger colour than burst 1? |

**Notch caveats for studio.** A 5 MHz, Q 4 notch is 3 dB down at about 4.4 MHz, so it must not run on PAL
(4.43 MHz chroma). On NTSC it shifts burst and chroma alike (hue +0.6 degrees in the model). Make it a tap
option or NTSC-only, not a default for every signal: a real VTX has no 5 MHz line.

## 5. Frame copies in goggles mode (coordinator's note)

- **What happens [S]:** `cwait` in `src/fw/txvid8822b.S` polls the DDMA control word and writes nothing, so the
  output holds 0 Hz for about 1085 us. With the sync on the carrier that is 17 lines of continuous sync level
  at lines 10-27, right after the real vertical sync: a second, six times longer vertical pulse. At 60 frames/s
  every field has one.
- **Rotating the vector during the wait** is probably not available: the README says the DDMA stalls the CPU
  for the whole copy. If the poll loop does run, its write rate is not the sample clock, so the level would be
  approximate; it is a firmware change to measure first.
- **Cheapest fix [H]: let the hold be the vertical sync.** In goggles mode start the field loop at line 4, the
  first broad-pulse line, instead of line 10, and keep the picture at line 28. A copy field then has one long
  vertical pulse (lines 4-21) whose leading edge is where the normal one is, and lines 22-27 are six ordinary
  blank lines for the line PLL to recover on before the picture, which today it does not get. Composer only:
  loop start, `RESUME`, `SLOT`. The start line becomes mode-dependent, because in `--mid-grey` the hold is
  grey and must stay out of the vertical sync.
- **Risk:** a receiver that times the field from the end of the vertical pulse would jump 14 lines between
  copy and non-copy fields at 30 frames/s. At 60 frames/s all fields are equal. One 10 s burst at each rate
  answers it.
- **Interaction with section 4:** this only works with the tip at 0 Hz or close. At zero -30 the hold sits a
  quarter of the way up the sync; at -20 it sits on the threshold. Another reason to stay at -40 or -30.

## 6. Facts and guesses

- **Measured in the model:** sections 1 and 3, the studio columns of section 4, the waveform ranges, slicing
  windows and large-step table of section 2.
- **Inferred:** every statement about what goggles do with those waveforms; beacons as the cause of the
  tearing; the fold as the cause of faded colour and of the blue screen at dev 3.4; the copy-slot fix.
- **Not explained:** hardware saturation x0.36 against the model's x0.53.
- **Not done:** any hardware run; the notch on a real capture (no capture of the new default was left on disk).

## Outcome on hardware (2026-12-10, added after the review)
- Proposal 1 (5 MHz notch in the decoder), on captures: saturation x0.51 -> x0.67 on the goggles signal,
  x0.65 -> x0.66 on mid-grey (`results/notch-compare.png`).
- Goggles, numbered bursts: the default (zero -40, dev 2.2) was the best overall; zero -30 and dev 1.7 were
  no better; zero -20 lost the colour. Loop start at line 4 at 60 frames/s judders a lot; at 30 frames/s it
  is ok but no better.
