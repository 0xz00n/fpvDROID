// kp_gain_tests: the analog Auto gain's rule (radio/gain_control.h) on traces of a carrier's level, through a model
// of the receiver as the gain sees it (ctest: "gain.CASE", an entry a case). Plain checks, no framework: each failed
// CHECK prints its line, and the program's exit status says whether any did.
//   kp_gain_tests --show   also every trace as a row of a table: its steps, and how long the gain was too low and
//                          too high
//   kp_gain_tests CASE...  those cases alone (--list names them; ctest has an entry a case: tests/cases.h)
//
// The model (MEASURED on a Pixel 8 Pro's RTL8812BU, 20 MS/s, 2026-12-10): a carrier of one size at any phase, the
// input's noise grown with the gain (9.5 counts rms at 30 dB), the noise added after the gain (2.6), the limiter on I
// and on Q as quantile matching of two recordings of one carrier gave it (linear to about 750 counts, 1014 at 1345 in,
// 1202 at 2533), and the stream's DC line (-9.4, +1.9 counts). At 40 MS/s the limiter could not be measured that way
// (one recording, 24 dB over: its small components are squeezed too), so the 40 MS/s model holds the envelope to the
// same curve and keeps the phase: its samples read round however far over they are, the case where the samples'
// shape would tell nothing, with a ceiling (1290) near the 1261 counts that recording reads. A level is given as the
// carrier's size at 30 dB over 1250 counts, in dB: "+3" is about the carrier of px-20-30, "+9" that of px-20-40,
// "+24" the VTX next to the phone (px-close-*), "-42" a carrier at the noise (14 counts in all at 30 dB, 3.6 at 15, as
// px-weak1-20-30 and -15). The chip takes a new gain 4 ms after it is asked for (a write between banks), unless a
// trace says otherwise, and stamps each bank with the gain it has: none from the write until it has taken it.
//
// What a trace costs the picture, from the model's carrier and the chip's gain bank by bank:
//   too low   the gain under kTop and the carrier less than 15 dB over the receiver's noise at that gain (17.7 counts
//             at kMid, 14.9 at kLow): the picture 1.5 times noisier than a clean one, where the rung above would
//             have the noise 6 dB (from kMid) or 13 dB (from kLow) lower; under 6 dB the lock goes (a model of a weak
//             carrier at the rung's noise, decoded: logs/rev40/impl/gain2.md);
//   too high  the stream at kDown or over: in the limiter, the colour noise growing (gain_control.h).
#include <algorithm>
#include <cmath>
#include <complex>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <functional>
#include <random>
#include <string>
#include <utility>
#include <vector>

#include "cases.h"
#include "gain_control.h"

using namespace kp;
using cf = std::complex<float>;
using GC = GainControl;

