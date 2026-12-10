# 8812BU FM video: staging stall, write rate, other angles (source review)

Date 2026-12-10. Source and reasoning only: no hardware touched, no `wsdr_*` binary run, no repo
file edited except this one. Two small numpy simulations were run offline (section 3.1); the
scripts are in `/tmp/claude-1000/s/374296351438/scratchpad/speedrev/` (`am3.py`, `opt.py`).

Tags: **[S]** stated in the cited source, **[V]** measured earlier on this bench (cited note),
**[SIM]** simulated here, **[H]** my inference, not proven.

Path shorthands: `V/` = `ref/88x2bu-20210702/`, `HM/` = `V/hal/halmac/`, `DEV/` = `external/devourer/src/`,
`API-B` = `V/hal/phydm/rtl8822b/phydm_hal_api8822b.c`, `IQK-B` = `V/hal/phydm/halrf/rtl8822b/halrf_iqk_8822b.c`.

## 0. Ranking

| # | Item | Expected payoff | Confidence | Cost |
|---|---|---|---|---|
| 1 | Stage frames by **bulk OUT into the beacon (reserved-page) queue** instead of the 0x8000 register window (1.1-1.3) | Removes the ~173 us/frame stall, restores ~94 % lock with moving pictures, makes 60 staged fields/s possible | Medium-high that it works; medium that it does not stall [H] | ~60 lines host code, devourer already has it |
| 2 | **Bus benchmark matrix** (2.2): MAC-register write, `sb`/`sh`, BB write with the BB in 40/80 MHz mode | Only remaining register-level chance of a write shorter than 200 ns | Low (maybe 1 in 5) | One no-RF firmware run per row |
| 3 | **Per-field restaging with alternating subcarrier polarity** (3.2), needs item 1 | Alias stripes cancel field to field, as NTSC does with its own chroma dots | Medium (physics is sure; how kepyur and goggles show it is not) | Host composer only |
| 4 | **Alias moved into AM** by leaving the circle (3.1) | In simulation the 1.42 MHz alias drops 10 dB or more and chroma rises, but only for levels away from 0 Hz and only through the receiver's IF filter | Low-medium | Simulation first; then a firmware table change |
| 5 | Keep sync running during the DDMA copy (1.5) | Cosmetic: 17 lines of held carrier become proper blanking | Medium | One firmware counter experiment first |

Negative results that matter (section 2): the vendor source has **no LSSI timing or clock register**
for the 8822B, **no second write path to RF**, and **no BB signal source steered by a plain register**
that has not already been closed on this bench. The 200 ns is the CPU's peripheral bus, not the 3-wire
serialiser, so a different RF register or LSSI setting cannot shorten it.

---

## 1. The staging stall

### 1.1 What the numbers say about the mechanism

- The stall is **per byte, not per transfer**: 5.4 ns per byte at every transfer size tried
  (`tx_research/fmvideo/README.md:82-92` [V]). 5.4 ns x 4 = 21.6 ns per 32-bit word.
- The CPU's own accesses behind `0xB8xx_xxxx` are slow and uniform: one read of TXFF, RX SRAM or any
  alias costs ~150 ns more than a DMEM read (`notes/usb2-bandwidth-ideas.md:178-190` [V]); a BB write
  costs 200 ns (`tx_research/LOG.md`, 2026-10-27 follow-up, BB `0x1bcc`; `README.md:14` for `0x0E90` [V]).
- So [H]: host register I/O (EP0 vendor request 0x05, `src/rtlreg.cpp:30-66`) and the WCPU's
  `0xB864_xxxx` accesses share one register/IO bus. Every word the host writes through the
  `0x8000` window (`rtlreg.cpp:101-117`) takes one slot on it, and a CPU BB write that is waiting
  slips by about that slot. The sample loop is nothing but BB writes, so it sees every one.
- Evidence that a hardware DMA does **not** take those slots [V, for the other direction]: a CPU
  gather from TXFF ran at 257 ns per sample with and without a 16 KB C2H packet in flight
  (`notes/usb2-bandwidth-ideas.md:50-58`). The bulk-OUT TX DMA is the mirror image of that engine.
  Whether it is equally quiet is not proven; it is the one experiment that decides this.

### 1.2 How the vendor driver writes a reserved page over USB (8822B) [S]

