// From the analog decoder to Screen::post. When the decoder sends strips with Vsync on, pass on just the
// finished field, with the first and last sample times of all its timed strips. A digital picture goes straight
// through. The return value identifies the picture to the DVR, or is zero if none was posted.
#pragma once
#include "video.h"

namespace kp {

// Keep the times between callbacks. The final Frame borrows the whole picture until show returns.
class FieldDelivery {
  bool _whole = true;
  int _height = 0, _next = 0;
  LineTimes _times{};

public:
  template<class Show> uint64_t post(const Frame &f, bool progressive, Show show) {
    if (f.width != kPictureWidth || f.layer ||
        (f.height != kNtsc.window.frame_lines() && f.height != kPal.window.frame_lines())) {
      _height = 0;
      return show(f);
    }
    // Never change delivery mode in the middle of a field or reuse timing
    // from an abandoned prefix. The decoder can restart at any point.
    if (!f.y0 || f.y0 != _next || f.height != _height) {
      _whole = !progressive;
      _times = {};
      _height = f.height;
    }
    _next = f.finished() ? 0 : f.y1;
    if (!_whole) return show(f);
    if (_times.t_first <= 0 && f.times.t_first > 0) _times.t_first = f.times.t_first;
    if (f.times.t_last > 0) _times.t_last = f.times.t_last;
    if (!f.finished()) return 0;
    Frame whole = f;
    whole.y0 = 0;
    whole.times = _times;
    return show(whole);
  }
};
}  // namespace kp
