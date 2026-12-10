// SPDX-License-Identifier: GPL-2.0-only
// VideoTx: see vtx.h. The arming sequence and the firmware block are the ones measured with
// `wsdr_txprobe fwvid` (tx_research/fmvideo/README.md; register table: fable-plan-review.md 1.5).
#include "vtx.h"

#include <libusb.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <stdexcept>
#include <string>
#include <thread>

#include "cpu88xx.h"
#include "rtlreg.h"
#include "session.h"
#include "txvid8822b.h"

namespace wsdr {

namespace {

using Clock = std::chrono::steady_clock;

constexpr uint32_t kBlock = 0x1000;       // firmware block (txvid8822b.S), 64 bytes
constexpr uint32_t kCircle = 0x1040;      // 256 LSSI words
constexpr uint32_t kRuns = VtxField::kRuns, kDmemEnd = VtxField::kDmemEnd;
constexpr uint16_t kDdmaCtrl = kRegDdmaCh0 + 8;
constexpr uint32_t kTxDesc = 48;           // 8822B TX descriptor
// Frames land in the beacon page at the TX-buffer stage (TX FIFO OCP 0x18780000, 128-byte pages), behind
// their TX descriptor; the DDMA copies from there.
constexpr uint32_t kBcnPage = (Cpu8822b::kStageDmem - 0x18780000u) >> 7;
constexpr uint32_t kStageSrc = Cpu8822b::kStageDmem + kTxDesc;
constexpr int kRadius = 14;               // IDAC circle radius, codes (the deviation scale the composer assumes)
constexpr uint16_t kLssi = 0x0e90;        // path B
constexpr uint16_t kRfRead = 0x2c00;

struct Blk { // txvid8822b.S DMEM block at 0x80201000
  uint32_t magic, reg, runs, runs_end, limit, t0, elapsed, done, fields, last_us, copies, copy_us, rsv, resume,
      slot, fill_step;
};
static_assert(sizeof(Blk) == kCircle - kBlock, "block must end where the circle starts");

} // namespace

struct VideoTx::Impl {
  Session &s;
  VtxOpts o;
  Cpu8822b cpu;
  int radius = kRadius;
  // BB (32-bit) and RF (20-bit, path B) registers changed while playing, restored in reverse order.
  struct Saved { bool rf; uint16_t addr; uint32_t old; };
  std::vector<Saved> saved;
  // Bulk staging (set up at the first frame); MAC registers it changes.
  uint8_t ep = 0;
  std::vector<uint8_t> pkt;
  uint32_t pic_off = 0, pic_len = 0;
  bool bulk = false;
  uint8_t r550 = 0, r101 = 0, r422 = 0;
  uint16_t r204 = 0;

  Impl(Session &s_, const VtxOpts &o_) : s(s_), o(o_), cpu(s_.reg()) {}
  Reg &r() { return s.reg(); }
  uint32_t rf_get(uint32_t addr) { return r().r32(static_cast<uint16_t>(kRfRead + ((addr & 0xff) << 2))) & 0xfffffu; }
  void rf_put(uint32_t addr, uint32_t val) { r().w32(kLssi, ((addr & 0xff) << 20) | (val & 0xfffffu)); }
  bool seen(bool rf, uint16_t addr) const {
    return std::any_of(saved.begin(), saved.end(), [&](const Saved &x) { return x.rf == rf && x.addr == addr; });
  }
  static unsigned shift(uint32_t mask) {
    unsigned sh = 0;
    while (!(mask & (1u << sh)))
      sh++;
    return sh;
  }
  uint32_t rf_save(uint32_t addr) {
    const uint32_t old = rf_get(addr);
    if (!seen(true, static_cast<uint16_t>(addr)))
      saved.push_back({true, static_cast<uint16_t>(addr), old});
    return old;
  }
  void rf_m(uint32_t addr, uint32_t mask, uint32_t val) {
    const uint32_t old = rf_save(addr);
    rf_put(addr, (old & ~mask) | ((val << shift(mask)) & mask));
  }
  void bb_m(uint16_t addr, uint32_t mask, uint32_t val) {
    const uint32_t old = r().r32(addr);
    if (!seen(false, addr))
      saved.push_back({false, addr, old});
    r().w32(addr, (old & ~mask) | ((val << shift(mask)) & mask));
  }
  bool copy_pending() { return r().r32(kDdmaCtrl) != 0; }
  // Wait until the firmware has taken the pending copy (one per field start, so at most ~18 ms).
  bool wait_copy(std::chrono::milliseconds limit) {
    const auto t0 = Clock::now();
    while (copy_pending()) {
      if (Clock::now() - t0 > limit)
        return false;
      std::this_thread::sleep_for(std::chrono::microseconds(500));
    }
    return true;
  }

