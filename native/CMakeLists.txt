cmake_minimum_required(VERSION 3.22)
project(fpvdroid C CXX)
set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
if(NOT CMAKE_BUILD_TYPE)
  set(CMAKE_BUILD_TYPE Release)
endif()
set(FPVDROID_ROOT ${CMAKE_CURRENT_SOURCE_DIR}/..)
option(FPVDROID_RADIO "Build the radio (wifi-sdr + devourer + libusb)" ON)

# ---- DSP: no hardware, shared by the app and the desktop tools ----
add_library(fpvdroid_dsp STATIC dsp/video.cpp dsp/acquire.cpp dsp/burst_lock.cpp dsp/channel_filter.cpp
            dsp/dc_restore.cpp dsp/deinterlace.cpp dsp/demod.cpp dsp/field_rhythm.cpp dsp/filter_colour.cpp dsp/fold.cpp
            dsp/line_draw.cpp dsp/line_hold.cpp dsp/line_separator.cpp dsp/picture_filters.cpp dsp/spectrum.cpp
            dsp/step_grid.cpp dsp/digital.cpp dsp/wifi.cpp dsp/sync_levels.cpp dsp/vert_sync.cpp dsp/log.cpp)
target_include_directories(fpvdroid_dsp PUBLIC dsp)
target_compile_options(fpvdroid_dsp PRIVATE -O3 -ffast-math -Wall -Wextra)
if(ANDROID)
  target_link_libraries(fpvdroid_dsp PUBLIC log)
endif()
# HDZero: kepyur's decoder (dsp/hdz/README.md), unchanged. -ffast-math lets complex multiplies inline (no NaN-checking
# __mulsc3) and float sums vectorise
set(HDZ_DSP_SOURCES dsp/hdz/tables.cpp dsp/hdz/blocks.cpp dsp/hdz/resample.cpp dsp/hdz/fft.cpp dsp/hdz/frontend.cpp
    dsp/hdz/channel.cpp dsp/hdz/datalink.cpp dsp/hdz/hdz.cpp dsp/hdz/select.cpp dsp/hdz/prefix.cpp dsp/hdz/doubt.cpp)
add_library(hdz_dsp STATIC ${HDZ_DSP_SOURCES})
target_include_directories(hdz_dsp PUBLIC dsp/hdz)
target_compile_options(hdz_dsp PRIVATE -O3 -ffast-math -Wall -Wextra)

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
  if(ANDROID)
    include(cmake/libusb_android.cmake)  # libusb from source + a pkg-config file devourer can find
  endif()
  # wifi-sdr assembles the on-chip streamer with mipsel binutils (shell.nix: FPVDROID_MIPS_PREFIX)
  if(DEFINED ENV{FPVDROID_MIPS_PREFIX})
    set(MIPS_AS "$ENV{FPVDROID_MIPS_PREFIX}as" CACHE FILEPATH "")
    set(MIPS_LD "$ENV{FPVDROID_MIPS_PREFIX}ld" CACHE FILEPATH "")
    set(MIPS_OBJCOPY "$ENV{FPVDROID_MIPS_PREFIX}objcopy" CACHE FILEPATH "")
  endif()
  include(cmake/patches.cmake)  # Play RX's wifi-sdr + devourer patches (patches/), applied once
  add_subdirectory(${FPVDROID_ROOT}/third_party/wifi-sdr wifi-sdr EXCLUDE_FROM_ALL)
  if(ANDROID)
    target_link_libraries(devourer PUBLIC usb-1.0-static)
  endif()
  # web/CMakeLists.txt lists the same sources
  set(FPVDROID_RADIO_SOURCES radio/radio.cpp radio/radio_hdz.cpp radio/radio_status.cpp radio/blind_spot_repair.cpp
      radio/combine.cpp
      radio/fallback_policy.cpp radio/frame_gate.cpp radio/gain_control.cpp radio/hdz_scan.cpp radio/hdz_watch.cpp
      radio/osd_draw.cpp radio/pilots.cpp radio/recording.cpp radio/scan.cpp radio/steps.cpp radio/sweep.cpp
      radio/thread_placement.cpp)
  add_library(fpvdroid_radio STATIC ${FPVDROID_RADIO_SOURCES})
  target_include_directories(fpvdroid_radio PUBLIC radio)
  target_link_libraries(fpvdroid_radio PUBLIC fpvdroid_dsp hdz_dsp wsdrcore)
  target_compile_options(fpvdroid_radio PRIVATE -O2 -Wall -Wextra)
