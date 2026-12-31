# libusb as a static library, usb-1.0-static, from the submodule third_party/libusb: for Android, for Windows, and for the
# desktop app on every system. Where there is that target, devourer links it (patches/devourer-0001-playrx-usb.patch) and
# looks for no other. No older than 1.0.30, which brought RAW_IO to WinUSB, without which 40 MS/s does not hold on Windows
# (patches/wifi-sdr-0002-winusb-raw-io.patch), and hotplug there.
set(KP_LIBUSB ${FPVDROID_ROOT}/third_party/libusb)
if(NOT EXISTS ${KP_LIBUSB}/libusb/core.c)
  message(FATAL_ERROR "third_party/libusb is empty: git submodule update --init third_party/libusb")
endif()
if(WIN32)
  set(_lu_config ${KP_LIBUSB}/msvc)
  set(_lu_os windows_common windows_hotplug windows_usbdk windows_winusb events_windows threads_windows)
elseif(APPLE)
  set(_lu_config ${KP_LIBUSB}/Xcode)
  set(_lu_os darwin_usb events_posix threads_posix)
else()
  set(_lu_config ${KP_LIBUSB}/android)  # (its config.h is that of any Linux without udev)
  set(_lu_os linux_usbfs linux_netlink events_posix threads_posix)
endif()
list(TRANSFORM _lu_os REPLACE "(.+)" "${KP_LIBUSB}/libusb/os/\\1.c")
add_library(usb-1.0-static STATIC
  ${KP_LIBUSB}/libusb/core.c ${KP_LIBUSB}/libusb/descriptor.c ${KP_LIBUSB}/libusb/hotplug.c ${KP_LIBUSB}/libusb/io.c
  ${KP_LIBUSB}/libusb/strerror.c ${KP_LIBUSB}/libusb/sync.c ${_lu_os})
target_include_directories(usb-1.0-static PRIVATE ${_lu_config} ${KP_LIBUSB}/libusb/os)
target_include_directories(usb-1.0-static PUBLIC ${KP_LIBUSB}/libusb)
target_compile_options(usb-1.0-static PRIVATE -w)
if(WIN32)
  target_compile_definitions(usb-1.0-static PRIVATE LIBUSB_WINDOWS_HOTPLUG)  # windows_hotplug.c does not compile without
endif()
if(ANDROID)
  target_link_libraries(usb-1.0-static PUBLIC log)
elseif(APPLE)
  target_link_libraries(usb-1.0-static PUBLIC "-framework IOKit" "-framework CoreFoundation" "-framework Security" objc)
elseif(NOT WIN32)
  find_package(Threads REQUIRED)
  target_link_libraries(usb-1.0-static PUBLIC Threads::Threads)
  # devourer names it there as an installed one lies: <libusb-1.0/libusb.h>
  file(COPY ${KP_LIBUSB}/libusb/libusb.h DESTINATION ${CMAKE_CURRENT_BINARY_DIR}/libusb-include/libusb-1.0)
  target_include_directories(usb-1.0-static PUBLIC ${CMAKE_CURRENT_BINARY_DIR}/libusb-include)
endif()
