// The same moving signal through the decoder's two delivery modes, and the strips that arrive during an upload.
#include "decoder_tests.h"
#include "../render/dvr_queue.h"
#include "../render/field_delivery.h"
#include "../render/field_pacing.h"
#include "../render/handover.h"
#include "../render/refresh_gate.h"

// A replacement can arrive after Screen releases its lock but before the strip wait begins.
static void cancelled_strip() {
  RefreshGate gate;
  const auto old = gate.ticket();
  gate.reset();
  gate.pulse();
  using Result = RefreshGate::Result;
  CHECK(gate.takeStrip(old, {}, 0) == Result::Cancelled);
  CHECK(gate.takeStrip(gate.ticket(), {}, 0) == Result::Pulse);
  CHECK(gate.takeStrip(gate.ticket(), {}, 0) == Result::Timeout);
}

// A failed resize can swap the card even though the decoder supplied fresh rows.
static void card_swap() {
  RefreshGate gate;
  gate.published({1., 1.}, false, false);
  CHECK(!gate.recentVideo(1.01) && !gate.stalled(1.01) && gate.stalled(1.11));
  gate.published({1., 1.}, false, true);
  const PictureAge next{1.08, 1.08};
  gate.published(next, false, false);
  CHECK(!gate.stalled(1.09) && gate.stalled(1.11));

  // A surface redraw can recover the same picture without another post.
  gate.published(next, false, true);
  CHECK(!gate.stalled(1.12) && gate.recentVideo(1.12));
  gate.published({}, false, false);
  CHECK(!gate.stalled(1.20) && !gate.recentVideo(1.20));

  // The first returning field has already expired by the time the surface is restored.
  gate.published({2., 2.}, true, false);
  gate.published({2.15, 2.15}, false, false);
  CHECK(gate.stalled(2.16) && !gate.recentVideo(2.16));
  // A partial redraw after surface loss has no resumed flag and cannot clear the warning.
  gate.published({2.16, 0., 1}, false, true);
  CHECK(gate.stalled(2.16));
  gate.published({2.17, 2.17}, true, true);
  CHECK(!gate.stalled(2.18) && gate.recentVideo(2.18));
}

// Signal reports the handoff of timed rows. A redraw or an untimed strip cannot supply a sample time.
static void signal_delay() {
  LatencyMeter meter;
  NewLines lines{1., 0., {1., 1.008}};
  lines.add({0., 1.015, {1.012}});
  meter.presented(1.020, lines);
  meter.presented(1.030, {});
  const auto stats = meter.take(2.020, 120);
  CHECK(stats.presents == 2 && stats.seconds == 1 && stats.refresh_hz == 120);
  CHECK(stats.handed.top == 20 && stats.handed.bottom == 5 && stats.handed.slow == 20);
  const auto json = latency_json(stats);
  CHECK(json.find("\"queued_slow_ms\":20.0") != std::string::npos);
  CHECK(json.find("\"shown_s\":0") != std::string::npos && json.find("\"front\":false") != std::string::npos);
  const auto empty = meter.take(3.020, 120);
  CHECK(!empty.presents && !empty.handed.top && !empty.handed.bottom && !empty.handed.slow);
}

// The renderer can alternate upload buffers while only part of the raster is being refreshed.
static void partial_recovery() {
  constexpr int w = 4, h = 6, stride = w * 4;
  std::vector<uint8_t> pixels(stride * h);
  PictureHandover q;
  TakenPicture t;
  auto send = [&](int lo, int hi, uint8_t value, double now) {
    std::fill(pixels.begin(), pixels.end(), value);
    q.post({pixels.data(), w, h, lo, hi}, now);
    q.take_for_upload(t);
  };
  send(0, h, 1, 1.);
  send(0, 2, 2, 1.06);
  send(2, 4, 3, 1.11);
  CHECK(t.age.missing == 2 && t.age.coverage == 1.06 && t.came.rows.all(h));
  CHECK(t.rgbx[0] == 2 && t.rgbx[2 * stride] == 3 && t.rgbx[4 * stride] == 0);
  q.take(t);  // Reconstruct a new surface without another decoder callback.
  CHECK(t.rgbx.back() == 0 && t.age.missing == 2);
  q.interrupt();
  send(4, h, 4, 1.12);
  CHECK(t.came.resumed && t.age.missing == 4 && t.copies.count == 0);
  CHECK(t.rgbx[0] == 0 && t.rgbx[2 * stride] == 0 && t.rgbx.back() == 4);
}

