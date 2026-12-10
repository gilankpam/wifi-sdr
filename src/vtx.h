// SPDX-License-Identifier: GPL-2.0-only
// VideoTx: an RTL8812BU (8822B) as an experimental analog FM video transmitter, a test source for the
// receive side (e.g. wsdr-studio's video tap on a second adapter). Transmitting needs a licence in many
// places; the caller picks the channel, the gain and how long.
//
// How: with LO injection off, the TX output is the LO-leak IDAC vector (RF 0x58: I [19:14], Q [13:8]; RF
// 0xDF[4] makes direct writes take effect). The embedded CPU (txvid8822b.S) rotates it around a circle on
// path B, one write per 200 ns (5 MS/s): single-sideband FM, the phase step per sample is the instantaneous
// frequency. It loops one field (VtxField: a run list plus byte buffers in DMEM; ntsc_compose.h makes them).
//
// Moving pictures: frame() stages a new picture region with one bulk-OUT packet into a beacon page of the TX
// FIFO (the vendor firmware-download path; writes through the EP0 register window would stall the CPU
// ~5.4 ns per byte and tear the picture) and arms DDMA channel 0 without OWN. The firmware starts the copy
// at its next field start, in the copy slot after vertical sync, so fields keep their length.
// Measurements: tx_research/fmvideo/README.md.
#pragma once

#include <cstdint>
#include <memory>
#include <vector>

namespace wsdr {

class Session;

struct VtxField {
  // txvid8822b.S's DMEM map: block 0x1000, circle 0x1040, run list from kRuns; data only below kDmemEnd.
  static constexpr uint32_t kRuns = 0x1440, kDmemEnd = 0xc000;
  std::vector<uint32_t> runs;  // run words: [31:23] samples, [22] 1 = pixel run, [21:0] address - 0x80000000
  std::vector<uint8_t> dmem;   // bytes placed at DMEM dmem_off: shared segments, then the picture region
  uint32_t dmem_off = 0;       // after the run list
  uint32_t pic_off = 0, pic_len = 0; // the picture region a frame() rewrites (DMEM offset, bytes; 0: a still)
  uint32_t resume_run = 0;     // run index to resume at after a frame copy (the first picture line)
  uint32_t slot_samples = 0;   // copy slot length in samples (the copy plus a filler run)
  int32_t fill_step = 0;       // filler step (blank level)
};

struct VtxOpts {
  int gain = 20;          // RF 0x00[4:0]; 20 is the bench sweet spot (tone ~+17 dB over 0, TX noise rises above 24)
  double centre_i = -1;   // IDAC circle centre (codes, fractional; per card); -1: the LOK value read at start
  double centre_q = -1;
};

// The Session must be an 8822B on a USB 3 link (at USB 2 the DMEM load read back wrong), opened with
// OpenOpts::thermal_track = false: devourer's thermal tick writes RF registers, which would land between the
// CPU's IDAC writes. All three are checked.
class VideoTx {
public:
  VideoTx(Session &s, const VtxOpts &o = {});
  ~VideoTx();             // stops if playing
  VideoTx(const VideoTx &) = delete;
  VideoTx &operator=(const VideoTx &) = delete;

  // Arm the radio (every register touched is saved), load the firmware, the field and the circle (read back),
  // start playing. Throws on failure, after restoring the radio.
  void start(const VtxField &f);
  // A frame update: pic_len bytes for the field's picture region. Waits for the previous copy (at most one
  // copy per field, so this paces the caller to 60 frames/s at most). Throws on failure.
  void frame(const uint8_t *pic);
  int radius() const;     // the circle radius in use (14, less if the centre is near the IDAC's edge)

  struct Status {
    uint32_t fields = 0, copies = 0, copy_us = 0; // fields played, frame copies, the last copy's length
    double field_hz = 0;
  };
  // Wait for a pending copy, halt the CPU, read the status, restore the radio. Never throws.
  Status stop();

private:
  struct Impl;
  std::unique_ptr<Impl> _i;
  bool _playing = false;
};

} // namespace wsdr
