// Android DVR input. The activity owns a Session until both codec workers finish. The decoder keeps each picture
// shown in the session's queue (keep_dvr_picture, the Radio's PictureKeeper). The input worker, alone with the codec's
// EGL surface in a context of its own, uploads each picture and draws it resized into the encoder (Session::run);
// the screen's thread does nothing for it. A clip ends at detach: the app's Stop, or end_dvr_clip when the picture
// goes elsewhere; or when the video standard changes (DvrQueue::changed). Either way its queue is drawn out first.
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
#include <chrono>
#include <memory>
#include <mutex>

namespace {
using Clock = std::chrono::steady_clock;
constexpr int kWidth = kp::DecoderOpts{}.width;  // the decoder's samples a line: every analog picture's width

struct Session {
  explicit Session(int h) : height(h), queue(kWidth, h) {}
  const int height;
  kp::DvrQueue queue;
  std::atomic<bool> detached{false};  // set under gate; no picture comes after it
  EGLDisplay display = EGL_NO_DISPLAY;
  EGLContext context = EGL_NO_CONTEXT;
  EGLSurface surface = EGL_NO_SURFACE;
  ANativeWindow *window = nullptr;
  PFNEGLPRESENTATIONTIMEANDROIDPROC timestamp = nullptr;
  GLuint texture = 0;
  kp::DvrResample resample;
  kp::CoreKeeper cores;  // the input worker's: on the slow cores (kp::calm_thread)
  unsigned uploaded = 0;
  int64_t first_ns = -1, pts_ns = -1000;

  // On the input worker: its EGL context on the encoder's surface, out_w x out_h. A raster of fewer lines than the
  // decoder's (NTSC's 480, for encoders that take only multiples of 16) leaves out as many at the top as at the
  // bottom. False: the surface cannot be drawn to (close_surface() lets go of what was made).
  bool open(JNIEnv *env, jobject target, int out_w, int out_h) {
    cores = kp::calm_thread("DVR input");  // (ART gives a Java thread its own priority at its start, whatever its starter's)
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
    EGLint w = 0, h = 0;
    if (!timestamp || !eglQuerySurface(d, surface, EGL_WIDTH, &w) || !eglQuerySurface(d, surface, EGL_HEIGHT, &h))
      return false;
    if (w != out_w || h != out_h || h < 1 || h > height || (height - h) % 2) return false;
    if (!resample.init(kWidth, (height - h) / 2, w, h)) return false;
    glGenTextures(1, &texture);
    glBindTexture(GL_TEXTURE_2D, texture);  // stays bound: draw() uploads into it
    glTexStorage2D(GL_TEXTURE_2D, 1, GL_RGBA8, kWidth, height);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    // The draw tried once before the codec is taken. Without a swap it queues no sample: no blank first picture.
    resample.draw();
    return glGetError() == GL_NO_ERROR;
  }

  // On the input worker after open(): every picture the decoder keeps into the encoder, until the clip ends and its
  // queue is drawn out. 0: the clip has ended; -1: a graphics error (the encoder took no more).
  int run() {
    for (auto look = Clock::now() + std::chrono::seconds(1);;) {
      if (Clock::now() >= look) {  // the OS takes back the ask for the slow cores when it moves the app (CoreKeeper)
        cores.look();
        look = Clock::now() + std::chrono::seconds(1);
      }
      // Both read before the queue: once either is set no picture comes, so a queue empty after it is the end.
      const bool ending = detached.load(std::memory_order_acquire) || queue.changed.load(std::memory_order_acquire);
      if (const auto *p = queue.front()) {
        if (!draw(*p)) return -1;
        continue;
      }
      if (ending) return 0;
      queue.wait_for(std::chrono::milliseconds(100));  // (a wake comes with each picture, and at the end)
    }
  }

  // The picture into the encoder. It stays the queue's slot until release(): glTexSubImage2D has copied it out by
  // the time it returns.
  bool draw(const kp::DvrQueue::Picture &p) {
    glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, kWidth, height, GL_RGBA, GL_UNSIGNED_BYTE, p.rgbx->data());
    ++uploaded;
    resample.draw();
    if (first_ns < 0) first_ns = p.captured_ns;
    pts_ns = std::max<int64_t>(pts_ns + 1000, p.captured_ns - first_ns);
    const bool ok = glGetError() == GL_NO_ERROR && timestamp(display, surface, pts_ns) && eglSwapBuffers(display, surface);
    queue.release();
    return ok;
  }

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
    if (uploaded) KP_LOGI("DVR input: %u pictures, %.1f MiB uploaded", uploaded, uploaded * height * kWidth * 4.0 / (1024 * 1024));
    display = EGL_NO_DISPLAY;
    context = EGL_NO_CONTEXT;
    surface = EGL_NO_SURFACE;
    window = nullptr;
    texture = 0;
  }
};

