// kp_unfold_tests: a USB 2 link's folded 5 MS/s stream unfolded (unfold.h; ctest: "unfold.*"): that every sample gets its
// own multiple of 5 MHz back, on both standards, with noise, in an OSD's strokes and over samples lost, and that noise by
// itself is not taken for lines. The signals are decoder_tests.h's, at 20 MS/s, of which the stream is every fourth
// sample: what is right is known for each.
//
//   kp_unfold_tests              every case; exits 1 if any fails
//   kp_unfold_tests NAME...      those cases alone (--list: their names), as ctest runs them: an entry a case
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

#include "cases.h"
#include "decoder_tests.h"
#include "unfold.h"

constexpr int kUp = Unfolder::kUp;

struct Folded {
  std::vector<cf> x;        // the stream, 5 MS/s
  std::vector<float> true_;  // the frequency each of its samples ends, MHz
};
// s on a carrier `off` MHz from the stream's centre, cnr dB over the noise in 20 MHz (99: none), every fourth sample.
static Folded folded(const Signal &s, double off, double cnr) {
  Folded f;
  Noise noise{99};
  const double sd = cnr < 90 ? 1000 * std::sqrt(std::pow(10, -cnr / 10) / 2) : 0;
  double ph = 0, sum = 0;
  for (size_t i = 0; i < s.d.size(); i++) {
    ph = std::remainder(ph + 2 * M_PI * (s.d[i] + off) * 1e6 / kFs, 2 * M_PI);
    sum += s.d[i] + off;
    if (i % kUp) continue;
    const auto [a, b] = noise.normal2(sd);
    f.x.push_back(cf(static_cast<float>(1000 * std::cos(ph) + a), static_cast<float>(1000 * std::sin(ph) + b)));
    f.true_.push_back(static_cast<float>(sum / kUp));
    sum = 0;
  }
  return f;
}
// s as a camera and a transmitter pass it: 6 dB down at 5 MHz.
static Signal soft(Signal s) {
  float before = s.d[0];
  for (size_t i = 0; i + 1 < s.d.size(); i++) before = std::exchange(s.d[i], (before + 2 * s.d[i] + s.d[i + 1]) / 4);
  return s;
}
// A picture of all there is between black and white, up and down again in steps of 0.9 MHz, moving sideways down the
// picture; sync 2.2 MHz deep.
static Signal steps(double seconds, const Tv &tv) {
  Signal s = video(seconds, on_the_grid, [&](Signal &g, int64_t line, double start) {
    const double shift = static_cast<double>(line % 40) * 0.05;
    for (int k = 0; k < 12; k++) {
      const float level = -0.2f + 0.866f * static_cast<float>(6 - std::abs(static_cast<int>((k + line / 40) % 12) - 6));
      g.put(start + (11 + 4 * k + shift) * kUs, start + (15 + 4 * k + shift) * kUs, level);
    }
  }, tv, Edges::exact);
  for (float &d : s.d) d = d < 0 && d < -1 ? d * 1.1f : d;  // (the tip from -2 to -2.2)
  return soft(std::move(s));
}

struct Out {
  std::vector<float> d;
  std::vector<Demodulated::Stretch> holes;
  Unfolder::Status st;
};
static Out unfold(const std::vector<cf> &x, double off = 1.9, size_t block = 8192) {
  Out o;
  Unfolder u(off + 1.2);  // (these signals' tip is 2 MHz under their middle)
  for (size_t i = 0; i < x.size(); i += block) u.push(&x[i], std::min(block, x.size() - i), 0, o.d, o.holes);
  o.st = u.status();
  return o;
}
// The share of the samples from `from` on that came out at another multiple than their own, percent. (out: of the stream
// sample at's; only(truth): the samples that count.)
template <class Only>
static double wrong(const std::vector<float> &out, const Folded &f, size_t from, Only only) {
  size_t all = 0, bad = 0;
  for (size_t k = from; (k + Unfolder::kDelay) * kUp < out.size() && k < f.true_.size(); k++) {
    if (!only(f.true_[k])) continue;
    all++;
    bad += std::fabs(out[(k + Unfolder::kDelay) * kUp] - f.true_[k]) > 2.5;
  }
  return all ? 100.0 * static_cast<double>(bad) / static_cast<double>(all) : 100;
}
static bool any(float) { return true; }

