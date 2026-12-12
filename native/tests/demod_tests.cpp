// kp_demod_tests: the front end's demod() half by itself (video.h, demod.cpp) and its channel filter
// (channel_filter.h), on carriers made here: what the discriminator reads at 20 MS/s and at 40 MS/s (through the
// halfband), and that a stream comes out the same however it is cut into calls (ctest: "demod"). Plain checks, as
// in radio_tests.cpp. KP_TEST_VERBOSE: every case's numbers.
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <functional>
#include <vector>

#include "channel_filter.h"
#include "video.h"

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

// A case's numbers are printed when it failed, or for all cases with KP_TEST_VERBOSE set.
static bool shown(bool ok) { return !ok || std::getenv("KP_TEST_VERBOSE"); }

// Numbers spread evenly over [0, 1), the same from run to run (xorshift).
struct Random {
  uint64_t x;
  double uniform() {
    x ^= x << 13;
    x ^= x >> 7;
    x ^= x << 17;
    return static_cast<double>(x >> 11) * (1.0 / 9007199254740992.0);
  }
};

// ---------------------------------------------------------------------------------------- the signal
constexpr double kSize = 1000;  // the carrier's size, as a strong signal's samples are

// n samples of an FM carrier at the rate fs: at sample i it is centre + mhz(i) MHz above the stream's centre. On
// top of `own`, the stream's own offset (the adapter's DC line).
static std::vector<cf> carrier(double fs, size_t n, double centre, const std::function<double(size_t)> &mhz, cf own = {}) {
  std::vector<cf> x(n);
  double ph = 0;
  for (size_t i = 0; i < n; i++) {
    ph = std::remainder(ph + 2 * M_PI * (centre + mhz(i)) * 1e6 / fs, 2 * M_PI);
    x[i] = own + cf(static_cast<float>(kSize * std::cos(ph)), static_cast<float>(kSize * std::sin(ph)));
  }
  return x;
}

// A second carrier on top, one that stands still: `size` of the first one's, mhz above the stream's centre.
static void add_carrier(std::vector<cf> &x, double fs, double mhz, double size) {
  for (size_t i = 0; i < x.size(); i++) {
    const double ph = std::remainder(2 * M_PI * mhz * 1e6 / fs * static_cast<double>(i), 2 * M_PI);
    x[i] += cf(static_cast<float>(size * kSize * std::cos(ph)), static_cast<float>(size * kSize * std::sin(ph)));
  }
}

// The stream through demod(), in calls of the lengths that next() gives (the last one cut to what is left).
static std::vector<float> demod(FrontEnd &fe, const std::vector<cf> &x, const std::function<size_t()> &next) {
  std::vector<float> all, d;
  for (size_t at = 0; at < x.size();) {
    const size_t n = std::min(next(), x.size() - at);
    fe.demod(x.data() + at, n, d);
    all.insert(all.end(), d.begin(), d.end());
    at += n;
  }
  return all;
}

// A front end for demod() alone: no pictures wanted, and no channel filter unless asked for (with one the stream
// comes 11 samples later, filter in or out).
static FrontEnd front_end(double fs, double centre_mhz, bool with_filter = false) {
  DecoderOpts o;
  o.channel_filter = with_filter;
  return FrontEnd(fs, centre_mhz * 1e6, [](const Frame &) {}, o);
}

// The largest |a - b| from sample `from` on (a and b as long as each other).
static double apart(const std::vector<float> &a, const std::vector<float> &b, size_t from) {
  double worst = 0;
  for (size_t i = from; i < std::min(a.size(), b.size()); i++) worst = std::max(worst, std::fabs(double(a[i]) - b[i]));
  return worst;
}

// ---------------------------------------------------------------------------------------- the tests

// A carrier that stands still comes out as its distance from where the front end is tuned, in MHz: one output a
// sample at 20 MS/s, one for every two at 40 MS/s. With the stream's own offset in it too, once the front end has
// followed that (it takes a third of what is left with every 4096 samples).
static void a_carrier_reads_its_distance() {
  for (const double fs : {20e6, 40e6}) {
    const double tuned = fs / 4e6;  // 5 MHz above the stream's centre at 20 MS/s, 10 at 40
    for (const double f0 : {-3.0, -0.5, 0.0, 1.25, 3.0}) {
      const size_t n = 40 * 8192;
      const auto x = carrier(fs, n, tuned + f0, [](size_t) { return 0.0; }, cf(40, -25));
      FrontEnd fe = front_end(fs, tuned);
      const auto d = demod(fe, x, [] { return size_t(8192); });
      const size_t want = fs >= 40e6 ? n / 2 : n, settled = want * 3 / 4;
      double worst = 0;
      for (size_t i = settled; i < d.size(); i++) worst = std::max(worst, std::fabs(d[i] - f0));
      const bool ok = d.size() == want && worst < 0.005;
      CHECK(ok);
      if (shown(ok))
        std::printf("%2.0f MS/s, carrier %+5.2f MHz from the tuning: %zu outputs (%zu wanted), off by %.5f MHz at the most\n",
                    fs / 1e6, f0, d.size(), want, worst);
    }
  }
}