// The sessions as the decode thread and the controls see them. A session is attached (active: it takes pictures)
// once its encoder's surface has opened, not at begin(): opening the MediaStore file and starting the codec take a
// while, and pictures kept before then would only fill the queue and count as drops. gate is taken only to attach
// and to detach; the decoder only tries it, and a picture that finds it taken is not the clip's. Detach therefore
// waits out the last keep() before the activity can dispose of the session.
std::mutex gate;
std::atomic<Session *> active{nullptr};
Session *begun = nullptr;  // under gate: the session begun and not detached yet, attached or not
Session *session(jlong handle) { return reinterpret_cast<Session *>(handle); }

void detach(Session *s) {  // under gate
  s->detached.store(true, std::memory_order_release);
  if (active.load() == s) active.store(nullptr);
  if (begun == s) begun = nullptr;
  s->queue.wake();  // the input worker draws out what is queued without waiting out its sleep
}
}  // namespace

void kp::keep_dvr_picture(const Frame &f, PictureBuffer &picture) {
  if (!active.load(std::memory_order_relaxed)) return;  // not recording: no lock tried
  std::unique_lock l(gate, std::try_to_lock);
  if (!l.owns_lock()) return;
  if (auto *s = active.load(std::memory_order_relaxed)) s->queue.keep(f, picture);
}

void kp::end_dvr_clip() {
  std::lock_guard l(gate);
  if (begun) detach(begun);
}

extern "C" {
JNIEXPORT jlong JNICALL Java_com_fpvdroid_app_DvrInput_begin(JNIEnv *, jobject, jint height) {
  if (height < 1) return 0;
  try {
    auto *s = new Session(height);
    std::lock_guard l(gate);
    if (begun) detach(begun);  // (one clip at a time: an earlier one not stopped yet ends here)
    begun = s;
    return reinterpret_cast<jlong>(s);
  } catch (const std::bad_alloc &) { return 0; }
}
JNIEXPORT void JNICALL Java_com_fpvdroid_app_DvrInput_detach(JNIEnv *, jobject, jlong h) {
  std::lock_guard l(gate);
  detach(session(h));
}
JNIEXPORT jboolean JNICALL Java_com_fpvdroid_app_DvrInput_stopped(JNIEnv *, jobject, jlong h) {
  return session(h)->detached.load(std::memory_order_acquire);
}
JNIEXPORT jboolean JNICALL Java_com_fpvdroid_app_DvrInput_open(JNIEnv *env, jobject, jlong h, jobject surface,
                                                              jint width, jint height) {
  Session *s = session(h);
  if (!s->open(env, surface, width, height)) return false;
  std::lock_guard l(gate);
  if (!s->detached.load() && !active.load()) active.store(s);
  return true;
}
JNIEXPORT jint JNICALL Java_com_fpvdroid_app_DvrInput_run(JNIEnv *, jobject, jlong h) { return session(h)->run(); }
JNIEXPORT void JNICALL Java_com_fpvdroid_app_DvrInput_close(JNIEnv *, jobject, jlong h) { session(h)->close_surface(); }
JNIEXPORT void JNICALL Java_com_fpvdroid_app_DvrInput_calmThread(JNIEnv *env, jobject, jstring what) {
  // Asked once: what matters is what the threads this one starts (the codec's, the muxer's) take with them.
  const char *name = env->GetStringUTFChars(what, nullptr);
  kp::calm_thread(name ? name : "dvr");
  if (name) env->ReleaseStringUTFChars(what, name);
}
JNIEXPORT jint JNICALL Java_com_fpvdroid_app_DvrInput_dispose(JNIEnv *, jobject, jlong h) {
  std::unique_ptr<Session> s(session(h));  // detached, both workers have returned
  return static_cast<jint>(s->queue.dropped.load());
}
}
