// kp_front_buffer_tests: front-buffer drawing (render/front_buffer.h) on the ways EGL drivers take a single-buffered
// swap (ctest: a case each). EGL and OpenGL ES here are the test's own: the few calls it makes, on one window whose
// queue counts the frames it is given.
#include <EGL/egl.h>
#include <EGL/eglext.h>
#include <GLES3/gl3.h>

#include <cstdint>
#include <cstdio>
#include <cstring>

#include "../render/display_timing.h"
#include "../render/front_buffer.h"
#include "cases.h"

using namespace kp;

static int g_checks = 0, g_failed = 0;
#define CHECK(c)                                                                  \
  do {                                                                            \
    g_checks++;                                                                   \
    if (!(c)) {                                                                   \
      g_failed++;                                                                 \
      std::fprintf(stderr, "%s:%d: CHECK failed: %s\n", __FILE__, __LINE__, #c);  \
    }                                                                             \
  } while (0)

// What a swap or a glFlush does while the window is single-buffered. A swap that changes the buffering always hands over.
enum class Driver {
  EachSwap,  // every swap hands the buffer over, and nothing else does
  Adreno,    // every swap does, and a glFlush of what has not been submitted yet (seen on an LG G7)
  Angle,     // a swap is a glFlush, which hands over what has not been submitted yet, if anything (ANGLE's
             // WindowSurfaceVk::swap, ContextVk::flushImpl)
  Nothing,   // neither hands anything over
};

static struct Window {
  Driver driver = Driver::EachSwap;
  bool frame_numbers = true;  // EGL_ANDROID_get_frame_timestamps
  EGLint buffering = EGL_BACK_BUFFER, wanted = EGL_BACK_BUFFER;
  bool unsubmitted = false;  // drawn, and not with the GPU yet
  bool drawn = false;        // ... and done by the GPU: it has been waited for
  int frames = 0;            // handed to the compositor

  void hand_over() { frames++, unsubmitted = false; }
  void flush() {
    if (buffering == EGL_SINGLE_BUFFER && (driver == Driver::Angle || driver == Driver::Adreno) && unsubmitted) hand_over();
    unsubmitted = false;
  }
  void swap() {
    if (wanted != buffering || buffering == EGL_BACK_BUFFER) hand_over(), buffering = wanted;
    else if (driver == Driver::EachSwap || driver == Driver::Adreno) hand_over();
    else flush();
  }
} g_win;

extern "C" {
static EGLBoolean EGLAPIENTRY next_frame_id(EGLDisplay, EGLSurface, EGLuint64KHR *id) {
  *id = static_cast<EGLuint64KHR>(g_win.frames + 1);
  return EGL_TRUE;
}
static EGLBoolean EGLAPIENTRY supported(EGLDisplay, EGLSurface, EGLint) { return EGL_TRUE; }
static void EGLAPIENTRY not_called() {}

EGLAPI const char *EGLAPIENTRY eglQueryString(EGLDisplay, EGLint) {
  return g_win.frame_numbers ? "EGL_KHR_mutable_render_buffer EGL_ANDROID_get_frame_timestamps"
                             : "EGL_KHR_mutable_render_buffer";
}
EGLAPI EGLBoolean EGLAPIENTRY eglGetConfigAttrib(EGLDisplay, EGLConfig, EGLint, EGLint *v) {
  *v = EGL_WINDOW_BIT | EGL_MUTABLE_RENDER_BUFFER_BIT_KHR;
  return EGL_TRUE;
}
EGLAPI EGLBoolean EGLAPIENTRY eglSurfaceAttrib(EGLDisplay, EGLSurface, EGLint what, EGLint v) {
  if (what == EGL_RENDER_BUFFER) g_win.wanted = v;
  return EGL_TRUE;
}
EGLAPI EGLBoolean EGLAPIENTRY eglQuerySurface(EGLDisplay, EGLSurface, EGLint, EGLint *v) {
  *v = 100;
  return EGL_TRUE;
}
EGLAPI EGLBoolean EGLAPIENTRY eglQueryContext(EGLDisplay, EGLContext, EGLint, EGLint *v) {
  *v = g_win.buffering;
  return EGL_TRUE;
}
EGLAPI EGLBoolean EGLAPIENTRY eglSwapBuffers(EGLDisplay, EGLSurface) {
  g_win.swap();
  return EGL_TRUE;
}
EGLAPI EGLint EGLAPIENTRY eglGetError(void) { return EGL_SUCCESS; }
EGLAPI __eglMustCastToProperFunctionPointerType EGLAPIENTRY eglGetProcAddress(const char *name) {
  using F = __eglMustCastToProperFunctionPointerType;
  if (!std::strcmp(name, "eglGetNextFrameIdANDROID")) return reinterpret_cast<F>(next_frame_id);
  if (!std::strcmp(name, "eglGetFrameTimestampSupportedANDROID")) return reinterpret_cast<F>(supported);
  return not_called;
}

GL_APICALL void GL_APIENTRY glDisable(GLenum) {}
GL_APICALL void GL_APIENTRY glBindFramebuffer(GLenum, GLuint) {}
GL_APICALL void GL_APIENTRY glViewport(GLint, GLint, GLsizei, GLsizei) {}
GL_APICALL void GL_APIENTRY glClearColor(GLfloat, GLfloat, GLfloat, GLfloat) {}
GL_APICALL void GL_APIENTRY glClear(GLbitfield) { g_win.unsubmitted = true; }
GL_APICALL void GL_APIENTRY glFlush(void) { g_win.flush(); }
GL_APICALL void GL_APIENTRY glFinish(void) { g_win.flush(), g_win.drawn = true; }
GL_APICALL GLsync GL_APIENTRY glFenceSync(GLenum, GLbitfield) { return reinterpret_cast<GLsync>(&g_win); }
GL_APICALL GLenum GL_APIENTRY glClientWaitSync(GLsync, GLbitfield, GLuint64) {
  g_win.unsubmitted = false, g_win.drawn = true;  // to the GPU, and to it alone: nothing is handed over
  return GL_CONDITION_SATISFIED;
}
GL_APICALL void GL_APIENTRY glDeleteSync(GLsync) {}
}

// The window's surface as the screen has it.
struct Shown {
  explicit Shown(Driver d, bool frame_numbers = true) {
    g_win = {};
    g_win.driver = d, g_win.frame_numbers = frame_numbers;
    timing.attach(nullptr, nullptr);
  }
  bool start() { return front.start(nullptr, nullptr, nullptr, nullptr, timing); }
  // A strip, as Screen::present draws one. The frames the compositor got of it.
  int strip() {
    const int before = g_win.frames;
    glClear(GL_COLOR_BUFFER_BIT);
    g_win.drawn = false;
    CHECK(front.on() ? front.present(nullptr, nullptr, timing) : eglSwapBuffers(nullptr, nullptr));
    CHECK(g_win.drawn || !front.on());
    return g_win.frames - before;
  }
  DisplayTiming timing;
  FrontBuffer front;
};

// Every strip gets to the compositor, from the first on, and once: on ANGLE, where a swap after the wait for the GPU has
// nothing left to hand over, and on Adreno, where a flush would hand it over a second time. On the next surface too.
static void every_strip_reaches_the_compositor_once() {
  for (const Driver d : {Driver::EachSwap, Driver::Adreno, Driver::Angle}) {
    Shown s(d);
    for (int surface = 0; surface < 2; surface++) {
      CHECK(s.start());
      CHECK(s.front.on());
      for (int i = 0; i < 100; i++) CHECK(s.strip() == 1);
      CHECK(!s.front.swaps_lost());
      CHECK(s.front.on());
      s.front.leave(nullptr, nullptr);
    }
  }
}

// Where none does, that is found out within the first strips, and front-buffer drawing does not start again: not on the
// next surface, nor the one after.
static void lost_swaps_end_it_for_good() {
  Shown s(Driver::Nothing);
  CHECK(s.start());
  int strips = 0;
  for (; !s.front.swaps_lost() && strips < 100; strips++) CHECK(s.strip() == 0);
  CHECK(strips == 8);
  s.front.leave(nullptr, nullptr);
  CHECK(!s.front.on());
  CHECK(g_win.buffering == EGL_BACK_BUFFER);
  for (int surface = 0; surface < 2; surface++) {
    CHECK(!s.start());
    CHECK(!s.front.on());
    CHECK(g_win.buffering == EGL_BACK_BUFFER);
    CHECK(s.strip() == 1);
    s.front.stop();
  }
}

// Where whether they reach it cannot be told, it is not begun.
static void not_begun_where_swaps_cannot_be_checked() {
  Shown s(Driver::EachSwap, false);
  CHECK(!s.start());
  CHECK(!s.front.on());
  CHECK(g_win.buffering == EGL_BACK_BUFFER);
}

int main(int argc, char **argv) {
  static const TestCase cases[] = {
      KP_CASE(every_strip_reaches_the_compositor_once),
      KP_CASE(lost_swaps_end_it_for_good),
      KP_CASE(not_begun_where_swaps_cannot_be_checked),
  };
  run_cases(cases, argc, argv);
  std::printf("kp_front_buffer_tests: %d checks, %d failed\n", g_checks, g_failed);
  return g_failed ? 1 : 0;
}
