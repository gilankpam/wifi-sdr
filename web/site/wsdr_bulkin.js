// SPDX-License-Identifier: GPL-2.0-only
// The JavaScript half of the web build's bulk-IN reader (src/bulkin_js.h has the contract): pass the two functions
// this returns to the module's factory (createWsdr({ ...wsdrBulkIn(() => mod, log), ... })). They run on the
// module's main thread, which never blocks. From kepyur's web/app/public/worker.js (gilankpam/kepyur, GPL-2.0);
// here a slot is reused only after the stream released it (back-pressure, as the native reader's
// resubmit-on-release), so a stream that pauses is never overwritten.
//
// One adapter per page: the reader reads from the one opened adapter (WebUSB gives it no way to tell which libusb
// handle the stream belongs to; the 8812BU's serial is the same on every unit).

// The adapters the reader looks for among the opened WebUSB devices (vendor, product).
export const ADAPTERS = [[0x0bda, 0xb812], [0x0bda, 0xc812], [0x0bda, 0xa81a], [0x2357, 0x0115], [0x2357, 0x012d],
  [0x2357, 0x0138]];
// As the native reader's kMinDepth: a run whose first reads hit the browser's (the kernel's usbfs) memory limit keeps
// what it posted, if that is this many or more.
const MIN_DEPTH = 64;

export function wsdrBulkIn(getModule, log = () => {}) {
  const bulk = { gen: 0, inflight: 0 };
  const sleep = (ms) => new Promise((r) => setTimeout(r, ms));
  // The opened adapter. libusb's WebUSB backend opens each device for a moment while it enumerates: wait a little
  // for exactly one to be open.
  const openedAdapter = async () => {
    for (let i = 0; ; i++) {
      const open = (await navigator.usb.getDevices()).filter((d) => d.opened && ADAPTERS.some(([v, p]) => d.vendorId === v && d.productId === p));
      if (open.length === 1 || i >= 25) {
        if (open.length > 1) log(`bulk-IN: ${open.length} adapters open; the reader takes one adapter per page`);
        return open.length === 1 ? open[0] : null;
      }
      await sleep(20);
    }
  };

  function wsdrBulkStart(ctl, done, len, status, buf, ring, depth, slotBytes) {
    const gen = ++bulk.gen;
    const M = getModule();
    const flag = (k) => (done >> 2) + k;
    const put = (k, bytes, st) => {
      const H32 = M.HEAP32;
      if (bytes) M.HEAPU8.set(bytes, buf + k * slotBytes);
      H32[(len >> 2) + k] = bytes ? bytes.length : 0;
      H32[(status >> 2) + k] = st;
      Atomics.store(H32, flag(k), 1);
      Atomics.notify(H32, flag(k));
    };
    (async () => {
      const dev = await openedAdapter();
      if (gen !== bulk.gen) return;
      if (!dev) return put(0, null, 1);
      // WebUSB completes the reads of an endpoint in the order they were posted: the n-th read to complete fills
      // slot n % ring (landed), whatever failed before it. One pump posts the reads; before each it waits until the
      // slot of the posted-and-not-failed count (live) is free, so every read lands in a slot the stream released.
      let landed = 0, live = 0, want = depth, pumping = false, stopped = false, capped = false;
      const fail = (why) => {
        log(`bulk-IN: ${why}`);
        stopped = true;
        put(landed % ring, null, 1);
      };
      const pump = async () => {
        if (pumping) return;
        pumping = true;
        try {
          while (want > 0 && !stopped && gen === bulk.gen) {
            const k = live % ring;
            while (Atomics.load(M.HEAP32, flag(k)) !== 0) { // release() notifies
              const w = Atomics.waitAsync(M.HEAP32, flag(k), 1, 200);
              if (w.async) await w.value;
              if (gen !== bulk.gen) return;
            }
            live++;
            want--;
            bulk.inflight++;
            dev.transferIn(4, slotBytes).then((r) => {
              bulk.inflight--;
              if (gen !== bulk.gen || stopped) return;
              if (r.status !== 'ok' || !r.data) {
                if (r.status === 'stall') dev.clearHalt('in', 4).catch(() => {});
                return fail(`transfer ${r.status}`);
              }
              put(landed++ % ring, new Uint8Array(r.data.buffer, r.data.byteOffset, r.data.byteLength), 0);
              want++;
              pump();
            }, (e) => {
              bulk.inflight--;
              if (gen !== bulk.gen || stopped) return;
              live--;
              // the run's first reads ran out of memory: keep the ring at what was posted (native: NO_MEM)
              if (landed === 0 && live >= MIN_DEPTH) {
                if (!capped) setTimeout(() => gen === bulk.gen && log(`bulk-IN: ${e}; running with ${bulk.inflight} reads in flight`), 500);
                capped = true;
                return;
              }
              fail(String(e));
            });
          }
        } finally {
          pumping = false;
        }
      };
      pump();
    })();
  }

  function wsdrBulkStop(ctl) {
    const gen = ++bulk.gen; // completions of the old run are ignored from here on: none writes to the heap
    const M = getModule();
    (async () => {
      const dev = await openedAdapter();
      // WebUSB cannot cancel a transfer: releasing the interface aborts every pending one. A read still pending
      // after that would take the next run's first packets: abort once more, and say so if that did not do it.
      for (let round = 0; round < 2 && dev && bulk.inflight > 0; round++) {
        try {
          await dev.releaseInterface(0);
          await dev.claimInterface(0);
        } catch (e) {
          log(`bulk-IN abort: ${e}`);
        }
        const t0 = performance.now();
        while (bulk.inflight > 0 && performance.now() - t0 < 400) await sleep(1);
      }
      if (bulk.inflight > 0) log(`bulk-IN abort: ${bulk.inflight} reads still pending`);
      if (gen !== bulk.gen) return;
      Atomics.store(M.HEAP32, ctl >> 2, 1);
      Atomics.notify(M.HEAP32, ctl >> 2);
    })();
  }

  return { wsdrBulkStart, wsdrBulkStop };
}
