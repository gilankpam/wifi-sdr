# RTL8822B analog FM via register-driven carrier control: source research

Date: 2026-12-10. Source-only; no hardware touched, no repo file edited.

Tags: **[S]** stated in the cited source (or in a recorded register journal),
**[H]** inference from those sources, not stated anywhere.

Path shorthands:

- `V/` = `/home/snokvist/wifi-sdr/ref/88x2bu-20210702/`
- `IQK-B` = `V/hal/phydm/halrf/rtl8822b/halrf_iqk_8822b.c`
- `RFTAB` = `V/hal/phydm/halrf/rtl8822b/halhwimg8822b_rf.c`
- `API-B` = `V/hal/phydm/rtl8822b/phydm_hal_api8822b.c`
- `DEV/` = `/home/snokvist/wifi-sdr/external/devourer/`
- `REF/` = `/home/snokvist/wsdr-studio/external/wifi-sdr/external/devourer/reference/`
  (the vendor 8822C / 8821C / 8822E trees; the same submodules are empty in
  the wifi-sdr checkout, so they were read from the wsdr-studio checkout)
- `IQK-C` = `REF/rtl88x2cu/hal/phydm/halrf/rtl8822c/halrf_iqk_8822c.c`
- `IQK-21C` = `REF/8821cu/hal/phydm/halrf/rtl8821c/halrf_iqk_8821c.c`
- `IQK-E` = `REF/rtl88x2eu/hal/phydm/halrf/rtl8822e/halrf_iqk_8822e.c`
- `JRNL/` = `/home/snokvist/wifi-sdr/tx_research/regs/` (register journals of the
  October bench runs; they contain real RF read-backs from the two 8812BU)
- `R22/` = `/home/snokvist/wifi-sdr/ref/rtl8922-sdr/docs/`

---

## 0. Summary

1. **There is a direct-override gate, and the earlier "no effect" write almost
   certainly missed it.** RF `0xDF[4]` selects where the LOK IDAC comes from:
   0 = from the LOK LUT, 1 = from RF `0x58` itself. The vendor reload path sets
   `0xDF[4]=1` and then writes all 20 bits of RF `0x58`
   (`IQK-B:472-477` [S]). On this bench RF `0xDF` reads `0x9`, i.e. bit 4 = 0
   (`JRNL/tone-full-i8-ch36-20261027a.jsonl` [S]), so a bare write to
   `0x58[19:8]` is overridden by the LUT [H].
2. **Layout of RF 0x58 on the 8822B is the 8822C layout**: I = `[19:14]`,
   Q = `[13:8]`, 6 bits each, offset binary with `0x20` = zero [H, strongly
   supported]. The RF init table's default is `0x82030` = I `0x20`, Q `0x20`
   (`RFTAB:4426` [S]), and six bench read-backs vary only in `[19:8]`, by 1-2
   codes per field per run [S]. Low byte: bit 1 = LO enable [S], `[6:4]`
   probably the IDAC range/bias (`idac_bs`) [H].
3. **The open risk is the LSSI write rate, not the IDAC.** The ~5 M writes/s
   figure was measured on BB `0x1bcc`, not on an RF write
   (`tx_research/LOG.md:96-98` [S]). Realtek's own code waits 13 us after
   every 8822B RF write when built for firmware or PCIe (`API-B:1035-1039`
   [S]). If the 3-wire serialiser really needs that, the vector can be stepped
   at ~77 k/s only, which caps a rotating-vector FM at about +-38 kHz.
   Measuring the real LSSI rate is experiment 3 below.

No synth fractional word, TX NCO, CFO register or BB DC offset usable for
this was found in the 8822B sources (section 3). The RTL8922 complex-envelope
trick needs a held digital calibration tone that the 8822B does not hold; the
RTL8922 *analog* LOK route is the same idea as this one and was left
unqualified there (section 3.5).

---

## 1. Bit layout of the LOK IDAC in RF 0x58

### 1.1 What the 8822B source says

- The LOK result is treated as an opaque 20-bit word: backup reads RF `0x58`
  with `MASK20BITS` into `lok_idac[0][path]` (`IQK-B:444-446` [S]); reload
  writes it back with `MASK20BITS` (`IQK-B:476-477` [S]); the only debug print
  is `"[IQK]0x58 = 0x%x"` of the whole word (`IQK-B:962-964` [S]).
  The 8822B source never splits it into I and Q. [S]
