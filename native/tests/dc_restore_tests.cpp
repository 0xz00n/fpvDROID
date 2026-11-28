// kp_dc_tests: the adapter's DC filter undone (dc_restore.h), on an FM video carrier made here and put through a
// model of the chip: its DC filter, its clipping, its steps of gain (ctest: "dc"). Plain checks, as in
// radio_tests.cpp. KP_TEST_VERBOSE: every case's numbers; KP_TEST_DEBUG: the time constant's measurement, look by
// look.
#include <algorithm>
#include <cmath>
#include <complex>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <vector>

#include "dc_restore.h"
#include "log.h"

using namespace kp;
using cf = std::complex<float>;

static int g_checks = 0, g_failed = 0;
#define CHECK(c)                                                                  \
  do {                                                                            \
    g_checks++;                                                                   \
    if (!(c)) {                                                                   \
      g_failed++;                                                                 \
      std::fprintf(stderr, "%s:%d: CHECK failed: %s\n", __FILE__, __LINE__, #c);  \
    }                                                                             \
  } while (0)

// A case's numbers are printed when it failed, or for all cases with KP_TEST_VERBOSE set.
static bool shown(bool ok) { return !ok || std::getenv("KP_TEST_VERBOSE"); }

// Noise that is the same from run to run (xorshift, Box-Muller).
struct Noise {
  uint64_t x;
  double uniform() {
    x ^= x << 13;
    x ^= x >> 7;
    x ^= x << 17;
    return static_cast<double>(x >> 11) * (1.0 / 9007199254740992.0);
  }
  cf normal(double sd) {
    const double r = sd * std::sqrt(-2 * std::log(1 - uniform())), ph = 2 * M_PI * uniform();
    return cf(static_cast<float>(r * std::cos(ph)), static_cast<float>(r * std::sin(ph)));
  }
};

// ---------------------------------------------------------------------------------------- the signal
// Lines of video as an FM carrier, 1000 in size: where the carrier is, in MHz from the stream's centre (the chip's
// DC point), sample by sample. The sync tip sits `tip` MHz from the DC point, as a camera's does at 20 MS/s when
// its channel is 2 MHz off the adapter's grid; the porch 1.3 MHz above it, a grey picture 2.4 MHz above, with two
// bright bars a line (sharp steps, as OSD letters are). At 20 MS/s, or the same signal at 40 (x20: 2).
static constexpr double kFs = 20e6;
static constexpr int kLine = 1271;      // samples at 20 MS/s (63.55 us)
static constexpr float kSize = 1000.f;  // of the 2047 the chip's samples go to

struct Carrier {
  std::vector<float> mhz;  // where the carrier is
  std::vector<cf> x;       // the carrier
  int x20 = 1;             // its rate, in 20 MS/s
  double fs() const { return x20 * kFs; }
  // which sample of its line, as counted at 20 MS/s, sample i is
  int in_line(size_t i) const { return static_cast<int>(i % static_cast<size_t>(kLine * x20)) / x20; }
};

static Carrier video(double seconds, double tip = 0.2, int x20 = 1) {
  Carrier c;
  c.x20 = x20;
  const size_t per_line = static_cast<size_t>(kLine * x20);
  const size_t n = static_cast<size_t>(seconds * c.fs()) / per_line * per_line;
  c.mhz.resize(n);
  c.x.resize(n);
  double ph = 0.3;
  for (size_t i = 0; i < n; i++) {
    const int k = c.in_line(i);
    const size_t line = i / per_line;
    double f = tip + 2.4 + 0.5 * std::sin(0.013 * static_cast<double>(line));  // the picture: a grey that drifts
    if (k < 94) f = tip;                                                       // sync tip, 4.7 us
    else if (k < 188) f = tip + 1.3;                                           // back porch
    else if ((k >= 500 && k < 506) || (k >= 800 && k < 812)) f = tip + 4.0;    // bright bars
    c.mhz[i] = static_cast<float>(f);
    ph += 2 * M_PI * f * 1e6 / c.fs();
    if (ph > M_PI) ph -= 2 * M_PI;
    c.x[i] = cf(static_cast<float>(kSize * std::cos(ph)), static_cast<float>(kSize * std::sin(ph)));
  }
  return c;
}

// ---------------------------------------------------------------------------------------- the chip
// What the RTL8812BU makes of a carrier: its mixer's offset added, its gain dropped to 0.3 for 12 us every
// `dip_every` samples (0: never; up to sample `dips_until`), a running mean of tau_us taken off (the filter is
// behind the gain: what it holds does not jump with it); then noise, an offset of its own (the stream's DC line: a
// real one's is 10 of the 2047, a hundredth to a twentieth of a strong carrier), and I and Q each cut off at
// `limit` (0: not).
struct Chip {
  double tau_us = 5.6;
  float limit = 0;
  int dip_every = 0;
  size_t dips_until = static_cast<size_t>(-1);
  double noise_sd = 2;  // a component's, against a carrier of kSize: 51 dB under it
  cf mixer{10, -8};     // 1.3 % of the carrier, as on a strong capture
  cf own{-30, 15};      // 3.4 % of the carrier
};

static std::vector<cf> through(const Carrier &c, const Chip &chip) {
  const std::vector<cf> &x = c.x;
  std::vector<cf> y(x.size());
  const float g = static_cast<float>(1 / (chip.tau_us * 1e-6 * c.fs()));
  cf mean = chip.mixer;
  Noise nz{0x9e3779b97f4a7c15ull};
  const size_t dip_for = static_cast<size_t>(240 * c.x20);
  for (size_t i = 0; i < x.size(); i++) {
    const bool dip = chip.dip_every && i < chip.dips_until && i % static_cast<size_t>(chip.dip_every) < dip_for;
    const cf in = (dip ? 0.3f : 1.f) * (x[i] + chip.mixer);
    mean += g * (in - mean);
    cf v = in - mean + nz.normal(chip.noise_sd) + chip.own;
    if (chip.limit > 0)
      v = cf(std::clamp(v.real(), -chip.limit, chip.limit), std::clamp(v.imag(), -chip.limit, chip.limit));
    y[i] = v;
  }
  return y;
}

// ---------------------------------------------------------------------------------------- what the picture gets
// A discriminator, as the front end's: where the carrier is from one sample to the next, MHz.
static std::vector<float> discriminate(const std::vector<cf> &x, double fs = kFs) {
  std::vector<float> d(x.size(), 0.f);
  for (size_t i = 1; i < x.size(); i++)
    d[i] = static_cast<float>(std::arg(x[i] * std::conj(x[i - 1])) * fs / (2 * M_PI) / 1e6);
  return d;
}

// How far the discriminator is from where the carrier was, RMS in MHz, over the picture's left part (9.5 to 25 us
// after each sync's leading edge: where the stripes are) and over its right part (40 to 60 us), from `from` on.
// The stream's own offset taken off first, as the front end takes it off.
struct Off {
  double left, right;
};
static Off off(std::vector<cf> x, const Carrier &c, size_t from, cf own = Chip{}.own) {
  for (cf &v : x) v -= own;
  const std::vector<float> d = discriminate(x, c.fs());
  double l = 0, r = 0;
  size_t nl = 0, nr = 0;
  for (size_t i = from; i < d.size(); i++) {
    const int k = c.in_line(i);
    // (not across the bright bars' edges, where one sample's step is the carrier's own)
    if ((k >= 498 && k < 508) || (k >= 798 && k < 814)) continue;
    const double e = d[i] - c.mhz[i];
    if (k >= 190 && k < 500) l += e * e, nl++;
    else if (k >= 814 && k < 1200) r += e * e, nr++;
  }
  return {std::sqrt(l / std::max<size_t>(nl, 1)), std::sqrt(r / std::max<size_t>(nr, 1))};
}

static std::vector<cf> restored(std::vector<cf> y, DcRestore &dc) {
  dc.ease_over(0.05);  // (the half second it takes by itself has a test of its own: these signals are short)
  // in blocks of a size the stream's banks may have: not a multiple of anything
  for (size_t at = 0; at < y.size(); at += 8188) dc.run(y.data() + at, std::min<size_t>(8188, y.size() - at));
  return y;
}

static constexpr size_t kSettled = static_cast<size_t>(0.08 * kFs) / kLine * kLine;  // 80 ms in: the mean is in full

// ---------------------------------------------------------------------------------------- tests
// The chip's filter leaves stripes at the picture's left edge, with the sync tip 0.05 MHz from the DC point: the
// discriminator off by 0.16 MHz there, a twentieth of the picture's swing. Put back with the chip's time constant,
// they are gone: what is left is the stream's noise, and the right of the picture is as it was.
static void the_stripes_at_the_left_edge_go() {
  const Carrier c = video(0.25, 0.05);
  const std::vector<cf> y = through(c, Chip{});
  DcRestore dc;
  dc.measure(false);
  dc.reset(kFs);
  const std::vector<cf> z = restored(y, dc);
  const Off before = off(y, c, kSettled), after = off(z, c, kSettled);
  const DcRestore::Stats s = dc.stats();
  const bool ok = before.left > 0.1 && after.left < 0.2 * before.left && after.right < before.right + 0.004 &&
                  s.put_back > s.seen * 9 / 10 && s.clipped == 0 && s.gain_steps == 0;
  CHECK(ok);
  if (shown(ok))
    std::printf("stripes: left of the picture off by %.3f MHz as the chip gives it, %.3f put back; right %.3f, %.3f; "
                "put back on %.0f %%, clipped %.0f %%, gain steps %llu\n",
                before.left, after.left, before.right, after.right, 100.0 * s.put_back / s.seen,
                100.0 * s.clipped / s.seen, (unsigned long long)s.gain_steps);
}

// A sync tip that sits further from the DC point loses less to the chip, and what is put back is right there too
// (down to the stream's noise, 0.011 MHz, where there was little to begin with: nothing is added); and one right
// on it, where the carrier stands still and the chip takes most of it.
static void wherever_the_sync_tip_sits() {
  bool all = true;
  for (double tip : {0.0, 0.05, 0.4, 0.9, -0.3}) {
    const Carrier c = video(0.2, tip);
    const std::vector<cf> y = through(c, Chip{});
    DcRestore dc;
    dc.measure(false);
    dc.reset(kFs);
    const Off before = off(y, c, kSettled), after = off(restored(y, dc), c, kSettled);
    const bool ok = after.left < std::max(0.3 * before.left, 0.016) && after.right < before.right + 0.004;
    all = all && ok;
    if (shown(ok))
      std::printf("tip %+.2f MHz from the DC point: left off by %.3f MHz, %.3f put back; right %.3f, %.3f\n", tip,
                  before.left, after.left, before.right, after.right);
  }
  CHECK(all);
}

// The chip's filter is not as long at every gain (one adapter on a phone: 4.5 us at 15 dB, 7 to 7.7 us at 0 dB),
// and the radio changes the gain while the stream runs. What was measured at a gain is kept for it: back at that
// gain, the time constant is that one at once. A gain not seen before keeps what there is; reset() forgets the
// stream, not the adapter.
static void a_time_constant_for_each_gain() {
  DcRestore dc;
  dc.reset(kFs);
  dc.at_gain(15);
  dc.set_tau(4.5e-6);  // as if measured at 15 dB
  dc.at_gain(0);
  const bool kept_new = std::fabs(dc.tau() - 4.5e-6) < 1e-9;
  dc.set_tau(7.2e-6);  // measured at 0 dB
  dc.at_gain(15);
  const bool back15 = std::fabs(dc.tau() - 4.5e-6) < 1e-9;
  dc.at_gain(15);
  const bool same = std::fabs(dc.tau() - 4.5e-6) < 1e-9;
  dc.at_gain(0);
  const bool back0 = std::fabs(dc.tau() - 7.2e-6) < 1e-9;
  dc.reset(kFs);
  dc.at_gain(15);
  const bool after_reset = std::fabs(dc.tau() - 4.5e-6) < 1e-9;
  const bool ok = kept_new && back15 && same && back0 && after_reset;
  CHECK(ok);
  if (shown(ok))
    std::printf("a time constant for each gain: a new gain keeps it %s, back at 15 dB %s, again %s, back at 0 dB %s, "
                "after reset() %s\n",
                kept_new ? "yes" : "no", back15 ? "yes" : "no", same ? "yes" : "no", back0 ? "yes" : "no",
                after_reset ? "yes" : "no");
}

// The mean is eased in over half a second: 0.15 s into a strong signal a quarter of it is put back and the stripes
// are mostly there still, after 0.6 s they are gone. (A signal at the edge of strong, with the mean in and out,
// must not have the picture's brightness moving with it.)
static void the_mean_is_eased_in() {
  const Carrier c = video(0.8, 0.05);
  std::vector<cf> y = through(c, Chip{});
  const std::vector<cf> raw = y;
  DcRestore dc;
  dc.measure(false);
  dc.reset(kFs);
  for (size_t at = 0; at < y.size(); at += 8188) dc.run(y.data() + at, std::min<size_t>(8188, y.size() - at));
  auto left = [&](const std::vector<cf> &v, double from_s, double to_s) {
    const long a = static_cast<long>(static_cast<size_t>(from_s * kFs) / kLine * kLine);
    const long b = static_cast<long>(static_cast<size_t>(to_s * kFs) / kLine * kLine);
    const Carrier part{std::vector<float>(c.mhz.begin() + a, c.mhz.begin() + b), {}};
    return off(std::vector<cf>(v.begin() + a, v.begin() + b), part, kLine).left;
  };
  const double as_it_came = left(raw, 0.6, 0.8), early = left(y, 0.1, 0.2), late = left(y, 0.6, 0.8);
  const bool ok = early > 0.5 * as_it_came && early < 0.95 * as_it_came && late < 0.2 * as_it_came;
  CHECK(ok);
  if (shown(ok))
    std::printf("eased in: left off by %.3f MHz as it came; %.3f with the mean put back 0.1 to 0.2 s in, %.3f "
                "after 0.6 s\n",
                as_it_came, early, late);
}

// A gain that keeps still is not taken for one that steps. At a sync tip near the DC point the chip's filter takes
// the carrier away and the stream's size sags, to a quarter in power within 3 us with a filter of 3.7 us (the
// chip's at 15 dB on a phone), and comes back when the carrier moves off: that is the filter, not the gain. The
// stage stays at work all through, on a clean stream and on one with the noise of a strong signal on a phone.
static void a_gain_that_keeps_still() {
  bool all = true;
  for (double tau_us : {3.7, 5.6})
    for (double tip : {0.02, 0.15, 0.3})
      for (double noise : {2.0, 80.0}) {
        const Carrier c = video(0.2, tip);
        Chip chip;
        chip.tau_us = tau_us;
        chip.noise_sd = noise;
        const std::vector<cf> y = through(c, chip);
        DcRestore dc;
        dc.set_tau(tau_us * 1e-6);
        dc.measure(false);
        dc.reset(kFs);
        const Off before = off(y, c, kSettled), after = off(restored(y, dc), c, kSettled);
        const DcRestore::Stats s = dc.stats();
        // (with that noise the discriminator is 0.36 MHz off by itself, with and without)
        const bool ok = s.gain_steps == 0 && s.put_back > s.seen * 9 / 10 && after.left < before.left + 0.005;
        all = all && ok;
        if (shown(ok))
          std::printf("a chip of %.1f us, tip %+.2f MHz, noise %.0f: %llu steps of the gain seen, put back on %.0f %%; "
                      "left off by %.3f MHz, %.3f put back\n",
                      tau_us, tip, noise, (unsigned long long)s.gain_steps, 100.0 * s.put_back / s.seen, before.left,
                      after.left);
      }
  CHECK(all);
}

// A signal too strong for the chip: I and Q cut off at 0.93 of the carrier. The cut samples are made up, and the
// stripes go as on a whole stream; so does half of what the cutting itself does to the rest of the picture.
static void a_clipped_stream() {
  const Carrier c = video(0.25);
  Chip chip;
  chip.limit = 0.93f * kSize;
  const std::vector<cf> y = through(c, chip);
  DcRestore dc;
  dc.measure(false);
  dc.reset(kFs);
  const std::vector<cf> z = restored(y, dc);
  const Off before = off(y, c, kSettled), after = off(z, c, kSettled);
  const DcRestore::Stats s = dc.stats();
  const bool ok = before.left > 0.03 && after.left < 0.6 * before.left && after.right < before.right &&
                  s.clipped > s.seen * 8 / 10;
  CHECK(ok);
  if (shown(ok))
    std::printf("clipped: left off by %.3f MHz, %.3f put back; right %.3f, %.3f; clipped %.0f %% of the time\n",
                before.left, after.left, before.right, after.right, 100.0 * s.clipped / s.seen);
}

// The chip's own gain control: its gain dropped 10 dB for 12 us every 0.37 ms, and the mixer's offset, which is
// ahead of that gain, with it. The chip's filter takes each step of that offset out again; with the filter undone
// it would be back for as long as the gain is down. So while the gain steps the stream is left as it came, sample
// for sample, and once it has kept still for 20 ms the mean is eased back in and the stripes go again.
static void steps_of_the_chips_gain() {
  const Carrier c = video(0.35);
  Chip chip;
  chip.dip_every = 7400;
  chip.dips_until = static_cast<size_t>(0.1 * kFs);
  const std::vector<cf> y = through(c, chip);
  DcRestore dc;
  dc.measure(false);
  dc.reset(kFs);
  const std::vector<cf> z = restored(y, dc);
  const size_t stepping = static_cast<size_t>(0.115 * kFs), back = static_cast<size_t>(0.19 * kFs) / kLine * kLine;
  const bool untouched = std::memcmp(y.data(), z.data(), stepping * sizeof(cf)) == 0;
  const Off before = off(y, c, back), after = off(z, c, back);
  const DcRestore::Stats s = dc.stats();
  const bool ok = untouched && after.left < 0.4 * before.left && after.right < before.right + 0.004 &&
                  s.gain_steps > 0 && !s.stepping && s.put_back > s.seen / 2 && s.put_back < s.seen * 3 / 4;
  CHECK(ok);
  if (shown(ok))
    std::printf("gain steps: %s while the gain steps (%llu steps seen); after it: left off by %.3f MHz, %.3f put "
                "back; right %.3f, %.3f; put back on %.0f %%\n",
                untouched ? "as it came" : "changed", (unsigned long long)s.gain_steps, before.left, after.left,
                before.right, after.right, 100.0 * s.put_back / s.seen);
}

// A weak signal (the carrier 8 dB over the noise in the stream) goes through as it came, sample for sample.
static void a_weak_signal_is_left_alone() {
  const Carrier c = video(0.1);
  Chip chip;
  chip.noise_sd = kSize / std::sqrt(2 * std::pow(10, 0.8));
  const std::vector<cf> y = through(c, chip);
  DcRestore dc;
  dc.reset(kFs);
  const std::vector<cf> z = restored(y, dc);
  const DcRestore::Stats s = dc.stats();
  const bool same = std::memcmp(y.data(), z.data(), y.size() * sizeof(cf)) == 0;
  CHECK(same && s.put_back == 0 && s.seen == y.size());
  if (shown(same))
    std::printf("weak: %s, put back on %llu samples of %llu\n", same ? "as it came" : "changed",
                (unsigned long long)s.put_back, (unsigned long long)s.seen);
}

// The chip's time constant is measured: taken as 5.6 us to begin with, it goes to an adapter's 7.2 us and to
// another's 4.4 us within two seconds of signal (to within a fifteenth), and the stripes are then gone as with the
// chip's own. (With KP_TEST_VERBOSE: what each time constant leaves, held fixed.)
static void the_time_constant_is_measured() {
  if (std::getenv("KP_TEST_VERBOSE")) {
    const Carrier c = video(0.25);
    const std::vector<cf> y = through(c, Chip{});
    std::printf("a chip of 5.6 us, the time constant held at:");
    for (double us : {4.4, 5.0, 5.6, 6.2, 6.8, 7.6}) {
      DcRestore dc;
      dc.set_tau(us * 1e-6);
      dc.measure(false);
      dc.reset(kFs);
      std::printf("  %.1f us: left off by %.4f MHz", us, off(restored(y, dc), c, kSettled).left);
    }
    std::printf("\n");
  }
  bool all = true;
  for (double chip_us : {7.2, 4.4}) {
    const Carrier c = video(2.0);
    Chip chip;
    chip.tau_us = chip_us;
    const std::vector<cf> y = through(c, chip);
    DcRestore dc;
    dc.reset(kFs);
    const std::vector<cf> z = restored(y, dc);
    const size_t late = static_cast<size_t>(1.7 * kFs) / kLine * kLine;
    const Off before = off(y, c, late), after = off(z, c, late);
    const double got = dc.stats().tau_us;
    const bool ok = got > 0.93 * chip_us && got < 1.07 * chip_us && after.left < 0.6 * before.left &&
                    dc.stats().measured >= 1;
    all = all && ok;
    if (shown(ok))
      std::printf("measured: the chip's %.1f us read as %.2f us (%u moves); left off by %.3f MHz, %.3f put back\n",
                  chip_us, got, dc.stats().measured, before.left, after.left);
  }
  CHECK(all);
  // ... and it stays where it is on a signal that says nothing: one that never comes near the DC point (its sync
  // tip 2.2 MHz from it, its picture 4.6)
  const Carrier far = video(1.0, 2.2);
  DcRestore dc;
  dc.reset(kFs);
  restored(through(far, Chip{}), dc);
  CHECK(dc.stats().tau_us == DcRestore::kTauS * 1e6);
  // ... and with the measurement turned off
  const Carrier c = video(1.0);
  Chip chip;
  chip.tau_us = 7.2;
  DcRestore fixed;
  fixed.measure(false);
  fixed.reset(kFs);
  restored(through(c, chip), fixed);
  CHECK(fixed.stats().tau_us == DcRestore::kTauS * 1e6 && fixed.stats().measured == 0);
}

// A busy picture: sharp steps of the carrier, and stretches where it stands, up to 5 MHz from the DC point (a
// quarter of the rate, where every third long stretch sits). `since`: samples since the carrier last moved; `jump`:
// by how much, MHz.
struct Busy {
  Carrier c;
  std::vector<int> since;
  std::vector<float> jump;
};
static Busy busy(double seconds, double tip = 0.2) {
  Busy b;
  const size_t n = static_cast<size_t>(seconds * kFs) / kLine * kLine;
  b.c.mhz.resize(n);
  b.c.x.resize(n);
  b.since.resize(n);
  b.jump.resize(n);
  Noise rnd{0x243f6a8885a308d3ull};
  double level = tip + 2.5, ph = 0.3;
  int left = 0, age = 0, longs = 0;
  float last = 0;
  for (size_t i = 0; i < n; i++) {
    const int k = static_cast<int>(i % kLine);
    double f;
    if (k < 188) {  // sync tip and porch, as video()'s
      f = k < 94 ? tip : tip + 1.3;
      age = k == 0 || k == 94 ? 0 : age + 1;
      last = 9;
    } else {
      if (left-- <= 0) {
        const double was = level;
        const bool stands = rnd.uniform() < 0.5;
        level = tip + 1.4 + 3.4 * rnd.uniform();
        if (stands && ++longs % 3 == 0) level = 5.0;
        left = stands ? 180 + static_cast<int>(60 * rnd.uniform()) : 30 + static_cast<int>(30 * rnd.uniform());
        age = 0;
        last = static_cast<float>(std::fabs(level - was));
      }
      f = level;
      age++;
    }
    b.c.mhz[i] = static_cast<float>(f);
    b.since[i] = age;
    b.jump[i] = last;
    ph += 2 * M_PI * f * 1e6 / kFs;
    if (ph > M_PI) ph -= 2 * M_PI;
    b.c.x[i] = cf(static_cast<float>(kSize * std::cos(ph)), static_cast<float>(kSize * std::sin(ph)));
  }
  return b;
}

// How far the discriminator is from where the carrier was (RMS, MHz; the stream's own offset taken off first), in
// the picture's right half: within 1.5 us after a step of more than 1 MHz, and where the carrier has stood for 6 us.
struct Parts {
  double stepped, stood;
};
static Parts parts(std::vector<cf> x, const Busy &b, size_t from) {
  for (cf &v : x) v -= Chip{}.own;
  const std::vector<float> d = discriminate(x);
  double a = 0, f = 0;
  size_t na = 0, nf = 0;
  for (size_t i = from; i < d.size(); i++) {
    if (static_cast<int>(i % kLine) < 480) continue;
    const double e = d[i] - b.c.mhz[i];
    if (b.since[i] >= 2 && b.since[i] <= 32 && b.jump[i] > 1) a += e * e, na++;
    else if (b.since[i] >= 120) f += e * e, nf++;
  }
  return {std::sqrt(a / std::max<size_t>(na, 1)), std::sqrt(f / std::max<size_t>(nf, 1))};
}

// In a busy picture the chip leaves a remnant after every sharp step, and that goes. Where the carrier has stood
// for 6 us the chip has left nothing, and nothing is put there: the mean's part that turns with the carrier goes
// back in step with it, sample by sample (held over a few samples it would be a faint pattern in every flat part
// of the picture), and a bright stretch 5 MHz from the DC point, where every fourth sample is the carrier at one
// place, is not taken for an offset of the stream's own.
static void a_flat_picture_stays_as_it_was() {
  const Busy b = busy(0.3);
  Chip chip;
  chip.noise_sd = 0.5;
  const std::vector<cf> y = through(b.c, chip);
  DcRestore dc;
  dc.measure(false);
  dc.reset(kFs);
  const Parts before = parts(y, b, 2 * kSettled), after = parts(restored(y, dc), b, 2 * kSettled);
  const bool ok = before.stepped > 0.008 && after.stepped < 0.5 * before.stepped && after.stood < before.stood + 0.0005;
  CHECK(ok);
  if (shown(ok))
    std::printf("busy picture: after a step off by %.4f MHz as the chip gives it, %.4f put back; where the carrier "
                "stands %.4f, %.4f\n",
                before.stepped, after.stepped, before.stood, after.stood);
}

// At 40 MS/s as at 20: the same carrier at twice the rate, through the same chip (and 0.018 MHz of the stream's
// noise in the discriminator).
static void at_40_ms_a_second() {
  const Carrier c = video(0.2, 0.2, 2);
  const std::vector<cf> y = through(c, Chip{});
  DcRestore dc;
  dc.measure(false);
  dc.reset(c.fs());
  const Off before = off(y, c, 2 * kSettled), after = off(restored(y, dc), c, 2 * kSettled);
  const bool ok = before.left > 0.03 && after.left < 0.7 * before.left;
  CHECK(ok);
  if (shown(ok)) std::printf("40 MS/s: left off by %.3f MHz, %.3f put back\n", before.left, after.left);
}

int main() {
  if (std::getenv("KP_TEST_DEBUG")) set_log_debug(true);
  the_stripes_at_the_left_edge_go();
  wherever_the_sync_tip_sits();
  the_mean_is_eased_in();
  a_time_constant_for_each_gain();
  a_gain_that_keeps_still();
  a_clipped_stream();
  steps_of_the_chips_gain();
  a_weak_signal_is_left_alone();
  the_time_constant_is_measured();
  a_flat_picture_stays_as_it_was();
  at_40_ms_a_second();
  std::printf("dc restore: %d checks, %d failed\n", g_checks, g_failed);
  return g_failed ? 1 : 0;
}
