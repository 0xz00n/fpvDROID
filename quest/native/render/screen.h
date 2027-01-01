// The OpenXR video surface. FieldDelivery passes the screen whole analog fields with Vsync on, strips with it off.
// Screen owns the EGL context. The decoder can post more rows while the render thread waits for the next XR pulse.
// Whole fields and the first rows after an interruption bypass that gate. A separate option can defer the final
// swap of a complete NTSC field near a 120 Hz latch (field_pacing.h).
#pragma once
#include <EGL/egl.h>
#include <EGL/eglext.h>
#include <android/native_window.h>
#include <pthread.h>
#include <sys/resource.h>
#include <unistd.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstdint>
#include <cstdlib>
#include <functional>
#include <mutex>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#include "dvr_share.h"
#include "egl_ext.h"
#include "handover.h"
#include "field_pacing.h"
#include "latency.h"
#include "log.h"
#include "refresh_gate.h"
#include "thread_placement.h"
#include "video.h"
#include "video_renderer.h"
#include "xr_surface_timing.h"

namespace kp {

// One thread owns the EGL context and everything GL. Others hand it things under _m: a frame (post), a window
// (set_window, which waits until the old one has been let go), the view settings, the menu backdrop, where the
// menu's preview is and what the card says where there is no picture.
class Screen {
  using Clock = std::chrono::steady_clock;

  // Validate the caller's gate before starting the render thread.
  static RefreshGate *require_gate(RefreshGate *xr) {
    if (!xr) std::abort();
    return xr;
  }

public:
  // Odd while the render loop has a live picture, even while it has the No Signal card. Count transitions so
  // the DVR sees a loss even when video returns between polls. Live snow also counts as a picture here.
  int64_t picture_generation() const { return _picture_generation.load(std::memory_order_relaxed); }

  // usb_core: the core that serves the USB's interrupts (Radio::usb_core), asked for on the render thread.
  explicit Screen(std::function<int()> usb_core, RefreshGate *xr)
      : _usb_core(std::move(usb_core)), _xr(require_gate(xr)), _th([this] { loop(); }) {}
  ~Screen() {
    {
      std::lock_guard<std::mutex> l(_m);
      _stop = true;
      if (_waitingForStrip) _xr->cancelStrip();
    }
    _cv.notify_all();
    _th.join();
  }

  // The Surface to draw on, or nullptr when it is going away. Takes the reference. Returns once the render
  // thread no longer touches the previous window: the app may destroy its Surface right after.
  void set_window(ANativeWindow *w) {
    std::unique_lock<std::mutex> l(_m);
    if (_win_next_set && _win_next) ANativeWindow_release(_win_next);  // never picked up
    _win_next = w;
    _win_next_set = true;
    // Publish the pending window before waking a strip waiter. Resetting
    // in the XR callback can wake it to swap on the outgoing surface.
    _xr->reset();
    const uint64_t want = ++_win_seq;
    _cv.notify_all();
    // a render thread that died (no GL at all) must not hang the UI thread
    _done.wait_for(l, std::chrono::milliseconds(1500), [&] { return _win_done >= want || _stop; });
  }

  // The USB worker closes the adapter asynchronously. Discard pending rows
  // now and reject callbacks until the worker confirms that it has joined.
  void receiver_interrupted(bool active) {
    {
      std::lock_guard<std::mutex> l(_m);
      _reopening = active;
      _xr->holding(active);
      // Cancelling a reopen cannot make the asynchronous close finish sooner.
      if (!active) return;
      _closing = true;
      _first_watch = false;
      clear_pending();
      _handover.interrupt();
    }
    _cv.notify_one();
  }

  // Only Native_close calls this, after joining both receiver workers.
  void receiver_closed() {
    {
      std::lock_guard<std::mutex> l(_m);
      _first_watch = false;
      _quiet_until = {};
      if (std::exchange(_closing, false)) return;  // already cleared for this interruption
      // A second disconnect can beat the first recovered picture.
      _reopening = false;
      _xr->holding(false);
      clear_pending();
    }
    _cv.notify_one();
  }

