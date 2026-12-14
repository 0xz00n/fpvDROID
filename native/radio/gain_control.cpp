#include "gain_control.h"

#include <algorithm>

namespace kp {

namespace {
const float kGrown = static_cast<float>(std::pow(10.0, GainControl::kRung / 20));  // a rung, as a size ratio
}

void GainControl::watch_started(double hz) {
  _hdz.reset();
  if (std::fabs(hz - _hz) <= kSameCarrierHz) {
    changed();  // the rung stays; the reading starts over with the new stream
    return;
  }
  _c = Carrier();
  _hz = hz;
}

void GainControl::stream_is(double fs, double shift_hz) {
  const bool held = fs >= kHoldFs && std::fabs(shift_hz) >= kHoldHz;
  if (held == _held) return;
  _held = held;
  changed();
}

GainControl::Setting GainControl::for_tune(bool watching) {
  const double hand = _hand_db.load();
  Setting s;
  s.chip = hand < 0 && !_enabled.load();
  s.db = hand >= 0 ? hand : watching ? picked_db() : kScan;
  _asked_db = s.db;
  return s;
}

// (A sample's power is made in a statement of its own and added in the next. Written into the sum's own statement, a
// phone's compiler makes one fused multiply-add of the two or keeps them apart as it happens to lay the loop out, and
// a reading's last bits went by how many samples a call was given.)
void GainControl::look(const std::complex<float> *iq, size_t n, Looked &to, size_t stride) {
  float s1r = to.s1r, s1i = to.s1i, s2 = to.s2;
  size_t looked = to.n;
  for (size_t i = 0; i < n; i += stride, looked++) {
    const float r = iq[i].real(), q = iq[i].imag();
    const float power = r * r + q * q;
    s1r += r;
    s1i += q;
    s2 += power;
  }
  to = {s1r, s1i, s2, looked};
}

// A bank's sums into the reading and the glance under way, less the DC line of the reading before: over the samples
// looked at, |x - dc|^2 adds up to the sum of |x|^2, less 2 (dc_r sum of I + dc_i sum of Q), plus n |dc|^2.
void GainControl::Path::add(const Looked &l) {
  const double dr = dc_r, di = dc_i;
  const double q2 =
      std::max(0.0, l.s2 - 2 * (dr * l.s1r + di * l.s1i) + static_cast<double>(l.n) * (dr * dr + di * di));
  s1r += l.s1r;
  s1i += l.s1i;
  s2 += q2;
  n += l.n;
  g2 += q2;
  gn += l.n;
}

bool GainControl::watch(const Looked &a, const Looked *b, double at_db, int64_t t_ms) {
  Carrier &c = _c;
  // held: kTop at once, from whatever rung the carrier had
  if (_held && ours() && c.db != kTop) {
    c.db = kTop;
    c.down_wait = kDownMs, c.down_ms = -1;
    changed();
    return true;
  }
  // while the gain is the app's, only banks the chip took at its pick
  if (ours() && !(at_db >= 0 && std::fabs(at_db - c.db) < kStampDb)) return false;
  if (c.t0 < 0) c.t0 = c.g0 = t_ms;
  c.path[0].add(a);
  if (b) c.path[1].add(*b);
  // The glance: a collapse of the stream answered without waiting for the reading to end.
  if (t_ms - c.g0 >= kGlanceMs) {
    float glance = 0;
    for (Path &p : c.path) {
      if (p.gn) glance = std::max(glance, static_cast<float>(std::sqrt(p.g2 / static_cast<double>(p.gn))));
      p.g2 = 0, p.gn = 0;
    }
    c.g0 = t_ms;
    if (ours() && c.db < kTop && glance <= kDeep) {
      c.size = glance;
      return step_up(t_ms);
    }
  }
  if (t_ms - c.t0 < kWindowMs) return false;
  const int64_t len = t_ms - c.t0;
  // The reading: each path's size less its DC line; the stronger path's is the stream's.
  c.size = 0;
  for (Path &p : c.path) {
    if (!p.n) continue;
    c.size = std::max(c.size, static_cast<float>(std::sqrt(p.s2 / static_cast<double>(p.n))));
    p.dc_r = static_cast<float>(p.s1r / static_cast<double>(p.n));
    p.dc_i = static_cast<float>(p.s1i / static_cast<double>(p.n));
  }
  next_window(t_ms);
  if (!ours() || _held) {  // by hand, the chip's own, or held at kTop: read, never moved
    c.low_n = c.dip_n = 0;
    c.over_ms = 0;
    return false;
  }
  // up: at once for a collapse, after kUpReadings readings in a row for a stream that the rung above has room for
  c.low_n = c.size <= kUp ? c.low_n + 1 : 0;
  if (c.db < kTop && (c.size <= kDeep || c.low_n >= kUpReadings)) return step_up(t_ms);
  // down: at the ceiling for c.down_wait, readings under it taking back kLeak times their time; a dip that the rung
  // below would answer with a step up starts the wait again
  if (c.down_ms >= 0 && t_ms - c.down_ms >= kBounceMs) c.down_wait = kDownMs, c.down_ms = -1;
  c.dip_n = c.size <= kUp * kGrown ? c.dip_n + 1 : 0;
  if (c.size >= kDown) c.over_ms += len;
  else c.over_ms = std::max<int64_t>(0, c.over_ms - kLeak * len);
  if (c.dip_n >= kUpReadings || c.size <= kDeep * kGrown) c.over_ms = 0;
  if (c.db <= kLow || c.over_ms < c.down_wait) return false;
  c.db -= kRung;
  c.down_ms = t_ms;
  changed();
  return true;
}

// Up from the reading (or glance) in c.size: one rung, or two from kLow when even kTop would have room. A step up that
// undoes a step down within kBounceMs doubles the wait before the next step down.
bool GainControl::step_up(int64_t t_ms) {
  Carrier &c = _c;
  if (c.down_ms >= 0 && t_ms - c.down_ms < kBounceMs) c.down_wait = std::min(2 * c.down_wait, kDownMaxMs);
  c.down_ms = -1;
  c.db += kRung;
  if (c.db < kTop && c.size * kGrown <= kUp) c.db += kRung;
  changed();
  return true;
}

// The next reading begins with the samples after t_ms (< 0: with the next ones read).
void GainControl::next_window(int64_t t_ms) {
  for (Path &p : _c.path) p.restart();
  _c.t0 = t_ms;
}

// The pick has changed, or the stream is a new one: what was read goes.
void GainControl::changed() {
  _c.low_n = _c.dip_n = 0;
  _c.over_ms = 0;
  next_window(-1);
  for (Path &p : _c.path) p.g2 = 0, p.gn = 0;
  _c.g0 = -1;
}

}  // namespace kp
