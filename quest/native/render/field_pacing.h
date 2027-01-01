// Optional pacing of whole NTSC fields at 120 Hz. All times are seconds on the steady clock. The render thread
// estimates the next surface latch from earlier swaps (xr_surface_timing.h). The sample clock sets each field's
// deadline independently, so a late submission cannot push back the next field.
#pragma once

#include <cmath>
#include "handover.h"

namespace kp {

// The last sample of one complete, timed field. Zero asks Screen to submit immediately.
inline double field_sample(const TakenPicture &picture, float hz, double now) {
  const auto &batch = picture.came;
  const auto &lines = batch.lines;
  if (hz != 120 || picture.width != kPictureWidth || picture.height != kNtsc.window.frame_lines() || picture.layer ||
      !batch.single_field || batch.resumed || picture.age.missing || lines.parts.size() != 1 ||
      !batch.rows.all(picture.height))
    return 0;
  const double span = lines.bottom_t - lines.top_t;
  if (!(lines.top_t > 0 && span >= .014 && span <= .0165 && lines.bottom_t <= batch.posted_t && batch.posted_t <= now))
    return 0;
  return lines.bottom_t;
}

// Render thread only. Fold old composition latch timestamps onto the
// measured Quest 120 Hz grid. Each new observation corrects the phase.
// Without a recent, consistent history the ordinary immediate path wins.
class FieldPacer {
  static constexpr double period = .008350;
  double _phase = 0, _last = 0;
  unsigned _observations = 0;
  bool _near = false;
  double _previous = 0;
  double nearest(double t) const { return _phase + std::round((t - _phase) / period) * period; }

public:
  void observe(double latch) {
    if (!(latch > _last) || !std::isfinite(latch)) return;
    if (!_observations || latch - _last > .100) {
      _phase = _last = latch;
      _observations = 1;
      _near = false;
      return;
    }
    const double predicted = nearest(latch);
    const double error = latch - predicted;
    if (std::abs(error) > .0015) return;
    _last = latch;
    _phase = predicted + error / 8;
    if (_observations < 8) ++_observations;
  }

  // When to submit the field. Only near a latch can a small change in delivery time move it a whole refresh.
  // Defer those submissions by at most 2 ms. Zero leaves the ordinary immediate submission alone.
  double release(double sample, double now) {
    // A short interruption breaks the chain of consecutive fields. Keep
    // the measured clock but re-enter only at the normal threshold.
    if (sample - _previous > .021) _near = false;
    _previous = sample;
    if (_observations < 8 || !(sample >= _last && sample - _last < .180 && sample <= now)) {
      _near = false;
      return 0;
    }
    const double latch = nearest(sample);
    const double gap = latch - sample;
    // Once the deadline crosses the boundary, require a 600 us change
    // before re-entering. Otherwise small jitter can alternate 1/3 ticks.
    _near = gap >= -.001 && gap <= (_near ? .002 : .0014);
    const double due = std::min(latch + .0002, now + .002);
    return _near && due > now ? due : 0;
  }
};
}  // namespace kp
