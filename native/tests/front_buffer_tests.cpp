// kp_front_buffer_tests: front-buffer drawing (render/front_buffer.h) on the ways EGL drivers take a single-buffered
// swap, and the app's screen (render/screen.h) on a window whose swaps fail (ctest: a case each). EGL and OpenGL ES here
// are the test's own: the few calls these make, on one window whose queue counts the frames it is given.
#include <EGL/egl.h>
#include <EGL/eglext.h>
#include <GLES3/gl3.h>

#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <memory>
#include <thread>
#include <utility>

#include "../render/display_timing.h"
#include "../render/front_buffer.h"
#include "../render/screen.h"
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

// (Atomic: what a case looks at or changes while a Screen's thread draws.)
static struct Window {
  Driver driver = Driver::EachSwap;
  bool frame_numbers = true;  // EGL_ANDROID_get_frame_timestamps
  std::atomic<EGLint> buffering = EGL_BACK_BUFFER;
  EGLint wanted = EGL_BACK_BUFFER;
  bool unsubmitted = false;  // drawn, and not with the GPU yet
  bool drawn = false;        // ... and done by the GPU: it has been waited for
  std::atomic<int> frames = 0;  // handed to the compositor

  // What Android wants the window's buffers to be (their size, format, usage). Another buffer is made where that has
  // changed, but never in place of the shared one: swaps fail then, until the surface goes (BufferQueueProducer's
  // dequeueBuffer, "cannot re-allocate a shared buffer", and disconnect).
  std::atomic<int> shape = 1;
  int shared = 0;  // the shared buffer's (0: there is none)
  // That it has a shared one is the window's to know, not the surface's: the next surface finds it so (seen on an LG G7)
  // unless the last one took it back (FrontBuffer::leave), and the first buffer it draws on is then the shared one.
  std::atomic<bool> shared_mode = false;
  std::atomic<bool> found_shared = false;  // the last surface did

  std::atomic<bool> refuses = false;       // every swap fails, whatever the surface
  std::atomic<bool> refuses_single = false;  // ... only those of a surface that is single-buffered, or is to be
  std::atomic<int> refuse_next = 0;        // ... only so many to come
  std::atomic<bool> context_lost = false;  // the GPU was reset: so they do until there is another context
  std::atomic<int> no_surface = 0;         // so many surfaces to come cannot be made
  std::atomic<int> no_renderer = 0;        // on so many to come the renderer does not start
  EGLint error = EGL_SUCCESS;
  std::atomic<int> surfaces = 0;  // asked for so far
  std::atomic<int> pictures = 0;  // handed over on the last one: what VideoRenderer::draw drew
  bool picture = false;           // ... drawn, and not handed over yet
  std::atomic<int> references = 0;