// A carrier that moves is followed: the output is where the carrier was, as late as the halfband makes it (its 23
// taps: 11 samples of the stream, and the discriminator's half step). And at 40 MS/s what is outside the halfband's
// band does not come through: with a second carrier a third the size 15 MHz above the tuning, the output is
// within 0.02 MHz of where the first one was (unfiltered, the halving would fold the second onto the first, and
// the output would be a MHz off).
static void a_moving_carrier_is_followed() {
  for (const double fs : {20e6, 40e6}) {
    for (const bool second : {false, true}) {
      if (second && fs < 40e6) continue;
      const double tuned = fs / 4e6;
      const auto f = [fs](double i) { return 2.0 * std::sin(2 * M_PI * 15.7e3 * i / fs); };
      auto x = carrier(fs, 24 * 8192, tuned, [&](size_t i) { return f(static_cast<double>(i)); });
      if (second) add_carrier(x, fs, tuned + 15, 0.33);
      FrontEnd fe = front_end(fs, tuned);
      const auto d = demod(fe, x, [] { return size_t(8192); });
      double worst = 0;
      for (size_t j = 100; j < d.size(); j++) {
        // (the carrier's frequency at sample i is what turns it from sample i - 1 to i: output j is that turn for
        // i = j at 20 MS/s, and at 40 MS/s the mean of the two turns about 2 j - 11.5)
        const double at = fs >= 40e6 ? 2.0 * j - 11.5 : static_cast<double>(j);
        worst = std::max(worst, std::fabs(d[j] - f(at)));
      }
      const bool ok = worst < (second ? 0.02 : 0.01);
      CHECK(ok);
      if (shown(ok))
        std::printf("%2.0f MS/s, a carrier swinging 2 MHz either way%s: off by %.5f MHz at the most\n", fs / 1e6,
                    second ? ", another 15 MHz above the tuning" : "", worst);
    }
  }
}

// The stream cut into calls of other lengths: as many outputs as cut into whole banks, and the same ones. Bit for
// bit where the cuts fall on whole chunks of 4096 (the front end then does the very same work). Elsewhere within
// 0.01 MHz: the stream's own offset is taken as each chunk's mean, so other cuts make it a little different (a
// thousandth of the carrier at the most), and nothing else may differ: a sample in the wrong place is a MHz. Odd
// lengths have chunks begin at the halfband's odd places and end without the odd one. At 40 MS/s with the second
// carrier outside the halfband's band, as above: a tap on the wrong sample lets some of it through.
// (No cut here leaves a chunk of a few samples: such a chunk's mean is no offset but the carrier itself, and the
// samples after it are the worse for it. The radio's calls are whole banks.)
static void the_stream_cut_anywhere() {
  for (const double fs : {20e6, 40e6}) {
    for (const bool with_filter : {false, true}) {
      const double tuned = fs / 4e6;
      const size_t n = 60 * 8192 + 1234;
      auto x = carrier(fs, n, tuned, [fs](size_t i) {
        return 2.0 * std::sin(2 * M_PI * 15.7e3 * i / fs) + 0.3 * std::sin(2 * M_PI * 1.1e6 * i / fs);
      });
      if (fs >= 40e6) add_carrier(x, fs, tuned + 15, 0.33);
      const auto run = [&](const std::function<size_t()> &next) {
        FrontEnd fe = front_end(fs, tuned, with_filter);
        return demod(fe, x, next);
      };
      const auto banks = run([] { return size_t(8192); });
      const size_t want = fs >= 40e6 ? n / 2 : n;
      CHECK(banks.size() == want);
      struct Cut {
        const char *name;
        bool whole;  // the cuts fall on whole chunks
        std::function<size_t()> next;
      };
      Random rng{0x9e3779b97f4a7c15ull};
      size_t k = 0;
      const Cut cuts[] = {
          {"65536", true, [] { return size_t(65536); }},
          {"4096", true, [] { return size_t(4096); }},
          {"2049", false, [] { return size_t(2049); }},
          {"8191", false, [] { return size_t(8191); }},
          {"12287", false, [] { return size_t(12287); }},
          {"4095 and 2049 by turns", false, [&k] { return size_t(k++ % 2 ? 2049 : 4095); }},
          {"2001 to 4096", false, [&rng] { return size_t(2001 + rng.uniform() * 2096); }},
      };
      for (const Cut &c : cuts) {
        const auto d = run(c.next);
        const double off = apart(banks, d, 0);
        const bool ok = d.size() == want && (c.whole ? d == banks : off < 0.01);
        CHECK(ok);
        if (shown(ok))
          std::printf("%2.0f MS/s%s, calls of %s: %zu outputs (%zu wanted), %.6f MHz from whole banks' at the most\n",
                      fs / 1e6, with_filter ? " (channel filter there, out)" : "", c.name, d.size(), want, off);
      }
    }
  }
}