- Bit 1 of the same register is the single-tone "RF LO enabled" bit; the vendor
  calls the register `lna_low_gain_3` (`V/hal/hal_mp.c:925`, `:1837`;
  `V/hal/phydm/phydm_mp.c:126`; `DEV/src/jaguar2/RtlJaguar2Device.cpp:955`,
  `:994` [S]).
- RF init table: RF `0x58` = `0x00082030` for ten RFE-type branches and
  `0x00058750` in the else branch (`RFTAB:4336-4426`, `:4435` [S]).

### 1.2 Sister chips (same NCTL IQK generation)

| Chip | I field | Q field | Zero / fail test | Source |
|---|---|---|---|---|
| 8822C | `0xfc000` = [19:14] | `0x03f00` = [13:8] | fail if code <= 3 or >= 0x3c; reset value 0x20/0x20 | `IQK-C:3642-3645`, `:3282-3283`, `:4021-4032`; `DEV/src/jaguar3/Halrf8822c.cpp:463-466` [S] |
| 8822E | `0xf8000` = [19:15] | `0x07c00` = [14:10] | fail if <= 3 or >= 0x1c; default word `0x84220` (0x10/0x10) | `IQK-E:783-787`, `:1554` [S] |
| 8922A | `0xf8000` | `0x7c00` | default `0x84220` | `R22/transmit-findings.md:308-311` [S] |
| 8812A | 10 bits `0x7fe00` = [18:9], copied from RF `0x08[19:10]` | (5+5 inside) | - | `DEV/src/jaguar1/Iqk8812a.cpp:378-383` [S] |
| 8821C | not split in source; BTG path comment "0x78[11:0] = IDAC value" | | | `IQK-21C:747`, `:1215-1217` [S] |

### 1.3 Which layout the 8822B uses: evidence from this bench

Read-backs of RF `0x58` recorded by `wsdr_txprobe` (all at ch 36, LUT active,
`0xDF[4]=0`):

| Word | Path | [19:14] | [13:8] | [7:0] | Journal |
|---|---|---|---|---|---|
| `0xc4750` | A | 49 | 7 | 0x50 | `JRNL/cw-ch36-g0-20261027c.jsonl` |
| `0xc0750` | A | 48 | 7 | 0x50 | (12 occurrences across journals) |
| `0xc0850` | A | 48 | 8 | 0x50 | |
| `0xb8950` | A | 46 | 9 | 0x50 | `JRNL/tone-full-i8-ch36-20261027a.jsonl` |
| `0xbc850` | A | 47 | 8 | 0x50 | `JRNL/fwfsk-1ms-ch36-20261027a.jsonl` |
| `0x6a150` | B | 26 | 33 | 0x50 | same file, second 0x58 line (path B clear) |
| `0x6a050` | B | 26 | 32 | 0x50 | `JRNL/tone-full-i8-ch36-20261027a.jsonl` |
| `0x66150` | B | 25 | 33 | 0x50 | |

- Only `[19:8]` changes between runs; `[7:0]` is constant `0x50`. [S]
- With the 8822C split, both fields move by 1-2 codes between calibrations,
  which is what a re-run LOK does. Bit 8 toggles between runs (`0x6a150` /
  `0x6a050`) and bit 19 differs per path, so both belong to calibrated fields:
  this rules out the 8812A `[18:9]` layout and the 8822E `[19:15]/[14:10]`
  layout (under that one Q would jump 17 -> 1 between `0xc4750` and `0xc0750`).
  [H]
- The table default `0x82030` decodes to exactly I = `0x20`, Q = `0x20` under
  the 8822C split, the mid-scale that the 8822C code uses as "zero"
  (`IQK-C:4031-4032` [S]). So: **I = [19:14], Q = [13:8], 6-bit offset binary,
  0x20 = no correction** [H, high confidence]. Which of the two fields is the
  physical I and which is Q is only a naming convention taken from the 8822C;
  bench experiment 1 measures the two axes.
- `[7:0]`: bit 1 = LO enable [S]. The low byte is `0x30` or `0x50` in the
  table and `0x50` on these adapters, so they are on the table's else branch
  (`RFTAB:4435`) [H]. The 8822C has a 3-bit IDAC bias select `idac_bs` that its
  LOK sweeps 4..6 until the result is in range (`IQK-C:3242`, `:3991-4001`
  [S]); on the 8822B, `0x58[6:4]` = 3 or 5 is the likely counterpart, i.e. an
  IDAC full-scale setting [H, low-medium confidence].