  void hand_over() {
    frames++, unsubmitted = false;
    if (std::exchange(picture, false)) pictures++;
  }
  void flush() {
    if (buffering == EGL_SINGLE_BUFFER && (driver == Driver::Angle || driver == Driver::Adreno) && unsubmitted) hand_over();
    unsubmitted = false;
  }
  bool refused() {
    if (refuse_next > 0) return refuse_next--, true;
    const bool single = buffering == EGL_SINGLE_BUFFER || wanted == EGL_SINGLE_BUFFER;
    return refuses || (refuses_single && single) || (shared && shared != shape);
  }
  bool swap() {
    if (shared_mode && !shared) shared = shape;
    error = context_lost ? EGL_CONTEXT_LOST : refused() ? EGL_BAD_SURFACE : EGL_SUCCESS;
    if (error != EGL_SUCCESS) return false;
    if (wanted != buffering) {
      hand_over(), buffering = wanted;
      shared_mode = wanted == EGL_SINGLE_BUFFER;
      shared = shared_mode ? shape.load() : 0;
    } else if (buffering == EGL_BACK_BUFFER) {
      hand_over();
    } else if (driver == Driver::EachSwap || driver == Driver::Adreno) {
      hand_over();
    } else {
      flush();
    }
    return true;
  }
  // The surface's end, and the start of another: the queue has no buffer left of the last one's, but its mode.
  void new_surface() {
    buffering = wanted = EGL_BACK_BUFFER, shared = 0, picture = false, pictures = 0;
    found_shared = shared_mode.load();
  }
} g_win;
static void new_window() { std::destroy_at(&g_win), std::construct_at(&g_win); }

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
EGLAPI EGLBoolean EGLAPIENTRY eglGetConfigAttrib(EGLDisplay, EGLConfig, EGLint what, EGLint *v) {
  const bool colour = what == EGL_RED_SIZE || what == EGL_GREEN_SIZE || what == EGL_BLUE_SIZE;
  *v = what == EGL_SURFACE_TYPE ? EGL_WINDOW_BIT | EGL_MUTABLE_RENDER_BUFFER_BIT_KHR : colour ? 8 : 0;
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
EGLAPI EGLBoolean EGLAPIENTRY eglSwapBuffers(EGLDisplay, EGLSurface) { return g_win.swap(); }
EGLAPI EGLint EGLAPIENTRY eglGetError(void) { return std::exchange(g_win.error, EGL_SUCCESS); }
EGLAPI EGLDisplay EGLAPIENTRY eglGetDisplay(EGLNativeDisplayType) { return &g_win; }
EGLAPI EGLBoolean EGLAPIENTRY eglInitialize(EGLDisplay, EGLint *, EGLint *) { return EGL_TRUE; }
EGLAPI EGLBoolean EGLAPIENTRY eglTerminate(EGLDisplay) { return EGL_TRUE; }
EGLAPI EGLBoolean EGLAPIENTRY eglChooseConfig(EGLDisplay, const EGLint *, EGLConfig *configs, EGLint, EGLint *n) {
  if (configs) *configs = &g_win;
  *n = 1;
  return EGL_TRUE;
}
EGLAPI EGLContext EGLAPIENTRY eglCreateContext(EGLDisplay, EGLConfig, EGLContext, const EGLint *) {
  g_win.context_lost = false;
  return &g_win;
}
EGLAPI EGLBoolean EGLAPIENTRY eglDestroyContext(EGLDisplay, EGLContext) { return EGL_TRUE; }
EGLAPI EGLBoolean EGLAPIENTRY eglMakeCurrent(EGLDisplay, EGLSurface, EGLSurface, EGLContext) { return EGL_TRUE; }
EGLAPI EGLSurface EGLAPIENTRY eglCreateWindowSurface(EGLDisplay, EGLConfig, EGLNativeWindowType, const EGLint *) {
  g_win.new_surface();
  g_win.surfaces++;
  if (g_win.no_surface == 0) return &g_win;
  g_win.no_surface--, g_win.error = EGL_BAD_ALLOC;
  return EGL_NO_SURFACE;
}
EGLAPI EGLBoolean EGLAPIENTRY eglDestroySurface(EGLDisplay, EGLSurface) { return EGL_TRUE; }
EGLAPI EGLBoolean EGLAPIENTRY eglSwapInterval(EGLDisplay, EGLint) { return EGL_TRUE; }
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
GL_APICALL const GLubyte *GL_APIENTRY glGetString(GLenum) { return reinterpret_cast<const GLubyte *>("the test's"); }

void ANativeWindow_acquire(ANativeWindow *) { g_win.references++; }
void ANativeWindow_release(ANativeWindow *) { g_win.references--; }
int32_t ANativeWindow_setBuffersGeometry(ANativeWindow *, int32_t, int32_t, int32_t) { return 0; }
}

// What the screen has besides, in place of render/video_renderer.cpp, jni/dvr.cpp and radio/thread_placement.cpp.
namespace kp {
bool VideoRenderer::init() {
  if (g_win.no_renderer == 0) return true;
  g_win.no_renderer--;
  return false;
}
void VideoRenderer::destroy(bool) {}
void VideoRenderer::upload(const uint8_t *, int, int, int, int) {}
void VideoRenderer::clear() {}
void VideoRenderer::draw(unsigned, int, int, const ViewOpts &, const Scene &) { g_win.unsubmitted = g_win.picture = true; }
bool VideoRenderer::draw_band(unsigned, int, int, const ViewOpts &, const Scene &, int, int) { return false; }
void dvr_screen_context(EGLContext) {}
void dvr_presented(VideoRenderer &, const ShownCopies &) {}
void DrawingThreads::look(int) {}
}  // namespace kp

