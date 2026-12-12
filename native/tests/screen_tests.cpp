// kp_screen_tests: the screen's rules that need no GL (ctest: "screen"). Plain checks, as in radio_tests.cpp.
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <map>
#include <memory>
#include <string>
#include <thread>
#include <vector>

#include "latency.h"
#include "dvr_queue.h"
#include "dvr_preview.h"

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

static bool near(float a, double b) { return std::fabs(a - b) < 0.01; }

// Whole fields: a present each, the picture's top line taken a field before its bottom; the display shows each
// present 10 ms after it was handed over.
static void whole_fields() {
  LatencyMeter m;
  std::map<uint64_t, int64_t> shown;  // what the display says of each present
  const auto query = [&](uint64_t id) {
    const auto it = shown.find(id);
    return it == shown.end() ? LatencyMeter::kPending : it->second;
  };
  const double field = 1 / 59.94;
  for (int i = 1; i <= 60; i++) {
    const double t = 100 + i * field, bottom = t - 0.001, top = bottom - 0.015;
    // the compositor expects it up when it is
    m.presented({.t = t, .top_t = top, .bottom_t = bottom, .id = static_cast<uint64_t>(i), .expected = t + 0.010,
                 .posted = t - 0.002});
    m.poll(t, query);  // not shown yet
    shown[i] = static_cast<int64_t>(std::llround((t + 0.010) * 1e9));
  }
  m.poll(102, query);
  const LatencyStats s = m.take(102);
  CHECK(s.presents == 60 && s.shown == 60 && s.dropped == 0 && s.unknown == 0);
  CHECK(near(s.handed.top, 16.0) && near(s.handed.bottom, 1.0));
  CHECK(near(s.displayed.top, 26.0) && near(s.displayed.bottom, 11.0) && near(s.displayed_top_p95, 26.0));
  CHECK(near(s.expected.top, 26.0) && near(s.expected.bottom, 11.0) && near(s.render, 2.0));
  // a new window
  const LatencyStats e = m.take(103);
  CHECK(e.presents == 0 && e.displayed.top == 0 && near(e.seconds, 1.0));
}

// Strips: three presents per refresh, of which the display shows only the last (the others replaced before it
// latched them). The top line came in the first present of a refresh: it went up with the third.
static void replaced_presents_go_up_with_the_next() {
  LatencyMeter m;
  std::map<uint64_t, int64_t> shown;
  const auto query = [&](uint64_t id) { return shown.count(id) ? shown[id] : LatencyMeter::kPending; };
  m.presented({.t = 10.000, .top_t = 9.998, .id = 1});  // the top strip, its top line taken 2 ms before
  m.presented({.t = 10.002, .id = 2});
  m.presented({.t = 10.004, .bottom_t = 9.0035, .id = 3});  // ... and the bottom of an older picture
  shown[1] = LatencyMeter::kDropped;
  shown[2] = LatencyMeter::kDropped;
  m.poll(10.005, query);  // 3 still pending: 1 and 2 are counted as replaced, their lines wait for a present shown
  const LatencyStats w = m.take(10.005);
  CHECK(w.shown == 0 && w.dropped == 2 && w.displayed.top == 0);
  shown[3] = static_cast<int64_t>(10.012e9);
  m.poll(10.013, query);
  const LatencyStats s = m.take(10.013);
  CHECK(s.shown == 1 && s.dropped == 0);
  CHECK(near(s.displayed.top, 14.0));       // taken 9.998, up at 10.012
  CHECK(near(s.displayed.bottom, 1008.5));  // the bottom in present 3 itself
  // a present the display never says anything of is given up after a while, and the next one does not take its
  // lines
  m.presented({.t = 11.000, .top_t = 10.990, .id = 4});
  m.presented({.t = 11.002, .id = 5});
  shown[5] = static_cast<int64_t>(11.010e9);
  m.poll(11.003, query);
  CHECK(m.take(11.003).shown == 0);
  m.poll(11.000 + LatencyMeter::kGiveUpS + 0.01, query);
  const LatencyStats g = m.take(12);
  CHECK(g.unknown == 1 && g.shown == 1 && g.displayed.top == 0);
  // a present with no id (the display gives no times) is counted, and never waited for
  m.presented({.t = 12.5, .top_t = 12.49, .bottom_t = 12.495});
  m.poll(12.5, query);
  const LatencyStats n = m.take(13);
  CHECK(n.presents == 1 && n.shown == 0 && near(n.handed.top, 10.0));
}

