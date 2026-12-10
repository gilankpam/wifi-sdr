// Clear MCUFW_CTRL (0x80) [13:12] (CPU clock select) on the 8812BU at BUS PORT, no bring-up.
#include <libusb.h>
#include <cstdio>
#include <cstdlib>
#include <string>
#include "rtlreg.h"
int main(int argc, char **argv) {
  const int bus = atoi(argv[1]); const std::string port = argv[2];
  libusb_context *ctx; libusb_init(&ctx);
  libusb_device **l; ssize_t n = libusb_get_device_list(ctx, &l);
  for (ssize_t i = 0; i < n; i++) {
    libusb_device_descriptor d; libusb_get_device_descriptor(l[i], &d);
    uint8_t p[8]; int k = libusb_get_port_numbers(l[i], p, 8);
    std::string ps; for (int j = 0; j < k; j++) ps += (j ? "." : "") + std::to_string(p[j]);
    if (d.idVendor != 0x0bda || libusb_get_bus_number(l[i]) != bus || ps != port) continue;
    libusb_device_handle *h; if (libusb_open(l[i], &h)) { puts("open failed"); return 1; }
    libusb_set_auto_detach_kernel_driver(h, 1);
    if (libusb_claim_interface(h, 0)) { puts("claim failed"); return 1; }
    wsdr::Reg r(h, false);
    const uint16_t v = r.r16(0x0080);
    if (argc > 3) r.w16(0x0080, static_cast<uint16_t>(v & ~0x3000u));
    printf("0x80 was 0x%04x now 0x%04x\n", v, r.r16(0x0080));
    libusb_release_interface(h, 0); libusb_close(h); return 0;
  }
  puts("not found"); return 1;
}
