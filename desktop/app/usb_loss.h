// fpvDROID desktop: does the USB link do so badly at 40 MS/s, by its lost blocks or its restarts, that the picture shows it.
// By the rules by which Auto leaves 40 (RateEvidence), for the watches that stay there all the same: HDZero's, and with 40
// chosen by hand.
//
// Only while the computer keeps up (KeepingUp): what gets lost while it does not is held against it, and not against the
// link too.
#pragma once
#include <cstdint>

#include "fallback_policy.h"
#include "radio_status.h"

namespace kp::desk {

class UsbLoss {
public:
  // It stays until the rule's ten seconds have had no bad one for so long, and no restart came. SIMULATED, with a loss near
  // the limit: going by the rule itself it would come and go up to 230 times an hour, so 1 to 5 times.
  static constexpr int64_t kCalmMs = 20'000;

  UsbLoss() = default;
  void clear() { *this = UsbLoss(); }  // no such watch, or another link: nothing that was seen says anything of what comes
  // Once a status poll of a watch. stays: it does not go to 20 by itself. behind: the computer is not keeping up.
  bool update(const RadioStatus &st, bool stays, bool behind, int64_t now_ms) {
    if (!stays || !st.usb3 || st.watch_msps != 40) return clear(), false;
    // (counts that went back: the adapter was opened anew, in the same port, or the session would have called clear())
    const bool anew = behind || st.stream_dropped < _lost || st.restarts < _restarts;
    // The seconds that were bad before that still count for a while, and are no news any more after it.
    if (st.watch_hz != _hz || (anew && now_ms - _bad_at >= kCalmMs)) *this = UsbLoss(st, now_ms);
    if (anew) _evidence.new_stream(now_ms), _since = {}, _restarts = st.restarts;
    _lost = st.stream_dropped;
    if (behind) return false;
    const auto lost = static_cast<uint64_t>(_lost);
    bool over = _evidence.lost(now_ms, lost, st.video.locked) == LostBlocksRule::Says::FallBack;
    _since.poll(now_ms, lost, _evidence.age_ms(now_ms) >= RateEvidence::kGraceMs);
    bool bad = _since.bad_seconds() > 0;
    for (; _restarts < st.restarts; _restarts++) over |= _evidence.restarted(now_ms), bad = true;
    if (bad) _bad_at = now_ms;
    _loses = (over && bad) || (_loses && now_ms - _bad_at < kCalmMs);
    return _loses;
  }

private:
  UsbLoss(const RadioStatus &st, int64_t now_ms)
      : _evidence(now_ms, FallbackRule::Computer), _hz(st.watch_hz), _lost(st.stream_dropped), _restarts(st.restarts) {}

  RateEvidence _evidence{0, FallbackRule::Computer};
  LossKeptUpRule _since;  // the same seconds, but only those since it last began anew: whether it goes on losing
  double _hz = 0;
  int64_t _lost = 0, _restarts = 0, _bad_at = 0;
  bool _loses = false;
};

}  // namespace kp::desk
