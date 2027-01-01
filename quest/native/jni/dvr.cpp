// Android DVR input, for analog and HDZero pictures alike. The activity owns a Session until both codec workers finish.
// The decoder keeps each picture shown in the session's queue (keep_dvr_picture, the Radio's PictureKeeper). The input
// worker, alone with the codec's EGL surface in a context of its own, draws each picture resized into the encoder
// (Session::run). It finds the picture on the GPU already: the screen uploaded it, and copies its lines there, as
// they come, to a texture of the picture's own that the two contexts share (dvr_share.h DvrTextures, which has the
// worker's steps too). Only what the screen did not have of it is uploaded from the queue's picture: lines the next
// picture had overwritten before the screen looked (a screen most of a picture behind), or all of a picture the
// screen passed by. What lies over the picture on the screen (Frame::layer: HDZero's OSD) is not in it: the worker
// lays it on, in a clip that records it (Session::record_layer), from a texture of its own that takes only the lines
// that change.
// A clip ends at detach: the app's Stop, or end_dvr_clip when the picture goes elsewhere; or when the picture's size
// changes (another standard or HDZero mode: DvrQueue::changed). Either way its queue is drawn out first.
#include "dvr.h"
#include "../render/dvr_queue.h"
#include "../render/dvr_resample.h"
#include "../render/dvr_share.h"
#include "thread_placement.h"
#include "../render/video_renderer.h"
#include <EGL/egl.h>
#include <EGL/eglext.h>
#include <GLES3/gl3.h>
#include <android/native_window_jni.h>
#include <jni.h>
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstring>
#include <memory>
#include <mutex>

namespace {
using Clock = std::chrono::steady_clock;
// A picture waits for the screen's copy of it this long at most, and only while no more than kMayWait pictures are in
// the queue: on a busy headset the screen is a picture or two behind the decoder, and the clip's times are the capture's.
constexpr auto kAwaitScreen = std::chrono::milliseconds(50);
constexpr unsigned kMayWait = 2;

// A driver may expose priority hints but reject LOW for a particular
// recordable configuration. Keep sharing if a plain ES3 context works.
template<class Create>
EGLContext create_encoder_context(bool priority, Create create) {
  if (priority) {
    const EGLint low[] = {EGL_CONTEXT_CLIENT_VERSION, 3, EGL_CONTEXT_PRIORITY_LEVEL_IMG,
                          EGL_CONTEXT_PRIORITY_LOW_IMG, EGL_NONE};
    if (auto ctx = create(low); ctx != EGL_NO_CONTEXT) return ctx;
    eglGetError();
  }
  const EGLint normal[] = {EGL_CONTEXT_CLIENT_VERSION, 3, EGL_NONE};
  return create(normal);
}

struct Session;
// The screen's side of the shared textures. Its thread only tries the lock, after a present.
std::mutex share_m;
EGLContext screen_context = EGL_NO_CONTEXT;  // under share_m, as are the next two
uint64_t screen_contexts = 0;                // another number with each: a new one may have an old one's handle
// The screen can skip share_m when idle. Only dereference the session under the lock.
std::atomic<Session *> sharing{nullptr};

struct Session {
  Session(int w, int h, bool layer) : width(w), height(h), record_layer(layer), queue(w, h) {}
  const int width, height;  // the decoder's pictures: analog's 720 samples a line, an HDZero mode's pixels
  const bool record_layer;  // what lies over the pictures (Frame::layer: HDZero's OSD) is in the clip
  kp::DvrQueue queue;
  std::atomic<bool> detached{false};  // set under gate; no picture comes after it
  EGLDisplay display = EGL_NO_DISPLAY;
  EGLContext context = EGL_NO_CONTEXT;
  EGLSurface surface = EGL_NO_SURFACE;
  ANativeWindow *window = nullptr;
  PFNEGLPRESENTATIONTIMEANDROIDPROC timestamp = nullptr;
  uint64_t group = 0;                   // the screen's context it shares textures with (screen_contexts; 0: none)
  kp::DvrTextures textures;             // what the pictures are drawn from: the screen's copies, or its own
  kp::LayerTexture layer;               // what lies over the pictures, where it is recorded
  kp::DvrResample resample;
  kp::CoreKeeper cores;  // the input worker's: on the slow cores (kp::calm_thread)
  int64_t pts_ns = 0;    // the last picture's time: when it was captured (the sound's clock too: MicSound)

