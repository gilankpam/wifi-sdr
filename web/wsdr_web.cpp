// SPDX-License-Identifier: GPL-2.0-only
// wsdr_web: wsdr::Receiver in a web page (WebAssembly, the adapter over WebUSB). A test harness and a minimal
// spectrum view, the browser counterpart of wsdr_rxtest: open an adapter, stream, and report once a second what
// the stream did (banks, restarts, drops, gaps, the capture stamps) plus an averaged spectrum of path A.
//
// The page talks to it through two exported functions, on the module's main thread:
//   wsdr_init()          once, after the module loaded
//   wsdr_cmd(line)       "open RATE_SEL FREQ_HZ [DEPTH]" | "set RATE_SEL FREQ_HZ" | "close"
//                        | "stall MS EVERY_MS" (the sink sleeps MS every EVERY_MS: a page that pauses; 0 0 off)
// and gets JSON lines back through Module.onEvent(text): {"ev":"open",...}, {"ev":"status",...} once a second,
// {"ev":"spectrum","f0":..,"df":..,"db":[...]} four times a second, {"ev":"error","msg":...}.
// The main thread must never block: it serves libusb's proxied WebUSB calls and the bulk-IN reader
// (src/bulkin_js.h). Every Receiver call runs on the command thread here; the sink runs on the stream thread.
#include <emscripten.h>
#include <emscripten/threading.h>

#include <atomic>
#include <chrono>
#include <cmath>
#include <complex>
#include <condition_variable>
#include <cstdio>
#include <cstring>
#include <deque>
#include <memory>
#include <mutex>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

#include "receiver.h"
#include "stream88xx.h"

using namespace wsdr;

namespace {

void to_page(const std::string &json) {
  char *p = strdup(json.c_str()); // freed on the main thread once delivered
  MAIN_THREAD_ASYNC_EM_ASM(
      {
        const s = UTF8ToString($0);
        _free($0);
        if (Module.onEvent)
          Module.onEvent(s);
      },
      p);
}

std::string esc(std::string s) {
  for (char &c : s)
    if (c == '"' || c == '\\' || static_cast<unsigned char>(c) < 0x20)
      c = ' ';
  return s;
}

// A radix-2 FFT, enough for a 256-point view (no library in the web build).
constexpr int kN = 256;
void fft(std::complex<float> *x) {
  for (int i = 1, j = 0; i < kN; i++) {
    int bit = kN >> 1;
    for (; j & bit; bit >>= 1)
      j ^= bit;
    j ^= bit;
    if (i < j)
      std::swap(x[i], x[j]);
  }
  for (int len = 2; len <= kN; len <<= 1) {
    const float a = -2.f * static_cast<float>(M_PI) / static_cast<float>(len);
    const std::complex<float> w(std::cos(a), std::sin(a));
    for (int i = 0; i < kN; i += len) {
      std::complex<float> v(1, 0);
      for (int k = 0; k < len / 2; k++) {
        const auto u = x[i + k], t = x[i + k + len / 2] * v;
        x[i + k] = u + t;
        x[i + k + len / 2] = u - t;
        v *= w;
      }
    }
  }
}

struct Stats { // written by the sink (stream thread), read by the reporter
  std::atomic<uint64_t> banks{0}, gaps{0}, gap_banks{0}, seq_bad{0}, gens{0}, stalls{0};
  std::atomic<double> stamp_err_max{0};
};

class App {
public:
  App() : _t([this] { run(); }) {}
  void cmd(std::string line) {
    {
      std::lock_guard<std::mutex> l(_m);
      _q.push_back(std::move(line));
    }
    _cv.notify_one();
  }

private:
  void run() {
    for (;;) {
      std::string line;
      {
        std::unique_lock<std::mutex> l(_m);
        _cv.wait_for(l, std::chrono::milliseconds(250), [&] { return !_q.empty(); });
        if (!_q.empty()) {
          line = std::move(_q.front());
          _q.pop_front();
        }
      }
      if (!line.empty())
        handle(line);
      tick();
    }
  }