static int g_checks = 0, g_failed = 0;
static bool g_show = false;
#define CHECK(c)                                                                  \
  do {                                                                            \
    g_checks++;                                                                   \
    if (!(c)) {                                                                   \
      g_failed++;                                                                 \
      std::fprintf(stderr, "%s:%d: CHECK failed: %s\n", __FILE__, __LINE__, #c);  \
    }                                                                             \
  } while (0)

// A bank of n samples of each path in use (b: null for path A alone) given to the watch as the radio gives it: each
// path looked through at once (GainControl::look), at the gain at_db, at t.
static bool watch_bank(GC &g, const cf *a, const cf *b, size_t n, double at_db, int64_t t) {
  GC::Looked la, lb;
  GC::look(a, n, la);
  if (b) GC::look(b, n, lb);
  return g.watch(la, b ? &lb : nullptr, at_db, t);
}

// ------------------------------------------------------------------------------------------------ the receiver

// The limiter on one component (counts in -> counts out): the quantiles of |I|, |Q| of px-20-30 against px-20-15's
// (logs/rev40/scratch/gain/qmap.py), past the last of them px-20-40's top one.
static float limited(float v) {
  static const float in[] = {0, 50, 127, 256, 506, 739, 962, 1165, 1345, 1492, 1600, 1724, 1789, 2038, 2533, 4837, 1e6f};
  static const float out[] = {0, 50, 126, 256, 510, 735, 897, 977, 1014, 1035, 1053, 1075, 1087, 1156, 1202, 1270, 1290};
  const float a = std::fabs(v);
  int k = 1;
  while (a > in[k]) k++;
  const float o = out[k - 1] + (out[k] - out[k - 1]) * (a - in[k - 1]) / (in[k] - in[k - 1]);
  return v < 0 ? -o : o;
}

static float size_of(double over) { return static_cast<float>(1250 * std::pow(10.0, over / 20)); }

// The stream's size (rms) of a carrier of size s through the limiter on I and Q (or on the envelope: round).
static double limited_size(double s, bool round) {
  if (round) return limited(static_cast<float>(s));
  double q = 0;
  for (int k = 0; k < 1024; k++) {
    const double a = 6.283185307 * (k + 0.5) / 1024;
    const double i = limited(static_cast<float>(s * std::cos(a))), j = limited(static_cast<float>(s * std::sin(a)));
    q += i * i + j * j;
  }
  return std::sqrt(q / 1024);
}

// The carrier's size whose stream reads kDown: at the ceiling from here.
static double ceiling_carrier(bool round) {
  double lo = 100, hi = 5000;
  for (int k = 0; k < 40; k++) (limited_size((lo + hi) / 2, round) < GC::kDown ? lo : hi) = (lo + hi) / 2;
  return lo;
}

struct Chain {
  static constexpr float kInNoise30 = 9.5f, kAfterNoise = 2.6f;
  std::mt19937 rng;
  std::vector<float> nd, ph;  // pools of normal deviates and phases, gone through at random
  bool round = false;         // the 40 MS/s model: the envelope limited, not I and Q
  explicit Chain(unsigned seed, bool round_ = false) : rng(seed), nd(1 << 16), ph(1 << 16), round(round_) {
    std::normal_distribution<float> n(0, 1);
    std::uniform_real_distribution<float> u(0, 6.2831853f);
    for (auto &x : nd) x = n(rng);
    for (auto &x : ph) x = u(rng);
  }
  // The receiver's noise at gain db (counts rms): 9.9 at 30 dB, 3.1 at 15, 2.6 at 0.
  static double noise(double db) {
    const double in = kInNoise30 * std::pow(10.0, (db - 30) / 20);
    return std::sqrt(in * in + kAfterNoise * kAfterNoise);
  }
  // A bank of n samples of a carrier at `over` (dB over 1250 at 30 dB; <= -200: none), and of a neighbour in the
  // same stream at `nb` (its own phase), at the chip's gain db. Only every GC::kStride-th sample is made: the rest
  // are never looked at.
  void bank(std::vector<cf> &v, size_t n, double over, double db, double nb = -300) {
    v.assign(n, cf(0, 0));
    const float g = static_cast<float>(std::pow(10.0, (db - 30) / 20));
    const float s1 = over <= -200 ? 0.f : size_of(over) * g, s2 = nb <= -200 ? 0.f : size_of(nb) * g;
    const float in_n = kInNoise30 * g / 1.4142f, after_n = kAfterNoise / 1.4142f;
    for (size_t k = 0; k < n; k += GC::kStride) {
      const uint32_t r = rng(), r2 = s2 > 0 ? rng() : 0;
      const float a = ph[r & 0xffff], b = ph[r2 & 0xffff];
      const float ni = nd[(r >> 16) & 0xffff], nq = nd[(r >> 8) & 0xffff];
      float i = s1 * std::cos(a) + s2 * std::cos(b) + in_n * ni, q = s1 * std::sin(a) + s2 * std::sin(b) + in_n * nq;
      if (round) {
        const float e = std::hypot(i, q), k2 = e > 0 ? limited(e) / e : 0.f;
        i *= k2, q *= k2;
      } else {
        i = limited(i), q = limited(q);
      }
      const uint32_t s = rng();
      v[k] = cf(i + after_n * nd[s & 0xffff] - 9.4f, q + after_n * nd[(s >> 16) & 0xffff] + 1.9f);
    }
  }
};

// The level (dB, as Chain::bank) at which the model's stream at kTop reads kDown: the down line. And the up line: the
// level at which the stream at kMid reads kUp, so at kTop kUp grown by the rung.
static double down_line() { return 20 * std::log10(ceiling_carrier(false) / 1250); }
static double up_line() { return 20 * std::log10(GC::kUp * std::pow(10.0, GC::kRung / 20) / 1250); }

// A watch from t0 to t1 ms of the carrier at over(t) (dB, as Chain::bank; path B b_less dB under path A, or not in use
// at all for b_less < 0; or at over_b(t)), a bank of n samples every 2 ms. The chip takes what was asked write_ms
// later (< 0: never, a write lost), and stamps its banks with the gain they were taken at: the old gain for old_banks
// banks after the ask (those queued before the write), then none until it has the new one. The stamps reach the rule
// as the radio gives them, through StampedGain. Returns the steps (when, to what gain), and the time the gain was too
// low and too high (above).
struct Step {
  int64_t t;
  double db;
};
struct Run {
  std::vector<Step> steps;
  int64_t low_ms = 0, high_ms = 0;
  size_t size() const { return steps.size(); }
  bool empty() const { return steps.empty(); }
  const Step &operator[](size_t k) const { return steps[k]; }
  const Step &back() const { return steps.back(); }
};
// The stream: 20 MS/s with the carrier 2 MHz off its 0 Hz (off-centre tuning's centre at that rate), or as given; from
// fall_ms on (>= 0), the fallback's 20 MS/s.
struct Watch {
  size_t n = 8192;
  double b_less = -1;
  std::function<double(int64_t)> over_b, nb;
  int64_t write_ms = 4;
  int old_banks = 0;  // (write_ms must cover them: they are taken before the chip has the new gain)
  bool round = false;
  double fs = 20e6, shift_hz = 2e6;
  int64_t fall_ms = -1;
};
static Run fly(GC &g, const std::function<double(int64_t)> &over, int64_t t0, int64_t t1, unsigned seed,
               const Watch &w = {}) {
  static const double ceil_iq = ceiling_carrier(false), ceil_round = ceiling_carrier(true);
  const double ceiling = w.round ? ceil_round : ceil_iq;
  Chain ch(seed, w.round);
  Run run;
  std::vector<cf> a, b;
  double chip = g.for_tune(true).db, pending = chip;
  int64_t apply_at = -1;
  bool mixed = false;
  int since_ask = 0;
  StampedGain stamps;
  for (int64_t t = t0; t <= t1; t += 2, since_ask++) {
    if (apply_at >= 0 && t >= apply_at) chip = pending, apply_at = -1, mixed = false;
    const double o = over(t), nb = w.nb ? w.nb(t) : -300;
    ch.bank(a, w.n, o, chip, nb);
    const bool two = w.b_less >= 0 || w.over_b;
    const double ob = two ? (w.over_b ? w.over_b(t) : o - w.b_less) : -300;
    if (two) ch.bank(b, w.n, ob, chip, nb);
    // what the picture had in this bank
    const double gain = std::pow(10.0, (chip - 30) / 20), top = std::max(o, ob);
    const double carrier = top <= -200 ? 0 : size_of(top) * gain;
    const double stream = std::hypot(carrier, nb <= -200 ? 0.0 : size_of(nb) * gain);
    if (chip < GC::kTop && carrier < Chain::noise(chip) * std::pow(10.0, 15 / 20.0)) run.low_ms += 2;
    if (stream >= ceiling) run.high_ms += 2;
    // the chip's stamp: wifi-sdr's 0.95 dB steps (30 -> 30.4, 15 -> 15.2), the old gain for the banks queued before
    // the write, none while it is under way
    const double stamp = mixed && since_ask >= w.old_banks ? -1 : std::lround(chip / 0.95) * 0.95;
    const bool fell = w.fall_ms >= 0 && t >= w.fall_ms;
    g.stream_is(fell ? 20e6 : w.fs, fell ? 2e6 : w.shift_hz);
    const double at_db = stamps.of(stamp, 1, g.asked_db());
    if (watch_bank(g, a.data(), two ? b.data() : nullptr, w.n, at_db, t)) {
      pending = g.for_tune(true).db;
      mixed = true;
      since_ask = -1;
      apply_at = w.write_ms >= 0 ? t + w.write_ms : -1;
      run.steps.push_back({t, pending});
    }
  }
  return run;
}

static void show(const std::string &name, const Run &r) {
  if (!g_show) return;
  std::printf("%-56s %3zu  %7.2f  %7.2f  ", name.c_str(), r.size(), r.low_ms / 1000.0, r.high_ms / 1000.0);
  for (size_t k = 0; k < r.size() && k < 6; k++) std::printf(" %.2f->%.0f", r[k].t / 1000.0, r[k].db);
  if (r.size() > 6) std::printf(" ...");
  std::printf("\n");
}

static std::function<double(int64_t)> steady(double over) {
  return [over](int64_t) { return over; };
}

// A watch of a new carrier from 0 to t1 ms, shown as `name`: by `gp` (a fresh one), or by one of its own.
static Run watch_of(const std::string &name, const std::function<double(int64_t)> &lvl, int64_t t1, unsigned seed,
                    const Watch &w = {}, GC *gp = nullptr) {
  GC own;
  GC &g = gp ? *gp : own;
  g.watch_started(5917e6);
  const Run r = fly(g, lvl, 0, t1, seed, w);
  show(name, r);
  return r;
}

static std::string fmt(const char *f, double a, double b = 0) {
  char s[128];
  std::snprintf(s, sizeof s, f, a, b);
  return s;
}

// ------------------------------------------------------------------------------------------------ the tests

// The reading of a weak stream leaves the DC line out (it is 89 % of the stream's power at 15 dB); a carrier under
// the line reads under kDown, px-20-30's over it, at 20 MS/s and at 40; the strong ones at kMid are under it again.
// The lines on the model: the down line some 4 dB under 1250 counts at kTop, the up line 9 dB under it; kDeep, where a
// stream goes up at once, is where the picture suffers at kMid (15 dB over the receiver's noise) or over it, and kUp
// 9 dB over that.
static void gain_reads_the_level() {
  for (bool round : {false, true}) {
    Chain ch(1, round);
    std::vector<cf> v;
    GC g;
    const size_t n = round ? 16384 : 8192;
    const auto at = [&](double over, double db, int64_t from, int64_t to) {
      g.set_by_hand(db);  // read, not moved
      for (int64_t t = from; t <= to; t += 2) ch.bank(v, n, over, db), watch_bank(g, v.data(), nullptr, n, db, t);
    };
    // a carrier at the noise, at 15 dB: 3.5 counts rms less the DC line (10 with it)
    at(-42, 15, 0, 300);
    CHECK(g.size() > 2.5f && g.size() < 4.5f);
    at(-6, 30, 302, 600);  // 627 counts: in the linear part, kept at kTop
    CHECK(g.size() > 560 && g.size() < 700);
    at(2.7, 30, 602, 900);  // px-20-30's carrier: at the ceiling
    CHECK(g.size() > GC::kDown && g.size() < 1350);
    at(24, 30, 902, 1200);  // the close VTX: at the ceiling (the model's I and Q each at theirs: up to 1800)
    CHECK(g.size() > GC::kDown && g.size() < 1850);
    at(9, 15, 1202, 1500);  // px-20-40's carrier at 15 dB: under the line, and with no room for kTop
    CHECK(g.size() > 540 && g.size() < GC::kDown);
  }
  const double dl = down_line(), ul = up_line(), grown = std::pow(10.0, GC::kRung / 20);
  if (g_show) std::printf("down line %+.1f dB, up line %+.1f dB (over 1250 at 30 dB)\n", dl, ul);
  CHECK(dl > -5 && dl < -3 && dl - ul > 8.5 && dl - ul < 10);
  const double suffers = std::pow(10.0, 15 / 20.0);
  CHECK(GC::kDeep >= Chain::noise(GC::kMid) * suffers && GC::kDeep >= Chain::noise(GC::kLow) * suffers);
  CHECK(GC::kUp >= GC::kDeep * std::pow(10.0, 8.5 / 20) && GC::kUp * grown * std::pow(10.0, 8.5 / 20) <= GC::kDown);
}

// Steady signals: a weak one, none at all, a middling one and a strong one under the line stay at kTop for a minute,
// never too low or too high; px-20-30's and px-20-40's carriers are taken a rung down after kDownMs at the ceiling,
// and stay there; the VTX next to the phone two rungs, kDownMs each.
static void gain_on_steady_signals() {
  for (double o : {-42.0, -300.0, -15.0, -6.0}) {
    const Run s = watch_of(fmt("steady %+.0f dB", o), steady(o), 60000, 2);
    CHECK(s.empty() && s.low_ms == 0 && s.high_ms == 0);
  }
  for (double o : {3.0, 9.0}) {
    GC g;
    const Run s = watch_of(fmt("steady %+.0f dB", o), steady(o), 60000, 3, {}, &g);
    CHECK(s.size() == 1 && s[0].t >= GC::kDownMs && s[0].t <= GC::kDownMs + 150 && g.picked_db() == GC::kMid);
    CHECK(s.low_ms == 0 && s.high_ms <= GC::kDownMs + 160);
  }
  GC g;
  const Run s = watch_of("steady +24 dB (the VTX next to the phone)", steady(24), 60000, 4, {}, &g);
  CHECK(s.size() == 2 && s[1].t <= 2 * GC::kDownMs + 300 && g.picked_db() == GC::kLow);
  CHECK(s.low_ms == 0 && s.high_ms <= 2 * GC::kDownMs + 300);
}

// A fly-by: from -40 dB the level rises over 4 s, holds 1 s, falls back over 4 s and stays. A pass to -6 dB (under
// the line) takes no step. To +5 (over the ceiling some 2.5 s): down after kDownMs, up on the way back. To +25: down
// twice on the way in, up twice on the way out. A slow one to +12 (30 s up, 60 s, 30 s down): down two rungs on the way
// in, up two on the way out. Never too low; over the ceiling kDownMs a rung; back at kTop each time.
static void gain_on_a_fly_by() {
  for (double peak : {-6.0, 5.0, 25.0}) {
    const auto lvl = [peak](int64_t t) {
      const double s = t / 1000.0;
      const double f = s < 2 ? 0 : s < 6 ? (s - 2) / 4 : s < 7 ? 1 : s < 11 ? 1 - (s - 7) / 4 : 0;
      return -40 + (peak + 40) * f;
    };
    GC g;
    const Run s = watch_of(fmt("fly-by to %+.0f dB and away (4 s, 1 s, 4 s)", peak), lvl, 40000, 5, {}, &g);
    const size_t rungs = peak < 0 ? 0 : peak < 10 ? 1 : 2;
    CHECK(s.size() == 2 * rungs && g.picked_db() == GC::kTop && s.low_ms == 0);
    CHECK(s.high_ms <= static_cast<int64_t>(rungs) * (GC::kDownMs + 100));
  }
  const auto slow = [](int64_t t) {
    const double s = t / 1000.0;
    const double f = s < 30 ? s / 30 : s < 90 ? 1 : s < 120 ? 1 - (s - 90) / 30 : 0;
    return -30 + 42 * f;
  };
  GC g;
  const Run s = watch_of("slow fly-by -30 -> +12 dB (30 s, 60 s, 30 s)", slow, 150000, 6, {}, &g);
  CHECK(s.size() == 4 && g.picked_db() == GC::kTop && s.low_ms == 0);
}

// Deep fades, 20 dB for 0.1 to 2 s at random, 2.5 to 5 s apart, for two minutes: on a weak signal, a middling one, one
// just under the line, strong ones that would sit at kMid (+9, +15) or kLow (+20) with no fades, and one at kMid
// 2.5 dB over the up line. Never too low. A strong signal that fades this deep this often needs the higher rung in its
// fades and the lower one between them: where the time between two fades is long enough for the wait it steps down,
// and up in the next fade; a signal under the line never steps.
static void gain_through_deep_fades() {
  const double dl = down_line(), ul = up_line();
  struct Case {
    double over;
    const char *name;
  } cases[] = {{-42, "fades 20 dB, weak"},
               {-15, "fades 20 dB, middling"},
               {dl - 2, "fades 20 dB, 2 dB under the line"},
               {9, "fades 20 dB, strong +9"},
               {15, "fades 20 dB, strong +15"},
               {20, "fades 20 dB, strong +20"},
               {ul - GC::kRung + 2.5, "fades 20 dB, at kMid 2.5 dB over its up line"}};
  for (const Case &c : cases) {
    std::mt19937 rng(7);
    std::uniform_real_distribution<double> len(100, 2000), gap(2500, 5000);
    std::vector<std::pair<int64_t, int64_t>> fades;
    for (double t = 1000; t < 120000;) {
      const double l = len(rng);
      fades.push_back({static_cast<int64_t>(t), static_cast<int64_t>(t + l)});
      t += l + gap(rng);
    }
    const auto lvl = [&](int64_t t) {
      for (const auto &f : fades)
        if (t >= f.first && t < f.second) return c.over - 20;
      return c.over;
    };
    GC g;
    const Run s = watch_of(c.name, lvl, 120000, 8, {}, &g);
    CHECK(s.low_ms <= 30 && s.size() <= fades.size() + 2);  // (the strong ones: 25 steps for some 32 fades)
    if (c.over < dl) CHECK(s.empty() && s.high_ms == 0);
  }
}

// Multipath nulls as a quad flies: 3 a second, 20 dB deep, 30 to 120 ms long, for two minutes, at levels under the
// line and over it: never too low; those over the line take their steps down for the level, not for the nulls.
static void gain_through_nulls() {
  const double dl = down_line();
  for (double lv : {-42.0, -15.0, dl - 3, 3.0, 9.0, 15.0, 24.0}) {
    std::mt19937 r2(5);
    std::uniform_real_distribution<double> len(30, 120), gap(150, 450);
    std::vector<std::pair<int64_t, int64_t>> nulls;
    for (double t = 500; t < 120000;) {
      const double l = len(r2);
      nulls.push_back({static_cast<int64_t>(t), static_cast<int64_t>(t + l)});
      t += l + gap(r2);
    }
    const Run s = watch_of(fmt("nulls 3/s 20 dB at %+.1f dB, 2 min", lv), [&nulls, lv](int64_t t) {
      for (const auto &f : nulls)
        if (t >= f.first && t < f.second) return lv - 20;
      return lv;
    }, 120000, 33);
    CHECK(s.low_ms <= 2 * GC::kGlanceMs + 10);
    CHECK(s.size() == (lv > dl + GC::kRung ? 2u : lv > dl ? 1u : 0u));
    if (!s.empty()) CHECK(s.back().t <= 4 * GC::kDownMs);
  }
}

// A level sitting on a threshold, with 1.5 dB of noise on it from one reading to the next (and as much drift over
// seconds): on the down line at kTop, a step down at most; on the up line at kMid, a step up and none back down; a
// slow drift across the down line and back (two minutes, and the reviewer's 0 -> +12 -> 0, which needs kLow at its
// top): at most a step each way and rung.
static void gain_on_a_threshold() {
  std::mt19937 rng(9);
  std::normal_distribution<double> nd(0, 1.5);
  std::vector<double> jitter(4000);
  for (auto &j : jitter) j = nd(rng);
  const auto noisy = [&](double at) {
    return [&jitter, at](int64_t t) { return at + jitter[(t / 50) % jitter.size()] + std::sin(t / 7000.0) * 1.5; };
  };
  const double dl = down_line(), ul = up_line();
  {
    const Run s = watch_of("on the down line, +-1.5 dB, 2 min", noisy(dl), 120000, 10);
    CHECK(s.size() <= 1 && s.low_ms == 0);
  }
  {
    GC g;
    const auto lvl = [&](int64_t t) { return t < 10000 ? 9.0 : noisy(ul)(t); };
    const Run s = watch_of("+9 for 10 s, then on the up line, +-1.5 dB, 2 min", lvl, 120000, 11, {}, &g);
    CHECK(s.size() == 2 && s[0].db == GC::kMid && g.picked_db() == GC::kTop && s.low_ms == 0);
  }
  {
    const auto lvl = [&](int64_t t) {
      const double s = t / 1000.0;
      return (s < 60 ? -12 + 18 * s / 60 : s < 120 ? 6 - 18 * (s - 60) / 60 : -12) + noisy(0)(t);
    };
    const Run s = watch_of("drift -12 -> +6 -> -12 dB over 120 s, +-1.5", lvl, 150000, 31);
    CHECK(s.size() <= 2 && s.low_ms == 0);
  }
  {
    const auto lvl = [&](int64_t t) {
      const double s = t / 1000.0;
      return (s < 60 ? 12 * s / 60 : s < 120 ? 12 - 12 * (s - 60) / 60 : 0) + noisy(0)(t);
    };
    const Run s = watch_of("drift 0 -> +12 -> 0 dB over 120 s, +-1.5", lvl, 150000, 32);
    CHECK(s.size() <= 4 && s.low_ms == 0);
  }
}

// A level swinging across a whole rung and back, for five or ten minutes: a swing over the ceiling for longer than
// kDownMaxMs is followed, a step down at most kDownMaxMs into it and a step up as it ends; shorter ones are followed
// until the wait has doubled past them, and then not at all. Never two steps the same way, never too low. Swings that
// do not reach the up line (-8 / +8): a step down at most, at the first swing. (Cases of half an hour or less of
// traces each, so that ctest runs them side by side.)
static void swing_across_a_rung(int64_t per) {
  const Run s = watch_of(fmt("swinging -20 / +8 dB, %.0f s each, 10 min", per / 1000.0),
                         [per](int64_t t) { return (t / per) % 2 ? -20.0 : 8.0; }, 600000, 39);
  const int64_t cycles = 600000 / (2 * per) + 1;
  CHECK(s.size() <= static_cast<size_t>(2 * cycles) && s.low_ms <= 50);
  for (size_t k = 1; k < s.size(); k++) CHECK(s[k].db != s[k - 1].db);  // never two the same way
  if (per > GC::kDownMaxMs) CHECK(s.high_ms <= cycles * (GC::kDownMaxMs + 100));
  else CHECK(s.size() <= 6 && (s.empty() || s.back().t < 60000));
}
static void swing_under_the_up_line(int64_t per) {
  const Run t = watch_of(fmt("swinging -8 / +8 dB, %.0f s each, 10 min", per / 1000.0),
                         [per](int64_t t) { return (t / per) % 2 ? -8.0 : 8.0; }, 600000, 39);
  CHECK(t.size() <= 1 && t.low_ms == 0);
}
static void gain_on_fast_swings() {
  {
    GC g;
    const Run s = watch_of("swinging -15 / +8 dB every 6 s, 5 min",
                           [](int64_t t) { return (t / 6000) % 2 ? -15.0 : 8.0; }, 300000, 12, {}, &g);
    CHECK(s.size() <= 2 * (300000 / 12000 + 1) && s.low_ms <= 50);
    CHECK(s.high_ms <= (300000 / 12000 + 1) * (GC::kDownMaxMs + 100));
  }
  for (int64_t per : {2000, 12000}) swing_across_a_rung(per);
}
static void gain_on_slow_swings() {
  for (int64_t per : {25000, 45000, 70000}) swing_across_a_rung(per);
}
static void gain_on_short_swings_under_the_up_line() {
  for (int64_t per : {2000, 12000, 25000}) swing_under_the_up_line(per);
}
static void gain_on_long_swings_under_the_up_line() {
  for (int64_t per : {45000, 70000}) swing_under_the_up_line(per);
}

// Laps of a track past the pilot, at -20 dB and for 2 s at +8 (a rung's worth) or +15 (two): the first passes take
// a step down and back up, until the wait has doubled past a pass; then none.
static void gain_on_laps() {
  for (double pass : {8.0, 15.0})
    for (int64_t lap : {8000, 20000}) {
      GC g;
      const Run s = watch_of(fmt("laps: %+.0f dB for 2 s every %.0f s, 5 min", pass, lap / 1000.0),
                             [lap, pass](int64_t t) { return (t % lap) < 2000 ? pass : -20.0; }, 300000, 41, {}, &g);
      CHECK(s.size() <= 6 && (s.empty() || s.back().t < 3 * lap) && g.picked_db() == GC::kTop);
      CHECK(s.low_ms <= 2 * GC::kGlanceMs + 10);
    }
}

// The start of a watch: the gain is kTop, and a strong signal has its rung after kDownMs; another carrier starts at
// kTop again, the same one keeps its rung. A VTX switched on next to the receiver after ten seconds of nothing: kDownMs
// over the ceiling for each rung it needs. A strong carrier gone for a while (a VTX power cycle): up at once, never
// too low; down again kDownMs after it is back.
static void gain_at_the_start() {
  GC g;
  g.watch_started(5917e6);
  CHECK(g.for_tune(true).db == GC::kTop && g.for_tune(false).db == GC::kScan);
  Run s = fly(g, steady(9), 0, 5000, 13);
  CHECK(s.size() == 1 && s[0].t <= GC::kDownMs + 150 && g.picked_db() == GC::kMid);
  g.watch_started(5917.3e6);  // the same carrier: a setting changed, a fallback to 20 MS/s
  CHECK(g.for_tune(true).db == GC::kMid);
  s = fly(g, steady(9), 6000, 10000, 14);
  CHECK(s.empty());
  g.watch_started(5880e6);
  CHECK(g.for_tune(true).db == GC::kTop);
  for (double lv : {3.0, 9.0, 24.0, 35.0}) {
    s = watch_of(fmt("nothing, then a VTX on at %+.0f dB at 10 s, 60 s", lv),
                 [lv](int64_t t) { return t < 10000 ? -300.0 : lv; }, 60000, 34);
    CHECK(s.size() == (lv > 20 ? 2u : 1u) && s[0].t >= 10000 + GC::kDownMs);
    CHECK(!s.empty() && s.back().t <= 10000 + static_cast<int64_t>(s.size()) * (GC::kDownMs + 150) && s.low_ms == 0);
  }
  for (int64_t gap : {3000, 6000, 12000}) {
    GC h;
    s = watch_of(fmt("+9 dB, gone for %.0f s at 20 s, 60 s", gap / 1000.0),
                 [gap](int64_t t) { return t >= 20000 && t < 20000 + gap ? -300.0 : 9.0; }, 60000, 35, {}, &h);
    CHECK(s.size() == 3 && s[1].db == GC::kTop && s[1].t <= 20000 + 30 && h.picked_db() == GC::kMid);
    CHECK(s.low_ms <= 30);
  }
}

// The owner's wall: a quad at a low rung flown behind a wall, the level 25 dB (or 30) down within one bank, for 3 s,
// then back. Up on the first glance at the collapse (kUpReadings readings for a drop that leaves the picture clean),
// two rungs from kLow when kTop has room: too low for no longer than two glances and the write; back down kDownMs
// after the level is back, or the doubled wait (the step up undid the step down). A wall hit while the chip is slow to
// take the write: too low that much longer.
static void gain_behind_a_wall() {
  struct Case {
    double over, drop;
    double rung;
    int64_t write_ms;
  } cases[] = {{5, 25, GC::kMid, 4},  {8, 25, GC::kMid, 4},   {16, 25, GC::kLow, 4},  {20, 25, GC::kLow, 4},
               {20, 30, GC::kLow, 4}, {16, 30, GC::kLow, 4},  {16, 25, GC::kLow, 50}, {16, 25, GC::kLow, 250}};
  for (const Case &c : cases) {
    Watch w;
    w.write_ms = c.write_ms;
    GC g;
    const Run s = watch_of(fmt("wall at %+.0f dB, %.0f dB down for 3 s", c.over, c.drop) +
                               (c.write_ms > 4 ? fmt(", writes %.0f ms late", static_cast<double>(c.write_ms)) : ""),
                           [&c](int64_t t) { return t >= 20000 && t < 23000 ? c.over - c.drop : c.over; }, 60000, 42, w,
                           &g);
    // its rung before the wall, up at the wall, down again after it
    size_t at = 0;
    while (at < s.size() && s[at].t < 20000) at++;
    CHECK(at >= 1 && s[at - 1].db == c.rung && at < s.size() && s[at].t >= 20000);
    if (at < s.size()) CHECK(s[at].t <= 20000 + (GC::kUpReadings + 1) * GC::kWindowMs + 4);
    // two rungs at once from kLow when the collapse leaves kTop room (+16 less 30 dB: 8 counts at kLow)
    if (at < s.size() && c.over == 16 && c.drop == 30)
      CHECK(s[at].db == GC::kTop && s[at].t <= 20000 + 2 * GC::kGlanceMs + 4);
    CHECK(s.low_ms <= 2 * GC::kGlanceMs + c.write_ms + 6 && g.picked_db() == c.rung);
  }
}

// The chip late to take a write (a stall of the phone's USB), or never: banks from before it and while it is under
// way are not read, so one step is one step.
static void gain_with_a_late_write() {
  for (int64_t w : {50, 150, 250, 500, 2000, -1}) {
    Watch wa;
    wa.write_ms = w;
    GC g, h;
    Run s = watch_of(fmt("steady +9, the chip takes the write after %.0f ms", static_cast<double>(w)), steady(9), 30000,
                     37, wa, &g);
    CHECK(s.size() == 1 && g.picked_db() == GC::kMid && s.low_ms == 0);
    s = watch_of(fmt("steady +24, the chip takes the write after %.0f ms", static_cast<double>(w)), steady(24), 30000,
                 38, wa, &h);
    CHECK(s.size() == (w < 0 ? 1u : 2u) && h.picked_db() == (w < 0 ? GC::kMid : GC::kLow) && s.low_ms == 0);
  }
}

// Two paths: the gain is one, and the stronger path decides. Path B 10 dB under A (a broken antenna) changes nothing;
// path B over the line while A is weak takes the gain down.
static void gain_with_two_paths() {
  Watch w;
  w.b_less = 10;
  CHECK(watch_of("A -6 dB, B 10 dB under", steady(-6), 20000, 15, w).empty());
  GC g, h;
  CHECK(watch_of("A +9 dB, B 10 dB under", steady(9), 20000, 16, w, &g).size() == 1 && g.picked_db() == GC::kMid);
  Watch wb;
  wb.over_b = steady(9);
  const Run s = watch_of("A -30 dB, B +9 dB", steady(-30), 20000, 17, wb, &h);
  CHECK(s.size() == 1 && h.picked_db() == GC::kMid && h.size() > 600 && s.low_ms == 0);
}

// 40 MS/s (the model's banks twice as long: a real one is 8192 samples at any rate, half the time at 40 MS/s, and
// a reading sums as many samples either way), and the limiter that keeps the samples round (the shape tells
// nothing): the same rule, the same steps; the VTX next to the phone (px-close-40-30: 24 dB over) two rungs down, as
// at 20 MS/s; a weak carrier with a neighbour in the stream goes by the stream (the rule cannot tell the two apart).
static void gain_at_40_msps() {
  const auto lvl = [](int64_t t) {
    const double s = t / 1000.0;
    return s < 2 ? -40 : s < 6 ? -40 + 50 * (s - 2) / 4 : s < 9 ? 10 : s < 13 ? 10 - 50 * (s - 9) / 4 : -40;
  };
  Watch w40;
  w40.n = 16384;
  w40.round = true;
  w40.fs = 40e6, w40.shift_hz = 0;  // off-centre tuning off: the carrier on the stream's 0 Hz
  const Run a = watch_of("fly-by to +10 (3 s) at 20 MS/s", lvl, 40000, 18),
            b = watch_of("fly-by to +10 (3 s) at 40 MS/s on centre", lvl, 40000, 18, w40);
  CHECK(a.size() == 2 && b.size() == 2 && a.low_ms == 0 && b.low_ms == 0);
  for (size_t k = 0; k < std::min(a.size(), b.size()); k++) CHECK(a[k].db == b[k].db && std::abs(a[k].t - b[k].t) <= 200);
  {
    GC g;
    CHECK(watch_of("steady +24 at 40 MS/s on centre", steady(24), 20000, 19, w40, &g).size() == 2 &&
          g.picked_db() == GC::kLow);
  }
  CHECK(watch_of("steady -6 at 40 MS/s on centre", steady(-6), 20000, 19, w40).empty());
  for (double nb : {-10.0, 9.0, 24.0}) {
    Watch wn = w40;
    wn.nb = steady(nb);
    GC g;
    watch_of(fmt("weak -42 with a neighbour at %+.0f dB (40 MS/s on centre)", nb), steady(-42), 60000, 36, wn, &g);
    CHECK(g.picked_db() == (nb < 0 ? GC::kTop : nb < 20 ? GC::kMid : GC::kLow));
  }
}

// 40 MS/s with off-centre tuning (the carrier 3.5 to 8.5 MHz off the stream's 0 Hz): kTop, held, whatever the level
// does; never too low. A fallback to 20 MS/s hands the carrier to the rule at kTop; a carrier at a lower rung watched
// again at 40 MS/s off centre goes to kTop on the first bank. Under kHoldHz off, or at 20 MS/s however far off, the
// rule as at 20 MS/s. By hand: held by hand.
static void gain_held_at_40_msps_off_centre() {
  Watch w;
  w.n = 16384;
  w.round = true;
  w.fs = 40e6, w.shift_hz = 7e6;
  for (double o : {-42.0, 9.0, 24.0, 35.0}) {
    GC g;
    const Run s = watch_of(fmt("steady %+.0f dB at 40 MS/s, 7 MHz off: held", o), steady(o), 60000, 50, w, &g);
    CHECK(s.empty() && g.picked_db() == GC::kTop && g.held() && s.low_ms == 0);
  }
  {
    const auto pass = [](int64_t t) {
      const double s = t / 1000.0;
      return s < 2 ? -40 : s < 6 ? -40 + 65 * (s - 2) / 4 : s < 9 ? 25 : s < 13 ? 25 - 65 * (s - 9) / 4 : -40;
    };
    const Run s = watch_of("fly-by to +25 at 40 MS/s, 7 MHz off: held", pass, 40000, 51, w);
    CHECK(s.empty() && s.low_ms == 0);
    const Run t = watch_of("wall +16 dB, 30 dB down 3 s, 40 MS/s 7 MHz off: held",
                           [](int64_t t) { return t >= 20000 && t < 23000 ? -14.0 : 16.0; }, 60000, 52, w);
    CHECK(t.empty() && t.low_ms == 0);
  }
  {
    Watch f = w;
    f.fall_ms = 20000;
    GC g;
    const Run s = watch_of("steady +24, 40 MS/s 7 MHz off, fallback to 20 at 20 s", steady(24), 60000, 53, f, &g);
    CHECK(s.size() == 2 && s[0].t >= 20000 + GC::kDownMs && s[1].t <= 20000 + 2 * GC::kDownMs + 300);
    CHECK(g.picked_db() == GC::kLow && !g.held() && s.low_ms == 0);
  }
  {
    GC g;
    Run s = watch_of("steady +24 at 20 MS/s, then watched at 40 MS/s 7 MHz off", steady(24), 20000, 54, {}, &g);
    CHECK(s.size() == 2 && g.picked_db() == GC::kLow);
    g.watch_started(5917e6);  // the same carrier
    s = fly(g, steady(24), 20002, 40000, 55, w);
    CHECK(s.size() == 1 && s[0].db == GC::kTop && s[0].t <= 20002 && g.held() && g.picked_db() == GC::kTop);
  }
  for (double sh : {GC::kHoldHz - 0.5e6, -(GC::kHoldHz - 0.5e6), GC::kHoldHz, -GC::kHoldHz, 8.5e6, -8.5e6}) {
    Watch v = w;
    v.shift_hz = sh;
    GC g;
    const Run s = watch_of(fmt("steady +24 at 40 MS/s, %+.1f MHz off", sh / 1e6), steady(24), 20000, 56, v, &g);
    const bool held = std::fabs(sh) >= GC::kHoldHz;
    CHECK(g.held() == held && s.size() == (held ? 0u : 2u) && g.picked_db() == (held ? GC::kTop : GC::kLow));
  }
  {
    Watch v;
    v.shift_hz = 7e6;
    GC g;
    const Run s = watch_of("steady +24 at 20 MS/s, 7 MHz off: the rule", steady(24), 20000, 57, v, &g);
    CHECK(!g.held() && s.size() == 2);
  }
  {
    GC g;
    g.watch_started(5917e6);
    g.set_by_hand(15);
    CHECK(fly(g, steady(24), 0, 10000, 58, w).empty() && g.held() && g.for_tune(true).db == 15);
    g.set_enabled(false);
    g.set_by_hand(-1);
    CHECK(fly(g, steady(24), 10002, 20000, 58, w).empty() && g.for_tune(true).chip);
  }
}

// A bank looked through a stretch at a time (as it is unpacked, or as the combiner fetches it) reads as the bank
// looked through at once, to the bit, as does one of its samples to look at picked out first; and the watch makes the
// same of either.
static void gain_looks_a_bank_through_in_stretches() {
  Chain ch(23);
  std::vector<cf> bank(8192);
  std::mt19937 rng(24);
  std::normal_distribution<float> nd(0, 300);
  for (auto &x : bank) x = cf(nd(rng) - 9.4f, nd(rng) + 1.9f);  // every sample, not every kStride-th
  GC::Looked whole, stretches;
  GC::look(bank.data(), bank.size(), whole);
  for (size_t at = 0; at < bank.size(); at += 1000)  // (a whole number of kStride samples each)
    GC::look(bank.data() + at, std::min<size_t>(1000, bank.size() - at), stretches);
  CHECK(whole.s1r == stretches.s1r && whole.s1i == stretches.s1i && whole.s2 == stretches.s2 && whole.s2 > 0);
  CHECK(whole.n == stretches.n && whole.n == bank.size() / GC::kStride);
  std::vector<cf> picked;
  for (size_t i = 0; i < bank.size(); i += GC::kStride) picked.push_back(bank[i]);
  GC::Looked of_picked;
  GC::look(picked.data(), 500, of_picked, 1);
  GC::look(picked.data() + 500, picked.size() - 500, of_picked, 1);
  CHECK(whole.s1r == of_picked.s1r && whole.s1i == of_picked.s1i && whole.s2 == of_picked.s2 &&
        whole.n == of_picked.n);
  GC at_once, by_stretches;
  for (int64_t t = 0; t <= 400; t += 2) {
    ch.bank(bank, bank.size(), 3, 30);
    GC::Looked l;
    for (size_t at = 0; at < bank.size(); at += 1000)
      GC::look(bank.data() + at, std::min<size_t>(1000, bank.size() - at), l);
    const bool a = watch_bank(at_once, bank.data(), nullptr, bank.size(), 30, t);
    const bool b = by_stretches.watch(l, nullptr, 30, t);
    CHECK(a == b && at_once.size() == by_stretches.size() && at_once.picked_db() == by_stretches.picked_db());
  }
}

// The chip's stamps as the radio reads them (StampedGain): a stamp on wifi-sdr's 0.95 dB steps is the gain asked, for
// the rungs and every gain by hand; one far from the ask is its whole dB; a bank with none has the last stamped bank's
// gain of its stream, and none at all in a stream not yet stamped. Then the rule fed as the radio feeds it after a
// step: the old gain stamped on the banks queued before the write (1 or 100 of them), none while it is under way (3
// or 50), then the new gain: one step is one step, too low no longer than the write takes.
static void gain_reads_the_chips_stamps() {
  StampedGain st;
  CHECK(st.of(-1, 7, 30) < 0);  // a stream never stamped (the chip's own gain control)
  for (int db = 0; db <= 49; db++) {
    const double stamp = std::lround(db / 0.95) * 0.95;
    CHECK(std::fabs(stamp - db) < GC::kStampDb && st.of(stamp, 1, db) == db);
  }
  CHECK(st.of(30.4, 2, 30) == 30 && st.of(-1, 2, 30) == 30);
  CHECK(st.of(30.4, 2, 15) == 30 && st.of(-1, 2, 15) == 30);  // a step asked: the old gain until the new is stamped
  CHECK(st.of(15.2, 2, 15) == 15 && st.of(-1, 2, 15) == 15);
  CHECK(st.of(21.85, 2, 30) == 22);                             // far from the ask: its whole dB
  CHECK(st.of(-1, 3, 15) < 0);                                  // a new stream, not stamped yet
  for (int old : {1, 100})
    for (int none : {3, 50}) {
      Watch w;
      w.old_banks = old;
      w.write_ms = 2 * (old + none);
      GC g, h;
      const Run s =
          watch_of(fmt("steady +24, old stamp %.0f banks, none %.0f", old, none), steady(24), 20000, 43, w, &g);
      CHECK(s.size() == 2 && s[0].db == GC::kMid && s[1].db == GC::kLow && g.picked_db() == GC::kLow);
      CHECK(s.size() == 2 && s[1].t - s[0].t >= GC::kDownMs);
      const Run r = watch_of(fmt("wall at +16, old stamp %.0f banks, none %.0f", old, none),
                             [](int64_t t) { return t >= 10000 && t < 13000 ? -9.0 : 16.0; }, 30000, 44, w, &h);
      CHECK(r.size() == 4 && r[2].t >= 10000 && r[2].db == GC::kMid && h.picked_db() == GC::kLow);
      CHECK(r.low_ms <= 2 * GC::kGlanceMs + w.write_ms + 6);
    }
}

// Short dips of a strong signal (a turn, an arm in the way): 25 dB for 0.3 or 1 s, every 3 to 10 s from the fifth
// second, at levels that need kMid (+9) or kLow (+24). In a dip the lower rung's picture is still clean (about 35
// counts, 22 dB over its noise) but under kUp, so a dip that finds the gain at the level's rung takes it up
// kUpReadings readings in, and the rung above has the level over the ceiling until the wait down has run (backing off
// to kDownMaxMs). Never too low; such a dip's step up within kUpReadings readings and the write; a step down never
// sooner than kDownMs after the step before it; at most a step up and one down a dip. What it costs (--show): a dip
// every 6 s, 2 steps a dip and, once the wait has backed off, over the ceiling 4 s of every 6; a dip every 3 s, the
// gain a rung too high from the second dip on (each dip starting the wait down again: 50 s of the minute over the
// ceiling).
static void gain_with_short_dips() {
  for (double lv : {9.0, 24.0})
    for (const auto &d : {std::pair<int64_t, int64_t>{300, 3000}, {300, 6000}, {1000, 10000}}) {
      GC g;
      const std::string name =
          fmt("%+.0f, 25 dB down ", lv) + fmt("%.1f s every %.0f s, 1 min", d.first / 1000.0, d.second / 1000.0);
      const auto in_dip = [d](int64_t t) { return t >= 5000 && (t - 5000) % d.second < d.first; };
      const Run s = watch_of(name, [lv, in_dip](int64_t t) { return in_dip(t) ? lv - 25 : lv; }, 60000, 45, {}, &g);
      const double rung = lv < 15 ? GC::kMid : GC::kLow;
      const size_t dips = static_cast<size_t>((60000 - 5000) / d.second + 1);
      CHECK(s.low_ms == 0 && s.size() <= (rung == GC::kMid ? 1 : 2) + 2 * dips);
      for (size_t i = 1; i < s.size(); i++)
        if (s[i].db < s[i - 1].db) CHECK(s[i].t - s[i - 1].t >= GC::kDownMs);
      for (int64_t ts = 5000; ts < 60000; ts += d.second) {
        size_t at = 0;
        while (at < s.size() && s[at].t < ts) at++;
        if (at == 0 || s[at - 1].db != rung) continue;
        CHECK(at < s.size() && s[at].db > rung && s[at].t <= ts + (GC::kUpReadings + 1) * GC::kWindowMs + 4);
      }
    }
}

// Whose the gain is. Left to the app: its pick for the carrier being watched, kept when that carrier is watched
// again and forgotten for another; a scan has kScan. By hand: held for a watch and a scan alike, whatever the stream
// does, and read whatever the banks' stamps. The app's control switched off (KP_APP_GAIN=0): the chip's own, unless
// the gain is by hand.
static void gain_is_the_apps_the_hands_or_the_chips() {
  GC g;
  g.watch_started(5800e6);
  CHECK(g.automatic() && !g.for_tune(true).chip && g.for_tune(true).db == GC::kTop);
  CHECK(fly(g, steady(9), 0, 5000, 19).size() == 1);
  CHECK(g.for_tune(true).db == GC::kMid && g.asked_db() == GC::kMid);
  CHECK(g.for_tune(false).db == GC::kScan && g.asked_db() == GC::kScan);  // a scan
  g.watch_started(5800.4e6);  // the same carrier watched again (a setting changed, a fallback)
  CHECK(g.for_tune(true).db == GC::kMid);
  // by hand: the stream is read, the gain is not moved (left to the app, this one would have it back up)
  CHECK(g.set_by_hand(22) && !g.set_by_hand(22) && !g.automatic());
  CHECK(g.for_tune(true).db == 22 && g.for_tune(false).db == 22 && !g.for_tune(true).chip && g.asked_db() == 22);
  CHECK(fly(g, steady(-42), 6000, 26000, 20).empty() && g.picked_db() == GC::kMid);
  CHECK(g.size() > 4 && g.size() < 9);
  std::vector<cf> v(8192, cf(500, 0));
  for (int64_t t = 26100; t <= 26600; t += 50) watch_bank(g, v.data(), nullptr, v.size(), -1, t);
  CHECK(g.size() < 1);  // no stamp (the chip's own control): still read, and a DC line alone reads 0
  CHECK(g.set_by_hand(-1) && g.automatic() && g.for_tune(true).db == GC::kMid);
  // left to the app, banks not at its pick are not read: neither the collapse of a stream at another gain, nor any
  // bank without a stamp
  std::vector<cf> none;
  Chain(3).bank(none, 8192, -300, 30);
  for (int64_t t = 27000; t <= 28000; t += 2) CHECK(!watch_bank(g, none.data(), nullptr, none.size(), 30, t));
  for (int64_t t = 28002; t <= 29000; t += 2) CHECK(!watch_bank(g, none.data(), nullptr, none.size(), -1, t));
  CHECK(g.picked_db() == GC::kMid);
  // another carrier starts over
  g.watch_started(5740e6);
  CHECK(g.for_tune(true).db == GC::kTop && fly(g, steady(-6), 30000, 40000, 21).empty());
  // the app's control off: the chip's own, and a stream at the ceiling moves nothing
  g.set_enabled(false);
  CHECK(g.automatic() && g.for_tune(true).chip && g.for_tune(false).chip);
  CHECK(fly(g, steady(9), 50000, 55000, 22).empty() && g.picked_db() == GC::kTop && g.size() > GC::kDown);
  CHECK(g.set_by_hand(20) && !g.for_tune(true).chip && g.for_tune(true).db == 20);
}

int main(int argc, char **argv) {
  for (int i = 1; i < argc; i++) g_show = g_show || std::strcmp(argv[i], "--show") == 0;
  static const TestCase cases[] = {
      KP_CASE(gain_reads_the_level),
      KP_CASE(gain_looks_a_bank_through_in_stretches),
      KP_CASE(gain_on_steady_signals),
      KP_CASE(gain_on_a_fly_by),
      KP_CASE(gain_through_deep_fades),
      KP_CASE(gain_through_nulls),
      KP_CASE(gain_on_a_threshold),
      KP_CASE(gain_on_fast_swings),
      KP_CASE(gain_on_slow_swings),
      KP_CASE(gain_on_short_swings_under_the_up_line),
      KP_CASE(gain_on_long_swings_under_the_up_line),
      KP_CASE(gain_on_laps),
      KP_CASE(gain_at_the_start),
      KP_CASE(gain_behind_a_wall),
      KP_CASE(gain_with_a_late_write),
      KP_CASE(gain_with_two_paths),
      KP_CASE(gain_reads_the_chips_stamps),
      KP_CASE(gain_with_short_dips),
      KP_CASE(gain_at_40_msps),
      KP_CASE(gain_held_at_40_msps_off_centre),
      KP_CASE(gain_is_the_apps_the_hands_or_the_chips),
  };
  if (g_show) std::printf("%-56s %3s  %7s  %7s   %s\n", "trace", "steps", "low s", "high s", "steps (s -> dB)");
  run_cases(cases, argc, argv);
  std::printf("kp_gain_tests: %d checks, %d failed\n", g_checks, g_failed);
  return g_failed ? 1 : 0;
}
