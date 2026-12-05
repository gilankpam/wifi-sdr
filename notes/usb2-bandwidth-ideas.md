# More continuous IQ over a weak USB 2 host: ideas, measurements, ranking (2026-12-05)

Target: M5Stack Cardputer Zero (CM0, dwc2 host, Genesys USB 2 hub, r8152 Ethernet on the same hub) with the
RTL8812BU. Starting point: 2.5 MS/s continuous is clean, **5 MS/s continuous fails at once** ("bank 0 ended
1693.6 us after due", budget 1618.4 µs). All numbers below were measured on the Cardputer on 2026-12-05 with
`/tmp/review/wsdr_probe` (cross-built from this tree), each run under `flock /tmp/wsdr-dongle.lock`.
Evidence: `evidence/usb2-ideas/`.

> **Correction (2026-12-05, after building it): half-pack does not work in the real streamer.** The
> timing below was measured with the C2H DMA reading bank 0 while the CPU gathered bank 1. The streamer
> needs both in the same bank, and there the chip allows one master at a time: CPU loads from the bank
> the DMA reads come back as the DMA's word (~7 % of them), CPU stores into it corrupt every packet
> (FINDINGS "One master per ring bank", `evidence/usb2-ideas/halfpack-bank-conflict.txt`). Taking turns,
> packing a sample costs the bank more time (257 ns) than shipping it raw (~191 ns on the Cardputer), so
> idea 1 is dead and 5 MS/s continuous stays out of reach on the Cardputer. Idea 2 (the 5/10 MHz widths)
> is unaffected.

## Result in one paragraph

Two things work, and they add up. **(1) Half-pack on the chip:** the CPU packs half of each bank to
4 B/sample *while* the raw half is on the wire. The C2H DMA and the CPU do not slow each other. A bank then
costs **1308 µs instead of 1733 µs** on the Cardputer (budget 1618 µs): 78,000 simulated banks, worst 1517 µs,
none over budget, every packet and every packed word checked. That is 5 MS/s continuous with 19 % margin
where today it has −7 %. **(2) The 5 MHz width was never applied** (`--bw 5` silently meant 20 MHz). With it
applied the whole baseband and the LA clock are divided by 4, and **5 MS/s is then a properly filtered
±2.5 MHz channel** instead of a 20 MHz channel folded 4 times (noise floor about 6 dB lower, no aliases from
the rest of the 20 MHz). Same USB cost. Nothing found gives more than 5 MS/s continuous over USB 2: 10 MS/s
needs the CPU to pack a sample in under 100 ns and one bus read alone takes 150 ns.

## Ranking

| # | Idea | Verdict | Gain |
|---|---|---|---|
| 1 | Half-pack overlapped with the C2H DMA (idea 2) | ~~works, build it~~ **dead** (see the correction above) | measured 1733 → 1308 µs a bank, but only with the DMA and the CPU in different banks |
| 2 | 5 / 10 MHz widths as the anti-alias filter (idea 5) | **works, build it** (small) | clean ±2.5 MHz at 5 MS/s; at 2.5 MS/s 2 folds instead of 8. Quality, not rate |
| 3 | Tolerate one late bank instead of restarting (new) | not built, cheap, recommended | a rare host stall costs 1.6 ms of samples, not a ~150 ms restart |
| 4 | Transport tuning: transfer size, queue depth, 512-multiple packets, RX aggregation, no-wait requests, trailer merge (idea 1) | **dead** | best case ~35 µs of the 115 µs needed |
| 5 | dwc_otg instead of dwc2 | needs owner decision; **not recommended** | at most ~170 µs per bank if its per-packet cost were zero; unmeasured |
| 6 | Faster on-chip reads, DDMA (idea 3) | **dead** | — |
| 7 | Raw-ADC dma 11 with two samples per word (idea 4) | **dead** | — |
| 8 | Full on-chip pack / 10 MS/s over USB 2 | **dead** (confirmed) | — |

## 1. Half-pack overlapped with the C2H DMA — works in shipbench, not in the streamer (correction above)

Tool: `wsdr_probe shipbench` + `src/fw/shipbench8822b.S` (new, uncommitted). `--plan BYTES:GN,...` is one
bank's schedule: each step issues a C2H packet of BYTES payload out of LA bank 0 and, while it is in flight,
gathers GN samples of bank 1 (low 32 bits of each 8-byte word) to 4 B/sample; all times are stamped on the
chip clock (REG 0x568). LA stopped, pattern data, every packet compared on the host, gathered words read back.

**Contention (the question that decides the idea): none worth the name.**

| Run (`shipbench --pid 0xb812 ...`) | Gather | Packet (16352 B) |
|---|---|---|
| packet alone (`--nreq 1 --gn 0`, first revision of the probe) | — | 420 µs median (398–432) |
| gather 1024 samples alone | 263 µs | — |
| gather 1024 while the packet is in flight | **263 µs** | 432 µs median (402–454) |

The gather costs 257 ns per sample whether or not the DMA is running; the packet is ~3 % slower.
(`shipbench-base.txt`, `shipbench-b2.txt`.)

**A whole bank, simulated with the real transport** (`shipbench-plans2.txt`, `shipbench-soak.txt`):

| Plan | Mean | Worst | Banks |
|---|---|---|---|
| today: `16352:0,16352:0,16352:0,16000:0,144:0` (4 raw + trailer) | 1733 µs | 2035 µs | 4000 |
| half-pack: `16352:1536,16352:1536,12288:1024,4160:0` | **1306–1308 µs** | 1409, 1415, 1454, 1517, 1429 µs | 4000 + 4000 + 20000 + 20000 + 30000 |

Budget at 5 MS/s: 1618.4 µs. Over 1618 µs: 0 of 78,000. Over 1450 µs: 2 of 20,000. The banks ran back to
back, which is harder than the real schedule (the real one waits for the next bank). 34,000 of them ran with
MAC RX on (`--rx-on`), as the streamer needs.

The half-pack plan: packet 1 ships raw samples while the CPU packs 1536 samples of the second half; packet 2
ships raw while the CPU packs 1536 more; packet 3 ships those 3072 packed samples (12288 B) while the CPU
packs the last 1024; packet 4 ships them (4096 B + 64 B for the three saved samples and the stamps). The
CPU's gathers are sized to end before the packet they overlap, so the gather loop needs no polling.

Limits found on the way:
- A packet must stay ≤ 16360 B payload: 16376 B payload overflows the host's 16 KiB transfer and costs a
  second transfer (+30 µs, `shipbench-plans.txt`, the `16376` plans: 1335 µs against 1301 µs).
- The gather to RX SRAM (`--dst 0xb8702000`) costs the same as to TXFF (257 ns/sample); to DMEM it costs
  171 ns, but C2H has no known DMEM address.
- Other splits (5 packets, 1600-sample gathers) were not better. The CPU gathers for 1052 of the 1308 µs,
  so this is close to the floor for 4 B/sample. Packing to 3 B/sample (12+12 bits, drops the 8
  state bits) would save about another 100 µs of wire time for a few more instructions per pair; not tried.
- The same scheme at 2.5 MS/s buys nothing useful and 10 MS/s is out of reach (below).

**What to build** (new firmware `stream8822b.S` mode + host unpack; this note proves the timing, not the
feature):
- Per bank, inside the window where the ADC is in the other bank (as today): descriptor 1 over samples
  0..2 (saved first), raw payload bytes [24, 16376); descriptor 2 at [16352, 16376), raw payload
  [16376, 32728); pack samples 4091..8191 in place from byte 32728 on (the write pointer stays behind the
  read pointer); packets 3 and 4 as above; the three saved samples and the four stamps go at the end of
  packet 4. The 168-byte trailer packet and the 128-byte prefix copy disappear.
- Host: four packets per bank, lengths 16352 / 16352 / 12288+ / ~4180; the staleness check moves to the
  two raw descriptors and the sentinel.
- Path B / dual path (dma 4): pack bytes 0..5 of each word instead (6 B/sample); not measured.
- Expected on the desktop xHCI: about 3 × 363 µs ≈ 1100 µs against 1454–1475 µs today.
- Not yet shown with the LA running: the gather reading a bank the ADC has just left. Descriptor writes
  into that bank already work today in the same window, so the risk is low.

## 2. The 5 / 10 MHz widths — works, and was never on

`Session` mapped every width except 40 and 80 to 20 MHz, so `--bw 5` and `--bw 6` (now `--bw 10`) were plain 20 MHz (the
"LA word rate is unchanged in the narrowband modes" result came from that; `r8ac` read `0xf00f0000` in all
three). Fixed in `src/session.cpp` (two `case` lines). With devourer's narrowband re-clock really applied:

- **LA word rate** (`wsdr_probe latime --bw B --rate R --d-us 2000`): `--bw 5`: 10002 words in 2000 µs at
  rate 2 (5.0 MS/s), 2500 at rate 4 (1.25 MS/s). `--bw 10`: 20008 at rate 2 (10 MS/s), 5000 at rate 4
  (2.5 MS/s). So **fs = 20 MHz >> rate at 5 MHz width and 40 MHz >> rate at 10 MHz width.**
  (`latime` still prints the 80 MHz formula.)
- **Noise-floor shape** (`wsdr_probe tapscan --bw B --igi 0x24 --nocca --plan nb.plan`, then
  `tools/nb_psd.py`; `narrowband-psd.txt`). dB relative to the centre, 16 equal bands across the span:

  | Width, rate | fs | Floor |
  |---|---|---|
  | 20 MHz, rate 1 | 40 MS/s | flat to ±9 MHz, −20 dB outside |
  | 20 MHz, rate 4 | 5 MS/s | flat: the ±9 MHz band folded 4 times |
  | 10 MHz (`--bw 10`), rate 1 | 20 MS/s | flat to ±4.4 MHz, −20 dB outside |
  | 5 MHz (`--bw 5`), rate 1 | 10 MS/s | flat to ±2.4 MHz, −17 dB outside |
  | 5 MHz, rate 2 | 5 MS/s | flat (−2 dB at the edges): the ±2.5 MHz band, sampled once |

  The floor rms falls from 35 (20 MHz) to 15–19 (5 MHz), i.e. about 6 dB, as a 4 times narrower band should.
- **Streaming** (`narrowband-stream.txt`; `StreamCfg::clk_shift` added so the bank period follows the divided
  clock): `stream --bw 5 --rate 3 --seconds 10` = 2.5 MS/s, 3052 banks, 0 stale. `--bw 10 --rate 4` =
  2.5 MS/s, 5 s, 0 stale. `--bw 5 --rate 2` = 5 MS/s: continuous fails on the deadline as at 20 MHz
  (1691.6 µs), gapped is clean.

What it gives: at **5 MS/s use `--bw 5 --rate 2`** (clean ±2.5 MHz); at **2.5 MS/s use `--bw 5 --rate 3`**
(the ±2.5 MHz band folded twice instead of ±9 MHz folded 8 times; this works on the Cardputer today). A clean
2.5 MS/s needs 5 MS/s from the chip and a decimator on the host, so it needs the half-pack too. The 10 MHz
width at 10 MS/s is a clean ±5 MHz channel but 80 MB/s: gapped only on USB 2.

To build: `Receiver` picks width 5 with rate_sel − 2 for 5 and 2.5 MS/s on the 8822B (and reports the real
span); `wsdr_probe latime`/`snap` use the divided clock. The 8822C has no narrowband path in devourer.
Not measured: a known signal near the band edge (alias rejection in dB), and whether the RF18 re-latch edge
holds across `Session::tune` in these widths.

## 3. Tolerate a late bank — not built

The 10 s stream at 2.5 MS/s had one bank that took 2673 µs to ship (typical 1700). At 2.5 MS/s that is
absorbed; at 5 MS/s with half-pack (310 µs of slack) a stall like that ends the stream, and the Receiver
restart costs ~150 ms. In 78,000 back-to-back half-pack banks the worst was 1517 µs, so these are rare, but
the Ethernet (SSH) shares the hub. The chip's schedule is open-loop and recovers by itself; the host could
mark that one bank as lost and carry on. Small change in `Stream8822b::run` (deadline → flag, not throw).

## 4. Transport tuning — dead

Per packet on the Cardputer: **~34 µs fixed + 23.9 ns/B (41.8 MB/s)**: 16352 B 426 µs, 8168 B 230 µs,
4160 B 132 µs, 144 B 45 µs. A raw bank is 4 × 426 + 45 ≈ 1750 µs.

| Tried | Command | Result |
|---|---|---|
| Queue depth 64 | `--nreq 4 --depth 64` | 1704 µs, same as depth 16 |
| 32 / 64 KiB host transfers | `--nreq 4 --xfer 32768 / 65536` | slower (1750 / 1794 µs); libusb splits them and data arrives out of order (23 of 32 packets bad at 64 KiB). Keep 16 KiB |
| Packet = exactly 16384 B (no short packet) | `--nreq 4 --bytes 16360` | slower: 1809 µs. The chip ends it with a zero-length packet, so two packets never share a host transfer |
| RX aggregation on | `--set 0x10c=0xf5a4` with 0x280 = default, `0xa0000a20`, `0xa000ff40` | no effect: one packet per transfer, 1750–1761 µs |
| Next request without waiting for the busy bit | `--nreq 4 --nowait` | only the first packet of each four arrives. Requests are not queued |
| Fewer, larger packets | — | the 14-bit length caps a packet at 16383 B; 4 × 16383 = 65532 < 65536 + stamps, so a raw bank cannot drop its fifth packet. With half-pack the trailer goes away anyway |
| 8 × 8 KiB | `--nreq 8 --bytes 8168 --spacing 8192` | 1841 µs |

(`shipbench-b2.txt`, `shipbench-agg.txt`; the `--nreq/--gn/--nowait/--spacing` flags are from the first
revision of the probe and were replaced by `--plan`.)

dwc2, read-only (`cardputer-host.txt`, `dwc2-irq.txt`): host DMA on, `max_transfer_size` 65535,
`uframe_sched` 1, 8 channels; the interrupt line runs at ~8000/s idle (SOF). 1200 extra 16 KiB packets cost
about 1.25 interrupts each and 1200 extra 2 KiB packets under 1 each, so there is no NAK interrupt storm:
the fixed cost is one completion + one transfer start per packet. `ondemand` governor, reading 1.0 GHz when
sampled; not changed.

## 5. dwc_otg instead of dwc2 — owner decision, not recommended

Would need a boot-config change (`dtoverlay=dwc2` → the downstream `dwc_otg` host driver) and a reboot. The
most it can remove is the ~34 µs per packet, 170 µs per raw bank, which would put a raw 5 MS/s bank at about
1580 µs of 1618: still without margin. Unmeasured, and half-pack makes it unnecessary.

## 6. Faster on-chip reads — dead

`shipbench --plan 0:1024 --src S --dst 0x80208000` (gather into DMEM, `read-latency.txt`):

| Source | Per sample (one read + one DMEM write) |
|---|---|
| TXFF bank, 0xB87B0000 | 171 ns |
| TXFF through KSEG0, 0x987B0000 | 171 ns |
| TXFF below the ring, 0xB8782000 | 171 ns |
| RX SRAM, 0xB8702000 | 171 ns |
| DMEM, 0x80204000 | 46 ns |

The ~150 ns is the peripheral bus, the same for every SRAM behind it and every alias; only the CPU's own RAM
is fast. A byte or halfword load is one bus read as well, and MIPS16 SAVE/RESTORE only reach the stack.
DDMA moves 15 MB/s: a 64 KiB bank takes 4.4 ms, longer than the 1.64 ms it has, and it cannot stride.
Not tried: lh/lb timing, a C2H address that maps DMEM (none is known; it would cut the gather to 171 ns).

## 7. Raw-ADC dma 11 with two samples per word — dead

With the 5 MHz width really applied, dma 11 at rate 0 is a believable 40 MS/s raw ADC stream (20 M words/s,
analog filter about −3 dB at ±9 MHz and −7 dB at ±11 MHz, `narrowband-psd.txt`). At lower rates the chip drops whole words and the
two samples inside a word stay 25 ns apart (the rate-1 and rate-2 spectra are no longer a filter shape when
read as evenly spaced). Pairs of samples 25 ns apart every 200 ns can only rebuild a band 10 MHz wide in
total, and dma 11 is before the DFIR: the analog filter passes 20 MHz. So there is no rate where one word
carries two usable samples.

## 8. Full on-chip pack, 10 MS/s — dead (confirmed)

10 MS/s needs ≤ 4 B/sample on the wire (41.8 MB/s) and so every sample packed in under 100 ns of CPU; the
gather is 257 ns to TXFF or RX SRAM and 171 ns even to DMEM. The continuous ceiling over USB 2 on this chip
is 5 MS/s; above it only gapped capture.

## Side findings

- **EP0 SRAM reads on the Cardputer are not exact.** In some 64-byte EP0 packets, bytes 62..63 come back as
  a copy of bytes 2..3 of the same packet (deterministic, depends on the data; about 1 packet in several
  hundred with this pattern). This is the "gather word 2927" error: the chip memory is right (the same word
  read in the middle of a short read is correct, and bulk C2H of the same data is correct). It affects
  `ring`, `snap`, `tapscan` and any pattern check over EP0 on this host: a few wrong samples per snapshot.
  Whether the desktop shows it is unknown (no Realtek adapter was on the desktop today). `ep0-read-glitch.txt`.
- `shipbench --rx-on`: MAC RX frames arrive between C2H packets (expected; the streamer skips them).
  Two 40000-bank `--rx-on` runs did not finish inside the batch's 75 s limit (they need ~57 s); in one a
  stray had desynchronised the bench's own parser (fixed), the other is unexplained and did not reproduce in
  30,000 banks.

## Working tree (branch `packbench`, nothing committed)

- New: `src/fw/shipbench8822b.S`, `wsdr_probe shipbench` (+ `--src`, `--plan` reuse), `tools/nb_psd.py`,
  `evidence/usb2-ideas/`, this note.
- Changed: `src/session.cpp` (widths 5 and 6 reach devourer), `src/stream88xx.{h,cpp}`
  (`StreamCfg::clk_shift`), `src/bulkin88xx.h` (`InOrderReader` transfer size, default unchanged),
  `CMakeLists.txt`.
- From before, untouched: `packbench8822b.S` and `wsdr_probe packbench`.
- Cross-build: `/tmp/claude-1000/s/346677377848/scratchpad/build-arm64-review` (all targets build; GLIBC ≤ 2.38).
  On the device: `/tmp/review/wsdr_probe`, `irq.sh`, two plan files.
