#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-only
# The web build: libusb (Emscripten/WebUSB backend), then wsdr_web.{js,wasm}, into build-web/site with the page.
# Needs emsdk 4.0.12 activated (source emsdk_env.sh: libusb 1.0.29's WebUSB backend does not build with 7.0's
# libc++) and the MIPS binutils of the native build.
#   web/build.sh [-DWSDR_JS_BULKIN=OFF]      then: node web/serve.mjs   (http://localhost:8080/)
set -euo pipefail
ROOT=$(cd "$(dirname "$0")/.." && pwd)
OUT=${WSDR_WEB_OUT:-$ROOT/build-web}
export EM_CACHE=${EM_CACHE:-$OUT/emcache}
LIBUSB_SRC=${LIBUSB_SRC:-$ROOT/external/libusb}
[ -f "$LIBUSB_SRC/libusb/os/emscripten_webusb.cpp" ] || { echo "libusb source missing: git submodule update --init external/libusb" >&2; exit 1; }

emcmake cmake -S "$ROOT/web/libusb" -B "$OUT/libusb" -G Ninja -DCMAKE_BUILD_TYPE=Release \
  -DLIBUSB_SRC="$LIBUSB_SRC" -DWSDR_EXC_FLAGS="-fwasm-exceptions;-pthread" -DCMAKE_INSTALL_PREFIX="$OUT/prefix" >/dev/null
cmake --build "$OUT/libusb"
cmake --install "$OUT/libusb" >/dev/null

# devourer finds libusb with pkg-config (the toolchain sets PKG_CONFIG_LIBDIR to its sysroot; emcmake 4.0 does
# not pass EM_PKG_CONFIG_PATH on, so PKG_CONFIG_PATH too)
export PKG_CONFIG_PATH=$OUT/prefix/lib/pkgconfig EM_PKG_CONFIG_PATH=$OUT/prefix/lib/pkgconfig
emcmake cmake -S "$ROOT/web" -B "$OUT/wasm" -G Ninja \
  -DCMAKE_BUILD_TYPE=Release -DLIBUSB_PREFIX="$OUT/prefix" "$@" >/dev/null
cmake --build "$OUT/wasm" --target wsdr_web

mkdir -p "$OUT/site"
cp "$ROOT"/web/site/* "$OUT/wasm/wsdr_web.js" "$OUT/wasm/wsdr_web.wasm" "$OUT/site/"
ls -la "$OUT/site"
