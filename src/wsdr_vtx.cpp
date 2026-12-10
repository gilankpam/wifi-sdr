// SPDX-License-Identifier: GPL-2.0-only
// wsdr_vtx: an RTL8812BU as an experimental analog FM video transmitter (NTSC colour), a test source for the
// receive side. Transmitting needs a licence in many places.
//
//   wsdr_vtx --channel 161 --testcard
//   ffmpeg -re -i clip.mp4 -vf "crop=ih*4/3:ih,scale=258:230" -pix_fmt rgb24 -f rawvideo - |
//     wsdr_vtx --channel 161 --raw -
//
// --raw reads RGB24 frames of 258 x 230 (the whole active line by 230 lines): one frame is a still, more are a
// moving picture shown as they arrive (at most 60/s; ffmpeg -re paces a file to its own rate). The last frame
// stays up until --seconds. See src/vtx.h and tx_research/fmvideo/README.md.
#include <poll.h>
#include <unistd.h>

#include <chrono>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <fcntl.h>
#include <string>
#include <thread>
#include <vector>

#include "logger.h"
#include "ntsc_compose.h"
#include "session.h"
#include "vtx.h"

using namespace wsdr;
using Clock = std::chrono::steady_clock;

namespace {

volatile std::sig_atomic_t g_stop = 0;
void on_signal(int) { g_stop = 1; }

int usage() {
  std::fprintf(stderr,
               "usage: wsdr_vtx --channel N (--testcard | --raw FILE|-) [--bus B --port P] [--gain 20]\n"
               "                [--seconds 10] [--centre I,Q] [--invert] [--mid-grey]\n"
               "  --raw: RGB24 frames of 258 x 230, e.g. from\n"
               "    ffmpeg -re -i clip.mp4 -vf \"fps=30,crop=ih*4/3:ih,scale=258:230\" -pix_fmt rgb24 -f rawvideo -\n"
               "    (goggles: at most 30 frames/s; each frame copy holds the output at the sync tip)\n"
               "  --centre: the card's IDAC null in codes (default: the LOK value read at start)\n"
               "  --invert: negative FM polarity (white below the carrier)\n"
               "  --mid-grey: mid-grey on the carrier instead of the sync tip: a cleaner picture in wsdr-studio, but\n"
               "    analog goggles do not lock\n"
               "Experimental analog FM video TX (NTSC colour) from an RTL8812BU. Transmitting needs a licence in\n"
               "many places.\n");
  return 2;
}

// Read one frame; false at the end of the input, or when stopped or past the deadline.
bool read_frame(int fd, uint8_t *buf, size_t n, Clock::time_point end) {
  size_t got = 0;
  while (got < n) {
    if (g_stop || Clock::now() >= end)
      return false;
    pollfd p{fd, POLLIN, 0};
    if (::poll(&p, 1, 50) <= 0)
      continue;
    const ssize_t r = ::read(fd, buf + got, n - got);
    if (r <= 0)
      return false;
    got += static_cast<size_t>(r);
  }
  return true;
}

} // namespace

int main(int argc, char **argv) {
  OpenOpts open;
  open.pid = kPid8812bu; // OEM ids (TP-Link T3U etc.) match through the alias table
  open.channel = -1;
  open.thermal_track = false; // its RF writes would land between the CPU's IDAC writes
  VtxOpts vo;
  std::string raw;
  NtscOpts no;
  bool testcard = false;
  double seconds = 10;
  for (int i = 1; i < argc; i++) {
    const std::string k = argv[i];
    if (k == "--testcard" || k == "--invert" || k == "--mid-grey") {
      (k == "--testcard" ? testcard : k == "--invert" ? no.invert : no.mid_grey) = true;
      continue;
    }
    if (i + 1 >= argc)
      return usage();
    const char *v = argv[++i];
    if (k == "--bus") open.bus = std::atoi(v);
    else if (k == "--port") open.port = v;
    else if (k == "--channel") open.channel = std::atoi(v);
    else if (k == "--gain") vo.gain = std::atoi(v);
    else if (k == "--seconds") seconds = std::atof(v);
    else if (k == "--raw") raw = v;
    else if (k == "--centre") {
      if (std::sscanf(v, "%lf,%lf", &vo.centre_i, &vo.centre_q) != 2)
        return usage();
    } else return usage();
  }
  if (open.channel < 0 || testcard == !raw.empty() || seconds <= 0)
    return usage();

  NtscComposer comp(no);
  const size_t fbytes = static_cast<size_t>(NtscComposer::kWidth) * NtscComposer::kLines * 3;
  int fd = -1;
  if (!raw.empty()) {
    fd = raw == "-" ? STDIN_FILENO : ::open(raw.c_str(), O_RDONLY);
    if (fd < 0) {
      std::fprintf(stderr, "cannot open %s\n", raw.c_str());
      return 1;
    }
  }
  std::signal(SIGINT, on_signal);
  std::signal(SIGTERM, on_signal);
  std::vector<uint8_t> rgb = testcard ? comp.test_card() : std::vector<uint8_t>(fbytes);
  if (fd >= 0 && !read_frame(fd, rgb.data(), fbytes, Clock::time_point::max())) {
    std::fprintf(stderr, "--raw: no complete %dx%d RGB24 frame\n", NtscComposer::kWidth, NtscComposer::kLines);
    return 1;
  }

  auto logger = std::make_shared<Logger>();
  Session s(logger);
  try {
    s.open(open);
  } catch (const std::exception &e) {
    std::fprintf(stderr, "open failed: %s\n", e.what());
    return 3;
  }
  int rc = 0;
  try {
    VideoTx tx(s, vo);
    tx.start(comp.field(rgb.data()));
    std::printf("{\"ev\":\"armed\",\"channel\":%d,\"gain\":%d,\"radius\":%d,\"source\":\"%s\"}\n", open.channel,
                vo.gain, tx.radius(), testcard ? "testcard" : raw.c_str());
    std::fflush(stdout);
    const auto t0 = Clock::now();
    const auto end = t0 + std::chrono::duration_cast<Clock::duration>(std::chrono::duration<double>(seconds));
    uint32_t frames = 0;
    while (!g_stop && Clock::now() < end) {
      if (fd >= 0 && read_frame(fd, rgb.data(), fbytes, end)) {
        tx.frame(comp.frame(rgb.data()).data()); // waits for the previous copy
        frames++;
        continue;
      }
      if (fd >= 0) { // end of input (or stopping): the last frame stays up
        if (fd != STDIN_FILENO)
          ::close(fd);
        fd = -1;
      }
      std::this_thread::sleep_for(std::chrono::milliseconds(20));
    }
    const auto st = tx.stop();
    std::printf("{\"ev\":\"done\",\"seconds\":%.2f,\"frames\":%u,\"fields\":%u,\"copies\":%u,\"copy_us\":%u,"
                "\"field_hz\":%.3f}\n",
                std::chrono::duration<double>(Clock::now() - t0).count(), frames, st.fields, st.copies,
                st.copy_us, st.field_hz);
  } catch (const std::exception &e) {
    std::fprintf(stderr, "wsdr_vtx: %s\n", e.what());
    rc = 1;
  }
  return rc;
}