  void handle(const std::string &line) {
    std::istringstream in(line);
    std::string op;
    in >> op;
    try {
      if (op == "open" || op == "set") {
        RxSettings s = op == "set" && _rx ? _rx->settings() : RxSettings{}; // (open: the defaults, depth too)
        in >> s.rate_sel >> s.freq;
        if (int depth = 0; in >> depth)
          s.depth = depth; // transfers kept in flight (0: the Receiver's default)
        s.allow_gapped = true; // a rate the link cannot carry streams gapped (USB 2)
        if (op == "set" && _rx) {
          _rx->set(s);
          return;
        }
        close();
        _rx = std::make_unique<Receiver>(std::make_shared<Logger>());
        try {
          open(s);
        } catch (...) {
          close(); // (no Receiver left that never opened: a later set opens anew)
          to_page("{\"ev\":\"closed\"}");
          throw;
        }
      } else if (op == "stall") {
        int ms = 0, every = 0;
        in >> ms >> every;
        _stall_ms = ms;
        _stall_every_ms = every;
      } else if (op == "close") {
        close();
        to_page("{\"ev\":\"closed\"}");
      }
    } catch (const std::exception &e) {
      to_page(std::string("{\"ev\":\"error\",\"msg\":\"") + esc(e.what()) + "\"}");
    }
  }

  void open(const RxSettings &s) {
    uint16_t pid = 0;
    std::string err;
    for (const uint16_t p : {kPid8812bu, kPid8812cu, kPid8812eu}) {
      try {
        _rx->open(p, s);
        pid = p;
        break;
      } catch (const OpenError &e) {
        err = e.what();
        if (e.kind != OpenError::NotFound)
          throw;
      }
    }
    if (!pid)
      throw std::runtime_error("no adapter: " + err);
    const RxCaps c = _rx->caps();
    char b[384];
    std::snprintf(b, sizeof b,
                  "{\"ev\":\"open\",\"chip\":\"%s\",\"mac\":\"%s\",\"superspeed\":%d,\"min_rate_sel\":%d,\"paths\":%d,"
                  "\"js_bulkin\":%d}",
                  esc(c.chip).c_str(), esc(c.mac).c_str(), c.superspeed, c.min_rate_sel, c.paths,
#ifdef WSDR_JS_BULKIN
                  1
#else
                  0
#endif
    );
    to_page(b);
    _st = std::make_unique<Stats>();
    _spec.assign(kN, 0);
    _spec_n = 0;
    _t0 = std::chrono::steady_clock::now();
    _last = _t0;
    _last_banks = 0;
    Stats *st = _st.get();
    _rx->start([this, st](const uint8_t *bank, size_t n, const BankMeta &m) { sink(st, bank, n, m); });
  }

  void close() {
    if (_rx) {
      _rx->close();
      _rx.reset();
    }
    _st.reset(); // (after the Receiver: its sink, which writes here, has stopped)
  }

  // The stream thread: count, check the stamps and seq, and fold every 8th bank's first 256 samples into the
  // spectrum. Copies nothing else; must stay short.
  void sink(Stats *st, const uint8_t *bank, size_t n, const BankMeta &m) {
    const double bank_s = Stream8822b::kBankSamples / m.fs;
    if (m.gen == _gen && _prev_t > 0) {
      if (!m.gapped)
        st->stamp_err_max = std::max(st->stamp_err_max.load(), std::abs(m.t_utc - _prev_t - (1.0 + m.gap) * bank_s));
      if (m.seq != _prev_seq + 1 + m.gap)
        st->seq_bad++;
    } else if (m.gen != _gen) {
      st->gens++;
    }
    _gen = m.gen;
    _prev_t = m.t_utc;
    _prev_seq = m.seq;
    st->banks++;
    st->gaps += m.gap > 0;
    st->gap_banks += m.gap;
    _fs = m.fs;
    _centre = m.centre_hz;
    if (_stall_ms > 0 && _stall_every_ms > 0) {
      const auto now = std::chrono::steady_clock::now();
      if (now - _last_stall >= std::chrono::milliseconds(_stall_every_ms.load())) {
        std::this_thread::sleep_for(std::chrono::milliseconds(_stall_ms.load()));
        _last_stall = std::chrono::steady_clock::now();
        st->stalls++;
      }
    }
    if ((st->banks & 7) == 0 && n >= kN * 8) {
      std::complex<float> x[kN];
      for (int i = 0; i < kN; i++) {
        uint64_t w;
        std::memcpy(&w, bank + 8 * i, 8);
        const float win = 0.5f - 0.5f * std::cos(2.f * static_cast<float>(M_PI) * i / kN);
        x[i] = std::complex<float>(static_cast<float>(la_i(w)), static_cast<float>(la_q(w))) * win;
      }
      fft(x);
      std::lock_guard<std::mutex> l(_spec_m);
      for (int i = 0; i < kN; i++)
        _spec[i] += std::norm(x[i]);
      _spec_n++;
    }
  }

