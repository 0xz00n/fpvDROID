cmake_minimum_required(VERSION 3.22)
if(NOT CMAKE_BUILD_TYPE)  # (ahead of project(), as in dsp/CMakeLists.txt)
  set(CMAKE_BUILD_TYPE Release CACHE STRING "Debug, Release, RelWithDebInfo or MinSizeRel" FORCE)
endif()
project(fpvdroid C CXX)
set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(FPVDROID_ROOT ${CMAKE_CURRENT_SOURCE_DIR}/..)
option(FPVDROID_RADIO "Build the radio (wifi-sdr + devourer + libusb)" ON)

add_subdirectory(dsp)  # the decoders: no hardware. (On Windows it says which compilers will do.)

# ---- the picture on screen: an OpenGL ES 3 renderer (the app's Surface; off screen in kp_render) ----
if(ANDROID)
  # ... and what the app's screen (render/screen.h) has besides: the display's timing, front-buffer drawing
  add_library(fpvdroid_render STATIC render/video_renderer.cpp render/no_signal.cpp render/latency.cpp
              render/display_timing.cpp render/front_buffer.cpp)
  target_link_libraries(fpvdroid_render PUBLIC fpvdroid_dsp GLESv3 EGL)
else()
  find_package(PkgConfig QUIET)
  if(PkgConfig_FOUND)
    pkg_check_modules(KP_GLES IMPORTED_TARGET QUIET egl glesv2)  # e.g. Mesa: libegl-dev libgles-dev
  endif()
  if(KP_GLES_FOUND)
    add_library(fpvdroid_render STATIC render/video_renderer.cpp render/no_signal.cpp render/latency.cpp)
    target_link_libraries(fpvdroid_render PUBLIC fpvdroid_dsp PkgConfig::KP_GLES)
  endif()
endif()
if(TARGET fpvdroid_render)
  target_include_directories(fpvdroid_render PUBLIC render)
  target_compile_options(fpvdroid_render PRIVATE -O2 -Wall -Wextra)
endif()

# ---- radio ----
if(FPVDROID_RADIO)
  if(ANDROID OR (WIN32 AND NOT MINGW))
    include(cmake/libusb.cmake)  # libusb from source, which devourer then links
  endif()
  # wifi-sdr assembles the on-chip streamer with mipsel binutils (shell.nix: FPVDROID_MIPS_PREFIX)
  if(DEFINED ENV{FPVDROID_MIPS_PREFIX})
    set(MIPS_AS "$ENV{FPVDROID_MIPS_PREFIX}as" CACHE FILEPATH "")
    set(MIPS_LD "$ENV{FPVDROID_MIPS_PREFIX}ld" CACHE FILEPATH "")
    set(MIPS_OBJCOPY "$ENV{FPVDROID_MIPS_PREFIX}objcopy" CACHE FILEPATH "")
  endif()
  include(cmake/patches.cmake)  # Play RX's wifi-sdr + devourer patches (patches/), applied once
  include(cmake/firmware.cmake)
  if(CMAKE_HOST_WIN32 AND NOT WSDR_FW_PREBUILT)  # ... or takes it as kept here: Windows has no mipsel binutils
    set(WSDR_FW_PREBUILT ${KP_FIRMWARE_KEPT})
    kp_firmware_is_current()
  endif()
  add_subdirectory(${FPVDROID_ROOT}/third_party/wifi-sdr wifi-sdr EXCLUDE_FROM_ALL)
  if(WIN32)
    target_compile_definitions(devourer PUBLIC NOMINMAX)  # libusb.h includes windows.h
  endif()
  if(WIN32 OR APPLE)  # wifi-sdr's own recordings, in Linux's calls: the radio has its own (radio/recording.cpp)
    set_source_files_properties(${FPVDROID_ROOT}/third_party/wifi-sdr/src/recording.cpp TARGET_DIRECTORY wsdrcore
                                PROPERTIES HEADER_FILE_ONLY ON)
  endif()
  include(radio/sources.cmake)
  add_library(fpvdroid_radio STATIC ${FPVDROID_RADIO_SOURCES})
  target_include_directories(fpvdroid_radio PUBLIC radio)
  target_link_libraries(fpvdroid_radio PUBLIC fpvdroid_dsp hdz_dsp wsdrcore)
  target_compile_options(fpvdroid_radio PRIVATE -O2 -Wall -Wextra)