// Both standards, wherever the carrier lies in the stream: found within 40 ms, and next to nothing wrong after that but
// the last line or two of a field, which are taken for the field sync's (0.3 % of the lines each).
static void every_level_comes_back() {
  for (const Tv *tv : kBothTv)
    for (const double off : {-2.5, -0.7, 0.0, 1.9}) {
      const Folded f = folded(steps(0.3, *tv), off, 99);
      const Out o = unfold(f.x, off);
      const double w = wrong(o.d, f, 200000, any);
      const bool ok = o.st.locked && o.st.found == 1 && w < 1 && std::fabs(o.st.period / 5 - tv->line_us) < 0.01 &&
                      std::fabs(o.st.tip - (off - 2.2)) < 0.1 && o.d.size() == f.x.size() * kUp;
      if (shown(ok))
        std::printf("%s, carrier %+.1f MHz: wrong %.3f %%, line %.3f us, tip %.2f, found %llu\n", tv->std.name, off, w,
                    o.st.period / 5, o.st.tip, static_cast<unsigned long long>(o.st.found));
      CHECK(ok);
    }
}

// With noise: 14 dB over it in 20 MHz, and 9, where the FM threshold is near.
static void noise_costs_few() {
  for (const Tv *tv : kBothTv)
    for (const auto &[cnr, most] : {std::pair{14.0, 1.0}, std::pair{9.0, 8.0}}) {
      const Folded f = folded(steps(0.3, *tv), 1.9, cnr);
      const Out o = unfold(f.x);
      const double w = wrong(o.d, f, 200000, any);
      const bool ok = o.st.locked && w < most;
      if (shown(ok)) std::printf("%s, %.0f dB: wrong %.2f %%\n", tv->std.name, cnr, w);
      CHECK(ok);
    }
}

// An OSD's strokes: 0.3 us of white 4.4 MHz over black, black either side, on a grey picture.
static void an_osds_strokes_stay_white() {
  for (const Tv *tv : kBothTv) {
    const Signal s = [&] {
      Signal g = video(0.3, on_the_grid, [&](Signal &q, int64_t line, double start) {
        for (int k = 0; k < 20; k++) {
          const double at = start + (12 + 2.37 * k + 0.013 * static_cast<double>(line % 7)) * kUs;
          q.put(at - 0.15 * kUs, at + 0.45 * kUs, 0.05f);
          q.put(at, at + 0.3 * kUs, 4.4f);
        }
      }, *tv, Edges::exact);
      return soft(std::move(g));
    }();
    const Folded f = folded(s, 1.9, 20);
    const Out o = unfold(f.x);
    const double w = wrong(o.d, f, 200000, [](float t) { return t - 1.9f > 3.6f; });
    const bool ok = w < 20;
    if (shown(ok)) std::printf("%s: %.1f %% of the strokes' samples dark\n", tv->std.name, w);
    CHECK(ok);
  }
}

// A long dark stretch a little under black is not taken for white (as it was on real pictures, in patches), nor the white
// beside it for black. (4.5 MHz apart: at 5 the two are one and the same in the stream, and nothing can tell them.)
static void under_black_stays_black() {
  const Signal s = soft(video(0.3, on_the_grid, [](Signal &q, int64_t, double start) {
    q.put(start + 10 * kUs, start + 30 * kUs, -0.3f);
    q.put(start + 30 * kUs, start + 62 * kUs, 4.2f);
  }, kNtscTv, Edges::exact));
  const Folded f = folded(s, 1.9, 99);
  const double w = wrong(unfold(f.x).d, f, 200000, any);
  if (shown(w < 1)) std::printf("wrong %.3f %%\n", w);
  CHECK(w < 1);
}

