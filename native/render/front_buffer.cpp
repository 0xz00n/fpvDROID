// fpvDROID screen: front-buffer drawing. See front_buffer.h.
#include "front_buffer.h"

#include <EGL/eglext.h>
#include <GLES3/gl3.h>

#include <algorithm>

#include "display_timing.h"
#include "egl_ext.h"
#include "log.h"

namespace kp {

namespace {
constexpr char kMutable[] = "EGL_KHR_mutable_render_buffer";
constexpr GLuint64 kDrawnWaitNs = 20'000'000;  // a GPU that takes longer over a strip is not waited for

void wait_drawn() {
  GLsync s = glFenceSync(GL_SYNC_GPU_COMMANDS_COMPLETE, 0);
  if (!s) return glFinish();
  glClientWaitSync(s, GL_SYNC_FLUSH_COMMANDS_BIT, kDrawnWaitNs);
  glDeleteSync(s);
}
}  // namespace

bool FrontBuffer::config_can(EGLDisplay dpy, EGLConfig cfg) {
  EGLint type = 0;
  return eglGetConfigAttrib(dpy, cfg, EGL_SURFACE_TYPE, &type) && (type & EGL_MUTABLE_RENDER_BUFFER_BIT_KHR);
}

bool FrontBuffer::available(EGLDisplay dpy) { return egl_has(dpy, kMutable); }

bool FrontBuffer::start(EGLDisplay dpy, EGLSurface surf, EGLContext ctx, EGLConfig cfg, const DisplayTiming &timing) {
  stop();
  const char *why = !available(dpy)              ? "EGL has no EGL_KHR_mutable_render_buffer"
                    : !config_can(dpy, cfg)      ? "the EGL config cannot be single-buffered"
                    : _lost                      ? "its swaps do not reach the compositor"
                    : _given_up                  ? "its surfaces keep failing"
                    : timing.frame_number() == 0 ? "whether its swaps reach the compositor cannot be seen"
                                                 : nullptr;
  if (why) {
    KP_LOGI("screen: no front-buffer drawing (%s): strips go up once a refresh", why);
    return true;
  }
  if (!eglSurfaceAttrib(dpy, surf, EGL_RENDER_BUFFER, EGL_SINGLE_BUFFER)) {
    KP_LOGW("screen: front-buffer drawing: the surface cannot be single-buffered (0x%x)", eglGetError());
    return true;
  }
  // single-buffered from the next swap on: of a black screen (if it fails, leave() has that to take back)
  _on = true;
  EGLint w = 0, h = 0;
  eglQuerySurface(dpy, surf, EGL_WIDTH, &w);
  eglQuerySurface(dpy, surf, EGL_HEIGHT, &h);
  glDisable(GL_SCISSOR_TEST);
  glBindFramebuffer(GL_FRAMEBUFFER, 0);
  glViewport(0, 0, std::max(w, 1), std::max(h, 1));
  glClearColor(0, 0, 0, 1);
  glClear(GL_COLOR_BUFFER_BIT);
  if (!eglSwapBuffers(dpy, surf)) return false;
  EGLint buffer = 0;
  eglQueryContext(dpy, ctx, EGL_RENDER_BUFFER, &buffer);
  _on = buffer == EGL_SINGLE_BUFFER;
  KP_LOGI("screen: front-buffer drawing %s", _on ? "on" : "not on: the surface stayed double-buffered");
  if (_on) {  // from here on each swap should move the window's frame number on: see that it does
    _frame0 = timing.frame_number();
    _unchecked = kChecks;
  }
  return true;
}

void FrontBuffer::leave(EGLDisplay dpy, EGLSurface surf) {
  if (!_on) return;
  eglSurfaceAttrib(dpy, surf, EGL_RENDER_BUFFER, EGL_BACK_BUFFER);
  const bool off = eglSwapBuffers(dpy, surf);  // double-buffered from this swap on
  KP_LOGI("screen: front-buffer drawing off%s", off ? "" : " with its surface: the window may stay in shared-buffer mode");
  stop();
}

bool FrontBuffer::present(EGLDisplay dpy, EGLSurface surf, const DisplayTiming &timing) {
  if (!eglSwapBuffers(dpy, surf)) return false;  // (before the wait: front_buffer.h says why)
  wait_drawn();
  check(timing);
  return true;
}

void FrontBuffer::check(const DisplayTiming &timing) {
  if (_unchecked == 0) return;
  const uint64_t f = timing.frame_number();
  if (f != 0 && f != _frame0) {
    _unchecked = 0;
    KP_LOGI("screen: front-buffer drawing: each swap goes to the compositor");
  } else if (--_unchecked == 0) {
    _lost = true;
    KP_LOGW("screen: front-buffer drawing: %d swaps did not reach the compositor (next frame %llu)", kChecks,
            static_cast<unsigned long long>(f));
  }
}

}  // namespace kp
