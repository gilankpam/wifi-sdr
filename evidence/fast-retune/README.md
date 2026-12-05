# fast-retune: how long an 8812BU sweep step spends not listening (2026-12-05)

FINDINGS "Sweep steps in milliseconds". One RTL8812BU (0bda:b812), USB 3 on bus 8 (xHCI 67:00.4,
1022:15c1), fixed gain 30 dB, CCA off, 150 ms dwell, the widths the Receiver picks (40 MHz at 20 and
40 MS/s). Tool: `build/wsdr_hop` (src/wsdr_hop.cpp); checker: `tools/hop_check.py`.

- `summary.txt`: dead time and faults per run, and every floor comparison made under the same air
  (mixed runs alternate full and FastRetune passes; il20_* and ab_* are short runs interleaved in time).
- `report-*.txt`: `tools/hop_check.py REF RUN...` output: timing breakdown per step (median / p95),
  landing per bank, noise floor per channel against the reference run.
- `settle-live.txt`: banks after a live hop's last read-back until the new channel's lines show.
- `regs-per-channel-40mhz.json`: BB 0x800-0x1ffc and RF A/B 0x00-0xff after a full tune of 36, 52,
  100, 149 (`--dump`); what differs between channels.
- `runs/*.jsonl.gz`: every run's per-step log (the `cfg` line holds the settings). The PSD files the
  reports read (`.psd`, `.hpsd`, ~1.3 GB) are not kept; rerun with `run.sh` to regenerate them.

Run names: full = Session::tune (SetMonitorChannel) + stream restart, as Receiver::sweep; fast =
FastRetune + the same restart; fastd = fast with a 2 ms drain and no gap; fastt = fastd with 64 bulk-IN
transfers instead of 256; live = the stream stays up, hops written the table way, IGI toggled when the
AGC table changes; mk* = centres whose 40 MHz-comb offsets differ (landing check); x* = 6 <-> 36;
st* = live settle runs; mix* = full and fast on alternate passes.
