// fpvDROID screen: picture delay. See latency.h.
#include "latency.h"

#include <algorithm>
#include <cstddef>
#include <cstdio>

namespace kp {

namespace {
float ms_between(double from, double to) { return static_cast<float>((to - from) * 1e3); }

// The value a fraction q of the way up v (0.5: the median); 0 for none. Reorders v.
float quantile(std::vector<float> &v, double q) {
  if (v.empty()) return 0;
  const size_t k = std::min(v.size() - 1, static_cast<size_t>(q * static_cast<double>(v.size())));
  std::nth_element(v.begin(), v.begin() + static_cast<std::ptrdiff_t>(k), v.end());
  return v[k];
}

// ... the median, and the samples gone
float take_median(std::vector<float> &v) {
  const float m = quantile(v, 0.5);
  v.clear();
  return m;
}
}  // namespace

void NewLines::add(const NewLines &later) {
  if (later.top_t > 0) top_t = later.top_t;
  if (later.bottom_t > 0) bottom_t = later.bottom_t;
  // Bound the batch while the renderer is busy.
  if (parts.size() < max_parts) parts.insert(parts.end(), later.parts.begin(), later.parts.end());
}

void LatencyMeter::presented(double when, const NewLines &lines) {
  if (_t0 <= 0) _t0 = when;
  ++_presents;
  if (lines.top_t > 0) _top.push_back(ms_between(lines.top_t, when));
  if (lines.bottom_t > 0) _bottom.push_back(ms_between(lines.bottom_t, when));
  for (double first : lines.parts)
    if (first > 0) _parts.push_back(ms_between(first, when));
}

LatencyStats LatencyMeter::take(double now, float refresh_hz) {
  LatencyStats s;
  s.seconds = _t0 > 0 ? static_cast<float>(now - _t0) : 0.f;
  s.presents = _presents;
  s.handed = {take_median(_top), take_median(_bottom), quantile(_parts, 0.95)};
  s.refresh_hz = refresh_hz;
  _parts.clear();
  _presents = 0;
  _t0 = now;
  return s;
}

// Preserve Android's PictureDelay schema. OpenXR reports handoff only, even when the separate trace is enabled.
std::string latency_json(const LatencyStats &s) {
  const float per_s = s.seconds > 0 ? 1 / s.seconds : 0.f;
  char b[400];
  std::snprintf(b, sizeof b,
                "{\"presents_s\":%.0f,\"shown_s\":0,\"queued_top_ms\":%.1f,\"queued_bottom_ms\":%.1f,"
                "\"queued_slow_ms\":%.1f,\"shown_top_ms\":0.0,\"shown_bottom_ms\":0.0,\"shown_slow_ms\":0.0,"
                "\"expected_top_ms\":0.0,\"expected_bottom_ms\":0.0,\"expected_slow_ms\":0.0,"
                "\"refresh_hz\":%.1f,\"front\":false}",
                s.presents * per_s, s.handed.top, s.handed.bottom, s.handed.slow, s.refresh_hz);
  return b;
}

}  // namespace kp
