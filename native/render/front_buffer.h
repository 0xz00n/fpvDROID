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
// Not EGL_ANDROID_front_buffer_auto_refresh, where that can be helped. With it, Android drops every swap after the
// first (libgui's Surface::queueBuffer), and the compositor takes the buffer at every refresh instead, but as a
// frame with nothing changed (no damage): a display that skips such frames holds the picture until something else
// on the screen changes. Seen on a Pixel 10 Pro XL with v0.1.1: the picture full size (the menu closed) stood still
// until the screen was tapped, whose MENU button is such a change. EGL lets a driver do nothing at all on a
// single-buffered swap, though, so the first swaps are checked; where they do not reach the compositor, front-buffer
// drawing is started again with auto refresh, as before.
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
  // On the surface just made (current in ctx, of config cfg), whose timing tells its window's frame number. True: it
  // is on, and the surface shows black. Where the device cannot (no EGL_KHR_mutable_render_buffer, or the surface
  // stays double-buffered), the log says so and the picture goes up as without it.
  bool start(EGLDisplay dpy, EGLSurface surf, EGLContext ctx, EGLConfig cfg, const DisplayTiming &timing);
  // The surface is gone.
  void stop() {
    _on = _lost = false;
    _unchecked = 0;
  }
  bool on() const { return _on; }
  // Returns once the GPU has done what it was given so far: then it is in the buffer the display shows. False: it
  // had not after timeout_ms.
  static bool wait_drawn(int timeout_ms);
  // After each swap that went through (front buffer: the buffer to the compositor again). The first ones after start
  // are checked by the window's frame number.
  void swapped(const DisplayTiming &timing);
  // Those did not reach the compositor (the frame number stayed where it was): the display may then show nothing
  // new. Front-buffer drawing is to be started again (a fresh surface), which from then on asks for auto refresh.
  bool swaps_lost() const { return _lost; }

private:
  static constexpr int kChecks = 8;  // swaps without the frame number moving that make them lost

  bool _on = false;
  bool _auto_refresh = false;  // the compositor takes the buffer at every refresh: once swaps were lost, for good
  bool _lost = false;          // swaps_lost
  int _unchecked = 0;          // swaps left to see the frame number move in (0: none are checked)
  uint64_t _frame0 = 0;        // the window's next frame number once front-buffer drawing was on
};

}  // namespace kp
