// kp_sync_levels_tests: the depth the sync levels learn, and what goes by it (sync_levels.h; ctest: "sync_levels.*"): by
// itself on lines made here (one with noise in its sync moves nothing, another transmitter's are learnt, the lock lost
// it is forgotten), the channel filter's width, and through the decoder a fade of a signal that comes by two ways, a
// deep sync that is weak from the start, short dips, and another transmitter. (Levels that jump and slide:
// decoder_tests.cpp.) What it shares with the decoder's other test programs is in decoder_tests.h.
//
//   kp_sync_levels_tests              every case; exits 1 if any fails
//   kp_sync_levels_tests NAME...      those cases alone (--list: their names), as ctest runs them: an entry a case
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <vector>

#include "cases.h"
#include "channel_filter.h"
#include "decoder_tests.h"
#include "log.h"
#include "rings.h"
#include "sync_levels.h"
#include "video.h"

// ---------------------------------------------------------------------------------------- the depth by itself

// Lines one after the other in a ring, blanking at 0 and each with a tip of its own, and the levels measured on them.
struct LinesBench {
  static constexpr int kLine = 1271;  // samples
  SampleRings R;
  SyncLevels levels{kFs, true};
  void lines(int n, float depth) {
    std::vector<float> line(kLine, 0.f);
    std::fill_n(line.begin(), static_cast<int>(4.7 * kUs), -depth);
    for (int i = 0; i < n; i++) {
      const double start = static_cast<double>(R.w);
      R.put_raw(line.data(), line.size());
      R.n = R.w;
      levels.measure(R, start);
    }
  }
};

// Once the depth is learnt, a line whose sync is not that deep moves nothing, neither the levels nor the depth: not a few
// of them, nor however many of any depth, as a fade's noise has them. So many in a row of one depth are another
// transmitter's: it is learnt, and the levels go to it.
static void a_line_of_another_depth_moves_nothing() {
  for (const float times : {0.6f, 1.4f}) {
    LinesBench b;
    b.levels.acquired(+1, -1.6f, 0);
    b.lines(100, 1.6f);
    CHECK(b.levels.learnt_depth() == 0);  // (the levels had settled for 36 lines)
    b.lines(100, 1.6f);
    CHECK(std::fabs(b.levels.learnt_depth() - 1.6f) < 0.01f);
    for (int spell = 0; spell < 5; spell++) {
      b.lines(40, 1.6f * times);
      CHECK(std::fabs(b.levels.learnt_depth() - 1.6f) < 0.01f && std::fabs(b.levels.tip + 1.6f) < 0.01f);
      b.lines(1, 1.6f);
    }
    for (int i = 0; i < 1000; i++) b.lines(1, 1.6f * (i % 20 == 0 ? 2.f : times));
    CHECK(std::fabs(b.levels.learnt_depth() - 1.6f) < 0.01f && std::fabs(b.levels.tip + 1.6f) < 0.01f);
    b.lines(600, 1.6f * times);
    CHECK(std::fabs(b.levels.learnt_depth() - 1.6f * times) < 0.01f && std::fabs(b.levels.tip + 1.6f * times) < 0.02f);
  }
}

// With the lock the depth is forgotten, whichever way the next one is made: the fold's says nothing of acquired(), and
// the lines of another transmitter were turned away for the depth of the one before.
static void the_depth_is_forgotten_with_the_lock() {
  LinesBench b;
  b.levels.acquired(+1, -1.6f, 0);
  b.lines(200, 1.6f);
  CHECK(b.levels.learnt_depth() > 0);
  b.levels.restart();
  CHECK(b.levels.learnt_depth() == 0);
  b.levels.set(-0.9f, 0);  // (Decoder::acquired_by_fold)
  b.lines(1, 1.0f);
  CHECK(b.levels.tip < -0.9f);
}

// ---------------------------------------------------------------------------------------- the channel filter's width

// How wide the channel filter is: by the depth clean lines have shown, however deep the levels read since; without one, by
// the deepest they have been. (After kepyur's test.)
static void a_clean_depth_sizes_the_filter() {
  for (const float ref : {1.15f, 0.f}) {
    ChannelFilter f(kFs, kFs, 0);
    float widest = 0;
    for (int i = 0; i < 100; i++) {
      f.steer({false, 5, kTip, kTip + 1.8f, ref}, 65536 / kFs);
      widest = std::max(widest, f.width());
    }
    CHECK(widest == (ref > 0 ? 7 : 11));
  }
}

// ---------------------------------------------------------------------------------------- through the decoder

// White noise on the samples from t0 to t1 (seconds), the stream's own power cnr dB over it.
static void add_noise(std::vector<cf> &x, double t0, double t1, double cnr, uint64_t seed) {
  double power = 0;
  for (const cf &v : x) power += std::norm(v);
  const double sd = std::sqrt(power / static_cast<double>(x.size()) / std::pow(10, cnr / 10) / 2);
  Noise noise{seed};
  const size_t end = std::min(x.size(), static_cast<size_t>(t1 * kFs));
  for (size_t i = static_cast<size_t>(t0 * kFs); i < end; i++) {
    const auto [r, q] = noise.normal2(sd);
    x[i] += cf(static_cast<float>(r), static_cast<float>(q));
  }
}

