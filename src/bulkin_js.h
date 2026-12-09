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
//       keep up to `depth` transferIn(4, slot_bytes) in flight on the opened device. The n-th to complete (counted
//       from 0) goes to ring slot n % ring, and a transfer is submitted only once the slot it may land in is free
//       (HEAP32[done/4 + slot] == 0: release() clears it and notifies), so a stream that stops reading holds the
//       reads back, as libusb's resubmit-on-release does natively. A completion writes its data at
//       buf + slot * slot_bytes, HEAP32[len/4 + slot] = bytes, HEAP32[status/4 + slot] = 0 ok / 1 error, then
//       Atomics.store + Atomics.notify HEAP32[done/4 + slot] = 1. A transfer that fails flags the next slot with
//       status 1 and stops (except the first reads of a run, past 64, that the browser refused for memory: the
//       ring keeps what it got).
//   Module.wsdrBulkStop(ctl)
//       ignore what is in flight from now on (no write to the heap after this but the acknowledgement), abort it
//       (WebUSB cannot cancel: release + claim interface 0), wait until none is pending (up to ~1 s), then
//       Atomics.store + Atomics.notify HEAP32[ctl/4] = 1.
// This side only waits on the slots' atomics: no per-transfer call crosses threads.
#pragma once

#include <emscripten.h>
#include <emscripten/atomic.h>
#include <emscripten/threading.h>

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <memory>
#include <vector>

namespace wsdr {

class InOrderReader {
public:
  static constexpr size_t kMinDepth = 64; // (as the native reader's; wsdr_bulkin.js keeps it when memory runs short)

  InOrderReader(libusb_device_handle *, libusb_context *, int depth, size_t bytes = 16384)
      : _depth(std::max(depth, 1)), _ring(std::max(depth, 1) * 2), _bytes(bytes) {}
  ~InOrderReader() {
    stop();
    if (_sh && !_sh->idle())
      (void)_sh.release(); // JavaScript never acknowledged the stop and may still write here: leave it allocated
  }

  void start() {
    stop();
    if (!_sh || !_sh->idle()) {
      (void)_sh.release(); // (a block whose stop JavaScript never acknowledged is left to it)
      _sh = std::make_unique<Shared>(_ring, _bytes);
    }
    for (auto &d : _sh->done)
      d = 0;
    _head = 0;
    _sh->ctl[0] = 0;
    _running = true;
    MAIN_THREAD_ASYNC_EM_ASM({ Module.wsdrBulkStart($0, $1, $2, $3, $4, $5, $6, $7); }, _sh->ctl, _sh->done.data(),
                             _sh->len.data(), _sh->status.data(), _sh->buf.data(), _ring, _depth,
                             static_cast<int>(_bytes));
  }

  size_t depth() const { return static_cast<size_t>(_depth); } // transferIn kept in flight (at most)
  // Transfers completed and waiting at the head.
  size_t ready() {
    size_t n = 0;
    while (n < static_cast<size_t>(_ring) && __atomic_load_n(&_sh->done[slot(_head + n)], __ATOMIC_ACQUIRE))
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
    while (__atomic_load_n(&_sh->done[i], __ATOMIC_ACQUIRE) == 0) {
      const auto left = dl - std::chrono::steady_clock::now();
      if (left <= std::chrono::nanoseconds(0))
        return false;
      emscripten_atomic_wait_u32(&_sh->done[i], 0, std::chrono::duration_cast<std::chrono::nanoseconds>(left).count());
    }
    d = {_sh->buf.data() + i * _bytes, _sh->len[i], _sh->status[i]};
    return true;
  }
  // The head slot is free again: JavaScript may land a transfer in it (notify: it may be waiting).
  void release() {
    const size_t i = slot(_head);
    __atomic_store_n(&_sh->done[i], 0, __ATOMIC_RELEASE);
    emscripten_atomic_notify(&_sh->done[i], 1);
    _head++;
  }
  void drain(unsigned ms) {
    const auto end = std::chrono::steady_clock::now() + std::chrono::milliseconds(ms);
    Done d;
    while (std::chrono::steady_clock::now() < end)
      if (next(d, 1))
        release();
  }
  // Waits for JavaScript to acknowledge (it aborts what is in flight: up to ~1 s); past 3 s the reader gives up
  // waiting, and its memory is never freed (start() and the destructor leave it to JavaScript).
  void stop() {
    if (!_running)
      return;
    _running = false;
    MAIN_THREAD_ASYNC_EM_ASM({ Module.wsdrBulkStop($0); }, _sh->ctl);
    const auto dl = std::chrono::steady_clock::now() + std::chrono::milliseconds(3000);
    while (!_sh->idle() && std::chrono::steady_clock::now() < dl)
      emscripten_atomic_wait_u32(&_sh->ctl[0], 0, 5'000'000);
  }

private:
  // What JavaScript writes into: the slots and the stop acknowledgement.
  struct Shared {
    Shared(int ring, size_t bytes) : done(ring), len(ring), status(ring), buf(static_cast<size_t>(ring) * bytes) {}
    bool idle() const { return __atomic_load_n(&ctl[0], __ATOMIC_ACQUIRE) != 0; }
    std::vector<uint32_t> done;
    std::vector<int32_t> len, status;
    std::vector<uint8_t> buf;
    alignas(8) uint32_t ctl[2] = {1, 0}; // [0]: JavaScript idle
  };
  size_t slot(uint64_t n) const { return static_cast<size_t>(n % static_cast<uint64_t>(_ring)); }

  int _depth, _ring;
  size_t _bytes;
  std::unique_ptr<Shared> _sh;
  uint64_t _head = 0;
  bool _running = false;
};

} // namespace wsdr
