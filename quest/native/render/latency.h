// Picture delay in the Signal figures. On Quest, Screen measures from the adapter's estimated sample times
// (LineTimes, video.h) to the return of eglSwapBuffers. GPU completion and the surface latch are separate
// observations in the optional trace (xr_surface_timing.h). Neither measures light from the panel.
//
// The top and bottom figures are medians. A whole field must have its last line before the first can go up.
// With progressive updates each strip can go up with the next draw. To catch late strips between the ends,
// also measure the 95th percentile across all parts, each from its oldest line.
#pragma once
#include <string>
#include <vector>

namespace kp {

// A delay (ms) at the two ends of the picture, its top line and its bottom line: medians; and what the slowest
// twentieth of its parts took longer than (strips; without them, whole pictures).
struct Delay {
  float top = 0, bottom = 0, slow = 0;
};

// Over one window (LatencyMeter::take): ms; 0 where there were none.
struct LatencyStats {
  float seconds = 0;
  int presents = 0;
  Delay handed;          // estimated sample time to the return of eglSwapBuffers
  float refresh_hz = 0;  // at the end of the window, zero if unknown
};

std::string latency_json(const LatencyStats &s);

// The lines of the picture that are new to the screen, by when the adapter took them (steady clock, s; 0: not known).
struct NewLines {
  static constexpr int max_parts = 4096;
  double top_t = 0, bottom_t = 0;  // the picture's top / bottom line (0: not among them)
  std::vector<double> parts;  // first sample time of each strip or whole picture

  // Lines that came after these: of two tops, or two bottoms, theirs counts.
  void add(const NewLines &later);
};

class LatencyMeter {
public:
  // The render thread supplies the steady-clock time in seconds after each successful video swap.
  void presented(double when, const NewLines &lines);
  LatencyStats take(double now, float refresh_hz);

private:
  std::vector<float> _top, _bottom, _parts;
  int _presents = 0;
  double _t0 = 0;
};

}  // namespace kp