// A transmitter whose whole signal moves with the picture's brightness (its video input is AC-coupled), or once a field: on
// USB 3 the decoder follows its levels line by line, and here it is the unfolder that has to, for the multiples go by them.
// (By the average of the lines before, the lock was at 0.4 to 0.95 with these, and real recordings had dark bands across them.)
// The lines come out all at one level, with nothing left for the decoder to follow.
struct Move {
  const char *name;
  double (*by)(double, double);  // MHz, by the seconds into a field and its length
};
static constexpr Move kMoves[] = {
    {"up at each field", [](double t, double) { return 1.7 * std::exp(-t / 4e-3); }},
    {"down at each field", [](double t, double) { return -1.7 * std::exp(-t / 4e-3); }},
    {"slides", [](double t, double field) { return -1.9 * (t < 0.45 * field ? t / field / 0.45 : (1 - t / field) / 0.55); }},
};
static Folded moving(const Tv &tv, const Move &m, double cnr) {
  const double field = tv.line_us * 1e-6 * tv.per_field / 2, pulses = tv.line_us * 1e-6 * (tv.eq + tv.broad / 2.0);
  return folded(moved(steps(0.8, tv), [&](double t) { return m.by(std::fmod(t + field - pulses, field), field); }), 1.9, cnr);
}
static void levels_that_move() {
  for (const Tv *tv : kBothTv)
    for (const Move &m : kMoves)
      for (const double cnr : {25.0, 12.0}) {
        const Folded f = moving(*tv, m, cnr);
        size_t frames = 0;
        FrontEnd fe(Unfolder::kFs, 1.9e6, [&](const Frame &fr) { frames += fr.finished(); });
        for (size_t i = 0; i < f.x.size(); i += 8192) fe.feed(&f.x[i], std::min<size_t>(8192, f.x.size() - i));
        const DecoderStats st = fe.stats();
        const bool ok = !st.acquiring && st.lock_recent > 0.95f && st.losses == 0 && st.rephases == 0 && st.level_jumps < 5 &&
                        static_cast<double>(frames) > tv->fields(0.8 - 0.2);
        if (shown(ok))
          std::printf("%s, %s, %.0f dB: %zu frames, lock %.2f, %llu losses, %llu re-phases, %llu level jumps\n", tv->std.name,
                      m.name, cnr, frames, st.lock_recent, static_cast<unsigned long long>(st.losses),
                      static_cast<unsigned long long>(st.rephases), static_cast<unsigned long long>(st.level_jumps));
        CHECK(ok);
      }
}

// The same over a link that has time for every second bank only (a Galaxy A72's: 2.0 ms a bank, and one comes every 1.6). The
// lines that do come are drawn as ever, and the rest keep the picture before: no bars of black at the banks' ends. (What is
// lost was averaged in as samples of nothing.)
static void every_second_bank_lost() {
  constexpr size_t kBank = 8192;
  for (const Tv *tv : kBothTv)
    for (const Move &m : kMoves) {
      const Folded f = moving(*tv, m, 25);
      size_t frames = 0, black = 0;
      FrontEnd fe(Unfolder::kFs, 1.9e6, [&](const Frame &fr) {
        if (!fr.finished() || ++frames <= 20) return;  // (a row waits up to ten fields for its first line)
        for (int y = 4; y < fr.height - 4; y++) {  // (the picture is as bright in every line)
          const uint8_t *row = fr.data + static_cast<size_t>(y) * fr.width * 4;
          double sum = 0;
          for (int x = 0; x < fr.width; x++) sum += row[4 * x + 1];
          black += sum < 40.0 * fr.width;
        }
      });
      Demodulated b;
      for (size_t k = 0; (k + 1) * kBank <= f.x.size(); k += 2) {
        fe.demod(&f.x[k * kBank], kBank, b, {.lost = k ? kBank * kUp : 0});
        fe.decode(b);
      }
      const DecoderStats st = fe.stats();
      const bool ok = st.picture() && st.lock_recent > 0.95f && st.losses == 0 && st.rephases == 0 && st.level_jumps < 5 &&
                      static_cast<double>(frames) > tv->fields(0.8 - 0.25) && black == 0;
      if (shown(ok))
        std::printf("%s, %s: %zu frames, %zu black rows, lock %.2f, %llu losses, %llu re-phases, %llu level jumps\n",
                    tv->std.name, m.name, frames, black, st.lock_recent, static_cast<unsigned long long>(st.losses),
                    static_cast<unsigned long long>(st.rephases), static_cast<unsigned long long>(st.level_jumps));
      CHECK(ok);
    }
}

