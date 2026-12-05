# Draft issue for OpenIPC/devourer: FastRetune leaves the gain off after a hop that changes the AGC table (8822B)

Status: **draft, not filed.** To file: open an issue at OpenIPC/devourer with the title and body below, then put
its number here and in wsdr-studio `docs/MULTISTATION.md`. The fix it proposes is small enough to send as a PR
with the issue (see "Proposed fix"). Evidence: wifi-sdr branch `fast-retune-probe` (3559d2b),
`evidence/fast-retune/`, FINDINGS "Sweep steps in milliseconds".

---

**Title:** Jaguar2 FastRetune: RX gain off by up to 3.8 dB after a hop that changes the AGC table (0x958), until an IGI toggle

**Summary**

On the RTL8822B, `FastRetune` (the software path, `HalJaguar2::fast_retune`) can leave the receive gain wrong.
After a same-band hop that changes the AGC table index (0x958), the gain is off by up to 3.8 dB and stays off
for as long as the radio sits on that channel. A full `SetMonitorChannel` to the same channel gives the right
level. The difference is the full path's `igi_toggle()` (IGI − 2, then IGI, on both paths), which
`fast_retune` skips on purpose (the "No per-hop RX kick" comment).

That comment's measurement was the beacon catch rate, which a few dB of gain does not change. A fixed-gain
receiver that measures levels does see it.

**Setup**
- RTL8812BU, USB 3, desktop xHCI.
- Fixed IGI (30 dB of gain in our mapping), CCA off, 40 MHz width.
- Channels 36 → 52 → 100 → 149 (centres 38/54/102/151), and a second list 38/53/103/147.
- The level was read from the baseband's LA capture: the noise floor, as the median over bins of the
  10th-percentile PSD. The receiver stayed up across the hop: FastRetune's register writes went through while
  a capture ran, and the stream was not restarted.
- Passes were interleaved (full tune / hop / full tune / hop), because one channel's floor drifts by several
  dB with a neighbour's traffic.

**Result** (floor after a FastRetune hop, minus the floor after a full tune, same channel, same air)

| After the hop | ch 36 | ch 52 | ch 100 | ch 149 |
|---|---|---|---|---|
| nothing more (as FastRetune does today) | −3.66 | −3.78 | +3.79 | −0.18 |
| plain rewrite of the IGI (0xc50/0xe50, same value) | −3.55 | −3.69 | +3.39 | +0.12 |
| `igi_toggle()` when 0x958 changed | +0.05 | −0.06 | +0.21 | −0.06 |
| `igi_toggle()` on every hop | +0.05 / +0.02 | +0.00 / +0.10 | +0.07 / −0.03 | −0.00 / +0.00 |

- The offset follows the AGC table change: 0x958 differs between these channel groups.
- It persists: no drift back over the dwell (150 ms, about 730 banks at 40 MS/s).
- Rewriting the same IGI value does not re-latch it; only the toggle does.
- At 20 MS/s, with the toggle only when 0x958 changed, the deltas were within 0.10 dB.

**Who is affected:** a fixed-IGI receiver (`cfg.rx.igi`) that hops with `FastRetune` and reads levels:
spectrum and noise floor, and probably the RSSI in the PHY status, though we did not measure that. Users who
call `SetMonitorChannel`, or who restart their capture after the hop, do not see it. In our own receiver a
stream restart after FastRetune measured within 0.12 dB of a full tune.

**Proposed fix:** in `HalJaguar2::fast_retune`, compare 0x958 before and after the hop's writes, and call
`igi_toggle()` when it changed. Hops within one AGC group keep today's cost. A hop across groups pays four BB
writes. Alternatively, toggle on every hop and accept the round trips.

**How to check it:** hop between ch 36 and ch 100 at fixed IGI with the receiver kept up, and compare the
floor (or PHY-status RSSI from a parked source) against `SetMonitorChannel` to the same channels, interleaved.
Before the fix it differs by about 3.5–3.8 dB; after it, by less than about 0.2 dB.

---

Notes for whoever files it:
- **The cross-band case is different:** FastRetune falls back to the full channel set there, which toggles the
  IGI already.
- **Coverage:** the 8822C/E (Jaguar3) and 8821C were not measured. Say so if asked.
- **Firmware path:** the firmware hop (`DEVOURER_FASTRETUNE_FW`, H2C 0x1D) sets `IQK_UPDATE_EN=1` but was not
  measured for this either. Our streamer replaces the vendor firmware, so we could not run it.