  // Teardown for stop(), the destructor and a failed start(): wait for a pending copy, halt the CPU (before
  // any host DDMA: a finished one leaves its length in CTRL, which a running CPU takes for an armed copy),
  // read the status, restore the MAC registers, then RF/BB. Every step runs whatever the one before did.
  Status teardown(bool cpu_started) noexcept {
    Status st;
    try {
      if (cpu_started)
        wait_copy(std::chrono::milliseconds(200));
    } catch (...) {
    }
    try {
      cpu.halt();
    } catch (...) {
    }
    if (cpu_started) {
      try {
        Blk b{};
        cpu.dmem_read(kBlock, &b, sizeof b);
        st.fields = b.fields;
        st.copies = b.copies;
        st.copy_us = b.copy_us;
        st.field_hz = b.last_us ? 1e6 * b.fields / b.last_us : 0.0;
      } catch (...) {
      }
    }
    try {
      if (bulk) {
        r().w16(0x0204, static_cast<uint16_t>(r204 | 0x8000u));
        r().w8(0x0422, r422);
        r().w8(0x0101, r101);
        r().w8(0x0550, r550);
        bulk = false;
      }
    } catch (...) {
    }
    for (auto it = saved.rbegin(); it != saved.rend(); ++it) { // 0xDF first: the IDAC back on its LUT
      try {
        if (it->rf)
          rf_put(it->addr, it->old);
        else
          r().w32(it->addr, it->old);
      } catch (...) {
      }
    }
    saved.clear();
    return st;
  }

