// Tests of what the adapter adds to an antenna's samples itself, taken off them (dsp/adapter_lines.h): its DC line and its
// clock's are gone from what the combiner makes of two antennas and from what demod() reads of one, wherever the stream is
// cut and however the paths are delayed; and a signal that fades is not drawn, nor followed, by the clock's line. No adapter
// needed.
#include <cmath>
#include <complex>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <vector>

#include "adapter_lines.h"
#include "bank_paths.h"
#include "cases.h"
#include "combine.h"
#include "decoder_tests.h"
#include "half.h"

// So far from the middle of the stream is the clock's line where the hardware's centre is so many MHz (R8 watched: 5910).
static void where_the_clocks_line_is() {
  CHECK(AdapterLines::clock_from(5910e6) == 10e6 && AdapterLines::clock_from(5925e6) == -5e6);
  CHECK(AdapterLines::clock_from(5880e6) == 0);
}

// How far a line that turns so many times a sample has turned at sample i.
static std::complex<double> turned(double turns, size_t i) {
  return std::polar(1., 2 * M_PI * std::remainder(turns * static_cast<double>(i), 1.));
}

// How large the line `hz` from the middle of the stream x is, from sample `from` on.
static double line_in(const std::vector<cf> &x, double fs, double hz, size_t from) {
  std::complex<double> sum{};
  for (size_t i = from; i < x.size(); i++) sum += std::complex<double>(x[i]) * std::conj(turned(hz / fs, i));
  return std::abs(sum) / static_cast<double>(x.size() - from);
}

// Two antennas' samples of one weak carrier that wanders (in_a, in_b: how large it is there, counts), with noise on each,
// and in both the adapter's DC and its clock's line, that one `clocks` counts large.
static void two_antennas(size_t n, double fs, double clock_hz, float in_a, float in_b, float clocks, std::vector<cf> &a,
                         std::vector<cf> &b) {
  Noise noise{0x2545f4914f6cdd1dull};
  a.resize(n), b.resize(n);
  double ph = 0, f = 0;
  for (size_t i = 0; i < n; i++) {
    f += 0.1 * (1.7 * noise.normal2(1).first - f);
    ph = std::remainder(ph + 2 * M_PI * 0.1 + f, 2 * M_PI);
    const cf clock(turned(clock_hz / fs, i));
    const auto [ar, ai] = noise.normal2(10);
    const auto [br, bi] = noise.normal2(12);
    const cf carrier = std::polar(1.f, static_cast<float>(ph));
    a[i] = in_a * carrier + cf(static_cast<float>(ar), static_cast<float>(ai)) + cf(9, -4) + clocks * clock;
    b[i] = cf(0, in_b) * carrier + cf(static_cast<float>(br), static_cast<float>(bi)) + cf(-6, 7) + cf(0, clocks) * clock;
  }
}