endif()

# wifi-sdr's pk48 (header only: src/pk48.h), the IQ capture's packing (radio/capture_pack.h) and its reading back
# (tools/iq_file.h), with the radio or without it. Last on a target's path: wifi-sdr's src has a recording.h of its own.
add_library(wsdr_pk48 INTERFACE)
target_include_directories(wsdr_pk48 INTERFACE ${FPVDROID_ROOT}/third_party/wifi-sdr/src)

# ---- desktop tools ----
if(NOT ANDROID)
  find_package(Threads REQUIRED)
  add_executable(kp_replay tools/kp_replay.cpp)
  target_include_directories(kp_replay PRIVATE radio)  # capture_pack.h: the LA words (tools/iq_file.h)
  target_link_libraries(kp_replay PRIVATE fpvdroid_dsp wsdr_pk48)
  target_compile_options(kp_replay PRIVATE -O2 -Wall)
  # the HDZero decoder over a recording (kepyur's hdz_replay, with the VTX's modes and the app's OSD drawing)
  add_executable(hdz_replay tools/hdz_replay.cpp)
  target_include_directories(hdz_replay PRIVATE radio dsp)
  target_link_libraries(hdz_replay PRIVATE hdz_dsp wsdr_pk48)
  target_compile_options(hdz_replay PRIVATE -O2 -Wall)
  if(TARGET fpvdroid_render)
    add_executable(kp_render tools/kp_render.cpp)  # the app's renderer off screen (needs EGL + OpenGL ES 3)
    target_link_libraries(kp_render PRIVATE fpvdroid_render)
    target_compile_options(kp_render PRIVATE -O2 -Wall)
  endif()
  if(FPVDROID_RADIO)
    add_executable(kp_live tools/kp_live.cpp)
    target_link_libraries(kp_live PRIVATE fpvdroid_radio Threads::Threads)
    target_compile_options(kp_live PRIVATE -O2 -Wall)
    # kp_live with a simulated receiver that plays a recording back as a tunable adapter (KP_SIM_FILE):
    # the scan -> pick -> watch flow end to end without hardware. sim_receiver.o supplies every
    # wsdr::Receiver symbol, so the archive's receiver.o is never pulled in.
    add_executable(kp_sim tools/kp_live.cpp ${FPVDROID_RADIO_SOURCES} tools/sim_receiver.cpp)
    target_include_directories(kp_sim PRIVATE radio)
    target_link_libraries(kp_sim PRIVATE fpvdroid_dsp hdz_dsp wsdrcore Threads::Threads)
    target_compile_options(kp_sim PRIVATE -O2 -Wall)
  endif()
endif()

