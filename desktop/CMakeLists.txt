# fpvDROID for the desktop (Windows, Linux, macOS): a window over native/dsp + native/radio. The pieces, each a library
# of its own folder: app/ (the rules: tuning, the adapter's life, settings, words; no window and no drawing in it),
# display/ (the picture on screen: the render loop, and one Display a system), ui/ (the menu, drawn on the CPU into an
# image the display lays over the picture), record/ (the DVR), platform/ (what else each system does its own way), shell/
# (what joins them: the window, and the radio as the rules see it).
# Build: docs/desktop.md.
cmake_minimum_required(VERSION 3.24)
project(fpvdroid_desktop C CXX)
set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
if(NOT CMAKE_BUILD_TYPE)
  set(CMAKE_BUILD_TYPE Release)
endif()
if(APPLE)
  enable_language(OBJCXX)
elseif(WIN32)
  enable_language(RC)
endif()
# The decoders are written in GCC's vector types, and are built with -O3 -ffast-math: MSVC's cl takes neither, clang-cl
# leaves the flags out without failing.
if(MSVC OR CMAKE_CXX_COMPILER_FRONTEND_VARIANT STREQUAL "MSVC")
  message(FATAL_ERROR "fpvDROID needs clang++ on Windows, not cl or clang-cl: -DCMAKE_C_COMPILER=clang "
                      "-DCMAKE_CXX_COMPILER=clang++ (Visual Studio: \"C++ Clang tools for Windows\"). docs/desktop.md")
endif()

# The repository the core comes from (another tree of it can be named, to build this folder against that)
set(FPVDROID_ROOT ${CMAKE_CURRENT_SOURCE_DIR}/.. CACHE PATH "the fpvDROID tree whose native/ and third_party/ are used")
get_filename_component(FPVDROID_ROOT ${FPVDROID_ROOT} ABSOLUTE)

if(WIN32)
  # NOMINMAX, _USE_MATH_DEFINES: windows.h's macros, and M_PI from the C library's headers
  add_compile_definitions(NOMINMAX _USE_MATH_DEFINES UNICODE _UNICODE _WIN32_WINNT=0x0A00
                          _CRT_SECURE_NO_WARNINGS)
endif()

include(cmake/deps.cmake)  # SDL3, Dear ImGui, libusb

# ---- the core: as web/CMakeLists.txt takes it ----
set(KP_FW_KEPT ON)  # mipsel binutils are not asked for anywhere
include(${FPVDROID_ROOT}/native/cmake/wifi-sdr.cmake)
if(WIN32)  # how Windows reads from the adapter; to every other build of these sources it is nothing
  kp_apply_patch(${FPVDROID_ROOT}/third_party/wifi-sdr ${CMAKE_CURRENT_SOURCE_DIR}/../patches/wifi-sdr-0002-winusb-raw-io.patch
                 src/bulkin88xx.h "void raw_io()")
endif()
add_subdirectory(${FPVDROID_ROOT}/native/dsp dsp)
include(${FPVDROID_ROOT}/native/radio/sources.cmake)
find_package(Threads REQUIRED)
add_library(fpv_radio STATIC ${FPVDROID_RADIO_SOURCES})
target_include_directories(fpv_radio PUBLIC ${FPVDROID_ROOT}/native/radio)
target_link_libraries(fpv_radio PUBLIC fpvdroid_dsp hdz_dsp wsdrcore Threads::Threads)
# the parts of native/render with no GL in them: the hand-over of the picture's rows, its delay, the NO SIGNAL card
add_library(fpv_screen_parts STATIC ${FPVDROID_ROOT}/native/render/latency.cpp ${FPVDROID_ROOT}/native/render/no_signal.cpp)
target_include_directories(fpv_screen_parts PUBLIC ${FPVDROID_ROOT}/native/render)
target_link_libraries(fpv_screen_parts PUBLIC fpvdroid_dsp)
target_compile_options(fpv_radio PRIVATE -O2)
target_compile_options(fpv_screen_parts PRIVATE -O2)

