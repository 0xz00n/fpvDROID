// kp_radio_modes_tests: how the Radio takes up a mode, and what its stream test makes of the stream, with a receiver in
// wifi-sdr's place whose every bank, new run and count is the test's to give (ctest: "radio_modes"). The test's own thread
// is the stream thread. Plain checks, as in radio_tests.cpp; the radio's log is shown with KP_RADIO_MODES_TESTS_LOG set.
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "cases.h"
#include "log.h"
#include "quiet.h"
#include "radio.h"
#include "radio_clock.h"
#include "receiver.h"
#include "mt_card.h"  // for the Receiver's destructor; behind receiver.h, whose libusb.h has ssize_t on Windows
#include "stream88xx.h"

using namespace kp;

static int g_checks = 0, g_failed = 0;
#define CHECK(c)                                                         \
  do {                                                                   \
    g_checks++;                                                          \
    if (!(c)) {                                                          \
      g_failed++;                                                        \
      std::printf("%s:%d: CHECK failed: %s\n", __FILE__, __LINE__, #c);  \
    }                                                                    \
  } while (0)

// ------------------------------------------------------------------------- the receiver
namespace {
struct Fake {
  std::mutex m;
  double usb2_ship_us = 0;  // the next open() is on a USB 2 link that takes so long to ship a bank (0: on USB 3)
  wsdr::RxSettings set;
  wsdr::RxStatus st;
  wsdr::BankSink sink;
  uint32_t gen = 0;  // the stream's run, and the number of the next bank in it
  uint64_t seq = 0;
  int64_t last_ms = 0, longest_ms = 0;  // when the last bank was given, and the longest from one to the next
  std::mutex away;                      // held: whoever asks for the status waits, and so the DSP thread ...
  std::atomic<bool> asked{false};       // ... which has asked
};
Fake g_rx;
}  // namespace

namespace wsdr {
const char *rx_state_name(RxState) { return "streaming"; }
const char *rx_gave_up_name(RxGaveUp) { return "none"; }
Receiver::Receiver(Logger_t log) : _log(std::move(log)) {}
Receiver::~Receiver() = default;
void Receiver::open(uint16_t, const RxSettings &initial, int, const std::string &, int) {
  _caps = {};
  _caps.superspeed = g_rx.usb2_ship_us == 0;
  _caps.ship_us = g_rx.usb2_ship_us;
  _caps.paths = 2;
  _caps.gain_max = 49;
  _caps.min_rate_sel = 1;
  std::lock_guard<std::mutex> l(g_rx.m);
  g_rx.set = initial;
  g_rx.st = {};
  g_rx.st.running = true;
  g_rx.gen++;  // (wifi-sdr numbers no run as an earlier adapter's)
  g_rx.seq = 0;
  g_rx.last_ms = g_rx.longest_ms = 0;
}
void Receiver::close() {}
void Receiver::start(BankSink sink) { g_rx.sink = std::move(sink); }
void Receiver::stop() {}
void Receiver::set(const RxSettings &s) {
  std::lock_guard<std::mutex> l(g_rx.m);
  if (s.freq != g_rx.set.freq || s.centre != g_rx.set.centre || s.rate_sel != g_rx.set.rate_sel)
    g_rx.gen++, g_rx.seq = 0;
  g_rx.set = s;
}
RxSettings Receiver::settings() const {
  std::lock_guard<std::mutex> l(g_rx.m);
  return g_rx.set;
}
RxStatus Receiver::status() const {
  g_rx.asked = true;
  std::lock_guard<std::mutex> a(g_rx.away);
  std::lock_guard<std::mutex> l(g_rx.m);
  return g_rx.st;
}
}  // namespace wsdr

namespace {
// The next bank of the stream, tuned as the radio has it.
void bank() {
  static const std::vector<uint8_t> zeros(8 * wsdr::Stream8822b::kBankSamples);
  wsdr::BankMeta m;
  {
    std::lock_guard<std::mutex> l(g_rx.m);
    m.gen = g_rx.gen;
    m.seq = g_rx.seq++;
    m.fs = wsdr::Receiver::rate_of(g_rx.set.rate_sel);
    m.centre_hz = std::round((g_rx.set.centre > 0 ? g_rx.set.centre : g_rx.set.freq) / 5e6) * 5e6;
    m.shift_hz = g_rx.set.freq - m.centre_hz;
    g_rx.st.banks++;
    const int64_t t = now_ms();
    if (g_rx.last_ms) g_rx.longest_ms = std::max(g_rx.longest_ms, t - g_rx.last_ms);
    g_rx.last_ms = t;
  }
  g_rx.sink(zeros.data(), zeros.size(), m);
}

// A bank each ms for so long.
void stream(int64_t ms) {
  for (const int64_t end = now_ms() + ms; now_ms() < end; std::this_thread::sleep_for(std::chrono::milliseconds(1))) bank();
}

// The stream fails and starts over, as the receiver counts it.
void restart(bool by_port_reset = false) {
  std::lock_guard<std::mutex> l(g_rx.m);
  g_rx.gen++, g_rx.seq = 0;
  g_rx.st.restarts++;
  g_rx.st.port_resets += by_port_reset;
  g_rx.st.last_fault = "the test's";
}

template <class Condition> bool within(int64_t ms, Condition &&condition) {
  for (const int64_t end = now_ms() + ms; !condition();) {
    if (now_ms() > end) return false;
    std::this_thread::sleep_for(std::chrono::milliseconds(2));
  }
  return true;
}

double tuned_to() {
  std::lock_guard<std::mutex> l(g_rx.m);
  return g_rx.set.freq;
}
int rate_sel() {
  std::lock_guard<std::mutex> l(g_rx.m);
  return g_rx.set.rate_sel;
}

// A figure of the status, the first of that name from `from` on (NAN: none).
double figure(const std::string &status, const std::string &key, size_t from = 0) {
  const size_t at = status.find("\"" + key + "\":", from);
  return at == std::string::npos ? NAN : std::atof(status.c_str() + at + key.size() + 3);
}
// ... and of its "test".
double said(const std::string &status, const std::string &key) { return figure(status, key, status.find("\"test\":{")); }
// The stream goes on until the test is over; its result.
std::string to_the_end(Radio &r) {
  for (int i = 0; i < 100; i++) {
    stream(50);
    const std::string st = r.status_json();
    if (st.find("\"done\":true") != std::string::npos) return st;
  }
  return {};
}

std::mutex g_log_m;
std::vector<std::string> g_log;
int logged(const std::string &what) {
  std::lock_guard<std::mutex> l(g_log_m);
  return static_cast<int>(std::count_if(g_log.begin(), g_log.end(),
                                        [&](const std::string &s) { return s.find(what) != std::string::npos; }));
}
}  // namespace

// ------------------------------------------------------------------------- a mode begins
// Not one bank comes, as from a phone whose USB carries nothing at 40 MS/s, the rate that the radio is opened at: whatever
// is asked for begins all the same.
static void a_mode_begins_without_a_bank() {
  Radio r([](const Frame &) {});
  r.open(-1);
  r.set_watch_rate(2);
  r.watch(5865e6);
  CHECK(within(2000, [] { return rate_sel() == 2 && tuned_to() == 5865e6; }));
  r.scan();
  CHECK(within(2000, [] { return rate_sel() == 1 && tuned_to() != 5865e6; }));
  r.stream_test(2, 5);
  CHECK(within(2000, [] { return rate_sel() == 2 && tuned_to() == 5865e6; }));
  CHECK(said(r.status_json(), "banks") == 0 && r.status_json().find("\"tuned\":true") != std::string::npos);
  r.sweep(5700e6, 5900e6);
  CHECK(within(2000, [] { return rate_sel() == 1; }));
  r.watch(5800e6);
  CHECK(within(2000, [] { return tuned_to() == 5800e6; }));
}

// ------------------------------------------------------------------------- the stream test
// A thread of the app's that is kept waiting is no wait for the USB, which brought its banks meanwhile.
static void a_wait_in_the_app_is_not_the_links() {
  Radio r([](const Frame &) {});
  r.open(-1);
  r.stream_test(2, 2);
  CHECK(within(2000, [] { return rate_sel() == 2; }));
  stream(StreamTest::kSettleMs + 100);
  {
    // the DSP thread asks for the receiver's status each second, and there is held for 100 ms
    const std::lock_guard<std::mutex> hold(g_rx.away);
    g_rx.asked = false;
    for (const int64_t end = now_ms() + 1500; !g_rx.asked && now_ms() < end;) stream(5);
    CHECK(g_rx.asked);
    stream(100);
  }
  const double said_ms = said(to_the_end(r), "longest_ms");
  CHECK(said_ms <= static_cast<double>(g_rx.longest_ms) + 20);
}

// ... and one on the way is, though the banks that waited come all at once then and say themselves when they were sampled.
static void a_wait_on_the_link_is_told() {
  Radio r([](const Frame &) {});
  r.open(-1);
  r.stream_test(2, 2);
  CHECK(within(2000, [] { return rate_sel() == 2; }));
  stream(StreamTest::kSettleMs + 100);
  std::this_thread::sleep_for(std::chrono::milliseconds(100));
  for (int i = 0; i < 200; i++) bank();
  CHECK(said(to_the_end(r), "longest_ms") >= 100);
}

// What the receiver counts before the test's first bank is the retune's, and none of the result; and the stream is said to
// have restarted for a reset of the USB port where it did, not where one came before the test, as the radio scanned.
static void a_test_counts_its_own_faults() {
  Radio r([](const Frame &) {});
  r.open(-1);
  r.watch(5865e6);
  CHECK(within(2000, [] { return tuned_to() == 5865e6; }));
  stream(50);
  r.sweep(5700e6, 5900e6);
  CHECK(within(2000, [] { return tuned_to() != 5865e6; }));
  restart(true);
  stream(50);
  r.stream_test(2, 3);
  CHECK(within(2000, [] { return rate_sel() == 2; }));
  stream(100);
  restart();  // the stall in the retune
  stream(StreamTest::kSettleMs + 100);
  restart();
  stream(200);
  CHECK(within(2000, [] { return logged("stream restarted") == 2; }) && logged("USB port was reset") == 0);
  restart(true);
  stream(200);
  CHECK(within(2000, [] { return logged("stream restarted") == 3; }) && logged("USB port was reset") == 1);
  const std::string st = to_the_end(r);
  CHECK(said(st, "stream_runs") == 3 && said(st, "restarts") == 2 && said(st, "port_resets") == 1);
  CHECK(said(st, "reset_lost") < said(st, "lost"));
}

// ... and by whose rule Auto would have left 40 MS/s: two losses of 40 banks, 5 s apart, are a second spell by a
// phone's and nothing by a computer's.
static void a_test_goes_by_the_radios_rule() {
  Radio r([](const Frame &) {}, {}, FallbackRule::Computer);
  r.open(-1);
  r.stream_test(1, 11.5);
  CHECK(within(2000, [] { return logged("stream test at 40.0 MS/s") == 1; }));
  stream(StreamTest::kSettleMs + 5500);
  for (int i = 0; i < 2; i++) {
    {
      std::lock_guard<std::mutex> l(g_rx.m);
      g_rx.seq += 40;
    }
    stream(i ? 100 : 5000);
  }
  const std::string st = to_the_end(r);
  CHECK(said(st, "missing") == 80 && said(st, "seconds") >= 11.4 && said(st, "auto_leaves_s") == -1);
}

// ------------------------------------------------------------------------- a fallback, and the watch after it
// A stream that keeps starting over takes the watch to 20 MS/s once its first 10 s are over. By a phone's rules it
// stays there, on another channel and after a sweep; by a computer's a new watch is back at 40, and the same one, begun
// again for a setting, is not.
static void a_new_watch_after_a_fallback() {
  for (const FallbackRule rule : {FallbackRule::Phone, FallbackRule::Computer}) {
    const bool phone = rule == FallbackRule::Phone;
    Radio r([](const Frame &) {}, {}, rule);
    r.open(-1);
    const auto watch = [&](double hz) {
      char line[64];
      std::snprintf(line, sizeof line, "radio: watch %.3f MHz", hz / 1e6);
      const int before = logged(line);
      r.watch(hz);
      CHECK(within(2000, [&] { return logged(line) == before + 1 && tuned_to() == hz; }));
      std::this_thread::sleep_for(std::chrono::milliseconds(20));  // (the line comes before the tuning)
      CHECK((r.status_json().find("\"fallback\":true") != std::string::npos) == (rate_sel() == 2));
      return rate_sel() == 1 ? 40 : 20;
    };
    CHECK(watch(5865.4321e6) == 40);  // (where a scan measured it ...
    for (const int64_t end = now_ms() + 20000; rate_sel() == 1 && now_ms() < end; restart()) stream(100);
    CHECK(rate_sel() == 2);
    CHECK(logged(std::string("MS/s restarted 3 times in 5 s: watching at 20 MS/s ") +
                 (phone ? "from now on" : "until the next channel or scan")) == 1);
    r.set_gain(20);
    CHECK(watch(5865.43e6) == 20);  // ... and what the app reads of that)
    CHECK(watch(5800e6) == (phone ? 20 : 40));
    r.sweep(5700e6, 5900e6);
    CHECK(within(2000, [] { return rate_sel() == 1; }));
    CHECK(watch(5820e6) == (phone ? 20 : 40));
  }
}

// Whether the next watch, on another channel, will be tuned beside that is told before it begins: what the apps' marks
// on the channels go by. In whatever mode, at either rate, after a fallback by either rule, and on USB 2.
static void the_next_watchs_tuning_is_foretold() {
  double hz = 5658e6;
  // As the status has it, and then as the watch is tuned.
  const auto next_is_beside = [&](Radio &r) {
    const bool foretold = r.status_json().find("\"tunes_beside\":true") != std::string::npos;
    hz = hz > 5900e6 ? 5658e6 : hz + 37e6;
    r.watch(hz);
    CHECK(within(2000, [&] { return tuned_to() == hz; }));
    std::lock_guard<std::mutex> l(g_rx.m);
    const bool beside = g_rx.set.centre > 0 && std::fabs(g_rx.set.centre - hz) > 3e6;
    CHECK(foretold == beside);
    return beside;
  };
  for (const FallbackRule rule : {FallbackRule::Phone, FallbackRule::Computer}) {
    Radio r([](const Frame &) {}, {}, rule);
    r.open(-1);
    CHECK(!next_is_beside(r));
    r.set_offset_tuning(true);
    CHECK(next_is_beside(r) && next_is_beside(r));
    r.set_watch_rate(2);
    CHECK(!next_is_beside(r));
    r.set_watch_rate(1);
    CHECK(next_is_beside(r));
    for (const int64_t end = now_ms() + 20000; rate_sel() == 1 && now_ms() < end; restart()) stream(100);
    CHECK(rate_sel() == 2);
    CHECK(next_is_beside(r) == (rule == FallbackRule::Computer));
    r.scan();
    CHECK(within(2000, [&] { return tuned_to() != hz; }));
    CHECK(next_is_beside(r) == (rule == FallbackRule::Computer));
    g_rx.usb2_ship_us = 3200;
    r.open(-1);
    g_rx.usb2_ship_us = 0;
    CHECK(!next_is_beside(r));
    r.sweep(5700e6, 5900e6);
    CHECK(within(2000, [&] { return tuned_to() != hz; }));
    CHECK(!next_is_beside(r));
  }
}

// 40 MS/s never streamed: watches stay at 20 when the adapter is opened again, but by a computer's rules only in the USB
// port where that was.
static void a_link_that_never_streamed_is_left_with_its_port() {
  for (const FallbackRule rule : {FallbackRule::Phone, FallbackRule::Computer}) {
    Radio r([](const Frame &) {}, {}, rule);
    const auto watched_at = [&](int bus, const char *port) {
      r.open(-1, bus, port);
      r.watch(5865e6);
      CHECK(within(2000, [] { return tuned_to() == 5865e6; }));
      return rate_sel();
    };
    CHECK(watched_at(2, "4.1") == 1);
    {
      std::lock_guard<std::mutex> l(g_rx.m);
      g_rx.st.running = false;
      g_rx.st.gave_up = wsdr::RxGaveUp::StreamFailing;
    }
    CHECK(within(2000, [&] { return r.dead(); }));
    CHECK(watched_at(2, "4.1") == 2 && watched_at(2, "4.1") == 2);
    CHECK(watched_at(2, "4") == (rule == FallbackRule::Phone ? 2 : 1));
  }
}

#if defined(__linux__)
static int threads_named(const std::string &name) {
  int n = 0;
  for (const auto &t : std::filesystem::directory_iterator("/proc/self/task")) {
    std::string is;
    std::getline(std::ifstream(t.path() / "comm") >> std::ws, is);
    n += is == name;
  }
  return n;
}

// (a thread that was joined may stand in /proc for some milliseconds more, on a busy computer)
static bool none_named(const std::string &name) {
  for (int ms = 0; ms < 2000 && threads_named(name) > 0; ms++) std::this_thread::sleep_for(std::chrono::milliseconds(1));
  return threads_named(name) == 0;
}

// The core that serves the USB is looked for while the adapter is open, by one thread whatever the mode.
static void the_usbs_core_is_looked_for_while_open() {
  Radio r([](const Frame &) {});
  CHECK(threads_named("usb core") == 0);
  for (int opened = 0; opened < 2; opened++) {
    r.open(-1);
    r.watch(5865e6);
    stream(100);
    CHECK(threads_named("usb core") == 1);
    r.stream_test(2, 0.2);
    CHECK(!to_the_end(r).empty() && threads_named("usb core") == 1);
    r.close();
    CHECK(none_named("usb core"));
  }
}
#endif

// ------------------------------------------------------------------------- a USB 2 link too slow for video
// The receiver gives up on a stream of which no bank came. On a USB 2 link that cannot have shipped one in time the status
// says so, so that the app does not open it again for ever; for any other reason, or on a link that could have, it does
// not. What the link carries is in the status all along (8826 us a bank: a moto g56 5G's).
static void a_usb2_link_too_slow_is_told() {
  Radio r([](const Frame &) {});
  const auto told = [&](double ship_us, wsdr::RxGaveUp why) {
    g_rx.usb2_ship_us = ship_us;
    r.open(-1);
    g_rx.usb2_ship_us = 0;
    r.watch(5880e6);
    const auto stopped = [&](const char *as) {
      return r.status_json().find(std::string("\"stopped\":\"") + as + "\"") != std::string::npos;
    };
    CHECK(stopped(""));  // (nor is the last open's still there)
    CHECK(std::fabs(figure(r.status_json(), "usb2_mb_s") - (ship_us > 0 ? 65536 / ship_us : 0)) < 0.01);
    {
      std::lock_guard<std::mutex> l(g_rx.m);
      g_rx.st.running = false;
      g_rx.st.gave_up = why;
    }
    CHECK(within(3000, [&] { return r.dead(); }));
    CHECK(stopped("wedged") == (why == wsdr::RxGaveUp::Wedged));
    return stopped("usb2_too_slow");
  };
  CHECK(told(8826, wsdr::RxGaveUp::StreamFailing));
  CHECK(!told(8826, wsdr::RxGaveUp::AdapterLost));
  CHECK(!told(8826, wsdr::RxGaveUp::Wedged));
  CHECK(!told(3200, wsdr::RxGaveUp::StreamFailing));  // (slow, but some banks would come in time)
  CHECK(!told(0, wsdr::RxGaveUp::StreamFailing));     // USB 3
}

static const TestCase kCases[] = {
    KP_CASE(a_usb2_link_too_slow_is_told),
    KP_CASE(a_mode_begins_without_a_bank),
    KP_CASE(a_wait_in_the_app_is_not_the_links),
    KP_CASE(a_wait_on_the_link_is_told),
    KP_CASE(a_test_counts_its_own_faults),
    KP_CASE(a_test_goes_by_the_radios_rule),
    KP_CASE(a_new_watch_after_a_fallback),
    KP_CASE(the_next_watchs_tuning_is_foretold),
    KP_CASE(a_link_that_never_streamed_is_left_with_its_port),
#if defined(__linux__)
    KP_CASE(the_usbs_core_is_looked_for_while_open),
#endif
};

int main(int argc, char **argv) {
  if (!quiet("KP_RADIO_MODES_TESTS_LOG")) return 2;
  set_log_sink([](LogLevel, const char *line) {
    std::fprintf(stderr, "%s\n", line);
    std::lock_guard<std::mutex> l(g_log_m);
    g_log.push_back(line);
  });
  run_cases(kCases, argc, argv);
  std::printf("%d checks, %d failed\n", g_checks, g_failed);
  return g_failed ? 1 : 0;
}
