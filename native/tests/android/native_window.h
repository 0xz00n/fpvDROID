// What render/screen.h takes of the NDK's <android/native_window.h>, for front_buffer_tests.cpp, which has the window.
#pragma once
#include <cstdint>

struct ANativeWindow;
extern "C" {
void ANativeWindow_acquire(ANativeWindow *window);
void ANativeWindow_release(ANativeWindow *window);
int32_t ANativeWindow_setBuffersGeometry(ANativeWindow *window, int32_t width, int32_t height, int32_t format);
}