Consequence for FM: one LSSI word carries both axes and the LO-enable bit:
`0x0C90 = (0x58 << 20) | (I << 14) | (Q << 8) | low_byte`, with `low_byte`
= `0x50` (LO injection off) or `0x52` (on). The write is a full 20-bit word
with no read (`API-B:1027-1030` [S]), so I and Q change in the same write. [H]

Usable range from the recorded nulls [H]: path A's null is near (47, 8), so a
circle centred on the null has radius <= 8 codes before Q clips at 0. Path B's
null is near (26, 33), radius up to ~26 codes. **Path B is the better path for
a rotating vector** unless `0x58[6:4]` rescales the IDAC.

---

## 2. How the LUT works, which entry is active, how to write it live

### 2.1 Registers

- **RF `0xEF` = LUT write-enable word**, one bit per table. Bit 4 is
  `WE_LUT_TX_LOK` (`IQK-B:663-665`, `:675-676`; `IQK-C:3710` "idx of LOK LUT
  table, EF[4]:WE_LUT_TX_LOK" [S]). Bit 19 is `WE_LUT_RFMODE`, the TX-gain /
  RF-mode table addressed by RF `0x33` with data in RF `0x3E`/`0x3F`
  (`IQK-C:2668`; `IQK-B:599-608` [S]). Bit 2 on the 8822C is the IDAC-bias
  table (`IQK-C:3239-3243` [S]).
- **RF `0x33` = LUT index** for whichever table `0xEF` enables.
  For the 8822B LOK table the index is **the band only**: `0x33[1:0] = 0` for
  2.4 GHz, `1` for 5 GHz (`IQK-B:666-667`, `:677-678` [S]). No gain or PAD
  index is ever written for the 8822B. For comparison: the 8821C adds a 3-bit
  PAD index, "IDAC LUT by PAD idx", with bit 3 as the band (`IQK-21C:768`,
  `:776`, `:780-781` [S]); the 8822C uses `0x33[6:0]` = `0x00` / `0x20` for
  2.4 / 5 GHz (`IQK-C:3258-3261` [S]).
- **RF `0x08` = LUT data for the LOK table.** The 8822B RF init table fills
  both entries itself (`RFTAB:4738-4744` [S]):

  ```
  0x0EF, 0x00000010     WE_LUT_TX_LOK
  0x033, 0x00000000     entry 0 (2.4 GHz)
  0x008, 0x0009C060
  0x033, 0x00000001     entry 1 (5 GHz)
  0x008, 0x0009C060
  0x0EF, 0x00000000
  ```

  The 8822C writes its LUT the same way, with I in `0x08[19:14]` and Q in
  `0x08[9:4]` and `0xDF[4]=0` commented "W LOK table" (`IQK-C:3284-3294` [S]).
  The 8821C's disabled fill loop also writes RF `0x08` per `0x33` index
  (`IQK-21C:1225-1231` [S]). The bit mapping of RF `0x08` to the 8822B IDAC is
  not stated anywhere; `0x9C060` does not decode to mid-scale under the 8822C
  mapping, so treat the mapping as unknown [H].
- RF `0x08` doubles as the NCTL done flag: the calibration microcode leaves
  `0x12345` there and the driver polls for it (`IQK-B:816-823` [S]).
- During the LOK one-shot (`0x1b00 = 0xf8000018/28`, then `+1`) the BB
  calibration engine writes the result into the LUT entry selected by
  `0xEF[4]` + `0x33`; the driver then reads it back from RF `0x58`
  (`IQK-B:948-964` [S for the sequence; H that the engine does the LUT write]).
  After IQK the driver clears RF `0xEF` completely and clears `0xDF[4]`
  (`IQK-B:374-380` [S]).

### 2.2 The direct override: RF 0xDF[4]

- `_iqk_reload_iqk_setting_8822b`, when asked to reload the LO too
  (`reload_idx == 2`), does: `0xDF |= BIT(4)`, then
  `RF 0x58 (20 bits) = lok_idac[ch][path]` (`IQK-B:468-478` [S]). There is no
  LUT write in that path. The same two-step exists in the 8822C
  (`IQK-C:2990-2993`), the 8822E (`IQK-E:1724-1725`) and, disabled, the 8821C
  (`IQK-21C:559-560`) [S].
- Before running a LOK the driver forces `0xDF[4]=0` ("0xdf:B11 = 1,B4 = 0,
  B1 = 1", `IQK-B:585-589` [S]); the 8822C comments that state as "W LOK
  table" (`IQK-C:3284` [S]).
- So: **`0xDF[4]=0`: IDAC = LUT entry for the current band, RF `0x58[19:8]`
  reads that entry back. `0xDF[4]=1`: IDAC = whatever is written to RF
  `0x58[19:8]`.** [H, high confidence: it is the only reading under which the
  vendor's reload does anything.]
- Normal state on this bench: RF `0xDF` = `0x9`, RF `0xEF` = `0`, RF `0x33` =
  `0x1` (`JRNL/tone-full-i8-ch36-20261027a.jsonl`, the `old` values of the
  first `0xdf`/`0xef`/`0x33` lines and their restores [S]). Bit 4 is clear.
  Table values for `0xDF`: `0x2449` then `0x9` (`RFTAB:192`, `:340` [S]).
- The RTL8922 work hit the same thing: "coefficient writes do not latch
  without the gate" (there RF `0xDF` bit 2), and with the gate the I/Q levels
  read back (`R22/transmit-findings.md:308-317` [S]).
- devourer does not use the override on the 8822B: its port notes "backup of
  lok_idac skipped - no reload" (`DEV/src/jaguar2/Halrf8822b.cpp:414` [S]).
- Note that in the vendor flow `_iqk_reload_iqk_8822b` is the only caller with
  `reload_idx == 2` (`IQK-B:534` [S]), so the override is a path the vendor
  driver really runs on the 8822B, on a channel it has calibrated before.

### 2.3 Which entry is active in single-tone CW mode

- CW mode changes RF `0x00[19:16]` to 2 and `[4:0]` to the gain; it does not
  touch `0xDF`, `0xEF` or `0x33` (`V/hal/hal_mp.c:1784-1843` [S]). The band
  comes from the channel word RF `0x18`.
- The 8822B LOK LUT has two entries, per band, and none per gain. So at any
  RF `0x00` gain the active entry is: 5 GHz -> entry 1, 2.4 GHz -> entry 0
  [H: only these two are ever written, `IQK-B:667`, `:678`; `RFTAB:4740-4743`].
  The journals agree: RF `0x58` reads the calibrated value while RF `0x00`
  gain bits differ between runs [S].

### 2.4 Two ways to write the active value live

**A. Direct (recommended):**

```
RF 0xDF = 0x00019            (0x9 | BIT4; full 20-bit write)   once
RF 0x58 = (I<<14)|(Q<<8)|0x52 or 0x50                          per step, 1 LSSI write
```

One LSSI write per phase step, I and Q together. Undo: RF `0xDF = 0x9`.

**B. Through the LUT (fallback if A does not move the carrier):**

```
RF 0xDF[4] = 0
RF 0xEF = 0x00010            WE_LUT_TX_LOK, left on
RF 0x33 = 0x00001            5 GHz entry (0x00000 on 2.4 GHz)
RF 0x08 = word               per step, 1 LSSI write
...
RF 0xEF = 0x00000            when done
```

Also one write per step, but the `0x08` bit mapping must first be learned by
reading RF `0x58` back after each `0x08` write, and it is unknown whether the
analog side follows a LUT write immediately while the write-enable is open
[H]. RF `0x08` reads back `0x12345`-style flags in other states, so read RF
`0x58`, not `0x08`, to verify.

RF read-back for both: BB `0x2800 + (addr << 2)` for path A,
`0x2C00 + (addr << 2)` for path B, 20 bits (`API-B:969-984` [S]). RF `0x58`
path A = BB `0x2960`, path B = BB `0x2D60`.

---

## 3. Other candidates for fine frequency / phase control

### 3.1 Synthesizer (RF 0x18, 0xB0-0xCF)

- RF `0x18`: channel byte `[7:0]`, band bits `[9:8]`/`[17:16]`/`[18]`,
  bandwidth `[11:10]`; bit 15 is the LCK trigger (`API-B:1954-1975`;
  `V/hal/phydm/halrf/rtl8822b/halrf_8822b.c:458-469` [S]). No fractional or
  offset field is written anywhere in the 8822B sources. [S]
- The synth derives its divider from RF `0x18` internally: "Debug for RF
  resister reading error during synthesizer parameters parsing", fixed by
  toggling RF `0xB8[19]` 0 -> 1 after each channel write (`API-B:1982-1985`;
  also `IQK-B:153-157` [S]).
- RF `0xBE[17:15]`: a per-channel 3-bit setting "to reduce phase noise"
  (`API-B:1937-1949` [S]). It is a VCO/loop setting, not a frequency word [H].
- RF `0xC4`: bit 19 "enable RTK" / "disable RTK" around LCK
  (`halrf_8822b.c:456`, `:471` [S]). RF `0xCA[19]`, `0xB2[18:14]`, `0xC9[7:3]`:
  the AAC (VCO amplitude) check (`halrf_8822b.c:432-436` [S]). None of these is
  a frequency control.
- RF `0xC6 = 0x40299`, `0xC7 = 0x55555`, `0xC8 = 0xC16C` are static table
  values (`RFTAB:330-332` [S]). `0x55555` is 1/3 in 20-bit fixed point, so
  `0xC7` looks like a sigma-delta fraction default [H]. On the RTL8922 the
  analogous RF `0xC6`/`0xC7` read back the live divider (integer plus
  fraction / 2^20) but were **not writable**, with or without gating
  (`ref/rtl8922-sdr/synthesizer-findings.md`, section "Trace and experiments"
  [S]). Worth one read-only check on the 8822B (experiment 6); low odds.
- Even if a fraction word were writable, it sits inside the PLL: the measured
  5-10 us settle of a channel step is the loop, so sub-us response is not
  available through any synth word. [H]

### 3.2 Crystal trim

- `0x24[30:25]` = `0x28[6:1]` = crystal cap, 6 bits; `0x10[6]=1` gives Wi-Fi
  control of it (`V/hal/phydm/phydm_cfotracking.c:255-257`, `:383-386` [S]).
  This is the driver's only CFO actuator on the 8822B. It moves the reference,
  so the carrier moves by the same ppm: a few kHz per step at 5.8 GHz, total
  range a few hundred kHz, and it settles through the crystal and the PLL
  (slow) [H]. Useful as a static centre trim, not as a modulator.

### 3.3 BB TX IQ compensation, DC offsets, NCO

- TX IQK result = an 8-tap complex CFIR written through `0x1bd8`, applied by
  `0xC94[0]` / `0xE94[0]` (`IQK-B:492-510` [S]). It multiplies TX samples; with
  both modulators off (`0x808[29:28]=0`) there are no samples, so it cannot
  move the LO leak. The RTL8922 measured the same class of block as "an
  imbalance-correction matrix, not a general complex multiplier"
  (`R22/transmit-findings.md:283-304` [S]).
- No BB TX DC-offset, DAC-offset (DACK), TX NCO or TX CFO register appears in
  the 8822B phydm/halrf sources. DACK exists only as generic halrf scaffolding
  for other chips; the 8822B supports IQK and LCK only
  (`tx_research/source_review.md:82-83` [S]). [S for "not found"]
- The NCTL tone (`0x1b20[31:20]` tone index, `IQK-B:1423-1425`) is one-shot and
  already bench-tested as not holdable (`tx_research/LOG.md:81-84` [S]).
- `0xC94[0]=1` "Let tx from IQK" and `0x90c[15]` "dac_buf reset selection"
  (`IQK-B:628-633` [S]) are NCTL muxes with no host data input.

### 3.4 TX gain as an amplitude axis

- RF `0x56` is the TXBB/PAD gain word, forced by the IQK after RF `0x65` =
  `0x09000` "release 0x56 TXBB" with `0xDF[11]=1, [1]=1`
  (`IQK-B:585-596`, `:659-660` [S]). Together with RF `0x00[4:0]` this is an
  amplitude control only. Not needed for FM; listed for completeness.

### 3.5 The RTL8922 trick and whether it maps

- What worked on the 8922: a **held digital calibration-tone DDS** (BB
  `0x802c`, 250 kHz index spacing) written ~10 M times/s by the BB MCU, with
  frequency-word dithering for FM, and the TX IQ-correction matrix as a
  two-field envelope around that tone (`R22/bb-dds-findings.md:1-10`, `:39-52`;
  `R22/dac-input-findings.md:18-40`; `R22/capabilities.md:42-53` [S]).
- That needs a calibration tone that keeps running. On the 8822B the NCTL tone
  does not hold and `0x914`/`0x910` give a comb (already established). **The
  digital part does not map.** [S for the bench results it rests on]
- The 8922 also tried exactly the analog route proposed here: gate bit in RF
  `0xDF`, then RF `0x58` coarse I/Q. Results: writes latch only with the gate;
  static settings changed the carrier; a coherent two-axis fit failed
  (modulation-to-residual -5 to -9 dB), and the authors left it "still a lead,
  with no qualified waveform transmitter" (`R22/transmit-findings.md:306-333`,
  `:418-430` [S]). Their failure was measured with 40 ms host holds and an
  uncontrolled phase reference; it says the IDAC is weak and the measurement
  hard, not that the IDAC is slow. [H]

---

## 4. Is the IDAC output filtered, and how big is it

- **No source states the bandwidth or the injection point.** [S for absence]
- The name and the calibration target say what it is: a pair of DC current
  DACs that add an offset on the I and Q baseband inputs of the TX mixer so
  the LO feedthrough cancels (`lok_idac`, "IDAC value", `IQK-21C:747` [S];
  the mixer-input placement is [H]). A static trim DAC has no reason to carry
  a reconstruction filter, but it also has no reason to be fast: expect an RC
  settle set by the bias network, anywhere from tens of ns to several us. Only
  a measurement answers this (experiment 2). [H]
- Size relative to the native leak [H, from the journals in 1.3]:
  path A's null sits 15 codes (I) and 24 codes (Q) away from mid-scale, about
  28 codes; path B's about 6 codes. If mid-scale means zero IDAC current, the
  native LO leak of path A equals ~28 codes of IDAC and that of path B ~6
  codes. So a full-radius vector on path B (~26 codes) is roughly 13 dB above
  path B's own uncorrected leak and about equal to path A's.
- Size relative to the CW tone [H]: the CW tone was recorded with the LOK
  applied (RF `0x58` held the calibrated word) and collapsed by 48.7 dB when
  only bit 1 was cleared (`tx_research/LOG.md:51` [S]). So the tone is not the
  residual leak; bit 1 injects LO deliberately (the 8922 notes call the
  equivalent "direct LO injection", `R22/transmit-findings.md:317` [S]).
  The IDAC vector therefore adds to that injected carrier:
  `out = c0*[bit1] + k*((I - I0) + j*(Q - Q0))`.
  - With bit 1 = 1 the IDAC only tilts a large fixed carrier: small-angle PM/AM
    with peak phase `k*R/|c0|` rad. That cannot make +-2 MHz at low video
    frequencies.
  - With bit 1 = 0 the IDAC vector is the whole carrier and can rotate without
    limit: true FM, constant envelope if the circle is centred on the null.
    Output power is then the IDAC leak level, likely 20-30 dB below rated TX
    power; the PA and RF `0x00` gain still apply.
  - `k*R/|c0|` is the number to measure first (experiment 1).
- Quantisation: on a circle of radius R codes the rounding error is ~0.4 code
  rms, i.e. about -36 dBc at R = 26 and -26 dBc at R = 8. Fine for an FM
  discriminator. [H]
- Update-rate arithmetic for the rotating vector [H]: instantaneous offset
  `f = dphi / (2*pi*T)`. For +-2 MHz with phase steps under 180 degrees the
  vector must be rewritten more than 4 M times/s; at 5 M/s a 2 MHz offset is a
  144-degree step and the zero-order-hold image at -3 MHz is only ~3.5 dB
  down. Clean video wants >= 8-10 M writes/s. At 77 k writes/s (13 us per LSSI
  write) the ceiling is +-38 kHz.
- **LSSI rate is unverified.** `API-B:1035-1039`: after writing `0xC90` the
  vendor code does `ODM_delay_us(13)` for PCIe and for the in-firmware build
  (`CONFIG_RUN_IN_FW`) [S]. The 5.0 M writes/s benchmark wrote BB `0x1bcc`
  (`tx_research/LOG.md:96-98` [S]). The 3-wire bus must be on
  (`0xC00[1:0]=3`; the IQK writes `0xC00 = 0x4` and comments "3-wire off",
  `IQK-B:636-638` [S]). The 8822B source has no direct RF write window; the
  `0x2800`/`0x2C00` window is used for reads only (`API-B:969`, `:998` [S]).
  The 8822C does have a direct-access switch (`0x1c[31:30]`,
  `DEV/src/jaguar3/Halrf8822c.cpp:400-401` [S]); experiment 3b checks whether
  the 8822B read window also accepts writes.

---

## 5. Ranked host-only experiments (cabled bench, 50 dB, RX 8812BU capturing IQ)

All writes are RAM-only RF/BB register writes; `wsdr_txprobe raw` already
takes `bb`/`rf` op lists and journals/restores them
(`/home/snokvist/wifi-sdr/src/wsdr_txprobe.cpp:981-1000`). "Arm CW" below means
the existing CW sequence on the chosen path: BB `0x808[29:28]=0`,
RF `0x00[19:16]=2`, RF `0x00[4:0]=g`, RFE pinmux forced, RF `0x58[1]=1`.
Do every experiment on **path B first** (null near mid-scale), then path A.
Restore in reverse and clear `0xDF[4]` and `0x58[1]` at exit.

Because the TX and RX LOs are free-running (~62 kHz apart, drifting), measure
complex changes only **within one capture**, by alternating a reference code
and a test code and removing the common rotation.

### Exp 0. Read-only state dump (no TX)

Read, on both paths, at ch 36, 48 and 161: RF `0x58`, `0xDF`, `0xEF`, `0x33`,
`0x08`, `0x00`, `0x56`, `0x65`, `0x18`, `0xB8`, `0xBE`, `0xC4`-`0xCA`
(BB `0x2800 + 4*addr`, `0x2C00 + 4*addr`).
Decides: the null code (I0, Q0) per path and band; whether `0xDF[4]` is 0;
whether `0xC6`/`0xC7` follow the channel (lead 6).

### Exp 1. Static direct override (the main test)

1. Arm CW, gain 0. Read `v0` = RF `0x58`; `I0 = v0[19:14]`, `Q0 = v0[13:8]`,
   `low = v0 & 0xFD`.
2. Control: with `0xDF` unchanged (`0x9`), write RF `0x58` =
   `(I<<14)|(Q<<8)|low|0x2` for (I, Q) = (I0+8, Q0) and read it back.
   Expected: read-back still `v0`, carrier unchanged (reproduces "no effect").
3. RF `0xDF = 0x00019`. Read back; read RF `0x58` (does it still show `v0`?).
4. Alternate, 5 ms each, 20 repeats, between the reference (I0, Q0) and each
   of: (I0+-8, Q0), (I0, Q0+-8), (I0+-16, Q0), (I0, Q0+-16), (0x20, 0x20).
   Read back each write once.
5. Repeat step 4 with RF `0x58[1] = 0` (`low` without bit 1).
6. Optional: repeat one row with `0x58[6:4]` = 3, 5, 6, 7 (IDAC range guess).

Measure at RX (2.5 or 5 MS/s): complex amplitude of the carrier in each 5 ms
segment relative to the neighbouring reference segments. Fit
`out = c0 + kI*(I - I0) + kQ*(Q - Q0)` with complex `kI`, `kQ`.
Pass: `kI`, `kQ` non-zero, roughly equal magnitude, ~90 degrees apart; with
bit 1 = 0 the carrier at (I0, Q0) is near the floor and grows linearly with
the offset. Report `|k|*R/|c0|` (PM depth with injection on) and the bit-1-off
carrier level at R = 8/16/26 relative to the normal CW tone.
If step 3-4 shows nothing: go to Exp 1b.

### Exp 1b. LUT route

1. Arm CW. RF `0xDF[4]=0`. RF `0xEF = 0x00010`. RF `0x33 = 0x00001` (5 GHz).
2. Write RF `0x08` with single-field walks, reading RF `0x58` after each:
   `0x9C060` (table default), then one bit at a time over `[19:4]`.
3. For two codes that read back as different `0x58` values, alternate at 5 ms
   while `0xEF[4]` stays 1, and again closing `0xEF = 0` after each write.
4. RF `0xEF = 0`, then run a normal IQK (or re-open the adapter) to restore the
   LUT.

Measure: the `0x08` -> `0x58` bit map from read-backs; the same complex-step
fit as Exp 1. Tells whether the LUT entry is live and whether the write-enable
may stay open.

### Exp 2. Step response = IDAC bandwidth

With the working route from Exp 1 and bit 1 = 0: toggle between two codes
16 apart on one axis at ~1 kHz (host limit) for 2 s; RX at 20 MS/s (40 MS/s if
the fault margin allows).
Measure: 10-90 % rise time of the complex envelope, averaged over the ~2000
edges (edge alignment by correlation); overshoot; any carrier dropout or
glitch at the write instant (a full-word LSSI write also rewrites bit 1 and
`[6:4]`). At 20 MS/s the resolution is ~50 ns per sample, limited by the RX
filter (~+-10 MHz), which is enough to tell "sub-us" from "several us".
Pass for video FM: settle < ~0.2 us and no dropout.

### Exp 3. LSSI rate (host part) and direct-write probe

3a. Host: two back-to-back control transfers writing `0xC90` with different
    `0x58` codes cannot go faster than ~0.4 ms, so the host can only confirm
    that closely spaced writes both land. The real limit needs the on-chip
    loop: alternate two codes with a programmable gap (start at 13 us, halve
    until the RX square wave degrades or codes are skipped). This is the
    make-or-break number and the first firmware experiment once Exp 1 passes.
3b. Host-only probe for a faster path: write BB `0x2960` (path A RF `0x58`
    read window, `0x2D60` for path B) with a new code, 20-bit, then read RF
    `0x58` through the same window and look for the carrier step. If the
    window accepts writes it bypasses the serial bus.
3c. Read BB `0xC00` and confirm `[1:0] = 3` during CW (3-wire on).

### Exp 4. Host-paced rotation (proves single sideband)

With bit 1 = 0, radius R (8 on path A, 16-24 on path B), N = 16 points:
`I = I0 + round(R*cos(2*pi*n/N))`, `Q = Q0 + round(R*sin(2*pi*n/N))`, one
write per 1 ms -> expected tone at +62.5 Hz from the (drifting) carrier
position; then reverse the direction. Because 62 Hz is far below the LO drift,
also run N = 4 at the host's fastest rate (~1.3 kHz steps -> +-330 Hz) and
compare the two directions in one capture.
Measure: the line moves to the opposite side when the direction reverses;
image (opposite sideband) level = I/Q gain/phase error of the IDAC pair;
residual centre line = null error; envelope ripple.
Pass: image and centre line >= 20 dB below the wanted line after trimming
(I0, Q0) and the kI/kQ ratio from Exp 1.

### Exp 5. PM about the injected carrier (fallback)

If the bit-1-off carrier is too weak to use: bit 1 = 1, modulate only the
axis in quadrature with `c0` (from the Exp 1 fit) by +-R at 1 kHz.
Measure: peak phase deviation in rad and residual AM. This gives narrowband
PM only; it shows what the fallback is worth, it does not reach +-2 MHz at
low video frequencies.

### Exp 6. Synth and crystal checks (low odds, cheap)

6a. From Exp 0: do RF `0xC6`/`0xC7` change with the channel? If yes, arm CW,
    write RF `0xC7` +-0x100 and +-0x1000 (full 20-bit), with and without
    re-toggling RF `0xB8[19]`, read back, and look for a carrier shift at the
    RX (2.5 MS/s, 2 s). Expected: no latch, as on the 8922.
6b. Crystal cap: `0x10[6]=1`, step `0x24[30:25]` = `0x28[6:1]` by +-1 and +-8
    around the current value during CW. Measure Hz per step and the settle
    time. Gives a centre-frequency trim for the FM carrier, nothing more.

### Decision after Exp 1-3

| Result | Meaning |
|---|---|
| Exp 1 moves the carrier, bit-1-off level usable, Exp 2 < 0.2 us, on-chip LSSI >= 5 M/s | Rotating-vector FM is feasible; write the firmware phase accumulator (one `0xC90` word per step, 64- or 256-entry circle table) |
| Same, but LSSI ~13 us | Deviation capped near +-38 kHz: good for narrowband FM/FSK/audio, not for video, unless 3b finds a direct write |
| Exp 1 moves the carrier only with bit 1 on | PM fallback (Exp 5); no wideband FM |
| Neither route moves the carrier | The 8822B IDAC is not reachable outside the NCTL engine; analog FM video on this chip is closed at register level |
