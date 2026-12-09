# SPDX-License-Identifier: GPL-2.0-only
# The web build: wsdrcore (+ devourer) as WebAssembly, the adapter reached over WebUSB through libusb's
# Emscripten backend (web/libusb), and wsdr_web.cpp, the page's entry (web/site). Configure with emcmake:
# web/build.sh does it all. After gilankpam/kepyur web/ (GPL-2.0).
cmake_minimum_required(VERSION 3.21)
project(wsdr_web C CXX)
if(NOT EMSCRIPTEN)
  message(FATAL_ERROR "configure with emcmake (web/build.sh)")
endif()
set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
# JSPI (blocking libusb calls wait on WebUSB promises) needs wasm exceptions; -pthread: libusb's event loop and
# the Receiver's threads use shared memory, so the page must be cross-origin isolated (COOP/COEP, web/serve.mjs).
set(WSDR_EXC -fwasm-exceptions -pthread)
add_compile_options(${WSDR_EXC} -msimd128)

add_subdirectory(${CMAKE_CURRENT_SOURCE_DIR}/.. wsdr EXCLUDE_FROM_ALL)
# The stream's bulk-IN reads queued from JavaScript (src/bulkin_js.h, site/wsdr_bulkin.js). OFF: libusb's own
# transfers, proxied through the main thread (kepyur measured 90.8 % of banks at 20 MS/s with them; for comparison).
option(WSDR_JS_BULKIN "bulk-IN reads queued from JavaScript" ON)
if(WSDR_JS_BULKIN)
  target_compile_definitions(wsdrcore PUBLIC WSDR_JS_BULKIN)
endif()

set(LIBUSB_PREFIX "" CACHE PATH "where web/libusb installed libusb-1.0.a")
# usb_abort.cpp: WebUSB cannot cancel a transfer; a cancelled libusb bulk-IN read is aborted instead (--wrap)
add_executable(wsdr_web wsdr_web.cpp usb_abort.cpp)
target_compile_options(wsdr_web PRIVATE -O2 -Wall)
target_link_libraries(wsdr_web wsdrcore)
target_link_directories(wsdr_web PRIVATE ${LIBUSB_PREFIX}/lib)
# A fixed heap (growth with pthreads slows every heap access), a pool for the Receiver's, libusb's and the
# command threads, 1 MB stacks.
target_link_options(wsdr_web PRIVATE ${WSDR_EXC} -sJSPI -lembind -sENVIRONMENT=web,worker -sMODULARIZE -sEXPORT_ES6
  -sINITIAL_MEMORY=256MB -sSTACK_SIZE=1MB -sDEFAULT_PTHREAD_STACK_SIZE=1MB -sPTHREAD_POOL_SIZE=12
  -sEXPORT_NAME=createWsdr
  -Wl,--wrap=libusb_cancel_transfer -Wl,--wrap=libusb_submit_transfer -Wl,--wrap=libusb_close
  -sEXPORTED_FUNCTIONS=_wsdr_init,_wsdr_cmd,_malloc,_free
  -sEXPORTED_RUNTIME_METHODS=stringToNewUTF8,UTF8ToString,HEAPU8,HEAP32)
set_target_properties(wsdr_web PROPERTIES SUFFIX ".js")
