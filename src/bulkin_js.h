// SPDX-License-Identifier: GPL-2.0-only
// InOrderReader for WebAssembly builds that define WSDR_JS_BULKIN (bulkin88xx.h picks it): the stream's bulk-IN
// reads are kept queued from JavaScript (web/site/wsdr_bulkin.js) instead of through libusb. From gilankpam/wifi-sdr
// (kepyur-base 00343ac, 5b0b7fb), GPL-2.0; here with back-pressure and the transfer size of the native reader.
//
// libusb's Emscripten backend runs every transfer through the module's main thread: the stream thread's submit
// is proxied there and its completion comes back through libusb's event wait. That round trip per 16 KiB packet
// left the chip without a queued read often enough to miss its bank deadline. MEASURED there (kepyur, Chrome 147,
// Linux, 8812BU at USB 3, 20 MS/s): libusb's reader 90.8 % of the banks and 11 restarts in 20 s; this reader
// 98-100 % and 0-2 restarts.
//
// The page's module supplies two functions, called on the module's main thread (wsdr_bulkin.js implements them):
//   Module.wsdrBulkStart(ctl, done, len, status, buf, ring, depth, slot_bytes)
//       keep up to `depth` transferIn(4, slot_bytes) in flight on the opened device. Transfer n (counted from 0)
//       goes to ring slot n % ring, and is submitted only once that slot is free (HEAP32[done/4 + slot] == 0:
//       release() clears it and notifies), so a stream that stops reading holds the reads back, as libusb's
//       resubmit-on-release does natively. A completion writes its data at buf + slot * slot_bytes,
//       HEAP32[len/4 + slot] = bytes, HEAP32[status/4 + slot] = 0 ok / 1 error, then Atomics.store +
//       Atomics.notify HEAP32[done/4 + slot] = 1. A transferIn that fails flags its slot with status 1 and stops.
//   Module.wsdrBulkStop(ctl)
//       ignore what is in flight from now on, abort it (WebUSB cannot cancel: release + claim interface 0),
//       wait until none is pending, then Atomics.store + Atomics.notify HEAP32[ctl/4] = 1.
// This side only waits on the slots' atomics: no per-transfer call crosses threads.
#pragma once

#include <emscripten.h>
#include <emscripten/atomic.h>
#include <emscripten/threading.h>

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <vector>

namespace wsdr {

class InOrderReader {
public:
  static constexpr size_t kMinDepth = 64; // (as the native reader's; this one always posts what it was asked)

  InOrderReader(libusb_device_handle *, libusb_context *, int depth, size_t bytes = 16384)
      : _depth(std::max(depth, 1)), _ring(std::max(depth, 1) * 2), _bytes(bytes), _done(_ring), _len(_ring),
        _status(_ring), _buf(static_cast<size_t>(_ring) * bytes) {}
  ~InOrderReader() { stop(); }

  void start() {
    stop();
    for (auto &d : _done)
      d = 0;
    _head = 0;
    _ctl[0] = 0;
    _running = true;
    MAIN_THREAD_ASYNC_EM_ASM({ Module.wsdrBulkStart($0, $1, $2, $3, $4, $5, $6, $7); }, _ctl, _done.data(),
                             _len.data(), _status.data(), _buf.data(), _ring, _depth, static_cast<int>(_bytes));
  }

  size_t depth() const { return static_cast<size_t>(_depth); } // transferIn kept in flight
  // Transfers completed and waiting at the head.
  size_t ready() {
    size_t n = 0;
    while (n < static_cast<size_t>(_ring) && __atomic_load_n(&_done[slot(_head + n)], __ATOMIC_ACQUIRE))
      n++;
    return n;
  }
  struct Done {
    const uint8_t *data;
    int len;
    int status;
  };
  // Next completed transfer (head of the ring); false on timeout.
  bool next(Done &d, unsigned timeout_ms) {
    const size_t i = slot(_head);
    const auto dl = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeout_ms);
    while (__atomic_load_n(&_done[i], __ATOMIC_ACQUIRE) == 0) {
      const auto left = dl - std::chrono::steady_clock::now();
      if (left <= std::chrono::nanoseconds(0))
        return false;
      emscripten_atomic_wait_u32(&_done[i], 0, std::chrono::duration_cast<std::chrono::nanoseconds>(left).count());
    }
    d = {_buf.data() + i * _bytes, _len[i], _status[i]};
    return true;
  }
  // The head slot is free again: JavaScript may put a transfer in flight for it (notify: it may be waiting).
  void release() {
    const size_t i = slot(_head);
    __atomic_store_n(&_done[i], 0, __ATOMIC_RELEASE);
    emscripten_atomic_notify(&_done[i], 1);
    _head++;
  }
  void drain(unsigned ms) {
    const auto end = std::chrono::steady_clock::now() + std::chrono::milliseconds(ms);
    Done d;
    while (std::chrono::steady_clock::now() < end)
      if (next(d, 1))
        release();
  }
  void stop() {
    if (!_running)
      return;
    _running = false;
    MAIN_THREAD_ASYNC_EM_ASM({ Module.wsdrBulkStop($0); }, _ctl);
    const auto dl = std::chrono::steady_clock::now() + std::chrono::milliseconds(1000);
    while (__atomic_load_n(&_ctl[0], __ATOMIC_ACQUIRE) == 0 && std::chrono::steady_clock::now() < dl)
      emscripten_atomic_wait_u32(&_ctl[0], 0, 5'000'000);
  }

private:
  size_t slot(uint64_t n) const { return static_cast<size_t>(n % static_cast<uint64_t>(_ring)); }

  int _depth, _ring;
  size_t _bytes;
  std::vector<uint32_t> _done;
  std::vector<int32_t> _len, _status;
  std::vector<uint8_t> _buf;
  alignas(8) uint32_t _ctl[2] = {1, 0}; // [0]: JavaScript idle
  uint64_t _head = 0;
  bool _running = false;
};

} // namespace wsdr