  // Decode thread: copy and go. The frame's new lines, up with the next present: all of them, or with low latency a
  // strip of the picture (Frame::y0, y1). When they finish a picture, its number (PictureHandover::post); else 0.
  uint64_t post(const Frame &f) {
    if (f.width <= 0 || f.height <= 0 || f.y0 < 0 || f.y1 <= f.y0 || f.y1 > f.height) return 0;
    uint64_t id = 0;
    const double now = now_s();
    {
      std::lock_guard<std::mutex> l(_m);
      if (_closing || Clock::now() < _quiet_until) return 0;
      if (_reopening) {
        _reopening = false;
        _xr->holding(false);
      }
      id = _handover.post(f, now);
#ifdef FPVDROID_QUEST_TRACE
      trace::posts.push(trace::ns(_handover.came().posted_t), trace::ns(now),
                        trace::ns(f.times.t_first), trace::ns(f.times.t_last),
                        f.width, f.height, f.y0, f.y1, id);
#endif
      // Normal strips can merge until the next pulse. A complete field
      // or the first picture after an interruption is ready immediately.
      if (_waitingForStrip && (_handover.came().whole || _handover.came().resumed))
        _xr->cancelStrip();
    }
    _cv.notify_one();
    return id;
  }

  // The app reports the OpenXR refresh rate on each mode change.
  void set_display_hz(float hz) { _display_hz = hz > 0 ? hz : 0.f; }
  void set_frame_pacing(bool enabled) {
    _pacing.store(enabled, std::memory_order_relaxed);
    if (!enabled) _cv.notify_one();
  }

  // The picture's delay over the last second or so (latency.h), as JSON for the app.
  std::string latency_json() {
    LatencyStats s;
    {
      std::lock_guard<std::mutex> l(_m);
      s = _lat_shown;
    }
    return kp::latency_json(s);
  }

  // Radio::open joins the preceding watch and starts in Idle. There is no
  // previous producer to outlive the first tune. Consume that fact once,
  // even if another tune arrives before the decoder sends its first rows.
  void receiver_opened() {
    std::lock_guard<std::mutex> l(_m);
    _first_watch = !_closing;
  }

  void watch_requested(bool fresh) { change_source(true, fresh); }

  // A scan can choose and start its own watch without going through JNI.
  void clear() { change_source(false, true); }

  // The view settings: how the picture is laid out.
  void set_view(const ViewOpts &v) {
    {
      std::lock_guard<std::mutex> l(_m);
      _view = v;
      _dirty = true;
    }
    _cv.notify_one();
  }

  // The menu's backdrop: black, the picture moved into the preview. Eased in and out (the picture flies there and
  // back) unless `now`.
  void set_backdrop(bool on, bool now) {
    {
      std::lock_guard<std::mutex> l(_m);
      _inset_to = on ? 1.f : 0.f;
      if (now) _inset_snap = true;
      _dirty = true;
    }
    _cv.notify_one();
  }

  // What the card shown where there is no picture says: the chosen channel ("R8"), or "" for NO SIGNAL.
  void set_card_label(const std::string &label) {
    {
      std::lock_guard<std::mutex> l(_m);
      _label = label;
      _dirty = true;
    }
    _cv.notify_one();
  }

  // Where the menu's preview is on the window, in pixels, and its corner radius.
  void set_preview(const Preview &p) {
    {
      std::lock_guard<std::mutex> l(_m);
      _preview = p;
      _dirty = true;
    }
    _cv.notify_one();
  }

  void redraw() {
    {
      std::lock_guard<std::mutex> l(_m);
      _dirty = true;
    }
    _cv.notify_one();
  }

private:
#ifdef FPVDROID_QUEST_TRACE
  static constexpr bool kCapture = true;
#else
  static constexpr bool kCapture = false;
#endif
  static double now_s() { return std::chrono::duration<double>(Clock::now().time_since_epoch()).count(); }

