// Android DVR input. The activity owns a Session until both codec workers finish. Only the input worker
// touches the codec EGL surface, in a context of its own: it uploads each picture the decoder handed over and
// draws it into the encoder's surface. The screen's thread does nothing for it.
#include "dvr.h"
#include "dvr_queue.h"
#include "dvr_resample.h"
#include "log.h"
#include "thread_placement.h"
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
  GLuint texture = 0;
  kp::DvrResample resample;
  bool detached = false;  // under gate: stopped; a surface that opens after this takes no pictures
  unsigned uploaded = 0;
  EGLint out_w = 0, out_h = 0;
  int64_t first_ns = -1, pts_ns = -1000;

  bool open(JNIEnv *env, jobject target, int output_width, int output_height) {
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
    if (out_w != output_width || out_h != output_height || (out_h != height && !(height == 484 && out_h == 480)))
      return false;
    // The 480-line NTSC raster leaves out the outermost two rows at each edge.
    if (!resample.init(720, (height - out_h) / 2, out_w, out_h)) return false;
    glGenTextures(1, &texture);
    glBindTexture(GL_TEXTURE_2D, texture);  // stays bound: draw() uploads into it
    glTexStorage2D(GL_TEXTURE_2D, 1, GL_RGBA8, 720, height);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    // Exercise the actual draw path before accepting the codec. Without a swap this trial does
    // not queue a sample or introduce a blank first frame.
    resample.draw();
    return glGetError() == GL_NO_ERROR;
  }

  // The picture in front of the queue into the encoder, or 0 when there is none: -2 the queue emptied after the
  // video standard changed, -1 a graphics error. The decoder's buffer stays this thread's until release();
  // glTexSubImage2D has copied it out by the time it returns.
  int draw() {
    // The standard-change flag is published after the final old-format picture. Read it first
    // so a transition racing an empty poll cannot hide that last picture.
    const bool changed = queue.changed.load(std::memory_order_acquire);
    const auto *p = queue.front();
    if (!p) return changed ? -2 : 0;
    glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, 720, height, GL_RGBA, GL_UNSIGNED_BYTE, p->rgbx->data());
    ++uploaded;
    resample.draw();
    if (first_ns < 0) first_ns = p->captured_ns;
    pts_ns = std::max<int64_t>(pts_ns + 1000, p->captured_ns - first_ns);
    const bool ok = glGetError() == GL_NO_ERROR && timestamp(display, surface, pts_ns) && eglSwapBuffers(display, surface);
    queue.release();
    return ok ? 1 : -1;
  }

  // The input worker after a draw() of 0: asleep until the decoder offers a picture or detach, at the latest a
  // tenth of a second on (a feed that has stopped still finds the end of the clip).
  void await() { queue.wait_until(std::chrono::steady_clock::now() + std::chrono::milliseconds(100)); }

  void close_surface() {
    if (display != EGL_NO_DISPLAY) {
      if (context != EGL_NO_CONTEXT && eglGetCurrentContext() == context) {
        resample.destroy();
        if (texture) glDeleteTextures(1, &texture);
      }
      eglMakeCurrent(display, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
      if (surface != EGL_NO_SURFACE) eglDestroySurface(display, surface);
      if (context != EGL_NO_CONTEXT) eglDestroyContext(display, context);
      eglTerminate(display);
      eglReleaseThread();
    }
    if (window) ANativeWindow_release(window);
    if (uploaded) KP_LOGI("DVR input: %u pictures, %.1f MiB uploaded", uploaded, uploaded * height * 720.0 * 4 / (1024 * 1024));
    display = EGL_NO_DISPLAY;
    context = EGL_NO_CONTEXT;
    surface = EGL_NO_SURFACE;
    window = nullptr;
    texture = 0;
  }
};

// Only attaching/detaching takes this mutex on a control thread. The decoder's try-lock can never hold
// up live video. Detach waits out the last buffer exchange before the activity can dispose of this session.
// A session is attached when its encoder's surface has opened, not at begin(): opening the MediaStore file and
// starting the codec take a while, and pictures offered before then would only fill the queue and count as drops.
std::mutex gate;
std::atomic<Session *> active{nullptr};
Session *session(jlong handle) { return reinterpret_cast<Session *>(handle); }
}

bool kp::dvr_recording() { return active.load(std::memory_order_relaxed) != nullptr; }

void kp::offer_dvr(const Frame &f) {
  std::unique_lock l(gate, std::try_to_lock);
  if (l.owns_lock()) {
    if (auto *s = active.load(std::memory_order_relaxed)) s->queue.offer(f);
  }
}

extern "C" {
JNIEXPORT jlong JNICALL Java_com_fpvdroid_app_DvrInput_begin(JNIEnv *, jobject, jint height) {
  if (height != 484 && height != 576) return 0;
  try {
    return reinterpret_cast<jlong>(new Session(height));
  } catch (const std::bad_alloc &) { return 0; }
}
JNIEXPORT void JNICALL Java_com_fpvdroid_app_DvrInput_detach(JNIEnv *, jobject, jlong handle) {
  std::lock_guard l(gate);
  session(handle)->detached = true;
  if (active.load() == session(handle)) active.store(nullptr);
  session(handle)->queue.wake();  // a finishing worker drains what is queued without waiting out its sleep
}
JNIEXPORT jboolean JNICALL Java_com_fpvdroid_app_DvrInput_openSurface(JNIEnv *env, jobject, jlong h, jobject surface,
                                                                     jint width, jint height) {
  Session *s = session(h);
  if (!s->open(env, surface, width, height)) return false;
  std::lock_guard l(gate);
  if (!s->detached && !active.load()) active.store(s);
  return true;
}
JNIEXPORT jint JNICALL Java_com_fpvdroid_app_DvrInput_draw(JNIEnv *, jobject, jlong h) { return session(h)->draw(); }
JNIEXPORT void JNICALL Java_com_fpvdroid_app_DvrInput_await(JNIEnv *, jobject, jlong h) { session(h)->await(); }
JNIEXPORT void JNICALL Java_com_fpvdroid_app_DvrInput_calmThread(JNIEnv *env, jobject, jstring what) {
  const char *name = env->GetStringUTFChars(what, nullptr);
  kp::calm_thread(name ? name : "dvr");
  if (name) env->ReleaseStringUTFChars(what, name);
}
JNIEXPORT void JNICALL Java_com_fpvdroid_app_DvrInput_closeSurface(JNIEnv *, jobject, jlong h) {
  session(h)->close_surface();
}
JNIEXPORT jint JNICALL Java_com_fpvdroid_app_DvrInput_dispose(JNIEnv *, jobject, jlong h) {
  std::unique_ptr<Session> s(session(h));  // detached, both workers have returned
  return static_cast<jint>(s->queue.dropped.load());
}
}
