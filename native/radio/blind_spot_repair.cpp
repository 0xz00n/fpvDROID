#include "blind_spot_repair.h"

#include <cmath>

#include "log.h"

namespace kp {

bool BlindSpotRepair::wanted(double shift_hz) const {
  return _wanted.load(std::memory_order_relaxed) && _allowed.load(std::memory_order_relaxed) &&
         std::fabs(shift_hz) < DcRestore::kNearHz;
}

void BlindSpotRepair::bank(const Stream &s, bool on, int64_t t_ms, std::vector<cf> &a, std::vector<cf> *b) {
  if (on != _on) {
    _on = on;
    for (auto &d : _path) d.reset(s.fs);
    _seen = _clipped = 0;  // (the stages count from their reset)
    KP_LOGI("radio: adapter's DC filter %s", on ? "undone" : "left as it is");
  }
  if (s.gain_db != _gain_db) {
    _gain_db = s.gain_db;
    for (auto &d : _path) d.at_gain(s.gain_db);
    _tau_us = _path[0].tau() * 1e6;  // (measured at that gain before: not a new measurement to log)
  }
  if (!on) return;
  _path[0].run(a.data(), a.size());
  if (b) _path[1].run(b->data(), b->size());
  if (t_ms - _look_ms < kLookMs) return;
  _look_ms = t_ms;
  log_news(_path[0].stats());
}

// What has changed about path A's stage since the last look.
void BlindSpotRepair::log_news(const DcRestore::Stats &s) {
  if (std::fabs(s.tau_us - _tau_us) > 0.05 * _tau_us) {
    KP_LOGI("radio: adapter's DC filter measured at %.1f us (was taken as %.1f)", s.tau_us, _tau_us);
    _tau_us = s.tau_us;
  }
  if (s.stepping != _stepping) {
    _stepping = s.stepping;
    KP_LOGI("radio: adapter's gain %s",
            s.stepping ? "is stepping (its own control): its DC filter is left as it is meanwhile"
                       : "keeps still again: its DC filter is undone");
  }
  const uint64_t seen = s.seen - _seen, clipped = s.clipped - _clipped;
  _seen = s.seen;
  _clipped = s.clipped;
  const bool overload = _overload ? clipped * 10 > seen : clipped * 2 > seen;
  if (overload != _overload) {
    _overload = overload;
    KP_LOGI("radio: signal %s for the adapter%s", overload ? "too strong" : "no longer too strong",
            overload ? " (its samples are clipped; made up where they are)" : "");
  }
}

}  // namespace kp