// Neither line is left in what the combiner makes of them, combining or taking the better one: at 40 MS/s and at 20, in
// whole banks and in calls of any length, with either path delayed by the combiner (which moves its lines against the
// stream). Of the two paths laid out, and of a bank's words, in 16-bit floats on an arm64 core that has them.
static void neither_line_is_in_the_combined_stream() {
  constexpr size_t kBank = 8192, kLength = 40 * kBank;
  struct Case {
    double fs, clock_hz;
    bool best, whole;
    int lag;
    float in_a = 12, in_b = 10;  // (with less on antenna A Best takes B, and turns it)
  };
  for (const Case &c :
       {Case{40e6, 10e6, false, true, 0}, Case{40e6, -15e6, false, false, 0}, Case{20e6, 5e6, false, true, 0},
        Case{40e6, 10e6, true, true, 0}, Case{20e6, -5e6, true, false, 0, 12, 50}, Case{40e6, 5e6, false, true, 3},
        Case{40e6, 5e6, false, true, -3}}) {
    // (path B early by `lag`, or path A: the first half of the stream has the combiner measure that)
    const size_t early = static_cast<size_t>(std::abs(c.lag)), n = (c.lag ? 160 : 0) * kBank + kLength;
    std::vector<cf> a, b;
    two_antennas(n + early, c.fs, c.clock_hz, c.in_a, c.in_b, 3, a, b);
    (c.lag > 0 ? b : a).erase((c.lag > 0 ? b : a).begin(), (c.lag > 0 ? b : a).begin() + static_cast<std::ptrdiff_t>(early));
    a.resize(n), b.resize(n);
    std::vector<uint64_t> words(n);
    for (size_t i = 0; i < n; i++) words[i] = word_of(a[i], b[i]);
    for (const bool of_words : {false, true}) {
      Combiner comb;
      comb.reset({c.fs, 0.1 * c.fs, c.clock_hz}, c.best);
      Noise cuts{0x9e3779b97f4a7c15ull};
      IqBlock out;
      for (size_t at = 0; at < n;) {
        const size_t m = std::min(n - at, c.whole ? kBank : static_cast<size_t>(2001 + cuts.uniform() * 6000));
        if (of_words) {
          comb.process(reinterpret_cast<const uint8_t *>(&words[at]), m, half::cpu_has_fp16(), out);
#if defined(__aarch64__)
          if (out.half) for (size_t i = 0; i < m; i++) a[at + i] = cf(half::to32(out.r[i]), half::to32(out.i[i]));
          else
#endif
            std::copy_n(out.iq.begin(), m, a.begin() + static_cast<std::ptrdiff_t>(at));
        } else {
          comb.process(a.data() + at, b.data() + at, m);
        }
        at += m;
      }
      const size_t from = n - kLength / 2;
      const double dc = line_in(a, c.fs, 0, from), clock = line_in(a, c.fs, c.clock_hz, from);
      const Combiner::Stats s = comb.take_stats();
      const bool ok = dc < 0.4 && clock < 0.4 && s.lag == c.lag && s.active == (c.in_b > c.in_a);
      CHECK(ok);
      if (shown(ok))
        std::printf("%.0f MS/s, the clock at %+.0f MHz, %s%s%s, delay %d (%d): DC %.3f, clock %.3f left\n", c.fs / 1e6,
                    c.clock_hz / 1e6, c.best ? "Best" : "Combine", c.whole ? "" : ", calls of any length",
                    of_words ? out.half ? ", of words in 16-bit floats" : ", of words" : "", s.lag, c.lag, dc, clock);
    }
  }
}

// A strong signal that stands still where the clock's line is stays: no more is taken for that line than an adapter puts
// there, whatever size the samples have. The DC is taken off whole.
static void a_strong_signal_there_is_not_taken_for_it() {
  for (const double full_scale : {2048., 1.}) {
    AdapterLines lines(40e6, 10e6, full_scale);
    std::vector<cf> x(8192);
    for (size_t i = 0; i < x.size(); i++) x[i] = cf((200. * turned(0.25, i) + 50.) * (full_scale / 2048));
    for (int k = 0; k < 40; k++) lines.learn(AdapterLines::sum(x.data(), x.size()), x.size());
    const cf dc = 0.5f * (lines.now().at(0) + lines.now().at(2)), clock = 0.5f * (lines.now().at(0) - lines.now().at(2));
    const double counts = 2048 / full_scale;
    CHECK(std::abs(std::abs(clock) * counts - 4) < 0.01 && std::abs(std::complex<double>(dc) * counts - 50.) < 0.1);
  }
}

// Nor do the antennas' weights go by it: of a signal that only antenna B has, beside a clock's line that both have, A reads
// as having none, and the stream is B's. (Not told of it, A read 12 dB under its noise, for 21.) At 20 MS/s too, there
// with a line that lies outside the stream and is folded into it.
static void the_weights_do_not_go_by_the_clock() {
  constexpr size_t kBank = 8192, kBanks = 100;
  for (const Combiner::Stream &of : {Combiner::Stream{40e6, 4e6, 5e6}, Combiner::Stream{20e6, 2e6, -15e6}}) {
    std::vector<cf> a, b;
    two_antennas(kBanks * kBank, of.fs, of.clock_hz, 0, 10, 3.5, a, b);
    Combiner comb(of);
    for (size_t at = 0; at < a.size(); at += kBank) {
      if (at == a.size() / 2) comb.take_stats();
      comb.process(a.data() + at, b.data() + at, kBank);
    }
    const Combiner::Stats s = comb.take_stats();
    const bool ok = s.snr_a_db < -16 && std::fabs(s.snr_b_db + 5) < 2 && s.b_share > 0.9;
    CHECK(ok);
    if (shown(ok))
      std::printf("%.0f MS/s, a signal on B alone beside the clock: A %.1f dB, B %.1f, B's share %.2f\n", of.fs / 1e6,
                  s.snr_a_db, s.snr_b_db, s.b_share);
  }
}

