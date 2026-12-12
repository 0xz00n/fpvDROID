# fpvDROID web: native/dsp + native/radio + wifi-sdr (+ devourer) as WebAssembly, the adapter reached over
# WebUSB through libusb's Emscripten backend (web/libusb). Configure with emcmake: scripts/build-web.sh.
cmake_minimum_required(VERSION 3.21)
project(fpvdroid_web C CXX)
if(NOT EMSCRIPTEN)
  message(FATAL_ERROR "configure with emcmake (scripts/build-web.sh)")
endif()
set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
# JSPI (blocking libusb calls wait on WebUSB promises) needs wasm exceptions; -pthread: libusb's event loop and
# the radio's threads use shared memory, so the page must be cross-origin isolated (COOP/COEP).
set(KP_EXC -fwasm-exceptions -pthread)
add_compile_options(${KP_EXC} -msimd128)
set(ROOT ${CMAKE_CURRENT_SOURCE_DIR}/..)

set(FPVDROID_ROOT ${ROOT})
include(${ROOT}/native/cmake/patches.cmake)  # the same wifi-sdr + devourer patches as the app (patches/)
add_subdirectory(${ROOT}/third_party/wifi-sdr wifi-sdr EXCLUDE_FROM_ALL)
# the stream's bulk-IN reads queued from JavaScript (wifi-sdr bulkin_js.h; worker.js wsdrBulkStart/Stop): libusb's
# proxied transfers missed the chip's deadline at 20 MS/s (90.8 % of banks, 11 restarts in 20 s; this: 100 %, 0)
target_compile_definitions(wsdrcore PRIVATE WSDR_JS_BULKIN)

add_library(fpvdroid_dsp STATIC ${ROOT}/native/dsp/video.cpp ${ROOT}/native/dsp/acquire.cpp
            ${ROOT}/native/dsp/burst_lock.cpp ${ROOT}/native/dsp/channel_filter.cpp ${ROOT}/native/dsp/dc_restore.cpp
            ${ROOT}/native/dsp/deinterlace.cpp ${ROOT}/native/dsp/filter_colour.cpp
            ${ROOT}/native/dsp/demod.cpp ${ROOT}/native/dsp/field_rhythm.cpp ${ROOT}/native/dsp/fold.cpp
            ${ROOT}/native/dsp/line_draw.cpp ${ROOT}/native/dsp/line_hold.cpp ${ROOT}/native/dsp/line_separator.cpp
            ${ROOT}/native/dsp/picture_filters.cpp ${ROOT}/native/dsp/spectrum.cpp
            ${ROOT}/native/dsp/step_grid.cpp ${ROOT}/native/dsp/digital.cpp ${ROOT}/native/dsp/wifi.cpp
            ${ROOT}/native/dsp/sync_levels.cpp ${ROOT}/native/dsp/vert_sync.cpp ${ROOT}/native/dsp/log.cpp)
target_include_directories(fpvdroid_dsp PUBLIC ${ROOT}/native/dsp)
target_compile_options(fpvdroid_dsp PRIVATE -O3 -ffast-math)
# HDZero's decoder (native/dsp/hdz): built in, as the radio has it, though the page never asks for an HDZero watch
# (it needs 40 MS/s, which WebUSB cannot carry)
add_library(hdz_dsp STATIC ${ROOT}/native/dsp/hdz/tables.cpp ${ROOT}/native/dsp/hdz/blocks.cpp
            ${ROOT}/native/dsp/hdz/resample.cpp ${ROOT}/native/dsp/hdz/fft.cpp ${ROOT}/native/dsp/hdz/frontend.cpp
            ${ROOT}/native/dsp/hdz/channel.cpp ${ROOT}/native/dsp/hdz/datalink.cpp ${ROOT}/native/dsp/hdz/hdz.cpp
            ${ROOT}/native/dsp/hdz/select.cpp ${ROOT}/native/dsp/hdz/prefix.cpp ${ROOT}/native/dsp/hdz/doubt.cpp)
target_include_directories(hdz_dsp PUBLIC ${ROOT}/native/dsp/hdz)
target_compile_options(hdz_dsp PRIVATE -O3 -ffast-math)

set(LIBUSB_PREFIX "" CACHE PATH "where web/libusb installed libusb-1.0.a")
# usb_abort.cpp: WebUSB cannot cancel a transfer; a stopped stream's reads are aborted instead (--wrap)
add_executable(fpvdroid fpvdroid_web.cpp usb_abort.cpp ${ROOT}/native/radio/radio.cpp
  ${ROOT}/native/radio/radio_hdz.cpp ${ROOT}/native/radio/radio_status.cpp
  ${ROOT}/native/radio/blind_spot_repair.cpp ${ROOT}/native/radio/combine.cpp
  ${ROOT}/native/radio/fallback_policy.cpp
  ${ROOT}/native/radio/frame_gate.cpp ${ROOT}/native/radio/gain_control.cpp ${ROOT}/native/radio/pilots.cpp
  ${ROOT}/native/radio/recording.cpp ${ROOT}/native/radio/scan.cpp
  ${ROOT}/native/radio/steps.cpp ${ROOT}/native/radio/sweep.cpp ${ROOT}/native/radio/thread_placement.cpp
  ${ROOT}/native/radio/hdz_scan.cpp ${ROOT}/native/radio/hdz_watch.cpp ${ROOT}/native/radio/osd_draw.cpp)
target_include_directories(fpvdroid PRIVATE ${ROOT}/native/radio)
target_compile_options(fpvdroid PRIVATE -O2 -Wall)
target_link_libraries(fpvdroid fpvdroid_dsp hdz_dsp wsdrcore)
target_link_directories(fpvdroid PRIVATE ${LIBUSB_PREFIX}/lib)
# A fixed heap (growth + pthreads slows every heap access), a thread pool (the radio starts ~6, and up to 6 more
# for as long as it watches HDZero), 1 MB stacks.
target_link_options(fpvdroid PRIVATE ${KP_EXC} -sJSPI -lembind -sENVIRONMENT=web,worker -sMODULARIZE -sEXPORT_ES6
  -sINITIAL_MEMORY=512MB -sSTACK_SIZE=1MB -sDEFAULT_PTHREAD_STACK_SIZE=1MB -sPTHREAD_POOL_SIZE=18
  -sEXPORT_NAME=createFpvDroid
  -Wl,--wrap=libusb_cancel_transfer -Wl,--wrap=libusb_submit_transfer
  -sEXPORTED_FUNCTIONS=_kp_init,_kp_cmd,_kp_frame_ack,_malloc,_free
  -sEXPORTED_RUNTIME_METHODS=stringToNewUTF8,HEAPU8,HEAP32)
set_target_properties(fpvdroid PROPERTIES SUFFIX ".js")