# ---- this folder: a library each. A source named *_win, *_linux, *_mac is that system's alone (*_posix: the two others') ----
function(desk_library name folder)
  file(GLOB sources CONFIGURE_DEPENDS ${folder}/*.cpp ${folder}/*.mm)
  if(NOT WIN32)
    list(FILTER sources EXCLUDE REGEX "_(win|d3d11)\\.cpp$")
  else()
    list(FILTER sources EXCLUDE REGEX "_posix\\.cpp$")
  endif()
  if(NOT APPLE)
    list(FILTER sources EXCLUDE REGEX "\\.mm$|_mac\\.cpp$")
  endif()
  if(NOT UNIX OR APPLE)
    list(FILTER sources EXCLUDE REGEX "_(linux|gles)\\.cpp$")
  endif()
  add_library(${name} STATIC ${sources})
  target_include_directories(${name} PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
  target_compile_options(${name} PRIVATE -O2 -Wall -Wextra)
  target_link_libraries(${name} PUBLIC ${ARGN})
endfunction()

# the words: the Android app's strings.xml, and what the desktop says otherwise (res/strings.xml) over them
add_executable(gen_text tools/gen_text.cpp)
set(DESK_GEN ${CMAKE_CURRENT_BINARY_DIR}/gen)
file(MAKE_DIRECTORY ${DESK_GEN})
set(DESK_STRINGS ${CMAKE_CURRENT_SOURCE_DIR}/../android/app/src/main/res/values/strings.xml)
add_custom_command(OUTPUT ${DESK_GEN}/text_ids.gen.h ${DESK_GEN}/text_table.gen.inc
  COMMAND gen_text ${DESK_STRINGS} ${CMAKE_CURRENT_SOURCE_DIR}/res/strings.xml ${DESK_GEN}
  DEPENDS gen_text ${DESK_STRINGS} ${CMAKE_CURRENT_SOURCE_DIR}/res/strings.xml)
add_custom_target(desk_text DEPENDS ${DESK_GEN}/text_ids.gen.h ${DESK_GEN}/text_table.gen.inc)

# (of the radio only what has no adapter in it: the rules by which Auto leaves 40 MS/s, how a recording stands)
desk_library(desk_app app fpv_radio fpv_screen_parts)
# the version is the Android app's; the commit is for the log and the Signal tab
file(STRINGS ${CMAKE_CURRENT_SOURCE_DIR}/../android/app/build.gradle.kts version_line REGEX "^ *versionName = \"")
string(REGEX REPLACE ".*\"([0-9]+\\.[0-9]+\\.[0-9]+)\".*" "\\1" FPVDROID_VERSION "${version_line}")
if(NOT FPVDROID_VERSION MATCHES "^[0-9]+\\.[0-9]+\\.[0-9]+$")
  message(FATAL_ERROR "no versionName = \"X.Y.Z\" in android/app/build.gradle.kts")
endif()
execute_process(COMMAND git rev-parse --short=8 HEAD WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR}
                OUTPUT_VARIABLE FPVDROID_COMMIT OUTPUT_STRIP_TRAILING_WHITESPACE ERROR_QUIET)
option(FPVDROID_RELEASE "One of the project's releases: it looks for a newer one" OFF)
set_source_files_properties(app/versions.cpp PROPERTIES COMPILE_DEFINITIONS
  "FPVDROID_VERSION=\"${FPVDROID_VERSION}\";FPVDROID_COMMIT=\"${FPVDROID_COMMIT}\";FPVDROID_RELEASE=$<BOOL:${FPVDROID_RELEASE}>")
target_include_directories(desk_app PUBLIC ${DESK_GEN} ${FPVDROID_ROOT}/native)  # (<folder>/<file> of native/)
add_dependencies(desk_app desk_text)
desk_library(desk_display display fpv_screen_parts)
desk_library(desk_ui ui desk_app desk_display fpv_imgui)
desk_library(desk_record record desk_app fpv_screen_parts)
target_link_libraries(desk_app INTERFACE desk_record)  # (each has a use for the other: dvr_control.cpp counts the clips)
desk_library(desk_platform platform desk_app usb-1.0-static)
desk_library(desk_shell shell desk_ui desk_display desk_record desk_platform desk_app fpv_radio fpv_sdl)
# a file inside the program, as `name` in a source of `target`'s that `header` declares it in
function(desk_embed target file header name)
  set(out ${DESK_GEN}/${name}.gen.cpp)
  add_custom_command(OUTPUT ${out}
    COMMAND ${CMAKE_COMMAND} -DIN=${file} -DOUT=${out} -DHEADER=${header} -DNAME=${name}
            -P ${CMAKE_CURRENT_SOURCE_DIR}/cmake/embed.cmake
    DEPENDS ${file} ${CMAKE_CURRENT_SOURCE_DIR}/cmake/embed.cmake)
  target_sources(${target} PRIVATE ${out})
endfunction()
foreach(f ui display platform record shell)  # what else each needs, the system's own libraries first: <folder>/libs.cmake
  include(${f}/libs.cmake OPTIONAL)
endforeach()

# ---- the app; and the app with a simulated receiver that plays a recording back (native/tools/sim_receiver.cpp, which
# supplies every wsdr::Receiver symbol): the whole of it with no adapter ----
if(EXISTS ${CMAKE_CURRENT_SOURCE_DIR}/main.cpp)
  add_library(desk_pk48 INTERFACE)
  target_include_directories(desk_pk48 INTERFACE ${FPVDROID_ROOT}/third_party/wifi-sdr/src)
  add_executable(fpvdroid main.cpp)
  add_executable(fpvdroid_sim main.cpp tools/sim_receiver_quick.cpp)
  target_include_directories(fpvdroid_sim PRIVATE ${FPVDROID_ROOT}/native/tools)
  target_compile_definitions(fpvdroid_sim PRIVATE FPVDROID_SIM)
  target_link_libraries(fpvdroid_sim PRIVATE desk_pk48)
  foreach(t fpvdroid fpvdroid_sim)
    target_compile_options(${t} PRIVATE -O2 -Wall -Wextra)
    target_link_libraries(${t} PRIVATE desk_shell)
    if(WIN32)  # the icon and the version, and how Windows is to treat the program
      string(REPLACE "." "," VERSION_COMMAS ${FPVDROID_VERSION})
      configure_file(windows/fpvdroid.rc.in ${CMAKE_CURRENT_BINARY_DIR}/fpvdroid.rc @ONLY)
      target_sources(${t} PRIVATE ${CMAKE_CURRENT_BINARY_DIR}/fpvdroid.rc windows/fpvdroid.manifest)
      set_target_properties(${t} PROPERTIES WIN32_EXECUTABLE ON)  # no console opens with it
      # The DLLs it names are looked for in Windows' folder, not in its own. (Those loaded later: windows_dlls_only())
      target_link_options(${t} PRIVATE "LINKER:/DEPENDENTLOADFLAG:0x800")
    endif()
  endforeach()
  include(cmake/install.cmake)
endif()

# the Display on a real window, for a look at how it does on a desktop: tools/present_test.cpp
add_executable(present_test EXCLUDE_FROM_ALL tools/present_test.cpp)
target_compile_options(present_test PRIVATE -O2 -Wall -Wextra)
target_link_libraries(present_test PRIVATE desk_display fpv_sdl)

# every page of the menu in many states, as PNGs, with no window: tools/ui_shots.cpp
add_executable(desk_ui_shots EXCLUDE_FROM_ALL tools/ui_shots.cpp)
target_compile_options(desk_ui_shots PRIVATE -O2 -Wall -Wextra)
target_link_libraries(desk_ui_shots PRIVATE desk_ui desk_display desk_app)

# ---- tests: every tests/<name>_tests.cpp is a program of its own and a ctest entry ----
enable_testing()
file(GLOB DESK_TESTS CONFIGURE_DEPENDS tests/*_tests.cpp)
if(APPLE)  # ... and every tests/<name>_tests.mm
  file(GLOB DESK_TESTS_MAC CONFIGURE_DEPENDS tests/*_tests.mm)
  set_source_files_properties(${DESK_TESTS_MAC} PROPERTIES COMPILE_OPTIONS -fobjc-arc)
  list(APPEND DESK_TESTS ${DESK_TESTS_MAC})
endif()
foreach(src ${DESK_TESTS})
  get_filename_component(t ${src} NAME_WE)
  add_executable(desk_${t} ${src})
  target_compile_options(desk_${t} PRIVATE -O2 -Wall)
  target_include_directories(desk_${t} PRIVATE tests)
  target_link_libraries(desk_${t} PRIVATE desk_shell desk_ui desk_display desk_record desk_platform desk_app)
  add_test(NAME ${t} COMMAND desk_${t} WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR})
  set_tests_properties(${t} PROPERTIES SKIP_RETURN_CODE 77)
  if(UNIX AND NOT APPLE)  # Mesa's software renderer, taken where there is no GPU, by its exact way, not its quick one
    set_tests_properties(${t} PROPERTIES ENVIRONMENT "GALLIVM_PERF=no_aos_sampling")
  endif()
endforeach()
if(WIN32)  # the box it tries is of the controls that this names
  target_sources(desk_give_back_tests PRIVATE windows/fpvdroid.manifest)
endif()
foreach(t native_engine whole_app)  # these have the simulated receiver in them, and the one a signal of the decoder's tests
  if(TARGET desk_${t}_tests)
    target_include_directories(desk_${t}_tests PRIVATE ${FPVDROID_ROOT}/native/tools ${FPVDROID_ROOT}/native/tests)
  endif()
endforeach()
if(TARGET desk_display_wayland_tests AND TARGET PkgConfig::DESK_WAYLAND_SERVER)  # it has a compositor of its own in it
  target_include_directories(desk_display_wayland_tests PRIVATE ${DESK_WAYLAND})
  target_link_libraries(desk_display_wayland_tests PRIVATE PkgConfig::DESK_WAYLAND_SERVER)
endif()
