// fpvDROID decoder: the picture's black and white points. See picture_levels.h.
#include "picture_levels.h"

#include <algorithm>

namespace kp {

PictureLevels::PictureLevels(double fs) : _fs(fs) {}

void PictureLevels::set_on(bool on) {
  if (on == _on) return;
  _on = on;
  _use = 0;
  _passing = {};  // (what was there as it was switched off says nothing of now)
  restart_count();
}

void PictureLevels::set_std(const VideoStd &s) {
  _window = s.window;
  const double period = _fs / s.fsc;  // samples
  _box = std::max(1, static_cast<int>(period));
  _part = static_cast<float>(period - _box);
  const double a0 = s.window.start_us * 1e-6 * _fs, aw = s.window.width_us * 1e-6 * _fs;
  _from = a0 + aw * kFrom - period / 2;
  _step = aw * (kTo - kFrom) / (kPoints - 1);
  _line_s = 1 / s.lit_lines_hz();
  _in = static_cast<float>(_line_s / kInS);
  restart_count();
}

void PictureLevels::restart_count() {
  _points.clear();
  _held.clear();
  _lines = 0;
  _last.reset();
}

void PictureLevels::line(int64_t k, const SampleRings &R, double ls, const BrightnessScale &scale, bool locked,
                         bool clean) {
  if (!_on || !_window.lit(k)) return;
  if (_learned) _use = std::min(1.f, _use + _in);  // (eased in once, as the range is first learned)
  if (!clean) {
    // what was counted so far is let go (an update, and two in a row, are of a clean signal only)
    if (_lines || _last) restart_count();
    _passing.unclean(whitest(), _line_s);
    return;
  }
  if (!locked) return;
  _odd = !_odd;
  if (_odd) return;
  if (!(scale.span > 0)) return;
  const int64_t first = static_cast<int64_t>(ls + _from);
  const int64_t last = static_cast<int64_t>(ls + _from + _step * (kPoints - 1)) + _box + 1;
  if (!R.has(first, last)) return;
  // a point's mean to black-to-white units: (sign * sum / period - blank) / span
  const float per = 1.f / (_box + _part), gain = scale.sign * per / scale.span, off = scale.blank / scale.span;
  const float *lr = R.luma.data();
  int bins[kPoints];
  for (int q = 0; q < kPoints; q++) {
    const int64_t i = static_cast<int64_t>(ls + _from + _step * q);
    float sum = 0;
    for (int j = 0; j < _box; j++) sum += lr[(i + j) & R.mask];
    sum += _part * lr[(i + _box) & R.mask];
    bins[q] = LevelHistogram::bin(sum * gain - off);
    _points.add(bins[q]);
  }
  for (int q = 0; q + kHeld <= kPoints; q++) {
    const auto [lo, hi] = std::minmax_element(bins + q, bins + q + kHeld);
    _held.add(*hi - *lo <= kHeldBins ? *lo : 0);  // (an edge is no brightness, but a part of the picture all the same)
  }
  if (++_lines >= kUpdateLines) update();
}

// The brightest is the 99th percentile of what holds over kHeld points; a gap in that is looked for from the middle of
// the picture's brightnesses up to it.
PictureLevels::Seen PictureLevels::seen() const {
  const int top = _held.reached(kBrightest), end = _held.gap(_points.reached(0.5f), top, kGapBins, kGapShare);
  const auto white = [](int bin) { return std::clamp(LevelHistogram::level(bin), kWhiteLo, kWhiteHi); };
  return {std::clamp(LevelHistogram::level(_points.reached(kDarkest)), kBlackLo, kBlackHi), white(end), white(top)};
}

void PictureLevels::update() {
  const double s = 2 * kUpdateLines * _line_s;  // since the last one (every other line is measured)
  const Seen now = seen();
  const std::optional<Seen> last = _last;
  restart_count();
  _last = now;
  if (!last) return;
  // as far as both updates go
  const float black = std::max(now.black, last->black), past = std::min(now.past, last->past);
  const float white = _passing.seen(std::min(now.white, last->white), past, whitest(), s);
  if (!_learned) _camera = {black, std::max(white, black + kMinSpan)};
  _learned = true;
  if (black < _camera.black) _camera.black += kWiden * (black - _camera.black);
  if (white > _camera.white) _camera.white += kWiden * (white - _camera.white);
}

}  // namespace kp