  static constexpr float kInsetSeconds = 0.28f;  // the picture's way into the preview and back
  void change_source(bool watch, bool fresh) {
    {
      std::lock_guard<std::mutex> l(_m);
      const bool first = std::exchange(_first_watch, false);
      if (!fresh) return;
      clear_pending();
      if (_reopening) _handover.interrupt();
      _quiet_until = watch && first ? Clock::time_point{} : Clock::now() + std::chrono::milliseconds(120);
    }
    _cv.notify_one();
  }
  // Caller owns _m.
  void clear_pending() {
    _handover.clear();
    _clear.store(true, std::memory_order_release);
    if (_waitingForStrip) _xr->cancelStrip();
  }
  // Picture expiry and the XR warning use the same interval. The warning can start earlier
  // because it tracks coverage of the whole picture.
  static constexpr double kStaleSeconds = PictureAge::stall;

  // The newest regular post (including a late strip) sets the deadline.
  // A blocked attach or a redraw must not give pending video another 100 ms.
  Clock::time_point stale_deadline() const {
    const auto at = std::chrono::duration<double>(_picture.age.last + kStaleSeconds);
    return Clock::time_point(std::chrono::duration_cast<Clock::duration>(at));
  }

  // Retain the last known rate if the app temporarily reports zero.
  float refresh_hz() {
    const float hz = _display_hz.load();
    if (hz > 0) _refresh_hz = hz;
    return _refresh_hz;
  }

  // Publish the handoff times for Signal and check thread placement about once a second while swapping.
  void latency_window(double now) {
    if (now - _lat_t0 < 1.0) return;
    _lat_t0 = now;
    _threads.look(_usb_core());
    const LatencyStats s = _lat.take(now, refresh_hz());
    std::lock_guard<std::mutex> l(_m);
    _lat_shown = s;
  }

  // EGL may list 10-bit configs first. Prefer 8-bit RGB without multisampling,
  // then opaque, then no depth or stencil. Keep the driver's first choice
  // if no 8-bit config is available.
  static EGLConfig pick_config(EGLDisplay dpy) {
    const EGLint attr[] = {EGL_SURFACE_TYPE, EGL_WINDOW_BIT, EGL_RENDERABLE_TYPE, EGL_OPENGL_ES3_BIT,
                           EGL_RED_SIZE, 8, EGL_GREEN_SIZE, 8, EGL_BLUE_SIZE, 8, EGL_NONE};
    EGLint n = 0;
    if (!eglChooseConfig(dpy, attr, nullptr, 0, &n) || n < 1) return nullptr;
    std::vector<EGLConfig> all(n);
    if (!eglChooseConfig(dpy, attr, all.data(), n, &n) || n < 1) return nullptr;
    const auto get = [dpy](EGLConfig c, EGLint a) {
      EGLint v = -1;
      eglGetConfigAttrib(dpy, c, a, &v);
      return v;
    };
    EGLConfig best = all[0];
    int best_cost = 1 << 30;  // of an 8-bit config; lower is better, the driver's order decides between equals
    for (EGLint i = 0; i < n; i++) {
      const EGLConfig c = all[i];
      if (get(c, EGL_RED_SIZE) != 8 || get(c, EGL_GREEN_SIZE) != 8 || get(c, EGL_BLUE_SIZE) != 8) continue;
      const EGLint a = get(c, EGL_ALPHA_SIZE);
      const int cost = (get(c, EGL_SAMPLE_BUFFERS) != 0 || get(c, EGL_SAMPLES) > 0 ? 100 : 0) +
                       (a == 0 ? 0 : a == 8 ? 10 : 20) + (get(c, EGL_DEPTH_SIZE) != 0 ? 2 : 0) +
                       (get(c, EGL_STENCIL_SIZE) != 0 ? 1 : 0);
      if (cost < best_cost) best = c, best_cost = cost;
    }
    return best;
  }

