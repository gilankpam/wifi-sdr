# 8812BU NTSC colour: why saturation is compressed, and what to do

Date 2026-12-10. Read-only: no hardware, no `wsdr_*` binary, no repo edit. I analysed the
existing model outputs (`col/sim-*.cs16`), the hardware captures (`col/cap-n1.cs16`,
`col/cap-n2.cs16`) and the decoded frames. Scripts: `/tmp/claude-1000/s/374296351438/scratchpad/rev2/`
(`c1.py` clamp prediction, `c2.py` burst/bar/alias amplitudes, `c3.py` edge timing).

Tags: **[M]** measured here in the model or the captures, **[S]** read in source,
**[H]** inference or guess.

## Answer in short

The chroma channel is linear. The loss is in the luma channel: sampling the composite at
5 MS/s puts a copy of the chroma at 5 − 3.58 = **1.42 MHz**, as large as the chroma itself.
kepyur's luma path (3 MHz low-pass plus a notch at 3.58 MHz) lets it through, so luma swings
far below black and above white, and the 0..255 clamp in the RGB conversion cuts it. Averaged
over a bar, the clamped RGB has less colour difference and more brightness. Nothing in the
FM, the discriminator, the burst window or the U/V scaling is at fault.

## 1. The cause, quantified

### 1.1 Chroma against burst is linear [M]

