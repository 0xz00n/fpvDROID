#include "fallback_policy.h"

#include <cmath>

#include "log.h"

namespace kp {

void RateEvidence::new_stream(int64_t now_ms) {
  LossKeptUpRule kept_up = _kept_up;
  kept_up.new_stream();
  *this = RateEvidence(now_ms, _rule);
  _kept_up = kept_up;
}

bool RateEvidence::restarted(int64_t now_ms) {
  if (!past_grace(now_ms)) return false;
  _restarts.push_back(now_ms);
  while (now_ms - _restarts.front() > kWindowMs) _restarts.pop_front();
  return static_cast<int>(_restarts.size()) >= kFaults;
}

bool RateEvidence::poll_due(int64_t now_ms) {
  if (now_ms < _next_poll_ms) return false;
  _next_poll_ms = now_ms + kPollMs;
  return true;
}

LostBlocksRule::Says RateEvidence::lost(int64_t now_ms, uint64_t lost_total, bool picture) {
  using Says = LostBlocksRule::Says;
  const bool acting = past_grace(now_ms);
  if (_rule == FallbackRule::Computer) return _kept_up.poll(now_ms, lost_total, acting) ? Says::FallBack : Says::Nothing;
  if (picture) _picture_ms = now_ms;
  return _spells.poll(now_ms, lost_total, acting, _picture_ms >= 0 && now_ms - _picture_ms <= kPictureMs);
}

bool FallbackPolicy::active() const {
  std::lock_guard<std::mutex> l(_m);
  return _fb != Fallback::None;
}

bool FallbackPolicy::disabled() const {
  std::lock_guard<std::mutex> l(_m);
  return _disabled;
}

int FallbackPolicy::rate_for(int asked) const {
  std::lock_guard<std::mutex> l(_m);
  return _fb != Fallback::None && asked == 1 ? 2 : asked;
}

int FallbackPolicy::rate_for_new(int asked) const {
  std::lock_guard<std::mutex> l(_m);
  return _fb != Fallback::None && !over_with_new_watch() && asked == 1 ? 2 : asked;
}

bool FallbackPolicy::over_with_new_watch() const {
  return _rule == FallbackRule::Computer && _fb == Fallback::Evidence && _in_a_row < kInARow;
}

void FallbackPolicy::adapter_opened(const std::string &port) {
  std::lock_guard<std::mutex> l(_m);
  if (_rule == FallbackRule::Computer && port != _port) {
    _fb = Fallback::None;
    _disabled = false;
    _in_a_row = 0;
    _evidence.forget_seconds();
  }
  _port = port;
  if (_fb == Fallback::Evidence) _fb = Fallback::None;
}

void FallbackPolicy::watch_rate_set() {
  std::lock_guard<std::mutex> l(_m);
  _fb = Fallback::None;
  _in_a_row = 0;
  _evidence.forget_seconds();
}

uint64_t FallbackPolicy::late_busy(int64_t now_ms) const {
  std::lock_guard<std::mutex> l(_m);
  if (!_watching || _first_ms < 0) return 0;
  // from the earliest count that is both past the stream's first moments and within the window: the polls have
  // kept only the last kWindowMs as of the latest one, and the time since then takes more out
  for (const auto &m : _marks)
    if (m.ms - _first_ms >= kSettleMs && now_ms - m.ms <= kWindowMs) return _marks.back().lost_busy - m.lost_busy;
  return 0;
}

void FallbackPolicy::forget_marks() {
  _first_ms = -1;
  _marks.clear();
}

void FallbackPolicy::new_stream(int64_t now_ms) {
  _evidence.new_stream(now_ms);
  forget_marks();
}

void FallbackPolicy::watch_begins(double hz, bool may_fall_back) {
  std::lock_guard<std::mutex> l(_m);
  // (HDZero's watch and the stream test may not fall back: neither is the watch that did, nor goes on as it)
  const bool same = _watching && _may_fall_back && may_fall_back && std::fabs(hz - _hz) <= kSameHz;
  _hz = hz;
  if (same || !over_with_new_watch()) return;
  KP_LOGI("radio: a new watch: the fallback to 20 MS/s is over");
  _fb = Fallback::None;
}

void FallbackPolicy::watch_started(int64_t now_ms, bool may_fall_back) {
  std::lock_guard<std::mutex> l(_m);
  _watching = true;
  _may_fall_back = may_fall_back;
  new_stream(now_ms);  // (its first block gives the count to measure from)
}

void FallbackPolicy::port_reset(int64_t now_ms) {
  std::lock_guard<std::mutex> l(_m);
  new_stream(now_ms);
}

void FallbackPolicy::watch_ended() {
  std::lock_guard<std::mutex> l(_m);
  _watching = false;
  _may_fall_back = true;
  forget_marks();
}

// Evidence towards a fallback is only taken at 40 MS/s, in a watch that may fall back, and while falling back is still
// allowed.
bool FallbackPolicy::counts(double fs) const { return fs == RateEvidence::kFs && _may_fall_back && !_disabled; }

void FallbackPolicy::fall_back(Fallback to) {
  if (_fb != Fallback::Held) _fb = to;  // a held fallback stays held, whatever else is seen
  if (to == Fallback::Evidence) _in_a_row++;
  _evidence.forget_seconds();
  forget_marks();
}

const char *FallbackPolicy::until() const {  // (asked before fall_back())
  return _rule != FallbackRule::Computer ? "from now on"
         : _in_a_row + 1 < kInARow       ? "until the next channel or scan"
                                         : "until the adapter is opened again (it is not the first time in a row)";
}

bool FallbackPolicy::stream_restarted(int64_t now_ms, double fs) {
  std::lock_guard<std::mutex> l(_m);
  if (!counts(fs) || !_evidence.restarted(now_ms)) return false;
  KP_LOGW("radio: 40 MS/s restarted %d times in %lld s: watching at 20 MS/s %s", kFaults,
          static_cast<long long>(kWindowMs / 1000), until());
  fall_back(Fallback::Evidence);
  return true;
}

bool FallbackPolicy::poll_due(int64_t now_ms) {
  std::lock_guard<std::mutex> l(_m);
  return _evidence.poll_due(now_ms);
}

bool FallbackPolicy::blocks_lost(int64_t now_ms, double fs, uint64_t lost_total, double load, bool picture) {
  std::lock_guard<std::mutex> l(_m);
  if (_first_ms < 0) _first_ms = now_ms;
  // the blocks lost since the poll before are the host's doing only if it is busy (the stream's first poll: none)
  uint64_t lost_busy = 0;
  if (!_marks.empty()) {
    const Mark &before = _marks.back();
    lost_busy = before.lost_busy + (load > kBusyLoad && lost_total > before.lost ? lost_total - before.lost : 0);
  }
  _marks.push_back({now_ms, lost_total, lost_busy});
  while (now_ms - _marks.front().ms > kWindowMs) _marks.pop_front();
  if (!counts(fs)) return false;
  using Says = LostBlocksRule::Says;
  const Says says = _evidence.lost(now_ms, lost_total, picture);
  if (says != Says::FallBack && _evidence.age_ms(now_ms) >= kHoldsMs) _in_a_row = 0;
  if (says == Says::Nothing) return false;
  const bool fall = says == Says::FallBack;
  const Mark &from = _marks.front();
  const auto lost = static_cast<unsigned long long>(lost_total - from.lost);
  const double in_s = static_cast<double>(now_ms - from.ms) / 1000.0;
  if (_rule == FallbackRule::Computer)
    KP_LOGW("radio: 40 MS/s lost %llu blocks in %.1f s, %d or more in %d of the last %d s: watching at 20 MS/s %s", lost,
            in_s, static_cast<int>(LossKeptUpRule::kManyLost), _evidence.kept_up().bad_seconds(),
            LossKeptUpRule::kSeconds, until());
  else
    KP_LOGW("radio: 40 MS/s lost %llu blocks in %.1f s: %s", lost, in_s,
            fall                    ? "watching at 20 MS/s from now on"
            : says == Says::InGrace ? "a spell in the watch's first 10 s, noted"
                                    : "one spell, let pass (another within 40 s goes to 20 MS/s)");
  if (fall) fall_back(Fallback::Evidence);
  return fall;
}

void FallbackPolicy::receiver_stopped(Stopped why, bool watching, double fs) {
  std::lock_guard<std::mutex> l(_m);
  if (!watching || !_may_fall_back || _disabled) return;
  if (why == Stopped::Wedged && _fb == Fallback::Evidence) {
    // not after a held fallback: there 20 MS/s is not the worse of the two, it is all there is
    _disabled = true;
    KP_LOGW("radio: wedged at 20 MS/s after falling back from 40: no more falling back this session");
  } else if (why == Stopped::StreamFailing && fs == RateEvidence::kFs && _fb == Fallback::None) {
    KP_LOGW("radio: 40 MS/s would not stream (the receiver gave up): watching at 20 MS/s from now on, also when the "
            "adapter is opened again");
    fall_back(Fallback::Held);
  }
}

}  // namespace kp
