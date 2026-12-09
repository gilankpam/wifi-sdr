# wifi-sdr in the browser

`wsdr::Receiver` built as WebAssembly. The adapter is reached over WebUSB, so a page in Chrome or Edge can stream
IQ from an 8812BU with nothing installed. `site/` is a test page: open an adapter, stream, and see the status and a
spectrum. It also shows how a web app embeds the receiver.

After [kepyur](https://github.com/gilankpam/kepyur)'s web build (GPL-2.0). The reader's JavaScript half, the libusb
build, the transfer abort and the dev server come from there.

## Build and run

```sh
# once: emsdk 4.0.12 (libusb 1.0.29's WebUSB backend does not build with Emscripten 7.0's libc++)
git clone https://github.com/emscripten-core/emsdk && emsdk/emsdk install 4.0.12 && emsdk/emsdk activate 4.0.12
git submodule update --init external/libusb
source emsdk/emsdk_env.sh
web/build.sh                 # -> build-web/site; -DWSDR_JS_BULKIN=OFF: libusb's own reader, for comparison
node web/serve.mjs           # http://localhost:8080/ (port and directory: node web/serve.mjs 8093 build-web/site)
```

Things the browser needs:

- **Cross-origin isolation.** The module runs threads on shared memory, so the page must be cross-origin isolated (COOP/COEP headers). `serve.mjs` sets them; any other host must as well.
- **A secure context.** WebUSB needs https or localhost.
- **No kernel driver on the adapter.** On Linux, unbind it from rtw88 / 88x2bu first (`tools/` has the rtw88 guard). The user also needs access to the device node (the udev rule).
- **A user gesture to pick the device.** "Connect adapter…" opens Chrome's chooser. After that, the origin keeps the grant.

## How it works

- **`wsdr_web.cpp`:** the module's entry.
  - The page sends text commands to `wsdr_cmd()`: `open RATE_SEL FREQ_HZ [DEPTH]`, `set`, `stall`, `close`.
  - It answers with JSON events through `Module.onEvent`.
  - Every Receiver call runs on a command thread of its own. The module's main thread, a worker (`site/worker.js`), must never block: it serves libusb's proxied WebUSB calls.
- **The stream's bulk-IN reads** don't go through libusb (`src/bulkin_js.h`, `site/wsdr_bulkin.js`).
  - JavaScript keeps `depth` `transferIn()` calls in flight. Each one completes into its own slot of a ring in the wasm heap and is flagged with an atomic, which the stream thread waits on.
  - A slot is reused only after the stream has released it, so a page that pauses holds the reads back instead of having its unread data overwritten.
  - `start()` returns once JavaScript has posted the first reads, as the native reader's does, so the drain and the chip's start that follow have a queue.
  - Stopping releases and claims the interface, because WebUSB can't cancel a transfer.
  - **One adapter per page.** The reader reads from the one opened adapter: WebUSB can't tell it which libusb handle the stream is on, and every 8812BU has the same serial.
- **Control transfers and the bring-up** use libusb's Emscripten backend (`external/libusb`, v1.0.29), with JSPI so that blocking libusb calls wait on WebUSB promises.

## Measured (Chrome for Testing 158 / Playwright, Linux, 8812BU; `evidence/web/`, `evidence/web/review*/`)

**USB 3, 60 s at 40 MS/s and 20 s at 20, 10, 5 and 2.5 MS/s:** 0 restarts at every rate, and at most 0.14 % of banks dropped (0 at 20 MS/s and below). By reader and depth:

| | 40 MS/s | 20 MS/s |
|---|---|---|
| JS reader, depth 512 (the default here) | 0.003–0.14 %, median 0.04 % (24 runs of 20–60 s) | 0 |
| JS reader, depth 256 (the native default) | 2.0–2.7 % | 0.02–0.03 % |
| libusb's reader, 256 or 512 | 5.9–6.0 % | 0.30–0.45 % |

- **Every reader runs without restarts** since #42 dropped late banks instead of restarting. kepyur measured libusb's reader at 90.8 % of banks with 11 restarts in 20 s, before that change.
- **Depth 1024 hits the kernel's usbfs budget.** 1024 × 16 KiB is the whole 16 MiB, so Chrome refuses the last reads. Before the reader kept what it got (as the native one does), that restarted the stream 224 times in 20 s. Now it runs with what was posted (1,005 reads here), with 0 drops. The web build uses 512 at every rate on the 8812BU, which is 8 MiB.
- **A page that pauses** (`stall MS EVERY_MS`) costs nothing up to ~50 ms at 40 MS/s, because the ring holds it. 100 ms pauses dropped ~290 banks each, with no restart and no seq error. 200 ms pauses restarted the stream, as they do natively past ~50 ms.
- **Live rate changes** (40→20, 20→5 MS/s): a new run without a restart.
- **USB 2:** the link probe picks the same fastest continuous rate as the native build (2.5 MS/s on this host's port). 2.5 MS/s ran continuously and 20 MS/s gapped, both with 0 drops.
- **Not tested:** the 8812CU / 8812EU (no adapter on the bench), macOS and Windows.
