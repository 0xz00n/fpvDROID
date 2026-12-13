// Android DVR input. The activity owns a Session until both codec workers finish. Only the input worker
// touches the codec EGL surface. Shared textures let it reuse raw camera rows submitted by the preview.
#include "dvr.h"
#include "dvr_queue.h"
#include "dvr_resample.h"
#include "dvr_textures.h"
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
struct Session;
// Separate from decoder admission. The preview tries this lock only after submitting the live image.
// A context generation also distinguishes a replacement context whose driver handle was recycled.
std::mutex preview_mutex;
EGLContext preview_context = EGL_NO_CONTEXT;
uint64_t preview_generation = 0;
Session *sharing = nullptr;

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
  kp::DvrTextures snapshots;
  kp::DvrResample resample;
  uint64_t group = 0;
  bool detached = false;  // under gate: stopped; a surface that opens after this takes no pictures
  unsigned reused = 0, patched = 0, uploaded = 0;
  uint64_t upload_rows = 0;
  EGLint out_w = 0, out_h = 0;
  int64_t first_ns = -1, pts_ns = -1000;
  std::chrono::steady_clock::time_point next_look{};  // input worker: see await()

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
    {
      std::lock_guard lock(preview_mutex);
      if (preview_context != EGL_NO_CONTEXT) {
        context = eglCreateContext(d, config, preview_context, version);
        if (context != EGL_NO_CONTEXT) group = preview_generation;
      }
    }
    if (context == EGL_NO_CONTEXT) context = eglCreateContext(d, config, EGL_NO_CONTEXT, version);
    surface = eglCreateWindowSurface(d, config, window, nullptr);
    if (surface == EGL_NO_SURFACE || context == EGL_NO_CONTEXT || !eglMakeCurrent(d, surface, surface, context))
      return false;
    timestamp = reinterpret_cast<PFNEGLPRESENTATIONTIMEANDROIDPROC>(eglGetProcAddress("eglPresentationTimeANDROID"));
    if (!timestamp || !eglQuerySurface(d, surface, EGL_WIDTH, &out_w) ||
        !eglQuerySurface(d, surface, EGL_HEIGHT, &out_h)) return false;
    if (out_w != output_width || out_h != output_height || (out_h != height && !(height == 484 && out_h == 480)))
      return false;
    glGenTextures(1, &texture);
    glBindTexture(GL_TEXTURE_2D, texture);
    glTexStorage2D(GL_TEXTURE_2D, 1, GL_RGBA8, 720, height);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glGenFramebuffers(1, &framebuffer);
    glBindFramebuffer(GL_READ_FRAMEBUFFER, framebuffer);
    glFramebufferTexture2D(GL_READ_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, texture, 0);
    if (glCheckFramebufferStatus(GL_READ_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE) return false;
    // The 480-line NTSC raster leaves out the outermost two rows at each edge.
    if (!resample.init(720, (height - out_h) / 2, out_w, out_h)) return false;
    // Exercise the actual draw path before accepting the codec. Without a swap this trial does
    // not queue a sample or introduce a blank first frame.
    glBindTexture(GL_TEXTURE_2D, texture);
    resample.draw();
    if (glGetError() != GL_NO_ERROR) return false;
    if (group && snapshots.init(720, height)) {
      std::lock_guard lock(preview_mutex);
      if (group == preview_generation) sharing = this;
    }
    return true;
  }

  // Only the encoder worker gives the preview a chance to finish presenting this field. If the
  // display skips it, loses its share group, or falls behind, use the decoder allocation. Never
  // hold back a second queued field or a clip that is draining after Stop.
  int draw(bool finishing) {
    const auto now = std::chrono::steady_clock::now();
    next_look = now + std::chrono::milliseconds(100);
    // The standard-change flag is published after the final old-format picture. Read it first
    // so a transition racing an empty poll cannot hide that last picture.
    const bool changed = queue.changed.load(std::memory_order_acquire);
    const auto *p = queue.front();
    if (!p) return changed ? -2 : 0;
    kp::DvrTextures::Slot *slot = nullptr;
    if (group && p->preview_id) {
      std::lock_guard lock(preview_mutex);
      if (sharing == this) {
        slot = snapshots.find(p->preview_id);
        const auto field = std::chrono::milliseconds(height == 576 ? 20 : 17);
        if (!slot && !finishing && !changed && !queue.has_backlog() && now - p->offered < field) {
          next_look = p->offered + field;
          return 0;
        }
        snapshots.consume(p->preview_id);
      }
    }
    const bool ok = submit(*p, slot);
    if (slot) {
      std::lock_guard lock(preview_mutex);
      snapshots.release(*slot);
    }
    queue.release();
    return ok ? 1 : -1;
  }

  // The input worker after a draw() that found nothing to do: asleep until the decoder offers a picture, the preview
  // has copied one, or detach; at the latest when the picture in front has waited a field for its copy, else a tenth
  // of a second on (a feed that has stopped still finds the end of the clip).
  void await() { queue.wait_until(next_look); }

  bool submit(const kp::DvrQueue::Picture &p, const kp::DvrTextures::Slot *slot) {
    const int rows = snapshots.bind_picture(slot, texture, p.rgbx->data(), 720, height);
    upload_rows += rows;
    if (!slot) ++uploaded;
    else if (rows) ++patched;
    else ++reused;
    resample.draw();
    if (first_ns < 0) first_ns = p.captured_ns;
    pts_ns = std::max<int64_t>(pts_ns + 1000, p.captured_ns - first_ns);
    return glGetError() == GL_NO_ERROR && timestamp(display, surface, pts_ns) && eglSwapBuffers(display, surface);
  }

  void close_surface() {
    {
      std::lock_guard lock(preview_mutex);
      if (sharing == this) sharing = nullptr;
    }
    if (display != EGL_NO_DISPLAY) {
      if (context != EGL_NO_CONTEXT && eglGetCurrentContext() == context) {
        snapshots.destroy();
        resample.destroy();
        if (framebuffer) glDeleteFramebuffers(1, &framebuffer);
        if (texture) glDeleteTextures(1, &texture);
      }
      eglMakeCurrent(display, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
      if (surface != EGL_NO_SURFACE) eglDestroySurface(display, surface);
      if (context != EGL_NO_CONTEXT) eglDestroyContext(display, context);
      eglTerminate(display);
      eglReleaseThread();
    }
    if (window) ANativeWindow_release(window);
    if (reused || patched || uploaded) {
      const double mib_per_row = 720.0 * 4 / (1024 * 1024);
      KP_LOGI("DVR input: %u GPU pictures, %u patched, %u full uploads; %.1f MiB uploaded of %.1f MiB of RGBX",
              reused, patched, uploaded, upload_rows * mib_per_row, (double(reused) + patched + uploaded) * height * mib_per_row);
    }
    display = EGL_NO_DISPLAY;
    context = EGL_NO_CONTEXT;
    surface = EGL_NO_SURFACE;
    window = nullptr;
    texture = framebuffer = 0;
    group = 0;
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

void kp::dvr_preview_context(EGLContext context) {
  std::lock_guard lock(preview_mutex);
  ++preview_generation;
  preview_context = context;
  sharing = nullptr;
}

void kp::dvr_presented(VideoRenderer &renderer, DvrPreviewPicture picture) {
  std::unique_lock lock(preview_mutex, std::try_to_lock);
  if (lock.owns_lock() && sharing && sharing->snapshots.capture(renderer, picture)) sharing->queue.wake();
}

bool kp::dvr_recording() { return active.load(std::memory_order_relaxed) != nullptr; }

void kp::offer_dvr(const Frame &f, uint64_t preview_id) {
  std::unique_lock l(gate, std::try_to_lock);
  if (l.owns_lock()) {
    if (auto *s = active.load(std::memory_order_relaxed)) s->queue.offer(f, preview_id);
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
JNIEXPORT jint JNICALL Java_com_fpvdroid_app_DvrInput_draw(JNIEnv *, jobject, jlong h, jboolean finishing) {
  return session(h)->draw(finishing);
}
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
