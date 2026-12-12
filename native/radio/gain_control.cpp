#include "gain_control.h"

#include <algorithm>

namespace kp {

void GainControl::watch_started(double hz) {
  _hdz.reset();
  if (std::fabs(hz - _hz) <= kSameCarrierHz) return;
  _c = Carrier();
  _hz = hz;
}

GainControl::Setting GainControl::for_tune(bool watching) {
  const double hand = _hand_db.load();
  Setting s;
  s.chip = hand < 0 && !_enabled.load();
  s.db = hand >= 0 ? hand : watching ? picked_db() : kHigh;
  _asked_db = s.db;
  return s;
}

// (The square of a sample's power is made in a statement of its own and added in the next. Written into the sum's
// own statement, a phone's compiler makes one fused multiply-add of the two or keeps them apart as it happens to
// lay the loop out, and a reading's last bits went by how many samples a call was given.)
void GainControl::look(const std::complex<float> *iq, size_t n, Looked &to, size_t stride) {
  float s4 = to.s4, p2 = to.p2, pw = to.pw;
  size_t looked = to.n;
  for (size_t i = 0; i < n; i += stride, looked++) {
    const float a = iq[i].real() * iq[i].real(), b = iq[i].imag() * iq[i].imag();
    const float squared = (a + b) * (a + b);
    s4 += a * a + b * b;
    p2 += squared;
    pw += a + b;
  }
  to = {s4, p2, pw, looked};
}

bool GainControl::watch(const Looked &looked, int64_t t_ms) {
  Carrier &c = _c;
  if (t_ms < c.settle_ms) return false;
  if (c.t0 < 0) c.t0 = t_ms;
  c.s4 += looked.s4;
  c.p2 += looked.p2;
  c.pw += looked.pw;
  c.n += looked.n;
  if (t_ms - c.t0 < kWindowMs) return false;
  c.shape = c.p2 > 0 ? static_cast<float>(c.s4 / c.p2) - 0.75f : 0.f;
  c.size = c.n ? static_cast<float>(std::sqrt(c.pw / static_cast<double>(c.n))) : 0.f;
  const bool clipped = c.shape < kClipped && c.size > kClipSize;
  next_window(t_ms);
  if (!ours()) return false;  // by hand, or the chip's own: read, never moved
  if (!c.low) {
    c.clipped_n = clipped ? c.clipped_n + 1 : 0;
    if (c.clipped_n < kClippedWindows) return false;
    if (c.up_ms >= 0 && t_ms - c.up_ms < kBounceMs) c.margin = std::max(c.margin * 0.5f, kMinMargin);
    c.clip_size = c.size;
    c.low = true;
    changed(t_ms);
    return true;
  }
  c.calm_n = !clipped && c.size * high_over_low() < c.margin * c.clip_size ? c.calm_n + 1 : 0;
  if (c.calm_n < kUpMs / kWindowMs) return false;
  c.low = false;
  c.up_ms = t_ms;
  changed(t_ms);
  return true;
}

void GainControl::next_window(int64_t t_ms) {
  _c.s4 = _c.p2 = _c.pw = 0;
  _c.n = 0;
  _c.t0 = t_ms;
}

void GainControl::changed(int64_t t_ms) {
  _c.settle_ms = t_ms + kSettleMs;
  _c.clipped_n = _c.calm_n = 0;
  next_window(-1);
}

}  // namespace kp