// The lines elsewhere from one moment on, as after a switch of cameras, with or without a bare carrier between: they are
// looked for anew. (Where a smooth picture has the porch's place it is as level as a broad pulse. So all lines were taken for
// the field sync's, which the lines are not followed by, and the wrong place was kept for good.)
static void lines_elsewhere_are_found() {
  for (const Tv *tv : kBothTv)
    for (const double carrier_s : {0.0, 0.1})
      for (const double off_us : {17.0, 40.0}) {
        const auto smooth = [&](double seconds) {  // (brighter from left to right)
          return soft(video(seconds, on_the_grid, [](Signal &g, int64_t, double start) {
            for (int k = 0; k < 50; k++) g.put(start + (11 + k) * kUs, start + (12 + k) * kUs, 0.8f + 0.056f * static_cast<float>(k));
          }, *tv, Edges::exact));
        };
        Signal s = smooth(0.2);
        s.d.insert(s.d.end(), static_cast<size_t>(carrier_s * kFs + off_us * kUs), kGrey);
        const size_t again = s.d.size() / kUp;
        const Signal after = smooth(0.3);
        s.d.insert(s.d.end(), after.d.begin(), after.d.end());
        const Folded f = folded(s, 1.9, 25);
        const Out o = unfold(f.x);
        const double w = wrong(o.d, f, again + static_cast<size_t>(0.1 * Unfolder::kFs), any);
        const bool ok = o.st.locked && o.st.found == 2 && w < 1;
        if (shown(ok))
          std::printf("%s, %.0f us off after %.1f s of carrier: found %llu, wrong %.1f %%\n", tv->std.name, off_us, carrier_s,
                      static_cast<unsigned long long>(o.st.found), w);
        CHECK(ok);
      }
}

// Noise by itself, and a bare carrier in it, are no lines.
static void no_lines_where_there_are_none() {
  Noise noise{5};
  for (const double carrier : {0.0, 500.0}) {
    std::vector<cf> x(5000000);
    double ph = 0;
    for (cf &z : x) {
      const auto [a, b] = noise.normal2(300);
      ph = std::remainder(ph + 0.7, 2 * M_PI);
      z = cf(static_cast<float>(a + carrier * std::cos(ph)), static_cast<float>(b + carrier * std::sin(ph)));
    }
    const Out o = unfold(x);
    if (shown(o.st.found == 0))
      std::printf("found %llu times in %llu looks\n", static_cast<unsigned long long>(o.st.found),
                  static_cast<unsigned long long>(o.st.surveys));
    CHECK(o.st.found == 0 && !o.st.locked && o.st.surveys > 50);
  }
}

// It comes out the same however the stream is cut into blocks.
static void the_blocks_do_not_matter() {
  const Folded f = folded(steps(0.15, kNtscTv), 1.9, 20);
  const Out a = unfold(f.x, 1.9, 8192), b = unfold(f.x, 1.9, 8192 * 3);
  // (a choice between near equals may fall the other way: the lines are first found at another moment)
  size_t off = 0, all = 0;
  for (size_t i = 200000 * kUp; i < std::min(a.d.size(), b.d.size()); i++, all++) off += std::fabs(a.d[i] - b.d[i]) > 2.5f;
  const bool ok = a.d.size() == b.d.size() && all > 1000000 && static_cast<double>(off) < 0.001 * static_cast<double>(all);
  if (shown(ok)) std::printf("%zu of %zu differ\n", off, all);
  CHECK(ok);
}

