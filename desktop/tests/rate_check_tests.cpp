// The USB check (app/rate_check.h): what it says of figures like these, the table of its report, and how a rate's
// minute runs. The Android app's UsbVerdictTest, and of UsbCheckScenariosTest what is the arithmetic's.
#include "app/rate_check.h"

#include <algorithm>
#include <functional>

#include "app/text.h"
#include "checks.h"

using namespace kp::desk;

namespace {
const std::string programs = " " + tr(Txt::usb_check_programs);  // (only where blocks got lost at 40)
using Test = RadioStatus::Test;
using Also = std::function<void(Test &)>;

// A rate measured for so long in one part, as the radio says it.
Test figures(int msps, double seconds, int bad_seconds, int64_t lost) {
  Test t;
  t.tuned = true;
  t.rate_msps = msps;
  t.seconds = seconds;
  t.expected = static_cast<int64_t>(seconds * msps * 1e6 / 8192);
  t.banks = t.expected - lost;
  t.lost = lost;
  t.bad_seconds = bad_seconds;
  t.longest_ms = lost > 0 ? 34 : 2;
  return t;
}
RateCheck rate(int msps, int bad_seconds = 0, int64_t lost = 0, const Also &also = {}, int freezes = 0) {
  Test t = figures(msps, 60, bad_seconds, lost);
  if (also) also(t);
  RateCheck r{msps, {t}, 60, 0, freezes, 0};
  return r;
}
Also auto_leaves(double s) {
  return [s](Test &t) { t.auto_leaves_s = s; };
}

std::string words(const RateCheck &at40, const RateCheck &at20) { return usb_verdict({at40, at20}); }

// A line of the report's table: what it says for each rate.
std::vector<std::string> row(const std::string &what, const std::vector<RateCheck> &rates) {
  for (const std::string &line : usb_report_table(rates)) {
    if (!line.starts_with(what + "  ")) continue;
    std::vector<std::string> cells;
    for (size_t at = what.size(); (at = line.find_first_not_of(' ', at)) != std::string::npos;) {
      const size_t end = std::min(line.find("  ", at), line.size());
      cells.push_back(line.substr(at, end - at));
      at = end;
    }
    return cells;
  }
  return {"(no such line)"};
}
using Cells = std::vector<std::string>;

// A second with a loss is said, but the rate is judged as Auto judges it: a few blocks now and then are no reason to
// leave 40 MS/s, and one spell that Auto leaves it for is.
void a_rate_is_judged_as_auto_does() {
  SAME(words(rate(40, 5, 6), rate(20)),
       "40 MS/s: drops in 5 of 60 s. 20 MS/s: no drops in 60 s. The USB link carries 40 MS/s. "
       "Drops this small hardly show in the picture.");
  const RateCheck at40 = rate(40, 1, 14, auto_leaves(21.3)), at20 = rate(20, 1, 3);
  SAME(words(at40, at20),
       "40 MS/s: drops in 1 of 60 s. 20 MS/s: drops in 1 of 60 s. " + tr(Txt::usb_check_use_20) + programs);
  SAME(row("Auto would have gone to 20 MS/s", {at40, at20}), (Cells{"after 21 s", "-"}));
  SAME(row("Auto would have gone to 20 MS/s", {rate(40), at20}), (Cells{"no", "-"}));
  SAME(row("Data received", {at40, at20}), (Cells{"99.99%", "99.99%"}));
  SAME(row("Seconds with a picture", {rate(40, 0, 0, [](Test &t) { t.picture_s = 57; }), at20}), (Cells{"57", "0"}));
  SAME(row("Blocks lost", {at40, at20}), (Cells{"14 of 292968", "3 of 146484"}));
  SAME(row("Longest wait for a block", {at40, at20}), (Cells{"34 ms", "34 ms"}));
}

// A PC loses a block or two in most seconds at 40 and none at 20 (0.02 to 0.1 % of them), and Auto stays: no reason for 20.
void small_drops_in_most_seconds_are_fine() {
  const std::string fine = tr(Txt::usb_check_use_40), small = " " + tr(Txt::usb_check_small_drops);
  const auto says = [](int bad_seconds) {
    return "40 MS/s: drops in " + std::to_string(bad_seconds) + " of 60 s. 20 MS/s: no drops in 60 s. ";
  };
  SAME(words(rate(40, 38, 59), rate(20)), says(38) + fine + small);
  SAME(words(rate(40, 60, 292), rate(20)), says(60) + fine + small);
  SAME(words(rate(40, 60, 292, [](Test &t) { t.stale = 400; }), rate(20)), says(60) + fine + small);
  SAME(words(rate(40, 60, 900), rate(20)), says(60) + fine);  // it carries, but this may show
  SAME(words(rate(40, 60, 1500), rate(20)), says(60) + tr(Txt::usb_check_use_20) + programs);
  // the link broke meanwhile: that is what is said, and nothing of the rate
  SAME(words(rate(40, 38, 59, [](Test &t) { t.port_resets = 1; }), rate(20)),
       says(38) + tr(Plural::usb_check_breaks, 1, {1}));
}

// As few of them at one go are a stop: the picture stands still for as long as it takes. A long wait for a block that did
// come, or a stop shorter than one picture, is none.
void a_stop_is_no_small_drop() {
  const std::string fine = tr(Txt::usb_check_use_40), small = fine + " " + tr(Txt::usb_check_small_drops);
  const auto says = [&](int64_t lost, int bad_seconds, int64_t longest_ms) {
    const std::string all = words(rate(40, bad_seconds, lost, [&](Test &t) { t.longest_ms = longest_ms; }), rate(20));
    const std::string before = "20 MS/s: no drops in 60 s. ";
    return all.substr(all.find(before) + before.size());
  };
  SAME(says(290, 1, 59), fine);
  SAME(says(290, 30, 59), fine);
  SAME(says(290, 1, 12), small);
  SAME(says(150, 1, 31), small);
  SAME(says(100, 40, 480), small);  // (20 ms of it, at the most)
  RateCheck in_two = rate(40, 1, 5);
  in_two.parts.push_back(figures(40, 20, 1, 240));
  in_two.parts.back().longest_ms = 49;
  CHECK(!words(in_two, rate(20)).ends_with(small));
}

// From 20 there is no slower rate to go to, so it is judged by its share alone. An LG G7's minute at 20 MS/s, which
// paused twice, for 28 and 16 ms.
void a_pause_or_two_at_20_is_no_reason_against_it() {
  const RateCheck at40 = rate(40, 60, 9000, auto_leaves(10)), at20 = rate(20, 2, 110);
  SAME(words(at40, at20),
       "40 MS/s: drops in 60 of 60 s. 20 MS/s: drops in 2 of 60 s. " + tr(Txt::usb_check_use_20) + programs);
  SAME(row("Data received", {at40, at20}), (Cells{"96.92%", "99.92%"}));
}

// ... but where 40 did better for all that, it is not told to go to 20.
void a_spell_at_40_and_worse_at_20() {
  SAME(words(rate(40, 1, 14, auto_leaves(21)), rate(20, 45, 700)),
       "40 MS/s: drops in 1 of 60 s. 20 MS/s: drops in 45 of 60 s. " + tr(Txt::usb_check_better_at_40) + programs);
}

// Blocks that come short are lost too, though none is missing in the stream's numbers.
void a_link_that_loses_packets() {
  const RateCheck at40 = rate(40, 60, 0, [](Test &t) { t.lost = 3600, t.holed = 14400; });
  SAME(words(at40, rate(20)),
       "40 MS/s: drops in 60 of 60 s. 20 MS/s: no drops in 60 s. " + tr(Txt::usb_check_use_20) + programs);
  SAME(row("Data received", {at40, rate(20)}), (Cells{"98.77%", "100%"}));
  SAME(row("Blocks with holes", {at40, rate(20)}), (Cells{"14400", "0"}));
}

// One that sends too slowly delivers old samples in the new ones' place.
void a_link_too_slow() {
  const auto stale = [](int64_t n) { return [n](Test &t) { t.stale = n; }; };
  const RateCheck at40 = rate(40, 0, 0, stale(36'000)), at20 = rate(20, 0, 0, stale(40));
  SAME(words(at40, at20),
       "40 MS/s: too slow, 12% of the blocks had old data. 20 MS/s: no drops in 60 s. " + tr(Txt::usb_check_use_20));
  SAME(row("Blocks with old samples", {at40, at20}), (Cells{"36000", "40"}));
  // too slow at both, and nothing lost at either: neither is the better one
  SAME(words(rate(40, 0, 0, stale(100'000)), rate(20, 0, 0, stale(10'000))),
       "40 MS/s: too slow, 34% of the blocks had old data. 20 MS/s: too slow, 7% of the blocks had old data. " +
           tr(Txt::usb_check_neither));
}

void a_link_that_holds_up_at_neither() {
  const Also leaves = auto_leaves(10);
  SAME(words(rate(40, 60, 100'000, leaves), rate(20, 5, 10'000)),
       "40 MS/s: drops in 60 of 60 s. 20 MS/s: drops in 5 of 60 s. " + tr(Txt::usb_check_less, {20}) + programs);
  SAME(words(rate(40, 5, 10'000, leaves), rate(20, 50, 50'000)),
       "40 MS/s: drops in 5 of 60 s. 20 MS/s: drops in 50 of 60 s. " + tr(Txt::usb_check_less, {40}) + programs);
  SAME(words(rate(40, 40, 100'000, leaves), rate(20, 30, 50'000)),
       "40 MS/s: drops in 40 of 60 s. 20 MS/s: drops in 30 of 60 s. " + tr(Txt::usb_check_neither) + programs);
}

// The system resets the port under the stream, which goes on: nothing against the rate, and said for itself. A stream
// that ends for good is held against it.
void a_port_that_the_system_resets() {
  const RateCheck at40 = rate(40, 4, 9000, [](Test &t) { t.reset_lost = 9000, t.port_resets = 3; });
  SAME(words(at40, rate(20)),
       "40 MS/s: drops in 4 of 60 s. 20 MS/s: no drops in 60 s. " + tr(Plural::usb_check_breaks, 3, {3}));
  SAME(row("USB port reset by the system", {at40, rate(20)}), (Cells{"3", "0"}));
  SAME(words(rate(40, 4, 900, {}, 1), rate(20)),
       "40 MS/s: drops in 4 of 60 s. 20 MS/s: no drops in 60 s. " + tr(Txt::usb_check_use_20));
}

// The link brings every block, and one of the app's threads is too slow for them: that is not the cable's doing.
void a_computer_too_slow() {
  const RateCheck decoder = rate(40, 0, 0, [](Test &t) { t.app_dropped = 90'000; });
  for (const RateCheck &at40 : {rate(40, 0, 0, [](Test &t) { t.app_dropped = 30'000; }), decoder})
    SAME(words(at40, rate(20)), "40 MS/s: no drops in 60 s. 20 MS/s: no drops in 60 s. The USB link carries 40 MS/s. "
                                "The computer can't keep up with 40 MS/s. Set SDR sample rate to 20.");
  const RateCheck at20 = rate(20, 0, 0, [](Test &t) { t.app_dropped = 10'000; });
  SAME(row("Blocks the app had no room for", {decoder, at20}), (Cells{"90000", "10000"}));
  SAME(row("Data received", {decoder, at20}), (Cells{"100%", "100%"}));
  const std::string both = "40 MS/s: no drops in 60 s. 20 MS/s: no drops in 60 s. The USB link carries 40 MS/s.";
  SAME(usb_verdict({decoder, at20}, true), both + " The computer can't keep up with 20 MS/s. Set Diversity to Best.");
  SAME(usb_verdict({decoder, at20}, false), both + " The computer can't keep up with 20 MS/s.");
  SAME(words(rate(40, 0, 0, [](Test &t) { t.app_dropped = 1000; }), rate(20)), both);  // a block now and then is none
}

void what_is_wrong_with_the_link_is_said_in_any_case() {
  const RateCheck bad = rate(40, 60, 9000);
  SAME(usb_verdict({bad, rate(20)}, false, "Gone."), words(bad, rate(20)) + " Gone.");
  SAME(usb_verdict({bad}), "40 MS/s: drops in 60 of 60 s.");  // one rate begun: no word of which to use
  RateCheck none{20, {}, 0, 0, 0, 0};
  SAME(usb_verdict({rate(40), none}), "40 MS/s: no drops in 60 s. 20 MS/s: not tried.");
  none.parts.push_back(figures(20, 0, 0, 0));
  SAME(usb_verdict({none}), "20 MS/s: no data.");
  SAME(row("Data received", {none}), (Cells{"none"}));
}

// ---------------------------------------------------------------------------------------- a rate's minute
RadioStatus said(int msps, double seconds, bool is_done = false, int64_t lost = 0) {
  RadioStatus st;
  st.test = figures(msps, seconds, 0, lost);
  st.test->done = is_done;
  return st;
}

void a_minute_in_one_go() {
  RateRun run(40, 1000);
  SAME(run.stream(1000, false), std::optional(60.0));
  CHECK(!run.said());
  CHECK(run.state(1500).kind == UsbCheckState::Kind::Measuring);
  for (int s = 1; s < 60; s++) run.note(said(40, s), 3000 + s * 1000);
  SAME(run.state(62'500).done_s, 59);
  CHECK(!run.over(62'500, false));
  CHECK(!run.over(3000 + 64'900, false));  // the radio's own clock is waited for ...
  CHECK(run.over(3000 + 65'000, false));   // ... but not for ever
  run.note(said(40, 60, true), 63'100);
  CHECK(run.over(63'100, false));
  const RateCheck r = run.result(63'100);
  CHECK(r.seconds == 60 && r.lost() == 0 && r.carries() && !r.fails() && r.away_s() == 0);
}

void an_adapter_lost_and_opened_again() {
  RateRun run(40, 0);
  run.stream(0, false);
  run.note(said(40, 1), 2000);  // the first block at 1 s
  run.note(said(40, 20), 21'000);
  run.lost(false);
  run.lost(false);  // said once
  CHECK(run.state(22'000).kind == UsbCheckState::Kind::Waiting);
  run.note(said(40, 21), 22'000);  // no part is under way: not heard
  NEAR(run.stream(26'000, true), 35, 1e-9);
  run.note(said(40, 35), 61'000);
  CHECK(!run.over(60'900, false) && run.over(61'000, false));  // in two parts the clock is the app's
  const RateCheck r = run.result(61'000);
  CHECK(r.parts.size() == 2 && r.freezes == 1 && r.breaks == 0 && r.reopens == 1);
  NEAR(r.seconds, 60, 1e-9);
  NEAR(r.away_s(), 5, 1e-9);
  SAME(r.lost(), static_cast<int64_t>(5 * 40e6 / 8192));
  SAME(r.bad_seconds(), 5);
  CHECK(r.fails());
  CHECK(!run.stream(60'500, true));  // half a second: nothing is left to measure

  RateRun pulled(20, 0);
  pulled.stream(0, false);
  RadioStatus no_answer = said(20, 10);
  no_answer.rx_state = "lost";
  pulled.note(no_answer, 10'000);
  pulled.lost(false);  // it no longer answered: gone, not frozen
  pulled.stream(12'000, true);
  pulled.lost(true);
  const RateCheck p = pulled.result(20'000);
  CHECK(p.breaks == 2 && p.freezes == 0);
}

void a_rate_with_no_block_ends_too() {
  RateRun run(20, 0);
  CHECK(!run.over(29'999, false) && run.over(30'000, false));
  CHECK(!run.over(44'999, true) && run.over(45'000, true));  // it is just being opened
  run.stream(28'000, false);
  CHECK(!run.over(32'900, false) && run.over(33'000, false));  // a first block may be near
  RadioStatus tuned = said(20, 0);
  run.note(tuned, 29'000);
  const RateCheck r = run.result(33'000);
  CHECK(r.seconds == 0 && r.tried() && r.fails() && !r.carries());
}
}  // namespace

int main() {
  a_rate_is_judged_as_auto_does();
  small_drops_in_most_seconds_are_fine();
  a_stop_is_no_small_drop();
  a_pause_or_two_at_20_is_no_reason_against_it();
  a_spell_at_40_and_worse_at_20();
  a_link_that_loses_packets();
  a_link_too_slow();
  a_link_that_holds_up_at_neither();
  a_port_that_the_system_resets();
  a_computer_too_slow();
  what_is_wrong_with_the_link_is_said_in_any_case();
  a_minute_in_one_go();
  an_adapter_lost_and_opened_again();
  a_rate_with_no_block_ends_too();
  return done("rate_check_tests");
}
