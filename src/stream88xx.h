// SPDX-License-Identifier: GPL-2.0-only
// Continuous LA streaming from the 8822B: stream8822b.S on the embedded CPU ships each completed
// 64 KiB ring bank (8192 samples) as four C2H data packets + one trailer; this side reassembles the
// banks in order and checks them. Rates are 80 MHz >> rate_sel; over USB 2 (~44 MB/s measured C2H)
// rate_sel 5 (2.5 MS/s, 20 MB/s) is the comfortable setting and 4 (5 MS/s, 40 MB/s) the ceiling.
//
// Integrity checks per bank:
//   framing   every packet is the expected C2H descriptor + length, in order; trailer seq matches
//   timing    the CPU's own stamps: shipping must end before the ADC re-enters the bank, or no more than
//             StreamCfg::late_ok_us after it
//   staleness live data: the descriptors and the last-sample sentinel the CPU wrote last revolution
//             must have been overwritten by the ADC (if not, that part of the bank is old data);
//             synthetic data: exact pattern match outside those windows
#pragma once

#include <libusb.h>

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <string>
#include <vector>

#include "la88xx.h"
#include "session.h"

namespace wsdr {

struct StreamCfg {
  LaRingCfg la;            // la.rate_sel picks the rate (80 MHz >> rate_sel; LaRingCfg default 2)
  bool synthetic = false;  // host-filled banks, LA left stopped: transport/framing self-test
  int depth = 32;          // bulk-IN transfers kept queued
  int guard_us = 20;       // ship a bank this long after the ADC is due to finish it (< 0: test only)
  bool gapped = false;     // capture one bank, stop, ship, re-arm (banks not contiguous)
  unsigned pkt_timeout_ms = 200;
  // A bank may end this long after period - guard without a fault. The bank itself is whole: the ADC re-enters
  // it at its start and takes a period to cross it, the CPU is on the last chunk by then, and the first 128 bytes
  // went to the trailer when shipping started. The price is in the bank two later (the same memory): while the
  // chip still ships from a bank the ADC writes, half to two thirds of the ADC's samples are not written, so that
  // bank keeps samples one revolution old over its first (end - (period - guard)) of time (MEASURED 2026-12-03,
  // 8812BU at 40 MS/s on a phone's xHCI: stretches up to 1636 samples, against a 200 ms restart for each late
  // bank). The bound is the late bank's own: only its start and end are stamped, so the worst case is the whole
  // delay in the first chunk, which left at least three chunk times before the end, and a chunk (16 KiB) cannot
  // leave faster than the SuperSpeed wire carries it, 32.7 us. 0: any bank past period - guard is a fault.
  // Past 98 the late bank itself may carry samples out of their place (the ADC reached a chunk before it left);
  // past a period the ADC has rewritten the whole bank and the stream is a revolution behind.
  // (Stream8822b; Stream8822c keeps period - guard.)
  int late_ok_us = 98;
  // A bank later still is handed on as zeros (BankInfo::missing 4), up to this many in a row, then it is a fault as
  // before. The chip ships by its clock (one bank a period, however late), so the count of banks stays true to
  // the time and the stream is in step again once it has caught up (about 40 us a bank at 40 MS/s); what such banks
  // carry is a later revolution with a seam in it. The limit is for a link that cannot carry the rate at all:
  // it falls behind without end and has to be a fault (a restart, the caller's lower rate). 0: the first is a fault.
  int lapped_ok = 0;
  // 8822B, continuous, la.igi >= 0: the stream follows this IGI while it runs, no restart (FINDINGS
  // "Gain changes while streaming"). Stream8822c ignores it.
  const std::atomic<int> *live_igi = nullptr;
  std::atomic<unsigned> *gain_retries = nullptr; // counts the transfers of it the chip refused (each is sent again)
};

struct BankInfo {
  uint32_t seq = 0;
  int bank = 0;            // 0 / 1 (seq & 1)
  double late_us = 0;      // shipping start - bank due time
  double ship_us = 0;      // data packets, start to end
  double end_us = 0;       // end - due time; must stay below period - guard
  bool stale = false;      // live: a stale descriptor survived (bank not rewritten by the ADC)
  bool late = false;       // ended after period - guard, within StreamCfg::late_ok_us (see there)
  uint8_t missing = 0;     // chunks handed on as zeros: the last ones, whose data packets never came (the trailer
                           // arrived in their place), or all 4 of a bank past StreamCfg::late_ok_us (lapped_ok)
  bool pattern_bad = false; // synthetic: payload differs from the fill pattern
  int igi = -1;            // fixed gain the bank was captured at, both paths (-1: chip AGC, or a live
                           // gain change may be part-way through the bank)
};

struct StreamStats {
  uint64_t banks = 0;
  unsigned strays = 0;     // non-C2H packets skipped (MAC RX frames)
  unsigned stale = 0;
  unsigned pattern_bad = 0;
  unsigned start_retries = 0; // starts repeated because the first packet never came (issue #2)
  unsigned depth = 0;      // bulk-IN transfers posted: below StreamCfg::depth when usbfs memory ran short
  double late_max_us = 0, ship_max_us = 0, end_max_us = 0;
  double wall_s = 0;
  std::string error;       // empty unless the stream stopped on a fault
};

class Stream8822b {
public:
  static constexpr size_t kBankBytes = 0x10000;
  static constexpr size_t kBankSamples = kBankBytes / 8;
  static constexpr size_t kPrefix = 128;
  static constexpr size_t kChunk = 16352;
  static constexpr size_t kTrailerPayload = kPrefix + 16;

  Stream8822b(Session &s, const StreamCfg &c) : _s(s), _c(c) {}
  double fs() const { return 80e6 / (1u << _c.la.rate_sel); }
  double period_us() const { return kBankSamples / fs() * 1e6; }
  // Streams until on_bank returns false, stop is set, or a fault. bank points at kBankBytes bytes
  // (kBankSamples little-endian u64 LA words). Restores every register it touched.
  StreamStats run(const std::function<bool(const uint8_t *bank, const BankInfo &)> &on_bank,
                  const std::atomic<bool> *stop = nullptr);

private:
  Session &_s;
  StreamCfg _c;
};

// 8822B LA dma_type with both RX paths in one word: path A I/Q [11:0]/[23:12], path B [35:24]/[47:36],
// post-DFIR at every rate; B leads A by ~146 ns (FINDINGS "8822B dual-path tap"). dma_type 0 is A alone.
constexpr int kDmaBothPaths8822b = 4;

// LA word -> 12-bit I / Q (path A layout, dma_type 0/1).
inline int la_i(uint64_t w) { return static_cast<int>(static_cast<int32_t>(static_cast<uint32_t>(w & 0xFFF) << 20) >> 20); }
inline int la_q(uint64_t w) { return static_cast<int>(static_cast<int32_t>(static_cast<uint32_t>((w >> 12) & 0xFFF) << 20) >> 20); }

} // namespace wsdr
