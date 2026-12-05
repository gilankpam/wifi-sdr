// SPDX-License-Identifier: GPL-2.0-only
// wsdr_hop: how long an 8812BU sweep step spends not listening, and whether a faster hop lands right
// (branch fast-retune-probe; FINDINGS "Sweep steps without the full retune"). Three ways to step:
//   full  what Receiver::sweep does: stop the stream, Session::tune (devourer SetMonitorChannel), restart
//   fast  the same with devourer's FastRetune in place of SetMonitorChannel (it falls back to the full
//         channel set on a band change)
//   live  the stream keeps running. The hop's register writes (FastRetune's list) go through the table
//         method: read the wanted word from the table page, write it, read it back. The values are
//         snapshotted from a full tune of each channel before the stream starts.
//
//   mixed full and fast on alternate passes over the channel list (floors compared under the same air)
// wsdr_hop --mode full|fast|mixed|live [--rate 1|2] [--chans 36,52,100,149] [--steps 200] [--dwell-ms 150]
//          [--gap-ms 30] [--gain 30] [--ops-per-bank N] [--settle-banks N] [--out PREFIX] [--dump]
//          [--igi-kick 0|1|2|3] [--all-words] [--drain-ms 30] [--depth N] [--edge-banks 8] [--hi-banks 3]
//
// Writes PREFIX.jsonl (one line per step), PREFIX.psd (path A, 256-bin PSDs: banks around every step
// change, and each step's mean) and PREFIX.hpsd (8192 bins: the first 3 banks of each step, every bank of
// the first 200 live hops, and each step's mean), read by tools/hop_check.py. --dump also writes PREFIX.regs.json: BB
// 0x800-0x1ffc and RF A/B 0x00-0xff after a full tune of each channel (what changes per channel).
#include <algorithm>
#include <chrono>
#include <cmath>
#include <complex>
#include <condition_variable>
#include <cstdio>
#include <cstring>
#include <deque>
#include <map>
#include <mutex>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

#include "ChannelFreq.h"
#include "receiver.h"
#include "stream88xx.h"

using namespace wsdr;
using clk = std::chrono::steady_clock;