The firmware download is exactly this path, and it runs with the WCPU off, so it is pure hardware.

Per chunk, `dl_rsvd_page_88xx` (`HM/halmac_88xx/halmac_common_88xx.c:313-372`):

1. `REG_FIFOPAGE_CTRL_2` (0x0204, 16 bit) = `pg_addr | BIT(15)`. `[11:0]` is the beacon-queue head
   in 128-byte pages (`BIT_MASK_BCN_HEAD_1_V1 0xfff`, `HM/halmac_bit2.h:25852`; `TX_PAGE_SIZE_88XX 128`,
   `HM/halmac_88xx/halmac_88xx_cfg.h:23`); bit 15 is "beacon valid", written 1 to clear (`:337-338`).
2. `REG_CR+1` (0x0101) `|= BIT(0)`: `BIT_ENSWBCN` (CR bit 8), software beacon download on (`:340-343`).
3. `REG_FWHW_TXQ_CTRL+2` (0x0422) `&= ~BIT(6)`: `BIT_EN_BCNQ_DL` (bit 22) off (`:345-348`).
4. `PLTFM_SEND_RSVD_PAGE(buf, size)` (`:350`): one bulk-OUT transfer, see below.
5. Poll `0x0205` bit 7 (beacon valid) up to 1000 x 10 us (`:356-365`).
6. Restore: `0x0204 = rsvd_boundary | BIT(15)`, `0x0422`, `0x0101` (`:366-370`).

The bulk transfer, `usb_write_data_not_xmitframe` (`V/hal/rtl8822b/usb/rtl8822bu_halmac.c:127-195`):

- Buffer = 48-byte TX descriptor (`TX_DESC_SIZE_88XX 48`, `halmac_88xx_cfg.h:29`) + payload, all
  other descriptor bytes zero (`:150`).
- `TXPKTSIZE` (dword 0 `[15:0]`) = payload size; `OFFSET` (dword 0 `[23:16]`) = 48;
  `QSEL` (dword 1 `[12:8]`) = 0x10 = `HALMAC_TXDESC_QSEL_BEACON` (`:157-162`, `:178`; field positions
  `HM/halmac_tx_desc_nic.h:131-136`, `:266-268`; value `HM/halmac_type.h:634`).
- If `48 + size` is a multiple of the bulk packet size, 8 bytes of `PACKET_OFFSET_SZ` go between
  descriptor and payload, `OFFSET = 56`, `PKT_OFFSET` (dword 1 `[28:24]`) = 1 (`:141-162`).
  32768 + 48 and 8192 + 48 are not multiples of 512 or 1024, so this does not arise for our sizes.
- Descriptor checksum: 16-bit XOR of the first 16 words into dword 7 `[15:0]`
  (`rtl8822b_cal_txdesc_chksum`, `V/hal/rtl8822b/rtl8822b_ops.c:3366`; devourer's copy
  `DEV/jaguar2/FrameParserJaguar2.h:109-118`).
- Endpoint: beacon, high and H2C queues all map to bulk-out id 0 (`get_usb_bulkout_id_88xx`,
  `HM/halmac_88xx/halmac_usb_88xx.c:312-316`, `:327-329`) = `RtOutPipe[0]`, the first bulk-OUT
  endpoint (`V/os_dep/linux/usb_ops_linux.c:299-301`). devourer: `first_bulk_out_ep()`
  (`DEV/RtlAdapter.h:122-124`).

Where the bytes land: the hardware writes descriptor + payload at TXFF offset `pg_addr << 7`, so the
payload starts at OCP `0x18780000 + (pg_addr << 7) + 48`. That is the DDMA source the download uses
(`HM/halmac_88xx/halmac_fw_88xx.c:596-600`: `OCPBASE_TXBUF_88XX + src + txdesc_size`; the page is
`src >> 7`, `:589`). Chunk size in the vendor flow is 8192 bytes (`DLFW_PKT_MAX_SIZE`,
`HM/halmac_88xx/halmac_init_88xx.c:60`, `:83`); `TXPKTSIZE` is 16 bits; "31K" is named as an SDIO-only
limit (`halmac_fw_88xx.c:26-27`). Whether one 32 KB beacon-queue packet is accepted is **not stated**.

One-time setup the download does before the first chunk (`download_firmware_88xx`,
`halmac_fw_88xx.c:144-187`), all restored afterwards:

