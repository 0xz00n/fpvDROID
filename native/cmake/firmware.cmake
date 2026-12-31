# The programs for the adapter's own processor that the radio takes along, kept assembled in patches/firmware/: wifi-sdr
# assembles them with mipsel binutils, which do not exist for Windows. Each is the header wifi-sdr's build makes, under a
# line with the SHA-256 of the source it was made of (patches applied; line ends as in git).
#
# native/CMakeLists.txt takes them on Windows and desktop/CMakeLists.txt on every system (KP_FW_KEPT, wifi-sdr.cmake), and
# the configure stops where a source is no longer that one. Where they are assembled, ctest's "firmware" runs this as a
# script, which compares what was built with what is kept:
#   cmake -DBUILT=build/desktop/wifi-sdr/fw -P native/cmake/firmware.cmake
# and with -DKEEP=ON ahead of the -P what was built is kept, after a change to a source (or to its patch).
if(NOT DEFINED FPVDROID_ROOT)  # run as a script: the repository root is two directories up
  get_filename_component(FPVDROID_ROOT ${CMAKE_CURRENT_LIST_DIR}/../.. ABSOLUTE)
endif()
set(KP_FIRMWARE stream8822b stream8822c txvid8822b)  # (the rest of src/fw is wifi-sdr's own tools')
set(KP_FIRMWARE_KEPT ${FPVDROID_ROOT}/patches/firmware)

# The line on top of a kept program: what it was made of.
function(kp_firmware_origin name out)
  set(source third_party/wifi-sdr/src/fw/${name}.S)
  file(READ ${FPVDROID_ROOT}/${source} text)
  string(REPLACE "\r\n" "\n" text "${text}")
  string(SHA256 sum "${text}")
  set(${out} "// ${source}, SHA-256 ${sum}" PARENT_SCOPE)
endfunction()

# Stops the configure where a kept program is not of the source there is.
function(kp_firmware_is_current)
  foreach(name ${KP_FIRMWARE})
    kp_firmware_origin(${name} origin)
    file(STRINGS ${KP_FIRMWARE_KEPT}/${name}.h kept LIMIT_COUNT 1)
    if(NOT kept STREQUAL origin)
      message(FATAL_ERROR "patches/firmware/${name}.h was assembled from another version of wifi-sdr's src/fw/${name}.S. "
                          "Assemble it anew on Linux (native/cmake/firmware.cmake says how).")
    endif()
  endforeach()
endfunction()

if(CMAKE_SCRIPT_MODE_FILE)
  foreach(name ${KP_FIRMWARE})
    kp_firmware_origin(${name} origin)
    file(READ ${BUILT}/${name}.h built)
    set(built "${origin}\n${built}")
    if(KEEP)
      file(WRITE ${KP_FIRMWARE_KEPT}/${name}.h "${built}")
      continue()
    endif()
    file(READ ${KP_FIRMWARE_KEPT}/${name}.h kept)
    string(REGEX REPLACE "[ \r\n]+" " " built "${built}")
    string(REGEX REPLACE "[ \r\n]+" " " kept "${kept}")
    if(NOT kept STREQUAL built)
      message(FATAL_ERROR "patches/firmware/${name}.h is not what src/fw/${name}.S assembles to here: keep the new one "
                          "(native/cmake/firmware.cmake says how)")
    endif()
    message(STATUS "patches/firmware/${name}.h is what its source assembles to")
  endforeach()
endif()
