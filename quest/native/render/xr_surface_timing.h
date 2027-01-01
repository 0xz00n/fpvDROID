// Sample GPU completion on the OpenXR Android video surface. Query an old
// frame once, after swapping a newer one. No GPU waits or retries on pending
// timestamps, and no EGL timing calls between receiving a field and swapping.
#pragma once
#include <EGL/egl.h>
#include <EGL/eglext.h>
#include <array>
#include <chrono>
#include <cstdint>
#include "egl_ext.h"
#include "quest_trace.h"

namespace kp {
// Read each armed frame four successful swaps later. Redraws advance the ring too.
class SurfaceHistory {
public:
  struct Entry {
    EGLuint64KHR id{};
    double capture{}, swap{};
    bool wanted{};
  };
  Entry push(EGLuint64KHR id, double capture, double swap, bool wanted) {
    _entries[_head] = {id, capture, swap, wanted};
    _head = (_head + 1) % _entries.size();
    return _entries[_head];
  }

private:
  std::array<Entry, 5> _entries{};
  unsigned _head = 0;
};

class XrSurfaceTiming {
public:
  void attach(EGLDisplay dpy, EGLSurface surf) {
    *this = {};
    if (!egl_has(dpy, "EGL_ANDROID_get_frame_timestamps")) return;
    const auto supports = reinterpret_cast<PFNEGLGETFRAMETIMESTAMPSUPPORTEDANDROIDPROC>(
        eglGetProcAddress("eglGetFrameTimestampSupportedANDROID"));
    _next = reinterpret_cast<PFNEGLGETNEXTFRAMEIDANDROIDPROC>(eglGetProcAddress("eglGetNextFrameIdANDROID"));
    _times = reinterpret_cast<PFNEGLGETFRAMETIMESTAMPSANDROIDPROC>(eglGetProcAddress("eglGetFrameTimestampsANDROID"));
    if (!supports || !_next || !_times || !supports(dpy, surf, EGL_RENDERING_COMPLETE_TIME_ANDROID) ||
        !eglSurfaceAttrib(dpy, surf, EGL_TIMESTAMPS_ANDROID, EGL_TRUE))
      return;
    _latch = supports(dpy, surf, EGL_COMPOSITION_LATCH_TIME_ANDROID);
#ifdef FPVDROID_QUEST_TRACE
    _present = _latch && supports(dpy, surf, EGL_DISPLAY_PRESENT_TIME_ANDROID);
    _requested = _latch && supports(dpy, surf, EGL_REQUESTED_PRESENT_TIME_ANDROID);
    _armed = _next(dpy, surf, &_id);
#endif
    _enabled = true;
  }

  void reset() {
    _history = {};
    _armed = false;
    _lastLatch = 0;
  }
  double last_latch() const { return _lastLatch * 1.e-9; }

  // This context is the window's only producer. Get the next ID after
  // swapping. The debug trace also follows partial updates and redraw boundaries.
  void swapped(EGLDisplay dpy, EGLSurface surf, double capture, double swap, bool video) {
    if (!_enabled) return;
    const auto sample = _history.push(_id, _armed ? capture : 0., swap, _armed && video);
#ifdef FPVDROID_QUEST_TRACE
    _armed = _next(dpy, surf, &_id);
#else
    // Outside a trace Screen calls this only for paced whole fields.
    _armed = capture > 0 && _next(dpy, surf, &_id);
#endif
    if (capture > 0 && !_armed) _enabled = false;
    _lastLatch = 0;
    if (sample.wanted) {
      EGLint names[4] = {EGL_RENDERING_COMPLETE_TIME_ANDROID, EGL_COMPOSITION_LATCH_TIME_ANDROID};
      EGLint count = _latch ? 2 : 1;
      EGLnsecsANDROID ns[4]{};
#ifdef FPVDROID_QUEST_TRACE
      if (_present) names[count++] = EGL_DISPLAY_PRESENT_TIME_ANDROID;
      // Android supplies an automatic monotonic timestamp inside queueBuffer
      // when the producer does not explicitly set a presentation time. Read
      // it in the same delayed query, never in the path to the current swap.
      if (_requested) names[count++] = EGL_REQUESTED_PRESENT_TIME_ANDROID;
      const double before = now();
#endif
      const bool ok = _times(dpy, surf, sample.id, count, names, ns);
      const double after = now();
#ifdef FPVDROID_QUEST_TRACE
      trace::gpu.push(trace::ns(sample.swap), sample.id, ns[0], ns[1], _present ? ns[2] : 0, trace::ns(before),
                      trace::ns(after), ok, _requested ? ns[count - 1] : 0);
      if (!ok) _requested = false;
#endif
      if (!ok) {
        if (++_errors >= 3) _enabled = false;
        return;
      }
      if (sample.capture > 0 && ns[1] > 0 && ns[1] * 1.e-9 >= sample.capture && ns[1] * 1.e-9 <= after)
        _lastLatch = ns[1];
    }
  }

private:
  static double now() {
    return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
  }
  bool _enabled = false, _latch = false;
#ifdef FPVDROID_QUEST_TRACE
  bool _present = false, _requested = false;
#endif
  SurfaceHistory _history;
  bool _armed = false;
  unsigned _errors = 0;
  EGLuint64KHR _id = 0;
  int64_t _lastLatch = 0;
  PFNEGLGETNEXTFRAMEIDANDROIDPROC _next{};
  PFNEGLGETFRAMETIMESTAMPSANDROIDPROC _times{};
};
}  // namespace kp
