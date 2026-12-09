// LD_PRELOAD logger of USB control transfers: CTLOG=file LD_PRELOAD=./ctlog.so <tool> ...
// One line per transfer: S = libusb_control_transfer (sync), A = a control libusb_submit_transfer (async).
// v = the data (up to 4 bytes, little endian; for a sync read, what was read); h = FNV-1a of the whole payload.
// gcc -O2 -shared -fPIC -o ctlog.so ctlog.c -ldl
#define _GNU_SOURCE
#include <dlfcn.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <libusb-1.0/libusb.h>
static FILE *f;
__attribute__((constructor)) static void ctlog_open(void) {
  const char *p = getenv("CTLOG");
  f = fopen(p ? p : "/dev/null", "w");
  if (f) setvbuf(f, NULL, _IOLBF, 0);
}
static void lg(char k, uint8_t rt, uint8_t rq, uint16_t v, uint16_t i, const unsigned char *d, uint16_t n, int rc) {
  if (!f) return;
  const int data = d && !((rt & 0x80) && k == 'A'); // an async read's data isn't there yet
  uint32_t val = 0, h = 2166136261u;
  if (data) {
    memcpy(&val, d, n < 4 ? n : 4);
    for (uint16_t j = 0; j < n; j++) h = (h ^ d[j]) * 16777619u;
  }
  fprintf(f, "%c %s rq%u a=%04x i=%u n=%u v=%08x h=%08x rc=%d\n", k, (rt & 0x80) ? "R" : "W", rq, v, i, n, val,
          data ? h : 0, rc);
}
int libusb_control_transfer(libusb_device_handle *hd, uint8_t rt, uint8_t rq, uint16_t v, uint16_t i, unsigned char *d,
                            uint16_t n, unsigned int to) {
  static int (*real)(libusb_device_handle *, uint8_t, uint8_t, uint16_t, uint16_t, unsigned char *, uint16_t,
                     unsigned int);
  if (!real) real = dlsym(RTLD_NEXT, "libusb_control_transfer");
  int rc = real(hd, rt, rq, v, i, d, n, to);
  lg('S', rt, rq, v, i, d, n, rc);
  return rc;
}
int libusb_submit_transfer(struct libusb_transfer *t) {
  static int (*real)(struct libusb_transfer *);
  if (!real) real = dlsym(RTLD_NEXT, "libusb_submit_transfer");
  if (t->type == LIBUSB_TRANSFER_TYPE_CONTROL) {
    struct libusb_control_setup *s = (void *)t->buffer;
    lg('A', s->bmRequestType, s->bRequest, libusb_le16_to_cpu(s->wValue), libusb_le16_to_cpu(s->wIndex),
       t->buffer + LIBUSB_CONTROL_SETUP_SIZE, libusb_le16_to_cpu(s->wLength), 0);
  }
  return real(t);
}
