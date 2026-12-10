// Offline colour decode of a cs16 capture with kepyur. usage: kpcol FILE FS SHIFT OUT STDFORCE(0/1/2) COMB(0/1) [START_S] [DUR_S]
#include "video.h"
#include <cstdio>
#include <cstdlib>
#include <vector>
#include <string>
#include <cmath>
int main(int argc, char **argv) {
  if (argc < 7) return 2;
  const double fs = atof(argv[2]), shift = atof(argv[3]);
  const std::string out = argv[4];
  const double t0 = argc > 7 ? atof(argv[7]) : 0, dur = argc > 8 ? atof(argv[8]) : 1e9;
  FILE *f = fopen(argv[1], "rb");
  if (!f) return 1;
  int nframe = 0;
  kp::DecoderOpts o; o.colour = true; o.std_force = atoi(argv[5]); o.comb = atoi(argv[6]);
  kp::FrontEnd fe(fs, shift, [&](const kp::Frame &fr) {
    nframe++;
    if (nframe % 15 != 0) return;
    char name[512]; snprintf(name, sizeof name, "%s-%03d.ppm", out.c_str(), nframe);
    FILE *g = fopen(name, "wb");
    fprintf(g, "P6\n%d %d\n255\n", fr.width, fr.height);
    for (int i = 0; i < fr.width * fr.height; i++) fwrite(fr.data + 4 * i, 1, 3, g);
    fclose(g);
  }, o);
  fseek(f, static_cast<long>(t0 * fs) * 4, SEEK_SET);
  // optional channel filter (env KPLP_MHZ): windowed-sinc low-pass on IQ, centred on the carrier (SHIFT)
  const char *lpe = getenv("KPLP_MHZ");
  const double lpc = lpe ? atof(lpe) * 1e6 : 0;
  const int NT = 63;
  std::vector<kp::cf> taps(NT), hist(NT);
  if (lpc > 0) {
    double sum = 0;
    for (int k = 0; k < NT; k++) {
      const double m = k - (NT - 1) / 2.0, x = 2 * lpc / fs * m;
      const double h = (m == 0 ? 1.0 : std::sin(M_PI * x) / (M_PI * x)) * (0.54 - 0.46 * std::cos(2 * M_PI * k / (NT - 1)));
      sum += h;
      taps[k] = kp::cf(static_cast<float>(h * std::cos(2 * M_PI * -shift / fs * m)), static_cast<float>(h * std::sin(2 * M_PI * -shift / fs * m)));
    }
    for (auto &t : taps) t /= static_cast<float>(sum);
  }
  int hp = 0;
  std::vector<int16_t> raw(1 << 16);
  std::vector<kp::cf> x(1 << 15);
  double done = 0; size_t n;
  while (done < dur && (n = fread(raw.data(), 4, raw.size() / 2, f)) > 0) {
    for (size_t i = 0; i < n; i++) {
      kp::cf v(raw[2 * i], raw[2 * i + 1]);
      if (lpc > 0) {
        hist[hp] = v;
        kp::cf acc{};
        for (int k = 0; k < NT; k++) acc += taps[k] * hist[(hp - k + NT) % NT];
        hp = (hp + 1) % NT;
        v = acc;
      }
      x[i] = v;
    }
    fe.feed(x.data(), n);
    done += n / fs;
  }
  const kp::DecoderStats s = fe.stats();
  printf("{\"frames\":%d,\"fields\":%llu,\"lines\":%llu,\"locked\":%llu,\"lock_recent\":%.3f,\"line_us\":%.4f,"
         "\"tip_mhz\":%.3f,\"blank_mhz\":%.3f,\"std\":\"%s\",\"colour\":%d,\"burst_err\":%.3f}\n",
         nframe, (unsigned long long)s.fields, (unsigned long long)s.lines, (unsigned long long)s.lines_locked,
         s.lock_recent, s.line_us, s.tip, s.blank, s.std_name, (int)s.colour, s.burst_err);
}