// Samples lost: as many come out as went by, the hole is told where it is, and the lines after it are where they belong.
static void lost_samples_are_a_hole() {
  const Folded f = folded(steps(0.3, kNtscTv), 1.9, 99);
  Unfolder u(3.1);
  std::vector<float> out;
  std::vector<Demodulated::Stretch> holes;
  constexpr size_t kBlock = 8192, kLost = 3 * kBlock, kAt = 80 * kBlock;
  for (size_t i = 0; i + kBlock <= f.x.size(); i += kBlock) {
    if (i >= kAt && i < kAt + kLost) continue;
    const size_t before = out.size(), told = holes.size();
    std::vector<float> d;
    std::vector<Demodulated::Stretch> h;
    u.push(&f.x[i], kBlock, i == kAt + kLost ? kLost : 0, d, h);
    out.insert(out.end(), d.begin(), d.end());
    for (const auto &s : h) holes.push_back({before + s.from, before + s.to});
    CHECK(holes.size() <= told + 1);
  }
  size_t held = 0;
  for (const auto &s : holes) held += s.to - s.from;
  const double w = wrong(out, f, kAt + kLost + 700, any);
  const bool ok = held == kLost * kUp && !holes.empty() && holes.front().from == (kAt + Unfolder::kDelay) * kUp &&
                  u.status().found == 1 && w < 1;
  if (shown(ok))
    std::printf("hole %zu long from %zu (%zu from %zu), found %llu, wrong after %.3f %%\n", held,
                holes.empty() ? 0 : holes.front().from, kLost * kUp, (kAt + Unfolder::kDelay) * kUp, static_cast<unsigned long long>(u.status().found), w);
  CHECK(ok);
}

// Every sample of a line is written, the ones just ahead of a sync too, whose place moves a little as the lines are followed:
// on NTSC, where a line is no whole number of samples, one was left at 0 MHz in one line of 60. (0 is 2 MHz from this
// signal's black: under what `wrong` counts.)
static void no_sample_is_left_out() {
  for (const Tv *tv : kBothTv) {
    const Folded f = folded(soft(video(0.3, on_the_grid, [](Signal &, int64_t, double) {}, *tv, Edges::exact)), -2, 99);
    const Out o = unfold(f.x, -2);
    size_t all = 0, off = 0;
    for (size_t k = 200000; (k + Unfolder::kDelay) * kUp < o.d.size() && k + 2 < f.true_.size(); k++) {
      const auto [lo, hi] = std::minmax_element(&f.true_[k - 2], &f.true_[k + 3]);
      if (*hi - *lo > 0.01f) continue;  // (an edge)
      all++, off += std::fabs(o.d[(k + Unfolder::kDelay) * kUp] - f.true_[k]) > 1;
    }
    const bool ok = all > 100000 && off == 0;
    if (shown(ok)) std::printf("%s: %zu of %zu samples off\n", tv->std.name, off, all);
    CHECK(ok);
  }
}