// A signal that comes by two ways, a wall's reflection 75 m longer and nearly as strong (0.85), which takes most of the
// carrier away where the blanking is, and leaves the sync tip and the picture. It fades into the noise for 0.6 s and is
// good again: its lines lock again at once, and stay, and all along the depth the channel filter goes by stays the
// transmitter's. (Before SyncLevels learnt the sync's depth the levels had gone after the noise by then, and the channel
// filter with them: 0.7 to 2.6 s without a picture, on a strong signal; with the carrier not followed, more than 4. And
// with the depth had over 64 lines alone, 3 s after the lesser fade.)
static void a_fade_by_two_ways_is_over_with_it() {
  constexpr double kAbove = 1.85, kNotch = -0.9, kStrength = 0.85, kFrom = 0.5, kTo = 1.1;
  constexpr size_t kLate = 5;  // samples, 50 ns each
  for (const Tv *tv : kBothTv) {
    Signal s = still_stripes(1.8, *tv);
    for (float &v : s.d) v = 0.8f * v + static_cast<float>(kNotch);  // the tip at -2.5 MHz, blanking in the notch
    std::vector<cf> clean = on_a_carrier(s, 99, kAbove);
    const double ph = M_PI + 2 * M_PI * (kAbove + kNotch) * 1e6 * static_cast<double>(kLate) / kFs;
    const cf way(static_cast<float>(kStrength * std::cos(ph)), static_cast<float>(kStrength * std::sin(ph)));
    for (size_t i = clean.size(); i-- > kLate;) clean[i] += way * clean[i - kLate];
    for (const double cnr : {-4.0, 0.0}) {
      std::vector<cf> x = clean;
      add_noise(x, 0, kFrom, 25, 1234567);
      add_noise(x, kFrom, kTo, cnr, 0x9e3779b97f4a7c15ull);
      add_noise(x, kTo, 9, 25, 7654321);
      for (const bool follow : {true, false}) {
        FrontEnd fe(kFs, kAbove * 1e6, [](const Frame &) {}, DecoderOpts{},
                    PictureOpts{.comb = true, .noise_filter = true, .follow_carrier = follow});
        Demodulated d;
        float in_fade = 1, after = 1;  // the fewest lines locked
        float before = 0, off = 0;     // the depth the filter goes by: ahead of the fade, and at most so far off it later
        for (size_t at = 0; at < x.size(); at += 4096) {
          fe.demod(x.data() + at, std::min<size_t>(4096, x.size() - at), d);
          fe.decode(d);
          const DecoderStats st = fe.stats();
          const double t = static_cast<double>(at) / kFs;
          const float lock = st.acquiring ? 0 : st.lock_recent;
          if (t > kFrom && t < kTo) in_fade = std::min(in_fade, lock);
          if (t > kTo + 0.2) after = std::min(after, lock);
          if (t < kFrom) before = st.depth_ref;
          else off = std::max(off, std::fabs(st.depth_ref - before));
        }
        const bool ok = in_fade < 0.8f && after > 0.9f && before > 1 && off < 0.05f * before;
        CHECK(ok);
        if (shown(ok))
          std::fprintf(stderr, "  %s, down to %.0f dB, the carrier %s: %.2f of the lines locked at the least in the fade, %.2f "
                       "from 0.2 s after it on; the depth %.2f MHz ahead of it, then at most %.2f off that\n", tv->std.name,
                       cnr, follow ? "followed" : "not followed", in_fade, after, before, off);
      }
    }
  }
}

// A signal weak from the start, its sync as deep as any transmitter's (2.3 MHz: the tip 4.3 under the carrier): its lines
// lie where the clean signal's do. While nothing is known of the depth the filter is as wide as for that one
// (ChannelFilter::steer): through 8 MHz every line was drawn beside its place.
static void a_deep_sync_weak_from_the_start_is_in_its_place() {
  Signal s = moving_stripes(1.2);
  for (float &v : s.d) v = 1.15f * v - 2.f;
  const std::vector<cf> clean = on_a_carrier(s, 99, 0);
  std::vector<cf> x = clean;
  add_noise(x, 0, 9, -8, 0x9e3779b97f4a7c15ull);
  FrontEnd weak(kFs, 0, [](const Frame &) {}, DecoderOpts{}, PictureOpts{.follow_carrier = true});
  FrontEnd good(kFs, 0, [](const Frame &) {}, DecoderOpts{}, PictureOpts{});
  Demodulated d;
  int blocks = 0, beside = 0;
  for (size_t at = 0; at < x.size(); at += 4096) {
    const size_t n = std::min<size_t>(4096, x.size() - at);
    weak.demod(x.data() + at, n, d);
    weak.decode(d);
    good.demod(clean.data() + at, n, d);
    good.decode(d);
    if (static_cast<double>(at) < 0.6 * kFs) continue;
    const DecoderStats w = weak.stats(), g = good.stats();
    blocks++;
    beside += w.acquiring || std::fabs(std::remainder(w.grid - g.grid, kT)) > 2 * kUs;
  }
  const bool ok = blocks > 1000 && beside * 20 < blocks;
  CHECK(ok);
  if (shown(ok))
    std::fprintf(stderr, "  the lines over 2 us beside their place in %d of %d blocks, the filter %.0f MHz wide\n", beside,
                 blocks, weak.stats().filter_mhz);
}