static void pacing_inputs() {
  const int h = kNtsc.window.frame_lines();
  std::vector<uint8_t> pixels(kPictureWidth * h * 4);
  PictureHandover q;
  TakenPicture t;
  const Frame field{pixels.data(), kPictureWidth, h, 0, h, {1., 1.015}};
  q.post(field, 1.016);
  q.take_for_upload(t);
  CHECK(field_sample(t, 120, 1.017) == 1.015 && field_sample(t, 90, 1.017) == 0);
  q.post(field, 1.018);
  q.post({pixels.data(), kPictureWidth, h, 0, 64}, 1.019);
  q.take_for_upload(t);
  CHECK(t.came.lines.parts.size() == 1 && field_sample(t, 120, 1.020) == 0);
  q.post(field, 1.150);
  q.take_for_upload(t);
  CHECK(t.came.resumed && field_sample(t, 120, 1.151) == 0);
}

static void pickup_tests() {
  // Check every NTSC band in both parities. Fill the previous picture,
  // transfer the prefix, then post one more band during that upload.
  constexpr int w = 720, h = 484, stride = w * 4;
  std::vector<uint8_t> pixels(stride * h);
  for (const int offset : {0, 1}) {
    for (int index = 0; index < 8; ++index) {
      PictureHandover q;
      TakenPicture t;
      const int lo = index ? index * 64 + offset : 0;
      const int hi = std::min((index + 1) * 64 + offset, h);
      auto post = [&](int a, int b, uint8_t value, double now) {
        std::fill(pixels.begin(), pixels.end(), value);
        return q.post({pixels.data(), w, h, a, b, {now - .002, now - .001}}, now);
      };
      post(0, h, 1, 1.);
      q.take_for_upload(t);
      if (lo)
        post(0, lo, 2, 1.010);
      else {
        post(0, 448, 1, 1.005);
        q.take_for_upload(t);
        post(448, h, 1, 1.010);
      }
      q.take_for_upload(t);
      const auto id = post(lo, hi, 3, 1.012);
      std::fill(pixels.begin(), pixels.end(), 0);  // decoder has reclaimed the storage
      ChangedRows due;
      due.add({lo, hi}, h);
      CHECK(q.take_due_strip(t, {}, {}).empty());
      CHECK(q.take_due_strip(t, due, due).empty());
      const Rows r = q.take_due_strip(t, {}, due);
      CHECK(r.lo == lo && r.hi == hi);
      CHECK(q.take_due_strip(t, {}, due).empty());
      CHECK(!q.came().rows.any() && t.age.missing == 0 && t.age.last == 1.012);
      CHECK(t.came.lines.parts.size() == 2 && t.came.newest_t > 1.010);
      CHECK(t.rgbx[lo * stride] == 3 && t.rgbx[hi * stride - 1] == 3);
      if (hi == h) {
        CHECK(id && t.copies.count == 1 && t.copies.lines[0].id == id && t.copies.lines[0].lo == 0 &&
              t.copies.lines[0].hi == h);
      }
      q.take(t);
      bool intact = true;
      for (int y = 0; y < h; ++y) {
        const int expected = y < lo ? 2 : y < hi ? 3 : 1;
        intact &= t.rgbx[y * stride] == expected && t.rgbx[(y + 1) * stride - 1] == expected;
      }
      CHECK(intact);
    }
  }
  // Leave the next strip pending after an interruption, a long gap, a second post or a conflicting DVR copy.
  for (int which = 0; which < 4; ++which) {
    PictureHandover q;
    TakenPicture t;
    auto post = [&](int lo, int hi, double now) {
      q.post({pixels.data(), w, h, lo, hi, {now - .002, now - .001}}, now);
    };
    post(0, h, 1.);
    q.take_for_upload(t);
    post(0, 64, 1.010);
    q.take_for_upload(t);
    if (which == 0) q.interrupt();
    post(64, 128, which == 1 ? 1.25 : 1.012);
    if (which == 2) post(128, 192, 1.014);
    if (which == 3) t.copies = {{{99, 64, 484}}, 1};
    ChangedRows due;
    due.add({64, 192}, h);
    CHECK(q.take_due_strip(t, {}, due).empty());
    CHECK(q.came().rows.any());
  }
}