namespace {

constexpr int kN = 256;   // FFT size of the bank PSDs (32 frames a bank)
constexpr int kH = 8192;  // and of the high-resolution PSD: the whole bank in one frame (narrow lines)
constexpr size_t kBankBytes = Stream8822b::kBankBytes;


double us(clk::time_point a, clk::time_point b) { return std::chrono::duration<double, std::micro>(b - a).count(); }

void fft(std::complex<float> *x, int n) {
  for (int i = 1, j = 0; i < n; i++) {
    int bit = n >> 1;
    for (; j & bit; bit >>= 1)
      j ^= bit;
    j ^= bit;
    if (i < j)
      std::swap(x[i], x[j]);
  }
  for (int len = 2; len <= n; len <<= 1) {
    const float a = -2 * static_cast<float>(M_PI) / static_cast<float>(len);
    const std::complex<float> wl(std::cos(a), std::sin(a));
    for (int i = 0; i < n; i += len) {
      std::complex<float> w(1);
      for (int k = 0; k < len / 2; k++, w *= wl) {
        const std::complex<float> u = x[i + k], v = x[i + k + len / 2] * w;
        x[i + k] = u + v;
        x[i + k + len / 2] = u - v;
      }
    }
  }
}

// Off the stream thread: bank copies in, PSDs out.
class Analyzer {
public:
  struct Job {
    int step = 0, idx = 0; // idx: bank index from the step's first bank (live: < 0 = during the hop)
    uint32_t seq = 0;
    bool edge = false;     // write this bank's own PSD
    bool floor = false;    // count it in the step's mean and floor
    bool end = false;      // the step is over: write its mean, compute its floor
    int flags = 0;         // in the .psd record: 2 = captured during a live hop (idx from the hop's first bank)
    bool hi = false;       // also write its 8192-bin PSD
    std::vector<uint8_t> bank;
  };
  Analyzer(FILE *psd, FILE *hpsd) : _psd(psd), _hpsd(hpsd), _win(kN), _hwin(kH) {
    for (int i = 0; i < kN; i++)
      _win[i] = 0.5f - 0.5f * std::cos(2 * static_cast<float>(M_PI) * i / kN);
    for (float w : _win)
      _wsum += w * w;
    for (int i = 0; i < kH; i++)
      _hwin[i] = 0.5f - 0.5f * std::cos(2 * static_cast<float>(M_PI) * i / kH);
    for (float w : _hwin)
      _hwsum += w * w;
    _th = std::thread([this] { loop(); });
  }
  ~Analyzer() { finish(); }
  void push(Job &&j) {
    {
      std::lock_guard<std::mutex> l(_m);
      _q.push_back(std::move(j));
    }
    _cv.notify_one();
  }
  void finish() {
    {
      std::lock_guard<std::mutex> l(_m);
      _done = true;
    }
    _cv.notify_one();
    if (_th.joinable())
      _th.join();
  }
  std::map<int, float> floors; // step -> median over bins (DC excluded) of the 10th-percentile PSD, dB

private:
  void loop() {
    for (;;) {
      Job j;
      {
        std::unique_lock<std::mutex> l(_m);
        _cv.wait(l, [&] { return _done || !_q.empty(); });
        if (_q.empty())
          return;
        j = std::move(_q.front());
        _q.pop_front();
      }
      if (j.end) {
        end_step(j.step);
        continue;
      }
      std::vector<float> mean(kN, 0);
      std::complex<float> x[kN];
      const int frames = static_cast<int>(kBankBytes / 8 / kN);
      for (int f = 0; f < frames; f++) {
        for (int i = 0; i < kN; i++) {
          uint64_t w;
          std::memcpy(&w, j.bank.data() + (static_cast<size_t>(f) * kN + i) * 8, 8);
          x[i] = std::complex<float>(static_cast<float>(la_i(w)), static_cast<float>(la_q(w))) * _win[i];
        }
        fft(x, kN);
        for (int k = 0; k < kN; k++) {
          const float p = std::norm(x[k]) / (kN * _wsum);
          mean[k] += p / frames;
          if (j.floor)
            _frames[k].push_back(p);
        }
      }
      const bool hi_edge = j.edge && j.hi;
      if (j.floor || hi_edge) {
        std::vector<std::complex<float>> hx(kH);
        for (int i = 0; i < kH; i++) {
          uint64_t w;
          std::memcpy(&w, j.bank.data() + static_cast<size_t>(i) * 8, 8);
          hx[static_cast<size_t>(i)] =
              std::complex<float>(static_cast<float>(la_i(w)), static_cast<float>(la_q(w))) * _hwin[static_cast<size_t>(i)];
        }
        fft(hx.data(), kH);
        std::vector<float> hp(kH);
        for (int k = 0; k < kH; k++)
          hp[static_cast<size_t>(k)] = std::norm(hx[static_cast<size_t>(k)]) / (kH * _hwsum);
        if (hi_edge)
          write(_hpsd, j.step, j.idx, j.seq, j.flags, hp);
        if (j.floor) {
          if (_hmean.empty())
            _hmean.assign(kH, 0);
          for (int k = 0; k < kH; k++)
            _hmean[static_cast<size_t>(k)] += hp[static_cast<size_t>(k)];
        }
      }
      if (j.floor) {
        if (_mean.empty())
          _mean.assign(kN, 0);
        for (int k = 0; k < kN; k++)
          _mean[k] += mean[k];
        _mean_n++;
      }
      if (j.edge)
        write(_psd, j.step, j.idx, j.seq, j.flags, mean);
    }
  }
  void end_step(int step) {
    if (_mean_n) {
      for (float &v : _mean)
        v /= static_cast<float>(_mean_n);
      for (float &v : _hmean)
        v /= static_cast<float>(_mean_n);
      write(_psd, step, -1, 0, 1, _mean);
      write(_hpsd, step, -1, 0, 1, _hmean);
      std::vector<float> p10;
      for (int k = 0; k < kN; k++) {
        if (k <= 1 || k >= kN - 1)
          continue; // DC
        auto &v = _frames[k];
        std::nth_element(v.begin(), v.begin() + static_cast<long>(v.size() / 10), v.end());
        p10.push_back(10 * std::log10(v[v.size() / 10]));
      }
      std::nth_element(p10.begin(), p10.begin() + static_cast<long>(p10.size() / 2), p10.end());
      std::lock_guard<std::mutex> l(_m);
      floors[step] = p10[p10.size() / 2];
    }
    _mean.clear();
    _hmean.clear();
    _mean_n = 0;
    for (auto &v : _frames)
      v.clear();
  }
  static void write(FILE *f, int step, int idx, uint32_t seq, int flags, const std::vector<float> &p) {
    const int32_t h[4] = {step, idx, static_cast<int32_t>(seq), flags};
    std::fwrite(h, sizeof h, 1, f);
    std::vector<float> db(p.size());
    for (size_t k = 0; k < p.size(); k++)
      db[k] = 10 * std::log10(std::max(p[k], 1e-12f));
    std::fwrite(db.data(), 4, db.size(), f);
  }