| Register | Value | Meaning |
|---|---|---|
| `REG_TXDMA_PQ_MAP+1` (0x010D) | `HALMAC_DMA_MAPPING_HIGH << 6` | HIQ on the high-priority endpoint (`:146-151`) |
| `REG_CR` (0x0100) | `BIT_HCI_TXDMA_EN \| BIT_TXDMA_EN` | only the TX DMA on (`:164-165`) |
| `REG_H2CQ_CSR` (0x1330) | `BIT(31)` | H2C queue reset (`:166`) |
| `REG_FIFOPAGE_INFO_1` (0x0230) | `0x200` | high-queue page count (`:177`) |
| `REG_RQPN_CTRL_2` (0x022C) | `\| BIT(31)` | load the page counts (`:178`) |
| `REG_BCN_CTRL` (0x0550) | clear bit 3, set bit 4 | beacon function off, TSF update off (`:181-187`) |

After the download `REG_TXDMA_STATUS` (0x0210) = `BIT(2)` clears a TX DMA error flag
(`dlfw_end_flow_88xx`, `halmac_fw_88xx.c:654`).

devourer ports all of it and runs it on this adapter at every bring-up, so the path is proven on
this hardware: `HalmacJaguar2Fw::send_fw_page` (`DEV/jaguar2/HalmacJaguar2Fw.cpp:225-318`). Two notes
there are worth keeping in mind: the 0x09 bit-6 toggle in the platform reset is needed or "the
rsvd-page bcn-valid latch never asserts" (`:117-121`; `Cpu8822b::load` already does that toggle,
`src/cpu88xx.cpp:50-53`), and a libusb sync transfer can report a timeout with the full byte count
sent, which is treated as success (`:288-296`).

`wifi-sdr` itself has no bulk-OUT code today (`grep bulk_transfer src/`: only EP 0x84 IN).

### 1.3 Proposed use for frames

State at the time: devourer has done the normal MAC init (page counts loaded, TX DMA on), then
`Cpu8822b::load` reset the platform and loaded our image; the modulators are off (`0x808[29:28] = 0`,
`src/wsdr_txprobe.cpp:1310`).

Once, before `cpu.start()`:

1. `0x0550`: clear bit 3, set bit 4 (as the download does), so nothing ever tries to send the page.
2. `0x0101 |= 0x01` (ENSWBCN), `0x0422 &= ~0x40` (EN_BCNQ_DL off). Leave them for the whole run.
3. `0x0204 = P | 0x8000` with `P` = the staging page. Today's `kStageDmem 0x1878F000` is page 0x1E0;
   with the 48-byte descriptor in front, either move the payload (DDMA source `0x1878F030`) or the
   page.
4. Read `0x0100` and `0x0210` into the log, so a wedged TX DMA is visible afterwards.

Per frame (replaces `sram_write` at `wsdr_txprobe.cpp:1396`):

5. One `libusb_bulk_transfer` to the first bulk-OUT endpoint: 48-byte descriptor (`TXPKTSIZE`,
   `OFFSET = 48`, `QSEL = 0x10`, checksum) + frame bytes.
6. Arm DDMA ch0 as now (`:1397-1398`), source = payload address.

Chunking, in order of preference:

- **A. One 32 KB packet.** Simplest. Unproven size; test with a host read-back (`sram_read`) while the
  CPU is halted.
- **B. Four 8192-byte chunks, four DDMAs.** Each chunk at its own page (`P + k * 65`, 65 pages =
  8320 bytes >= 8240), which needs `0x0204` rewritten before each chunk (4 two-byte control writes
  per frame; at 5.4 ns per byte that is noise). The firmware then runs four DDMAs in its slot from a
  small table, or the host arms channels 0-3 (`REG_DDMA_CH0SA 0x1200` onwards,
  `HM/halmac_reg_8822b.h:220-222`; channels beyond 0 are not used by any code read here, so treat
  them as untested).
- Whether "beacon valid" must be cleared between packets is not stated; the vendor clears it every
  time (step 1 of 1.2). The poll of 0x0205 is optional for us: a fixed wait does the same without
  reads.

What must be checked on the first run (CPU halted, no RF): the bytes at the payload address match;
`0x0205` bit 7 sets; `0x0210` stays clean; a second and third packet land at the same place (the
head does not advance by itself).

