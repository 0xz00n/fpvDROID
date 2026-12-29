// fpvDROID screen: front-buffer drawing, what Vsync off does where the phone can. The window surface is made
// single-buffered, so that what is drawn goes straight into the buffer the display shows, with no queue and no
// compositor frame in between (where the compositor gives the picture an overlay of its own). The screen then
// draws each strip as it comes, over its own part of the screen only (VideoRenderer::draw_band). The tearing that
// goes with it runs across the picture's lines (the panel scans along its long side).
//
// Measured on a Pixel 8 Pro at 120 Hz, by the app's own readout: the picture's top line is drawn 5 ms after the
// adapter took it, where through the compositor it is shown after 34 ms. It costs a quarter of a core more (a draw
// and a wait for the GPU for every strip).
//
// How: EGL_KHR_mutable_render_buffer makes the window surface single-buffered from the next swap (on Android: the
// window's buffer queue in shared-buffer mode). Each swap after that hands the compositor that one buffer again,
// with nothing to wait for, so that it and the display know it has changed.
//
// The swap comes before the wait for the GPU, not after it (up to v1.3.1). ANGLE (OpenGL ES on the phone's Vulkan driver)
// takes a single-buffered swap for a glFlush, which hands the buffer over only if there is drawing left to submit: once a
// fence has been waited for there is none, and the swap does nothing. Nor is a glFlush of our own put before the wait:
// Adreno's driver hands the buffer over at that and at the swap, and the compositor gets each strip twice (seen on an LG
// G7).
//
// EGL lets a driver do nothing at all on a single-buffered swap, so the first swaps are checked. Where they do not reach
// the compositor, the strips go up through it, as on a phone that has no front-buffer drawing. Not with
// EGL_ANDROID_front_buffer_auto_refresh in their place: the compositor then takes the buffer at every refresh, but as a
// frame with nothing changed (no damage), and a display that skips such frames holds what it shows until something else
// on the screen changes. A Pixel 10 Pro XL's picture stood still that way until the screen was tapped (v0.1.1), and a
// Galaxy S24 FE showed none (v1.3.1, issue 218).
//
// Android never makes another buffer in place of the shared one. Once it wants the window's buffers otherwise than that one
// is (their size, format or usage), a swap fails (the system's log: "dequeueBuffer: cannot re-allocate a shared buffer";
// ours: EGL_BAD_SURFACE, on a Galaxy S24 Ultra), and only the end of the EGL surface lets go of that buffer. So at a failed
// swap the screen makes another surface. Up to v1.4.0 it did not: in that phone's log every swap failed for 3 minutes, from
// just after a plug-in until the app was started again. The window may stay in shared-buffer mode over that (leave), and
// whether every driver then has a buffer for the next surface is not known: where they keep failing, front-buffer drawing
// is given up on that window.
#pragma once
#include <EGL/egl.h>

#include <cstdint>

namespace kp {

class DisplayTiming;

// All of it on the thread that draws. Whether front-buffer drawing is asked for is the screen's to know; whether
// this phone's swaps reach the compositor is this one's, for the screen's whole life.
class FrontBuffer {
public:
  // This EGL has the way to it (EGL_KHR_mutable_render_buffer) ...
  static bool available(EGLDisplay dpy);
  // ... with an EGL config whose window surfaces can be made single-buffered: the screen picks such a one at its
  // fresh start of EGL on the window.
  static bool config_can(EGLDisplay dpy, EGLConfig cfg);
  // On the surface just made (current in ctx, of config cfg), whose timing tells its window's frame number: on() says
  // whether it came on, and the surface then shows black. Where the device cannot (no EGL_KHR_mutable_render_buffer, the
  // surface stays double-buffered, its swaps were lost) or it was given up, the log says so and the picture goes up as
  // without it. False: its swap failed (eglGetError), and the surface is no good.
  bool start(EGLDisplay dpy, EGLSurface surf, EGLContext ctx, EGLConfig cfg, const DisplayTiming &timing);
  // Where it is on, or its start failed: off again, before the surface goes and its window gets another (Vsync switched
  // on, a failed swap). The window would keep the one shared buffer for that next surface.
  void leave(EGLDisplay dpy, EGLSurface surf);
  // The surface is gone.
  void stop() {
    _on = false;
    _unchecked = 0;
  }
  bool on() const { return _on; }
  // What was drawn, to the display: the buffer to the compositor again, and back once the GPU has done the drawing, which
  // is then in the buffer the display shows. The first ones after start are checked to reach the compositor, by the
  // window's frame number. False: the swap failed (eglGetError).
  bool present(EGLDisplay dpy, EGLSurface surf, const DisplayTiming &timing);
  // Those did not reach the compositor: the display may then show nothing new. Front-buffer drawing is to be left (a
  // fresh surface), and does not start again.
  bool swaps_lost() const { return _lost; }
  // Its surfaces keep failing: it does not start again on this window ...
  void give_up() { _given_up = true; }
  // ... but may on another.
  void new_window() { _given_up = false; }

private:
  static constexpr int kChecks = 8;  // swaps without the frame number moving that make them lost

  void check(const DisplayTiming &timing);

  bool _on = false;
  bool _lost = false;    // swaps_lost: for good
  bool _given_up = false;  // give_up: until new_window
  int _unchecked = 0;    // swaps left to see the frame number move in (0: none are checked)
  uint64_t _frame0 = 0;  // the window's next frame number once front-buffer drawing was on
};

}  // namespace kp