  void bulk_setup() {
    if (pic_len >= (1u << 18) || (kTxDesc + pic_len) % 512u == 0) // CTRL length field; no short-packet pad
      throw std::invalid_argument("vtx: picture region of " + std::to_string(pic_len) + " bytes not stageable");
    libusb_config_descriptor *cd = nullptr;
    if (libusb_get_active_config_descriptor(libusb_get_device(s.handle()), &cd) == 0) {
      for (int i = 0; i < cd->bNumInterfaces && !ep; i++)
        for (int j = 0; j < cd->interface[i].num_altsetting && !ep; j++) {
          const auto &alt = cd->interface[i].altsetting[j];
          for (int e = 0; e < alt.bNumEndpoints && !ep; e++)
            if ((alt.endpoint[e].bmAttributes & 3) == LIBUSB_TRANSFER_TYPE_BULK &&
                !(alt.endpoint[e].bEndpointAddress & 0x80))
              ep = alt.endpoint[e].bEndpointAddress;
        }
      libusb_free_config_descriptor(cd);
    }
    if (!ep)
      throw std::runtime_error("vtx: no bulk-OUT endpoint");
    // TX descriptor as the vendor's firmware download (devourer jaguar2/FrameParserJaguar2.h, whose header
    // warns under -Wextra): TXPKTSIZE [15:0] and OFFSET [23:16] in dword 0, QSEL beacon (0x10) at dword 1
    // [12:8]; checksum = XOR of the first 16 half-words, in dword 7 [15:0].
    pkt.assign(kTxDesc + pic_len, 0);
    const uint32_t dw0 = pic_len | (kTxDesc << 16), dw1 = 0x10u << 8;
    std::memcpy(pkt.data(), &dw0, 4);
    std::memcpy(pkt.data() + 4, &dw1, 4);
    uint16_t ck = 0;
    for (int i = 0; i < 16; i++)
      ck ^= static_cast<uint16_t>(pkt[2 * i] | (pkt[2 * i + 1] << 8));
    std::memcpy(pkt.data() + 28, &ck, 2);
    r550 = r().r8(0x0550);
    r101 = r().r8(0x0101);
    r422 = r().r8(0x0422);
    r204 = r().r16(0x0204);
    bulk = true;
    r().w8(0x0550, static_cast<uint8_t>((r550 & ~0x08u) | 0x10u)); // beacon function off, no TSF update
    r().w8(0x0101, static_cast<uint8_t>(r101 | 0x01u));            // ENSWBCN
    r().w8(0x0422, static_cast<uint8_t>(r422 & ~0x40u));           // EN_BCNQ_DL off
  }
};

VideoTx::VideoTx(Session &s, const VtxOpts &o) : _i(std::make_unique<Impl>(s, o)) {
  if (s.chip() != "RTL8822B")
    throw std::invalid_argument("vtx: needs an RTL8822B (RTL8812BU), not " + s.chip());
  if (!s.superspeed()) // at USB 2 the DMEM load came back with 92 of 33468 bytes wrong (2026-12-10)
    throw std::invalid_argument("vtx: needs a USB 3 link (wsdr_usbmode --to 3)");
  if (s.thermal_track())
    throw std::invalid_argument("vtx: open the session with OpenOpts::thermal_track = false");
  if (o.gain < 0 || o.gain > 31)
    throw std::invalid_argument("vtx: gain 0..31");
}

VideoTx::~VideoTx() { stop(); }

int VideoTx::radius() const { return _i->radius; }

void VideoTx::start(const VtxField &f) {
  if (_playing)
    throw std::logic_error("vtx: already playing");
  Impl &i = *_i;
  if (f.runs.empty() || kRuns + f.runs.size() * 4 > f.dmem_off || f.dmem_off % 4 || f.dmem.size() % 4 ||
      f.dmem_off + f.dmem.size() > kDmemEnd || f.resume_run >= f.runs.size() ||
      (f.pic_len && (f.pic_off < f.dmem_off || f.pic_off + f.pic_len > f.dmem_off + f.dmem.size() ||
                     (f.pic_off | f.pic_len) % 4 || !f.slot_samples)))
    throw std::invalid_argument("vtx: bad field layout");
  i.pic_off = f.pic_off;
  i.pic_len = f.pic_len;
  try {
    // TX on path B through the IDAC, as measured with wsdr_txprobe fwvid. RF 0x58 bit 1 (LO injection) stays
    // off: setting it would radiate the full carrier until the firmware's first circle word.
    i.bb_m(0x0808, (1u << 29) | (1u << 28), 0x0);
    i.rf_m(0x00, 0xf0000, 0x2);
    i.rf_m(0x00, 0x1f, static_cast<uint32_t>(i.o.gain));
    const uint32_t v0 = i.rf_save(0x58); // the CPU rewrites it
    i.bb_m(0x0cb0, 0xffffffffu, 0x77777777);
    i.bb_m(0x0eb0, 0xffffffffu, 0x77777777);
    i.bb_m(0x0cb4, 0xffff, 0x7777);
    i.bb_m(0x0eb4, 0xffff, 0x7777);
    i.bb_m(0x0cbc, 0xfff, 0xb);
    i.bb_m(0x0ebc, 0xfff, 0x830);
    const double ci = i.o.centre_i >= 0 ? i.o.centre_i : static_cast<double>((v0 >> 14) & 0x3f);
    const double cq = i.o.centre_q >= 0 ? i.o.centre_q : static_cast<double>((v0 >> 8) & 0x3f);
    i.radius = std::min(kRadius, static_cast<int>(std::floor(std::min({ci, 63 - ci, cq, 63 - cq}))));
    if (i.radius < 4)
      throw std::invalid_argument("vtx: circle centre too near the IDAC edge");
    const uint32_t low = v0 & 0xfdu; // LO injection off in every circle word
    i.rf_m(0xdf, 0x10, 0x1);          // the IDAC follows RF 0x58
    std::vector<uint32_t> circ(256);
    for (int k = 0; k < 256; k++) {
      const double ph = 2.0 * 3.14159265358979323846 * k / 256;
      const int ii = static_cast<int>(std::lround(ci + i.radius * std::cos(ph)));
      const int qq = static_cast<int>(std::lround(cq + i.radius * std::sin(ph)));
      circ[static_cast<size_t>(k)] =
          (0x58u << 20) | (static_cast<uint32_t>(ii) << 14) | (static_cast<uint32_t>(qq) << 8) | low;
    }
    i.cpu.load(txvid8822b_bin, txvid8822b_bin_len);
    i.cpu.dmem_write(kCircle, circ.data(), circ.size() * 4);
    i.cpu.dmem_write(kRuns, f.runs.data(), f.runs.size() * 4);
    i.cpu.dmem_write(f.dmem_off, f.dmem.data(), f.dmem.size());
    std::vector<uint8_t> back(f.dmem.size());
    i.cpu.dmem_read(f.dmem_off, back.data(), back.size());
    size_t bad = 0, first = 0;
    for (size_t k = 0; k < back.size(); k++)
      if (back[k] != f.dmem[k] && !bad++)
        first = k;
    if (bad)
      throw std::runtime_error("vtx: DMEM read-back: " + std::to_string(bad) + " of " + std::to_string(back.size()) +
                               " bytes differ, first at 0x" + [&] {
                                 char b[16];
                                 std::snprintf(b, sizeof b, "%zx", f.dmem_off + first);
                                 return std::string(b);
                               }());
    const Blk b{0x54585631u, kLssi, 0x80200000u + kRuns,
                0x80200000u + kRuns + static_cast<uint32_t>(f.runs.size() * 4), 0, 0, 0, 0, 0, 0, 0, 0, 0,
                0x80200000u + kRuns + f.resume_run * 4, f.slot_samples, static_cast<uint32_t>(f.fill_step)};
    i.cpu.dmem_write(kBlock, &b, sizeof b);
    i.r().w32(kDdmaCtrl, 0); // last DDMA action: a finished host DDMA leaves its length in CTRL
    i.cpu.start();
    (void)i.r().r32(0x0568); // a started CPU can stall at its first MAC access until this read
  } catch (...) {
    i.teardown(false);
    throw;
  }
  _playing = true;
}

void VideoTx::frame(const uint8_t *pic) {
  Impl &i = *_i;
  if (!_playing || !i.pic_len)
    throw std::logic_error("vtx: frame() needs a playing field with a picture region");
  if (!i.bulk)
    i.bulk_setup();
  if (!i.wait_copy(std::chrono::milliseconds(100)))
    throw std::runtime_error("vtx: frame copy never acknowledged");
  std::memcpy(i.pkt.data() + kTxDesc, pic, i.pic_len);
  i.r().w16(0x0204, static_cast<uint16_t>(kBcnPage | 0x8000u)); // beacon head; clears "valid"
  int got = 0;
  libusb_bulk_transfer(i.s.handle(), i.ep, i.pkt.data(), static_cast<int>(i.pkt.size()), &got, 1000);
  if (got != static_cast<int>(i.pkt.size()))
    throw std::runtime_error("vtx: bulk-OUT frame short (" + std::to_string(got) + " bytes)");
  const auto t1 = Clock::now();
  while (!(i.r().r8(0x0205) & 0x80)) // the packet is in the FIFO
    if (Clock::now() - t1 > std::chrono::milliseconds(50))
      throw std::runtime_error("vtx: the beacon page never became valid");
  const uint32_t cmd[3] = {kStageSrc, Cpu8822b::kDmemOcp + i.pic_off, i.pic_len};
  i.r().block_write(kDdmaCtrl - 8, cmd, sizeof cmd); // SA, DA, then CTRL (length, no OWN) lands last
}

VideoTx::Status VideoTx::stop() {
  if (!_playing)
    return {};
  _playing = false;
  return _i->teardown(true);
}

} // namespace wsdr
