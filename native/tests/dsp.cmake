# The decoders' tests, and what makes the signals for them, for the decoders built by themselves (../dsp/CMakeLists.txt)
# and for the app's desktop build (../CMakeLists.txt, which adds the radio's and the screen's). No adapter, no submodule.
set(KP_NATIVE ${CMAKE_CURRENT_LIST_DIR}/..)

# A test program whose cases have names (tests/cases.h) gets a ctest entry a case, NAME.CASE, the program run with
# that case alone: ctest -j then runs its cases side by side. ctest asks the program for the names when it runs
# (cmake/case_tests.cmake), as CMake's gtest_discover_tests does.
set_property(DIRECTORY APPEND PROPERTY TEST_INCLUDE_FILES ${KP_NATIVE}/cmake/case_tests.cmake)
# kp_test(NAME [CASES] [WITH FILE...] [LINK LIBRARY...]): the program kp_NAME_tests, of tests/NAME_tests.cpp and the
# files WITH it (in native/), linked with the analog decoder and LINK; its ctest entry is NAME, or with CASES one a case.
function(kp_test name)
  cmake_parse_arguments(PARSE_ARGV 1 T "CASES" "" "WITH;LINK")
  set(program kp_${name}_tests)
  list(TRANSFORM T_WITH PREPEND ${KP_NATIVE}/)
  add_executable(${program} ${KP_NATIVE}/tests/${name}_tests.cpp ${T_WITH})
  target_include_directories(${program} PRIVATE ${KP_NATIVE}/radio ${KP_NATIVE}/tools)
  target_link_libraries(${program} PRIVATE fpvdroid_dsp ${T_LINK})
  target_compile_options(${program} PRIVATE -O2 -Wall -Wextra)
  if(T_CASES)
    set(entries ${CMAKE_CURRENT_BINARY_DIR}/${name}_cases.cmake)
    file(GENERATE OUTPUT ${entries} CONTENT "kp_case_entries(${name} \"$<TARGET_FILE:${program}>\")\n")
    set_property(DIRECTORY APPEND PROPERTY TEST_INCLUDE_FILES ${entries})
  else()
    add_test(NAME ${name} COMMAND ${program})
  endif()
endfunction()

# ---- analog video ----
# the decoder's sync tracking, on a signal the test makes itself
kp_test(decoder)
# ... on a weak signal (what this and most of those below share: tests/decoder_tests.h), and how soon such a one has a
# picture, in its place
kp_test(weak_signal CASES)
kp_test(first_lock CASES)
# ... by its sync levels: the depth they learn, what goes by it, and the fades and dips that are to leave them alone
kp_test(sync_levels CASES)
# ... with samples lost on the way, which the decoder is told of (FrontEnd::lost); and on a USB 2 link's folded stream
# (dsp/unfold.h)
kp_test(lost_samples CASES)
kp_test(unfold CASES)
# the front end's demod() half and its channel filter: what the discriminator reads at 20 and at 40 MS/s, and a stream cut
# into calls of any length; and a weak signal's carrier followed
kp_test(demod)
kp_test(carrier_track CASES)
# the decoder's parts by themselves: its colour reference, on bursts the test makes; the cells a noisy signal's colour is
# drawn in; how evenly its lines lie; the levels a noisy signal's lines are drawn against; the picture's black and white
# points (Auto levels); the noise filter
foreach(part burst_lock colour_cells line_clock drawn_levels picture_levels noise_filter)
  kp_test(${part} CASES)
endforeach()
# ... lines torn by interference (Hold torn lines); the lines made up between a field's (Smooth lines); the comb over frames
# (dsp/frame_comb.h), on edges that lean as an OSD's do; and the comb's lines in 16-bit floats against those in 32-bit (an
# arm64 core that has them only)
kp_test(torn_lines CASES)
kp_test(smooth_lines CASES)
kp_test(leaning_edges CASES)
kp_test(half_lines)

# ---- the adapter's samples, ahead of the decoder ----
# its DC line and its clock's, taken off (dsp/adapter_lines.h)
kp_test(adapter_lines CASES)
# its DC filter undone, on a carrier the test makes itself and puts through a model of the chip
kp_test(dc_restore)
# its two antennas made one stream, from the banks' words; and the antennas' weights where part of their noise is shared
# (what the two share: tests/combiner_tests.h)
kp_test(combiner CASES)
kp_test(antenna_weights CASES)

# ---- the Spectrum tab, from sweep steps the tests make themselves (on the radio's own plan, radio/sweep.h) ----
# the band picture; and a watch's live SNR (hdz_dsp: its FFT)
kp_test(spectrum WITH radio/live_snr.cpp radio/sweep.cpp LINK hdz_dsp)
# DJI, HDZero and other digital signals told apart; the Wi-Fi networks
kp_test(digital WITH radio/sweep.cpp)
kp_test(wifi WITH radio/sweep.cpp)

# ---- HDZero: kepyur's decoder on the synthetic transmitter (tools/hdz_tx.h; what these share: tests/hdz_tests.h) ----
# its carriers and picture, one antenna, two; the scan's HDZero part (which channels it tries, and the try); the OSD's
# drawing
kp_test(hdz CASES WITH radio/hdz_scan.cpp LINK hdz_dsp)
# ... what its front end does to the samples: the resampler (dsp/hdz/resample.h) and the FFT (dsp/hdz/fft.h) against
# their definitions
kp_test(hdz_samples CASES LINK hdz_dsp)
# ... its block decoder by itself, against the block format read plainly; and blocks received badly, hidden
kp_test(hdz_blocks LINK hdz_dsp)
kp_test(hdz_hide LINK hdz_dsp)
# ... the rules its front end goes by, each by itself on numbers: a symbol's kind (dsp/hdz/symbol_kind.h), the mode the
# frames and the VTX's status say (dsp/hdz/mode.h)
kp_test(hdz_rules LINK hdz_dsp)
# ... what it reads off a symbol's carriers: two antennas' noise and weights (dsp/hdz/mrc.h), the known symbols
# (dsp/hdz/sequences.h)
kp_test(hdz_link LINK hdz_dsp)

# ---- a synthetic transmitter: recordings to test with, no hardware; and the examples for other projects ----
add_executable(kp_gen ${KP_NATIVE}/tools/kp_gen.cpp)
target_link_libraries(kp_gen PRIVATE fpvdroid_dsp hdz_dsp)  # the digital transmitter's FFT; HDZero's tables
target_compile_options(kp_gen PRIVATE -O2 -Wall)
add_subdirectory(${KP_NATIVE}/dsp/examples examples)