  // On the input worker: its EGL context on the encoder's surface, out_w x out_h. A raster of fewer lines than the
  // decoder's (NTSC's 480 or HDZero 540's 528, for encoders that take only multiples of 16) leaves out as many at the
  // top as at the bottom. False: the surface cannot be drawn to (close_surface() lets go of what was made).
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
    // behind the screen's context in the GPU's queue, where it has such an order
    const char *ext = eglQueryString(d, EGL_EXTENSIONS);
    const bool order = ext && std::strstr(ext, "EGL_IMG_context_priority");
    const auto create = [&](EGLContext share) {
      return create_encoder_context(order, [&](const EGLint *attrs) {
        return eglCreateContext(d, config, share, attrs);
      });
    };
    {
      std::lock_guard l(share_m);
      if (screen_context != EGL_NO_CONTEXT) context = create(screen_context);
      if (context != EGL_NO_CONTEXT) group = screen_contexts;
    }
    if (context == EGL_NO_CONTEXT) context = create(EGL_NO_CONTEXT);
    surface = eglCreateWindowSurface(d, config, window, nullptr);
    if (surface == EGL_NO_SURFACE || context == EGL_NO_CONTEXT || !eglMakeCurrent(d, surface, surface, context))
      return false;
    timestamp = reinterpret_cast<PFNEGLPRESENTATIONTIMEANDROIDPROC>(eglGetProcAddress("eglPresentationTimeANDROID"));
    EGLint w = 0, h = 0;
    if (!timestamp || !eglQuerySurface(d, surface, EGL_WIDTH, &w) || !eglQuerySurface(d, surface, EGL_HEIGHT, &h))
      return false;
    if (w != out_w || h != out_h || h < 1 || h > height || (height - h) % 2) return false;
    if (!resample.init(width, (height - h) / 2, w, h) || !textures.init(width, height)) return false;
    // The draw tried once before the codec is taken (from the textures' own, which init() left bound). Without a
    // swap it queues no sample: no blank first picture.
    resample.draw();
    if (glGetError() != GL_NO_ERROR || detached.load() || !queue.prepare()) return false;
    if (group && textures.share()) {
      std::lock_guard l(share_m);
      if (group == screen_contexts) sharing = this;
    }
    return true;
  }

  // The drain watchdog must see either end condition even if the worker
  // is still blocked submitting a queued picture to the encoder.
  bool input_ended() const {
    return detached.load(std::memory_order_acquire) || queue.changed.load(std::memory_order_acquire);
  }

  // On the input worker after open(): every picture the decoder keeps into the encoder, until the clip ends and its
  // queue is drawn out. 1: picture dimensions changed, 0: detached, -1: graphics error.
  int run() {
    for (auto look = Clock::now() + std::chrono::seconds(1);;) {
      if (Clock::now() >= look) {  // the OS takes back the ask for the slow cores when it moves the app (CoreKeeper)
        cores.look();
        look = Clock::now() + std::chrono::seconds(1);
      }
      // Both read before the queue: once either is set no picture comes, so a queue empty after it is the end.
      const bool ending = input_ended();
      if (const auto *p = queue.front()) {
        Clock::duration left{};
        if (const auto *from = source(*p, ending, left)) {
          if (!draw(*p, from)) return -1;
        } else {
          queue.wait_for(left);  // (dvr_presented wakes it)
        }
        continue;
      }
      if (ending) return queue.changed.load(std::memory_order_acquire) ? 1 : 0;
      queue.wait_for(std::chrono::milliseconds(100));  // (a wake comes with each picture, and at the end)
    }
  }

  // What the picture in front is drawn from (DvrTextures::take): the screen's copy of it, or the textures' own. Null:
  // the screen may yet finish its copy, which is waited for, `left` at most. Not with the queue filling up, nor at
  // the clip's end.
  const kp::DvrTextures::Slot *source(const kp::DvrQueue::Picture &p, bool ending, Clock::duration &left) {
    if (!group || !p.shown_id) return textures.take(0, false);
    std::lock_guard l(share_m);
    if (sharing != this) return textures.take(0, false);  // the screen has another context now
    left = p.kept_at + kAwaitScreen - Clock::now();
    return textures.take(p.shown_id, !ending && queue.waiting() <= kMayWait && left > Clock::duration::zero());
  }

  // The picture into the encoder. It stays the queue's slot until release(): glTexSubImage2D has copied out what it
  // takes by the time it returns.
  bool draw(const kp::DvrQueue::Picture &p, const kp::DvrTextures::Slot *from) {
    const bool layered = record_layer && layer.bind(p.layer, kp::DvrResample::kLayerUnit);
    textures.fill(from, p.rgbx->data());
    resample.draw(layered);
    pts_ns = std::max<int64_t>(pts_ns + 1000, p.captured_ns);
    const bool ok = glGetError() == GL_NO_ERROR && timestamp(display, surface, pts_ns) && eglSwapBuffers(display, surface);
    textures.release(from, share_m);
    queue.release();
    return ok;
  }

