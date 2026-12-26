// What is said while the USB link goes on losing blocks at 40 MS/s, or restarting (app/usb_loss.h): when it comes, when it
// goes, and where.
#include "app/usb_loss.h"

#include <random>

#include "app/text.h"
#include "fake_engine.h"
#include "fallback_policy.h"
#include "log.h"

using namespace kp::desk;

namespace {
const std::string kSays = "\n" + tr(Txt::status_usb_loses);
bool says(Bench &b) {
  const AppState &s = b.state();
  const bool in_words = s.detail.ends_with(kSays), in_info = s.info && s.info->usb_loses;
  SAME(in_words, in_info);
  if (in_words) CHECK(s.tone == Tone::Live && !s.say_over_picture());  // (never over a live picture)
  return in_info;
}
// So many lost in each of these seconds; when it was first said, and when it was first not said, s (none: never).
struct Seen {
  std::optional<int> came, went;
  int times = 0;
};
Seen lose(Bench &b, const std::function<int(int)> &a_second, int seconds) {
  Seen seen;
  bool was = says(b);
  for (int s = 0; s < seconds; s++) {
    for (int k = 0, n = a_second(s); k < 4; k++) {
      b.engine.stream_dropped += n / 4 + (k < n % 4);
      b.pass(250, 250);
    }
    const bool is = says(b);
    if (is && !was && seen.times++ == 0) seen.came = s;
    if (!is && was && !seen.went) seen.went = s;
    was = is;
  }
  return seen;
}
void begin(Bench &b, RateChoice rate, bool hdzero = false) {
  b.channel(hdzero ? 5769 : 5760, hdzero ? 'R' : 'F', hdzero);
  b.settings.update([&](Settings &s) { s.sample_rate = rate; });
  b.engine.locked = true;
  b.run();
}

void what_a_pc_loses_every_second_is_not_told_of() {
  Bench b;
  begin(b, RateChoice::R40);
  std::mt19937 rng(3);
  std::poisson_distribution<int> three(3);  // (MEASURED on a PC with a heavy job going on: 2 to 3)
  CHECK(!lose(b, [&](int) { return three(rng); }, 3600).came);
  // nor one long pause a minute
  CHECK(!lose(b, [](int s) { return s % 60 == 7 ? 1900 : 0; }, 600).came);
}

void a_loss_that_is_kept_up_is_told_of_until_it_has_been_over_for_30_s() {
  for (const bool hdzero : {false, true}) {
    Bench b;
    begin(b, hdzero ? RateChoice::Auto : RateChoice::R40, hdzero);
    const Seen s = lose(b, [](int t) { return t < 60 ? 60 : 1; }, 120);
    CHECK(s.came && *s.came >= 13 && *s.came <= 16);
    CHECK(s.went && *s.went >= 88 && *s.went <= 92);
  }
}

void near_the_limit_it_does_not_flicker() {
  for (const int mean : {20, 22, 24}) {
    Bench b;
    begin(b, RateChoice::R40);
    std::mt19937 rng(static_cast<unsigned>(mean));
    std::poisson_distribution<int> n(mean);
    const Seen s = lose(b, [&](int) { return n(rng); }, 3600);
    std::printf("  %d a second for an hour: comes %d times\n", mean, s.times);
    CHECK(s.times <= 6);
  }
}

void on_auto_the_radio_goes_to_20_and_the_rates_row_says_so() {
  Bench b;
  begin(b, RateChoice::Auto);
  CHECK(!lose(b, [](int) { return 60; }, 16).came);
  b.engine.msps = 20;
  CHECK(!lose(b, [](int) { return 60; }, 30).came);
  CHECK(b.state().info->fell_back);
}

void another_channel_and_an_adapter_opened_anew_begin_again() {
  Bench b;
  begin(b, RateChoice::R40);
  CHECK(lose(b, [](int) { return 60; }, 20).came);
  b.channel(5800, 'F');
  b.act([](Actions &a) { a.tune(); });
  CHECK(!says(b));
  CHECK(lose(b, [](int) { return 60; }, 20).came);
  b.engine.stream_dropped = 0;  // its count begins anew
  b.pass(500);
  CHECK(says(b));  // (the same link: what was said of it stands)
}

// The advice is followed: the adapter goes into another port, a good one, or comes back after an hour. Nothing that was seen
// before says anything of that.
void the_advice_is_followed_and_the_message_is_gone() {
  for (const bool hdzero : {false, true})
    for (const auto &[port, away] : {std::pair("5", 5000), {"5", 1000}, {"4", 5000}, {"4", 3'600'000}}) {
      Bench b;
      begin(b, hdzero ? RateChoice::Auto : RateChoice::R40, hdzero);
      CHECK(lose(b, [](int) { return 60; }, 30).came);
      const auto into = [&](const std::string &to, int64_t ms) {
        b.unplug(b.system.bus.front());
        b.pass(ms, ms > 60'000 ? 1000 : 50);
        SAME(b.link(), LinkState::NoAdapter);
        b.engine.stream_dropped = 0;
        b.plug(at_usb3(to));
        SAME(b.link(), LinkState::Running);
      };
      into(port, away);
      CHECK(!says(b));
      CHECK(!lose(b, [](int) { return 1; }, 60).came);
      into("6", 3000);  // a bad one again: it is told of once more, after as long as at first
      const auto came = lose(b, [](int) { return 60; }, 30).came;
      CHECK(came && *came >= 13 && *came <= 16);
    }
}

// The loss is over, and the computer falls behind for a moment now and then: each time the seconds are counted anew, and what
// was bad before is not to be taken for new.
void a_loss_that_is_over_is_not_kept_up_by_a_computer_that_falls_behind() {
  for (const int64_t every : {0, 30'000, 20'000, 14'000, 9000}) {
    Bench b;
    begin(b, RateChoice::R40);
    CHECK(lose(b, [](int) { return 60; }, 20).came);
    int64_t last = 0;
    for (int64_t t = 0; t < 600'000; t += 250) {
      b.engine.dsp_load = every && t % every < 1000 ? 0.97 : 0.3;
      b.pass(250, 250);
      if (says(b)) last = t;
    }
    std::printf("  behind every %lld s: last said after %.0f s\n", static_cast<long long>(every / 1000),
                static_cast<double>(last) / 1000);
    CHECK(last <= 45'000);
  }
}

// ... at whatever moments: once it is gone, the seconds from before do not bring it back. Nor do they after the adapter has been
// away for a minute in its port (another program had it, say), with the first second that is bad.
void old_seconds_do_not_bring_it_back() {
  struct Watch {
    UsbLoss loss;
    RadioStatus st;
    int64_t now = 1'000'000;
    Watch() { st.usb3 = true, st.watch_msps = 40, st.watch_hz = 5760e6; }
    bool on(int64_t lost, bool behind = false) {
      now += 250, st.stream_dropped += lost;
      return loss.update(st, true, behind, now);
    }
  };
  for (unsigned seed = 0; seed < 300; seed++) {
    std::mt19937 rng(seed);
    Watch w;
    bool says = false, gone = false;
    for (int i = 0; i < 100; i++) says = w.on(15);
    CHECK(says);
    for (int i = 0, behind_until = 0; i < 400; i++) {
      if (i >= behind_until && rng() % 40 == 0) behind_until = i + 24;  // (KeepingUp holds for 5 s)
      says = w.on(0, i < behind_until);
      if (says && gone) {
        CHECK(!"it is not back");
        break;
      }
      gone = !says && i >= behind_until;
    }
  }
  Watch w;
  for (int i = 0; i < 100; i++) w.on(15);
  w.now += 60'000, w.st.stream_dropped = 0;
  for (int i = 0; i < 200; i++) CHECK(!w.on(i == 60 ? 1900 : 0));
}

// A stream that starts anew over and over loses few blocks by its own count.
void restarts_are_told_of_as_lost_blocks_are() {
  const auto restart = [](Bench &b, int64_t every, int seconds) {
    std::optional<int> came;
    for (int64_t t = 0, next = every; t < seconds * 1000; t += 250) {
      for (; next <= t; next += every) b.engine.restarts++;
      b.pass(250, 250);
      if (says(b) && !came) came = static_cast<int>(t / 1000);
    }
    return came;
  };
  for (const bool hdzero : {false, true}) {
    Bench b;
    begin(b, hdzero ? RateChoice::Auto : RateChoice::R40, hdzero);
    const auto came = restart(b, 300, 30);
    CHECK(came && *came >= 10 && *came <= 11);  // (the watch's first 10 s do not count)
    const Seen after = lose(b, [](int) { return 0; }, 30);
    CHECK(after.went && *after.went >= 18 && *after.went <= 21);
  }
  Bench b;
  begin(b, RateChoice::R40);
  CHECK(!restart(b, 5000, 600));
  Bench on_auto;
  begin(on_auto, RateChoice::Auto);
  CHECK(!restart(on_auto, 300, 30));
}

// It comes at the very poll at which Auto would leave 40 MS/s.
void it_is_the_rule_that_auto_goes_by() {
  int fell = 0;
  kp::set_log_sink([](kp::LogLevel, const char *) {});
  for (unsigned seed = 0; seed < 300; seed++) {
    std::mt19937 rng(seed);
    const double a_poll = std::uniform_real_distribution<>(0, 12)(rng), restarts = seed % 3 ? 0 : 0.12;
    std::poisson_distribution<int> lost(a_poll);
    std::bernoulli_distribution restart(restarts);
    kp::FallbackPolicy policy(kp::FallbackRule::Computer);
    policy.adapter_opened("2:4");
    policy.watch_begins(5760e6);
    UsbLoss loss;
    RadioStatus st;
    st.usb3 = true, st.watch_msps = 40, st.watch_hz = 5760e6;
    policy.watch_started(1000);
    CHECK(!loss.update(st, true, false, 1000));
    for (int64_t t = 1200; t < 120'000; t += 200) {
      st.stream_dropped += lost(rng);
      bool leaves = restart(rng) && (st.restarts++, policy.stream_restarted(t, 40e6));
      if (!leaves && policy.poll_due(t))
        leaves = policy.blocks_lost(t, 40e6, static_cast<uint64_t>(st.stream_dropped), 0, /*picture=*/true);
      SAME(loss.update(st, true, false, t), leaves);
      if (leaves && ++fell) break;
    }
  }
  kp::set_log_sink(nullptr);
  std::printf("  Auto leaves in %d of 300\n", fell);
  CHECK(fell > 60 && fell < 240);
}

// Never two diagnoses at once: while the computer does not keep up, that is what is said, here and on the Signal tab, and
// what gets lost meanwhile does not count against the link.
void a_computer_that_does_not_keep_up_goes_before_it() {
  Bench b;
  begin(b, RateChoice::R40);
  CHECK(lose(b, [](int) { return 60; }, 20).came);
  b.engine.dsp_load = 0.99;
  b.pass(500);
  CHECK(b.state().tone == Tone::Warn && !says(b));
  b.engine.dsp_load = 0.3;
  b.pass(KeepingUp::kHoldMs + 500);
  CHECK(says(b));  // (it was so before)
  b.engine.dsp_load = 0.99;
  b.pass(60'000);
  b.engine.dsp_load = 0.3;
  b.pass(KeepingUp::kHoldMs + 500);
  CHECK(!says(b));  // (that is long ago)

  Bench slow;
  begin(slow, RateChoice::R40);
  slow.engine.dsp_load = 0.9;
  slow.engine.late_busy = 60;
  CHECK(!lose(slow, [](int) { return 60; }, 120).came);
  SAME(slow.state().tone, Tone::Warn);
  slow.engine.late_busy = 0;  // it keeps up again: the link is looked at from here on
  CHECK(!lose(slow, [](int) { return 1; }, 60).came);
  const auto came = lose(slow, [](int) { return 60; }, 20).came;
  CHECK(came && *came <= 6);
}
}  // namespace

int main() {
  what_a_pc_loses_every_second_is_not_told_of();
  a_loss_that_is_kept_up_is_told_of_until_it_has_been_over_for_30_s();
  near_the_limit_it_does_not_flicker();
  on_auto_the_radio_goes_to_20_and_the_rates_row_says_so();
  another_channel_and_an_adapter_opened_anew_begin_again();
  the_advice_is_followed_and_the_message_is_gone();
  a_loss_that_is_over_is_not_kept_up_by_a_computer_that_falls_behind();
  old_seconds_do_not_bring_it_back();
  restarts_are_told_of_as_lost_blocks_are();
  it_is_the_rule_that_auto_goes_by();
  a_computer_that_does_not_keep_up_goes_before_it();
  return done("usb_loss_tests");
}
