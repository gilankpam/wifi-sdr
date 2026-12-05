/* fastretune_igi_check — does a FastRetune hop leave the RX gain where a full
 * SetMonitorChannel puts it? (Jaguar2 8822B, fixed IGI.)
 *
 * The receiver stays up and the gain stays fixed (no DIG on Jaguar2), so the
 * ADC noise floor is the gain. Each pass runs the channel list twice:
 * first as a chain of FastRetune hops, then as a chain of full
 * SetMonitorChannel sets, and takes one LA-mode ADC capture (path A,
 * 40 Msps, manual trigger) on every channel. Passes alternate the two
 * modes, so a neighbour's traffic drifting a channel's floor hits both.
 * The floor of a capture is the median over bins of the 10th-percentile
 * PSD (256-point Hann segments). The verdict is, per channel, the median
 * floor after a hop minus the median floor after a full set: about 0 dB
 * when the hop leaves the gain right.
 *
 *   sudo build/FastRetuneIgiCheck --pid 0xb812 [--passes 8] [--bw 40]
 *        [--channels 36,52,100,149] [--igi 0x30] [--no-cca 1] [--settle-ms 20]
 *
 * One line per capture (CAP mode channel floor_db) and one per channel
 * (DELTA channel hop-full n). Exit 0 = ran (the deltas are the result);
 * 3 = no adapter; 4 = not a Jaguar2 device; 5 = a capture failed.
 */
#include <algorithm>
#include <chrono>
#include <cmath>
#include <complex>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <memory>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

#if __has_include(<libusb.h>)
#include <libusb.h>
#else
#include <libusb-1.0/libusb.h>
#endif

#include "DeviceSession.h"
#include "IRtlRadio.h"
#include "LaCapture.h"
#include "WiFiDriver.h"
#include "jaguar2/RtlJaguar2Device.h"
#include "logger.h"

namespace {

constexpr int kN = 256;

double median(std::vector<double> v) {
  std::sort(v.begin(), v.end());
  const size_t n = v.size();
  return n == 0 ? NAN : (n % 2 ? v[n / 2] : 0.5 * (v[n / 2 - 1] + v[n / 2]));
}

/* LA word at dma0/port 0x880: one complex sample, 12-bit two's complement,
 * I = [11:0], Q = [23:12] of the low dword (docs/la-capture.md). */
double floor_db(const std::vector<uint64_t> &w) {
  std::vector<std::complex<double>> x;
  x.reserve(w.size());
  for (uint64_t v : w) {
    auto s12 = [](uint32_t f) { return static_cast<double>(static_cast<int32_t>(f << 20) >> 20); };
    x.emplace_back(s12(v & 0xfff), s12((v >> 12) & 0xfff));
  }
  std::vector<double> win(kN);
  for (int i = 0; i < kN; i++)
    win[i] = 0.5 - 0.5 * std::cos(2 * M_PI * i / kN);
  std::vector<std::complex<double>> tw(kN);
  for (int i = 0; i < kN; i++)
    tw[i] = std::polar(1.0, -2 * M_PI * i / kN);
  const size_t segs = x.size() / kN;
  std::vector<std::vector<double>> per_bin(kN);
  for (size_t s = 0; s < segs; s++) {
    const std::complex<double> *p = &x[s * kN];
    std::complex<double> mean = 0;
    for (int i = 0; i < kN; i++)
      mean += p[i];
    mean /= kN;
    for (int k = 0; k < kN; k++) {
      std::complex<double> acc = 0;
      for (int i = 0; i < kN; i++)
        acc += (p[i] - mean) * win[i] * tw[(static_cast<size_t>(k) * i) % kN];
      per_bin[k].push_back(std::norm(acc));
    }
  }
  std::vector<double> p10;
  for (int k = 1; k < kN; k++) { /* (bin 0: DC) */
    auto &v = per_bin[k];
    if (v.empty())
      continue;
    std::sort(v.begin(), v.end());
    p10.push_back(v[v.size() / 10]);
  }
  return 10 * std::log10(median(p10));
}

} // namespace