Then the real test: `fwvid` with bulk staging only (no DDMA armed), 30 packets/s, and the same lock
measurement that gave 94 % -> 82 %. Three outcomes:

| Lock | Meaning |
|---|---|
| ~94 % | The TX DMA does not touch the CPU's bus: done. 60 staged fields/s (1.9 MB/s) become possible |
| between | The DMA steals some slots (the TXFF RAM port may be shared with the CPU's bus bridge). Still likely far below 173 us, since the DMA moves words at bus speed and not one byte per EP0 beat |
| ~82 % | Same contention: the stall is in the TXFF RAM arbitration, not in host register I/O. Then only timing the transfer into the blanking remains (1.6) |

Risks: a rejected packet can wedge the TX DMA (devourer's comments at `HalmacJaguar2Fw.cpp:263-268`
and `:327-331` describe two such wedges during download); the restore at exit must put back `0x0204`
(`rsvd_boundary | BIT(15)`), `0x0101`, `0x0422`, `0x0550`, or the next bring-up must reset the chip.

### 1.4 Could the WCPU copy from TXFF itself, with no DDMA?

It can read TXFF (`0xB878_0000`, `FINDINGS.md:115-117`; the RX streamer does), but it is slower than
the DDMA and not free:

| Copier | Rate | 32 KB | Source |
|---|---|---|---|
| DDMA TXFF -> DMEM | 30 MB/s | 1084 us | `README.md:78-79` [V] |
| CPU word loop TXFF -> DMEM | 4 B / 171 ns = 23 MB/s | ~1400 us | `notes/usb2-bandwidth-ideas.md:178-190` [V] |

A CPU copy cannot run inside a picture line (each word read adds ~150 ns to one sample). It could be
interleaved with the blank-level samples of the vertical interval (one read + store between two BB
writes, ~370 ns per pair), which gives about 156 words per line and 12 KB per field: 2.6 fields per
frame, with a visible tear because there is no room in DMEM for a second buffer. **Not better than
the DDMA.** Playing pixels straight out of TXFF fails for the same reason (one bus read per 4 pixels
gives a 200/200/200/350 ns sample pattern).

### 1.5 Cheaper related change: sync during the copy

Today the output holds for the 1084 us of the DDMA (`src/fw/txvid8822b.S:19-25`). The `cwait` loop
(`txvid8822b.S:63-66`) runs from IMEM and polls a MAC register. If it really spins during the copy
(and only DMEM accesses stall), a loop that takes its circle words from **IMEM** (+25 ns per load,
`README.md:16`) could keep writing sync and blank level during the copy.

Experiment: count `cwait` iterations in a register and store the count after the copy. About 6000
(1084 us / ~170 ns) means the CPU runs during the DDMA; 1 or 2 means it is frozen and this idea is
dead. No RF needed.

### 1.6 Fallbacks if bulk OUT also stalls

- Line-grid repair in firmware: read `0x568` once per line in the front porch (a fixed ~150 ns that
  the host composer budgets), keep the expected value with a fractional accumulator, and when a line
  ran >= 1 us late drop 5 samples per late us from the next front porch. The grid then recovers in one
  line instead of never. Resolution is 1 us, so it repairs slips, it does not hide them.
- Smaller frames (only the changed rows): the stall scales with bytes.

---

## 2. Faster than 200 ns, or more bits

### 2.1 What sets the 200 ns [V + S]

- Three loops of 4 to 11 instructions and two different BB registers (`0x1bcc`, `0x0E90`) all give
  200 ns (`fable-vid-review.md:36-39`, `tx_research/LOG.md` 2026-10-27 follow-up). A TXFF or RX SRAM
  read costs ~150 ns on the same bus (`notes/usb2-bandwidth-ideas.md:178-190`).
- So the cost is the CPU-to-peripheral bridge (12 to 16 periods of the 80 MHz MAC clock [H]), and the
  LSSI serialiser is simply fast enough to keep up. **No LSSI setting can shorten it.**
- The MAC clock is already at its maximum: `REG_AFE_CTRL1` (0x0024) `[21:20]` = 0 selects 80 MHz;
  1, 2, 3 select 40, 20, 10 MHz (`HM/halmac_88xx/halmac_common_88xx.c:2580-2593`;
  `cfg_mac_clk_88xx`, `HM/halmac_88xx/halmac_cfg_wmac_88xx.c:711-723`). [S]
- The CPU clock select `0x80[13:12]` has no faster setting [V] (`README.md:12-13`).

### 2.2 (a) LSSI / 3-wire timing registers: none in the source

Everything the 8822B source does with the serial bus:

| Register | Use | Source |
|---|---|---|
| BB `0xC90` / `0xE90` | write port, `[27:20]` address, `[19:0]` data, nothing else | `API-B:994-1030` |
| BB `0x2800` / `0x2C00` + 4 x addr | "Read RF register directly", reads only | `API-B:963-986` |
| BB `0xC00` / `0xE00` byte 0 | `0x4` = 3-wire off, `0x7` = on | `API-B:1419-1421`, `:1471-1473`; `IQK-B:636-638` |
| BB `0xC08` / `0xE08` `[15:0]` | RF mode table (shutdown, standby, TX, RX nibbles), `0x3231` / `0x1111` | `API-B:2478-2489` |
| 13 us delay after a write | only in the PCIe and in-firmware builds | `API-B:1035-1039` |

- No clock divider, no read/write edge or "PI/SI" select is written anywhere for this chip. The names
  `rHSSIRead_Jaguar 0x8B0`, `rA_PIRead 0xD04`, `rA_SIRead 0xD08`, `rFPGA0_XA_HSSIParameter1 0x820` in
  `V/include/rtl8822b_hal.h:79-82`, `:98`, `:138-141` are inherited definitions; the 8822B read and
  write functions above do not use them, and the `0x820` writes in `V/hal/hal_mp.c` (`:1954`, `:2049`, `:2091`) are in
  branches for older chips. [S]
- BB `0x81C` in the 8822B init table is the AGC table port (`halhwimg8822b_bb.c:114-265`), not a bus
  setting. [S]

### 2.2 (b) A faster or parallel path to RF: none found

- The only other BB route is the MAC's indirect pair `REG_BB_ACCESS_CTRL 0x01E8` / `_DATA 0x01EC`
  (`HM/halmac_reg_8822b.h:158-159`), which is two bus writes per BB write: slower.
- A write to the `0x2C00` read window (the old "experiment 3b") would still be one BB bus write.
- Both LSSI ports sit behind the same bus, so two paths give 2.5 MS/s each.

**What is still untested and cheap** (all with `fwbench`-style loops, LO injection off, no RF):

1. `sw` to a plain **MAC** register (for example a scratch byte in page 0x01) versus the BB: tells
   whether the extra 50 ns over an SRAM read belongs to the BB crossing.
2. `sb` and `sh` to `0xB8640E91` / `0xB8640E92` (Q is `[13:8]`, I is `[19:14]`): a byte store may be a
   shorter bus cycle, and one byte holds all of Q. If a byte write does trigger the serialiser with
   the other bytes kept, a square or diamond path (one axis per write) at a higher write rate
   becomes possible. [H, low]
3. The same `sw` loop with the BB in 40 and 80 MHz mode (devourer bandwidth setting; BB `0x8AC`
   `[1:0]` and the ADC/DAC clock fields next to it, `API-B:2075-2078`, `:2144-2147`). [H, low] If the
   BB's register interface is clocked from a clock that follows the bandwidth, the MAC-to-BB
   handshake could take fewer nanoseconds. The 150 ns floor of the bus itself would remain:
   best case about 6.7 MS/s, which would move the chroma alias from 1.42 to 3.09 MHz.

If all three read 200 ns, the write rate is closed for good at register level.

### 2.2 (c) BB-side sources steered by a plain register

A BB register write costs the same 200 ns as an LSSI word, so a BB NCO would **not** be faster. Its
only gain would be the real TX DAC (more bits, full power). Candidates:

| Candidate | Registers | Status |
|---|---|---|
| NCTL (IQK) tone | `0x1b00` command, `0x1b20[31:20]` / `0x1b24[31:20]` tone index, `0x1b2c`, `0x1bcc`, one-shot `0x1b34 = 0x801` then `0x800` (`IQK-B:1401-1444`) | One-shot measurement engine [S]. Four hold attempts on this bench gave no sustained tone (`tx_research/LOG.md`, "IQK tone-engine test") [V]. Closed unless the NCTL microcode is reverse-engineered |
| OFDM "single tone" | `0x914[18:16] = 4` (`V/include/rtw_mp.h:624`), index in `0x910[6:0]`; needs `0xb00[8]`, `0xb04[3:0]` | Emits a comb with ~0.625 MHz spacing, about 156 kHz per index step, and live index writes are not clean (`LOG.md`, 2026-10-27 follow-up) [V]. My reading [H]: it is one IFFT bin replayed in blocks, so the phase breaks at every block edge. Index steps of 156 kHz and no phase continuity: not an FM source |
| OFDM continuous TX | `0x914[18:16] = 1` | Fixed PRBS pattern [V] |
| PSD | `0x910` (bit 22 start, point index), report `0xf44` (`API-B:1418-1447`) | RX measurement, no TX output [S] |
| TX CFIR / IQ compensation | `0x1bd8`, `0xC94[0]` / `0xE94[0]` (`IQK-B:492-510`) | Multiplies TX samples; with the modulators off there are none [S] |
| "dac_buf reset selection" | `0x90c[15]` (`IQK-B:629`) | NCTL mux, no host data port [S] |
| DPK, TX gap-K, DACK | - | Not built for the 8822B: its halrf supports IQK and LCK only (`tx_research/source_review.md`, section 3) [S] |
| LA capture RAM | TXFF `0x20000..0x40000` | ADC capture only; no playback direction in any source [S] |
| MP single tone | RF `0x58[1]` | The analog LO itself (`V/hal/hal_mp.c:1784-1843`) [S] |

Searching the 8822B phydm and halrf files for DAC, DC offset, NCO, sine, CORDIC, playback and pattern
finds only the "DAC clock" comments in the bandwidth switch and the items above. **No register-steered
BB source exists in this source tree for the 8822B.** The RTL8922-style held DDS has no counterpart
here (`fm-register-research.md`, section 3.5).

### 2.3 More bits or power without a new path

- RF `0x58[6:4]` (reads 5; the RF table uses 3 and 5, `fm-register-research.md` 1.3) is still the one
  untested candidate for an IDAC full-scale select [H]. If a setting scales the IDAC down, the null
  moves toward mid-scale in codes and a larger radius fits (more effective bits); if up, more power.
  The notes do not record a test. Static `lok` mode, values 3, 5, 6, 7, tone level and null position.

---

## 3. Other angles

### 3.1 Put the alias into amplitude (simulated, receiver-dependent)

- Today the samples stay on a circle, so only the phase carries information, and at 5 MS/s a phase
  sequence cannot tell 3.58 MHz from 1.42 MHz: both appear with equal deviation. [SIM: 138 kHz each
  for an intended 400 kHz chroma deviation, any luma level]
- The IDAC is a full I/Q pair. Leaving the circle adds a second free value per sample. Before the
  receiver's IF filter this changes nothing (with a zero-order hold the phase is still piecewise
  constant). **After** the IF filter it does: the filter mixes neighbouring samples weighted by their
  amplitude. An optimiser can then choose (I, Q) so that, behind a given filter, the 1.42 MHz
  component is amplitude modulation, which a discriminator ignores.
