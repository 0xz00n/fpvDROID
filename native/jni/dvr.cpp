// Android DVR input. The activity owns a Session until both codec workers finish. Only the input worker
// touches EGL; it has its own context, texture and codec Surface, independent of Screen's render thread.
#include "dvr.h"
#include "dvr_queue.h"
#include "video_renderer.h"
#include <EGL/egl.h>
#include <EGL/eglext.h>
#include <GLES3/gl3.h>
#include <android/native_window_jni.h>
#include <jni.h>
#include <algorithm>
#include <memory>
#include <mutex>

namespace {
struct Session {
  explicit Session(int h) : height(h), queue(720, h) {}
  int height;
  kp::DvrQueue queue;
  EGLDisplay display = EGL_NO_DISPLAY;
  EGLContext context = EGL_NO_CONTEXT;
  EGLSurface surface = EGL_NO_SURFACE;
  ANativeWindow *window = nullptr;
  PFNEGLPRESENTATIONTIMEANDROIDPROC timestamp = nullptr;
  GLuint texture = 0, framebuffer = 0;
  kp::VideoRenderer upscaler;
  bool bicubic = false;
  EGLint out_w = 0, out_h = 0;
  int64_t first_ns = -1, pts_ns = -1000;

  bool open(JNIEnv *env, jobject target, bool upscale) {
    window = ANativeWindow_fromSurface(env, target);
    EGLDisplay d = eglGetDisplay(EGL_DEFAULT_DISPLAY);
    if (!window || d == EGL_NO_DISPLAY || !eglInitialize(d, nullptr, nullptr)) return false;
    display = d;
    const EGLint attrs[] = {EGL_SURFACE_TYPE, EGL_WINDOW_BIT, EGL_RENDERABLE_TYPE, EGL_OPENGL_ES3_BIT_KHR,
        EGL_RED_SIZE, 8, EGL_GREEN_SIZE, 8, EGL_BLUE_SIZE, 8, EGL_RECORDABLE_ANDROID, EGL_TRUE, EGL_NONE};
    EGLConfig config;
    EGLint count;
    if (!eglChooseConfig(d, attrs, &config, 1, &count) || !count) return false;
    const EGLint version[] = {EGL_CONTEXT_CLIENT_VERSION, 3, EGL_NONE};
    context = eglCreateContext(d, config, EGL_NO_CONTEXT, version);
    surface = eglCreateWindowSurface(d, config, window, nullptr);
    if (surface == EGL_NO_SURFACE || context == EGL_NO_CONTEXT || !eglMakeCurrent(d, surface, surface, context))
      return false;
    timestamp = reinterpret_cast<PFNEGLPRESENTATIONTIMEANDROIDPROC>(eglGetProcAddress("eglPresentationTimeANDROID"));
    if (!timestamp || !eglQuerySurface(d, surface, EGL_WIDTH, &out_w) ||
        !eglQuerySurface(d, surface, EGL_HEIGHT, &out_h)) return false;
    // Allocate only the selected path in this worker's private EGL context. The preview and the DVR
    // share shader source, while each owns the texture and program it uses to draw a frame.
    bicubic = upscale;
    if (bicubic) return upscaler.init() && glGetError() == GL_NO_ERROR;
    glGenTextures(1, &texture);
    glBindTexture(GL_TEXTURE_2D, texture);
    glTexStorage2D(GL_TEXTURE_2D, 1, GL_RGBA8, 720, height);
    glGenFramebuffers(1, &framebuffer);
    glBindFramebuffer(GL_READ_FRAMEBUFFER, framebuffer);
    glFramebufferTexture2D(GL_READ_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, texture, 0);
    return glCheckFramebufferStatus(GL_READ_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE && glGetError() == GL_NO_ERROR;
  }

  bool submit(const kp::DvrQueue::Picture &p) {
    if (bicubic) {
      upscaler.upload(p.rgbx.data(), 720, height);
      upscaler.draw_upscaled(0, out_w, out_h);
    } else {
      glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, 720, height, GL_RGBA, GL_UNSIGNED_BYTE, p.rgbx.data());
      // Default only needs a bilinear blit to square pixels. Reverse the destination rows so the
      // decoder's first row appears at the top, just as it does in the shader path.
      glBlitFramebuffer(0, 0, 720, height, 0, out_h, out_w, 0, GL_COLOR_BUFFER_BIT, GL_LINEAR);
    }
    if (first_ns < 0) first_ns = p.captured_ns;
    pts_ns = std::max<int64_t>(pts_ns + 1000, p.captured_ns - first_ns);
    return glGetError() == GL_NO_ERROR && timestamp(display, surface, pts_ns) && eglSwapBuffers(display, surface);
  }

  void close_surface() {
    if (display != EGL_NO_DISPLAY) {
      eglMakeCurrent(display, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
      if (surface != EGL_NO_SURFACE) eglDestroySurface(display, surface);
      if (context != EGL_NO_CONTEXT) eglDestroyContext(display, context);  // also frees our unshared GL objects
      eglTerminate(display);
      eglReleaseThread();
    }
    if (window) ANativeWindow_release(window);
  }
};

// Only attaching/detaching takes this mutex on a control thread. The decoder's try-lock can never hold
// up live video. Detach waits out the last strip copy before the activity can dispose of this session.
std::mutex gate;
std::atomic<Session *> active{nullptr};
Session *session(jlong handle) { return reinterpret_cast<Session *>(handle); }
}

void kp::offer_dvr(const Frame &f) {
  if (!active.load(std::memory_order_relaxed)) return;
  std::unique_lock l(gate, std::try_to_lock);
  if (l.owns_lock()) {
    if (auto *s = active.load(std::memory_order_relaxed)) s->queue.offer(f);
  }
}

extern "C" {
JNIEXPORT jlong JNICALL Java_com_fpvdroid_app_DvrInput_begin(JNIEnv *, jobject, jint height) {
  if (height != 484 && height != 576) return 0;
  try {
    auto s = std::make_unique<Session>(height);
    std::lock_guard l(gate);
    if (active.load()) return 0;
    active.store(s.get());
    return reinterpret_cast<jlong>(s.release());
  } catch (const std::bad_alloc &) { return 0; }
}
JNIEXPORT void JNICALL Java_com_fpvdroid_app_DvrInput_detach(JNIEnv *, jobject, jlong handle) {
  std::lock_guard l(gate);
  if (active.load() == session(handle)) active.store(nullptr);
}
JNIEXPORT jboolean JNICALL Java_com_fpvdroid_app_DvrInput_openSurface(JNIEnv *env, jobject, jlong h, jobject surface,
                                                                     jboolean bicubic) {
  return session(h)->open(env, surface, bicubic == JNI_TRUE);
}
JNIEXPORT jint JNICALL Java_com_fpvdroid_app_DvrInput_draw(JNIEnv *, jobject, jlong h) {
  auto &s = *session(h);
  if (const auto *p = s.queue.front()) {
    const bool ok = s.submit(*p);
    s.queue.release();
    return ok ? 1 : -1;
  }
  return s.queue.changed.load() ? -2 : 0;
}
JNIEXPORT void JNICALL Java_com_fpvdroid_app_DvrInput_closeSurface(JNIEnv *, jobject, jlong h) {
  session(h)->close_surface();
}
JNIEXPORT jint JNICALL Java_com_fpvdroid_app_DvrInput_dispose(JNIEnv *, jobject, jlong h) {
  std::unique_ptr<Session> s(session(h));  // detached, both workers have returned
  return static_cast<jint>(s->queue.dropped.load());
}
}