  void close_surface() {
    {
      std::lock_guard l(share_m);
      if (sharing == this) sharing = nullptr;
    }
    if (display != EGL_NO_DISPLAY) {
      if (context != EGL_NO_CONTEXT && eglGetCurrentContext() == context) {
        textures.destroy();
        layer.destroy();
        resample.destroy();
      }
      eglMakeCurrent(display, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
      if (surface != EGL_NO_SURFACE) eglDestroySurface(display, surface);
      if (context != EGL_NO_CONTEXT) eglDestroyContext(display, context);
      eglTerminate(display);
      eglReleaseThread();
    }
    if (window) ANativeWindow_release(window);
    display = EGL_NO_DISPLAY;
    context = EGL_NO_CONTEXT;
    surface = EGL_NO_SURFACE;
    window = nullptr;
    group = 0;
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

void kp::dvr_screen_context(EGLContext context) {
  std::lock_guard l(share_m);
  screen_context = context;
  ++screen_contexts;
  sharing = nullptr;  // a clip under way uploads its pictures from here on
}

void kp::dvr_presented(VideoRenderer &renderer, const ShownCopies &copies) {
  if (!sharing.load(std::memory_order_relaxed)) return;
  std::unique_lock l(share_m, std::try_to_lock);
  if (!l.owns_lock()) return;
  auto *s = sharing.load(std::memory_order_relaxed);
  if (!s) return;
  bool look = false;
  for (int i = 0; i < copies.count; i++)
    look |= s->textures.put(copies.lines[i], [&](GLuint texture, int w, int h, int lo, int hi) {
      return renderer.copy_lines(texture, w, h, lo, hi);
    });
  if (look) s->queue.wake();
}

void kp::keep_dvr_picture(const Frame &f, PictureBuffer &picture, uint64_t shown_id, double last_strip) {
  if (!active.load(std::memory_order_relaxed)) return;  // not recording: no lock tried
  std::unique_lock l(gate, std::try_to_lock);
  if (!l.owns_lock()) return;
  auto *s = active.load(std::memory_order_relaxed);
  if (!s) return;
  // Analog keeper times cover only the final strip, which can be undrawn.
  // HDZero may skip the top of a picture, so never carry strip times there.
  if (f.y0 > 0 && f.times.t_last == 0 && last_strip > 0 && f.width == kPictureWidth &&
      (f.height == kNtsc.window.frame_lines() || f.height == kPal.window.frame_lines())) {
    Frame timed = f;
    timed.times.t_last = last_strip;
    s->queue.keep(timed, picture, shown_id);
  } else {
    s->queue.keep(f, picture, shown_id);
  }
}

void kp::end_dvr_clip() {
  std::lock_guard l(gate);
  if (begun) detach(begun);
}

extern "C" {
JNIEXPORT jlong JNICALL Java_com_fpvdroid_app_DvrInput_begin(JNIEnv *, jobject, jint width, jint height,
                                                               jboolean layer) {
  if (width < 1 || height < 1) return 0;
  try {
    auto *s = new Session(width, height, layer);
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
  return session(h)->input_ended();
}
JNIEXPORT jboolean JNICALL Java_com_fpvdroid_app_DvrInput_open(JNIEnv *env, jobject, jlong h, jobject surface,
                                                              jint width, jint height) {
  Session *s = session(h);
  if (s->detached.load() || !s->open(env, surface, width, height)) return false;
  std::lock_guard l(gate);
  // A stop during EGL setup wins. Once attached, run() must drain the queue.
  if (s->detached.load() || active.load()) return false;
  active.store(s);
  return true;
}
JNIEXPORT jint JNICALL Java_com_fpvdroid_app_DvrInput_run(JNIEnv *, jobject, jlong h) { return session(h)->run(); }
JNIEXPORT void JNICALL Java_com_fpvdroid_app_DvrInput_close(JNIEnv *, jobject, jlong h) {
  Session *s = session(h);
  {
    // A failed draw can end run() before the output worker requests a stop.
    // A failed open never attached and can still try the next encoder.
    std::lock_guard l(gate);
    if (active.load() == s) detach(s);
  }
  s->close_surface();
  s->queue.discard();  // Release the pictures off the UI thread and outside both locks.
}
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