// The window's surface as the screen has it.
struct Shown {
  explicit Shown(Driver d, bool frame_numbers = true) {
    new_window();
    g_win.driver = d, g_win.frame_numbers = frame_numbers;
    timing.attach(nullptr, nullptr);
  }
  // The surface is good, and front-buffer drawing on.
  bool start() { return front.start(nullptr, nullptr, nullptr, nullptr, timing) && front.on(); }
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

// The app's screen on the window, with Vsync off.
struct OnScreen {
  OnScreen() { screen.set_strips(true); }
  ~OnScreen() {
    screen.set_window(nullptr);
    CHECK(g_win.references == 0);
  }
  void take_window() {
    g_win.references++;
    screen.set_window(reinterpret_cast<ANativeWindow *>(&g_win));
  }
  template <class What>
  static bool within(double s, What what) {
    const auto end = std::chrono::steady_clock::now() + std::chrono::duration<double>(s);
    while (!what() && std::chrono::steady_clock::now() < end) std::this_thread::sleep_for(std::chrono::milliseconds(1));
    return what();
  }
  // A picture has gone up on the surface the window has now, which is its nth or a later one.
  static bool shows(int nth) {
    return within(2, [nth] { return g_win.surfaces >= nth && g_win.pictures > 0; });
  }
  // ... and so has what the screen draws of itself, its fades: from here on it draws only when it is asked to.
  static bool still(int nth) {
    if (!shows(nth)) return false;
    for (int was = -1; was != g_win.frames;) {
      was = g_win.frames;
      std::this_thread::sleep_for(std::chrono::milliseconds(100));
    }
    return true;
  }
  struct Fresh {
    Fresh() { new_window(); }
  } fresh;
  Screen screen{[] { return -1; }};
};

// The window's buffers are to be otherwise, and the shared one is refused from then on: the screen is up again on another
// surface, front-buffer drawing with it, after the one redraw that found out.
static void a_refused_shared_buffer_is_replaced() {
  OnScreen s;
  s.take_window();
  CHECK(OnScreen::still(1));
  for (int turn = 2; turn <= 3; turn++) {
    const int next = g_win.surfaces + 1;
    g_win.shape = turn;
    s.screen.redraw();
    CHECK(OnScreen::still(next));
    CHECK(g_win.buffering == EGL_SINGLE_BUFFER);
  }
}

// A swap fails and the ones after it would not: the window is taken out of shared-buffer mode before its next surface.
static void a_failed_surface_leaves_no_shared_mode() {
  OnScreen s;
  s.take_window();
  CHECK(OnScreen::still(1));
  CHECK(g_win.shared_mode);
  g_win.refuse_next = 1;
  s.screen.redraw();
  CHECK(OnScreen::still(2));
  CHECK(!g_win.found_shared);
  CHECK(g_win.buffering == EGL_SINGLE_BUFFER);
}

// A surface's first swap, the one that makes it single-buffered, fails: that surface is not drawn on as if it were double-
// buffered, the next one has front-buffer drawing.
static void a_surface_whose_first_swap_fails_is_replaced() {
  OnScreen s;
  g_win.refuse_next = 1;
  s.take_window();
  CHECK(OnScreen::still(2));
  CHECK(g_win.surfaces == 2);
  CHECK(!g_win.found_shared);
  CHECK(g_win.buffering == EGL_SINGLE_BUFFER);
  s.screen.set_strips(false);  // Vsync on: off again, the window's mode too
  CHECK(OnScreen::still(3));
  CHECK(!g_win.found_shared && !g_win.shared_mode);
}

// Every surface with front-buffer drawing is refused, none without it: after a few the picture is up without. The next
// window has it again.
static void front_buffer_drawing_is_given_up_where_its_surfaces_fail() {
  OnScreen s;
  g_win.refuses_single = true;
  s.take_window();
  CHECK(OnScreen::still(4));
  CHECK(g_win.surfaces == 4);
  CHECK(g_win.buffering == EGL_BACK_BUFFER);
  g_win.refuses_single = false;
  s.screen.redraw();
  CHECK(OnScreen::still(4));
  CHECK(g_win.surfaces == 4);
  s.screen.set_window(nullptr);
  s.take_window();
  CHECK(OnScreen::still(5));
  CHECK(g_win.buffering == EGL_SINGLE_BUFFER);
}

// Surfaces that could not be made say nothing of front-buffer drawing: it is on once there is one.
static void failures_without_it_do_not_give_it_up() {
  OnScreen s;
  g_win.no_surface = 3;
  s.take_window();
  CHECK(OnScreen::still(4));
  CHECK(g_win.buffering == EGL_SINGLE_BUFFER);
}

// The renderer did not start: the same as a surface that could not be made.
static void a_renderer_that_did_not_start_is_started_again() {
  OnScreen s;
  g_win.no_renderer = 2;
  s.take_window();
  CHECK(OnScreen::shows(3));
}

// The GPU was reset: the same, on another context.
static void a_lost_context_is_replaced() {
  OnScreen s;
  s.take_window();
  CHECK(OnScreen::still(1));
  g_win.context_lost = true;
  s.screen.redraw();
  CHECK(OnScreen::shows(2));
  CHECK(!g_win.context_lost);
}

// A window that could not be given a surface gets one later, with nothing else asking for it.
static void a_window_without_a_surface_gets_one() {
  OnScreen s;
  g_win.no_surface = 2;
  s.take_window();
  CHECK(OnScreen::shows(3));
}

// Vsync switched on and off again: another surface each time, drawn on without being asked.
static void vsync_is_switched_live() {
  OnScreen s;
  s.take_window();
  CHECK(OnScreen::still(1));
  for (const bool strips : {false, true}) {
    const int next = g_win.surfaces + 1;
    s.screen.set_strips(strips);
    CHECK(OnScreen::still(next));
    CHECK(g_win.buffering == (strips ? EGL_SINGLE_BUFFER : EGL_BACK_BUFFER));
    CHECK(g_win.shared_mode == strips && !g_win.found_shared);
  }
}

// A driver whose single-buffered swaps do nothing: the screen finds out and is up without them.
static void lost_swaps_leave_the_screen_double_buffered() {
  OnScreen s;
  g_win.driver = Driver::Nothing;
  s.take_window();
  CHECK(OnScreen::shows(2));
  CHECK(g_win.buffering == EGL_BACK_BUFFER);
}

// Where every surface fails, they are not made one after the other as fast as strips come, and the app does not wait for
// its window to be let go of. Once they work the picture is back by itself.
static void surfaces_that_keep_failing_are_not_hurried() {
  OnScreen s;
  g_win.refuses = true;
  s.take_window();
  for (int i = 0; i < 700; i++) {
    s.screen.redraw();
    std::this_thread::sleep_for(std::chrono::milliseconds(1));
  }
  CHECK(g_win.surfaces >= 2 && g_win.surfaces <= 6);
  const auto t = std::chrono::steady_clock::now();
  s.screen.set_window(nullptr);
  CHECK(std::chrono::steady_clock::now() - t < std::chrono::milliseconds(500));
  s.take_window();
  g_win.refuses = false;
  CHECK(OnScreen::shows(1));
}

int main(int argc, char **argv) {
  static const TestCase cases[] = {
      KP_CASE(every_strip_reaches_the_compositor_once),
      KP_CASE(lost_swaps_end_it_for_good),
      KP_CASE(not_begun_where_swaps_cannot_be_checked),
      KP_CASE(a_refused_shared_buffer_is_replaced),
      KP_CASE(a_failed_surface_leaves_no_shared_mode),
      KP_CASE(a_surface_whose_first_swap_fails_is_replaced),
      KP_CASE(front_buffer_drawing_is_given_up_where_its_surfaces_fail),
      KP_CASE(failures_without_it_do_not_give_it_up),
      KP_CASE(a_renderer_that_did_not_start_is_started_again),
      KP_CASE(a_lost_context_is_replaced),
      KP_CASE(a_window_without_a_surface_gets_one),
      KP_CASE(vsync_is_switched_live),
      KP_CASE(lost_swaps_leave_the_screen_double_buffered),
      KP_CASE(surfaces_that_keep_failing_are_not_hurried),
  };
  run_cases(cases, argc, argv);
  std::printf("kp_front_buffer_tests: %d checks, %d failed\n", g_checks, g_failed);
  return g_failed ? 1 : 0;
}
