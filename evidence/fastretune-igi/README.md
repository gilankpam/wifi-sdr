# Does devourer's FastRetune leave the 8822B's gain off? (2026-12-05, bench host)

The check for the drafted devourer issue (`notes/devourer-issue-fastretune-igi.md`), run against devourer's
own `FastRetune` with no wifi-sdr streamer in between.

**Answer: no.** From 2 ms after the hop to 100 ms, the floor after a `FastRetune` hop matches the floor after
a full `SetMonitorChannel` within capture noise. Only a capture taken right after the hop is off, by −3 to
−7 dB on ch 36 and up to +14 dB on ch 100: a settling transient, not a latched gain. The drafted fix (an IGI
toggle when 0x958 changes) does not remove that transient reliably. The 3.8 dB offset that lasted the whole
dwell was in wifi-sdr's live-hop replica of FastRetune's writes (`wsdr_hop --mode live`, branch
`fast-retune-probe`), which needs the toggle. devourer does not. The issue was not filed.

## Method

- `fastretune_igi_check.cpp`, a devourer test program (built in a devourer tree as `FastRetuneIgiCheck`,
  CMake entry under `DEVOURER_JAGUAR2`, linked like `tests/cca_gates_probe.cpp`).
- RTL8812BU on bus 8 (USB 3), `InitWrite`, 40 MHz, channels 36, 52, 100, 149 (offset 1).
  - `cfg.rx.igi = 0x30`: wifi-sdr's 30 dB, as in the probe.
  - `cfg.tuning.disable_cca = true`.
- Each pass runs the list twice: as a chain of `FastRetune` hops, then as a chain of full sets. Passes
  alternate which comes first.
- After each tune it waits `--settle-ms`, then takes one LA capture: path A ADC (`dma0`, port `0x880`),
  40 MS/s, manual trigger, 8192 samples.
- Floor: the median over bins of the 10th-percentile PSD (256-point Hann). Delta: the median floor after a
  hop minus after a full set, per channel.
- devourer: stock is upstream `33c5cdc`. Patched is the same plus `igi-toggle-on-agc-change.patch`.
- Raw lines are in `runs/`:
  - `igi_*` were taken before the settle option existed, so they are 0 ms.
  - `igs_*`: 20 ms.
  - `igt_<build>_<ms>`: the settle sweep.

## Result (hop − full, dB; ch 36 / 52 / 100 / 149; 6–8 passes unless noted)

| Settle | Stock devourer | With the IGI toggle |
|---|---|---|
| 0 ms | −6.66 / −3.39 / +3.53 / −0.00; −6.94 / −3.71 / +3.60 / +0.03; −3.12 / −0.41 / +14.01 / +0.47; −3.32 / +0.34 / +0.41 / +0.75 | −3.04 / −2.91 / −0.16 / +0.02; +0.21 / +0.01 / −0.01 / +0.07; −0.28 / +0.13 / −0.37 / +0.57; and with 4 passes: −11.08 / −3.49 / −0.06 / +1.84; −1.70 / −3.08 / +0.11 / −0.29; +0.40 / +0.55 / −0.79 / +0.56; −0.28 / −0.12 / −1.54 / −0.92; +0.06 / +0.89 / −0.99 / +0.44 |
| 2 ms | −0.43 / −0.83 / +0.18 / −0.17 | −0.07 / −0.52 / −0.84 / −1.40 |
| 5 ms | −0.04 / −0.30 / −0.06 / −0.01 | +0.00 / −0.22 / −0.83 / +0.10 |
| 10 ms | −0.16 / −0.31 / +0.29 / −0.47 | −0.44 / −0.05 / −0.91 / +1.68 |
| 20 ms | −0.16 / +0.36 / −0.48 / −0.74; +0.26 / +0.94 / −0.37 / −1.23; −0.04 / +0.57 / +0.64 / −0.42 | −0.15 / −0.46 / −1.51 / +1.25; +0.05 / −0.22 / −0.67 / −0.12; −0.48 / +0.23 / −1.93 / −0.14 |
| 100 ms | −0.07 / −0.26 / +1.00 / +1.06 | — |

Capture noise: single full-set floors on one channel spread by up to ±1–3 dB within a run (ch 100: 28.7 to
35.0). A median of 6 therefore moves by about ±1–2 dB, and no settled row shows a consistent sign.

The default config (IGI 0x40, CCA on, 0 ms) shows no offset in either build: stock 0.00 / +0.08 / +0.26 / −0.14,
toggle −0.39 / +0.16 / +0.22 / +0.03.