// The window as the app reads it (the keys are RadioStatus.kt's PictureDelay), and as the log has it. Front-buffer
// drawing: two presents a second apart, each drawn 10 ms after its top line was taken and 6 ms after its bottom one,
// expected on the display 4 ms on; the display gives no times.
static void the_window_for_the_app_and_the_log() {
  LatencyMeter m;
  m.presented({.t = 5.010, .top_t = 5.000, .bottom_t = 5.004, .expected = 5.014});
  m.presented({.t = 5.510, .top_t = 5.500, .bottom_t = 5.504, .expected = 5.514});
  const LatencyStats s = m.take(6.010, 120, true);
  CHECK(s.refresh_hz == 120 && s.front && near(s.seconds, 1.0));
  const std::string json = latency_json(s);
  CHECK(json == "{\"presents_s\":2,\"shown_s\":0,\"queued_top_ms\":10.0,\"queued_bottom_ms\":6.0,\"shown_top_ms\":0.0,"
                "\"shown_bottom_ms\":0.0,\"shown_top_p95_ms\":0.0,\"expected_top_ms\":14.0,\"expected_bottom_ms\":10.0,"
                "\"refresh_hz\":120.0,\"front\":true}");
  if (g_failed) std::fprintf(stderr, "  %s\n", json.c_str());
  const std::string log = latency_log(s);
  CHECK(log.find("screen (front buffer: handed over = drawn on screen): 2 presents in 1.0 s") == 0);
  CHECK(log.find("display 120 Hz") != std::string::npos);
  CHECK(log.find("expected shown: top 14.0 ms, bottom 10.0 ms") != std::string::npos);
  // nothing in the window, the display not known: all noughts, and no front buffer
  const std::string none = latency_json(m.take(7));
  CHECK(none.find("\"presents_s\":0,") != std::string::npos);
  CHECK(none.find("\"refresh_hz\":0.0,\"front\":false}") != std::string::npos);
}

// The worker must receive the exact allocation the decoder drew into. Exercise the same swap
// on a full queue and across a strip boundary, with a reader holding its original picture.
static void dvr_stalled_and_partial_fields() {
  DvrQueue q(1, 2);
  FrameBuffers buffers{std::make_shared<std::vector<uint8_t>>(8, 0), {}};
  auto &frame = buffers.current;
  Frame f{frame->data(), 1, 2, 1, 2, {1, 2}, false, &buffers};
  q.offer(f);  // clip opened in the middle of a field
  CHECK(!q.front());
  f.y0 = 0;
  auto *first = frame->data();
  for (int i = 1; i <= 3; ++i) {
    f.data = frame->data();
    (*frame)[0] = uint8_t(i);
    q.offer(f);
    CHECK(frame->data() != f.data);
  }
  const auto *held = q.front();
  CHECK(held && held->rgbx->data() == first && (*held->rgbx)[0] == 1 && held->captured_ns == 2000000000);
  f.data = frame->data();
  q.offer(f);
  CHECK(q.dropped == 1 && f.data == frame->data());
  for (int i = 1; i <= 3; ++i) {
    CHECK(q.front() && (*q.front()->rgbx)[0] == i);
    q.release();
  }
  CHECK(!q.front());
  // Strip preview may ask for a full snapshot while only its top row is new.
  auto previous = std::make_shared<std::vector<uint8_t>>(8, 9);
  f.y1 = 1; f.previous = previous->data(); f.storage = nullptr;
  (*frame)[0] = 7; (*frame)[4] = 0;
  uint8_t snapshot[8]{};
  f.copy_rows(snapshot, 0, 2);
  CHECK(snapshot[0] == 7 && snapshot[4] == 9);
  q.offer(f);
  CHECK(!q.front());
  f.y0 = 1; f.y1 = 2; f.storage = &buffers;
  q.offer(f);
  CHECK(q.front() && q.front()->rgbx->data() == f.data);
  q.release();
  f.hdzero = true; f.height = 3;
  q.offer(f);
  CHECK(!q.changed);
  f.hdzero = false;
  q.offer(f);
  CHECK(q.changed);
}

