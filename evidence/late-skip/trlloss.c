// LD_PRELOAD: every TRLLOSS_EVERY-th bulk-IN transfer of 192 bytes (an 8822B stream trailer) completes empty,
// as if the chip had lost the trailer. Counts to stderr at exit.
#define _GNU_SOURCE
#include <dlfcn.h>
#include <stdio.h>
#include <stdlib.h>
#include <pthread.h>
#include <libusb-1.0/libusb.h>
#define MAXT 4096
static struct { struct libusb_transfer *t; libusb_transfer_cb_fn cb; } map[MAXT];
static pthread_mutex_t mu = PTHREAD_MUTEX_INITIALIZER;
static unsigned every, trailers, lost;
__attribute__((constructor)) static void init(void) { const char *e = getenv("TRLLOSS_EVERY"); every = e ? (unsigned)atoi(e) : 0; }
__attribute__((destructor)) static void fini(void) { fprintf(stderr, "TRLLOSS trailers %u lost %u\n", trailers, lost); }
static void LIBUSB_CALL hook(struct libusb_transfer *t) {
  libusb_transfer_cb_fn cb = NULL;
  pthread_mutex_lock(&mu);
  for (int i = 0; i < MAXT; i++) if (map[i].t == t) { cb = map[i].cb; break; }
  pthread_mutex_unlock(&mu);
  if (t->status == LIBUSB_TRANSFER_COMPLETED && t->actual_length == 192) {
    trailers++;
    if (every && trailers % every == 0) { t->actual_length = 0; lost++; }
  }
  t->callback = cb;  // (restored: the owner may resubmit it, and our submit hook wraps it again)
  cb(t);
}
int libusb_submit_transfer(struct libusb_transfer *t) {
  static int (*real)(struct libusb_transfer *);
  if (!real) real = dlsym(RTLD_NEXT, "libusb_submit_transfer");
  if (t->type == LIBUSB_TRANSFER_TYPE_BULK && (t->endpoint & 0x80) && t->callback != hook) {
    pthread_mutex_lock(&mu);
    int k = -1;
    for (int i = 0; i < MAXT; i++) if (map[i].t == t) { k = i; break; }
    if (k < 0) for (int i = 0; i < MAXT; i++) if (!map[i].t) { k = i; break; }
    if (k >= 0) { map[k].t = t; map[k].cb = t->callback; t->callback = hook; }
    pthread_mutex_unlock(&mu);
  }
  return real(t);
}