- [SIM, `opt.py`: 7-sample periodic pattern, fsc = 5/7 fs, smooth IF filter, amplitude limited to
  0.5..1.0 of full radius, constant luma]

| IF filter | Luma level (carrier offset) | Circle: chroma / alias | Optimised: chroma / alias |
|---|---|---|---|
| +-6 MHz | 0 MHz | 128 / 139 kHz | no gain (69 / 61) |
| +-6 MHz | +0.54 MHz | 127 / 139 | 178 / 21 |
| +-6 MHz | +-1.07 MHz | 127 / 138 | 255 / 0 |
| +-10 MHz | 0 MHz | 138 / 139 | no gain (73 / 66) |
| +-10 MHz | +0.54 MHz | 137 / 139 | 130 / 42 |
| +-10 MHz | +-1.07 MHz | 135 / 139 | 203 / 20 |

- Limits, all real:
  - It does nothing at a carrier offset of 0 Hz (mid-grey in today's symmetric mapping). The mapping
    would have to keep coloured picture levels away from 0, which raises the hold image.
  - The gain depends on the receiver's IF width and shape; it is designed for one filter. kepyur at
    20 MS/s has no channel filter, so the simulation's +-10 MHz rows are the relevant ones there.
  - Amplitude swings 0.5..1.0: on a radius of 14 codes the low end is 7 codes (coarse), and mean
    power drops by about 2.5 dB.
  - The simulation is steady state (flat colour, flat luma), not a picture.
  - The firmware would look up (I, Q) words instead of circle points, for example a step byte split
    into a 6-bit step and a 2-bit radius, with a 4 x 256 word table.
- Verdict: worth one afternoon in `vidsim.py` / `colsim.py` with the real line composer and kepyur's
  filter before any firmware work. Not pivotal unless that simulation holds up on a picture.

### 3.2 Cancel the alias field to field (needs 60 staged fields/s, i.e. item 1)

- The alias is the chroma sample sequence seen at the wrong frequency, so **inverting the subcarrier
  (burst and chroma together) inverts the alias** while the decoded colour stays the same, because the
  decoder references the burst. [H, follows from the sampling identity]
- NTSC hides its own chroma dots this way: 227.5 cycles per line and 525 lines flip the subcarrier
  every frame. Our field is 262 lines x 226.5 cycles (`README.md:19-22`), an integer number of cycles,
  so every field repeats the same alias pattern and the stripes stand still.
- With a field of 263 (or 261) lines the subcarrier is continuous and flips 180 degrees per field. The
  picture bytes for a given row must then be composed with the opposite polarity on alternate
  fields. For a still picture that needs two copies (no room in 48 KB at full size). For moving
  pictures staged every field it is free: the host just composes each field with the right
  polarity. That needs 32 KB x 60 per second through staging, which only the bulk path can do.
- Effect: the stripes alternate in polarity at 30 Hz. A display or a frame average shows their mean,
  which is zero; a single captured field still shows them. It does not fix the low saturation.
- Risk: kepyur calls every field "odd" today and line-count changes may move its picture by a line;
  check the field length it accepts.

### 3.3 Things that do not help

- **Both RF paths:** same bus, 2.5 MS/s each; interleaving them is a 400 ns hold per path, which
  weakens 3.58 MHz more than 1.42 MHz (sinc 0.22 against 0.55). Path A's null also allows a radius of
  8 only (`fm-register-research.md` 1.3).
- **Non-uniform write timing:** with a minimum spacing of 200 ns the mean rate stays at or below
  5 MS/s, and a real composite signal needs 4.2 MHz. Periodic non-uniform patterns give N free values
  per period against about 1.7 N in-band image positions, so some image always stays in band. [H]
- **Sample rate locked to 4/3 fsc:** alias at fsc/3 = 1.19 MHz, no better than 1.42 MHz, and the
  alias is already half-line offset (313 writes and 226.5 cycles per line).
- **VCO or synth words for the chroma** (above the loop bandwidth): they are LSSI writes too, so the
  same 5 MS/s.

---

## 4. Top three experiments

1. **Bulk-OUT staging.** Once: `0x0550` clear bit 3 / set bit 4; `0x0101 |= 0x01`; `0x0422 &= ~0x40`;
   `0x0204 = P | 0x8000`. Per frame: one bulk-OUT transfer on the first OUT endpoint with a 48-byte
   descriptor (`TXPKTSIZE = len`, `OFFSET = 48`, `QSEL = 0x10`, XOR checksum) + frame; DDMA source =
   `0x18780000 + (P << 7) + 48`. First with the CPU halted and a read-back (one 32 KB packet, then
   8192-byte chunks if that fails); then `fwvid` with staging only and compare lock with the 94 % /
   82 % pair. Restore `0x0204`, `0x0101`, `0x0422`, `0x0550` at exit.
2. **Bus matrix, no RF.** One timing loop each: `sw` to a MAC scratch register; `sb` to `0xB8640E91`
   and `sh` to `0xB8640E92`; `sw` to `0xB8640E90` with the BB set to 40 and to 80 MHz. Plus the
   `cwait` iteration counter during one DDMA (1.5). Any figure under 200 ns reopens the write rate;
   otherwise it is closed.
3. **Alias cancellation in simulation, then on air.** (a) `opt.py`-style optimisation inside
   `vidsim.py` with the real composer and kepyur's front end, to see whether off-circle samples
   survive a real picture. (b) After experiment 1 works: 263-line fields with per-field staging and
   alternating subcarrier polarity; judge on a frame-averaged capture and live in the studio.