static void dvr_preview_field_boundaries() {
  DvrPreviewRows rows;
  CHECK(!rows.post(2, 4, 4));  // clip opened between strips
  CHECK(!rows.post(0, 2, 4));
  CHECK(!rows.take().id);       // top strip shown before the field ended
  const auto first = rows.post(2, 4, 4);
  CHECK(first != 0);
  rows.post(0, 1, 4);
  rows.post(1, 2, 4);
  const auto split = rows.take();
  CHECK(split.id == first && split.overwritten == 2);
  const auto second = rows.post(2, 4, 4);
  const auto third = rows.post(0, 4, 4);
  CHECK(first < second && second < third);
  CHECK(rows.take().id == third && !rows.take().id);
  rows.post(0, 4, 4);
  rows.post(1, 2, 4);          // a gap makes this preview unsafe for reuse
  CHECK(!rows.take().id);
  rows.clear();
  CHECK(rows.post(0, 4, 4) > third);
}

// The input worker's sleep (DvrQueue::wait_until), with the reader on a thread of its own as on the phone: it runs
// its whole time when nothing comes, and an offer, a change of standard or wake() ends it. Each sleep here is a
// second long, so a reader that missed a wake would take a second over a picture: the bounds are far from that,
// whatever the machine's load.
static void dvr_reader_sleeps_until_offered() {
  using std::chrono::milliseconds;
  using Clock = std::chrono::steady_clock;
  DvrQueue q(1, 2);
  FrameBuffers buffers{std::make_shared<std::vector<uint8_t>>(8, 0), {}};
  Frame f{buffers.current->data(), 1, 2, 0, 2, {}, false, &buffers};
  auto t0 = Clock::now();
  q.wait_until(t0 + milliseconds(30));
  CHECK(Clock::now() - t0 >= milliseconds(30));

  std::atomic<int> got{0};
  std::atomic<bool> stop{false}, changed_seen{false};
  std::thread reader([&] {
    while (!stop.load()) {
      if (q.front()) {
        got++;
        q.release();
        continue;
      }
      if (q.changed.load(std::memory_order_acquire)) changed_seen = true;
      q.wait_until(Clock::now() + std::chrono::seconds(1));
    }
  });
  t0 = Clock::now();
  for (int i = 0; i < 20; i++) {  // a picture every 5 ms, each taken before the next: none dropped
    std::this_thread::sleep_for(milliseconds(5));
    f.data = buffers.current->data();
    q.offer(f);
    for (int k = 0; k < 400 && got.load() <= i; k++) std::this_thread::sleep_for(milliseconds(1));
  }
  const auto pictures = Clock::now() - t0;
  CHECK(got.load() == 20 && q.dropped == 0);
  CHECK(pictures < milliseconds(900));
  t0 = Clock::now();
  f.width = 2;  // another standard's picture
  q.offer(f);
  for (int k = 0; k < 900 && !changed_seen.load(); k++) std::this_thread::sleep_for(milliseconds(1));
  CHECK(changed_seen.load() && Clock::now() - t0 < milliseconds(900));
  std::this_thread::sleep_for(milliseconds(10));  // the reader asleep again
  t0 = Clock::now();
  stop = true;
  q.wake();
  reader.join();
  CHECK(Clock::now() - t0 < milliseconds(900));
}

int main() {
  dvr_preview_field_boundaries();
  dvr_stalled_and_partial_fields();
  dvr_reader_sleeps_until_offered();
  whole_fields();
  replaced_presents_go_up_with_the_next();
  the_window_for_the_app_and_the_log();
  std::fprintf(stderr, "kp_screen_tests: %d checks, %d failed\n", g_checks, g_failed);
  return g_failed ? 1 : 0;
}
