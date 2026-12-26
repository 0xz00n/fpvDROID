// kp_stream_test_tests: what the USB check's stream test counts of a stream (radio/stream_test.h), given to it bank by bank:
// a stream that is whole, that loses banks, comes with holes, starts over or comes too slowly, and a phone that is too slow
// for it (ctest: "stream_test"). Plain checks, as in radio_tests.cpp.
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <string>

#include "bank_order.h"
#include "cases.h"
#include "fallback_policy.h"
#include "stream_test.h"

using namespace kp;

static int g_checks = 0, g_failed = 0;
#define CHECK(c)                                                                  \
  do {                                                                            \
    g_checks++;                                                                   \
    if (!(c)) {                                                                   \
      g_failed++;                                                                 \
      std::fprintf(stderr, "%s:%d: CHECK failed: %s\n", __FILE__, __LINE__, #c);  \
    }                                                                             \
  } while (0)

static constexpr double k40 = 40e6, k20 = 20e6;
static constexpr double kSecond20 = k20 / 8192;  // banks

namespace {
// The banks of a stream as they come, in steps of 1 ms, and the test they are given to.
struct Stream {
  static constexpr int64_t kBegin = 5000;  // the first that counts
  StreamTest test;
  StreamTest::Counts counts;  // the receiver's and the app's by now
  int64_t t = kBegin;
  bool over = false;
  int holes = 0;       // quarters of each bank that are holes
  double pace = 1;     // so much of the rate comes, with nothing missing in the numbers
  bool picture = true;

  explicit Stream(double seconds, double fs = k20, FallbackRule rule = FallbackRule::Phone) : _fs(fs) {
    test.start(fs, seconds, counts, kBegin - StreamTest::kSettleMs - 200, rule);
    test.tuned(kBegin - StreamTest::kSettleMs);
  }
  // ms of it. lost: with nothing of it coming.
  void run(int64_t ms, bool lost = false) {
    for (const int64_t end = t + ms; t < end && !over; t++)
      for (; _sent < static_cast<double>(t + 1 - kBegin) / 1000 * _fs / 8192 * pace && !over; _sent++) {
        if (!lost) bank();
        _seq++;
      }
  }
  // The next bank now, so many before it dropped for want of room.
  void bank(uint32_t passed_over = 0) {
    BankOrder::Step step = _order.next(_seq, _gen);
    step.port_reset = step.restarted && _reset;
    const StreamTest::Says says = test.bank(step, holes, passed_over, t, picture);
    if (says == StreamTest::Says::First) test.count_from(counts);
    over = says == StreamTest::Says::Over;
  }
  void skip(uint64_t banks) { _seq += banks, _sent += static_cast<double>(banks); }
  // It stands still for ms and starts over.
  void restart(int64_t ms, bool by_reset = false) {
    t += ms, _seq = 0, _gen++, _reset = by_reset;
    _sent = static_cast<double>(t - kBegin) / 1000 * _fs / 8192;
  }
  bool said(const std::string &what) const {
    const std::string j = test.result(counts, t, /*usb_core=*/1, over).json();
    if (j.find(what) != std::string::npos) return true;
    std::fprintf(stderr, "no %s in %s\n", what.c_str(), j.c_str());
    return false;
  }

 private:
  double _fs, _sent = 0;
  uint64_t _seq = 0;
  uint32_t _gen = 3;
  bool _reset = false;
  BankOrder _order;
};
}  // namespace

static void nothing_lost() {
  Stream s(2);
  // before the first bank: how long it has been waited for
  CHECK(s.test.expected() == 0 && s.test.banks() == 0 && s.said("\"seconds\":0,") && s.said("\"longest_ms\":700,"));
  s.run(1000);
  CHECK(!s.over && s.said("\"done\":false"));
  s.run(5000);
  CHECK(s.over && s.t == Stream::kBegin + 2001);  // its time, from its first bank on
  CHECK(std::fabs(s.test.seconds() - 2) < 1e-9);
  CHECK(s.test.expected() == 4883 && s.test.banks() >= 4880 && s.test.lost() == 0);
  CHECK(s.said("\"rate_msps\":20,\"tuned\":true,"));
  CHECK(s.said("\"lost\":0,\"reset_lost\":0,\"bad_seconds\":0,\"picture_s\":2,\"auto_leaves_s\":-1,"));
  CHECK(s.said("\"seq_gaps\":0,\"missing\":0,\"stream_runs\":1,\"longest_ms\":1,") && s.said("\"usb_core\":1,\"done\":true}"));
  // the next one begins anew
  s.test.start(k40, 1, {}, s.t);
  s.over = false;
  CHECK(s.test.banks() == 0 && s.said("\"rate_msps\":40,\"tuned\":false,"));
}

// The banks before the radio has settled at the rate count for nothing, and neither does what the receiver counts till then:
// a stall in the retune is not the rate's. Where no bank ever comes it is, being all there is to say.
static void what_the_retune_cost_is_left_out() {
  Stream s(10);
  s.t = Stream::kBegin - StreamTest::kSettleMs;
  s.bank();
  s.skip(100);
  s.t = Stream::kBegin - 1;
  s.bank();
  CHECK(s.test.banks() == 0);
  s.counts = {.stale = 100, .holed = 7, .unwedged = 3, .restarts = 2, .port_resets = 1, .decode_dropped = 9};
  CHECK(s.said("\"stale\":100,\"holed\":7,\"unwedged\":3,\"restarts\":2,\"port_resets\":1,"));
  CHECK(s.said("\"decode_dropped\":9,"));
  s.t = Stream::kBegin;
  s.run(1000);
  CHECK(s.said("\"stale\":0,\"holed\":0,\"unwedged\":0,\"restarts\":0,\"port_resets\":0,"));
  CHECK(s.said("\"decode_dropped\":0,"));
  CHECK(s.said("\"seq_gaps\":0,"));
  s.counts = {.stale = 104, .holed = 8, .unwedged = 5, .restarts = 5, .port_resets = 2, .decode_dropped = 39};
  CHECK(s.said("\"stale\":4,\"holed\":1,\"unwedged\":2,\"restarts\":3,\"port_resets\":1,"));
  CHECK(s.said("\"decode_dropped\":30,"));
  s.counts = {};  // closed
  CHECK(s.said("\"stale\":0,\"holed\":0,\"unwedged\":0,\"restarts\":0,\"port_resets\":0,"));
}

// Banks lost on the way, and a stream that starts over: each is in the banks lost and in the seconds that were not whole.
static void banks_lost_and_a_new_start() {
  Stream s(20);
  s.run(500);
  s.run(4, true);  // second 0: 9 or 10 banks
  s.run(1200);
  CHECK(s.said("\"seq_gaps\":1,") && s.said("\"stream_runs\":1,") && s.test.bad_seconds() == 1);
  CHECK(s.test.lost() >= 9 && s.test.lost() <= 10);
  s.run(100);
  s.restart(1500);  // from 1.8 to 3.3 s
  s.run(700);
  CHECK(s.said("\"stream_runs\":2,") && s.said("\"longest_ms\":1501,") && s.test.bad_seconds() == 4);
  CHECK(std::fabs(s.test.lost() - 9.5 - 1.501 * kSecond20) < 2);
  s.run(1000);
  // it stands still: the wait shows as it goes on, though no bank tells of it
  s.t += 800;
  CHECK(s.said("\"longest_ms\":1501,"));
  s.t += 1000;
  CHECK(s.said("\"longest_ms\":1801,") && s.said("\"seconds\":5.003,"));
}

// A bank that comes with holes is lost by so many quarters, and a second counts as bad from a whole bank on: a hole now
// and then is none.
static void banks_with_holes() {
  Stream s(10);
  s.run(1000);
  s.holes = 1;
  s.run(1);  // 2 or 3 banks
  s.holes = 0;
  s.run(999);
  CHECK(s.test.lost() >= 0.5 && s.test.lost() <= 0.75 && s.test.bad_seconds() == 0 && s.said("\"lost\":1,"));
  s.holes = 2;
  s.run(1000);
  s.holes = 0;
  s.run(1000);
  CHECK(std::fabs(s.test.lost() - 1221) < 4 && s.test.bad_seconds() == 1 && s.said("\"seq_gaps\":0,"));
}

// Data that never came shows by the clock, too, where the stream itself tells of no loss. Not the clocks' difference, nor
// the last banks late: 140 of a minute's.
static void a_stream_that_comes_too_slowly() {
  Stream s(60);
  s.pace = 0.8;
  s.run(61000);
  CHECK(s.over && s.said("\"seq_gaps\":0,\"missing\":0,") && s.said("\"stream_runs\":1,"));
  CHECK(std::fabs(s.test.lost() - 0.2 * 60 * kSecond20) < 3 && s.test.bad_seconds() == 12);
  Stream late(60);
  late.pace = 1 - 140 / (60 * kSecond20);
  late.run(61000);
  CHECK(late.over && late.test.expected() - late.test.banks() >= 138 && late.test.lost() == 0 && late.test.bad_seconds() == 0);
  // ... beside a loss that is told of: that one alone
  Stream both(60);
  both.pace = late.pace;
  both.run(1200);
  both.run(100, true);
  both.run(60000);
  CHECK(both.over && std::fabs(both.test.lost() - 0.1 * kSecond20) < 2 && both.test.bad_seconds() == 1);
}

// When Auto would have left 40 MS/s, by its own rules (RateEvidence): past its grace, for a second spell of lost banks or for
// so many restarts within its window; not for what a port reset costs, after which the grace runs anew; and never from 20.
static void when_auto_would_leave() {
  const auto lose_at = [](Stream &s, int64_t ms, int64_t for_ms) {
    s.run(Stream::kBegin + ms - s.t);
    s.run(for_ms, true);
  };
  {
    Stream s(40, k40);
    lose_at(s, 9000, 10);  // in the grace: 49 banks
    s.run(3000);
    CHECK(s.test.auto_leaves_s() == -1);
    lose_at(s, 15000, 1);  // 4 or 5
    lose_at(s, 21000, 1);  // more than a window later
    s.run(1000);
    CHECK(s.test.auto_leaves_s() == -1);
    lose_at(s, 24000, 2);  // with these it is ten within one: a spell, and the second, as the grace had one
    s.run(1000);
    CHECK(s.test.auto_leaves_s() >= 24 && s.test.auto_leaves_s() < 24.3);
    lose_at(s, 30000, 50);
    s.run(1000);
    CHECK(s.test.auto_leaves_s() < 24.3);  // (the first time)
  }
  {
    Stream s(40, k40);
    lose_at(s, 15000, 10);  // one spell is let pass
    s.run(24000);
    CHECK(!s.over && s.test.auto_leaves_s() == -1 && s.test.lost() > 40);
  }
  struct Case {
    double fs;
    bool reset, leaves;
  };
  for (const Case c : {Case{k40, false, true}, Case{k40, true, false}, Case{k20, false, false}}) {
    Stream s(40, c.fs);
    s.run(11000);
    for (int i = 0; i < 4; i++) {
      s.run(1000);
      s.restart(150, c.reset);
    }
    s.run(2000);
    CHECK(s.said("\"stream_runs\":5,") && s.test.bad_seconds() >= 4);
    CHECK((s.test.auto_leaves_s() > 0) == c.leaves);
    CHECK(s.test.lost() > 4 * 0.15 * c.fs / 8192 && s.test.reset_lost() == (c.reset ? s.test.lost() : 0));
  }
}

// Without a picture Auto stays, whatever is lost short of a heavy loss, and the count says how long there was one.
static void without_a_picture() {
  for (const bool picture : {true, false}) {
    Stream s(40, k40);
    s.picture = picture;
    s.run(12000);
    for (int i = 0; i < 40; i++) s.run(500), s.run(1, true);  // five banks every half second
    CHECK((s.test.auto_leaves_s() > 0) == picture && s.test.bad_seconds() >= 19);
    CHECK(s.said(picture ? "\"picture_s\":32," : "\"picture_s\":0,"));
    s.picture = true;
    s.run(5000);
    CHECK((s.test.auto_leaves_s() > 0) == picture);
    CHECK(s.said(picture ? "\"picture_s\":37," : "\"picture_s\":5,"));
  }
}

// By a computer's rule it is for a loss that is kept up, and not for the spells that a phone's goes by; after a port
// reset by the same rule as before it.
static void when_a_computers_auto_would_leave() {
  // `banks` lost in the middle of each second from the 5th on
  const auto lose = [](Stream &s, uint64_t banks, int seconds) {
    for (int i = 0; i < seconds; i++) {
      s.run(500);
      s.skip(banks);
      s.run(500);
    }
  };
  for (const FallbackRule rule : {FallbackRule::Phone, FallbackRule::Computer}) {
    const bool computer = rule == FallbackRule::Computer;
    Stream few(60, k40, rule);  // 0.2 %
    few.run(5000);
    lose(few, 10, 50);
    CHECK((few.test.auto_leaves_s() < 0) == computer && few.test.lost() == 500);
    Stream many(60, k40, rule);  // 0.6 %
    many.run(5000);
    lose(many, 30, 50);
    const double left = many.test.auto_leaves_s();
    CHECK(computer ? left >= 14.9 && left < 16.3 : left >= 10 && left < 12);
    Stream reset(60, k40, rule);
    reset.run(5000);
    lose(reset, 10, 4);
    reset.restart(100, /*by_reset=*/true);
    lose(reset, 10, 40);
    CHECK((reset.test.auto_leaves_s() < 0) == computer);
    Stream resets(60, k40, rule);  // 0.6 % again, and never 14 s in a row
    for (int i = 0; i < 4; i++) {
      lose(resets, 30, 13);
      resets.restart(100, /*by_reset=*/true);
    }
    CHECK(resets.test.auto_leaves_s() >= 10);
    Stream slow(60, k20, rule);  // (20 MS/s is not left)
    lose(slow, 1000, 50);
    CHECK(slow.test.auto_leaves_s() < 0);
  }
}

// ... which is when a watch would have left it: the same stream, given to the count and to the policy.
static void auto_and_a_watch_agree() {
  constexpr FallbackRule kPhone = FallbackRule::Phone, kComputer = FallbackRule::Computer;
  struct Case {
    FallbackRule rule;
    int64_t every_ms;  // so many banks lost
    uint64_t banks;
    bool restarts;     // ... or, every other time, a restart
    bool leaves;
  };
  for (const Case &c : {Case{kPhone, 700, 20, true, true}, Case{kPhone, 2400, 20, true, true},
                        Case{kPhone, 2600, 20, true, true}, Case{kPhone, 9000, 20, true, true},
                        Case{kPhone, 41000, 20, true, false},
                        Case{kComputer, 700, 20, true, true},     // for the restarts
                        Case{kComputer, 2600, 20, true, false},   // two within 5 s
                        Case{kComputer, 930, 26, false, true},    // for the banks lost
                        Case{kComputer, 930, 24, false, false},
                        Case{kComputer, 9000, 400, false, false}}) {
    Stream s(1000, k40, c.rule);
    FallbackPolicy p(c.rule);
    p.watch_started(0);
    uint64_t lost = 0;
    int64_t left = -1;
    const auto both = [&](int64_t ms) {
      for (const int64_t end = s.t + ms; s.t < end;) {
        s.run(1);
        const int64_t t = s.t - 1 - Stream::kBegin;
        if (left < 0 && p.poll_due(t) && p.blocks_lost(t, k40, lost, 0, true)) left = t;
      }
    };
    for (int i = 0; s.t < Stream::kBegin + 119000; i++) {
      both(c.every_ms);
      if (c.restarts && i % 2) {
        s.restart(0);
        if (left < 0 && p.stream_restarted(s.t - Stream::kBegin, k40)) left = s.t - Stream::kBegin;
      } else {
        s.skip(c.banks), lost += c.banks;
      }
    }
    CHECK((left < 0) == !c.leaves);
    // (to the few ms that a hole in the banks puts off the count's poll)
    CHECK(std::fabs(s.test.auto_leaves_s() - (left < 0 ? -1 : static_cast<double>(left) / 1000)) < 0.005);
  }
}

// Banks that came, but that the app had no room for: none of them is the link's loss, nor a reason to leave the rate.
static void a_slow_phone() {
  Stream s(30, k40);
  s.run(12000);
  for (int i = 0; i < 40; i++) {  // 20 of each 40 dropped with the queue full
    s.run(4);
    s.skip(20);
    s.bank(20);
    s.skip(1);
  }
  CHECK(s.said("\"queue_dropped\":800,") && s.said("\"seq_gaps\":0,\"missing\":0,"));
  CHECK(s.test.lost() == 0 && s.test.bad_seconds() == 0 && s.test.auto_leaves_s() < 0);
  // and where the link lost some beside them, those are
  s.skip(32);
  s.bank(20);
  CHECK(s.said("\"queue_dropped\":820,") && s.said("\"seq_gaps\":1,\"missing\":12,") && s.test.lost() == 12);
  CHECK(s.test.bad_seconds() == 1);
  // a stream that starts over while the app is behind: the time without it, less what came
  s.restart(100);
  s.bank(44);
  CHECK(std::fabs(s.test.lost() - 12 - (0.1 * k40 / 8192 - 44)) < 10);
}

static const TestCase kCases[] = {
    KP_CASE(nothing_lost),
    KP_CASE(what_the_retune_cost_is_left_out),
    KP_CASE(banks_lost_and_a_new_start),
    KP_CASE(banks_with_holes),
    KP_CASE(a_stream_that_comes_too_slowly),
    KP_CASE(when_auto_would_leave),
    KP_CASE(without_a_picture),
    KP_CASE(when_a_computers_auto_would_leave),
    KP_CASE(auto_and_a_watch_agree),
    KP_CASE(a_slow_phone),
};

int main(int argc, char **argv) {
  run_cases(kCases, argc, argv);
  std::printf("%d checks, %d failed\n", g_checks, g_failed);
  return g_failed ? 1 : 0;
}
