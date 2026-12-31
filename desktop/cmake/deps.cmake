# What the desktop app takes from elsewhere, each at one version with its hash: fetched at the first configure, or taken
# from a folder already there (-DFETCHCONTENT_SOURCE_DIR_SDL3=... and so on). Licences: all fit GPL-2.0-only, which
# Apache-2.0, GPL-3.0-only and LGPL-3.0-only do not (THIRD_PARTY_NOTICES.md). The exception is not fetched: the headers of
# EGL on Linux, which are the system's own and Apache-2.0.
include(FetchContent)

FetchContent_Declare(sdl3  # zlib
  URL https://github.com/libsdl-org/SDL/releases/download/release-3.4.22/SDL3-3.4.22.tar.gz
  URL_HASH SHA256=60311d7eb782ba4db8dcf29c01c25e04071973a464a31dd96016dcdbe3ec9427)
FetchContent_Declare(imgui  # MIT
  URL https://github.com/ocornut/imgui/archive/refs/tags/v1.93.1.tar.gz
  URL_HASH SHA256=ab054563b427b32d3096a1bd975813d355aaabecfeb537f13cfda9d1dedfe2af)

# ---- SDL3: the window, input and dialogs. Its rendering, sound and the rest are left out (Vulkan and OpenGL also for their
# headers, some of which are Apache-2.0: display/ has its own way to the screen). An installed one is taken where there is
# one to be found (-DSDL3_DIR=..., a Linux distribution's): its own configure takes minutes on Windows. ----
find_package(SDL3 3.4 CONFIG QUIET)
if(NOT SDL3_FOUND)
  set(SDL_SHARED OFF CACHE BOOL "" FORCE)
  set(SDL_STATIC ON CACHE BOOL "" FORCE)
  set(SDL_TEST_LIBRARY OFF CACHE BOOL "" FORCE)
  set(SDL_TESTS OFF CACHE BOOL "" FORCE)
  set(SDL_EXAMPLES OFF CACHE BOOL "" FORCE)
  set(SDL_INSTALL OFF CACHE BOOL "" FORCE)
  foreach(off AUDIO RENDER CAMERA HAPTIC SENSOR POWER GPU VULKAN OPENGL OPENGLES)
    set(SDL_${off} OFF CACHE BOOL "" FORCE)
  endforeach()
  FetchContent_MakeAvailable(sdl3)
endif()
add_library(fpv_sdl INTERFACE)
if(TARGET SDL3::SDL3-static)
  target_link_libraries(fpv_sdl INTERFACE SDL3::SDL3-static)
else()
  target_link_libraries(fpv_sdl INTERFACE SDL3::SDL3)
endif()

# ---- Dear ImGui: layout, input and text of the menu. No renderer of its own: ui/raster.cpp draws what it asks for. ----
FetchContent_GetProperties(imgui)
if(NOT imgui_POPULATED)
  FetchContent_MakeAvailable(imgui)
endif()
add_library(fpv_imgui STATIC ${imgui_SOURCE_DIR}/imgui.cpp ${imgui_SOURCE_DIR}/imgui_draw.cpp
            ${imgui_SOURCE_DIR}/imgui_tables.cpp ${imgui_SOURCE_DIR}/imgui_widgets.cpp)
target_include_directories(fpv_imgui PUBLIC ${imgui_SOURCE_DIR})
target_compile_definitions(fpv_imgui PUBLIC IMGUI_DISABLE_OBSOLETE_FUNCTIONS IMGUI_DISABLE_DEMO_WINDOWS)
target_compile_options(fpv_imgui PRIVATE -O2 -w)

# ---- libusb, from source, static: the submodule, as the phones have it ----
include(${FPVDROID_ROOT}/native/cmake/libusb.cmake)
if(WIN32)
  # the thread every finished transfer comes through, ahead of the others (why: there). platform_tests looks that it is
  set_source_files_properties(${KP_LIBUSB}/libusb/os/windows_common.c PROPERTIES
                              COMPILE_OPTIONS "-include;${CMAKE_CURRENT_LIST_DIR}/../platform/usb_thread.h")
endif()
