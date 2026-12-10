# Review of the VideoTx plan (library class, C++ composer, wsdr_vtx)

Date 2026-12-10. Review only: no hardware, no build, no repo edit except this file. Plan read:
`/tmp/claude-1000/s/374296351438/scratchpad/videotx-plan.md`. Code read at 8c6ba48:
`src/wsdr_txprobe.cpp` (fwvid branch `:1213-1499`, `TxLog` `:375-475`, `run_tx` `:775-850`, exit path
`:1560-1596`), `src/rtlreg.*`, `src/cpu88xx.*`, `src/session.h`, `src/receiver.h`, `CMakeLists.txt`,
`src/fw/txvid8822b.S`, `tx_research/fmvideo/colour_field.py`, `vidcomp.py`.

Nothing below was run. Line numbers are from the files as read.

## 0. Verdict

The split (core / composer / thin CLI) is right and `VtxField` is the right seam. The plan is safe to
build after the changes in section 5. Three of them fix things that are wrong or fragile **today** and
that "moved verbatim" would carry into the library. Most of the rest make the plan smaller.

---

## 1. Correctness: what would break or is already broken

### 1.1 `frame()` must wait for the previous copy, not drop (plan section 1, 3)

- Plan: `frame()` is non-blocking and returns false while a copy is pending; the CLI drops.
- Today the loop waits for `CTRL == 0` (up to 200 ms) and then stages (`wsdr_txprobe.cpp:1437-1442`).
  That is why 60 frames/s works.
- With drop-if-pending at 60 frames/s: a frame armed just after a field start is consumed up to
  16.58 ms + 1.08 ms later, which is longer than the 16.67 ms frame period. The arm phase drifts
  by 0.09 ms per frame against the 60.32 Hz field, so about every 3 s there is a stretch of roughly
  12 frames in which every second frame is dropped. [reasoned from the measured field rate and copy
  time, not measured]
- Change: `frame()` blocks until the pending copy is acknowledged (bounded, throws after 200 ms as
  today), then stages and arms. The order check, stage, arm must stay: staging while a copy is pending
  would overwrite the bytes the DDMA is about to read.
- This also removes the two meanings of `false` (busy or bulk failure). A bulk failure throws.

### 1.2 The pad branch of the bulk descriptor is wrong (latent, `wsdr_txprobe.cpp:1410-1414`)

- When `48 + len` is a multiple of 512 the code sets `1u << 28` in dword 0. `PKT_OFFSET` is dword 1
  bits [28:24] (`ref/88x2bu-20210702/hal/halmac/halmac_tx_desc_nic.h:199-200`), so the right value is
  `dw1 |= 1u << 24`.
- Never taken today (32020 bytes), so nothing has shown it. In a library it will be taken by some
  field one day.
- Smallest fix: `start()` throws when `(48 + pic_len) % 512 == 0` and the pad code is deleted. The
  composer's sizes never hit it.

### 1.3 Arming switches the LO on before the picture exists (`wsdr_txprobe.cpp:1310-1313`)

- Arming writes RF 0x00 TX mode and gain, then RF `0x58[1] = 1`. That is the CW-tone arming: the
  adapter radiates the full LO carrier from this point until the firmware's first circle word clears
  bit 1 (`low = v0 & 0xfd`, `:1323`). In between come the firmware load and about 42 KB of DMEM writes
  with read-back. [S for the sequence; the burst itself was never looked for in a capture]
- The bit is not needed: the circle words carry bit 1 = 0 whatever `v0` held.
- Change: do not set `0x58[1]` in `VideoTx::start()`. One hardware check: the still decodes as
  before, and an RX capture of the start shows no carrier ahead of the first field.
- This is the one place where "verbatim" should not be followed.

### 1.4 Teardown must be one path that cannot be skipped

Today, if the frame loop throws ("frame copy never acknowledged", `:1441`, or 20 bulk failures,
`:1456`), control leaves the branch with:

- the CPU still running (no `cpu.halt()`),
- `0x0550`, `0x0101`, `0x0422`, `0x0204` not restored (the restore sits after the loop, `:1474-1478`),
- only the `armed` path's RF/BB restore run (`:1561-1570`), which then writes LSSI words while the CPU
  is still writing the same port.

For the class:

