// The adapter's life (app/link.h) inside a running session: it polls the fake radio's status every 250 ms and the link
// acts on it. The Android app's UsbLinkScenariosTest, with the bus asked in place of Android's broadcasts, and the set-up
// in place of its permissions.
#include "app/link.h"

#include <chrono>
#include <future>
#include <thread>

#include "app/text.h"
#include "app/thread_worker.h"
#include "fake_engine.h"

using namespace kp::desk;

namespace {
using Access = Adapter::Access;
constexpr const char *kF2 = "watch 5760 fresh";
constexpr int64_t kPoll = SessionCore::kPollMs;
const std::string kReplug = tr(Txt::link_replug);

#define BETWEEN(got, least, most) between(__LINE__, #got, got, least, most)
void between(int line, const char *what, int64_t got, int64_t least, int64_t most) {
  g_checks++;
  if (got >= least && got <= most) return;
  g_failed++;
  std::fprintf(stderr, "%s:%d: %s is %lld, not %lld to %lld\n", __FILE__, line, what, static_cast<long long>(got),
               static_cast<long long>(least), static_cast<long long>(most));
}
std::vector<std::string> times(int n, const std::string &call) { return std::vector<std::string>(static_cast<size_t>(n), call); }
const std::vector<std::string> kOpens = {"open", "close"};

// The held worker comes to the adapter's open and is inside the radio's calls from here ... to here. (One that is only
// held has not begun it.)
HandWorker::Posts into_call(Bench &b) {
  HandWorker::Posts call;
  const int asked = b.engine.count("switch");  // (what an open begins with)
  b.usb.held = false;
  while (b.engine.count("switch") == asked && b.usb.waiting() > 0) b.usb.work(call);
  CHECK(b.engine.count("switch") == asked + 1);
  b.usb.held = true;
  return call;
}
void out_of_call(Bench &b, HandWorker::Posts call) {
  for (const auto &done : call) done();
  b.core->happened();
  b.usb.held = false;
  b.settle();
}

// ---------------------------------------------------------------------------------------- the open fails
void a_failed_open_is_tried_again_after_2_5_then_5_seconds_and_tunes_once_it_works() {
  Bench b;
  b.channel(5760, 'F');
  b.engine.open_results = {"boom", "boom"};
  b.system.bus = {at_usb3()};
  b.start();
  SAME(b.link(), LinkState::Waiting);
  b.pass(50);
  // plain words on the status line; the radio's own words for it on the Signal tab, under them
  SAME(b.state().headline, "Trying again");
  SAME(b.state().detail, "The radio didn't start.");
  SAME(b.state().action, std::optional<std::string>("Try now"));
  SAME(b.state().stats, "The radio didn't start.\nboom");
  CHECK(!b.state().radio_ready);
  SAME(b.engine.order(kOpens), "open close");
  BETWEEN(50 + b.until("the first retry", 6000, [&] { return b.engine.count("open") == 2; }), 2500, 2500 + kPoll);
  SAME(b.link(), LinkState::Waiting);
  BETWEEN(b.until("the second retry", 10'000, [&] { return b.engine.count("open") == 3; }), 5000, 5000 + kPoll);
  SAME(b.link(), LinkState::Running);
  SAME(b.engine.named("watch"), times(1, kF2));
}

void unplugged_while_it_waits_there_is_no_retry() {
  Bench b;
  b.engine.open_results = {"boom"};
  b.system.bus = {at_usb3()};
  b.start();
  SAME(b.link(), LinkState::Waiting);
  b.unplug(at_usb3());
  SAME(b.link(), LinkState::NoAdapter);
  b.pass(10'000);
  SAME(b.engine.order(kOpens), "open close");
  SAME(b.link(), LinkState::NoAdapter);
}

// ---------------------------------------------------------------------------------------- the radio dies
// It is closed within so long, said to have failed in these words, and opened and tuned again: how long the first took.
int64_t reopens(Bench &b, int64_t within, const std::string &says) {
  const int64_t took = b.until("the dead radio closed", within, [&] { return b.engine.count("close") == 1; });
  SAME(b.link(), LinkState::Waiting);
  SAME(b.message(), says);
  b.engine.freeze_banks = false;
  b.until("the reopen", 3000, [&] { return b.engine.count("open") == 2; });
  SAME(b.link(), LinkState::Running);
  SAME(b.core->link().cause, "");
  SAME(b.engine.named("watch"), times(2, kF2));
  return took;
}

void a_dead_radio_is_closed_reopened_and_tuned_again() {
  Bench b;
  b.run();
  b.engine.stopped = "other";
  reopens(b, 500, "The radio stopped.");
}

void a_radio_closed_under_the_app_is_reopened_at_once_not_after_a_stall() {
  Bench b;
  b.run();
  b.engine.is_open = false;
  reopens(b, 500, "The radio stopped.");
}

void a_wedged_radio_is_reopened_at_once_and_the_picture_held() {
  Bench b;
  b.run();
  b.engine.stopped = "wedged";
  BETWEEN(b.until("the reopen", 1000, [&] { return b.engine.count("open") == 2; }), 0, 2 * kPoll);
  SAME(b.engine.order({"open", "close", "hold"}), "open hold close open");
  SAME(b.engine.last("hold"), "hold 6000");
  SAME(b.link(), LinkState::Running);
  SAME(b.engine.named("watch"), times(2, kF2));
}

// The radio has `fault` with the next open held: the worker sits inside that open.
void into_held_open(Bench &b, const std::function<void()> &fault) {
  b.usb.held = true;
  fault();
  b.pass(300);
  SAME(b.link(), LinkState::Reopening);
}
void let_go(Bench &b) {
  b.usb.held = false;
  b.settle();
  SAME(b.link(), LinkState::Running);
}

void a_wedge_says_so_and_one_that_keeps_happening_says_what_to_try() {
  Bench b;
  b.run();
  const auto wedge = [&] { b.engine.stopped = "wedged"; };
  into_held_open(b, wedge);
  SAME(b.message(), "The adapter's USB link froze.");
  SAME(b.state().headline, "Restarting the radio");
  let_go(b);
  SAME(b.message(), "");
  b.pass(5000);
  wedge();
  b.until("the second reopen", 1000, [&] { return b.engine.count("open") == 3; });
  b.pass(5000);
  into_held_open(b, wedge);  // the third within two minutes
  SAME(b.message(), tr(Plural::link_froze_often, 3, {3, 2}));
  let_go(b);
  SAME(b.message(), "");
  SAME(b.engine.said("(failure "), 0);  // none of it was handled as one
}

void a_lost_adapter_still_plugged_in_is_reopened_at_once_and_the_picture_held() {
  Bench b;
  b.run();
  b.engine.rx_state = "lost";
  b.engine.rx_error = "adapter lost: framing: bank 5834 part 4";
  BETWEEN(b.until("the reopen", 1000, [&] { return b.engine.count("open") == 2; }), 0, 2 * kPoll);
  SAME(b.engine.order({"open", "close", "hold"}), "open hold close open");
  SAME(b.link(), LinkState::Running);
  SAME(b.engine.named("watch"), times(2, kF2));
  SAME(b.engine.said("(failure "), 0);
  SAME(b.engine.said("still plugged in (1 in 2 min): opening the adapter again at once; adapter lost: framing"), 1);
  b.pass(5000);
  into_held_open(b, [&] { b.engine.rx_state = "lost"; });
  SAME(b.message(), "The adapter stopped answering.");
  SAME(b.state().detail, "The adapter stopped answering.");
  let_go(b);
}

// (On a phone that is a failure and its waits: here the bus has the last word at once.)
void a_lost_adapter_no_longer_on_the_bus_is_no_adapter_and_is_opened_once_it_is_back() {
  Bench b;
  b.run();
  b.unplug(at_usb3(), false);  // nobody told
  b.engine.rx_state = "lost";
  b.until("the lost radio closed", 500, [&] { return b.engine.count("close") == 1; });
  SAME(b.link(), LinkState::NoAdapter);
  SAME(b.engine.count("hold"), 0);  // no picture is kept for an adapter that is gone
  b.pass(300);
  SAME(b.state().headline, "No adapter");
  b.pass(20'000);  // nothing is tried with nothing there
  SAME(b.engine.count("open"), 1);
  b.plug(at_usb3(), false);
  BETWEEN(b.until("it is found again", 3000, [&] { return b.link() == LinkState::Running; }), 0, Link::kLookMs + kPoll);
  SAME(b.engine.named("watch"), times(2, kF2));
}

// A reopen at once whose open fails is trouble after all: the picture kept for it is let go, and the retries take over.
void a_failed_reopen_lets_the_picture_go(const std::function<void(FakeEngine &)> &fault) {
  Bench b;
  b.run();
  b.engine.open_results = {"rtw_read: adapter not responding"};
  fault(b.engine);
  b.until("the failed reopen", 1000, [&] { return b.link() == LinkState::Waiting; });
  SAME(b.message(), "The radio didn't start.");
  SAME(b.core->link().cause, "rtw_read: adapter not responding");
  SAME(b.engine.named("hold"), (std::vector<std::string>{"hold 6000", "hold 0"}));
  b.until("the retry", 3000, [&] { return b.link() == LinkState::Running; });
  SAME(b.engine.count("open"), 3);
  SAME(b.engine.named("watch"), times(2, kF2));
}

void unplugged_while_reopening_the_picture_goes_and_the_open_stands_down() {
  Bench b;
  b.run();
  into_held_open(b, [&] { b.engine.stopped = "wedged"; });
  b.unplug(at_usb3());
  SAME(b.link(), LinkState::NoAdapter);
  SAME(b.engine.named("hold"), (std::vector<std::string>{"hold 6000", "hold 0"}));
  b.usb.held = false;
  b.pass(4000);
  SAME(b.link(), LinkState::NoAdapter);
  SAME(b.engine.count("watch"), 1);
  SAME(b.engine.order(kOpens), "open close");  // (it had not begun)
}

void an_adapter_that_keeps_dropping_out_is_not_reopened_at_once_for_ever() {
  Bench b;
  b.run();
  for (int i = 0; i < Link::kLossReopens; i++) {  // each after a healthy spell
    b.engine.rx_state = "lost";
    b.until("a reopen at once", 1000, [&] { return b.engine.count("open") == i + 2 && b.link() == LinkState::Running; });
    b.pass(Link::kHealthyMs + 1000);
  }
  SAME(b.engine.said("(failure "), 0);
  // the next time it is a failure: the advice for a bad plug, and the slow retry
  b.engine.rx_state = "lost";
  b.until("the radio closed", 500, [&] { return b.link() == LinkState::Waiting; });
  SAME(b.message(), "The adapter stopped answering. " + kReplug);
  SAME(b.engine.count("hold"), Link::kLossReopens);
  SAME(b.engine.said("after 3 reopens at once in 2 min: now handled as a failure"), 1);
  SAME(b.engine.said("(failure 4)"), 1);
  BETWEEN(b.until("the retry", Link::kSlowRetryMs + 1000, [&] { return b.link() == LinkState::Running; }),
          Link::kSlowRetryMs - 50, Link::kSlowRetryMs + kPoll);
  // two minutes on, a drop-out is once more a gap that mends itself
  b.pass(Link::kWedgeWindowMs, 250);
  const int opens = b.engine.count("open");
  b.engine.rx_state = "lost";
  b.until("a reopen at once", 1000, [&] { return b.engine.count("open") == opens + 1 && b.link() == LinkState::Running; });
  SAME(b.engine.count("hold"), Link::kLossReopens + 1);
}

void plugged_in_again_an_adapter_that_dropped_out_has_a_clean_slate() {
  Bench b;
  b.run();
  for (int i = 0; i <= 2 * Link::kLossReopens; i++) {
    if (i == Link::kLossReopens) {
      b.unplug(at_usb3());
      b.pass(500);
      SAME(b.link(), LinkState::NoAdapter);
      b.plug(at_usb3());
      continue;
    }
    b.engine.rx_state = "lost";
    b.pass(1000);
    SAME(b.link(), LinkState::Running);
  }
  SAME(b.engine.said("(failure "), 0);
}

void a_receiver_in_error_for_a_moment_is_left_alone() {
  Bench b;
  b.run();
  b.engine.rx_state = "error";  // for a fifth of a second before it tries a failed retune again by itself
  b.pass(600);
  b.engine.rx_state = "";
  b.pass(8000);
  SAME(b.link(), LinkState::Running);
  SAME(b.engine.order(kOpens), "open");
}

void a_receiver_stuck_in_error_with_no_samples_is_ended_by_the_stall_rule() {
  Bench b;
  b.run();
  b.pass(1000);
  b.engine.rx_state = "error";
  b.engine.freeze_banks = true;
  BETWEEN(b.until("the radio closed", 6000, [&] { return b.engine.count("close") == 1; }), 4000, 4600);
  b.engine.freeze_banks = false;
  b.until("the reopen", 3000, [&] { return b.engine.count("open") == 2; });
  SAME(b.link(), LinkState::Running);
}

void a_receiver_still_closed_at_the_first_poll_after_the_open_is_not_torn_down() {
  Bench b;
  b.channel(5760, 'F');
  b.system.bus = {at_usb3()};
  b.usb.held = true;
  b.start();
  b.usb.held = false;
  b.settle();
  SAME(b.link(), LinkState::Running);
  b.engine.rx_state = "closed";  // until its own thread first runs
  b.pass(500);
  b.engine.rx_state = "";
  b.pass(8000);
  SAME(b.engine.order(kOpens), "open");
}

void a_radio_that_opens_but_never_streams_is_retried_less_often_and_says_what_to_do() {
  Bench b;
  b.run();
  b.engine.freeze_banks = true;
  b.until("the fourth failure in a row", 60'000, [&] { return b.engine.count("close") >= Link::kPersistentFailures; });
  SAME(b.link(), LinkState::Waiting);
  SAME(b.message(), "The adapter stopped sending data. " + kReplug);
  const int closes = b.engine.count("close");
  b.engine.freeze_banks = false;  // and it still recovers by itself
  BETWEEN(b.until("the reopen", Link::kSlowRetryMs + 1000, [&] { return b.link() == LinkState::Running; }),
          Link::kSlowRetryMs - 50, Link::kSlowRetryMs + kPoll);
  b.pass(Link::kHealthyMs + 2000);
  SAME(b.link(), LinkState::Running);
  SAME(b.engine.count("close"), closes);
  b.engine.stopped = "other";  // a clean slate after the healthy spell: the next failure is a first one
  b.until("closed", 500, [&] { return b.link() == LinkState::Waiting; });
  SAME(b.message(), "The radio stopped.");
}

void a_stalled_bank_counter_is_reopened_after_four_seconds() {
  Bench b;
  b.run();
  b.pass(1000);
  b.engine.freeze_banks = true;
  BETWEEN(reopens(b, 6000, "The adapter stopped sending data."), 4000, 4600);
}

void banks_frozen_for_three_seconds_and_a_computer_that_slept_are_no_stall() {
  Bench b;
  b.run();
  b.engine.freeze_banks = true;
  b.pass(3000);
  b.engine.freeze_banks = false;
  b.pass(10'000);
  SAME(b.engine.order(kOpens), "open");
  // asleep for ten seconds: nothing was polled, and the first second back the counter has not moved yet
  b.engine.freeze_banks = true;
  b.pass(10'000, 10'000);
  b.pass(1000);
  b.engine.freeze_banks = false;
  b.pass(6000);
  SAME(b.link(), LinkState::Running);
  SAME(b.engine.order(kOpens), "open");
}

// ---------------------------------------------------------------------------------------- the switch to USB 3
// Plugged in at USB 2 and asked for USB 3; still on the bus.
void asked_for_usb3(Bench &b) {
  if (b.settings.get().channel_mhz == 0) b.channel(5760, 'F');
  b.engine.switch_results = {"requested"};
  b.system.bus.push_back(at_usb2());
  b.start();
  SAME(b.link(), LinkState::Switching);
}

void the_switch_to_usb3_waits_for_the_adapter_to_come_back_and_opens_it() {
  Bench b;
  asked_for_usb3(b);
  b.pass(300);
  SAME(b.state().headline, "Switching to USB 3");
  b.bus_changed();  // (of something else, while it is still about to leave)
  SAME(b.link(), LinkState::Switching);
  SAME(b.engine.count("switch"), 1);
  b.unplug(at_usb2());
  SAME(b.link(), LinkState::Switching);
  b.pass(1500);
  SAME(b.link(), LinkState::Switching);
  b.plug(at_usb3());
  SAME(b.link(), LinkState::Running);
  SAME(b.engine.named("open"), times(1, "open 2:4"));
  SAME(b.engine.count("switch"), 2);
  SAME(b.engine.last("watch"), kF2);
}

void an_adapter_that_never_comes_back_fails_after_14_seconds_and_can_be_tried_again() {
  Bench b;
  asked_for_usb3(b);
  b.unplug(at_usb2());
  b.pass(13'500);
  SAME(b.link(), LinkState::Switching);
  b.pass(1000);
  SAME(b.link(), LinkState::Failed);
  CHECK(b.message().starts_with("No adapter after the switch to USB 3"));
  b.pass(10'000);  // (and that is still said when the bus has been asked a few times more)
  SAME(b.link(), LinkState::Failed);
  SAME(b.state().headline, "Adapter problem");
  SAME(b.state().action, std::optional<std::string>("Try again"));
  // it is there after all, and nobody told: the click on the status opens it
  b.system.bus = {at_usb3()};
  b.act([](Actions &a) { a.status_action(); });
  SAME(b.link(), LinkState::Running);
  SAME(b.engine.last("watch"), kF2);
}

void an_adapter_that_is_back_late_is_opened_all_the_same() {
  Bench b;
  asked_for_usb3(b);
  b.unplug(at_usb2());
  b.pass(16'000);
  SAME(b.link(), LinkState::Failed);
  b.plug(at_usb3());
  SAME(b.link(), LinkState::Running);
}

void back_before_its_driver_it_is_opened_when_that_is_there() {
  Bench b;
  asked_for_usb3(b);
  b.unplug(at_usb2());
  b.pass(1500);
  b.plug(with(at_usb3(), Access::WrongDriver));  // Windows has yet to bind the driver
  SAME(b.link(), LinkState::Switching);
  b.pass(1000);
  SAME(b.link(), LinkState::Switching);  // no set-up is asked for meanwhile
  SAME(b.engine.count("open"), 0);
  b.system.bus = {at_usb3()};
  BETWEEN(b.until("opened", 1000, [&] { return b.link() == LinkState::Running; }), 0, Link::kSettleLookMs + kPoll);
}

void back_without_the_right_to_open_it_and_gone_again_is_not_switching_for_ever() {
  Bench b;
  asked_for_usb3(b);
  b.unplug(at_usb2());
  b.plug(with(at_usb3(), Access::Denied));
  b.pass(Link::kSettleMs + 500);
  SAME(b.link(), LinkState::Setup);
  b.unplug(at_usb3());  // well within the 14 s
  b.pass(20'000);
  SAME(b.link(), LinkState::NoAdapter);
}

// The USB 2 device is still listed for a moment beside the USB 3 one that it has become.
void the_old_device_going_late_changes_nothing() {
  Bench b;
  asked_for_usb3(b);
  b.plug(at_usb3());
  SAME(b.link(), LinkState::Running);
  SAME(b.engine.last("open"), "open 2:4");
  b.unplug(at_usb2());
  b.pass(500);
  SAME(b.link(), LinkState::Running);
  SAME(b.engine.count("close"), 0);
}

void another_adapter_coming_and_going_changes_nothing_and_its_own_going_still_does() {
  Bench b;
  b.run();
  b.plug(at_usb2("7"));
  b.pass(500);
  b.unplug(at_usb2("7"));
  b.pass(500);
  SAME(b.link(), LinkState::Running);
  SAME(b.engine.order(kOpens), "open");
  b.unplug(at_usb3());
  b.pass(500);
  SAME(b.link(), LinkState::NoAdapter);
}

void each_time_it_is_plugged_in_it_is_asked_for_usb3() {
  Bench b;
  b.channel(5760, 'F');
  b.start();
  for (int i = 1; i <= 4; i++) {
    b.engine.switch_results = {"requested"};
    b.plug(at_usb2());
    SAME(b.link(), LinkState::Switching);
    b.unplug(at_usb2());
    b.plug(at_usb3());
    SAME(b.link(), LinkState::Running);
    b.unplug(at_usb3());
    b.pass(500);
    SAME(b.link(), LinkState::NoAdapter);
  }
}

// ---------------------------------------------------------------------------------------- USB 2
// Asked for USB 3, and back at USB 2: the port, the cable or a hub has no USB 3 lines.
void back_at_usb2(Bench &b) {
  b.engine.fast = false;
  b.engine.switch_result = "already_tried";
  asked_for_usb3(b);
  b.unplug(at_usb2());
  b.plug(at_usb2());
  SAME(b.link(), LinkState::Running);
  CHECK(b.core->link().usb2);
  b.pass(300);
}

void on_usb2_the_radio_watches_and_the_signal_tab_says_what_that_leaves_out() {
  Bench b;
  back_at_usb2(b);
  SAME(b.engine.last("watch"), kF2);
  SAME(b.state().headline, "F2 · 5760 MHz");
  CHECK(b.state().stats.starts_with(tr(Txt::usb2_advice) + "\nUSB 2"));
  b.pass(10'000);
  b.bus_changed();  // (its own coming, told late)
  SAME(b.link(), LinkState::Running);
  SAME(b.engine.count("open"), 1);
  SAME(b.engine.count("switch"), 2);
}

void a_port_that_only_bounces_it_is_asked_twice_and_then_taken_as_it_is() {
  Bench b;
  b.engine.fast = false;
  b.engine.switch_result = "requested";
  b.system.bus = {at_usb2()};
  b.start();
  for (int i = 0; i < 2; i++) {
    SAME(b.link(), LinkState::Switching);
    b.unplug(at_usb2());
    b.plug(at_usb2());
  }
  SAME(b.link(), LinkState::Running);
  SAME(b.engine.count("switch"), Link::kMaxSwitchRequests);
}

void on_usb2_the_first_run_scans_as_on_usb3() {
  Bench b;
  b.engine.fast = false;
  b.system.bus = {at_usb2()};
  b.start();
  SAME(b.engine.named("scan"), times(1, "scan 0"));
}

// No block comes through in time: said once and left, not opened again and again for ever.
void a_usb2_link_too_slow_for_video_says_so_and_is_left_until_asked_or_plugged_in_again() {
  Bench b;
  back_at_usb2(b);
  const auto fails = [&](int opens) {
    b.engine.usb2_mb_s = 6.2;
    b.engine.stopped = "usb2_too_slow";
    b.engine.rx_error = "stream keeps failing: framing: bank 185: 31 banks lost in a row";
    b.pass(1000);
    SAME(b.link(), LinkState::Failed);
    SAME(b.state().detail, tr(Txt::link_usb2_too_slow, {6}));
    SAME(b.core->link().cause, b.engine.rx_error);
    b.pass(60'000, 250);
    SAME(b.engine.count("open") * 10 + b.engine.count("close"), opens * 11);  // left alone
    SAME(b.link(), LinkState::Failed);
  };
  fails(1);
  SAME(b.state().action, std::optional<std::string>("Try again"));
  b.act([](Actions &a) { a.status_action(); });
  SAME(b.link(), LinkState::Running);
  fails(2);
  b.unplug(at_usb2());
  SAME(b.link(), LinkState::NoAdapter);
  b.pass(500);
  b.plug(at_usb2());
  SAME(b.link(), LinkState::Running);
  SAME(b.engine.count("open"), 3);
}

void an_hdzero_channel_on_usb2_says_it_needs_usb3() {
  Bench b;
  b.channel(5760, 'F', true);
  b.engine.locked = true;  // an analog VTX on that very channel
  back_at_usb2(b);
  for (int i = 0; i < 2; i++) {
    SAME(b.state().headline + "|" + b.state().detail, "HDZero F2 · 5760 MHz|" + tr(Txt::hdzero_needs_usb3));
    SAME(b.engine.mode, "idle");
    b.pass(3000);
  }
}

// seen: whether anybody told of the unplugging
void usb2_then_a_good_cable_switches_and_watches(bool seen) {
  Bench b;
  back_at_usb2(b);
  b.unplug(at_usb2(), seen);
  if (!seen) b.engine.rx_state = "lost";
  b.pass(500);
  SAME(b.link(), LinkState::NoAdapter);
  b.engine.fast = true;
  b.engine.switch_results = {"requested"};
  b.engine.switch_result = "not_needed";
  b.plug(at_usb2());
  SAME(b.link(), LinkState::Switching);
  b.unplug(at_usb2());
  b.plug(at_usb3());
  b.pass(300);
  SAME(b.link(), LinkState::Running);
  CHECK(!b.core->link().usb2);
  CHECK(!b.state().stats.starts_with(tr(Txt::usb2_advice)));
  SAME(b.engine.named("watch"), times(2, kF2));
}

// ---------------------------------------------------------------------------------------- plugged in and out
void unplugged_while_running_it_is_closed_and_plugged_in_it_is_opened_and_tuned() {
  Bench b;
  b.run();
  b.unplug(at_usb3());
  b.pass(500);
  SAME(b.link(), LinkState::NoAdapter);
  SAME(b.engine.count("close"), 1);
  SAME(b.state().headline, "No adapter");
  SAME(b.state().detail, tr(Txt::status_no_adapter_detail));
  b.pass(10'000);
  SAME(b.engine.count("open"), 1);
  b.plug(at_usb3());
  SAME(b.link(), LinkState::Running);
  SAME(b.engine.named("watch"), times(2, kF2));
}

// A bus that cannot be listed for once must not take the live picture away.
void while_samples_come_an_adapter_missing_from_the_list_is_not_believed_gone() {
  Bench b;
  b.run();
  const auto bus = std::exchange(b.system.bus, {});
  b.engine.on_bus = nullptr;  // (the radio streams on)
  b.bus_changed();
  b.pass(5000);
  SAME(b.link(), LinkState::Running);
  b.system.bus = bus;  // it can be listed again; and then the stream hesitates for a poll
  b.engine.freeze_banks = true;
  b.pass(300);
  b.engine.freeze_banks = false;
  b.pass(2000);
  SAME(b.link(), LinkState::Running);
  SAME(b.engine.order(kOpens), "open");
}

void unplugged_during_the_opening_it_stands_down_when_the_open_returns() {
  Bench b;
  b.channel(5760, 'F');
  b.system.bus = {at_usb3()};
  b.usb.held = true;
  b.start();
  SAME(b.link(), LinkState::Opening);
  const auto call = into_call(b);
  b.unplug(at_usb3());
  SAME(b.link(), LinkState::NoAdapter);
  out_of_call(b, call);  // (the open in flight has succeeded all the same)
  b.pass(1000);
  SAME(b.link(), LinkState::NoAdapter);
  SAME(b.engine.order({"open", "close", "watch", "scan"}), "open close");
}

// Gone and back twice while the first open hangs on: of the opens queued behind it only the last still counts.
void opens_given_up_before_their_turn_never_reach_the_adapter() {
  Bench b;
  b.channel(5760, 'F');
  b.system.bus = {at_usb3()};
  b.usb.held = true;
  b.start();
  const auto call = into_call(b);
  for (int i = 0; i < 2; i++) {
    b.unplug(at_usb3());
    b.pass(120);
    b.plug(at_usb3());
    b.pass(50);
  }
  out_of_call(b, call);
  SAME(b.link(), LinkState::Running);
  SAME(b.engine.order({"switch", "open", "close"}), "switch open close switch open");
  SAME(b.engine.named("watch"), times(1, kF2));
  // the app ends with one queued: it is not opened to be closed again
  Bench ends;
  ends.system.bus = {at_usb3()};
  ends.usb.held = true;
  ends.start();
  ends.core->stop();
  ends.usb.held = false;
  ends.pass(1000);
  CHECK(ends.core->ended());
  SAME(ends.engine.order({"switch", "open", "close"}), "");
}

// The same on a thread of the worker's own, given up while the adapter is being asked for USB 3: that call ends, and
// nothing is opened after it but what is wanted by then.
void given_up_from_another_thread_an_open_goes_no_further() {
  struct Asked : FakeEngine {
    std::promise<void> inside, answer;
    std::string usb3_switch(const Adapter &a) override {
      std::string s = FakeEngine::usb3_switch(a);
      if (count("switch") == 1) {
        inside.set_value();
        answer.get_future().wait();
      }
      return s;
    }
  } engine;
  FakeSystem system;
  const SystemPorts ports = system.ports();
  SettingsStore settings{""};
  std::mutex m;
  std::deque<std::function<void()>> posted;
  ThreadWorker worker([&](std::function<void()> f) {
    const std::lock_guard l(m);
    posted.push_back(std::move(f));
  });
  Link link(engine, ports, settings, worker, {[] {}, [] {}, [](const std::string &) {}});
  const auto comes = [&](const std::function<bool()> &so) {
    using Clock = std::chrono::steady_clock;
    for (const auto end = Clock::now() + std::chrono::seconds(30); Clock::now() < end && !so();) {
      std::deque<std::function<void()>> now;
      {
        const std::lock_guard l(m);
        now.swap(posted);
      }
      for (const auto &f : now) f();
      std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    return so();
  };
  system.bus = {at_usb3()};
  link.start();
  engine.inside.get_future().wait();
  for (int i = 0; i < 3; i++) {
    system.now += 100;
    system.bus = {};
    link.bus_changed();
    system.now += 100;
    system.bus = {at_usb3()};
    link.bus_changed();
  }
  engine.answer.set_value();
  CHECK(comes([&] { return link.running(); }));
  SAME(engine.order({"switch", "open", "close"}), "switch switch open");
  link.stop();
  CHECK(comes([&] { return link.ended(); }));
  SAME(engine.order(kOpens), "open close");
}

// ---------------------------------------------------------------------------------------- it drops off as it is opened
const std::string kDropping = "Trying again|" + tr(Txt::link_keeps_dropping);
const std::string kStarting = "Starting the radio|" + tr(Txt::status_opening_detail);
const std::string kNoAdapter = "No adapter|" + tr(Txt::status_no_adapter_detail);

std::string words(Bench &b) { return b.state().headline + "|" + b.state().detail; }
std::string shows(Bench &b) {
  b.pass(50);
  return words(b);
}
// Behind two hubs: plugged in and about to be opened, it is gone from the bus in the middle of that, and the open fails.
// `meanwhile` is what the status says then.
void drops_off(Bench &b, const std::string &meanwhile, const Adapter &a = at_usb3()) {
  b.engine.open_results = {"rtw_read: iostream stream error"};
  const auto call = into_call(b);
  b.pass(300);
  b.unplug(a);
  SAME(shows(b), meanwhile);
  out_of_call(b, call);
  b.usb.held = true;
  SAME(shows(b), meanwhile);
}
// ... `times` times, back after a moment each time but the last.
void keeps_dropping(Bench &b, int times) {
  for (int i = 1; i <= times; i++) {
    if (i > 1) b.plug(at_usb3());
    drops_off(b, i < Link::kDropAdviceCount ? kNoAdapter : kDropping);
  }
}
// The adapter at USB 3, on its way to being opened by the held worker.
void about_to_open(Bench &b) {
  b.channel(5760, 'F');
  b.system.bus = {at_usb3()};
  b.usb.held = true;
  b.start();
  SAME(shows(b), kStarting);
}

void an_adapter_that_keeps_dropping_off_is_told_of_steadily_and_opened_at_once_until_it_gets_through() {
  Bench b;
  about_to_open(b);
  for (int i = 1; i <= 16; i++) {
    drops_off(b, i < 3 ? kNoAdapter : kDropping);
    b.plug(at_usb3());
    SAME(shows(b), i < 3 ? kStarting : kDropping);
    SAME(b.usb.waiting(), size_t{1});  // (its open: no wait for a retry)
  }
  SAME(b.engine.count("open"), 16);
  SAME(b.state().tone, Tone::Warn);
  SAME(b.state().stats, tr(Txt::link_keeps_dropping));
  b.act([](Actions &a) { a.status_action(); });  // (it is being tried already)
  SAME(shows(b), kDropping);
  SAME(b.engine.said("adapter detached while or soon after it was opened (16 in a row)"), 1);
  b.usb.held = false;
  b.settle();
  SAME(b.link(), LinkState::Running);
  SAME(b.engine.count("open"), 17);
  SAME(b.engine.named("watch"), times(1, kF2));
  // once it has run for a while that is forgotten
  b.pass(Link::kHealthyMs + 1000);
  b.unplug(at_usb3());
  b.pass(500);
  SAME(shows(b), kNoAdapter);
  b.usb.held = true;
  b.plug(at_usb3());
  SAME(shows(b), kStarting);
  drops_off(b, kNoAdapter);
  b.plug(at_usb3());
  drops_off(b, kNoAdapter);
}

void unplugged_after_it_kept_dropping_off_it_is_no_adapter_within_seconds() {
  for (const int drops : {3, 8}) {
    Bench b;
    about_to_open(b);
    keeps_dropping(b, drops);
    BETWEEN(100 + b.until("no adapter", 9000, [&] { return b.link() == LinkState::NoAdapter; }), Link::kKeepsDroppingBackMs,
            Link::kKeepsDroppingBackMs + 2 * kPoll);
    SAME(shows(b), kNoAdapter);
    b.pass(10'000);
    // plugged in again, it starts afresh
    b.plug(at_usb3());
    SAME(shows(b), kStarting);
    keeps_dropping(b, 2);
  }
  // away for a while after each drop, it is one that is unplugged again and again
  Bench b;
  about_to_open(b);
  for (int i = 0; i < 6; i++) {
    drops_off(b, kNoAdapter);
    b.pass(2000);
    b.plug(at_usb3());
    SAME(shows(b), kStarting);
  }
}

// Over a USB 3 link that is too poor (issue 211) it is on the bus for a moment and away for up to six seconds, over and
// over. One status holds all the while, at whichever speed it is back and however its open ends, and it is opened at once.
void away_for_up_to_six_seconds_at_a_time_it_has_one_status() {
  // ms, from the log: most are short, the long ones come in between
  constexpr int64_t kAway[] = {380, 110, 1710, 340, 2330, 780, 30, 510, 4300, 120, 550, 6110, 90, 660, 1540, 370,
                               2670, 230, 840, 3410, 140, 530, 5170, 980, 280, 1330, 4840, 450, 2190, 620, 6000, 200};
  Adapter slow = at_usb3();  // the same port and bus, as that log has it
  slow.speed = 3;
  for (const char *error : {"claim failed (adapter busy?)", "adapter not found"})
    for (const Adapter &back : {at_usb3(), slow})
      for (const bool told_first : {false, true}) {  // the bus tells of the drop before the open is over, or after
        Bench b;
        about_to_open(b);
        keeps_dropping(b, Link::kDropAdviceCount);
        std::vector<std::string> seen;  // each status that there was, once
        const auto pass = [&](int64_t ms) {
          for (const int64_t end = b.system.now + ms; b.system.now < end;) {
            b.pass(std::min<int64_t>(end - b.system.now, 10));
            const std::string now = words(b);
            if (std::find(seen.begin(), seen.end(), now) == seen.end()) seen.push_back(now);
          }
        };
        for (const int64_t away : kAway) {
          pass(away);
          const size_t jobs = b.usb.waiting();
          b.plug(back);
          SAME(b.usb.waiting(), jobs + 1);  // (its open)
          pass(10);
          b.engine.open_results = {error};
          const auto call = into_call(b);
          if (told_first) b.unplug(back);
          out_of_call(b, call);
          b.usb.held = true;
          pass(20);
          if (!told_first) b.unplug(back);
        }
        SAME(seen, std::vector<std::string>{kDropping});
        const size_t drops = Link::kDropAdviceCount + std::size(kAway);
        SAME(b.engine.said("(" + std::to_string(drops) + " in a row)"), 1);
        SAME(b.system.asked_who, std::vector<std::string>{});
      }
}

// Refused right after a drop, it may be about to go once more, unless it stays and is refused again.
void refused_twice_after_it_dropped_off_it_is_in_use() {
  for (const int drops : {1, 2, 4}) {
    Bench b;
    about_to_open(b);
    keeps_dropping(b, drops);
    b.system.holder = "Google Chrome";
    b.engine.open_result = "claim failed (adapter busy?)";
    b.usb.held = false;
    b.plug(at_usb3());
    SAME(shows(b), drops < Link::kDropAdviceCount ? "Trying again|The radio didn't start." : kDropping);
    BETWEEN(50 + b.until("the second try", 4000, [&] { return b.engine.count("open") == drops + 2; }), Link::kFirstRetryMs,
            Link::kFirstRetryMs + kPoll);
    SAME(shows(b), "Adapter in use|" + tr(Txt::link_in_use_by, {"Google Chrome"}));
  }
}

// The bus tells of its return late, or not at all: it is looked for before it is called unplugged.
void back_from_a_drop_with_nobody_told_it_is_opened_all_the_same() {
  Bench b;
  about_to_open(b);
  keeps_dropping(b, 4);
  b.plug(at_usb3(), false);
  BETWEEN(b.until("its open", 3000, [&] { return b.usb.waiting() == 1; }), 0, Link::kLookMs + kPoll);
  SAME(shows(b), kDropping);
}

void plugged_in_elsewhere_or_another_chosen_its_drops_are_forgotten() {
  {
    Bench b;
    about_to_open(b);
    keeps_dropping(b, 4);
    b.pass(500);
    b.plug(at_usb3("7"));  // (quick hands)
    SAME(shows(b), kStarting);
    drops_off(b, kNoAdapter, at_usb3("7"));
  }
  {
    Bench b;
    about_to_open(b);
    keeps_dropping(b, 4);
    b.pass(500);
    b.plug(with(at_usb3("7"), Access::WrongDriver));  // Windows sets that port up first
    SAME(shows(b), kNoAdapter);
    b.pass(Link::kDropBackMs);
    SAME(shows(b), kNoAdapter);
    b.system.bus = {at_usb3("7")};
    b.pass(Link::kSettleLookMs + kPoll);
    SAME(shows(b), kStarting);
  }
  for (const bool away : {false, true}) {
    Bench b;
    b.settings.update([](Settings &s) { s.adapter = "2:4"; });
    about_to_open(b);
    b.plug(at_usb3("7"));
    for (int i = 1; i <= 4; i++) {
      drops_off(b, i < 3 ? "No adapter|" + tr(Txt::status_other_adapter_detail) : kDropping);
      if (i < 4 || !away) b.plug(at_usb3());
    }
    b.settings.update([](Settings &s) { s.adapter = "2:7"; });
    b.act([](Actions &a) { a.pick_adapter(); });
    SAME(shows(b), kStarting);
    b.usb.held = false;
    b.settle();
    SAME(b.link(), LinkState::Running);
    SAME(b.engine.last("open"), "open 2:7");
  }
}

// The open may be back with its error before the bus tells why: and refused, it is not in use for that.
void an_open_that_fails_just_before_the_bus_tells_of_the_drop() {
  for (const char *error : {"CreateRadio failed", "claim failed (adapter busy?)"}) {
    Bench b;
    about_to_open(b);
    for (int i = 1; i <= 6; i++) {
      b.engine.open_results = {i == 1 ? "CreateRadio failed" : error};
      out_of_call(b, into_call(b));
      b.usb.held = true;
      SAME(shows(b), i <= 3 ? "Trying again|The radio didn't start." : kDropping);
      b.unplug(at_usb3());
      SAME(shows(b), i < 3 ? kNoAdapter : kDropping);
      b.plug(at_usb3());
      SAME(shows(b), i < 3 ? kStarting : kDropping);
    }
    SAME(b.system.asked_who, std::vector<std::string>{});
    // it stays on the bus, and still does not start: that is another trouble, and has its own words and waits
    b.engine.open_result = "bring-up failed";
    b.usb.held = false;
    b.settle();
    SAME(shows(b), kDropping);
    BETWEEN(50 + b.until("the retry", 6000, [&] { return b.engine.count("open") == 8; }), 2500, 2500 + kPoll);
    SAME(shows(b), "Trying again|The radio didn't start.");
    SAME(b.core->link().cause, "bring-up failed");
    b.pass(15'000);
    SAME(b.message(), "The radio didn't start. " + kReplug);
  }
}

// It gets through, and the radio then fails for a reason of its own: that is said.
void a_radio_that_fails_after_the_drops_says_why() {
  Bench b;
  about_to_open(b);
  keeps_dropping(b, 4);
  b.usb.held = false;
  b.plug(at_usb3());
  SAME(b.link(), LinkState::Running);
  b.pass(2000);
  b.engine.stopped = "other";
  b.pass(500);
  SAME(shows(b), "Trying again|The radio stopped.");
  b.usb.held = true;
  b.until("the retry", 3000, [&] { return b.usb.waiting() > 0; });
  SAME(shows(b), kStarting);
}

// While it runs it is off the bus, and back before the radio has noticed.
void off_for_a_moment(Bench &b) {
  b.unplug(at_usb3(), false);
  b.core->bus_changed();
  b.plug(at_usb3(), false);
  b.core->bus_changed();
  b.engine.rx_state = "lost";
}

// It opens, and is off the bus for a moment a second or so later.
void dropping_off_soon_after_the_open_counts_as_well() {
  Bench b;
  b.run();
  const auto drops = [&] {
    b.pass(1500);
    off_for_a_moment(b);
    b.usb.held = true;
    b.pass(300);
  };
  const auto gets_through = [&] {
    b.usb.held = false;
    b.settle();
    SAME(b.link(), LinkState::Running);
  };
  for (int i = 1; i <= 8; i++) {
    drops();
    SAME(shows(b), i < 3 ? "Restarting the radio|The adapter stopped answering." : kDropping);
    SAME(b.engine.named("hold"), times(i, "hold 6000"));  // (the last picture stays, whatever is said meanwhile)
    gets_through();
    CHECK(shows(b).starts_with("F2 · 5760 MHz|"));
  }
  SAME(b.engine.said("(failure "), 0);
  SAME(b.engine.count("open"), 9);
  // after a healthy spell it is an adapter that stopped answering, as ever
  b.pass(Link::kHealthyMs);
  drops();
  SAME(shows(b), "Restarting the radio|The adapter stopped answering.");
  SAME(b.engine.said("still plugged in (1 in 2 min)"), 1);
  gets_through();
}

// ... and that lets the picture go as ever where the reopening ends without one.
void a_drop_that_does_not_end_in_a_picture_lets_the_last_one_go() {
  for (const bool gone : {false, true}) {
    Bench b;
    about_to_open(b);
    keeps_dropping(b, 2);
    b.plug(at_usb3());
    b.usb.held = false;
    b.settle();
    b.pass(1500);
    off_for_a_moment(b);
    b.usb.held = true;
    b.pass(300);
    SAME(shows(b), kDropping);
    SAME(b.engine.named("hold"), times(1, "hold 6000"));
    if (gone) {
      drops_off(b, kDropping);
    } else {
      b.engine.open_results = {"bring-up failed"};
      b.usb.held = false;
      b.settle();
    }
    SAME(b.engine.last("hold"), "hold 0");
  }
}

// A refusal right after such a drop may be one more, though an open had failed before with the adapter there.
void refused_after_such_a_drop_it_is_not_in_use_whatever_had_failed_before() {
  for (const int drops : {0, 4}) {
    Bench b;
    about_to_open(b);
    if (drops > 0) {
      keeps_dropping(b, drops);
      b.plug(at_usb3());
    }
    b.engine.open_results = {"bring-up failed"};
    b.usb.held = false;
    b.settle();
    SAME(b.link(), LinkState::Waiting);
    b.until("the retry", 4000, [&] { return b.link() == LinkState::Running; });
    b.pass(1500);
    off_for_a_moment(b);
    b.engine.open_results = {"claim failed (adapter busy?)"};
    b.pass(300);
    SAME(shows(b), drops == 0 ? "Trying again|The radio didn't start." : kDropping);
    SAME(b.engine.said("(" + std::to_string(drops + 1) + " in a row)"), 1);
    SAME(b.system.asked_who, std::vector<std::string>{});
  }
}

// It has got through, and then the USB link freezes, or the adapter stops answering with the bus seeing nothing: other
// troubles, with words and advice of their own, however short the radio runs each time.
void a_link_that_freezes_after_the_drops_is_not_dropping_off() {
  const std::string froze = "Restarting the radio|The adapter's USB link froze.";
  Bench b;
  about_to_open(b);
  keeps_dropping(b, 4);
  b.usb.held = false;
  b.plug(at_usb3());
  for (int i = 1; i <= 5; i++) {
    b.pass(6000);
    b.usb.held = true;
    b.engine.stopped = "wedged";
    b.pass(300);
    SAME(shows(b), i < Link::kWedgeAdviceCount
                       ? froze
                       : "Restarting the radio|" + tr(Plural::link_froze_often, i, {i, Link::kWedgeWindowMs / 60'000}));
    let_go(b);
  }
  SAME(b.engine.named("hold"), times(5, "hold 6000"));
  Bench c;
  about_to_open(c);
  keeps_dropping(c, 4);
  c.usb.held = false;
  c.plug(at_usb3());
  c.pass(5000);
  c.usb.held = true;
  c.engine.rx_state = "lost";
  c.pass(300);
  SAME(shows(c), "Restarting the radio|The adapter stopped answering.");
  SAME(c.engine.named("hold"), times(1, "hold 6000"));
}

// The computer's own Wi-Fi stick is one the app knows, too, with its Wi-Fi driver. It is not offered to be set up for each
// moment that the adapter is off the bus, and does not end the count.
void another_that_is_not_set_up_does_not_take_its_place_for_a_moment() {
  const Adapter other = with(at_usb2("9"), Access::WrongDriver, "rtwlanu");
  for (const bool at_first : {true, false}) {  // there from the start, or plugged in later
    Bench b;
    b.channel(5760, 'F');
    b.system.bus = {at_usb3()};
    if (at_first) b.system.bus.push_back(other);
    b.usb.held = true;
    b.start();
    if (!at_first) b.plug(other), b.pass(Link::kSettleMs + 3000);
    for (int i = 1; i <= 6; i++) {
      drops_off(b, i < 3 ? kNoAdapter : kDropping);
      b.plug(at_usb3());
      SAME(shows(b), i < 3 ? kStarting : kDropping);
    }
    // it stays away: then it is the other's turn
    drops_off(b, kDropping);
    BETWEEN(100 + b.until("the set-up", 9000, [&] { return b.link() == LinkState::Setup; }), Link::kKeepsDroppingBackMs,
            Link::kKeepsDroppingBackMs + 2 * kPoll);
    // ... which is what it is at once where that one was chosen
    b.plug(at_usb3());
    SAME(shows(b), kStarting);
    b.settings.update([](Settings &s) { s.adapter = "1:9"; });
    const auto call = into_call(b);
    b.unplug(at_usb3());
    SAME(b.link(), LinkState::Setup);
    out_of_call(b, call);
  }
  // one that can be opened is, at once
  Bench b;
  b.channel(5760, 'F');
  b.system.bus = {at_usb3(), at_usb3("9")};
  b.usb.held = true;
  b.start();
  const auto call = into_call(b);
  b.unplug(at_usb3());
  SAME(shows(b), kStarting);
  out_of_call(b, call);
  SAME(b.link(), LinkState::Running);
  SAME(b.engine.last("open"), "open 2:9");
}

// In the middle of a USB check: that it went off the bus is what is said, and no rate is blamed for it.
void a_usb_check_of_an_adapter_that_keeps_dropping_off() {
  Bench b;
  about_to_open(b);
  b.act([](Actions &a) { a.usb_check(); });
  keeps_dropping(b, 2);
  b.usb.held = false;
  b.plug(at_usb3());
  SAME(b.link(), LinkState::Running);
  b.pass(5000);
  b.engine.test_runs(40, 5);
  b.pass(250);
  b.unplug(at_usb3());
  b.pass(300);
  SAME(shows(b), kDropping);
  b.plug(at_usb3());
  SAME(b.link(), LinkState::Running);
  for (int s = 1; s <= 58 && b.engine.last("test") != "test 2 60"; s++) {
    b.pass(1000);
    if (b.engine.last("test") != "test 2 60") b.engine.test_runs(40, s);
  }
  SAME(b.engine.last("test"), "test 2 60");
  b.engine.test_runs(20, 60, true);
  b.pass(300);
  const std::string words = b.state().usb_check.words;
  CHECK(words.ends_with("20 MS/s: no drops in 60 s. " + tr(Plural::usb_check_breaks, 1, {1})));
}

void unplugged_and_in_again_while_it_runs_well_is_no_drop() {
  Bench b;
  b.run();
  for (int i = 0; i < 5; i++) {
    b.pass(Link::kHealthyMs + 1000);
    b.unplug(at_usb3());
    b.pass(400);
    SAME(b.link(), LinkState::NoAdapter);
    b.usb.held = true;
    b.plug(at_usb3());
    SAME(shows(b), kStarting);
    b.usb.held = false;
    b.settle();
    SAME(b.link(), LinkState::Running);
  }
  SAME(b.engine.said("in a row"), 0);
}

// Its power dips as it drops: it is at USB 2 again each time. Its leaving for USB 3 is asked for, and no drop, also where
// the bus tells of that before the call is back. The status holds through the switch, too.
void back_at_usb2_after_each_drop_the_switches_are_not_counted() {
  Bench b;
  b.channel(5760, 'F');
  b.system.bus = {at_usb2()};
  b.usb.held = true;
  b.start();
  for (int i = 1; i <= 5; i++) {
    b.engine.switch_results = {"requested"};
    const auto call = into_call(b);
    b.unplug(at_usb2());
    out_of_call(b, call);
    b.usb.held = true;
    SAME(shows(b), i <= 3 ? "Switching to USB 3|" + tr(Txt::status_switching_detail) : kDropping);
    b.pass(3000);
    SAME(shows(b), i <= 3 ? "Switching to USB 3|" + tr(Txt::status_switching_detail) : kDropping);
    b.plug(at_usb3());
    SAME(shows(b), i <= 3 ? kStarting : kDropping);
    drops_off(b, i < 3 ? kNoAdapter : kDropping);
    b.plug(at_usb2());
  }
  SAME(b.engine.count("open"), 5);
  // it never comes back from the switch
  b.engine.switch_results = {"requested"};
  out_of_call(b, into_call(b));
  b.unplug(at_usb2());
  b.pass(Link::kSwitchWaitMs - 1000);
  SAME(shows(b), kDropping);
  b.pass(1500);
  SAME(b.link(), LinkState::Failed);
  SAME(shows(b), "Adapter problem|" + tr(Txt::link_gone_after_switch));
  b.pass(5000);
  SAME(b.link(), LinkState::Failed);
}

// The same with the open's error first, now and then or each time.
void back_at_usb2_after_drops_that_the_bus_tells_of_late() {
  for (const int every : {1, 2, 3}) {
    Bench b;
    b.channel(5760, 'F');
    b.system.bus = {at_usb2()};
    b.usb.held = true;
    b.start();
    const auto drops = [&](int i) {
      b.engine.switch_results = {"requested"};
      const auto call = into_call(b);
      b.unplug(at_usb2());
      out_of_call(b, call);
      b.usb.held = true;
      b.pass(300);
      b.plug(at_usb3());
      SAME(shows(b), i <= 3 ? kStarting : kDropping);
      if (i % every == 0) {
        b.engine.open_results = {"rtw_read: iostream stream error"};
        out_of_call(b, into_call(b));
        b.usb.held = true;
        b.pass(50);
        b.unplug(at_usb3());
        SAME(shows(b), i < 3 ? kNoAdapter : kDropping);
      } else {
        drops_off(b, i < 3 ? kNoAdapter : kDropping);
      }
      b.pass(100);
      b.plug(at_usb2());
    };
    for (int i = 1; i <= 6; i++) drops(i);
    SAME(b.engine.count("open"), 6);
    // it opens, and is pulled out and in again (without power, so at USB 2): that is no drop of these
    b.engine.switch_results = {"requested"};
    b.usb.held = false;
    b.settle();
    b.unplug(at_usb2());
    b.plug(at_usb3());
    SAME(b.link(), LinkState::Running);
    b.pass(3000);
    b.unplug(at_usb3());
    b.pass(300);
    b.usb.held = true;
    b.plug(at_usb2());
    SAME(shows(b), kStarting);
    for (int i = 1; i <= 4; i++) drops(i);  // ... and what then drops off is counted as at first
  }
}

// Windows binds the driver a moment after it is back.
void the_status_holds_while_its_driver_is_not_back_yet() {
  Bench b;
  about_to_open(b);
  keeps_dropping(b, 3);
  for (int i = 0; i < 3; i++) {  // gone again before that, twice
    b.plug(with(at_usb3(), Access::WrongDriver));
    b.pass(400);
    SAME(shows(b), kDropping);
    if (i == 2) break;
    b.unplug(at_usb3());
    SAME(shows(b), kDropping);
  }
  b.system.bus = {at_usb3()};
  const size_t jobs = b.usb.waiting();
  b.until("its open", 1000, [&] { return b.usb.waiting() == jobs + 1; });
  SAME(shows(b), kDropping);
  drops_off(b, kDropping);
  b.plug(with(at_usb3(), Access::WrongDriver));  // ... and this time it stays without
  b.pass(Link::kSettleMs + 500);
  SAME(b.link(), LinkState::Setup);
}

void an_open_that_drags_on_after_the_drops_says_so() {
  Bench b;
  about_to_open(b);
  keeps_dropping(b, 3);
  b.plug(at_usb3());
  b.pass(24'000);
  SAME(shows(b), kDropping);
  b.pass(1500);
  SAME(shows(b), "Starting the radio|Taking too long. " + kReplug);
  b.usb.held = false;
  b.settle();
  SAME(b.link(), LinkState::Running);
}

void given_back_after_the_drops_it_is_left_alone() {
  Bench b;
  about_to_open(b);
  keeps_dropping(b, 3);
  b.plug(at_usb3());
  b.act([](Actions &a) { a.give_adapter_back(); });
  CHECK(b.state().setting_up);
  b.usb.held = false;
  b.pass(300);
  SAME(shows(b), "No adapter|" + tr(Txt::give_back_done));
  SAME(b.engine.count("open"), 3);
}

void an_open_that_drags_on_says_so_after_25_seconds() {
  Bench b;
  b.system.bus = {at_usb3()};
  b.usb.held = true;
  b.start();
  b.pass(24'000);
  SAME(b.link(), LinkState::Opening);
  SAME(b.state().detail, "A few seconds.");
  b.pass(1500);
  SAME(b.link(), LinkState::Opening);
  SAME(b.state().detail, "Taking too long. " + kReplug);
  b.usb.held = false;
  b.settle();
  SAME(b.link(), LinkState::Running);
}

// The bus is asked every two seconds while there is no adapter, and never by the clock while one is in use.
void the_bus_is_left_alone_while_the_adapter_is_in_use() {
  Bench b;
  b.start();
  const int before = b.system.lists;
  b.pass(20'000);
  BETWEEN(b.system.lists - before, 8, 11);
  b.plug(at_usb3());
  SAME(b.link(), LinkState::Running);
  const int running = b.system.lists;
  b.pass(20'000);
  SAME(b.system.lists, running);
}

// ---------------------------------------------------------------------------------------- set up, and given back
void an_adapter_with_another_driver_is_set_up_and_then_opened() {
  Bench b;
  b.channel(5760, 'F');
  b.system.bus = {with(at_usb3(), Access::WrongDriver, "rtwlanu")};
  b.start();
  b.pass(50);
  SAME(b.link(), LinkState::Setup);
#ifdef _WIN32
  SAME(b.state().setup, SetupNeeded::Driver);
  SAME(b.state().detail, tr(Txt::status_driver_detail));
#else
  SAME(b.state().setup, SetupNeeded::Access);
  SAME(b.state().detail, tr(Txt::status_held_detail));
#endif
  SAME(b.engine.count("open") + b.engine.count("switch"), 0);
  // refused: said for as long as it is so, and as before
  b.system.set_up_answer = "it was not allowed";
  b.usb.held = true;
  b.act([](Actions &a) { a.set_up_adapter(); });
  CHECK(b.state().setting_up && b.state().tone == Tone::Busy);
  b.act([](Actions &a) { a.status_action(); });  // (pressed again: one is enough)
  b.usb.held = false;
  b.pass(300);
  SAME(b.link(), LinkState::Setup);
  CHECK(!b.state().setting_up);
  b.pass(10'000);
  SAME(b.state().detail, tr(Txt::setup_failed, {"it was not allowed"}));
  CHECK(b.state().notices.empty());
  // done; the driver is bound a second later: until then it is still being set up
  b.system.set_up_answer = "";
  b.act([](Actions &a) { a.status_action(); });
  CHECK(b.state().detail != tr(Txt::setup_failed, {"it was not allowed"}));
  SAME(b.system.set_ups, times(2, "set up 2:4"));
  b.pass(1000);
  CHECK(b.state().setting_up);
  b.system.bus = {at_usb3()};
  b.pass(1000);
  SAME(b.link(), LinkState::Running);
  SAME(b.engine.last("watch"), kF2);
  SAME(b.state().setup, SetupNeeded::None);
}

void a_set_up_that_changes_nothing_is_offered_again() {
  Bench b;
  b.system.bus = {with(at_usb3(), Access::Denied)};
  b.start();
  b.act([](Actions &a) { a.set_up_adapter(); });
  CHECK(b.state().setting_up);
  b.pass(Link::kSettleMs + 500);
  SAME(b.link(), LinkState::Setup);
  CHECK(!b.state().setting_up);
}

// The helper did its part, and the system finishes it only as it starts: that is said, in both directions.
void a_set_up_that_needs_a_restart_says_so() {
  Bench b;
  b.channel(5760, 'F');
  b.system.bus = {with(at_usb3(), Access::WrongDriver, "rtwlanu")};
  b.start();
  b.system.set_up_answer = tr(Txt::setup_restart);
  b.act([](Actions &a) { a.set_up_adapter(); });
  b.pass(10'000);
  SAME(b.state().detail, tr(Txt::setup_failed, {tr(Txt::setup_restart)}));
  SAME(b.engine.said("set-up: " + tr(Txt::setup_restart)), 1);
  SAME(b.link(), LinkState::Setup);
  CHECK(!b.state().setting_up);
  // unplugged, and in again: it is not known to hold for this one
  const std::vector<Adapter> bus = std::exchange(b.system.bus, {});
  b.pass(3000);
  b.system.bus = bus;
  b.pass(Link::kSettleMs + 3000);
  SAME(b.link(), LinkState::Setup);
  CHECK(b.state().detail != tr(Txt::setup_failed, {tr(Txt::setup_restart)}));
  CHECK(b.state().notices.empty());
  // unplugged while it was set up: no card is there to say it
  b.usb.held = true;
  b.act([](Actions &a) { a.set_up_adapter(); });
  b.system.bus = {};
  b.pass(3000);
  b.usb.held = false;
  b.pass(300);
  SAME(b.link(), LinkState::NoAdapter);
  SAME(b.state().notices, times(1, tr(Txt::setup_failed, {tr(Txt::setup_restart)})));
  // given back, the same: it is not said to be a Wi-Fi adapter again before it is, nor opened while it still could be
  b.system.bus = {at_usb3()};
  b.pass(Link::kLookMs + kPoll);
  SAME(b.link(), LinkState::Running);
  const int opens = b.engine.count("open");
  b.system.give_back_answer.restart = true;
  b.act([](Actions &a) { a.give_adapter_back(); });
  b.pass(10'000);
  SAME(b.state().notices.back(), tr(Txt::give_back_restart));
  SAME(b.state().detail, tr(Txt::give_back_restart));
  SAME(b.engine.said("giving back: done, but for a restart"), 1);
  SAME(b.engine.count("open"), opens);
  CHECK(!b.state().can_give_back);
}

void set_up_by_other_means_it_is_opened_without_being_asked() {
  Bench b;
  b.system.bus = {with(at_usb3(), Access::WrongDriver)};
  b.start();
  b.pass(3000);
  b.system.bus = {at_usb3()};  // (another program put the driver in place, and nobody told)
  b.pass(Link::kLookMs + kPoll);
  SAME(b.link(), LinkState::Running);
}

void given_back_it_is_let_go_of_first_and_not_opened_again() {
  Bench b;
  b.run();
  b.usb.held = true;
  b.act([](Actions &a) { a.give_adapter_back(); });
  CHECK(b.state().setting_up);
  b.pass(5000);  // the system asks, and the bus is looked at meanwhile
  b.usb.held = false;
  b.pass(100);
  SAME(b.system.set_ups, times(1, "give back 2:4"));
  SAME(b.engine.order(kOpens), "open close");
  SAME(b.state().notices, times(1, tr(Txt::give_back_done)));
  // it could still be opened (Linux: until it is plugged in again), and is not
  b.pass(10'000);
  SAME(b.link(), LinkState::NoAdapter);
  SAME(b.engine.count("open"), 1);
  b.system.bus = {with(at_usb3(), Access::WrongDriver, "rtwlanu")};
  b.pass(3000);
  SAME(b.link(), LinkState::Setup);
  b.system.set_up_does = [&] { b.system.bus = {at_usb3()}; };
  b.act([](Actions &a) { a.set_up_adapter(); });
  SAME(b.link(), LinkState::Running);
}

void not_given_back_after_all_it_is_opened_again() {
  Bench b;
  b.run();
  b.system.give_back_answer.failed = "it was not allowed";
  b.usb.held = true;
  b.act([](Actions &a) { a.give_adapter_back(); });
  CHECK(b.state().setting_up);
  b.pass(5000);  // the system asks; nothing is opened meanwhile
  SAME(b.engine.count("open"), 1);
  b.usb.held = false;
  b.pass(300);
  SAME(b.link(), LinkState::Running);
  SAME(b.state().notices, times(1, tr(Txt::give_back_failed, {"it was not allowed"})));
  CHECK(b.state().can_give_back);
}

// What the set-up left on the computer is there without an adapter too, and so is the way back from it.
void it_can_be_given_back_with_none_plugged_in() {
  {
    Bench b;
    b.start();
    CHECK(!b.state().can_give_back);  // nothing was set up here
    b.plug(at_usb3());                // (by another program, then)
    b.pass(300);
    CHECK(b.state().can_give_back);
    b.unplug(at_usb3());
    b.pass(3000);
    CHECK(!b.state().can_give_back);
    b.plug(with(at_usb3(), Access::WrongDriver, "rtwlanu"));
    b.pass(Link::kSettleMs + 500);
    SAME(b.link(), LinkState::Setup);
    CHECK(!b.state().can_give_back);  // it is a Wi-Fi adapter
    b.system.set_up_does = [&] { b.system.bus = {at_usb3()}; };
    b.act([](Actions &a) { a.set_up_adapter(); });
    b.unplug(at_usb3());
    b.pass(3000);
    CHECK(b.state().can_give_back);
  }
  Bench b;
  b.system.set_up_there = true;
  b.start();
  b.pass(300);
  SAME(b.link(), LinkState::NoAdapter);
  CHECK(b.state().can_give_back);
  b.usb.held = true;
  b.act([](Actions &a) { a.give_adapter_back(); });
  CHECK(!b.state().can_give_back);  // (it is being done)
  b.usb.held = false;
  b.pass(300);
  SAME(b.system.set_ups, times(1, "give back none"));
  SAME(b.state().notices, times(1, tr(Txt::give_back_done_away)));
  CHECK(!b.state().can_give_back);
  b.pass(3000);
  // the next one is one like any other
  b.plug(at_usb3());
  b.pass(300);
  SAME(b.link(), LinkState::Running);
}

// ... and one that is plugged in while the system asks is a Wi-Fi adapter by the end.
void plugged_in_while_it_is_given_back() {
  Bench b;
  b.system.set_up_there = true;
  b.start();
  b.pass(300);
  b.usb.held = true;
  b.act([](Actions &a) { a.give_adapter_back(); });
  b.plug(with(at_usb3(), Access::WrongDriver, "rtwlanu"));
  b.pass(1000);
  b.usb.held = false;
  b.pass(300);
  SAME(b.state().notices, times(1, tr(Txt::give_back_done)));
}

// Another program's package may take the adapter in another port: the user is told, and it can be given back there again.
void another_programs_driver_that_is_left_is_told_of() {
  Bench b;
  b.run();
  b.system.give_back_answer.others = true;
  b.system.give_back_does = [&] { b.system.bus = {with(at_usb3(), Access::WrongDriver, "rtwlanu")}; };
  b.act([](Actions &a) { a.give_adapter_back(); });
  b.pass(300);
  SAME(b.state().notices, times(1, tr(Txt::give_back_done) + ". " + tr(Txt::give_back_others)));
  SAME(b.engine.said("another program's driver is left"), 1);
  SAME(b.link(), LinkState::Setup);
  CHECK(!b.state().can_give_back);
  b.system.bus = {};
  b.pass(3000);
  b.plug(at_usb3("5"));
  b.pass(300);
  CHECK(b.state().can_give_back);
  // with none plugged in, Windows chooses for the next one, and may choose that: no Wi-Fi is promised
  Bench none;
  none.system.set_up_there = true;
  none.system.give_back_answer.others = true;
  none.start();
  none.pass(300);
  none.act([](Actions &a) { a.give_adapter_back(); });
  none.pass(300);
  SAME(none.state().notices, times(1, tr(Txt::give_back_others_away)));
}

constexpr const char *kRefused = "permission denied opening the adapter (udev rule missing?)";  // Windows' answer, as wifi-sdr says it

void an_adapter_another_program_has_is_said_to_be_in_use_and_tried_again() {
  {
    Bench b;  // as the system's list tells it (Linux)
    b.system.bus = {with(at_usb3(), Access::Busy, "usbfs")};
    b.system.holder = "chrome";
    b.start();
    SAME(b.link(), LinkState::Waiting);
    SAME(b.state().headline, "Adapter in use");
    SAME(b.message(), "chrome is using the adapter. Once you close it, the radio starts by itself.");
    SAME(b.engine.count("open"), 0);
    SAME(b.engine.count("close"), 0);  // (there is nothing of the app's to close)
    b.system.bus = {at_usb3()};
    BETWEEN(b.until("the retry", 3000, [&] { return b.link() == LinkState::Running; }), 0, 2500 + kPoll);
  }
  Bench b;  // as only opening it tells (Windows)
  b.engine.open_results = {kRefused, "claim failed (adapter busy?)"};
  b.system.bus = {at_usb3()};
  b.start();
  SAME(b.message(), tr(Txt::link_in_use));
  b.until("the second try", 3000, [&] { return b.engine.count("open") == 2; });
  SAME(b.message(), tr(Txt::link_in_use));
  b.until("the third", 6000, [&] { return b.link() == LinkState::Running; });
}

// What the status line says from the start on, a line for each change: held for 40 s, and each refusal takes `ms`. Then a radio
// that takes 2 s to start.
std::vector<std::string> held_for_40_s(Bench &b, int64_t ms) {
  std::vector<std::string> said;
  b.channel(5760, 'F');
  b.engine.open_result = kRefused;
  b.system.bus = {at_usb3()};
  b.usb.held = true;
  b.start();
  std::optional<int64_t> since;
  for (const int64_t from = b.system.now; b.system.now - from < 60'000;) {
    const bool free = b.system.now - from >= 40'000;
    if (free) b.engine.open_result = "";
    if (b.usb.waiting() == 0) since.reset();
    else if (!since) since = b.system.now;
    if (since && b.system.now - *since >= (free ? 2000 : ms)) b.usb.held = false, b.settle(), b.usb.held = true, since.reset();
    const std::string now = b.state().headline + ": " + b.state().detail;
    if (said.empty() || said.back() != now) said.push_back(now);
    b.pass(10, 10);
  }
  b.usb.held = false;
  b.settle();
  return said;
}

void while_a_program_has_the_adapter_the_status_names_it_and_stays_as_it_is() {
  const std::string start = "Starting the radio: A few seconds.", watch = "F2 · 5760 MHz: " + tr(Txt::status_looking);
  for (const int64_t ms : {0, 300}) {
    Bench b;
    b.system.holder = "Google Chrome";
    const std::string by = "Adapter in use: Google Chrome is using the adapter. Once you close it, the radio starts by itself.";
    SAME(held_for_40_s(b, ms), (std::vector<std::string>{start, by, start, watch}));
    CHECK(b.engine.count("open") >= 8 && b.engine.count("open") <= 11);  // every 5 s, however long
    SAME(b.engine.said("link: "), 1);
    SAME(b.system.asked_who, times(1, "2:4"));
  }
  Bench b;  // nobody can say who
  const std::string who =
      "Adapter in use: Another program may have the adapter. Close it, or unplug the adapter and plug it back in.";
  SAME(held_for_40_s(b, 0), (std::vector<std::string>{start, who, start, watch}));
}

// The search goes through every program there is: not at each try, for as long as the other program runs.
void who_has_the_adapter_is_asked_at_first_when_tried_by_hand_and_once_a_minute() {
  for (const char *holder : {"PlayRX", ""}) {
    Bench b;
    b.system.holder = holder;
    b.engine.open_result = kRefused;
    b.system.bus = {at_usb3()};
    b.start();
    const auto asked = [&] { return static_cast<int>(b.system.asked_who.size()); };
    SAME(asked(), 1);
    b.pass(Link::kWhoMs - 1000);
    SAME(asked(), 1);
    b.pass(Link::kRetryMs + 1000);
    SAME(asked(), 2);
    b.act([](Actions &a) { a.status_action(); });
    SAME(asked(), 3);
    b.pass(10 * Link::kWhoMs);
    BETWEEN(asked(), 3 + 9, 3 + 10);
    CHECK(b.engine.count("open") > 120);  // (tried again every 5 s all the while)
    SAME(b.engine.said("link: "), 1);
  }
}

void the_program_changes_or_ends_and_so_do_the_words() {
  Bench b;
  b.system.holder = "PlayRX";
  b.engine.open_result = kRefused;
  b.system.bus = {at_usb3()};
  b.start();
  SAME(b.message(), tr(Txt::link_in_use_by, {"PlayRX"}));
  SAME(b.state().stats, b.message() + "\n" + kRefused);
  b.system.holder = "Google Chrome";
  b.until("the next time it is asked", Link::kWhoMs + Link::kRetryMs,
          [&] { return b.message() == tr(Txt::link_in_use_by, {"Google Chrome"}); });
  b.system.holder = "PlayRX";
  b.act([](Actions &a) { a.status_action(); });
  SAME(b.message(), tr(Txt::link_in_use_by, {"PlayRX"}));
  b.engine.open_result = "boom";  // let go of, and something else is wrong
  b.until("another trouble", 6000, [&] { return b.message() == tr(Txt::link_no_start); });
  b.pass(50);
  SAME(b.state().headline, tr(Txt::status_waiting));
  b.engine.open_result = kRefused;
  b.system.holder = "";  // (and nobody can say by whom: the name it had is not kept for that)
  b.until("in use again", 6000, [&] { return b.core->link().in_use; });
  SAME(b.message(), tr(Txt::link_in_use));
  b.unplug(at_usb3());
  SAME(b.link(), LinkState::NoAdapter);
  CHECK(!b.core->link().in_use);
}

// Two are plugged in, and another program has the first (Windows lists it as free): the other is taken.
void of_two_the_one_no_other_program_has_is_taken() {
  const auto refused = [](Bench &b, const std::string &key) {
    b.engine.in_open = [&b, key] { b.engine.open_result = b.engine.named("open").back().ends_with(key) ? kRefused : ""; };
  };
  {
    Bench b;
    refused(b, "2:4");
    b.system.bus = {at_usb3("4"), at_usb3("5")};
    b.start();
    CHECK(b.core->link().in_use);
    BETWEEN(b.until("the other one", 6000, [&] { return b.link() == LinkState::Running; }), 0, 2500 + kPoll);
    SAME(b.engine.named("open"), (std::vector<std::string>{"open 2:4", "open 2:5"}));
  }
  Bench b;  // but not where the first was chosen
  refused(b, "2:4");
  b.settings.update([](Settings &s) { s.adapter = "2:4"; });
  b.system.bus = {at_usb3("4"), at_usb3("5")};
  b.start();
  b.pass(20'000);
  CHECK(b.core->link().in_use && !b.engine.named("open").empty());
  for (const std::string &o : b.engine.named("open")) SAME(o, "open 2:4");
}

// Each is held by a program of its own (Windows lists both as free, and they are tried by turns): one status all the while, of
// the first, until that one is let go of, or pulled out, or the other is picked.
void of_two_that_are_both_in_use_the_status_stays_with_the_first() {
  const std::string first = tr(Txt::link_in_use_by, {"PlayRX"}), second = tr(Txt::link_in_use_by, {"Google Chrome"});
  for (const char *then : {"let go of", "pulled out", "picked"}) {
    Bench b;
    bool let_go = false;
    b.channel(5760, 'F');
    b.engine.in_open = [&] {
      const bool one = b.engine.named("open").back() == "open 2:4";
      b.system.holder = one ? "PlayRX" : "Google Chrome";
      b.engine.open_result = one && let_go ? "" : kRefused;
    };
    b.system.bus = {at_usb3("4"), at_usb3("5")};
    b.start();
    std::vector<std::string> said;
    for (int i = 0; i < 5 * 60 * 20; i++) {
      if (said.empty() || said.back() != b.message()) said.push_back(b.message());
      b.pass(50);
    }
    SAME(said, times(1, first));
    SAME(b.engine.said("link: "), 1);
    SAME(b.engine.said("adapter 2:"), 2);  // each once
    CHECK(b.engine.count("open 2:4") >= 28 && b.engine.count("open 2:5") >= 28);
    for (const std::string &a : b.system.asked_who) SAME(a, "2:4");
    const std::string what = then;
    if (what == "let go of") {
      let_go = true;
      b.until("the first opens", 2 * Link::kRetryMs + 500, [&] { return b.link() == LinkState::Running; });
      continue;
    }
    if (what == "pulled out") b.unplug(at_usb3("4"));
    else b.settings.update([](Settings &s) { s.adapter = "2:5"; }), b.act([](Actions &a) { a.pick_adapter(); });
    b.until("the other is told of", Link::kRetryMs + 500, [&] { return b.message() == second; });
    b.pass(60'000);
    SAME(b.message(), second);
    SAME(b.engine.said("link: "), 2);
  }
}

// The radio of the free one does not start: that is what is said, and the other is still taken as soon as it is let go of.
void of_two_the_one_that_was_in_use_is_tried_again_while_the_other_fails(bool usb2_too_slow) {
  Bench b;
  bool let_go = false;
  b.channel(5760, 'F');
  b.system.holder = "PlayRX";
  b.engine.in_open = [&] {
    const bool held = b.engine.named("open").back() == "open 2:4";
    b.engine.open_result = held ? (let_go ? "" : kRefused) : usb2_too_slow ? "" : "boom";
  };
  b.system.bus = {at_usb3("4"), at_usb3("5")};
  b.start();
  CHECK(b.core->link().in_use);
  if (usb2_too_slow) {  // (which is not tried again by itself)
    b.until("the other one", 6000, [&] { return b.link() == LinkState::Running; });
    b.engine.stopped = "usb2_too_slow";
    b.until("its end", 1000, [&] { return b.link() == LinkState::Failed; });
    b.pass(30'000);
    SAME(b.engine.named("open"), (std::vector<std::string>{"open 2:4", "open 2:5"}));
    let_go = true;
    b.act([](Actions &a) { a.status_action(); });
  } else {
    b.until("the other one's trouble", 6000, [&] { return b.message() == tr(Txt::link_no_start); });
    std::vector<std::string> said;
    for (int i = 0; i < 400; i++) {
      if (said.empty() || said.back() != b.message()) said.push_back(b.message());
      b.pass(100);
    }
    SAME(said, (std::vector<std::string>{tr(Txt::link_no_start), tr(Txt::link_no_start) + " " + kReplug}));
    SAME(b.system.asked_who.size(), size_t{1});
    const int tries = b.engine.count("open 2:5");
    BETWEEN(tries, 5, 8);
    BETWEEN(b.engine.count("open 2:4"), tries, tries + 1);  // (it goes first each time)
    let_go = true;
    b.until("the one let go of", Link::kSlowRetryMs + 500, [&] { return b.link() == LinkState::Running; });
  }
  SAME(b.link(), LinkState::Running);
  SAME(b.engine.last("open"), "open 2:4");
}

// ---------------------------------------------------------------------------------------- which one
void of_several_the_one_chosen_is_opened() {
  Bench b;
  b.settings.update([](Settings &s) { s.adapter = "2:7"; });
  b.system.bus = {at_usb3("4"), at_usb3("7")};
  b.run();
  SAME(b.engine.last("open"), "open 2:7");
  SAME(b.state().adapters.size(), size_t{2});
  SAME(b.state().adapters[1].key + "|" + b.state().adapters[1].title, "2:7|RTL8812BU, port 7");
  // another is chosen: that one, at once
  b.settings.update([](Settings &s) { s.adapter = "2:4"; });
  b.act([](Actions &a) { a.pick_adapter(); });
  SAME(b.engine.named("open"), (std::vector<std::string>{"open 2:7", "open 2:4"}));
  SAME(b.link(), LinkState::Running);
  // any: the one in use will do; and it is that one that is opened again after a fault
  b.settings.update([](Settings &s) { s.adapter = ""; });
  b.act([](Actions &a) { a.pick_adapter(); });
  SAME(b.engine.count("open"), 2);
  b.system.bus = {at_usb3("7"), at_usb3("4")};
  b.engine.stopped = "wedged";
  b.pass(500);
  SAME(b.engine.last("open"), "open 2:4");
}

void the_one_chosen_away_nothing_else_is_taken_for_it() {
  Bench b;
  b.settings.update([](Settings &s) { s.adapter = "2:7"; });
  b.system.bus = {at_usb3("7"), at_usb3("4")};
  b.run();
  b.unplug(at_usb3("7"));
  b.pass(500);
  SAME(b.link(), LinkState::NoAdapter);
  SAME(b.state().detail, tr(Txt::status_other_adapter_detail));
  b.pass(5000);
  SAME(b.engine.count("open"), 1);
  b.plug(at_usb3("7"));
  SAME(b.link(), LinkState::Running);
  SAME(b.engine.last("open"), "open 2:7");
}

// Buses may be numbered otherwise at the next start: the only adapter there is must not be refused for that.
void one_that_is_alone_is_taken_whatever_was_chosen_before() {
  Bench b;
  b.settings.update([](Settings &s) { s.adapter = "3:1.2"; });
  b.run();
  SAME(b.engine.last("open"), "open 2:4");
}

void with_none_chosen_the_other_takes_the_place_of_one_that_goes() {
  Bench b;
  b.system.bus = {at_usb3("4"), at_usb3("7")};
  b.run();
  SAME(b.engine.last("open"), "open 2:4");
  b.unplug(at_usb3("4"));
  b.pass(500);
  SAME(b.link(), LinkState::Running);
  SAME(b.engine.last("open"), "open 2:7");
}

// Asked for USB 3, the one chosen comes back on another bus: the choice goes with it, and the one beside it is not taken
// meanwhile.
void the_choice_follows_the_adapter_to_usb3_and_back() {
  Bench b;
  b.settings.update([](Settings &s) { s.adapter = "1:4"; });
  b.system.bus = {at_usb3("7")};
  asked_for_usb3(b);
  b.unplug(at_usb2());
  b.pass(3000);
  SAME(b.link(), LinkState::Switching);
  b.plug(at_usb3());
  SAME(b.engine.named("open"), times(1, "open 2:4"));
  SAME(b.settings.get().adapter, "1:4|2:4");
  b.pass(300);
  SAME(b.state().adapters[1].key, "1:4|2:4");
  // plugged in again it is at USB 2, by its first key: it is that one still
  b.unplug(at_usb3());
  b.pass(500);
  SAME(b.link(), LinkState::NoAdapter);
  b.engine.switch_results = {"requested"};
  b.plug(at_usb2());
  SAME(b.link(), LinkState::Switching);
  SAME(b.engine.last("switch"), "switch 1:4");
  b.unplug(at_usb2());
  b.plug(at_usb3());
  SAME(b.engine.count("open"), 2);
  SAME(b.engine.last("open"), "open 2:4");
}

// At the next start it may be at USB 2 again, or still at USB 3 (the computer slept, the chip kept its power): with
// another one plugged in, it is found at either.
void the_one_chosen_is_found_at_usb2_and_at_usb3_at_the_next_start() {
  for (const bool usb3 : {false, true}) {
    Bench b;
    b.settings.update([](Settings &s) { s.adapter = "1:4|2:4"; });
    b.channel(5760, 'F');
    b.system.bus = {at_usb3("7"), usb3 ? at_usb3() : at_usb2()};
    b.engine.switch_results = {usb3 ? "not_needed" : "requested"};
    b.start();
    if (!usb3) {
      SAME(b.link(), LinkState::Switching);
      b.unplug(at_usb2());
      b.plug(at_usb3());
    }
    SAME(b.link(), LinkState::Running);
    SAME(b.engine.named("open"), times(1, "open 2:4"));
    SAME(b.settings.get().adapter, "1:4|2:4");
    b.pass(300);
    SAME(b.state().adapters.back().key, "1:4|2:4");  // (the picker shows it as the one chosen)
  }
}

// Chosen in the picker while at USB 3, when its USB 2 place is known from the switch: the choice names both at once.
void one_chosen_at_usb3_is_also_known_by_its_usb2_place() {
  Bench b;
  asked_for_usb3(b);
  b.unplug(at_usb2());
  b.plug(at_usb3());
  SAME(b.link(), LinkState::Running);
  SAME(b.settings.get().adapter, "");
  b.plug(at_usb3("7"));
  b.settings.update([](Settings &s) { s.adapter = "2:4"; });
  b.act([](Actions &a) { a.pick_adapter(); });
  SAME(b.settings.get().adapter, "1:4|2:4");
  SAME(b.engine.count("open"), 1);  // (it is the one in use, and goes on)
}

// ---------------------------------------------------------------------------------------- two, and a switch
// The second one is picked while it still sits at USB 2, and takes longer than the 14 s to come back.
void picked_at_usb2_and_back_late_it_is_opened_and_stays_the_one_chosen() {
  Bench b;
  b.system.bus = {at_usb3("4"), at_usb2("7")};
  b.run();
  b.engine.switch_results = {"requested"};
  b.settings.update([](Settings &s) { s.adapter = "1:7"; });
  b.act([](Actions &a) { a.pick_adapter(); });
  SAME(b.link(), LinkState::Switching);
  b.unplug(at_usb2("7"));
  b.pass(15'000);
  SAME(b.link(), LinkState::Failed);
  SAME(b.engine.count("open"), 1);  // (the other one is not taken for it)
  b.plug(at_usb3("7"));
  SAME(b.link(), LinkState::Running);
  SAME(b.engine.last("open"), "open 2:7");
  SAME(b.settings.get().adapter, "1:7|2:7");
}

void the_one_switching_never_back_another_that_is_there_is_opened() {
  Bench b;
  b.channel(5760, 'F');
  b.system.bus = {at_usb2("4"), at_usb3("7")};
  b.engine.switch_results = {"requested"};
  b.start();
  SAME(b.link(), LinkState::Switching);
  b.unplug(at_usb2("4"));
  b.pass(Link::kSwitchWaitMs - 500);
  SAME(b.link(), LinkState::Switching);
  SAME(b.engine.count("open"), 0);
  BETWEEN(b.until("the other opened", 2000, [&] { return b.link() == LinkState::Running; }), 0, 500 + Link::kSwitchLookMs);
  SAME(b.engine.named("open"), times(1, "open 2:7"));
}

void pick(Bench &b, const std::string &key) {
  b.settings.update([&](Settings &s) { s.adapter = key; });
  b.act([](Actions &a) { a.pick_adapter(); });
}
// It is asked for USB 3, leaves, and is back there a second later.
void plugged_in_and_switches(Bench &b, const std::string &port, const std::string &usb3_port) {
  b.engine.switch_results = {"requested"};
  b.plug(at_usb2(port));
  SAME(b.engine.last("switch"), "switch 1:" + port);
  b.unplug(at_usb2(port));
  b.pass(1000);
  b.plug(at_usb3(usb3_port));
  b.pass(100);
}

// Two at USB 2 (1:4 and 1:7) switch one after the other, the second one chosen while the first was away. Then the
// second is waited for, and neither is back yet.
void both_away_and_the_second_chosen(Bench &b, const std::string &one = "4", const std::string &two = "7") {
  b.channel(5760, 'F');
  b.system.bus = {at_usb2(one), at_usb2(two)};
  b.engine.switch_results = {"requested", "requested"};
  b.start();
  SAME(b.engine.last("switch"), "switch 1:" + one);
  b.unplug(at_usb2(one));
  b.pass(500);
  pick(b, "1:" + two);
  SAME(b.engine.last("switch"), "switch 1:" + two);
  b.unplug(at_usb2(two));
  b.pass(500);
  SAME(b.link(), LinkState::Switching);
}

// The first to come back is not taken for the one chosen: by the port's number where a hub gives the same at USB 3,
// whichever comes first, and else by the order they left in.
void of_two_away_for_usb3_the_one_chosen_is_opened(const std::string &first, const std::string &second, bool swapped) {
  Bench b;
  both_away_and_the_second_chosen(b);
  b.plug(at_usb3(swapped ? second : first));
  b.pass(1500);
  if (!swapped) {
    SAME(b.link(), LinkState::Switching);
    SAME(b.engine.count("open"), 0);
    b.plug(at_usb3(second));
  }
  SAME(b.link(), LinkState::Running);
  if (swapped) b.plug(at_usb3(first));
  b.pass(20'000);
  SAME(b.engine.named("open"), times(1, "open 2:" + second));
  SAME(b.settings.get().adapter, "1:7|2:" + second);
  // The first is known by both its places, too, once it was told by more than the order
  b.settings.update([&](Settings &s) { s.adapter = "2:" + first; });
  b.act([](Actions &a) { a.pick_adapter(); });
  SAME(b.engine.last("open"), "open 2:" + first);
  SAME(b.settings.get().adapter, (first == "4" ? "1:4|2:" : "2:") + first);
}

// The same behind a hub, whose own port on the computer has another number at USB 3.
void of_two_behind_a_hub_the_one_chosen_is_opened(bool swapped) {
  Bench b;
  both_away_and_the_second_chosen(b, "9.2.3", "9.2.4");
  b.plug(at_usb3(swapped ? "4.2.4" : "4.2.3"));
  b.pass(1500);
  b.plug(at_usb3(swapped ? "4.2.3" : "4.2.4"));
  b.pass(20'000);
  SAME(b.engine.named("open"), times(1, "open 2:4.2.4"));
  SAME(b.settings.get().adapter, "1:9.2.4|2:4.2.4");
}

// With none chosen, two switch at once if the first is seen to leave before its call is back. Then the first one that is back
// is opened, whichever it is. That was a guess: which of them it is is known only once one has switched alone.
void of_two_away_for_usb3_the_first_one_back_is_opened_where_none_was_chosen() {
  Bench b;
  b.channel(5760, 'F');
  b.system.bus = {at_usb2("4"), at_usb2("7")};
  b.engine.switch_results = {"requested", "requested"};
  b.usb.held = true;
  b.start();
  const auto call = into_call(b);
  b.unplug(at_usb2("4"));
  out_of_call(b, call);
  SAME(b.engine.last("switch"), "switch 1:7");
  b.unplug(at_usb2("7"));
  b.pass(3000);
  SAME(b.link(), LinkState::Switching);
  b.plug(at_usb3("17"));
  b.pass(100);
  SAME(b.engine.named("open"), times(1, "open 2:17"));
  SAME(b.link(), LinkState::Running);
  b.plug(at_usb3("18"));
  b.pass(20'000);
  SAME(b.engine.count("open"), 1);
}

// Neither port has the number it has at USB 2, and the second is back first: each is taken for the other. Then the second
// switches alone, while the first is there: from then on it is known by both its places.
void after_a_guess_one_that_switches_alone_is_known_again() {
  Bench b;
  both_away_and_the_second_chosen(b);
  b.plug(at_usb3("17"));
  b.pass(300);
  b.plug(at_usb3("18"));
  b.pass(5000);
  SAME(b.settings.get().adapter, "1:7|2:18");  // (that is the first, in truth)
  b.unplug(at_usb3("18"));
  b.unplug(at_usb3("17"));
  b.pass(60'000);
  plugged_in_and_switches(b, "7", "17");
  SAME(b.link(), LinkState::Running);
  SAME(b.settings.get().adapter, "1:7|2:17");
  b.plug(at_usb3("18"));
  pick(b, "2:18");
  pick(b, "2:17");
  SAME(b.settings.get().adapter, "1:7|2:17");
  b.unplug(at_usb3("17"));
  b.pass(3000);
  plugged_in_and_switches(b, "7", "17");
  SAME(b.link(), LinkState::Running);
  SAME(b.engine.last("open"), "open 2:17");
}

// The first is back only after the 14 s, when the second is due, and is taken for that one. That is a guess like any other.
void one_that_is_back_late_and_is_taken_for_another_holds_nothing_up_later() {
  Bench b;
  both_away_and_the_second_chosen(b);
  b.pass(Link::kSwitchWaitMs - 700);
  b.plug(at_usb3("18"));
  b.pass(500);
  SAME(b.engine.named("open"), times(1, "open 2:18"));
  b.plug(at_usb3("17"));
  b.pass(5000);
  b.unplug(at_usb3("17"));
  b.unplug(at_usb3("18"));
  b.pass(1000);
  plugged_in_and_switches(b, "7", "17");
  SAME(b.link(), LinkState::Running);
  SAME(b.settings.get().adapter, "1:7|2:17");
}

// The one chosen never comes back. Then the other is picked, and is not held up by the first's having been away.
void after_one_that_never_came_back_the_next_one_picked_runs_as_soon_as_it_is_back() {
  Bench b;
  b.channel(5760, 'F');
  b.settings.update([](Settings &s) { s.adapter = "1:4"; });
  b.system.bus = {at_usb2("4"), at_usb2("7")};
  b.engine.switch_results = {"requested", "requested"};
  b.start();
  b.unplug(at_usb2("4"));
  b.pass(Link::kSwitchWaitMs + 500);
  SAME(b.link(), LinkState::Failed);
  pick(b, "1:7");
  SAME(b.engine.last("switch"), "switch 1:7");
  b.unplug(at_usb2("7"));
  b.pass(1000);
  b.plug(at_usb3("17"));
  b.pass(100);
  SAME(b.link(), LinkState::Running);
  SAME(b.settings.get().adapter, "1:7|2:17");
}

// The first is at USB 3 since before the app started, or before the second was plugged in, and drops off for a moment. The
// second is asked for USB 3, and the first is back meanwhile: it is opened again, and not taken for the second. So neither has
// to wait, or is taken for the other, when it is plugged in again later.
void one_that_drops_off_and_is_back_is_not_taken_for_one_asked_meanwhile(bool there_first, bool picked) {
  Bench b;
  b.system.bus = {at_usb3("16")};
  if (there_first) b.system.bus.push_back(at_usb2("6"));
  b.run();
  if (!there_first) b.plug(at_usb2("6"));
  b.pass(20'000);
  SAME(b.engine.named("open"), times(1, "open 2:16"));
  b.engine.switch_results = {"requested"};
  b.unplug(at_usb3("16"));
  b.until("the second is asked", 1000, [&] { return b.engine.last("switch") == "switch 1:6"; });
  b.unplug(at_usb2("6"));
  b.pass(200);
  b.plug(at_usb3("16"));
  b.pass(100);
  SAME(b.link(), LinkState::Running);
  SAME(b.engine.last("open"), "open 2:16");
  b.plug(at_usb3("14"));
  b.pass(20'000);
  b.unplug(at_usb3("14"));
  b.unplug(at_usb3("16"));
  b.pass(1000);
  SAME(b.link(), LinkState::NoAdapter);
  if (picked) pick(b, "1:4");
  for (int i = 0; i < 2; i++) {
    plugged_in_and_switches(b, "4", "16");
    SAME(b.link(), LinkState::Running);
    SAME(b.engine.last("open"), "open 2:16");
    SAME(b.settings.get().adapter, picked ? "1:4|2:16" : "");
    b.unplug(at_usb3("16"));
    b.pass(1000);
  }
  if (picked) return;
  plugged_in_and_switches(b, "6", "14");
  b.plug(at_usb3("16"));
  b.pass(300);
  std::vector<std::string> keys;
  for (const AdapterChoice &c : b.state().adapters) keys.push_back(c.key);
  SAME(keys, (std::vector<std::string>{"2:14", "2:16"}));
  pick(b, "2:14");
  SAME(b.settings.get().adapter, "1:6|2:14");
}

// The first drops off, the second is plugged in just then, and the first is back while that one switches. Nothing tells the
// two apart, and the first is taken for the second. That holds the first up once, when it is chosen, and for no longer than an
// adapter is waited for: not each time that it is plugged in.
void a_place_that_was_learned_wrong_is_put_right_by_the_next_switch() {
  Bench b;
  b.system.bus = {at_usb3("16")};
  b.run();
  b.pass(20'000);
  b.unplug(at_usb3("16"));
  b.pass(300);
  plugged_in_and_switches(b, "6", "16");
  SAME(b.link(), LinkState::Running);
  b.unplug(at_usb3("16"));
  b.pass(1000);
  pick(b, "1:4");
  plugged_in_and_switches(b, "4", "16");
  SAME(b.link(), LinkState::Switching);
  BETWEEN(b.until("it is opened", Link::kSwitchWaitMs, [&] { return b.link() == LinkState::Running; }), 0,
          Link::kSwitchWaitMs);
  SAME(b.settings.get().adapter, "1:4|2:16");
  b.unplug(at_usb3("16"));
  b.pass(1000);
  plugged_in_and_switches(b, "4", "16");
  SAME(b.link(), LinkState::Running);
}

// A loose plug: the adapter is off and on again before the call that asked it for USB 3 is back. It is asked again, and is not
// waited for a second time once it is back.
void off_and_on_again_during_the_switch_call_it_runs_as_soon_as_it_is_back(const std::string &choice) {
  Bench b;
  b.settings.update([&](Settings &s) { s.adapter = choice; });
  b.channel(5760, 'F');
  b.system.bus = {at_usb2("4")};
  b.engine.switch_results = {"requested", "requested"};
  b.usb.held = true;
  b.start();
  const auto call = into_call(b);
  b.unplug(at_usb2("4"));
  b.pass(100);
  b.plug(at_usb2("4"));
  out_of_call(b, call);
  SAME(b.engine.named("switch"), times(2, "switch 1:4"));
  b.unplug(at_usb2("4"));
  b.pass(1000);
  b.plug(at_usb3("4"));
  b.pass(100);
  SAME(b.link(), LinkState::Running);
}

// One alone comes back, from another port than either left: the first, by the order. The second never does, and then it is
// taken after all.
void of_two_away_for_usb3_the_only_one_back_is_opened_in_the_end() {
  Bench b;
  both_away_and_the_second_chosen(b);
  b.plug(at_usb3("17"));
  b.pass(3000);
  SAME(b.link(), LinkState::Switching);
  BETWEEN(b.until("it is opened", Link::kSwitchWaitMs, [&] { return b.link() == LinkState::Running; }), 5000,
          Link::kSwitchWaitMs - 3500 + Link::kSwitchLookMs);
  SAME(b.engine.last("open"), "open 2:17");
  // ... and where it is plugged in again: it cannot be told whether it is the one chosen
  b.unplug(at_usb3("17"));
  b.pass(500);
  SAME(b.link(), LinkState::NoAdapter);
  b.engine.switch_results = {"not_needed"};
  b.system.bus = {at_usb3("9")};
  b.plug(at_usb2("4"));
  SAME(b.link(), LinkState::Running);
}

// The only one is put into another port while it was to come back at USB 3: from there it switches as from any port. Its first
// place is not waited for beside that, whatever the numbers of the ports are.
void put_into_another_port_while_it_switches_it_runs_as_soon_as_it_is_back(const std::string &usb3_port, int64_t after) {
  Bench b;
  b.channel(5760, 'F');
  b.engine.switch_results = {"requested", "requested"};
  b.system.bus = {at_usb2("4")};
  b.start();
  b.unplug(at_usb2("4"));
  b.pass(after);
  b.plug(at_usb2("5"));
  b.until("it is asked", Link::kSwitchWaitMs, [&] { return b.engine.last("switch") == "switch 1:5"; });
  b.unplug(at_usb2("5"));
  b.pass(1500);
  b.plug(at_usb3(usb3_port));
  b.pass(100);
  SAME(b.link(), LinkState::Running);
  SAME(b.engine.last("open"), "open 2:" + usb3_port);
}

// Two behind a hub. The first is pulled out while it switches, and the second picked. That one drops off once, and is back: it
// is not taken for the first, whose place would else be tied to its own for good.
void one_that_drops_off_and_is_back_is_not_taken_for_one_that_is_still_away() {
  Bench b;
  both_away_and_the_second_chosen(b);
  b.pass(1000);
  b.plug(at_usb3("7"));
  b.pass(4000);
  SAME(b.link(), LinkState::Running);
  b.unplug(at_usb3("7"));
  b.pass(300);
  b.plug(at_usb3("7"));
  b.pass(60'000);
  SAME(b.link(), LinkState::Running);
  b.system.bus = {at_usb2("4"), at_usb3("7")};  // (listed first, as its bus is)
  b.bus_changed();
  b.pass(1000);
  std::vector<std::string> keys;
  for (const AdapterChoice &c : b.state().adapters) keys.push_back(c.key);
  SAME(keys, (std::vector<std::string>{"1:4", "1:7|2:7"}));
  b.engine.stopped = "wedged";
  b.pass(3000);
  SAME(b.engine.last("open"), "open 2:7");
  CHECK(b.engine.count("open 1:4") == 0);
}

// Neither port has the number it has at USB 2, and the second is back first: each is taken for the other. That is no knowledge
// of their places to go by later, when one of them switches alone.
void a_guess_at_the_places_holds_nothing_up_later() {
  Bench b;
  both_away_and_the_second_chosen(b);
  b.plug(at_usb3("17"));
  b.pass(300);
  b.plug(at_usb3("18"));
  b.pass(5000);
  SAME(b.engine.last("open"), "open 2:18");  // (the first, in truth)
  b.settings.update([](Settings &s) { s.adapter = ""; });
  b.act([](Actions &a) { a.pick_adapter(); });
  b.unplug(at_usb3("17"));
  b.unplug(at_usb3("18"));
  b.pass(60'000);
  b.engine.switch_results = {"requested"};
  b.plug(at_usb2("4"));
  SAME(b.engine.last("switch"), "switch 1:4");
  b.unplug(at_usb2("4"));
  b.pass(1500);
  const int opened = b.engine.count("open");
  b.plug(at_usb3("18"));
  b.pass(1000);
  SAME(b.link(), LinkState::Running);
  SAME(b.engine.count("open"), opened + 1);
}

// The first is back at another port's number while the second, which was picked, has yet to leave: so nothing is unsure, and
// with the one chosen away no other is taken. Nor after a new pick, where something was.
void the_one_chosen_is_known_though_two_switched(bool sure) {
  Bench b;
  b.channel(5760, 'F');
  b.system.bus = {at_usb2("4"), at_usb2("7")};
  b.engine.switch_results = {"requested", "requested"};
  b.start();
  b.unplug(at_usb2("4"));
  b.pass(500);
  b.settings.update([](Settings &s) { s.adapter = "1:7"; });
  b.act([](Actions &a) { a.pick_adapter(); });
  if (!sure) b.unplug(at_usb2("7"));
  b.plug(at_usb3("18"));
  b.pass(300);
  if (sure) b.unplug(at_usb2("7"));
  b.pass(1500);
  b.plug(at_usb3("17"));
  b.pass(20'000);
  SAME(b.engine.named("open"), times(1, "open 2:17"));
  SAME(b.settings.get().adapter, "1:7|2:17");
  if (!sure) {
    b.settings.update([](Settings &s) { s.adapter = "2:17"; });
    b.act([](Actions &a) { a.pick_adapter(); });
  }
  b.unplug(at_usb3("17"));
  b.pass(20'000);
  SAME(b.link(), LinkState::NoAdapter);
  SAME(b.message(), tr(Txt::status_other_adapter_detail));
  b.plug(at_usb3("17"));
  b.pass(1000);
  SAME(b.link(), LinkState::Running);
  SAME(b.engine.last("open"), "open 2:17");
}

// One plugged in during the wait comes up at USB 2 in a port of its own: it is not the one coming back.
void one_plugged_in_during_the_switch_is_not_taken_for_the_one_coming_back(bool chosen) {
  Bench b;
  b.channel(5760, 'F');
  if (chosen) b.settings.update([](Settings &s) { s.adapter = "1:4"; });
  b.system.bus = {at_usb2("4")};
  b.engine.switch_results = {"requested"};
  b.start();
  b.unplug(at_usb2("4"));
  b.pass(1200);
  b.plug(with(at_usb2("7"), Access::WrongDriver, "rtwlanu"));
  b.pass(300);
  SAME(b.link(), LinkState::Switching);
  b.plug(at_usb3("4"));
  SAME(b.link(), LinkState::Running);
  SAME(b.engine.named("open"), times(1, "open 2:4"));
  SAME(b.settings.get().adapter, chosen ? "1:4|2:4" : "");
  b.pass(10'000);
  CHECK(b.state().setup == SetupNeeded::None);
}

// The bus may tell of its leaving before the call that asked it for USB 3 is back: it is waited for all the same.
void the_adapter_seen_to_leave_before_the_switch_call_returns_is_waited_for(const std::string &choice) {
  Bench b;
  b.channel(5760, 'F');
  b.settings.update([&](Settings &s) { s.adapter = choice; });
  b.system.bus = {at_usb2("4")};
  if (!choice.empty()) b.system.bus.push_back(at_usb3("7"));
  b.engine.switch_results = {"requested"};
  b.usb.held = true;
  b.start();
  SAME(b.link(), LinkState::Opening);
  const auto call = into_call(b);
  b.unplug(at_usb2("4"));
  SAME(b.link(), LinkState::NoAdapter);
  out_of_call(b, call);
  b.pass(500);
  SAME(b.link(), LinkState::Switching);
  b.plug(at_usb3("4"));
  SAME(b.link(), LinkState::Running);
  SAME(b.engine.order({"switch", "open"}), "switch switch open");
  SAME(b.engine.last("open"), "open 2:4");
  SAME(b.settings.get().adapter, choice.empty() ? "" : "1:4|2:4");
}

// ... but not one that has been given up for another reason meanwhile.
void a_switch_call_that_returns_after_the_adapter_was_given_back_changes_nothing() {
  Bench b;
  b.channel(5760, 'F');
  b.system.bus = {at_usb2("4")};
  b.engine.switch_results = {"requested"};
  b.usb.held = true;
  b.start();
  const auto call = into_call(b);
  b.act([](Actions &a) { a.give_adapter_back(); });
  out_of_call(b, call);
  b.pass(500);
  SAME(b.engine.count("switch"), 1);
  SAME(b.link(), LinkState::NoAdapter);
  SAME(b.message(), tr(Txt::give_back_done));
  b.pass(20'000);
  SAME(b.link(), LinkState::NoAdapter);
}

// With none chosen, one that cannot be opened and was there first does not stand in the way of one that can.
void one_that_cannot_be_opened_does_not_keep_out_one_that_can() {
  Bench b;
  b.channel(5760, 'F');
  b.system.bus = {with(at_usb2("7"), Access::WrongDriver, "rtwlanu")};
  b.start();
  b.pass(Link::kSettleMs + 1000);
  SAME(b.link(), LinkState::Setup);
  b.plug(at_usb3("4"));
  SAME(b.link(), LinkState::Running);
  SAME(b.engine.named("open"), times(1, "open 2:4"));
}

void another_chosen_while_one_is_switching_is_opened() {
  Bench b;
  b.settings.update([](Settings &s) { s.adapter = "1:4"; });
  b.system.bus = {at_usb3("7")};
  asked_for_usb3(b);
  b.unplug(at_usb2());
  b.settings.update([](Settings &s) { s.adapter = "2:7"; });
  b.act([](Actions &a) { a.pick_adapter(); });
  SAME(b.link(), LinkState::Running);
  SAME(b.engine.last("open"), "open 2:7");
  b.plug(at_usb3());  // the first is back, and stays where it is
  b.pass(3000);
  SAME(b.engine.count("open"), 1);
}
}  // namespace

int main() {
  a_failed_open_is_tried_again_after_2_5_then_5_seconds_and_tunes_once_it_works();
  unplugged_while_it_waits_there_is_no_retry();
  a_dead_radio_is_closed_reopened_and_tuned_again();
  a_radio_closed_under_the_app_is_reopened_at_once_not_after_a_stall();
  a_wedged_radio_is_reopened_at_once_and_the_picture_held();
  a_wedge_says_so_and_one_that_keeps_happening_says_what_to_try();
  a_lost_adapter_still_plugged_in_is_reopened_at_once_and_the_picture_held();
  a_lost_adapter_no_longer_on_the_bus_is_no_adapter_and_is_opened_once_it_is_back();
  a_failed_reopen_lets_the_picture_go([](FakeEngine &e) { e.stopped = "wedged"; });
  a_failed_reopen_lets_the_picture_go([](FakeEngine &e) { e.rx_state = "lost"; });
  unplugged_while_reopening_the_picture_goes_and_the_open_stands_down();
  an_adapter_that_keeps_dropping_out_is_not_reopened_at_once_for_ever();
  plugged_in_again_an_adapter_that_dropped_out_has_a_clean_slate();
  a_receiver_in_error_for_a_moment_is_left_alone();
  a_receiver_stuck_in_error_with_no_samples_is_ended_by_the_stall_rule();
  a_receiver_still_closed_at_the_first_poll_after_the_open_is_not_torn_down();
  a_radio_that_opens_but_never_streams_is_retried_less_often_and_says_what_to_do();
  a_stalled_bank_counter_is_reopened_after_four_seconds();
  banks_frozen_for_three_seconds_and_a_computer_that_slept_are_no_stall();
  the_switch_to_usb3_waits_for_the_adapter_to_come_back_and_opens_it();
  an_adapter_that_never_comes_back_fails_after_14_seconds_and_can_be_tried_again();
  an_adapter_that_is_back_late_is_opened_all_the_same();
  back_before_its_driver_it_is_opened_when_that_is_there();
  back_without_the_right_to_open_it_and_gone_again_is_not_switching_for_ever();
  the_old_device_going_late_changes_nothing();
  another_adapter_coming_and_going_changes_nothing_and_its_own_going_still_does();
  each_time_it_is_plugged_in_it_is_asked_for_usb3();
  on_usb2_the_radio_watches_and_the_signal_tab_says_what_that_leaves_out();
  a_port_that_only_bounces_it_is_asked_twice_and_then_taken_as_it_is();
  on_usb2_the_first_run_scans_as_on_usb3();
  a_usb2_link_too_slow_for_video_says_so_and_is_left_until_asked_or_plugged_in_again();
  an_hdzero_channel_on_usb2_says_it_needs_usb3();
  usb2_then_a_good_cable_switches_and_watches(true);
  usb2_then_a_good_cable_switches_and_watches(false);
  unplugged_while_running_it_is_closed_and_plugged_in_it_is_opened_and_tuned();
  while_samples_come_an_adapter_missing_from_the_list_is_not_believed_gone();
  unplugged_during_the_opening_it_stands_down_when_the_open_returns();
  opens_given_up_before_their_turn_never_reach_the_adapter();
  given_up_from_another_thread_an_open_goes_no_further();
  an_adapter_that_keeps_dropping_off_is_told_of_steadily_and_opened_at_once_until_it_gets_through();
  unplugged_after_it_kept_dropping_off_it_is_no_adapter_within_seconds();
  away_for_up_to_six_seconds_at_a_time_it_has_one_status();
  refused_twice_after_it_dropped_off_it_is_in_use();
  back_from_a_drop_with_nobody_told_it_is_opened_all_the_same();
  plugged_in_elsewhere_or_another_chosen_its_drops_are_forgotten();
  an_open_that_fails_just_before_the_bus_tells_of_the_drop();
  a_radio_that_fails_after_the_drops_says_why();
  dropping_off_soon_after_the_open_counts_as_well();
  a_drop_that_does_not_end_in_a_picture_lets_the_last_one_go();
  refused_after_such_a_drop_it_is_not_in_use_whatever_had_failed_before();
  a_link_that_freezes_after_the_drops_is_not_dropping_off();
  another_that_is_not_set_up_does_not_take_its_place_for_a_moment();
  a_usb_check_of_an_adapter_that_keeps_dropping_off();
  unplugged_and_in_again_while_it_runs_well_is_no_drop();
  back_at_usb2_after_each_drop_the_switches_are_not_counted();
  back_at_usb2_after_drops_that_the_bus_tells_of_late();
  the_status_holds_while_its_driver_is_not_back_yet();
  an_open_that_drags_on_after_the_drops_says_so();
  given_back_after_the_drops_it_is_left_alone();
  an_open_that_drags_on_says_so_after_25_seconds();
  the_bus_is_left_alone_while_the_adapter_is_in_use();
  an_adapter_with_another_driver_is_set_up_and_then_opened();
  a_set_up_that_changes_nothing_is_offered_again();
  a_set_up_that_needs_a_restart_says_so();
  set_up_by_other_means_it_is_opened_without_being_asked();
  given_back_it_is_let_go_of_first_and_not_opened_again();
  not_given_back_after_all_it_is_opened_again();
  it_can_be_given_back_with_none_plugged_in();
  plugged_in_while_it_is_given_back();
  another_programs_driver_that_is_left_is_told_of();
  an_adapter_another_program_has_is_said_to_be_in_use_and_tried_again();
  while_a_program_has_the_adapter_the_status_names_it_and_stays_as_it_is();
  who_has_the_adapter_is_asked_at_first_when_tried_by_hand_and_once_a_minute();
  the_program_changes_or_ends_and_so_do_the_words();
  of_two_the_one_no_other_program_has_is_taken();
  of_two_that_are_both_in_use_the_status_stays_with_the_first();
  of_two_the_one_that_was_in_use_is_tried_again_while_the_other_fails(false);
  of_two_the_one_that_was_in_use_is_tried_again_while_the_other_fails(true);
  of_several_the_one_chosen_is_opened();
  the_one_chosen_away_nothing_else_is_taken_for_it();
  one_that_is_alone_is_taken_whatever_was_chosen_before();
  with_none_chosen_the_other_takes_the_place_of_one_that_goes();
  the_choice_follows_the_adapter_to_usb3_and_back();
  another_chosen_while_one_is_switching_is_opened();
  the_one_chosen_is_found_at_usb2_and_at_usb3_at_the_next_start();
  one_chosen_at_usb3_is_also_known_by_its_usb2_place();
  picked_at_usb2_and_back_late_it_is_opened_and_stays_the_one_chosen();
  the_one_switching_never_back_another_that_is_there_is_opened();
  of_two_away_for_usb3_the_one_chosen_is_opened("4", "7", false);
  of_two_away_for_usb3_the_one_chosen_is_opened("4", "7", true);
  of_two_away_for_usb3_the_one_chosen_is_opened("18", "17", false);
  of_two_away_for_usb3_the_only_one_back_is_opened_in_the_end();
  of_two_behind_a_hub_the_one_chosen_is_opened(false);
  of_two_behind_a_hub_the_one_chosen_is_opened(true);
  of_two_away_for_usb3_the_first_one_back_is_opened_where_none_was_chosen();
  after_a_guess_one_that_switches_alone_is_known_again();
  one_that_is_back_late_and_is_taken_for_another_holds_nothing_up_later();
  after_one_that_never_came_back_the_next_one_picked_runs_as_soon_as_it_is_back();
  for (const bool there_first : {true, false})
    for (const bool picked : {false, true})
      one_that_drops_off_and_is_back_is_not_taken_for_one_asked_meanwhile(there_first, picked);
  a_place_that_was_learned_wrong_is_put_right_by_the_next_switch();
  off_and_on_again_during_the_switch_call_it_runs_as_soon_as_it_is_back("");
  off_and_on_again_during_the_switch_call_it_runs_as_soon_as_it_is_back("1:4");
  for (const int64_t after : {3000, 9000})
    for (const char *port : {"17", "5"}) put_into_another_port_while_it_switches_it_runs_as_soon_as_it_is_back(port, after);
  one_that_drops_off_and_is_back_is_not_taken_for_one_that_is_still_away();
  a_guess_at_the_places_holds_nothing_up_later();
  the_one_chosen_is_known_though_two_switched(true);
  the_one_chosen_is_known_though_two_switched(false);
  one_plugged_in_during_the_switch_is_not_taken_for_the_one_coming_back(false);
  one_plugged_in_during_the_switch_is_not_taken_for_the_one_coming_back(true);
  the_adapter_seen_to_leave_before_the_switch_call_returns_is_waited_for("");
  the_adapter_seen_to_leave_before_the_switch_call_returns_is_waited_for("1:4");
  a_switch_call_that_returns_after_the_adapter_was_given_back_changes_nothing();
  one_that_cannot_be_opened_does_not_keep_out_one_that_can();
  return done("link_tests");
}