endif()

# ---- desktop tools ----
if(NOT ANDROID)
  find_package(Threads REQUIRED)
  add_executable(kp_replay tools/kp_replay.cpp)
  target_link_libraries(kp_replay PRIVATE fpvdroid_dsp)
  target_compile_options(kp_replay PRIVATE -O2 -Wall)
  add_executable(kp_gen tools/kp_gen.cpp)  # a synthetic transmitter: recordings to test with, no hardware
  target_link_libraries(kp_gen PRIVATE fpvdroid_dsp hdz_dsp)  # the digital transmitter's FFT; HDZero's tables
  target_compile_options(kp_gen PRIVATE -O2 -Wall)
  # the HDZero decoder over a recording (kepyur's hdz_replay, with the VTX's modes and the app's OSD drawing)
  add_executable(hdz_replay tools/hdz_replay.cpp radio/osd_draw.cpp)
  target_include_directories(hdz_replay PRIVATE radio)
  target_link_libraries(hdz_replay PRIVATE hdz_dsp)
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
  # A test program whose cases have names (tests/cases.h) gets a ctest entry a case, NAME.CASE, the program run with
  # that case alone: ctest -j then runs its cases side by side. ctest asks the program for the names when it runs
  # (cmake/case_tests.cmake), as CMake's gtest_discover_tests does.
  set_property(DIRECTORY APPEND PROPERTY TEST_INCLUDE_FILES ${CMAKE_CURRENT_SOURCE_DIR}/cmake/case_tests.cmake)
  function(kp_case_tests name target)
    set(entries ${CMAKE_CURRENT_BINARY_DIR}/${name}_cases.cmake)
    file(GENERATE OUTPUT ${entries} CONTENT "kp_case_entries(${name} \"$<TARGET_FILE:${target}>\")\n")
    set_property(DIRECTORY APPEND PROPERTY TEST_INCLUDE_FILES ${entries})
  endfunction()
  # the radio's rules that need no adapter: the sources themselves, so this builds with FPVDROID_RADIO off too
  add_executable(kp_radio_tests tests/radio_tests.cpp radio/blind_spot_repair.cpp radio/combine.cpp
                 radio/fallback_policy.cpp radio/frame_gate.cpp radio/gain_control.cpp radio/recording.cpp
                 radio/steps.cpp)
  target_include_directories(kp_radio_tests PRIVATE radio tests)
  target_link_libraries(kp_radio_tests PRIVATE fpvdroid_dsp Threads::Threads)
  target_compile_options(kp_radio_tests PRIVATE -O2 -Wall -Wextra)
  add_test(NAME radio COMMAND kp_radio_tests)
  # the analog Auto gain's rule on level traces, through a model of the receiver's limiter
  add_executable(kp_gain_tests tests/gain_tests.cpp radio/gain_control.cpp)
  target_include_directories(kp_gain_tests PRIVATE radio)
  target_compile_options(kp_gain_tests PRIVATE -O2 -Wall -Wextra)
  kp_case_tests(gain kp_gain_tests)
  # the scan's rules: its plan and extra steps, what it lists, less a strong transmitter's copy, and what it watches
  # after
  add_executable(kp_scan_tests tests/scan_tests.cpp radio/pilots.cpp radio/scan.cpp radio/steps.cpp)
  target_include_directories(kp_scan_tests PRIVATE radio)
  target_link_libraries(kp_scan_tests PRIVATE fpvdroid_dsp hdz_dsp)  # (hdz_dsp: Pilot::band, band.h)
  target_compile_options(kp_scan_tests PRIVATE -O2 -Wall -Wextra)
  add_test(NAME scan COMMAND kp_scan_tests)
  # the decoder's sync tracking, on a signal the test makes itself
  add_executable(kp_decoder_tests tests/decoder_tests.cpp)
  target_link_libraries(kp_decoder_tests PRIVATE fpvdroid_dsp)
  target_compile_options(kp_decoder_tests PRIVATE -O2 -Wall -Wextra)
  add_test(NAME decoder COMMAND kp_decoder_tests)
  # ... and on a weak signal (what the two share: tests/decoder_tests.h)
  add_executable(kp_weak_signal_tests tests/weak_signal_tests.cpp)
  target_link_libraries(kp_weak_signal_tests PRIVATE fpvdroid_dsp)
  target_compile_options(kp_weak_signal_tests PRIVATE -O2 -Wall -Wextra)
  kp_case_tests(weak_signal kp_weak_signal_tests)
  # the adapter's DC filter undone, on a carrier the test makes itself and puts through a model of the chip
  add_executable(kp_dc_tests tests/dc_restore_tests.cpp)
  target_link_libraries(kp_dc_tests PRIVATE fpvdroid_dsp)
  target_compile_options(kp_dc_tests PRIVATE -O2 -Wall -Wextra)
  add_test(NAME dc COMMAND kp_dc_tests)
  # the Spectrum tab's band picture, from sweep steps the test makes itself (on the radio's own plan)
  add_executable(kp_spectrum_tests tests/spectrum_tests.cpp radio/sweep.cpp)
  target_include_directories(kp_spectrum_tests PRIVATE radio)
  target_link_libraries(kp_spectrum_tests PRIVATE fpvdroid_dsp)
  target_compile_options(kp_spectrum_tests PRIVATE -O2 -Wall -Wextra)
  add_test(NAME spectrum COMMAND kp_spectrum_tests)
  # the front end's demod() half and its channel filter, on carriers the test makes itself: what the discriminator
  # reads at 20 and at 40 MS/s, and a stream cut into calls of any length. Built whenever the decoder tests are, so
  # that a build that names its targets (scripts/build-desktop.sh) has it for ctest to run
  add_executable(kp_demod_tests tests/demod_tests.cpp)
  target_link_libraries(kp_demod_tests PRIVATE fpvdroid_dsp)
  target_compile_options(kp_demod_tests PRIVATE -O2 -Wall -Wextra)
  add_dependencies(kp_decoder_tests kp_demod_tests)
  add_test(NAME demod COMMAND kp_demod_tests)
  # the Spectrum tab telling DJI, HDZero and other digital signals apart, from sweep steps of synthetic IQ
  add_executable(kp_digital_tests tests/digital_tests.cpp radio/sweep.cpp)
  target_include_directories(kp_digital_tests PRIVATE radio tools)
  target_link_libraries(kp_digital_tests PRIVATE fpvdroid_dsp)
  target_compile_options(kp_digital_tests PRIVATE -O2 -Wall -Wextra)
  add_test(NAME digital COMMAND kp_digital_tests)
  # the Spectrum tab's Wi-Fi networks, from sweep steps of synthetic IQ
  add_executable(kp_wifi_tests tests/wifi_tests.cpp radio/sweep.cpp)
  target_include_directories(kp_wifi_tests PRIVATE radio tools)
  target_link_libraries(kp_wifi_tests PRIVATE fpvdroid_dsp)
  target_compile_options(kp_wifi_tests PRIVATE -O2 -Wall -Wextra)
  add_test(NAME wifi COMMAND kp_wifi_tests)
  # HDZero: kepyur's decoder on the synthetic transmitter (tools/hdz_tx.h): its carriers and picture, one antenna, two;
  # the scan's HDZero part (which channels it tries, and the try); the OSD's drawing
  add_executable(kp_hdz_tests tests/hdz_tests.cpp radio/hdz_scan.cpp radio/osd_draw.cpp)
  target_include_directories(kp_hdz_tests PRIVATE tools radio)
  target_link_libraries(kp_hdz_tests PRIVATE fpvdroid_dsp hdz_dsp)
  target_compile_options(kp_hdz_tests PRIVATE -O2 -Wall -Wextra)
  kp_case_tests(hdz kp_hdz_tests)
  # ... and its blocks received badly, hidden (what the two share: tests/hdz_tests.h)
  add_executable(kp_hdz_hide_tests tests/hdz_hide_tests.cpp)
  target_include_directories(kp_hdz_hide_tests PRIVATE tools)
  target_link_libraries(kp_hdz_hide_tests PRIVATE hdz_dsp)
  target_compile_options(kp_hdz_hide_tests PRIVATE -O2 -Wall -Wextra)
  add_test(NAME hdz_hide COMMAND kp_hdz_hide_tests)
  # ... and the rules its front end goes by, each by itself on numbers: a symbol's kind (dsp/hdz/symbol_kind.h), the
  # mode the frames and the VTX's status say (dsp/hdz/mode.h)
  add_executable(kp_hdz_rules_tests tests/hdz_rules_tests.cpp)
  target_include_directories(kp_hdz_rules_tests PRIVATE tools)
  target_link_libraries(kp_hdz_rules_tests PRIVATE hdz_dsp)
  target_compile_options(kp_hdz_rules_tests PRIVATE -O2 -Wall -Wextra)
  add_test(NAME hdz_rules COMMAND kp_hdz_rules_tests)
  if(FPVDROID_RADIO)
    # ... and one HDZero watch's decoder as the radio runs it (radio/hdz_watch.h): the adapter's banks in, pictures
    # out of its threads. With the radio: it reads the adapter's words (wifi-sdr)
    add_executable(kp_hdz_watch_tests tests/hdz_watch_tests.cpp radio/hdz_watch.cpp radio/osd_draw.cpp
                   radio/thread_placement.cpp)
    target_include_directories(kp_hdz_watch_tests PRIVATE tools radio)
    target_link_libraries(kp_hdz_watch_tests PRIVATE fpvdroid_dsp hdz_dsp wsdrcore Threads::Threads)
    target_compile_options(kp_hdz_watch_tests PRIVATE -O2 -Wall -Wextra)
    add_test(NAME hdz_watch COMMAND kp_hdz_watch_tests)
    # One entry, its watches one after another (each has the radio's threads, at the adapter's pace), and so the
    # longest by half: about 30 s. ctest -j begins with it, in a build folder where it has not timed the tests yet too
    # (there it begins them in this file's order, and all of them would wait on this one for 10 s more)
    set_tests_properties(hdz_watch PROPERTIES COST 30)
  endif()
  # where the radio's threads run: the cores a thread can be kept on, by name (radio/thread_placement.h)
  add_executable(kp_placement_tests tests/placement_tests.cpp radio/thread_placement.cpp)
  target_include_directories(kp_placement_tests PRIVATE radio)
  target_link_libraries(kp_placement_tests PRIVATE fpvdroid_dsp Threads::Threads)
  target_compile_options(kp_placement_tests PRIVATE -O2 -Wall -Wextra)
  add_test(NAME placement COMMAND kp_placement_tests)
  if(FPVDROID_RADIO)
    # the framing of the adapter's stream (wifi-sdr's BankAssembler, stream88xx.h), fed the transfers a phone's
    # stream was made of: what costs a bank, what still ends the run, and that no wrong bank comes out
    add_executable(kp_stream_tests tests/stream_tests.cpp)
    target_link_libraries(kp_stream_tests PRIVATE wsdrcore)
    target_compile_options(kp_stream_tests PRIVATE -O2 -Wall -Wextra)
    add_test(NAME stream COMMAND kp_stream_tests)
  endif()
  # the lost-blocks rule of the fallback from 40 to 20 MS/s that lets one spell pass (radio/fallback_policy.h), on
  # the losses of the phones' own watches, and FallbackPolicy itself on the same polls
  add_executable(kp_fallback_tests tests/fallback_tests.cpp radio/fallback_policy.cpp)
  target_include_directories(kp_fallback_tests PRIVATE radio)
  target_link_libraries(kp_fallback_tests PRIVATE fpvdroid_dsp Threads::Threads)
  target_compile_options(kp_fallback_tests PRIVATE -O2 -Wall -Wextra)
  add_test(NAME fallback COMMAND kp_fallback_tests)
  # the screen's picture delay (render/latency.h: no GL in it)
  add_executable(kp_screen_tests tests/screen_tests.cpp render/latency.cpp)
  target_include_directories(kp_screen_tests PRIVATE render dsp)
  target_link_libraries(kp_screen_tests PRIVATE Threads::Threads)
  target_compile_options(kp_screen_tests PRIVATE -O2 -Wall -Wextra)
  add_test(NAME screen COMMAND kp_screen_tests)
  if(KP_GLES_FOUND)
    add_executable(kp_dvr_resample_tests tests/dvr_resample_tests.cpp)
    target_link_libraries(kp_dvr_resample_tests PRIVATE fpvdroid_render)
    add_test(NAME dvr_resample COMMAND kp_dvr_resample_tests)
    set_tests_properties(dvr_resample PROPERTIES ENVIRONMENT "EGL_PLATFORM=surfaceless" SKIP_RETURN_CODE 77)
  endif()
endif()

# ---- Android JNI ----
if(ANDROID)
  add_library(fpvdroid SHARED jni/fpvdroid_jni.cpp jni/dvr.cpp)
  target_link_libraries(fpvdroid PRIVATE fpvdroid_radio fpvdroid_render android log)
  target_compile_options(fpvdroid PRIVATE -O2 -Wall)
endif()