int main(int argc, char **argv) {
  uint16_t vid = 0x0bda, pid = 0xb812;
  int passes = 8, bw = 40, igi = -1, no_cca = 0, settle_ms = 20;
  std::vector<int> chans{36, 52, 100, 149};
  for (int i = 1; i + 1 < argc; i += 2) {
    const std::string k = argv[i];
    if (k == "--vid")
      vid = static_cast<uint16_t>(std::strtoul(argv[i + 1], nullptr, 0));
    else if (k == "--pid")
      pid = static_cast<uint16_t>(std::strtoul(argv[i + 1], nullptr, 0));
    else if (k == "--passes")
      passes = std::atoi(argv[i + 1]);
    else if (k == "--bw")
      bw = std::atoi(argv[i + 1]);
    else if (k == "--igi")
      igi = static_cast<int>(std::strtol(argv[i + 1], nullptr, 0));
    else if (k == "--settle-ms")
      settle_ms = std::atoi(argv[i + 1]);
    else if (k == "--no-cca")
      no_cca = std::atoi(argv[i + 1]);
    else if (k == "--channels") {
      chans.clear();
      std::stringstream ss(argv[i + 1]);
      for (std::string t; std::getline(ss, t, ',');)
        chans.push_back(std::atoi(t.c_str()));
    }
  }

  auto logger = std::make_shared<Logger>();
  libusb_context *ctx = nullptr;
  if (libusb_init(&ctx) < 0)
    return 3;
  devourer::DeviceSession session(logger);
  libusb_device_handle *handle = libusb_open_device_with_vid_pid(ctx, vid, pid);
  if (!handle) {
    std::fprintf(stderr, "no adapter %04x:%04x\n", vid, pid);
    return 3;
  }
  std::shared_ptr<devourer::UsbDeviceLock> lock;
  if (devourer::claim_interface_then_reset(handle, devourer::find_wifi_interface(handle), logger,
                                           /*do_reset=*/true, lock) != 0) {
    session.adopt_handle(handle);
    return 3;
  }
  session.adopt_handle(handle);
  session.adopt_lock(lock);
  devourer::DeviceConfig cfg; /* Jaguar2 keeps the IGI fixed (0x40 unless cfg.rx.igi) */
  if (igi >= 0)
    cfg.rx.igi = static_cast<uint8_t>(igi);
  cfg.tuning.disable_cca = no_cca != 0; /* no packet detection: no AGC steps */
  WiFiDriver driver(logger);
  std::unique_ptr<IRadio> owned = driver.CreateRadio(handle, ctx, lock, cfg);
  if (!owned)
    return 3;
  session.adopt_device(std::move(owned));
  auto *const j2 = dynamic_cast<RtlJaguar2Device *>(session.device());
  if (!j2) {
    std::printf("SKIP not a Jaguar2 device\n");
    return 4;
  }

  const ChannelWidth_t width = bw == 20 ? CHANNEL_WIDTH_20 : bw == 80 ? CHANNEL_WIDTH_80 : CHANNEL_WIDTH_40;
  auto sel = [&](int ch) {
    return SelectedChannel{.Channel = static_cast<uint8_t>(ch),
                           .ChannelOffset = static_cast<uint8_t>(bw == 20 ? 0 : 1),
                           .ChannelWidth = width};
  };
  j2->InitWrite(sel(chans.back()));

  devourer::LaParams lp;
  lp.trig_mode = devourer::LaTrigMode::AdcMacTrig;
  lp.mac_sig = devourer::LaMacSig::Manual;
  lp.smp_rate = 1; /* 40 Msps */
  lp.dma_type = 0;
  lp.dbg_port = 0x880; /* ADC, path A */
  lp.trigger_time_us = 10;
  lp.max_samples = 8192;

  std::map<int, std::vector<double>> hop, full;
  for (int pass = 0; pass < passes; pass++) {
    for (int m = 0; m < 2; m++) {
      const bool fast = (pass + m) % 2 == 0; /* alternate which mode goes first */
      for (int ch : chans) {
        if (fast)
          j2->FastRetune(static_cast<uint8_t>(ch), true);
        else
          j2->SetMonitorChannel(sel(ch));
        std::this_thread::sleep_for(std::chrono::milliseconds(settle_ms)); /* (the offset lasts the dwell) */
        const devourer::LaResult r = j2->la_capture(lp);
        if (!r.ok || r.samples.size() < static_cast<size_t>(kN) * 16) {
          std::printf("FAIL capture on ch %d (%s)\n", ch, r.wedged ? "wedged" : r.poll_timeout ? "timeout" : "short");
          return 5;
        }
        const double f = floor_db(r.samples);
        (fast ? hop : full)[ch].push_back(f);
        std::printf("CAP pass=%d mode=%s ch=%d floor_db=%.2f\n", pass, fast ? "hop" : "full", ch, f);
        std::fflush(stdout);
      }
    }
  }
  for (int ch : chans)
    std::printf("DELTA ch=%d hop-full=%+.2f n=%zu/%zu\n", ch, median(hop[ch]) - median(full[ch]),
                hop[ch].size(), full[ch].size());
  return 0;
}