  FILE *_psd, *_hpsd;
  std::vector<float> _win, _hwin;
  float _wsum = 0, _hwsum = 0;
  std::vector<float> _frames[kN], _mean, _hmean;
  int _mean_n = 0;
  std::mutex _m;
  std::condition_variable _cv;
  std::deque<Job> _q;
  bool _done = false;
  std::thread _th;
};

struct Args {
  std::string mode = "full", out = "hop";
  int rate = 1, steps = 200, ops_per_bank = 0, settle_banks = 4;
  double dwell_ms = 150, gap_ms = 30, gain = 30;
  std::vector<int> chans = {36, 52, 100, 149};
  bool dump = false;
  int igi_kick = 0;      // live: 0 none, 1 after a hop that changes the AGC table (0x958), 2 after every hop;
                         // 3 as 1 with a plain rewrite of the IGI (no igi - 2 step)
  int drain_ms = 30;     // full/fast: StreamCfg::drain_ms
  int depth = 0;         // bulk-IN transfers posted (0: as the Receiver, 256 at >= 20 MS/s)
  int edge_banks = 8;    // banks after each step change written as single-bank PSDs ...
  int hi_banks = 3;      // ... the first this many also at 8192 bins (live: and the first 200 hops' banks)
  bool all_words = false; // live: write every hop word, changed or not
};

// One channel as the Receiver tunes it.
struct Tuning {
  int ch = 0, width = 20, centre = 0;
  Receiver::Primary p{};
  double centre_hz = 0;
};
Tuning tuning_for(int ch20, int rate) {
  RxSettings s;
  s.freq = devourer::chan_to_freq(ch20) * 1e6;
  s.rate_sel = rate;
  Tuning t;
  t.ch = ch20;
  t.width = Receiver::width_of(s, false);
  t.centre = Receiver::channel_for(s.freq, t.width);
  t.p = Receiver::primary_for(t.centre, t.width);
  t.centre_hz = Receiver::centre_of(t.centre);
  return t;
}

StreamCfg stream_cfg(const Args &a, const Tuning &t) {
  StreamCfg c; // as Receiver::worker builds it for a sweep step
  c.la.rate_sel = a.rate;
  c.depth = a.depth > 0 ? a.depth : a.rate <= 2 ? 256 : 64;
  c.la.igi = Receiver::igi_for(a.gain, false);
  c.la.no_cca = true;
  c.la.dfir = t.width >= 40 && Receiver::rate_of(a.rate) >= t.width * 1e6 ? t.width : 0;
  c.la.dma_type = kDmaBothPaths8822b;
  c.drain_ms = static_cast<unsigned>(a.drain_ms);
  return c;
}

uint32_t rf_read(Reg &r, int path, int addr) { return r.r32(static_cast<uint16_t>((path ? 0x2c00 : 0x2800) + addr * 4)) & 0xFFFFF; }

void dump_regs(Reg &r, FILE *f, const Tuning &t, bool first) {
  std::fprintf(f, "%s\"%d\":{\"centre\":%d,\"bb\":[", first ? "" : ",\n", t.ch, t.centre);
  for (int a = 0x800; a < 0x2000; a += 4)
    std::fprintf(f, "%s%u", a == 0x800 ? "" : ",", r.r32(static_cast<uint16_t>(a)));
  for (int path = 0; path < 2; path++) {
    std::fprintf(f, "],\"rf%c\":[", path ? 'b' : 'a');
    for (int a = 0; a < 0x100; a++)
      std::fprintf(f, "%s%u", a ? "," : "", rf_read(r, path, a));
  }
  std::fprintf(f, "]}");
}

// ---- live hops -------------------------------------------------------------------------------------
// FastRetune's write list on a same-band 8822B hop (devourer HalJaguar2::fast_retune): 0x958 (AGC
// table), 0x860 (CFO-tracking fc), RF 0xBE path A (VCO band), 0x838 (CCA nibble), RF18 paths A and B.
// RF writes are LSSI words: 0xC90 / 0xE90 = (addr << 20) | data.
struct HopWrite {
  uint16_t reg;
  int rf_path; // -1: BB register (read back from reg); else the RF path read back through the shadow
  int rf_addr;
};
const HopWrite kHopWrites[] = {{0x0958, -1, 0},    {0x0860, -1, 0},    {0x0C90, 0, 0xBE},
                               {0x0838, -1, 0},    {0x0C90, 0, 0x18},  {0x0E90, 1, 0x18}};
constexpr int kNW = sizeof kHopWrites / sizeof *kHopWrites;

std::vector<uint32_t> hop_words(Reg &r) {
  std::vector<uint32_t> w;
  for (const HopWrite &h : kHopWrites)
    w.push_back(h.rf_path < 0 ? r.r32(h.reg)
                              : (static_cast<uint32_t>(h.rf_addr) << 20) | rf_read(r, h.rf_path, h.rf_addr));
  return w;
}

} // namespace

