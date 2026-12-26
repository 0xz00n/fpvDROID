// fpvDROID radio: the stream test's count: how much of the adapter's stream reaches the app.
#pragma once
#include <cstdint>
#include <string>
#include <vector>

#include "bank_order.h"
#include "fallback_policy.h"

namespace kp {

// A test runs for so many seconds from its first bank on, and is fed every bank that comes. What it says is lost: the
// banks missing in the stream's numbers, the quarters of a bank that came without their samples (BankHoles), what a
// stream that started over would have brought meanwhile, by the clock, and what the clock alone says is missing. A time is
// the steady clock's, ms: when the bank came, not when this was told of it, or a thread kept waiting here would show as
// the link's doing. Plain rules, no adapter in it and no lock, so that a test can put a phone's losses through it
// (tests/stream_test_tests.cpp).
class StreamTest {
 public:
  // It counts from this long after the radio went to its rate: the banks before are the old tuning's, then the break of the
  // retune, and a fresh stream's first ones, of which some hosts always lose a few.
  static constexpr int64_t kSettleMs = 500;

  // What the receiver (wsdr::RxStatus) and the app have counted since the adapter was opened.
  struct Counts {
    uint64_t stale = 0, holed = 0, unwedged = 0, restarts = 0, port_resets = 0;
    uint64_t decode_dropped = 0;  // banks lost in the queues after the DSP thread
  };
  enum class Says {
    Nothing,  // counted, or before its time
    First,    // the first that counts: count_from() is wanted
    Over,     // the time is up
  };

  // Asked for now, with the counts as they are by then. rule: whose Auto it is to judge as (auto_leaves_s).
  void start(double fs, double seconds, const Counts &now, int64_t t_ms, FallbackRule rule = FallbackRule::Phone);
  void tuned(int64_t t_ms);  // the radio goes to its rate
  // A bank has come at t_ms, that many quarters of it holes, and what it is to the one before. passed_over: so many of
  // those missing before it did come, but the app was behind and had no room for them: a slow phone's, and none of what is
  // said lost. picture: the decoder has one.
  Says bank(const BankOrder::Step &step, int quarters, uint32_t passed_over, int64_t t_ms, bool picture);
  // The counts at its first bank: what the retune cost is none of the test's. (Where no bank comes, start()'s stay.)
  void count_from(const Counts &now) { _before = now; }

  double seconds() const { return static_cast<double>(_last_ms - _t0_ms) / 1000; }  // from the first bank to the last
  uint64_t banks() const { return _banks; }
  uint64_t expected() const;  // so many in those seconds
  double lost() const;        // banks
  double reset_lost() const { return _reset_lost; }  // ... those of them that port resets cost
  int bad_seconds() const;    // those with a whole bank or more lost
  // When a watch at 40 MS/s on Auto would have gone to 20 (RateEvidence, by the rule start() was given), s after the
  // first bank; -1: not, or this is a slower rate, which is not left.
  double auto_leaves_s() const { return _leaves_ms < 0 ? -1 : static_cast<double>(_leaves_ms) / 1000; }
  // How far it has got as of some moment, or with `done` what came of it: for the status ("test") and the log.
  struct Result {
    double rate_msps = 0, seconds = 0;
    bool tuned = false, done = false;
    uint64_t banks = 0, expected = 0, lost = 0, reset_lost = 0;  // (the banks lost rounded up)
    int bad_seconds = 0, picture_s = 0;  // seconds with something lost, and with a picture
    double auto_leaves_s = -1;
    uint64_t gaps = 0, missing = 0, runs = 0;  // holes in the banks' numbers, the banks lost in them; the stream's runs
    int64_t longest_ms = 0;                    // the longest time without a bank, the wait under way with it
    Counts since;                              // what was counted since its first bank
    uint64_t passed_over = 0;                  // banks that came, but that the app had no room for
    int usb_core = -1;                         // the core that serves the USB (-1: not known)
    std::string json() const;
  };
  Result result(const Counts &now, int64_t t_ms, int usb_core, bool done) const;

 private:
  void lose(double banks, int64_t from_ms, int64_t to_ms);  // between those times after the first bank
  double a_second() const;  // banks

  double _fs = 0;
  bool _tuned = false;
  int64_t _for_ms = 0, _asked_ms = 0, _from_ms = 0, _t0_ms = 0, _last_ms = 0;
  Counts _before;
  uint64_t _banks = 0;
  uint64_t _gaps = 0, _missing = 0;  // holes in the banks' numbers, and the banks lost in them
  uint64_t _passed_over = 0;         // ... and those the app had no room for, which are not
  uint64_t _runs = 0;                // the stream's
  int64_t _longest_ms = 0;           // the longest time without a bank
  int64_t _picture_ms = 0;           // so long there was a picture: some phones' links lose banks only without one
  double _told = 0, _reset_lost = 0;  // banks lost that the stream told of, by its numbers, its holes or its starting over
  std::vector<float> _told_in;       // ... in each second
  RateEvidence _auto;                // what Auto would hold against the stream, by the time after the first bank
  int64_t _leaves_ms = -1;
};

}  // namespace kp
