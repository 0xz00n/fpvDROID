// fpvDROID radio: the stream test's count. See stream_test.h.
#include "stream_test.h"

#include <algorithm>
#include <cmath>
#include <sstream>

namespace kp {

namespace {
constexpr double kBankSamples = 8192;  // (wsdr::Stream8822b::kBankSamples)
// Fewer banks than the time had, though the stream told of no loss: that much is only the clocks' difference (200 ppm,
// some times what their crystals are good for), and the banks still on their way as the time ends, more than the
// transfers posted hold (s).
constexpr double kClocks = 2e-4, kOnTheWay = 0.05;
}  // namespace

void StreamTest::start(double fs, double seconds, const Counts &now, int64_t t_ms, FallbackRule rule) {
  *this = StreamTest();
  _auto = RateEvidence(0, rule);
  _fs = fs;
  _for_ms = static_cast<int64_t>(seconds * 1000);
  _before = now;
  _asked_ms = t_ms;
}

void StreamTest::tuned(int64_t t_ms) {
  _tuned = true;
  _from_ms = t_ms + kSettleMs;
}

StreamTest::Says StreamTest::bank(const BankOrder::Step &step, int quarters, uint32_t passed_over, int64_t t_ms,
                                  bool picture) {
  if (t_ms < _from_ms) return Says::Nothing;
  if (_banks++ == 0) {
    _t0_ms = _last_ms = t_ms;
    _runs = 1;
    return Says::First;
  }
  const int64_t before = _last_ms - _t0_ms, t = t_ms - _t0_ms;
  _last_ms = t_ms;
  _longest_ms = std::max(_longest_ms, t - before);
  if (picture) _picture_ms += t - before;
  if (quarters > 0) lose(quarters / 4.0, t, t);
  _passed_over += passed_over;
  bool leaves = false;
  if (step.restarted) {
    _runs++;
    const double banks = std::max(0.0, static_cast<double>(t - before) / 1000 * a_second() - passed_over);
    lose(banks, before, t);
    if (step.port_reset) {
      _reset_lost += banks;
      _auto.new_stream(t);
    }
    leaves = _auto.restarted(t);
  } else if (step.missing > passed_over) {
    const uint64_t n = std::min<uint64_t>(step.missing - passed_over, 1000000);  // (a number that went back is very many)
    _gaps++;
    _missing += n;
    lose(static_cast<double>(n), before, t);
  }
  if (_auto.poll_due(t)) leaves |= _auto.lost(t, _missing, picture) == LostBlocksRule::Says::FallBack;
  if (leaves && _leaves_ms < 0 && _fs == RateEvidence::kFs) _leaves_ms = t;
  return t >= _for_ms ? Says::Over : Says::Nothing;
}

void StreamTest::lose(double banks, int64_t from_ms, int64_t to_ms) {
  _told += banks;
  const int64_t first = from_ms / 1000, last = to_ms / 1000;
  _told_in.resize(std::max(_told_in.size(), static_cast<size_t>(last) + 1));
  for (int64_t s = first; s <= last; s++) {  // each second its share of the time
    const double share = first == last ? 1
                                       : static_cast<double>(std::min(to_ms, (s + 1) * 1000) - std::max(from_ms, s * 1000)) /
                                             static_cast<double>(to_ms - from_ms);
    _told_in[static_cast<size_t>(s)] += static_cast<float>(banks * share);
  }
}

double StreamTest::a_second() const { return _fs / kBankSamples; }

uint64_t StreamTest::expected() const { return _banks ? 1 + static_cast<uint64_t>(seconds() * a_second()) : 0; }

double StreamTest::lost() const {
  const double due = static_cast<double>(expected()), short_by = due - static_cast<double>(_banks + _passed_over);
  return short_by > _told + due * kClocks + kOnTheWay * a_second() ? short_by : _told;
}

int StreamTest::bad_seconds() const {
  const auto told = static_cast<int>(std::count_if(_told_in.begin(), _told_in.end(), [](float l) { return l >= 1; }));
  // (when the banks were lost that the stream did not tell of is not known: as many seconds as they fill, at the least)
  return lost() > _told ? std::max(told, static_cast<int>(std::ceil(lost() / a_second()))) : told;
}

StreamTest::Result StreamTest::result(const Counts &now, int64_t t_ms, int usb_core, bool done) const {
  Result r;
  r.rate_msps = _fs / 1e6, r.seconds = seconds();
  r.tuned = _tuned, r.done = done;
  r.banks = _banks, r.expected = expected();
  r.lost = static_cast<uint64_t>(std::ceil(lost())), r.reset_lost = static_cast<uint64_t>(std::ceil(_reset_lost));
  r.bad_seconds = bad_seconds(), r.picture_s = static_cast<int>(_picture_ms / 1000);
  r.auto_leaves_s = auto_leaves_s();
  r.gaps = _gaps, r.missing = _missing, r.runs = _runs;
  r.longest_ms = std::max(_longest_ms, done ? 0 : t_ms - (_banks ? _last_ms : _asked_ms));
  // (the counts are all 0 once the adapter is closed)
  for (uint64_t Counts::*n : {&Counts::stale, &Counts::holed, &Counts::unwedged, &Counts::restarts, &Counts::port_resets,
                              &Counts::decode_dropped})
    r.since.*n = now.*n > _before.*n ? now.*n - _before.*n : 0;
  r.passed_over = _passed_over;
  r.usb_core = usb_core;
  return r;
}

std::string StreamTest::Result::json() const {
  std::ostringstream o;
  o << "{\"rate_msps\":" << rate_msps << ",\"tuned\":" << (tuned ? "true" : "false")
    << ",\"seconds\":" << seconds << ",\"banks\":" << banks
    << ",\"expected\":" << expected << ",\"lost\":" << lost << ",\"reset_lost\":" << reset_lost
    << ",\"bad_seconds\":" << bad_seconds << ",\"picture_s\":" << picture_s
    << ",\"auto_leaves_s\":" << auto_leaves_s << ",\"seq_gaps\":" << gaps
    << ",\"missing\":" << missing << ",\"stream_runs\":" << runs << ",\"longest_ms\":" << longest_ms
    << ",\"stale\":" << since.stale << ",\"holed\":" << since.holed
    << ",\"unwedged\":" << since.unwedged << ",\"restarts\":" << since.restarts
    << ",\"port_resets\":" << since.port_resets
    << ",\"queue_dropped\":" << passed_over << ",\"decode_dropped\":" << since.decode_dropped
    << ",\"usb_core\":" << usb_core << ",\"done\":" << (done ? "true" : "false") << "}";
  return o.str();
}

}  // namespace kp