`rev2/c2.py` demodulates as kepyur does (plain discriminator at 20 MS/s), mixes by 3.579528 MHz,
low-passes at 1.2 MHz, and compares the amplitude in the middle of each bar with the burst
amplitude (kepyur's 6.0–7.8 µs window). A linear system gives 92.5·c/20, independent of G.

| Source | Yellow | Cyan | Green | Magenta | Red | Blue |
|---|---|---|---|---|---|---|
| Model G=1 | ×1.38 | ×1.11 | ×1.09 | ×1.07 | ×1.07 | ×1.11 |
| Model G=2 (n2) | ×1.12 | ×1.07 | ×1.06 | ×1.06 | ×1.06 | ×1.07 |
| Model G=3 | ×1.11 | ×1.04 | ×1.07 | ×1.08 | ×1.09 | ×1.07 |
| Model G=1, no RX filter | ×1.40 | ×1.10 | ×1.08 | ×1.04 | ×1.04 | ×1.09 |
| Hardware cap-n2 | ×1.15 | ×1.07 | ×1.03 | ×1.33 | ×1.20 | ×1.09 |

- There is no compression with G. The ratio is a few percent **high**, because the burst
  reads about 11 % low (638 kHz at G=2 against 714 kHz nominal): the 1.2 MHz filter has not
  fully risen over a 2.4 µs burst.
- The yellow figure at G=1 is inflated by leakage from the white/yellow edge into my window;
  ignore it.

### 1.2 The 1.42 MHz alias is as large as the chroma [M]

Same script: the amplitude at 1.42 MHz divided by the amplitude at 3.58 MHz is 1.00 without
the RX filter and 1.03–1.11 with it, on every bar, in the model and on hardware.

This is forced, not an accident of the encoder. A 3.58 MHz tone written as one value per 200 ns
is the same list of numbers as a 1.42 MHz tone, and a phase that steps once per write turns
both into equal components of the instantaneous frequency. [H, from theory; M agrees]

### 1.3 Luma leaves the black-to-white range [M]

Luma after a 3 MHz low-pass, in MHz of discriminator output. Sync tip is −1.25, blanking
−0.53, 75 % white +0.84, so the displayable range is roughly −0.45 to +1.25.

| Bar (model) | Mean | Min / max at G=1 | Min / max at G=2 | Min / max at G=3 |
|---|---|---|---|---|
| Cyan | +0.47 | −0.53 / +1.54 | −1.53 / +2.60 | −3.53 / +3.46 |
| Red | −0.03 | −1.08 / +1.01 | −2.10 / +2.04 | −3.18 / +3.12 |
| Blue | −0.26 | −1.03 / +0.45 | −1.74 / +1.16 | −2.47 / +1.89 |

- The **means are correct** (red −0.03 MHz is exactly 28 IRE). The lift is not in the signal.
- At G=2 red swings ±2 MHz around −0.03, more than the whole sync-to-white span.
- Hardware cap-n2 shows the same: red −2.58 / +2.24, cyan −1.56 / +2.56.

### 1.4 The clamp alone reproduces the numbers [M, by calculation]

`rev2/c1.py`: for each bar take Y + G·c·sin θ (the alias, at the chroma's own amplitude), add
the correct U/V, clamp R, G, B to 0..1 as `draw_line` does (`video.cpp`, the `q()` lambda),
average over θ, and run `huemeas.py`'s formula on the mean.

| G | Predicted sat (alias gain 1.0 / 0.95) | Measured (huemeas) | Predicted red Y | Measured red Y | Predicted blue Y | Measured blue Y |
|---|---|---|---|---|---|---|
| 1 | ×0.78 / ×0.79 | ×0.77 | 0.32 | – | 0.18 | 0.22 |
| 2 | ×0.46 / ×0.49 | ×0.54 (model), ×0.52–0.55 (hardware) | 0.39 | 0.39–0.42 | 0.26 | 0.28 |
| 3 | ×0.28 / ×0.30 | ×0.32 | 0.43 | – | 0.35 | 0.35 |

- No free parameter was fitted. The 0.95 is the notch's skirt at 1.42 MHz (Q 1.5 at 3.58 MHz).
- The remaining gap at G=2 (0.49 against 0.54) is about the +7 % the burst under-reading adds.
- The clamp also explains the small G-dependent hue drift in the model (−2.6°, −5.4°, −8.6°
  for G = 1, 2, 3): the three channels clip unequally.

### 1.5 The candidates you listed

| Candidate | Verdict |
|---|---|
| Held-phase FM at 5 MS/s, 3.58 being the image of the 1.42 alias | The alias is the cause, but through luma. The 3.58 MHz component itself comes out at the right size. [M] |
| Discriminator response to a staircase phase | Not a factor. Chroma/burst is flat from G=1 to G=3, with and without the RX filter. [M] |
| kepyur's burst window and averaging | A small effect in the other direction: burst reads 11 % low, so saturation would be about 7 % high. [M] |
| U/V convention or scaling in colcomp2 | Correct. Hue is right and the linear ratio matches 92.5·c/20; kepyur's `k_uv = 0.215/mag` is 20/92.5. [M, S] |

## 2. Fixes

### What cannot work
**No encoding at 5 MS/s removes the alias for a limiter-discriminator receiver.** [H, from
theory] I checked the general case, including writing points off the circle (amplitude as
well as phase): for any complex sequence held at 5 MS/s, the discriminator's components at
1.42 and 3.58 MHz have equal magnitude. So "encode chroma so the 3.58 image comes out linear"
has nothing to gain; it already is linear, and the 1.42 copy always comes with it.

### What does work, in order

1. **Lower G to about 0.4–0.5.** The decoder normalises by the burst, so saturation stays
   correct while the alias shrinks with G. Predicted by `c1.py`-style calculation:

   | G | Saturation | Red Y lift | Stripe amplitude on red (of black-to-white) |
   |---|---|---|---|
   | 0.35 | ×0.94 | +0.04 | 16 % |
   | 0.5 | ×0.92 | +0.05 | 23 % |
   | 1 | ×0.79 | +0.09 | 45 % |
   | 2 | ×0.49 | +0.15 | 90 % |

   - Cost: chroma SNR falls with G (6 dB from 1 to 0.5), and FM noise is highest at 3.58 MHz.
   - Floor: kepyur's colour killer needs burst amplitude above 0.08 × sync depth
     (`video.cpp`, `burst()`), which is G of about 0.32. Stay at 0.4 or above.
   - Scaling burst and picture differently only moves the displayed saturation by Gp/Gb; it
     does not reduce clipping. Not worth a separate knob.
2. **A 1.42 MHz notch in the bench decoder's luma** (beside the existing 3.58 MHz one).
   Removes the stripes and the clamp for our judge, so G can go back up for chroma SNR. It
   costs luma detail around 1.42 MHz. It is a bench aid only: goggles will not have it.
3. **Keep source luma away from 1.42 MHz in colour mode.** Luma detail at 1.42 MHz is
   indistinguishable from chroma at 3.58 MHz and will decode as false colour. Low-pass luma
   to about 1 MHz, or notch 1.42 ± 0.3 MHz, in `colcomp2.py`. `--uvlp` at about 0.5 MHz does
   the same for chroma edges.
4. **A 10 MS/s write rate** would put the alias at 6.42 MHz, outside luma, and is the only
   real cure. It depends on the `CPU_CLK_SEL` experiment from the first review; I did not
   parse `col/clk*.jsonl`, so I do not know its outcome.
5. **Make the stripes cancel between fields** (speculative). [H] The alias phase advances by
   about −42° per line and 77° per field today, so the stripes crawl diagonally at about
   13 Hz. Extra run switches in the vertical interval (one pixel→pixel and three
   const/pixel pairs add 0.27 cycle) would bring the step to about 175° per field, so
   successive fields nearly cancel on screen. The clamp still acts per field, so combine it
   with item 1.

## 3. The hue model and `--bdelay`

- **The two hardware points agree with the subcarrier slope.** [M, from your figures]
  360° × 3.5795 MHz = 1288.6° per µs; 0.339 µs is 436.9°, i.e. 76.9° after wrapping, and you
  measured +19.5 − (−57.2) = 76.7°.
- **The null is at 0.324 µs.** 0.339 − 19.5/1288.6 = 0.3239, and from the other point
  57.2/1288.6 + one subcarrier period (0.2794) = 0.3238.
- **The model's null is at its own boundary cost.** [M] With 0.3375 µs in `vidsim.py` and
  (I assume) `--bdelay 0.339`, the model decodes at −2.6° (G=1), drifting with G because of
  the clamp. So kepyur adds no hue bias of its own beyond a few degrees.
- **So the hardware A→B switch costs about 0.324 µs, not 0.3375.** [H] The burst is in run A
  and the picture in run B, so hue error = fsc × (assumed − real A→B delay); 1° is 0.78 ns.
  0.3375 is the average of the two pixel→pixel switches in a line (313 writes + 0.6765 µs =
  63.2765 µs). An uneven split fits both facts: **A→B 0.324 µs, B→A 0.3525 µs**.
- **Yes, 0.324 makes sense:** it is within 4 % of the mean pixel→pixel cost, and the hue
  measurement is far more sensitive than the line-time measurement that gave 0.3375.
- **Independent check, weak.** [M] `c3.py` times sync edge → first white pixel of run B. The
  model reads 0.2125 µs against its true 0.3375 (the long hold biases the edge), hardware
  0.169–0.180 µs. Hardware is 33–44 ns shorter than the model, the right direction, but the
  hardware sync width also reads 20–27 ns off, so this cannot resolve 13 ns.
- **Suggested:** put 0.324 / 0.3525 in `vidsim.py` and default `--bdelay` to 0.324. To confirm
  on the chip, time one field of [A][B] lines against one where A and B swap lengths; if the
  split depends on run length or buffer address the totals will differ.

One unexplained observation: on hardware the white bar reads +0.76 MHz against +0.84 MHz in
the model, while tip and blanking match to 2 kHz (`c2.py`, `c3.py`). Positive offsets read
about 9 % low. I did not find the cause.

## 4. Will goggles or an NTSC decoder chip take this signal?

All [H]: general knowledge of composite decoders, nothing measured on one.

| Property | Ours | Assessment |
|---|---|---|
| Subcarrier | 3.579528 MHz (−17 Hz) | Fine. Colour PLLs pull a few hundred Hz. |
| Cycles per line | 226.5 | Fine. The half-cycle offset keeps the 180° flip per line, so comb filters work. 262 × 226.5 is a whole number, so every field has the same chroma phase, as game consoles do. |
| Line rate | 15 803.7 Hz (+0.44 %) | Fine for horizontal lock (chips take a few percent). |
| Field | 262 lines progressive, 60.32 Hz | Decoders accept "240p". A panel driven straight from decoder timing must tolerate +0.6 %. |
| Burst | 8.6 cycles from 5.4 µs, G × 40 IRE p-p | Standard at G=1. G = 0.4–0.5 is −6 to −8 dB, normally inside chroma AGC range. |
| Picture width | 47.2 µs starting about 11.7 µs after sync | Black borders of about 5 % each side. Harmless. |
| 1.42 MHz alias | G × chroma amplitude, in luma | **Visible as diagonal stripes on every coloured area**, about 75 across the picture, and it clips exactly as in kepyur. No decoder notches 1.42 MHz, and luma combs do not reach that low. Keep G ≤ 0.5. |
| Deviation | 2.5 MHz tip to white | **The main risk.** A real VTX swings about 8 MHz, so the video is about 10 dB low. Some decoder AGCs will recover it, some will show a dark or unstable picture. |
| 5 MHz hold ripple | from the 200 ns steps | Still the largest unknown (first review, item 5). Colour adds large per-write phase steps (up to about 146° at G=2 on cyan), which makes it worse and more click-prone. Another reason for a low G. |
| Chroma noise | FM noise rises with frequency | Colour will be the first thing to go at low signal. The bench CNR of 15 dB is marginal. |

**What has to change for a fair chance:** G at 0.4–0.5, `--bdelay 0.324`, luma kept below about
1 MHz in coloured areas, and more power. What cannot be fixed at 5 MS/s: the stripes (only
reduced), and the 2.5 MHz deviation. Both go away only with a faster write clock.

## 5. Facts and guesses

- **Measured in the model and captures:** chroma/burst linear at G = 1, 2, 3; alias equal to
  chroma; luma means correct and extremes far out of range; hardware matches the model; the
  clamp calculation reproduces saturation and lift at all three gains; the model's hue null
  sits at its boundary cost.
- **Taken from your hardware figures:** the two `--bdelay` hue points.
- **Inferred:** the uneven 0.324 / 0.3525 µs split; the proof that no 5 MS/s encoding removes
  the alias; the field-cancellation trick; every statement about goggles and decoder chips.
- **Not checked:** which `--bdelay` the `ds-*` and `d-n2` decodes used; the clock-select
  results; the cause of the 9 % low white on hardware.