// Changing when the decoder hands over its rows must change neither a pixel nor a sample time of the finished field.
static void same_as_whole_fields() {
  for (const auto *tv : kBothTv) {
    const Signal s = moving_stripes(.32, *tv);
    PictureOpts p{};
    p.comb = p.smooth_lines = true;
    const auto reference = frames_of(s, p);
    CHECK(reference.size() > 6);
    p.strips = true;
    FieldDelivery delivery;
    size_t n = 0;
    FrontEnd fe(
        kFs, 0,
        [&](const Frame &f) {
          const auto id = delivery.post(f, false, [&](const Frame &whole) -> uint64_t {
            CHECK(whole.y0 == 0 && whole.finished() && !whole.rest && whole.data == f.data);
            if (n >= reference.size()) return 0;
            const auto &expected = reference[n++];
            CHECK(expected.px.size() == size_t(whole.width) * whole.height * 4 &&
                  std::equal(expected.px.begin(), expected.px.end(), whole.data));
            CHECK(expected.times.t_first == whole.times.t_first && expected.times.t_last == whole.times.t_last);
            return n;
          });
          CHECK(f.finished() ? id == n && id != 0 : id == 0);
        },
        {}, p);
    feed(fe, s, [](size_t) {});
    CHECK(n == reference.size());
  }
}

static void delivery_switches() {
  const int h = kNtsc.window.frame_lines();
  FieldDelivery delivery;
  int calls = 0;
  Frame seen{};
  auto show = [&](const Frame &f) -> uint64_t {
    seen = f;
    return ++calls;
  };
  const Frame top{nullptr, 720, h, 0, 64, {1, 2}}, tail{nullptr, 720, h, 64, h, {3, 4}};
  CHECK(delivery.post(top, false, show) == 0);
  CHECK(delivery.post(tail, true, show) == 1);
  CHECK(seen.y0 == 0 && seen.times.t_first == 1 && seen.times.t_last == 4);
  CHECK(delivery.post(top, true, show) == 2);
  CHECK(delivery.post(tail, false, show) == 3 && seen.y0 == 64);
  CHECK(delivery.post(top, false, show) == 0);  // abandoned by re-acquisition
  CHECK(delivery.post({nullptr, 720, h, 0, 64, {5, 6}}, false, show) == 0);
  CHECK(delivery.post({nullptr, 720, h, 64, h, {}}, false, show) == 4);
  CHECK(seen.times.t_first == 5 && seen.times.t_last == 6);
  CHECK(delivery.post({nullptr, 720, 540, 0, 64, {}}, false, show) == 5 && seen.y1 == 64);
}

// Codec setup may retry after closing the first surface. No queued picture may survive it.
static void recording_retry() {
  constexpr int w = 4, h = 4;
  DvrQueue q(w, h);
  PictureBuffer pixels = std::make_shared<std::vector<uint8_t>>(w * h * 4);
  for (int attempt = 0; attempt < 2; ++attempt) {
    CHECK(!q.front() && !q.waiting());
    const bool ready = q.prepare();
    CHECK(ready);
    if (!ready) return;
    std::weak_ptr<std::vector<uint8_t>> original = pixels;
    for (int id = 1; id <= 5; ++id)
      q.keep({pixels->data(), w, h, 0, h, {0.9, 1.0}}, pixels, id);
    CHECK(q.waiting() == 4 && q.dropped.load() == unsigned(attempt + 1));
    CHECK(q.front() && q.front()->captured_ns == 1000000000 && q.front()->shown_id == 1);
    q.release();
    CHECK(q.waiting() == 3);
    q.discard();
    CHECK(original.expired() && !q.front() && !q.waiting());
  }
}

int main() {
  recording_retry();
  cancelled_strip();
  card_swap();
  signal_delay();
  partial_recovery();
  pacing_inputs();
  pickup_tests();
  delivery_switches();
  same_as_whole_fields();
  std::printf("%d checks, %d failed\n", g_checks, g_failed);
  return g_failed ? 1 : 0;
}