// A transmitter whose levels slide with its picture (decoder_tests.h: sliding), gone for 3 ms now and then: a line's sync
// is then half noise, and the levels must not go after it. A level grey field keeps its brightness, but for a few rows.
// (kepyur's test.)
static void short_dips_leave_the_brightness() {
  const PictureOpts app{.comb = true, .hold_frames = 2, .noise_filter = true, .follow_carrier = true};
  const double above = 1.5;
  for (const Tv *tv : kBothTv) {
    const Signal s = moved(video(1.5, on_the_grid, nullptr, *tv), sliding(0.85 * (kBlank - kTip)));
    const std::vector<cf> fine = on_a_carrier(s, 99, above), weak = on_a_carrier(s, -6, above);
    std::vector<cf> x = fine;
    for (size_t i = static_cast<size_t>(0.3 * kFs); i < x.size(); i++)
      if (std::fmod(static_cast<double>(i) / kFs, 0.0231) < 0.003) x[i] = weak[i];
    const auto row = [](const Picture &p, size_t y) {
      int sum = 0;
      for (size_t c = 100; c < 620; c++) sum += p.px[4 * (y * 720 + c) + 1];
      return sum / 520;
    };
    const Watched w = watch(x, above, {}, app), still = watch(fine, above, {}, app);
    CHECK(!still.pics.empty());
    if (still.pics.empty()) return;
    const int grey = row(still.pics.back(), 240);
    size_t off = 0, rows = 0;
    for (const Picture &p : w.pics)
      for (size_t y = 20; y < 460; y++, rows++) off += std::abs(row(p, y) - grey) > 30;
    const bool ok = rows > 20000 && off * 100 < rows && w.st.losses == 0;
    CHECK(ok);
    if (shown(ok))
      std::fprintf(stderr, "  %s: %.2f %% of the rows in a brightness that is not theirs, %llu losses\n", tv->std.name,
                   100.0 * static_cast<double>(off) / static_cast<double>(rows), (unsigned long long)w.st.losses);
  }
}

// A signal whose sync depth changes for good, its picture with it (another transmitter on the channel, without a gap): the
// depth is learnt anew (SyncLevels::measure), and the grey is what it was half a second later. (kepyur's test.)
static void another_sync_depth_is_learnt() {
  const double above = 1.5;
  for (const Tv *tv : kBothTv)
    for (const float times : {0.6f, 1.5f}) {
      Signal s = video(1.0, on_the_grid, nullptr, *tv);
      for (size_t i = s.d.size() / 2; i < s.d.size(); i++) s.d[i] *= times;
      const Watched w = watch(on_a_carrier(s, 99, above), above, {}, PictureOpts{.comb = true, .follow_carrier = true});
      const auto grey = [](const Picture &p) { return static_cast<int>(p.px[4 * (240 * 720 + 360) + 1]); };
      CHECK(w.pics.size() > 40);
      if (w.pics.size() <= 40) return;
      const int before = grey(w.pics[15]), after = grey(w.pics.back());
      const bool ok = std::abs(after - before) <= 4;
      CHECK(ok);
      if (shown(ok))
        std::fprintf(stderr, "  %s, the depth times %.1f: a grey of %d, and then %d\n", tv->std.name, times, before, after);
    }
}

// Every case, in the order they are run in (cases.h; ctest has an entry for each: native/tests/dsp.cmake).
static const TestCase kCases[] = {
    KP_CASE(a_line_of_another_depth_moves_nothing),
    KP_CASE(the_depth_is_forgotten_with_the_lock),
    KP_CASE(a_clean_depth_sizes_the_filter),
    KP_CASE(a_fade_by_two_ways_is_over_with_it),
    KP_CASE(a_deep_sync_weak_from_the_start_is_in_its_place),
    KP_CASE(short_dips_leave_the_brightness),
    KP_CASE(another_sync_depth_is_learnt),
};

int main(int argc, char **argv) {
  if (std::getenv("KP_TEST_DEBUG")) set_log_debug(true);
  run_cases(kCases, argc, argv);
  std::printf("%d checks, %d failed\n", g_checks, g_failed);
  return g_failed ? 1 : 0;
}