  bool egl_up() {
    if (_dpy != EGL_NO_DISPLAY) return _ctx != EGL_NO_CONTEXT;
    _dpy = eglGetDisplay(EGL_DEFAULT_DISPLAY);
    if (_dpy == EGL_NO_DISPLAY || !eglInitialize(_dpy, nullptr, nullptr)) {
      [[maybe_unused]] const EGLint error = eglGetError();
      KP_LOGE("screen: no EGL display (0x%x)", error);
      _dpy = EGL_NO_DISPLAY;
      return false;
    }
    _cfg = pick_config(_dpy);
    if (!_cfg) {
      [[maybe_unused]] const EGLint error = eglGetError();
      KP_LOGE("screen: no OpenGL ES 3 config (0x%x)", error);
      eglTerminate(_dpy);
      _dpy = EGL_NO_DISPLAY;
      return false;
    }
    // A late video draw can cost an entire refresh when it queues behind
    // other GPU work. Request priority only for the XR video context.
    if (egl_has(_dpy, "EGL_IMG_context_priority")) {
      const EGLint video[] = {EGL_CONTEXT_CLIENT_VERSION, 3, EGL_CONTEXT_PRIORITY_LEVEL_IMG,
                              EGL_CONTEXT_PRIORITY_HIGH_IMG, EGL_NONE};
      _ctx = eglCreateContext(_dpy, _cfg, EGL_NO_CONTEXT, video);
      if (_ctx == EGL_NO_CONTEXT) (void)eglGetError();  // clear the priority request failure before retrying
    }
    if (_ctx == EGL_NO_CONTEXT) {
      const EGLint ctx_attr[] = {EGL_CONTEXT_CLIENT_VERSION, 3, EGL_NONE};
      _ctx = eglCreateContext(_dpy, _cfg, EGL_NO_CONTEXT, ctx_attr);
    }
    if (_ctx == EGL_NO_CONTEXT) {
      [[maybe_unused]] const EGLint error = eglGetError();
      KP_LOGE("screen: no OpenGL ES 3 context (0x%x)", error);
      eglTerminate(_dpy);
      _dpy = EGL_NO_DISPLAY;
    }
    dvr_screen_context(_ctx);
    return _ctx != EGL_NO_CONTEXT;
  }