// A picture sent to one antenna at 20 MS/s, its carrier in the middle of the stream, with the adapter's DC and its clock's
// line, 5 MHz over the carrier, where the signal has white: `clock_db` against the noise in 10 MHz. The signal is strong for
// kLead, then `cnr_db` against that noise until kBack, and strong again. What the decoder makes of it, told of the clock or
// not.
struct Faded {
  double white = 0;     // of the rows in the fade, as bright as a white one with specks in it (the picture's are grey), %
  float off = 0;        // how far the channel filter's middle went from the signal's, MHz
  double picture = 99; // so long after the signal was back nine lines in ten found their hsync, s
};
static Faded fade(double cnr_db, double clock_db, bool told, uint64_t seed, double seconds = 0.8) {
  const double kLead = 0.4, kBack = kLead + seconds, kEnd = kBack + 0.3, kClock = 5e6;
  const Signal s = moving_stripes(kEnd);
  Noise noise{0x2545f4914f6cdd1dull + seed * 977};
  DecoderOpts o;
  o.clock_hz = told ? kClock : 0;
  PictureOpts p;
  p.comb = p.follow_carrier = true;
  p.hold_frames = 2;
  Faded r;
  double t = 0, rows = 0, white = 0;
  FrontEnd fe(kFs, 0, [&](const Frame &f) {
    if (!f.finished() || t < kLead + 0.2 || t >= kBack) return;
    for (int y = 40; y < f.height - 40; y += 2, rows++) {
      int sum = 0;
      for (int x = 60; x < f.width - 60; x++) sum += f.data[4 * (y * f.width + x) + 1];
      white += sum > 180 * (f.width - 120);
    }
  }, o, p);
  Demodulated d;
  std::vector<cf> x(4096);
  const float line = static_cast<float>(std::pow(10, clock_db / 20));  // (noise of power 1 in 10 MHz)
  constexpr float kMiddle = kTip + 1.75f * (kBlank - kTip);
  const cf clock[4] = {{line, 0}, {0, line}, {-line, 0}, {0, -line}};
  double ph = 0;
  for (size_t at = 0; at + x.size() <= s.d.size(); at += x.size()) {
    t = static_cast<double>(at) / kFs;
    const double a = std::pow(10, (t < kLead || t >= kBack ? 20 : cnr_db) / 20);
    for (size_t i = 0; i < x.size(); i++) {
      ph = std::remainder(ph + 2 * M_PI * s.d[at + i] * 1e6 / kFs, 2 * M_PI);
      const auto [nr, ni] = noise.normal2(1);
      const cf signal(static_cast<float>(a * std::cos(ph) + nr), static_cast<float>(a * std::sin(ph) + ni));
      x[i] = 4.f * (signal + clock[i % 4]) + cf(6, -4);
    }
    fe.demod(x.data(), x.size(), d);
    fe.decode(d);
    const DecoderStats st = fe.stats();
    if (t >= kLead && st.filter_mhz > 0) r.off = std::max(r.off, std::fabs(st.filter_centre - kMiddle));
    if (t >= kBack && st.lock_recent > 0.9f) r.picture = std::min(r.picture, t - kBack);
  }
  r.white = 100 * white / std::max(rows, 1.);
  return r;
}

// Told of the clock, a signal 2 dB under its noise is drawn in its own greys, the channel filter stays on it, and the
// picture is there again with the signal. (Not told of it a quarter of the rows were white, the filter went 3.5 MHz off, and
// there was no picture any more, 20 dB over the noise.)
static void a_fade_is_not_drawn_by_the_clock() {
  for (const uint64_t seed : {1, 2}) {
    const Faded f = fade(-2, -3, true, seed);
    const bool ok = f.white < 1 && f.off <= 2 && f.picture < 0.1;
    CHECK(ok);
    if (!shown(ok)) continue;
    const Faded g = fade(-2, -3, false, seed);
    std::fprintf(stderr, "  a fade beside the clock's line: %.2f %% of the rows white, the filter %.1f MHz off, the picture back after %.2f s"
                 " (not told of the clock: %.2f, %.1f, %.2f)\n", f.white, f.off, f.picture, g.white, g.off, g.picture);
  }
}

int main(int argc, char **argv) {
  static const TestCase cases[] = {
      KP_CASE(where_the_clocks_line_is),
      KP_CASE(neither_line_is_in_the_combined_stream),
      KP_CASE(a_strong_signal_there_is_not_taken_for_it),
      KP_CASE(the_weights_do_not_go_by_the_clock),
      KP_CASE(a_fade_is_not_drawn_by_the_clock),
  };
  run_cases(cases, argc, argv);
  std::fprintf(stderr, "%d checks, %d failed\n", g_checks, g_failed);
  return g_failed ? 1 : 0;
}
