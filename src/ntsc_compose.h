// SPDX-License-Identifier: GPL-2.0-only
// NTSC colour fields for VideoTx (vtx.h): RGB24 pictures -> the run list and DMEM image that
// txvid8822b.S plays, and the per-frame picture bytes a moving picture rewrites. A port of
// tx_research/fmvideo/colour_field.py + vidcomp.py (same bytes; the measurements behind the constants are in
// tx_research/fmvideo/README.md).
//
// Line: 313 writes = 63.2765 us on the chip = 226.5 subcarrier cycles, so the subcarrier flips 180 deg from
// line to line. [A: front porch, sync 24, breezeway 3; shared][B: burst 12, porch 8, picture width; one
// buffer per picture line]. Burst and picture share B because the time between two pixel runs jitters.
// Field: 262 equal lines, progressive, 60.32 Hz, played from line 10 (after vertical sync) so a frame copy
// replaces the 18 blank lines there; the picture follows. Lines l and l+2 have the same subcarrier
// phase, so they share one buffer (a full-width picture then fits the 48 KB of DMEM).
// Levels: sync -40, setup 7.5, white 100, burst 20 IRE (x G). By default the sync tip is on the carrier (0 Hz)
// and white 2.2 MHz above it: analog goggles lock only with the sync on the carrier (see ntsc_compose.cpp).
#pragma once

#include <cstdint>
#include <vector>

#include "vtx.h"

namespace wsdr {

struct NtscOpts {
  double G = 1.3;        // chroma and burst gain (1.3: the best saturation against the 1.42 MHz alias; README)
  bool invert = false;   // negative FM polarity (white below the carrier); goggles tested 2026-12-10 want it off
  bool mid_grey = false; // 30 IRE on the carrier, 2.5 MHz swing: a cleaner picture in wsdr-studio, no goggles lock
};

class NtscComposer {
public:
  // The picture: the whole active line (258 samples, 8-sample front porch) by 230 lines, lines l and l+2
  // sharing a buffer (32 KB of DMEM), after an 18-line copy slot (~1.1 ms for 32 KB). These are tied together
  // by DMEM size and copy time, so they are constants.
  static constexpr int kWidth = 258, kLines = 230;
  explicit NtscComposer(const NtscOpts &o = {});
  // rgb: RGB24, kWidth x kLines, row-major.
  VtxField field(const uint8_t *rgb) const;              // the field, showing rgb
  std::vector<uint8_t> frame(const uint8_t *rgb) const;  // VtxField::pic_len bytes: rgb as a frame update
  std::vector<uint8_t> test_card() const;                // RGB24 colour bars, reverse bars, ramp, blocks

private:
  double _G;
  int _pol;                // +1, or -1 when inverted
  double _zero, _hz_per_ire; // IRE on the carrier; deviation per IRE
  double _sin[2][313], _cos[2][313]; // subcarrier per line parity and sample
  int8_t step(double ire) const;
  std::vector<int8_t> line_steps(int l, int kind, const float *rgb_row) const; // 313 steps
};

} // namespace wsdr