  void drop_surface(bool keep_window = false) {
    _priorRows = _olderRows = {};
    _pacer = {};
    _timingActive = false;
    _surface_timing.reset();
    if (_surf != EGL_NO_SURFACE) {
      eglMakeCurrent(_dpy, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
      eglDestroySurface(_dpy, _surf);
      _surf = EGL_NO_SURFACE;
    }
    if (_win && !keep_window) {
      ANativeWindow_release(_win);
      _win = nullptr;
    }
  }

  void take_window(ANativeWindow *w) {
    drop_surface();
    if (!w) return;
    _win = w;
    attach_surface();
  }

  // The render thread owns _win until set_window hands it a replacement.
  // A failed bind can leave that reference live without an EGL producer.
  void attach_surface() {
    if (!egl_up()) return;
    EGLint format = 0;
    eglGetConfigAttrib(_dpy, _cfg, EGL_NATIVE_VISUAL_ID, &format);
    ANativeWindow_setBuffersGeometry(_win, 0, 0, format);
    // XR may keep the same native window for the entire session. If
    // attaching the producer fails transiently there is no second attach
    // callback. Release a partially bound producer before one fresh attempt.
    for (int attempt = 0;; ++attempt) {
      _surf = eglCreateWindowSurface(_dpy, _cfg, _win, nullptr);
      if (_surf != EGL_NO_SURFACE && eglMakeCurrent(_dpy, _surf, _surf, _ctx)) break;
      const EGLint error = eglGetError();
      KP_LOGE("screen: no window surface (0x%x)", error);
      if (error == EGL_CONTEXT_LOST) {
        // Recreate on the next input, without recursing on another failed bind.
        reset_egl();
        return;
      }
      const bool transient = error == EGL_BAD_ALLOC || error == EGL_BAD_SURFACE;
      if (!transient || attempt) {
        drop_surface(transient);
        return;
      }
      if (_surf != EGL_NO_SURFACE) {
        eglDestroySurface(_dpy, _surf);
        _surf = EGL_NO_SURFACE;
      }
    }
    // Request no additional EGL refresh wait. RefreshGate and FieldPacer already time submissions.
    // The driver can still block on a free buffer.
    eglSwapInterval(_dpy, 0);
    // The OpenXR swapchain has a fixed extent until the surface is replaced.
    _xr_width = _xr_height = 0;
    if (kCapture) {
      _surface_timing.attach(_dpy, _surf);
      _timingActive = true;
    }
    if (!_gl_ready) {
      _gl_ready = _gl.init();
      if (!_gl_ready) {
        KP_LOGE("screen: renderer did not start");
        _gl.destroy();  // init can have built just the layered program
        reset_egl();
        return;
      }
    }
    // nothing of the picture is on the new surface: all of it goes up, and is drawn whole
    _tex_stale = true;
    _gl.forget_drawn();
    _threads.driver_changed();
  }

  // Discard a lost context but keep the OpenXR window for the next attach.
  void reset_egl() {
    dvr_screen_context(EGL_NO_CONTEXT);
    if (_gl_ready) _gl.destroy(false);
    _gl_ready = false;
    drop_surface(true);
    if (_dpy != EGL_NO_DISPLAY) {
      if (_ctx != EGL_NO_CONTEXT) eglDestroyContext(_dpy, _ctx);
      eglTerminate(_dpy);
    }
    _ctx = EGL_NO_CONTEXT;
    _dpy = EGL_NO_DISPLAY;
  }

  void present(const ViewOpts &view, const Scene &scene, EGLint sw, EGLint sh, bool all, bool track_strips) {
    const NewRows &came = _picture.came;
    const bool video = _gl.draw(sw, sh, view, scene);
    const bool new_video = video && came.rows.any();
    // Keep decoding and uploading immediately. Only the final handoff
    // can be paced. Never accumulate credits or wait for another field.
    const bool paced = video && came.single_field && _pacing.load(std::memory_order_relaxed) &&
                       _display_hz.load() == 120 && _picture.height == kNtsc.window.frame_lines();
    [[maybe_unused]] double waited = 0;
    if (!paced || came.resumed || _surface_retry) _pacer = {};
    else if (!all) {
      const double now = now_s();
      const double due = _pacer.release(field_sample(_picture, 120, now), now);
      if (due > 0) {
        const auto deadline = Clock::time_point(std::chrono::duration_cast<Clock::duration>(
            std::chrono::duration<double>(due)));
        std::unique_lock l(_m, std::try_to_lock);
        if (l && Clock::now() < deadline) {
          const double start = kCapture ? now_s() : 0;
          _cv.wait_until(l, deadline, [&] {
            return _stop || _win_next_set || _closing || _reopening || _clear || _dirty ||
                   _handover.came().rows.any() || !_pacing.load(std::memory_order_relaxed) ||
                   _display_hz.load() != 120;
          });
          if (kCapture) waited = now_s() - start;
          // The receiver or surface can disappear while the lock is
          // released. Leave the replacement to the normal recovery path.
          if (_clear || _closing || _reopening || _stop || _win_next_set) {
            _tex_stale = true;
            _priorRows = _olderRows = {};
            _pacer = {};
            return;
          }
        }
      }
    }
    // A detach or retune can invalidate the texture even during a preview
    // redraw with no new rows. Only the next transfer clears this flag.
    if (_clear.load(std::memory_order_acquire)) {
      _tex_stale = true;
      _priorRows = _olderRows = {};
      _pacer = {};
      return;
    }
#ifdef FPVDROID_QUEST_TRACE
    const double t_pre = now_s();
#endif
    const bool swapped = eglSwapBuffers(_dpy, _surf);
    // The Signal tab needs the actual handoff time even in a quiet build.
    const double t_swap = now_s();
    const EGLint swap_error = swapped ? EGL_SUCCESS : eglGetError();
    // Only two consecutive accepted strip submissions establish cadence.
    // A rejected swap can leave the EGL surface usable for the next draw.
    if (swapped && video && track_strips) {
      _olderRows = _priorRows;
      _priorRows = came.rows;
    } else {
      _priorRows = _olderRows = {};
    }
    if (swapped) {
      _surface_retry = false;
      _card_retry = false;
      _attach_failures = 0;
      // A redraw after surface replacement can be the first successful swap.
      _xr->published(_picture.age, came.resumed, video);
    }
    if (swapped && new_video) _lat.presented(t_swap, came.lines);
    // (after the swap: the screen goes first)
    if (swapped && _picture.copies.count) dvr_presented(_gl, _picture.copies);
    if (swapped && new_video) {
      // The first write may wait for a free window buffer. Start it after
      // handing off this picture, before the next field or strip pulse.
      // The decoder stays unlocked and only present() can queue a swap.
      _gl.prepare_window();
    }
#ifdef FPVDROID_QUEST_TRACE
    if (new_video) {
      if (swapped) trace::lastVideo.store(trace::ns(t_swap), std::memory_order_relaxed);
      trace::swaps.push(trace::ns(t_swap), trace::ns(came.posted_t), trace::ns(t_pre),
                        swapped, came.whole, came.single_field, came.resumed, _picture.age.missing,
                        _display_hz.load()*1000, paced, trace::ns(waited), trace::ns(came.newest_t), trace::ns(_stripPost));
    }
#endif
    if (swapped && (kCapture || paced)) {
      if (!_timingActive) {
        _surface_timing.attach(_dpy, _surf);
        _timingActive = true;
      }
      _surface_timing.swapped(_dpy, _surf, paced ? came.lines.bottom_t : 0., t_swap, new_video);
      if (paced) _pacer.observe(_surface_timing.last_latch());
    } else if (!kCapture && _timingActive) {
      _surface_timing.reset();
      _timingActive = false;
    }
    latency_window(t_swap);
    if (!swapped) {
      _pacer = {};
      _surface_timing.reset();
      KP_LOGW("screen: swap failed (0x%x)", swap_error);
      const bool lost = swap_error == EGL_CONTEXT_LOST;
      if (!lost && swap_error != EGL_BAD_SURFACE) {
        // A loss card may be the last submission until video returns. Give
        // it one redraw on this surface, letting any new rows take priority.
        if (!scene.live && !_card_retry) {
          _card_retry = true;
          redraw();
        }
        return;
      }
      if (_surface_retry) {
        // The immediate redraw also failed. This producer cannot be
        // reused, but OpenXR can keep its native window for the session.
        if (lost) reset_egl();
        else drop_surface(true);
        return;
      }
      if (lost) {
        reset_egl();
        if (_win) attach_surface();
      }
      if (_win) {
        {
          std::lock_guard l(_m);
          if (_stop || _win_next_set) return;
        }
        // Reconnect only the EGL producer for a broken surface. Keep the
        // GL context and the XR swapchain. Use the ordinary redraw path
        // to merge any incoming rows and restore both CPU buffers.
        _surface_retry = true;
        if (swap_error == EGL_BAD_SURFACE) {
          drop_surface(true);
          attach_surface();
        }
        if (_surf != EGL_NO_SURFACE && _gl_ready) redraw();
      }
    }
  }

  void loop() {
    pthread_setname_np(pthread_self(), "fpv screen");  // its CPU, apart from the others' (top -H)
    // Keep the video producer ahead of ordinary application work but
    // below the receiver and decoder (-10). Only this thread changes.
    const auto tid = static_cast<id_t>(gettid());
    if (getpriority(PRIO_PROCESS,tid) > -4 && setpriority(PRIO_PROCESS,tid,-4) != 0)
      KP_LOGW("screen: video thread priority request refused");
    float inset = 0;
    auto t_prev = Clock::now();
    bool live = false;  // a frame within kStaleSeconds
    for (;;) {
      bool cleared = false, dirtied = false, animating;
      double draw_start = 0;
      ViewOpts view;
      Scene scene;
      float inset_to;
      {
        std::unique_lock<std::mutex> l(_m);
        const auto ready = [&] {
          return _stop || _win_next_set || _handover.came().rows.any() || _clear || _dirty;
        };
        animating = inset != _inset_to;
        // No timer-driven stale-video fade in XR. Only window movement can
        // animate without input. Cap those redraws at 60 Hz and wake on data.
        const bool disconnected = _win && _surf == EGL_NO_SURFACE;
        if (disconnected) {
          // Keep the original stale deadline even if a failed
          // producer and a quiet receiver coincide. No timer when healthy.
          using namespace std::chrono;
          auto wake = _attach_failures ? _last_attach + milliseconds(50 << _attach_failures)
                                       : Clock::now() + milliseconds(50);
          if (live) wake = std::min(wake, stale_deadline());
          _cv.wait_until(l, wake, ready);
        } else if (animating) _cv.wait_until(l, t_prev + std::chrono::microseconds(16667), ready);
        else if (live) _cv.wait_until(l, stale_deadline(), ready);
        else _cv.wait(l, ready);
        // Let strips merge until the next refresh pulse.
        const auto &came = _handover.came();
        if (_surf != EGL_NO_SURFACE && came.rows.any() && !came.whole && !came.resumed && !_stop && !_win_next_set && !_clear) {
          // Let post() merge newer rows while waiting. A fallback timeout covers
          // session transitions where OpenXR stops before the window is detached.
          const auto posted = came.posted_t;
          _waitingForStrip = true;
          const auto ticket = _xr->ticket();
          l.unlock();
          const double start = now_s();
          const float hz = _display_hz.load();
          _xr->takeStrip(ticket, RefreshGate::remaining(hz, start - posted), hz);
          l.lock();
          _waitingForStrip = false;
        }
        // The decoder may have replaced the entire batch during the wait.
        if (came.resumed) _xr->resume(_display_hz.load());
        if (_stop) break;
        if (_win_next_set) {
          ANativeWindow *nw = _win_next;
          _win_next = nullptr;
          _win_next_set = false;
          const uint64_t seq = _win_seq;
          l.unlock();
          _surface_retry = false;
          _card_retry = false;
          _attach_failures = 0;
          take_window(nw);
          l.lock();
          _win_done = seq;
          _done.notify_all();
        } else if (disconnected && (!_attach_failures ||
                   Clock::now() - _last_attach >= std::chrono::milliseconds(50))) {
          // Fresh work wakes us early. Keep accepting rows while unavailable
          // and never hold the decoder lock during driver calls.
          l.unlock();
          attach_surface();
          _last_attach = Clock::now();
          _attach_failures = std::min(_attach_failures + 1, 4);
          l.lock();
          if (_stop || _win_next_set) continue;
        }
        if (came.rows.any() && !came.whole) draw_start = now_s();
        if (!_tex_stale && _gl_ready && _surf != EGL_NO_SURFACE)
          _handover.take_for_upload(_picture);
        else
          _handover.take(_picture);
        cleared = _clear.load(std::memory_order_relaxed);
        if (cleared) _clear.store(false, std::memory_order_relaxed);
        dirtied = _dirty;
        _dirty = false;
        view = _view;
        scene.preview = _preview;
        scene.label = _label;
        inset_to = _inset_to;
        if (_inset_snap) inset = inset_to;
        _inset_snap = false;
      }
      const auto now = Clock::now();
      // Elapsed time for the preview animation.
      const float dt = animating ? std::min(std::chrono::duration<float>(now - t_prev).count(), 0.05f) : 0.f;
      t_prev = now;
      const bool got = _picture.came.rows.any();
      const bool gone = cleared && !got;
      if (gone) _picture.rgbx.clear();
      const bool was_live = live;
      live = (got || (was_live && !cleared)) && now < stale_deadline();
      if (live != was_live) _picture_generation.fetch_add(1, std::memory_order_relaxed);
      const float istep = dt / kInsetSeconds;
      inset = inset < inset_to ? std::min(inset_to, inset + istep) : std::max(inset_to, inset - istep);
      if (_surf == EGL_NO_SURFACE || !_gl_ready) {
        if (got) _tex_stale = true;  // rows that changed meanwhile: all of it goes up when there is a surface
        continue;
      }
      const auto &pixels = _picture.rgbx;
      if (_tex_stale && !pixels.empty()) {
        _gl.upload(pixels.data(), _picture.width, _picture.height);
        _tex_stale = false;
      } else {
        for (const Rows &r : _picture.came.rows.part)
          if (!r.empty()) _gl.upload(pixels.data(), _picture.width, _picture.height, r.lo, r.hi);
      }
      // NTSC at 120 Hz normally replaces a row every two draws. Make one
      // nonblocking check after a short upload. No extra pulse or swap.
      _stripPost = 0;
      const bool track_strips = got && !_picture.came.whole && !_picture.came.resumed && !_picture.layer &&
          !_picture.age.missing && !dirtied && !cleared && _display_hz.load() == 120 &&
          _picture.width == 720 && _picture.height == 484;
      if (track_strips) {
        Rows extra{};
        if (now_s() - draw_start < .00040) {
          std::unique_lock l(_m, std::try_to_lock);
          if (l && !_dirty && !_clear && !_stop && !_win_next_set && !_closing && !_reopening) {
            const double post = _handover.came().posted_t;
            extra = _handover.take_due_strip(_picture, _priorRows, _olderRows);
            if (!extra.empty()) _stripPost = post;
          }
        }
        if (!extra.empty()) _gl.upload(pixels.data(), _picture.width, _picture.height, extra.lo, extra.hi);
      }
      _gl.set_layer(_picture.layer);
      if (gone) _gl.clear();
      EGLint sw = _xr_width, sh = _xr_height;
      if (sw <= 0 || sh <= 0) {
        eglQuerySurface(_dpy, _surf, EGL_WIDTH, &sw);
        eglQuerySurface(_dpy, _surf, EGL_HEIGHT, &sh);
        _xr_width = sw;
        _xr_height = sh;
      }
      scene.inset = inset * inset * (3 - 2 * inset);  // smoothstep
      scene.live = live;
      scene.bright = _xr->brightness.load(std::memory_order_relaxed);
      present(view, scene, sw, sh, cleared || dirtied, track_strips);
    }
    dvr_screen_context(EGL_NO_CONTEXT);
    if (_gl_ready && _surf != EGL_NO_SURFACE) _gl.destroy();
    drop_surface();
    if (_dpy != EGL_NO_DISPLAY) {
      if (_ctx != EGL_NO_CONTEXT) eglDestroyContext(_dpy, _ctx);
      eglTerminate(_dpy);
    }
    std::lock_guard<std::mutex> l(_m);
    if (_win_next) ANativeWindow_release(_win_next);
    _win_next = nullptr;
    _win_done = _win_seq;
    _done.notify_all();
  }

  const std::function<int()> _usb_core;
  RefreshGate *const _xr;
  std::mutex _m;
  std::atomic<int64_t> _picture_generation{0};
  std::condition_variable _cv, _done;
  // handed over under _m
  ANativeWindow *_win_next = nullptr;
  bool _win_next_set = false;
  uint64_t _win_seq = 0, _win_done = 0;
  PictureHandover _handover;         // what the decoder has sent since the render thread's last look
  LatencyStats _lat_shown;           // the last window's (latency_json)
  std::atomic<bool> _clear{false};  // written under _m, also checked after upload
  bool _dirty = false, _stop = false;
  bool _waitingForStrip = false;  // under _m
  std::atomic<float> _display_hz{0};  // set_display_hz (0: not said)
  std::atomic<bool> _pacing{false};
  Clock::time_point _quiet_until{};
  bool _first_watch = false;  // under _m
  bool _closing = false, _reopening = false;  // under _m, until close and first new rows respectively
  ViewOpts _view;
  float _inset_to = 0;
  bool _inset_snap = false;
  Preview _preview;
  std::string _label;
  // render thread only
  double _stripPost = 0;
  ChangedRows _priorRows{}, _olderRows{};
  XrSurfaceTiming _surface_timing;
  FieldPacer _pacer;
  bool _timingActive = false;
  EGLint _xr_width = 0, _xr_height = 0;
  EGLDisplay _dpy = EGL_NO_DISPLAY;
  EGLConfig _cfg = nullptr;
  EGLContext _ctx = EGL_NO_CONTEXT;
  EGLSurface _surf = EGL_NO_SURFACE;
  ANativeWindow *_win = nullptr;
  VideoRenderer _gl;
  bool _gl_ready = false, _tex_stale = false;
  bool _surface_retry = false;  // render thread only, rearmed by a successful swap or new window
  bool _card_retry = false;     // same rearm rule, independent of EGL surface recovery
  Clock::time_point _last_attach{};
  int _attach_failures = 0;  // deferred attempts since last successful swap, capped at 800 ms idle
  TakenPicture _picture;       // the picture in hand, whole (rows go up as they change; all of it after a GL restart)
  DrawingThreads _threads;     // this one and the GPU driver's, off the USB's core
  // the picture's delay (latency.h)
  LatencyMeter _lat;
  double _lat_t0 = 0;
  float _refresh_hz = 0;  // the display's, as last known (refresh_hz)
  std::thread _th;
};

}  // namespace kp
