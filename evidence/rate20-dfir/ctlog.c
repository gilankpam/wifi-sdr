#define _GNU_SOURCE
#include <dlfcn.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <libusb-1.0/libusb.h>
static FILE *f;
static void lg(char k, uint8_t rt, uint8_t rq, uint16_t v, uint16_t i, const unsigned char *d, uint16_t n, int rc) {
  if (!f) { const char *p = getenv("CTLOG"); f = fopen(p ? p : "/dev/null", "w"); setvbuf(f, NULL, _IOLBF, 0); }
  uint32_t val = 0; if (d && n <= 4) memcpy(&val, d, n);
  fprintf(f, "%c %s rq%u a=%04x i=%u n=%u v=%08x rc=%d\n", k, (rt & 0x80) ? "R" : "W", rq, v, i, n, (rt & 0x80) && k=='A' ? 0 : val, rc);
}
int libusb_control_transfer(libusb_device_handle *h, uint8_t rt, uint8_t rq, uint16_t v, uint16_t i, unsigned char *d, uint16_t n, unsigned int to) {
  static int (*real)(libusb_device_handle *, uint8_t, uint8_t, uint16_t, uint16_t, unsigned char *, uint16_t, unsigned int);
  if (!real) real = dlsym(RTLD_NEXT, "libusb_control_transfer");
  int rc = real(h, rt, rq, v, i, d, n, to);
  lg('S', rt, rq, v, i, d, n, rc); return rc;
}
int libusb_submit_transfer(struct libusb_transfer *t) {
  static int (*real)(struct libusb_transfer *);
  if (!real) real = dlsym(RTLD_NEXT, "libusb_submit_transfer");
  if (t->type == LIBUSB_TRANSFER_TYPE_CONTROL) {
    struct libusb_control_setup *s = (void *)t->buffer;
    lg('A', s->bmRequestType, s->bRequest, libusb_le16_to_cpu(s->wValue), libusb_le16_to_cpu(s->wIndex),
       t->buffer + 8, libusb_le16_to_cpu(s->wLength), 0);
  }
  return real(t);
}
