// LD_PRELOAD: every PIPEFAIL_EVERY-th live-gain control transfer (1-byte access to the IGI table 0x88xx or to
// 0x0c50 / 0x0e50) fails with LIBUSB_ERROR_PIPE, without reaching the chip. Counts to stderr at exit.
#define _GNU_SOURCE
#include <dlfcn.h>
#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include <libusb-1.0/libusb.h>
static unsigned every, seen, failed, tab_only; static int code = LIBUSB_ERROR_PIPE;
__attribute__((constructor)) static void init(void) { const char *e = getenv("PIPEFAIL_EVERY"); every = e ? (unsigned)atoi(e) : 0; tab_only = getenv("PIPEFAIL_TAB") != NULL; if (getenv("PIPEFAIL_CODE")) code = atoi(getenv("PIPEFAIL_CODE")); }
__attribute__((destructor)) static void fini(void) { fprintf(stderr, "PIPEFAIL matching %u failed %u\n", seen, failed); }
int libusb_control_transfer(libusb_device_handle *h, uint8_t rt, uint8_t rq, uint16_t v, uint16_t i, unsigned char *d, uint16_t n, unsigned int to) {
  static int (*real)(libusb_device_handle *, uint8_t, uint8_t, uint16_t, uint16_t, unsigned char *, uint16_t, unsigned int);
  if (!real) real = dlsym(RTLD_NEXT, "libusb_control_transfer");
  if (every && n == 1 && rq == 5 && ((v & 0xff00) == 0x8800 || (!tab_only && (v == 0x0c50 || v == 0x0e50)))) {
    if (++seen % every == 0) { failed++; return code; }
  }
  return real(h, rt, rq, v, i, d, n, to);
}