// The channel filter by itself, in: what is inside its width goes through whole, what is well outside does not, and
// a stream cut into chunks of any length comes out as it does in whole ones (to a few parts in a million: the
// same sums, but the compiler may take a chunk's last samples in another order than the rest). At its narrowest
// and at its widest.
static void the_channel_filter_cut_anywhere() {
  constexpr int P = ChannelFilter::kHistory;
  constexpr double fs = 20e6;
  for (const float depth : {1.2f, 2.2f}) {  // sync depths that ask for 7 and for 13 MHz
    // a stream of three tones: 1 MHz (inside), 9 MHz (outside), and one at the stream's centre in Q alone
    const size_t n = 50000;
    std::vector<float> r(n), q(n);
    for (size_t i = 0; i < n; i++) {
      r[i] = static_cast<float>(600 * std::cos(2 * M_PI * 1e6 * i / fs) + 300 * std::cos(2 * M_PI * 9e6 * i / fs));
      q[i] = static_cast<float>(600 * std::sin(2 * M_PI * 1e6 * i / fs) + 150);
    }
    float width = 0;
    const auto run = [&](const std::function<size_t()> &next) {
      ChannelFilter f(fs, true);
      const ChannelFilter::Sync s{false, 10.f, -4.f, -4.f + depth, depth, 1.f};
      for (int k = 0; k < 20; k++) f.steer(s, 0.1);
      f.retune();
      width = f.in_use().width;
      std::vector<float> out_r, out_q, cr, cq;
      for (size_t at = 0; at < n;) {
        const size_t m = std::min(next(), n - at);
        cr.assign(m + P, 0.f);
        cq.assign(m + P, 0.f);
        std::copy(r.begin() + at, r.begin() + at + m, cr.begin() + P);
        std::copy(q.begin() + at, q.begin() + at + m, cq.begin() + P);
        const ChannelFilter::Stream o = f.run(cr.data(), cq.data(), static_cast<int>(m));
        out_r.insert(out_r.end(), o.r, o.r + m);
        out_q.insert(out_q.end(), o.q, o.q + m);
        at += m;
      }
      return std::pair(out_r, out_q);
    };
    const auto whole = run([] { return size_t(2048); });
    // what comes out: the 1 MHz tone at its size, 11 samples late (the filter's 23 taps), the 9 MHz one all but
    // gone, Q's own level as it was
    double worst = 0;
    for (size_t i = 100; i < n; i++) {
      const double t = static_cast<double>(i) - P / 2;
      worst = std::max(worst, std::fabs(whole.first[i] - 600 * std::cos(2 * M_PI * 1e6 * t / fs)));
      worst = std::max(worst, std::fabs(whole.second[i] - (600 * std::sin(2 * M_PI * 1e6 * t / fs) + 150)));
    }
    const bool filtered = width == (depth < 2 ? 7.f : 13.f) && worst < 0.01 * 600;
    CHECK(filtered);
    if (shown(filtered)) std::printf("channel filter %2.0f MHz wide: %.1f of 600 from the tone inside it at the most\n", width, worst);
    Random rng{0x2545f4914f6cdd1dull};
    size_t k = 0;
    const std::pair<const char *, std::function<size_t()>> cuts[] = {
        {"4096", [] { return size_t(4096); }},   {"2047", [] { return size_t(2047); }},
        {"1664", [] { return size_t(1664); }},   {"13", [] { return size_t(13); }},
        {"1 to 5", [&k] { return size_t(1 + k++ % 5); }},
        {"1 to 3000", [&rng] { return size_t(1 + rng.uniform() * 3000); }},
    };
    for (const auto &[name, next] : cuts) {
      const auto d = run(next);
      const double off = std::max(apart(whole.first, d.first, 0), apart(whole.second, d.second, 0));
      const bool ok = d.first.size() == n && d.second.size() == n && off < 0.01;
      CHECK(ok);
      if (shown(ok)) std::printf("channel filter %2.0f MHz wide, chunks of %s: %.6f of 600 from whole chunks' at the most\n", width, name, off);
    }
  }
}

int main() {
  a_carrier_reads_its_distance();
  a_moving_carrier_is_followed();
  the_stream_cut_anywhere();
  the_channel_filter_cut_anywhere();
  std::printf("demod: %d checks, %d failed\n", g_checks, g_failed);
  return g_failed ? 1 : 0;
}
