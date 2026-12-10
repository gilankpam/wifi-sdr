// SPDX-License-Identifier: GPL-2.0-only
// NtscComposer: see ntsc_compose.h. Arithmetic follows colour_field.py step by step (float for the picture's
// Y/U/V as numpy's float32, double for phases and levels, round half to even) so both give the same bytes.
#include "ntsc_compose.h"

#include <algorithm>
#include <cmath>
#include <map>
#include <stdexcept>
#include <string>

namespace wsdr {

namespace {

constexpr int kSamples = 313;          // writes per line
constexpr double kTs = 0.2e-6;         // one write (5.000 MS/s, measured)
constexpr double kFu = 5e6;
constexpr double kTline = 63.2765;     // us per line on the chip (measured)
constexpr double kCycles = 226.5;      // subcarrier cycles per line
constexpr double kSlotTrim = 6;        // samples the copy code itself takes (calibrated on hardware)
constexpr int kFieldLines = 262;
constexpr double kPi = 3.14159265358979323846;
constexpr int kW = NtscComposer::kWidth, kH = NtscComposer::kLines;
constexpr int kShare = 2;              // picture lines per buffer
constexpr int kSlotLines = 18;         // blank lines after vertical sync that a frame copy replaces
constexpr int kNa = kSamples - (20 + kW); // samples in run A
constexpr int kFp = kNa - 27;          // front porch
constexpr int kBuf = kSamples - kNa;   // run B: burst 12, porch 8, picture
constexpr int kKeys = (kH - 1) / (2 * kShare) * 2 + 2; // picture buffers
static_assert(kFp >= 4 && 10 + kSlotLines + kH <= kFieldLines + 1, "picture and copy slot must fit a line and a field");
static_assert(kKeys * kBuf % 4 == 0, "the picture region must be whole words");
enum Kind { kEq, kBroad, kBlank, kPic };

// Picture line i is shown from buffer buf_key(i); lines i and i+2 (same subcarrier phase) share one.
constexpr int buf_key(int i) { return i / (2 * kShare) * 2 + i % 2; }

} // namespace

// The level on the carrier (0 Hz, no phase steps) and the sync-tip-to-white swing. Between two writes the
// phase stands still, so a fast analog discriminator (goggles) reads 0 Hz for most of each 200 ns: only a sync
// tip there lets its sync separator lock (goggles 2026-12-10: locked at -40 IRE, never at 30). The swing is
// then the most that fits below 2.5 MHz with colour. Mid-grey (30 IRE) on the carrier keeps the 5 MHz ripple
// small across the picture: a cleaner picture for a digital decoder (wsdr-studio), but goggles do not lock.
NtscComposer::NtscComposer(const NtscOpts &o)
    : _G(o.G), _pol(o.invert ? -1 : 1), _zero(o.mid_grey ? 30 : -40),
      _hz_per_ire((o.mid_grey ? 2.5 : 2.2) * 1e6 / 140.0) {
  if (!(_G >= 0 && _G <= 3))
    throw std::invalid_argument("ntsc: G 0..3");
  // The subcarrier phase of sample n depends only on n and the line's parity (226.5 cycles per line).
  const double fsc = kCycles / (kTline * 1e-6);
  for (int par = 0; par < 2; par++)
    for (int n = 0; n < kSamples; n++) {
      const double w = 2 * kPi * fsc * ((n - kFp) * kTs) + kPi * par;
      _sin[par][n] = std::sin(w);
      _cos[par][n] = std::cos(w);
    }
}

// IRE -> phase step (1/256 cycle per sample), as colour_field.py's step().
int8_t NtscComposer::step(double ire) const {
  return static_cast<int8_t>(
      _pol * std::clamp(std::nearbyint((ire - _zero) * _hz_per_ire * 256 / kFu), -127.0, 127.0));
}

std::vector<int8_t> NtscComposer::line_steps(int l, int kind, const float *rgb) const {
  const double *sn = _sin[l % 2], *cs = _cos[l % 2];
  std::vector<double> v(kSamples, 0.0);
  if (kind == kEq || kind == kBroad) {
    const int len = kind == kEq ? 12 : 135;
    for (int c : {kFp, kFp + 156})
      for (int n = c; n < std::min(c + len, kSamples); n++)
        v[n] = -40;
  } else {
    for (int n = kFp; n < kFp + 24; n++)
      v[n] = -40;
    for (int n = kNa; n < kNa + 12; n++)
      v[n] = _G * 20 * -sn[n];
    if (kind == kPic) {
      const int p0 = kNa + 20;
      for (int x = 0; x < kW; x++) {
        const float r = rgb[3 * x], g = rgb[3 * x + 1], b = rgb[3 * x + 2];
        const float y = r * 0.299f + g * 0.587f + b * 0.114f;
        const float u = 0.492f * (b - y), vv = 0.877f * (r - y);
        v[p0 + x] = 7.5 + 92.5 * (static_cast<double>(y) +
                                  _G * (static_cast<double>(u) * sn[p0 + x] + static_cast<double>(vv) * cs[p0 + x]));
      }
    }
  }
  std::vector<int8_t> st(kSamples);
  for (int n = 0; n < kSamples; n++)
    st[n] = step(v[n]);
  return st;
}

// The picture region: buffer k at k * kBuf, each showing the mean of the picture rows that share it.
std::vector<uint8_t> NtscComposer::frame(const uint8_t *rgb) const {
  std::vector<uint8_t> out(static_cast<size_t>(kKeys) * kBuf);
  std::vector<float> row(static_cast<size_t>(kW) * 3);
  for (int i = 0; i < kH; i++) {
    if (i != i / (2 * kShare) * 2 * kShare + i % 2)
      continue; // not the first line of its buffer
    int nrows = 0;
    std::fill(row.begin(), row.end(), 0.0f);
    for (int r = i; r < i + 2 * kShare && r < kH; r += 2, nrows++)
      for (int j = 0; j < kW * 3; j++)
        row[j] += static_cast<float>(rgb[static_cast<size_t>(r) * kW * 3 + j]) / 255.0f;
    for (float &c : row)
      c /= static_cast<float>(nrows);
    const auto st = line_steps(10 + kSlotLines + i, kPic, row.data());
    std::copy(st.begin() + kNa, st.end(), out.begin() + static_cast<ptrdiff_t>(buf_key(i)) * kBuf);
  }
  return out;
}

VtxField NtscComposer::field(const uint8_t *rgb) const {
  const int p0l = 10 + kSlotLines;
  // Lines in play order (10..262 then 1..9), each two pixel runs: [A][B]; picture lines' B are the buffers
  // (key >= 0), the rest shared segments, one copy each.
  struct Seg { int key; std::vector<int8_t> bytes; };
  std::vector<Seg> segs;
  for (int j = 0; j < kFieldLines; j++) {
    const int l = j < kFieldLines - 9 ? 10 + j : j - (kFieldLines - 9) + 1;
    const int kind = (l <= 3 || (l >= 7 && l <= 9)) ? kEq : l <= 6 ? kBroad
                     : (l < p0l || l >= p0l + kH) ? kBlank : kPic;
    const auto st = line_steps(l, kind == kPic ? kBlank : kind, nullptr);
    segs.push_back({-1, std::vector<int8_t>(st.begin(), st.begin() + kNa)});
    if (kind == kPic)
      segs.push_back({buf_key(l - p0l), {}});
    else
      segs.push_back({-1, std::vector<int8_t>(st.begin() + kNa, st.end())});
  }
  VtxField f;
  f.dmem_off = (VtxField::kRuns + 4 * static_cast<uint32_t>(segs.size()) + 0x3f) & ~0x3fu;
  std::map<std::vector<int8_t>, uint32_t> index;
  for (const auto &s : segs)
    if (s.key < 0 && !index.count(s.bytes)) {
      index[s.bytes] = f.dmem_off + static_cast<uint32_t>(f.dmem.size());
      f.dmem.insert(f.dmem.end(), s.bytes.begin(), s.bytes.end());
    }
  while (f.dmem.size() % 4)
    f.dmem.push_back(0);
  f.pic_off = f.dmem_off + static_cast<uint32_t>(f.dmem.size());
  const auto pic = frame(rgb);
  f.pic_len = static_cast<uint32_t>(pic.size());
  f.dmem.insert(f.dmem.end(), pic.begin(), pic.end());
  if (f.dmem_off + f.dmem.size() > VtxField::kDmemEnd)
    throw std::logic_error("ntsc: the field does not fit DMEM");
  for (const auto &s : segs) {
    const uint32_t n = static_cast<uint32_t>(s.key < 0 ? s.bytes.size() : kBuf);
    const uint32_t at = s.key < 0 ? index[s.bytes] : f.pic_off + static_cast<uint32_t>(s.key) * kBuf;
    f.runs.push_back((n << 23) | (1u << 22) | (0x200000u + at));
  }
  f.resume_run = static_cast<uint32_t>(2 * (p0l - 10));
  f.slot_samples = static_cast<uint32_t>(std::nearbyint(kSlotLines * kTline / (kTs * 1e6) - kSlotTrim));
  f.fill_step = step(0); // blank level
  return f;
}

std::vector<uint8_t> NtscComposer::test_card() const {
  const int W = kW, H = kH;
  static const uint8_t bars[7][3] = {{191, 191, 191}, {191, 191, 0}, {0, 191, 191}, {0, 191, 0},
                                     {191, 0, 191},   {191, 0, 0},   {0, 0, 191}};
  static const int rev[7] = {6, -1, 4, -1, 2, -1, 0};
  static const uint8_t blocks[4][3] = {{204, 25, 25}, {25, 178, 25}, {25, 51, 204}, {229, 153, 102}};
  std::vector<uint8_t> img(static_cast<size_t>(W) * H * 3, 0);
  for (int y = 0; y < H; y++)
    for (int x = 0; x < W; x++) {
      uint8_t *p = &img[(static_cast<size_t>(y) * W + x) * 3];
      const int bar = 7 * x / W, yy = y * 240 / H; // rows as laid out for 240 lines
      if (yy < 120) {
        std::copy(bars[bar], bars[bar] + 3, p);
      } else if (yy < 136) {
        if (rev[bar] >= 0)
          std::copy(bars[rev[bar]], bars[rev[bar]] + 3, p);
      } else if (yy < 172) {
        p[0] = p[1] = p[2] = static_cast<uint8_t>(255 * x / (W - 1));
      } else {
        std::copy(blocks[4 * x / W], blocks[4 * x / W] + 3, p);
      }
    }
  return img;
}

} // namespace wsdr