int main(int argc, char **argv) {
  Args a;
  for (int i = 1; i < argc; i++) {
    const std::string k = argv[i];
    const auto v = [&]() -> std::string {
      if (i + 1 >= argc) {
        std::fprintf(stderr, "%s needs a value\n", k.c_str());
        std::exit(2);
      }
      return argv[++i];
    };
    if (k == "--mode") a.mode = v();
    else if (k == "--rate") a.rate = std::stoi(v());
    else if (k == "--steps") a.steps = std::stoi(v());
    else if (k == "--dwell-ms") a.dwell_ms = std::stod(v());
    else if (k == "--gap-ms") a.gap_ms = std::stod(v());
    else if (k == "--gain") a.gain = std::stod(v());
    else if (k == "--ops-per-bank") a.ops_per_bank = std::stoi(v());
    else if (k == "--settle-banks") a.settle_banks = std::stoi(v());
    else if (k == "--out") a.out = v();
    else if (k == "--dump") a.dump = true;
    else if (k == "--igi-kick") a.igi_kick = std::stoi(v());
    else if (k == "--all-words") a.all_words = true;
    else if (k == "--drain-ms") a.drain_ms = std::stoi(v());
    else if (k == "--depth") a.depth = std::stoi(v());
    else if (k == "--edge-banks") a.edge_banks = std::stoi(v());
    else if (k == "--hi-banks") a.hi_banks = std::stoi(v());
    else if (k == "--chans") {
      a.chans.clear();
      std::stringstream ss(v());
      for (std::string t; std::getline(ss, t, ',');)
        a.chans.push_back(std::stoi(t));
    } else {
      std::fprintf(stderr, "unknown arg %s\n", k.c_str());
      return 2;
    }
  }
  if ((a.mode != "full" && a.mode != "fast" && a.mode != "mixed" && a.mode != "live") || a.chans.empty() || a.rate < 1 || a.rate > 5) {
    std::fprintf(stderr, "usage: wsdr_hop --mode full|fast|mixed|live [--rate 1..5] [--chans 36,52,100,149] [--steps N]\n"
                         "                [--dwell-ms MS] [--gap-ms MS] [--gain DB] [--ops-per-bank N] [--out PREFIX]\n");
    return 2;
  }
  if (a.ops_per_bank <= 0)
    a.ops_per_bank = a.rate <= 1 ? 1 : 3; // 40 MS/s: one transfer per bank (FINDINGS, live gain)
  std::vector<Tuning> tun;
  for (int ch : a.chans)
    tun.push_back(tuning_for(ch, a.rate));
  const double fs = Receiver::rate_of(a.rate), period_us = kBankBytes / 8.0 / fs * 1e6;
  const uint64_t dwell_banks = static_cast<uint64_t>(std::ceil(a.dwell_ms * 1e-3 * fs / (kBankBytes / 8.0)));

  Session s(std::make_shared<Logger>());
  OpenOpts o;
  o.pid = kPid8812bu;
  o.channel = tun[0].p.channel;
  o.bw = tun[0].width;
  o.offset = tun[0].p.offset;
  o.thermal_track = false;
  try {
    s.open(o);
  } catch (const std::exception &e) {
    std::fprintf(stderr, "open: %s\n", e.what());
    return 3;
  }
  Reg &r = s.reg();
  std::printf("{\"ev\":\"open\",\"superspeed\":%d,\"mode\":\"%s\",\"fs\":%.0f,\"dwell_banks\":%llu,\"period_us\":%.1f}\n",
              s.superspeed(), a.mode.c_str(), fs, static_cast<unsigned long long>(dwell_banks), period_us);
  FILE *jl = std::fopen((a.out + ".jsonl").c_str(), "w");
  FILE *psd = std::fopen((a.out + ".psd").c_str(), "wb");
  FILE *hpsd = std::fopen((a.out + ".hpsd").c_str(), "wb");
  if (!jl || !psd || !hpsd) {
    std::fprintf(stderr, "cannot write %s.*\n", a.out.c_str());
    return 2;
  }
  std::fprintf(jl, "{\"ev\":\"cfg\",\"mode\":\"%s\",\"rate\":%d,\"fs\":%.0f,\"period_us\":%.3f,\"dwell_banks\":%llu,"
                   "\"gap_ms\":%.1f,\"gain\":%.1f,\"ops_per_bank\":%d,\"chans\":[",
               a.mode.c_str(), a.rate, fs, period_us, static_cast<unsigned long long>(dwell_banks), a.gap_ms, a.gain,
               a.ops_per_bank);
  for (size_t i = 0; i < tun.size(); i++)
    std::fprintf(jl, "%s{\"ch\":%d,\"centre\":%d,\"width\":%d,\"primary\":%d,\"offset\":%d}", i ? "," : "", tun[i].ch,
                 tun[i].centre, tun[i].width, tun[i].p.channel, tun[i].p.offset);
  std::fprintf(jl, "]}\n");

  // Per-channel hop words, from a full tune of each (also the register dump).
  std::vector<std::vector<uint32_t>> words(tun.size());
  if (a.mode == "live" || a.dump) {
    FILE *df = a.dump ? std::fopen((a.out + ".regs.json").c_str(), "w") : nullptr;
    if (df)
      std::fprintf(df, "{");
    for (size_t i = 0; i < tun.size(); i++) {
      s.tune(tun[i].p.channel, tun[i].width, tun[i].p.offset);
      words[i] = hop_words(r);
      if (df)
        dump_regs(r, df, tun[i], i == 0);
      std::fprintf(jl, "{\"ev\":\"words\",\"ch\":%d,\"w\":[", tun[i].ch);
      for (int k = 0; k < kNW; k++)
        std::fprintf(jl, "%s%u", k ? "," : "", words[i][static_cast<size_t>(k)]);
      std::fprintf(jl, "]}\n");
    }
    if (df) {
      std::fprintf(df, "}\n");
      std::fclose(df);
    }
    s.tune(tun[0].p.channel, tun[0].width, tun[0].p.offset);
  }

  Analyzer an(psd, hpsd);
  int faults = 0;
  if (a.mode != "live") {
    clk::time_point last_bank{}; // previous step's last delivered bank
    int cur = 0;                 // channel index the radio is on (opened on tun[0])
    double prev_tail[5] = {};    // previous step: last bank -> loop left, halt, cancel, restore, gap
    for (int step = 0; step < a.steps; step++) {
      const int ci = step % static_cast<int>(tun.size());
      const Tuning &t = tun[static_cast<size_t>(ci)];
      const auto t0 = clk::now();
      bool fast_used = false;
      std::string err;
      try {
        if (step > 0 && ci != cur) {
          const Tuning &p = tun[static_cast<size_t>(cur)];
          // mixed: full tunes on even passes over the list, FastRetune on odd ones (same air for both)
          const bool fast = a.mode == "fast" || (a.mode == "mixed" && (step / static_cast<int>(tun.size())) % 2 == 1);
          if (fast && p.width == t.width)
            s.radio()->FastRetune(static_cast<uint8_t>(t.p.channel), true), fast_used = true;
          else
            s.tune(t.p.channel, t.width, t.p.offset);
        }
      } catch (const std::exception &e) {
        err = std::string("tune: ") + e.what();
      }
      cur = ci;
      const bool cross = step > 0 && (t.centre <= 14) != (tun[static_cast<size_t>((step - 1) % tun.size())].centre <= 14);
      const auto tuned = clk::now();
      Marks mk;
      StreamCfg c = stream_cfg(a, t);
      c.marks = &mk;
      uint64_t n = 0;
      clk::time_point first_bank{}, this_last{};
      unsigned stale = 0;
      const auto on_bank = [&](const uint8_t *bank, const BankInfo &bi) {
        const auto now = clk::now();
        if (n == 0)
          first_bank = now;
        this_last = now;
        stale += bi.stale;
        const uint64_t eb = static_cast<uint64_t>(a.edge_banks);
        const bool edge = n < eb, fl = n >= eb && n % 8 == 0;
        if (edge || fl) {
          Analyzer::Job j;
          j.hi = n < static_cast<uint64_t>(a.hi_banks);
          j.step = step;
          j.idx = static_cast<int>(n);
          j.seq = bi.seq;
          j.edge = edge;
          j.floor = fl;
          j.bank.assign(bank, bank + kBankBytes);
          an.push(std::move(j));
        }
        return ++n < dwell_banks;
      };
      StreamStats ss;
      if (err.empty()) {
        ss = Stream8822b(s, c).run(on_bank);
        err = ss.error;
      }
      const auto ran = clk::now();
      if (a.gap_ms > 0)
        std::this_thread::sleep_for(std::chrono::duration<double, std::milli>(a.gap_ms));
      const auto gapped = clk::now();
      Analyzer::Job e;
      e.step = step;
      e.end = true;
      an.push(std::move(e));
      faults += !err.empty();
      // Listen-free time: from the end of the previous step's last bank to the start of this step's first
      // (both delivered with the same ship latency, so the delivery gap less one period).
      const double dead = step > 0 && n && last_bank != clk::time_point{} ? us(last_bank, first_bank) - period_us : -1;
      std::fprintf(jl,
                   "{\"ev\":\"step\",\"step\":%d,\"ch\":%d,\"centre\":%d,\"fast\":%d,\"cross\":%d,\"banks\":%llu,"
                   "\"retries\":%u,\"stale\":%u,\"strays\":%u,\"dead_us\":%.1f,"
                   "\"prev_tail_us\":%.1f,\"prev_halt_us\":%.1f,\"prev_cancel_us\":%.1f,\"prev_restore_us\":%.1f,"
                   "\"prev_gap_us\":%.1f,\"tune_us\":%.1f,\"pre_us\":%.1f,\"load_us\":%.1f,\"cfg_us\":%.1f,"
                   "\"post_us\":%.1f,\"arm_us\":%.1f,\"first_pkt_us\":%.1f,\"first_bank_us\":%.1f,\"error\":\"%s\"}\n",
                   step, t.ch, t.centre, fast_used, cross, static_cast<unsigned long long>(n), ss.start_retries, stale, ss.strays,
                   dead, prev_tail[0], prev_tail[1], prev_tail[2], prev_tail[3], prev_tail[4], us(t0, tuned),
                   us(tuned, mk.entered), us(mk.entered, mk.loaded), us(mk.loaded, mk.configured),
                   us(mk.configured, mk.posted), us(mk.posted, mk.armed), us(mk.armed, mk.first_pkt),
                   n ? us(mk.armed, first_bank) : -1, err.c_str());
      std::fflush(jl);
      if (n) {
        last_bank = this_last;
        prev_tail[0] = us(this_last, mk.stopping);
        prev_tail[1] = us(mk.stopping, mk.halted);
        prev_tail[2] = us(mk.halted, mk.cancelled);
        prev_tail[3] = us(mk.cancelled, mk.restored);
        prev_tail[4] = us(ran, gapped) + us(mk.restored, ran);
      } else {
        last_bank = {};
      }
      if (!err.empty())
        std::fprintf(stderr, "step %d (ch %d): %s\n", step, t.ch, err.c_str());
      if ((step + 1) % 100 == 0)
        std::fprintf(stderr, "%d steps, %d faults\n", step + 1, faults);
    }
  } else {
    // One stream; hops between dwells. Table word k*kNW + j is channel k's write j.
    for (size_t i = 1; i < tun.size(); i++)
      if (tun[i].width != tun[0].width || (tun[i].centre <= 14) != (tun[0].centre <= 14)) {
        std::fprintf(stderr, "live: one band and one width only\n");
        return 2;
      }
    StreamCfg c = stream_cfg(a, tun[0]);
    for (auto &w : words)
      c.tab_words.insert(c.tab_words.end(), w.begin(), w.end());
    int step = 0, cur = 0, next_ci = 0;
    uint64_t step_first = 0;   // seq of the current step's first bank
    uint64_t hop_first = 0;    // seq of the bank on which the current hop's first transfer went out
    clk::time_point hop_t0{};
    bool hopping = false;
    // One register write the table way: read `val` from `tab`, write it, read it back.
    struct LiveWrite {
      uint16_t tab, reg;
      uint32_t val;
      bool byte;           // 8-bit write (IGI, through the live-gain byte table), else 32-bit
      int rf_path, rf_addr; // rf_path >= 0: an LSSI write, read back through the RF shadow window
    };
    std::vector<LiveWrite> ops; // the current hop's writes
    size_t op = 0;
    int phase = 0;              // 0 table read, 1 write, 2 read back
    int fails = 0, xfers = 0, usb_errors = 0, usb_errors_total = 0;
    std::string err;
    const int igi = Receiver::igi_for(a.gain, false);
    const uint8_t igi_keep[2] = {static_cast<uint8_t>(r.r8(0x0C50) & 0x80), static_cast<uint8_t>(r.r8(0x0E50) & 0x80)};
    const auto push_bank = [&](const uint8_t *bank, uint32_t seq, int idx, bool edge, bool fl, int flags = 0) {
      Analyzer::Job j;
      j.flags = flags;
      j.hi = flags == 2 ? step < 200 : idx < a.hi_banks;
      j.step = step;
      j.idx = idx;
      j.seq = seq;
      j.edge = edge;
      j.floor = fl;
      j.bank.assign(bank, bank + kBankBytes);
      an.push(std::move(j));
    };
    const auto start_hop = [&](uint32_t seq) {
      next_ci = (cur + 1) % static_cast<int>(tun.size());
      ops.clear();
      const auto &nw = words[static_cast<size_t>(next_ci)], &cw = words[static_cast<size_t>(cur)];
      for (int j = 0; j < kNW; j++)
        if (nw[static_cast<size_t>(j)] != cw[static_cast<size_t>(j)] || a.all_words) {
          const HopWrite &h = kHopWrites[j];
          ops.push_back({static_cast<uint16_t>(kTabWordsReg + 4 * (next_ci * kNW + j)), h.reg, nw[static_cast<size_t>(j)],
                         false, h.rf_path, h.rf_addr});
        }
      // devourer's full channel set ends with an IGI toggle (igi - 2, igi) on both paths
      if (a.igi_kick == 2 || (a.igi_kick != 0 && nw[0] != cw[0]))
        for (int path = 0; path < 2; path++)
          for (int d : {-2, 0}) {
            if (d && a.igi_kick == 3)
              continue;
            const uint8_t v = static_cast<uint8_t>((igi + d) | igi_keep[path]);
            ops.push_back({static_cast<uint16_t>(0x8800 + v), static_cast<uint16_t>(path ? 0x0E50 : 0x0C50), v, true, -1, 0});
          }
      op = 0;
      phase = 0;
      fails = xfers = usb_errors = 0;
      hop_first = seq;
      hop_t0 = clk::now();
      hopping = true;
    };
    const auto do_op1 = [&]() {
      const LiveWrite &w = ops[op];
      xfers++;
      if (phase == 0) {
        if ((w.byte ? r.r8(w.tab) : r.r32(w.tab)) != w.val)
          throw std::runtime_error("table at " + hex32(w.tab) + " reads wrong");
        phase = 1;
      } else if (phase == 1) {
        if (w.byte)
          r.w8(w.reg, static_cast<uint8_t>(w.val));
        else
          r.w32(w.reg, w.val);
        phase = 2;
      } else {
        const uint32_t got = w.byte ? r.r8(w.reg)
                             : w.rf_path < 0 ? r.r32(w.reg)
                                             : (static_cast<uint32_t>(w.rf_addr) << 20) | rf_read(r, w.rf_path, w.rf_addr);
        if (got == w.val) {
          op++;
        } else if (++fails > 16) {
          throw std::runtime_error("hop write to " + hex32(w.reg) + " does not hold");
        }
        phase = 0; // next write, or this one again from its table read
      }
    };
    // MEASURED: now and then a control transfer STALLs (LIBUSB_ERROR_PIPE, 1 in ~5000 hops' worth). The
    // next one goes through; the read-back makes a repeat safe, so start this write again from its table read.
    const auto do_op = [&]() {
      try {
        do_op1();
      } catch (const UsbError &e) {
        usb_errors_total++;
        if (++usb_errors > 8)
          throw;
        phase = 0;
      }
    };
    uint64_t total_fails = 0;
    const auto on_bank = [&](const uint8_t *bank, const BankInfo &bi) {
      const uint64_t seq = bi.seq;
      if (hopping) {
        push_bank(bank, bi.seq, static_cast<int>(seq - hop_first), true, false, 2);
        for (int k = 0; k < a.ops_per_bank && op < ops.size(); k++)
          do_op();
        if (op >= ops.size()) { // the hop's last read-back is done: the next bank opens the new step
          const double hop_us = us(hop_t0, clk::now());
          std::fprintf(jl,
                       "{\"ev\":\"hop\",\"step\":%d,\"from\":%d,\"to\":%d,\"first_seq\":%llu,\"last_seq\":%llu,"
                       "\"xfers\":%d,\"fails\":%d,\"hop_us\":%.1f}\n",
                       step, tun[static_cast<size_t>(cur)].ch, tun[static_cast<size_t>(next_ci)].ch,
                       static_cast<unsigned long long>(hop_first), static_cast<unsigned long long>(seq), xfers, fails,
                       hop_us);
          total_fails += static_cast<uint64_t>(fails);
          Analyzer::Job e;
          e.step = step;
          e.end = true;
          an.push(std::move(e));
          step++;
          cur = next_ci;
          step_first = seq + 1;
          hopping = false;
          if (step >= a.steps)
            return false;
          if (step % 100 == 0)
            std::fprintf(stderr, "%d hops\n", step);
        }
        return true;
      }
      const uint64_t n = seq - step_first;
      const bool edge = n < static_cast<uint64_t>(a.edge_banks);
      const bool fl = n >= static_cast<uint64_t>(a.settle_banks) && n % 8 == 0;
      if (edge || fl)
        push_bank(bank, bi.seq, static_cast<int>(n), edge, fl);
      if (n + 1 >= dwell_banks)
        start_hop(bi.seq + 1);
      return true;
    };
    const auto t0 = clk::now();
    StreamStats ss = Stream8822b(s, c).run(on_bank);
    err = ss.error;
    faults += !err.empty();
    std::fprintf(jl, "{\"ev\":\"live\",\"hops\":%d,\"banks\":%llu,\"stale\":%u,\"wall_s\":%.2f,\"end_max_us\":%.1f,"
                     "\"write_retries\":%llu,\"usb_errors\":%d,\"error\":\"%s\"}\n",
                 step, static_cast<unsigned long long>(ss.banks), ss.stale, us(t0, clk::now()) / 1e6, ss.end_max_us,
                 static_cast<unsigned long long>(total_fails), usb_errors_total, err.c_str());
    if (!err.empty())
      std::fprintf(stderr, "live: %s (after %d hops)\n", err.c_str(), step);
    s.tune(tun[0].p.channel, tun[0].width, tun[0].p.offset); // devourer's own state again
  }
  an.finish();
  for (const auto &[st, f] : an.floors)
    std::fprintf(jl, "{\"ev\":\"floor\",\"step\":%d,\"db\":%.2f}\n", st, f);
  std::fclose(jl);
  std::fclose(psd);
  std::fclose(hpsd);
  std::printf("{\"ev\":\"done\",\"faults\":%d}\n", faults);
  return faults ? 1 : 0;
}