- One private `noexcept` teardown used by `stop()`, by the destructor, and by `start()` when it fails
  half-way. Order: wait for a pending copy (bounded), **halt the CPU**, read the status block, restore
  the four MAC bytes, RF `0x58[1] = 0`, `0x808[29:28] = 3`, then the saved RF/BB values in reverse.
- Host LSSI writes only after the halt.
- Reading the block after the halt (the plan's order) is fine and better than today: `Reg::ddma`
  works with the CPU off (`Cpu8822b::load` does it, `src/cpu88xx.cpp:44-61`), and a host DDMA while
  the firmware runs leaves its length in CTRL, which the firmware takes for an armed copy
  (`txvid8822b.S:47-55`).
- For the same reason: **no live `status()` while playing**, ever. Say so in the header.

### 1.5 Register list (complete, from the code)

| What | Width | Saved today | Note |
|---|---|---|---|
| BB 0x0808 [29:28] | 32 | TxLog | forced to 3 before the replay (`:1496`) |
| RF(p) 0x00 [19:16], [4:0] | 20 | TxLog (once) | |
| RF(p) 0x58 | 20 | TxLog | bit 1 forced to 0 before the replay (`:1495`) |
| BB 0x0cb0, 0x0eb0, 0x0cb4, 0x0eb4, 0x0cbc, 0x0ebc | 32 | TxLog | |
| RF(p) 0xdf [4] | 20 | TxLog | restored first (reverse order), so the IDAC is back on the LUT before 0x58 is rewritten |
| MAC 0x0550, 0x0101, 0x0422 | 8 | locals | |
| MAC 0x0204 | 16 | local | restored as `old | 0x8000` |
| MAC 0x1208 | 32 | not saved | written 0 before start; nothing to restore |
| MAC 0x0080 | 16 | never restored | only with `--cpuclk`; drop the flag |

- The "(reg, old value) pairs" list needs three kinds (BB 32-bit, RF through LSSI, MAC byte/word) and
  the `| 0x8000` special case. Do not build a generic journal: a fixed arm function and a fixed
  restore function that mirrors it are shorter and easier to check against this table.
- RF reads go through `0x2800/0x2c00 + 4 * addr` (`TxLog::rf_get`, `:410-412`), writes through
  `0x0c90/0x0e90` (`:422-426`). Copy those two helpers; nothing else of TxLog is needed.

### 1.6 Start-up order and checks that must survive the move

- `CTRL = 0` (`:1365`) must be the last DDMA-related host action before `cpu.start()`. The last host
  DDMA is the block write to DMEM 0x1000; if its length stayed in CTRL the firmware would re-run that
  copy at its first field start.
- `(void)r32(0x0568)` right after `cpu.start()` (`:1375`).
- Validation, all in `start()` (today spread over `:1273-1276`, `:1291-1292`, `:1299-1302`):
  - `0x1440 + 4 * runs.size() <= dmem_off`, `dmem_off + dmem.size() <= 0xC000`, both multiples of 4;
  - picture region inside `dmem`, `pic_off` and `pic_len` multiples of 4, `pic_len < 2^18` (the
    firmware tests CTRL bits [17:0]);
  - `resume_run < runs.size()`, `slot_samples >= 1` when there is a picture region.
- Read-back verify: today it only prints (`:1354-1362`). In the class a mismatch throws.
- `frame()` on a field without a slot throws.
- Chip check: `VideoTx` is 8822B only (`Cpu8822b`). Throw on any other chip instead of trusting the
  caller.
- Circle clipping: the points are clamped to 0..63 one by one (`:1328-1329`). With the centre taken
  from the LOK value of an arbitrary adapter the circle can clip (path A's null was near (47, 8)).
  Reduce the radius to what fits and report the radius used; a clipped circle is a carrier plus
  distortion.

### 1.7 Session options the plan does not mention

- `thermal_track = false` (`wsdr_txprobe.cpp:367`). devourer's 2 s thermal tick writes RF registers
  from the host; with the CPU owning the LSSI port that corrupts samples and stalls. `wsdr_vtx` must
  set it, and `vtx.h` must say that the session has to be opened that way (`VideoTx` cannot see it).
- After `stop()` the chip has no vendor firmware and its CPU is halted. That is the state every wsdr
  tool leaves; say it in the header for the studio.

### 1.8 txprobe as a front end

- The `VideoTx` object must go out of scope inside the fwvid branch, so its teardown runs before
  txprobe's final recovery writes (`:1573-1588`). Those stay and are compatible (they clear
  `0x58[1]` on both paths and read `lo_off` from path A with the CPU already halted).
- The `armed` flag is no longer needed for fwvid.
- The register journal will no longer contain the fwvid writes. `tx_research/LOG.md` states "RAM-only
  register writes, every one logged" as a bench rule. This is the owner's call: either accept it for
  fwvid (the sequence is fixed code now) or give `VideoTx` a one-line write hook. I would accept it and
  note it in the README; a hook is machinery for one caller.
- `.vidb` files with an IMEM blob (`h[5] != 0`): reject. `VtxField` has no IMEM part and the pinned
  layout never produces one.

### 1.9 Composer equivalence: "byte-identical" will probably fail by a few bytes

Things the port must copy exactly (`colour_field.py`, `vidcomp.py`):

- Every line is two pixel runs, A (`NA = 313 - 20 - W` samples) and B; no const runs.
- Field order 10..262 then 1..9; shared segments deduplicated by content in first-use order, padded
  to 4; then the pinned buffers in key order, padded to 4 (`vidcomp.py:24-39`).
- `key(i) = (i // (2 S)) * 2 + i % 2`; a buffer shows the mean of rows `b, b + 2, ...`; it is composed
  with the line number of the first line that uses it (`colour_field.py:107-116`).
- `fb0 = (0x1440 + 4 * runs + 0x3f) & ~0x3f`; `RESUME = 2 * slot_lines`;
  `SLOT = round(slot_lines * 63.2765 / 0.2 - 6)`; `FILL = step(0)` as a signed 32-bit value.
- `step()`: `np.round` is round-half-to-even. Use `std::nearbyint`, not `std::lround`.
- Burst: 12 samples from `NA`, `G * 20 * -sin(w)`; picture from `NA + 20`; setup 7.5, gain 92.5.

Why exact identity is unlikely:

- Python computes `y`, `u`, `v` and the row mean in float32 (`rgb @ [.299, .587, .114]` through
  NumPy's matmul) and the rest in float64. A C++ loop will differ by one float32 ulp now and then,
  which flips a rounding when the value sits within about 1e-5 of a half. Expect a few bytes per
  frame off by one. [H]
- The Python test card draws text with PIL's bitmap font (`colour_field.py:74-76`); the C++ card
  cannot match it.
- Python's defaults are `--G 2.0 --width 236 --lines 240 --share 1`; the plan's are 1.3, 258, 230, 2.
  The cross-check must pass all four.

Change the acceptance rule: header, run list and layout identical; pixel bytes within 1 step, with the
count of differing bytes reported. Feed both composers the same RGB24 frame (the Python `.card.png`
converted to raw, and one testsrc2 frame).

How to run it: the plan has no way to get the C++ composer's output into a file, and "then vidsim.py +
kpcol" needs one. Smallest: the `.vidb`/`.vidf` **reader** that txprobe needs anyway lives in
`vtx.cpp`, and a small offline test program (like `recording_test`) reads the Python files, composes
the same frame in C++ and compares. No writer, no hardware. If that passes, vidsim.py on the Python
file already covers the C++ output and the separate vidsim step can go.

---

## 2. Simplicity: what to drop, merge or shrink

| Plan item | Proposal |
|---|---|
| `NtscOpts { width, lines, share, slot_lines, G, dev_mhz }` | Constants. 258 x 230, share 2, slot 18, dev 2.5 are tied together by DMEM size and the copy time, and the caller's RGB size depends on them. Keep at most `G`. One configuration also means one cross-check |
| `VtxOpts::path`, `::radius` | Drop. Path B, radius 14 (reduced only if it would clip, 1.6). Keep `gain` and the centre |
| `VtxField::lines` | Drop; it only feeds `field_us / lines`. `Status::field_us` is enough |
| `NtscComposer::field(rgb)` and `frame(rgb)` | `field()` is the fixed structure plus `frame(rgb)` copied into the picture region. Write it that way so there is one picture path |
| `frame()` returning bool | Blocking, void (1.1) |
| `--fps` and the drop logic in the CLI | Drop. `frame()` blocks, the source paces (`ffmpeg -re`, already in the example). No pacing code at all |
| `--pid` | Drop; only 0xb812 works. `--bus/--port` stay optional |
| Runtime licence line | Put it in `--help` and the README |
| `--vid-bulk`, `--fb-file` | Drop, as planned |
| `--cpuclk`, `--vid-sync/black/white-khz`, the fwvid `--fw-count` limit, `--lok-ci/--lok-cq` | Drop from fwvid with the B/W path: the clock question is closed, the level flags only served `--fb-file`, and a field limit is not in `VideoTx` |
| Register-window staging (`sram_write` branch) | Drop; bulk only, as planned |
| Generic save list | Fixed arm and restore functions (1.5) |
| `test_card` | Keep, without text: bars, ramp, blocks. It is the "known picture" the RX tests need without ffmpeg |
| JSON events | `armed` and one final status line. No per-frame events |

Kept as planned: no thread in `VideoTx` (unlike `Receiver`), `Session &` passed in, no channel or
duration policy in the library.

One detail for the CLI: `std::signal` on Linux restarts a blocked `read()`, so SIGINT or the
`--seconds` deadline would not interrupt a blocked stdin read. Use `poll()` with a timeout on stdin
(or `sigaction` without `SA_RESTART`).

---

## 3. The plan's open questions

1. **Is `VtxField` the right seam?** Yes. It is exactly the `.vidb` + `.vidf` header content, so
   txprobe's files, the C++ composer and the offline test all meet in one struct, and the core never
   sees NTSC. Do not let the core take the composer.
2. **Library policy: none or a duration cap?** None. A cap in the library needs a timer or a thread.
   What the library does owe is the teardown in 1.4. A real dead-man (the chip stops when the host
   dies) would need the firmware to write the null code at its field limit; without that the limit
   leaves an unmodulated carrier, which is no better. Not for this PR.
3. **Lab gate in `wsdr_vtx`?** My recommendation: no. The lab files are untracked and repo-local, and
   `wsdr_vtx` is meant for users without them; `wsdr_txprobe fwvid` stays gated for bench research.
   `wsdr_vtx` then needs `--channel` with no default and `--seconds 10` by default. This relaxes the
   owner's own bench rule for one binary, so it is his decision, not a reviewer's.
4. **Keep txprobe fwvid?** Yes, as the thin front end. The next experiments are composer experiments
   in Python (263-line fields, off-circle samples), and they need a gated path to hardware and
   `run_lok.py` unchanged. It costs a file reader that the offline test uses too.
5. **What can be dropped?** Section 2.

---

## 4. Hardware acceptance (add to the plan)

After the port, on the bench, same conditions as the README table:

- still: about 94 % lock; field time equal to today's;
- 30 frames/s: about 92 %; 60 frames/s runs with no failed frames;
- an RX capture of a start: no carrier before the first field (1.3);
- kill the CLI with SIGINT mid-run: RF `0x58[1] = 0`, `0xdf[4] = 0`, the four MAC bytes back, CPU halted.

---

## 5. Required plan changes, ranked

1. **`frame()` blocks for the pending copy** (bounded, throws); no drop-if-pending; drop `--fps` and
   the CLI pacing. (1.1)
2. **One `noexcept` teardown** for `stop()`, the destructor and a failed `start()`: wait, halt the
   CPU, read status, restore MAC bytes, then RF/BB. No status read while playing. (1.4)
3. **Do not set RF `0x58[1]` when arming**; verify once on hardware. (1.3)
4. **Open the session with `thermal_track = false`** and state it in `vtx.h`; throw on a chip other
   than the 8822B. (1.7, 1.6)
5. **Delete the bulk pad branch** and throw on `(48 + pic_len) % 512 == 0`. (1.2)
6. **Keep every start-up check and the order**: validation of offsets, alignment and sizes; verify
   mismatch throws; `CTRL = 0` last before `cpu.start()`; the `0x0568` read after it. (1.6)
7. **Change the composer acceptance** from byte-identical to identical layout plus pixel bytes within
   1 step, same RGB input, `nearbyint`; run it as an offline test that reads the Python files through
   the reader txprobe uses. (1.9)
8. **Shrink the options**: `NtscOpts` to constants (at most `G`), `VtxOpts` to gain and centre, no
   `--pid`, no `VtxField::lines`; drop `--cpuclk` and the B/W-only flags from fwvid; reject `.vidb`
   files with an IMEM blob. (2, 1.8)
9. **Owner decisions to record in the plan**: no lab gate in `wsdr_vtx` (question 3), and fwvid's
   register writes leaving the journal (1.8).
