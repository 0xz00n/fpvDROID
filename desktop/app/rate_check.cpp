// fpvDROID desktop: the USB check's arithmetic and verdict. See rate_check.h.
#include "rate_check.h"

#include <algorithm>
#include <cmath>
#include <functional>

#include "text.h"
#include "text_format.h"

namespace kp::desk {

// ---------------------------------------------------------------------------------------- one rate, measured
namespace {
double blocks_a_second(int msps) { return msps * 1e6 / 8192; }

double streamed_s(const std::vector<RadioStatus::Test> &parts) {
  double s = 0;
  for (const auto &p : parts) s += p.seconds;
  return s;
}
}  // namespace

int64_t RateCheck::sum(int64_t RadioStatus::Test::*figure) const {
  int64_t s = 0;
  for (const auto &p : parts) s += p.*figure;
  return s;
}

double RateCheck::away_s() const { return std::max(0.0, seconds - streamed_s(parts)); }
int64_t RateCheck::expected() const { return static_cast<int64_t>(seconds * blocks_a_second(msps)); }
int64_t RateCheck::lost() const {
  return std::min(sum(&RadioStatus::Test::lost) + static_cast<int64_t>(away_s() * blocks_a_second(msps)), expected());
}
int RateCheck::said_seconds() const { return static_cast<int>(std::lround(seconds)); }
int RateCheck::bad_seconds() const {
  int bad = static_cast<int>(std::ceil(away_s()));
  for (const auto &p : parts) bad += p.bad_seconds;
  return std::min(bad, said_seconds());
}
int64_t RateCheck::stale() const { return sum(&RadioStatus::Test::stale); }
double RateCheck::share() const {
  return static_cast<double>(sum(&RadioStatus::Test::lost) - sum(&RadioStatus::Test::reset_lost)) /
         static_cast<double>(std::max<int64_t>(sum(&RadioStatus::Test::expected), 1));
}
double RateCheck::longest_loss_ms() const {
  double longest = 0;
  for (const auto &p : parts)
    longest = std::max(longest, std::min(static_cast<double>(p.longest_ms),
                                         static_cast<double>(p.lost) * 1000 / blocks_a_second(msps)));
  return longest;
}
bool RateCheck::late() const {
  return static_cast<double>(stale()) > static_cast<double>(sum(&RadioStatus::Test::expected)) * kMostStale;
}
bool RateCheck::computer_slow() const {
  return static_cast<double>(sum(&RadioStatus::Test::app_dropped)) >
         static_cast<double>(sum(&RadioStatus::Test::expected)) * kMostLost;
}
bool RateCheck::tried() const {
  return seconds > 0 || std::any_of(parts.begin(), parts.end(), [](const auto &p) { return p.tuned; });
}
std::optional<double> RateCheck::auto_leaves_s() const {
  for (const auto &p : parts)
    if (p.auto_leaves_s >= 0) return p.auto_leaves_s;
  return std::nullopt;
}
bool RateCheck::fails() const {
  return freezes > 0 || auto_leaves_s() || share() > kMostLost || late() || (tried() && seconds <= 0 && breaks == 0);
}
bool RateCheck::carries() const { return !fails() && streamed_s(parts) >= kEnoughS; }

// ---------------------------------------------------------------------------------------- one rate, being measured
std::optional<double> RateRun::stream(int64_t now_ms, bool again) {
  if (again) _reopens++;
  const double left = kSeconds - elapsed_s(now_ms);
  if (left < 1) return std::nullopt;
  _parts.push_back({now_ms, std::nullopt, false});
  _on = true;
  return left;
}

void RateRun::note(const RadioStatus &st, int64_t now_ms) {
  if (!_on) return;
  _parts.back().no_answer = st.rx_state == "lost";
  if (!st.test) return;
  if (!_first && st.test->banks > 0) _first = now_ms - static_cast<int64_t>(st.test->seconds * 1000);
  _parts.back().said = st.test;
}

void RateRun::lost(bool unplugged) {
  if (!_on) return;
  (unplugged || _parts.back().no_answer ? _breaks : _freezes)++;
  _on = false;
}

bool RateRun::said() const {
  return std::any_of(_parts.begin(), _parts.end(), [](const Part &p) { return p.said.has_value(); });
}

bool RateRun::in_one_part() const {
  return std::count_if(_parts.begin(), _parts.end(), [](const Part &p) { return p.said && p.said->banks > 0; }) == 1;
}

bool RateRun::over(int64_t now_ms, bool opening) const {
  if (_on && _parts.back().said && _parts.back().said->done) return true;
  // What came in one part ends by the radio's own clock, though the stream may have stood still for good.
  if (_first) return elapsed_s(now_ms) >= kSeconds + (in_one_part() ? kLateS : 0);
  const int64_t late = now_ms - _begun - kNoDataMs;
  const bool near = _on ? now_ms - _parts.back().at < kFirstBlockMs : opening && late < kOpenMs;
  return late >= 0 && !near;
}

UsbCheckState RateRun::state(int64_t now_ms) const {
  UsbCheckState s;
  s.kind = _on ? UsbCheckState::Kind::Measuring : UsbCheckState::Kind::Waiting;
  s.msps = _msps;
  if (_on) s.done_s = std::min(static_cast<int>(elapsed_s(now_ms)), kSeconds);
  return s;
}

RateCheck RateRun::result(int64_t now_ms) const {
  RateCheck r;
  r.msps = _msps;
  for (const Part &p : _parts)
    if (p.said) r.parts.push_back(*p.said);
  const bool whole = in_one_part() && r.parts.back().done;  // the radio kept the time itself
  r.seconds = whole ? streamed_s(r.parts) : std::clamp<double>(elapsed_s(now_ms), 0, kSeconds);
  r.reopens = _reopens;
  r.freezes = _freezes;
  r.breaks = _breaks;
  return r;
}

// ---------------------------------------------------------------------------------------- the verdict
namespace {
std::string rate_words(const RateCheck &r) {
  if (r.said_seconds() == 0) return tr(r.tried() ? Txt::usb_check_no_data : Txt::usb_check_not_tried, {r.msps});
  if (r.bad_seconds() > 0) return tr(Txt::usb_check_drops, {r.msps, r.bad_seconds(), r.said_seconds()});
  if (r.late())
    return tr(Txt::usb_check_late,
              {r.msps, std::lround(100.0 * static_cast<double>(r.stale()) / static_cast<double>(r.expected()))});
  return tr(Txt::usb_check_no_drops, {r.msps, r.said_seconds()});
}

// Which rate to use. Nothing, where the check did not get to both, or could not tell of one that matters.
std::string rate_advice(const std::vector<RateCheck> &rates, bool broke) {
  if (rates.size() < std::size(kCheckedRates) || !rates[0].tried() || !rates[1].tried()) return "";
  const RateCheck &at40 = rates[0], &at20 = rates[1];
  const auto less = [](const RateCheck &a, const RateCheck &b) {
    return a.seconds > 0 && (b.seconds <= 0 || (b.bad_seconds() > 0 && a.bad_seconds() * 2 <= b.bad_seconds()));
  };
  if (at40.carries()) {
    if (broke) return "";
    // (drops in most of its seconds would else read as a reason to leave it)
    const bool small = at40.bad_seconds() > 0 && at40.share() <= RateCheck::kSmallLoss &&
                       at40.longest_loss_ms() < RateCheck::kOnePictureMs;
    return tr(Txt::usb_check_use_40) + (small ? " " + tr(Txt::usb_check_small_drops) : "");
  }
  if (!at40.fails()) return "";
  // Worth a try where blocks got lost. A link that brings none, or old ones, or ends, does so with no other program running
  const bool lost_some = at40.seconds > 0 && at40.lost() > 0 && !at40.late() && at40.freezes == 0;
  const std::string programs = lost_some ? " " + tr(Txt::usb_check_programs) : "";
  if (at20.carries()) {
    // (what Auto leaves 40 for may still be less than 20 loses)
    const bool better_at_40 = at40.auto_leaves_s() && at40.share() < at20.share() && less(at40, at20);
    return tr(better_at_40 ? Txt::usb_check_better_at_40 : Txt::usb_check_use_20) + programs;
  }
  if (!at20.fails()) return "";
  if (less(at20, at40)) return tr(Txt::usb_check_less, {at20.msps}) + programs;
  if (less(at40, at20)) return tr(Txt::usb_check_less, {at40.msps}) + programs;
  return tr(Txt::usb_check_neither) + programs;
}

// What a computer too slow for a rate can do.
std::string slow_advice(const std::vector<RateCheck> &rates, bool combine) {
  const auto slow = std::find_if(rates.rbegin(), rates.rend(), [](const RateCheck &r) { return r.computer_slow(); });
  if (slow == rates.rend()) return "";
  const std::string words = tr(Txt::usb_check_phone_slow, {slow->msps});
  const bool slower = std::any_of(std::begin(kCheckedRates), std::end(kCheckedRates),
                                  [&](const CheckedRate &r) { return r.msps < slow->msps; });
  if (slower) return slow->fails() ? words : words + " " + tr(Txt::usb_check_phone_slow_rate);
  return combine ? words + " " + tr(Txt::usb_check_phone_slow_best) : words;
}
}  // namespace

std::string usb_verdict(const std::vector<RateCheck> &rates, bool combine, const std::string &link) {
  int64_t breaks = 0;
  std::string words;
  const auto say = [&](const std::string &s) {
    if (!s.empty()) words += (words.empty() ? "" : " ") + s;
  };
  for (const RateCheck &r : rates) {
    breaks += r.breaks;
    for (const auto &p : r.parts) breaks += p.port_resets;
    say(rate_words(r));
  }
  if (breaks > 0) say(tr(Plural::usb_check_breaks, breaks, {breaks}));
  say(rate_advice(rates, breaks > 0));
  say(slow_advice(rates, combine));
  say(link);
  return words;
}

// ---------------------------------------------------------------------------------------- the report's table
std::vector<std::string> usb_report_table(const std::vector<RateCheck> &rates) {
  using Test = RadioStatus::Test;
  std::vector<std::string> lines;
  const auto row = [&](const char *what, const std::function<std::string(const RateCheck &)> &of) {
    std::string line = fill_in("%-32s", {what});
    for (const RateCheck &r : rates) line += fill_in("%20s", {of(r)});
    lines.push_back(line);
  };
  const auto sum = [&](const char *what, int64_t Test::*figure) {
    row(what, [figure](const RateCheck &r) {
      int64_t s = 0;
      for (const Test &p : r.parts) s += p.*figure;
      return std::to_string(s);
    });
  };
  row("", [](const RateCheck &r) { return fill_in("%d MS/s", {r.msps}); });
  row("Measured", [](const RateCheck &r) { return fill_in("%.1f s", {r.seconds}); });
  // the share of the blocks that came whole: 100 only when all did
  row("Data received", [](const RateCheck &r) -> std::string {
    if (r.seconds <= 0) return "none";
    if (r.lost() == 0) return "100%";
    const double came =
        static_cast<double>(r.expected() - r.lost()) / static_cast<double>(std::max<int64_t>(r.expected(), 1));
    return fill_in("%.2f%%", {std::floor(10000 * came) / 100});
  });
  row("Seconds with drops", [](const RateCheck &r) { return std::to_string(r.bad_seconds()); });
  sum("Seconds with a picture", &Test::picture_s);
  row("Blocks lost",
      [](const RateCheck &r) { return std::to_string(r.lost()) + " of " + std::to_string(r.expected()); });
  row("Auto would have gone to 20 MS/s", [](const RateCheck &r) -> std::string {
    if (const auto s = r.auto_leaves_s()) return fill_in("after %.0f s", {*s});
    return r.msps == 40 ? "no" : "-";
  });
  row("Longest wait for a block", [](const RateCheck &r) {
    int64_t longest = 0;
    for (const Test &p : r.parts) longest = std::max(longest, p.longest_ms);
    return std::to_string(longest) + " ms";
  });
  row("Adapter gone", [](const RateCheck &r) { return std::to_string(r.breaks); });
  sum("USB port reset by the system", &Test::port_resets);
  row("USB froze or stream failed", [](const RateCheck &r) { return std::to_string(r.freezes); });
  row("Adapter opened again", [](const RateCheck &r) { return std::to_string(r.reopens); });
  row("Time without the adapter", [](const RateCheck &r) { return fill_in("%.1f s", {r.away_s()}); });
  sum("USB freezes ended in place", &Test::unwedged);
  sum("Stream started again", &Test::restarts);
  sum("Blocks with holes", &Test::holed);
  sum("Blocks with old samples", &Test::stale);
  sum("Blocks the app had no room for", &Test::app_dropped);
  return lines;
}

}  // namespace kp::desk