  void tick() {
    if (!_rx || !_st)
      return;
    const auto now = std::chrono::steady_clock::now();
    { // spectrum, every tick (~4 Hz)
      std::vector<float> s;
      int n;
      {
        std::lock_guard<std::mutex> l(_spec_m);
        s.swap(_spec);
        _spec.assign(kN, 0);
        n = _spec_n;
        _spec_n = 0;
      }
      if (n) {
        std::string j = "{\"ev\":\"spectrum\",\"f0\":" + std::to_string(_centre - _fs / 2) +
                        ",\"df\":" + std::to_string(_fs / kN) + ",\"db\":[";
        for (int i = 0; i < kN; i++) {
          const float v = s[(i + kN / 2) % kN] / static_cast<float>(n);
          char b[16];
          std::snprintf(b, sizeof b, "%s%.1f", i ? "," : "", 10 * std::log10(v + 1e-3f));
          j += b;
        }
        to_page(j + "]}");
      }
    }
    if (now - _last < std::chrono::seconds(1))
      return;
    const double dt = std::chrono::duration<double>(now - _last).count();
    _last = now;
    const RxStatus r = _rx->status();
    const uint64_t banks = _st->banks;
    char b[640]; // (every field but the error: well under 640)
    std::snprintf(b, sizeof b,
                  "{\"ev\":\"status\",\"t\":%.1f,\"state\":\"%s\",\"banks\":%llu,\"msps\":%.2f,\"restarts\":%llu,"
                  "\"drops\":%llu,\"stale\":%llu,\"gaps\":%llu,\"gap_banks\":%llu,\"seq_bad\":%llu,\"gens\":%llu,\"stalls\":%llu,\"stamp_err_max_us\":%.1f,"
                  "\"fs\":%.0f,\"centre\":%.0f,\"width\":%d,\"gapped\":%d,\"gave_up\":\"%s\",\"error\":\"",
                  std::chrono::duration<double>(now - _t0).count(), rx_state_name(r.state),
                  static_cast<unsigned long long>(banks), (banks - _last_banks) * Stream8822b::kBankSamples / dt / 1e6,
                  static_cast<unsigned long long>(r.restarts), static_cast<unsigned long long>(r.drops), static_cast<unsigned long long>(r.stale),
                  static_cast<unsigned long long>(_st->gaps.load()), static_cast<unsigned long long>(_st->gap_banks.load()),
                  static_cast<unsigned long long>(_st->seq_bad.load()), static_cast<unsigned long long>(_st->gens.load()),
                  static_cast<unsigned long long>(_st->stalls.load()),
                  _st->stamp_err_max * 1e6, r.fs, r.centre_hz, r.width, r.gapped ? 1 : 0, rx_gave_up_name(r.gave_up));
    _last_banks = banks;
    to_page(b + esc(r.error) + "\"}"); // (the error after the buffer: it has no length limit)
  }

  std::mutex _m;
  std::condition_variable _cv;
  std::deque<std::string> _q;
  std::unique_ptr<Receiver> _rx;
  std::unique_ptr<Stats> _st;
  // sink state (stream thread)
  uint32_t _gen = 0;
  double _prev_t = 0;
  uint64_t _prev_seq = 0;
  std::atomic<double> _fs{0}, _centre{0};
  std::atomic<int> _stall_ms{0}, _stall_every_ms{0};
  std::chrono::steady_clock::time_point _last_stall{};
  std::mutex _spec_m;
  std::vector<float> _spec = std::vector<float>(kN, 0);
  int _spec_n = 0;
  // reporter (command thread)
  std::chrono::steady_clock::time_point _t0, _last;
  uint64_t _last_banks = 0;
  std::thread _t; // last: starts once the rest is built
};

App *g_app = nullptr;

} // namespace

extern "C" {
EMSCRIPTEN_KEEPALIVE void wsdr_init() {
  if (!g_app)
    g_app = new App();
}
EMSCRIPTEN_KEEPALIVE void wsdr_cmd(const char *line) {
  if (g_app)
    g_app->cmd(line);
}
}