# ---- unit tests (desktop only): ctest --test-dir <build dir> -j <how many at once> ----
if(NOT ANDROID)
  enable_testing()
  include(tests/dsp.cmake)  # the decoders' tests, kp_gen, and kp_test()
  # the radio's rules that need no adapter: the sources themselves, so these build with FPVDROID_RADIO off too
  kp_test(radio WITH radio/fallback_policy.cpp radio/frame_gate.cpp radio/analog_gain.cpp radio/gain_control.cpp
          radio/recording.cpp radio/steps.cpp LINK Threads::Threads wsdr_pk48)
  # ... what the USB check counts of a stream
  kp_test(stream_test CASES WITH radio/stream_test.cpp radio/fallback_policy.cpp)
  # ... and the queues between its threads
  kp_test(queue LINK Threads::Threads)
  # ... one analog watch's decoder as the radio runs it: banks in, pictures out of its threads
  kp_test(analog_watch CASES WITH radio/analog_watch.cpp radio/frame_gate.cpp radio/thread_placement.cpp
          LINK Threads::Threads)
  # ... where the adapter's DC filter is undone on its banks
  kp_test(blind_spot_repair CASES WITH radio/blind_spot_repair.cpp)
  # the analog Auto gain's rule on level traces, through a model of the receiver's limiter
  kp_test(gain CASES WITH radio/analog_gain.cpp radio/gain_control.cpp)
  # the scan's rules: its plan and extra steps, what it lists, less a strong transmitter's copy, and what it watches
  # after
  kp_test(scan WITH radio/pilots.cpp radio/scan.cpp radio/steps.cpp LINK hdz_dsp)  # (hdz_dsp: Pilot::band, band.h)
  # where the radio's threads run: the cores a thread can be kept on, by name (radio/thread_placement.h), and the core that
  # serves the USB's interrupts (radio/usb_core.h)
  kp_test(placement WITH radio/thread_placement.cpp radio/usb_core.cpp LINK Threads::Threads)
  # the fallback from 40 to 20 MS/s on lost blocks, which lets one spell pass (radio/fallback_policy.h), on the losses of
  # the phones' own watches
  kp_test(fallback WITH radio/fallback_policy.cpp LINK Threads::Threads)
  if(FPVDROID_RADIO)
    # one HDZero watch's decoder as the radio runs it (radio/hdz_watch.h): the adapter's banks in, pictures out of its
    # threads. With the radio: it reads the adapter's words (wifi-sdr)
    kp_test(hdz_watch WITH radio/hdz_watch.cpp radio/thread_placement.cpp LINK hdz_dsp wsdrcore Threads::Threads)
    # One entry, its watches one after another (each has the radio's threads, at the adapter's pace), and so the
    # longest by half: about 30 s. ctest -j begins with it, in a build folder where it has not timed the tests yet too
    # (there it begins them in this file's order, and all of them would wait on this one for 10 s more)
    set_tests_properties(hdz_watch PROPERTIES COST 30)
    # the Radio taking up its modes, and its stream test, with a receiver of the test's own (its object supplies every
    # wsdr::Receiver symbol, as kp_sim's does)
    kp_test(radio_modes CASES LINK fpvdroid_radio Threads::Threads)
    # the framing of the adapter's stream (wifi-sdr's BankAssembler, stream88xx.h), fed the transfers a phone's
    # stream was made of: what costs a bank, what still ends the run, and that no wrong bank comes out; and when the
    # banks were sampled (radio/bank_clock.h)
    kp_test(stream LINK wsdrcore)
    # every adapter of the app's USB filter (res/xml/device_filter.xml) is one wifi-sdr's open takes (kUsbAliases)
    kp_test(adapter_ids LINK wsdrcore)
    target_compile_definitions(kp_adapter_ids_tests PRIVATE
                               FPVDROID_DEVICE_FILTER="${FPVDROID_ROOT}/android/app/src/main/res/xml/device_filter.xml")
    if(NOT WSDR_FW_PREBUILT)  # the adapter's programs kept for Windows (patches/firmware) are those assembled here
      add_test(NAME firmware COMMAND ${CMAKE_COMMAND} -DBUILT=${CMAKE_CURRENT_BINARY_DIR}/wifi-sdr/fw
                                     -P ${CMAKE_CURRENT_SOURCE_DIR}/cmake/firmware.cmake)
    endif()
  endif()
  # the screen's rules that need no GL: the rows it takes of the picture (render/handover.h), and the picture's delay
  # (render/latency.h)
  kp_test(screen WITH render/latency.cpp LINK Threads::Threads)
  target_include_directories(kp_screen_tests PRIVATE render)
  if(KP_GLES_FOUND)  # ... and what is drawn on a GPU: the screen's picture, the DVR's
    foreach(t video_renderer dvr_share dvr_resample)
      kp_test(${t} LINK fpvdroid_render)
      set_tests_properties(${t} PROPERTIES ENVIRONMENT "EGL_PLATFORM=surfaceless" SKIP_RETURN_CODE 77)
    endforeach()
    # ... and front-buffer drawing on the ways EGL drivers take its swaps, and the app's screen where they fail, with an
    # EGL and a window of the test's own (ANDROID: EGL's header then has windows as they are there)
    kp_test(front_buffer CASES WITH render/front_buffer.cpp render/display_timing.cpp render/latency.cpp
            LINK Threads::Threads)
    target_include_directories(kp_front_buffer_tests PRIVATE render tests)
    target_compile_definitions(kp_front_buffer_tests PRIVATE ANDROID)
  endif()
endif()

# ---- Android JNI ----
if(ANDROID)
  add_library(fpvdroid SHARED jni/fpvdroid_jni.cpp jni/dvr.cpp)
  target_link_libraries(fpvdroid PRIVATE fpvdroid_radio fpvdroid_render android log)
  target_compile_options(fpvdroid PRIVATE -O2 -Wall)
endif()