// A quarter of a bank lost costs the lines it cuts into and no more, wherever in the bank it is: the output is late, and
// what is lost at a bank's end comes out whole in the next block, some way into it.
static void a_hole_costs_the_same_anywhere() {
  const Folded f = folded(steps(0.5, kNtscTv), 1.9, 99);
  double lines[4];  // a hole in each quarter
  for (size_t quarter = 0; quarter < 4; quarter++) {
    FrontEnd fe(Unfolder::kFs, 1.9e6, [](const Frame &) {});
    Demodulated b;
    uint64_t before = 0;
    int holes = 0;
    for (size_t k = 0; (k + 1) * 8192 <= f.x.size(); k++) {
      fe.demod(&f.x[k * 8192], 8192, b);
      if (k == 100) before = fe.stats().lines_lost;
      if (k > 100 && k % 8 == 0) b.holes.push_back(fe.reached(quarter * 2048, (quarter + 1) * 2048)), holes++;
      fe.decode(b);
    }
    lines[quarter] = static_cast<double>(fe.stats().lines_lost - before) / holes;
  }
  const auto [least, most] = std::minmax_element(lines, lines + 4);
  const bool ok = *least > 6 && *most - *least < 0.7;  // (one is 6.4 lines long)
  if (shown(ok)) std::printf("lines a hole costs, by its quarter: %.2f %.2f %.2f %.2f\n", lines[0], lines[1], lines[2], lines[3]);
  CHECK(ok);
}

// The front end brings a stream to the decoder's 20 MS/s, at which the comb filter's pixel grid is: folded, as it is, or
// two samples to one. Another rate it does not take, and says so. (It did, as it was: at 25 MS/s, with the comb filter
// on, the picture was the left four fifths of each line, drawn over its whole width.) Nor samples of a size its 16-bit
// floats would not hold.
static void a_front_end_takes_three_rates() {
  const auto made = [](double fs, float full_scale) {
    try {
      FrontEnd fe(fs, 0, [](const Frame &) {}, {.full_scale = full_scale});
      return true;
    } catch (const std::invalid_argument &) {
      return false;
    }
  };
  for (const double fs : {5e6, 20e6, 40e6}) CHECK(FrontEnd::takes(fs) && made(fs, 2048));
  for (const double fs : {2.5e6, 10e6, 25e6, 30e6, 80e6}) CHECK(!FrontEnd::takes(fs) && !made(fs, 2048));
  CHECK(made(40e6, 1) && made(40e6, 32768) && !made(40e6, 0) && !made(40e6, 2147483648.f));
}

// Through a whole front end: a picture, locked, whole.
static void a_front_end_makes_pictures_of_it() {
  for (const Tv *tv : kBothTv) {
    const Folded f = folded(steps(0.6, *tv), 1.9, 25);
    size_t frames = 0;
    FrontEnd fe(Unfolder::kFs, 1.9e6, [&](const Frame &) { frames++; });
    for (size_t i = 0; i < f.x.size(); i += 8192) fe.feed(&f.x[i], std::min<size_t>(8192, f.x.size() - i));
    const DecoderStats s = fe.stats();
    const bool ok = !s.acquiring && s.lock_recent > 0.9f && s.losses == 0 && s.std_name == std::string(tv->std.name) &&
                    static_cast<double>(frames) > tv->fields(0.6 - 0.2);
    if (shown(ok)) std::printf("%s: %zu frames, lock %.2f, %s\n", tv->std.name, frames, s.lock_recent, s.std_name);
    CHECK(ok);
  }
}

static const TestCase kCases[] = {
    KP_CASE(every_level_comes_back),    KP_CASE(noise_costs_few),          KP_CASE(an_osds_strokes_stay_white),
    KP_CASE(under_black_stays_black),   KP_CASE(levels_that_move),         KP_CASE(every_second_bank_lost),
    KP_CASE(lines_elsewhere_are_found), KP_CASE(no_lines_where_there_are_none), KP_CASE(the_blocks_do_not_matter),
    KP_CASE(lost_samples_are_a_hole),   KP_CASE(no_sample_is_left_out),    KP_CASE(a_hole_costs_the_same_anywhere),
    KP_CASE(a_front_end_takes_three_rates), KP_CASE(a_front_end_makes_pictures_of_it),
};

int main(int argc, char **argv) {
  run_cases(kCases, argc, argv);
  std::printf("%d checks, %d failed\n", g_checks, g_failed);
  return g_failed ? 1 : 0;
}
