# wifi-sdr (wsdrcore) and its devourer as fpvDROID builds them, in one place for native/, desktop/ and web/: patched,
# without MediaTek's driver, and with what Windows and a Mac need. FPVDROID_ROOT: the repository root. KP_FW_KEPT: take the
# programs for the adapter's own processor as kept, already assembled (patches/firmware), where there are no mipsel binutils.
include(${CMAKE_CURRENT_LIST_DIR}/patches.cmake)
include(${CMAKE_CURRENT_LIST_DIR}/firmware.cmake)
if(KP_FW_KEPT AND NOT WSDR_FW_PREBUILT)
  set(WSDR_FW_PREBUILT ${KP_FIRMWARE_KEPT})
  kp_firmware_is_current()
endif()
# MediaTek's cards, on by itself on Linux and Android: other adapters than the app's, and a second driver in the program for
# nothing
set(WSDR_MT7921U OFF CACHE BOOL "" FORCE)
add_subdirectory(${FPVDROID_ROOT}/third_party/wifi-sdr wifi-sdr EXCLUDE_FROM_ALL)
if(WIN32)
  target_compile_definitions(devourer PUBLIC NOMINMAX)  # libusb.h includes windows.h
  target_compile_definitions(wsdrcore PRIVATE _USE_MATH_DEFINES)  # M_PI
endif()
if(WIN32 OR APPLE)  # wifi-sdr's own recordings, in Linux's calls: the radio has its own (native/radio/recording.cpp)
  set_source_files_properties(${FPVDROID_ROOT}/third_party/wifi-sdr/src/recording.cpp TARGET_DIRECTORY wsdrcore
                              PROPERTIES HEADER_FILE_ONLY ON)
endif()
