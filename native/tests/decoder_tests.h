// What the decoder's test programs share (kp_decoder_tests: decoder_tests.cpp, kp_weak_signal_tests:
// weak_signal_tests.cpp, kp_burst_lock_tests: burst_lock_tests.cpp, kp_torn_lines_tests: torn_lines_tests.cpp,
// kp_lost_samples_tests: lost_samples_tests.cpp, kp_picture_levels_tests: picture_levels_tests.cpp,
// kp_line_clock_tests: line_clock_tests.cpp, kp_drawn_levels_tests: drawn_levels_tests.cpp, kp_noise_filter_tests:
// noise_filter_tests.cpp, kp_half_lines_tests: half_lines_tests.cpp,
// kp_leaning_edges_tests: leaning_edges_tests.cpp, kp_first_lock_tests: first_lock_tests.cpp,
// kp_sync_levels_tests: sync_levels_tests.cpp):
// plain checks, as in radio_tests.cpp, a test signal made here, in grey or in colour, by itself or on a carrier with
// noise, and what a decoder makes of it.
#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <functional>
#include <utility>
#include <vector>

#include "video.h"

using namespace kp;

inline int g_checks = 0, g_failed = 0;
#define CHECK(c)                                                                  \
  do {                                                                            \
    g_checks++;                                                                   \
    if (!(c)) {                                                                   \
      g_failed++;                                                                 \
      std::fprintf(stderr, "%s:%d: CHECK failed: %s\n", __FILE__, __LINE__, #c);  \
    }                                                                             \
  } while (0)

// A case's numbers are printed when it failed, or for all cases with KP_TEST_VERBOSE set.
inline bool shown(bool ok) { return !ok || std::getenv("KP_TEST_VERBOSE"); }

// Noise that is the same from run to run: numbers spread evenly over [0, 1) (xorshift), and pairs of normal ones
// with the standard deviation sd (Box-Muller).
struct Noise {
  uint64_t x;
  double uniform() {
    x ^= x << 13;
    x ^= x >> 7;
    x ^= x << 17;
    return static_cast<double>(x >> 11) * (1.0 / 9007199254740992.0);
  }
  std::pair<double, double> normal2(double sd) {
    const double r = sd * std::sqrt(-2 * std::log(1 - uniform())), ph = 2 * M_PI * uniform();
    return {r * std::cos(ph), r * std::sin(ph)};
  }
};

// ---------------------------------------------------------------------------------------- the signal
// A grey picture as the decoder gets it: discriminator output in MHz at 20 MS/s, sync at the low end. Interlaced,
// with the vertical interval's equalising and broad pulses; no colour, no noise. NTSC, unless PAL is asked for (Tv).
constexpr double kFs = 20e6, kUs = kFs * 1e-6, kT = 63.5556 * kUs;  // samples
constexpr float kTip = -2.f, kBlank = 0.f, kGrey = 1.5f;
constexpr int kHalfLinesPerField = 525;

// A standard as the signals here are made to it (microseconds: after the hsync's edge).
struct Tv {
  const VideoStd &std;    // the decoder's name for it, and its picture window
  double line_us;
  int per_field;          // half lines in a field (odd: interlaced, each field half a line off the one before)
  int eq, broad;          // the vertical interval's half lines: equalising pulses, broad ones, equalising ones again
  double pic0, pic1;      // the picture on a line
  double sub_hz;          // colour: the subcarrier ...
  double burst0, burst1;  // ... its burst on the back porch ...
  bool v_switch;          // ... and PAL's way with it: V the other way round on every second line, and the burst 45
                          // degrees either side of the reference to say which
  float white;            // white above blanking, in sync depths (not the decoder's: VideoStd::white is tested by it)
  // ... with so many half lines in a field (an even number: fields that are all alike)
  constexpr Tv fields_of(int half_lines) const {
    Tv t = *this;
    t.per_field = half_lines;
    return t;
  }
  // How many fields so many seconds of it hold.
  constexpr double fields(double seconds) const { return seconds * 1e6 / (line_us * per_field / 2); }
};
inline constexpr Tv kNtscTv{kNtsc, 63.5556, kHalfLinesPerField, 6, 6, 9.4, 62.0, 3.579545e6, 5.3, 7.8, false,
                             100.f / 40};
inline constexpr Tv kPalTv{kPal, 64.0, 625, 5, 5, 10.5, 62.5, 4433618.75, 5.6, 7.85, true, 700.f / 300};
inline constexpr const Tv *kBothTv[] = {&kNtscTv, &kPalTv};
// ... with lines of whole samples (NTSC's 1271, not 1271.11; PAL's are 1280): a still picture is then the same in every
// frame, where on the other a line of it moves by up to a sample from one to the next, its sync and picture together
inline constexpr Tv kStillNtscTv = [] { Tv tv = kNtscTv; tv.line_us = 63.55; return tv; }();
inline constexpr const Tv *kBothStillTv[] = {&kStillNtscTv, &kPalTv};
// A decoder takes about this long to lock on, in seconds: a signal has a picture for every field after that.
constexpr double kLockS = 0.1;

// Where an edge of the signal is that falls between two samples: on the nearest one, or (exact) where it is, the
// sample it falls in taking part of the level either side. An NTSC line is 1271.11 samples long, so on whole ones a
// line lies up to half a sample off its place: exact, where it is measured how evenly the lines lie.
enum class Edges { whole, exact };

struct Signal {
  std::vector<float> d;
  Edges edges = Edges::whole;
  // [from, to) in samples, as far as it lies inside the signal
  void put(double from, double to, float level) {
    if (edges == Edges::whole) from = std::round(from), to = std::round(to);
    const int64_t a = std::max<int64_t>(0, static_cast<int64_t>(std::floor(from)));
    const int64_t b = std::min<int64_t>(static_cast<int64_t>(d.size()), static_cast<int64_t>(std::ceil(to)));
    for (int64_t i = a; i < b; i++) {
      const double part = std::min(to, i + 1.0) - std::max(from, static_cast<double>(i));
      d[i] = part >= 1 ? level : d[i] + static_cast<float>(part) * (level - d[i]);
    }
  }
};

// seconds of it. late(line): how many samples after its place on the grid that line (counted from the start)
// begins, for a transmitter whose line timing steps. damage(signal, line, start): called for every picture line
// once the signal is complete, with the sample its hsync begins at.
inline Signal video(double seconds, const std::function<double(int64_t)> &late,
                    const std::function<void(Signal &, int64_t, double)> &damage, const Tv &tv = kNtscTv,
                    Edges edges = Edges::whole) {
  const double T = tv.line_us * kUs;  // samples
  Signal s;
  s.edges = edges;
  s.d.assign(static_cast<size_t>(seconds * kFs), kBlank);
  const int64_t half_lines = static_cast<int64_t>(s.d.size() / (T / 2)) + 2;
  const auto at = [&](int64_t g) { return g * (T / 2) + late(g / 2); };
  const auto vertical = [&](int64_t g) { return g % tv.per_field < 2 * tv.eq + tv.broad; };
  for (int64_t g = 0; g < half_lines; g += 2)  // the picture of every line
    s.put(at(g) + tv.pic0 * kUs, at(g) + tv.pic1 * kUs, kGrey);
  for (int64_t g = 0; g < half_lines; g++) {  // the pulses
    const double t = at(g);
    if (vertical(g)) {
      const int in = static_cast<int>(g % tv.per_field);
      s.put(t, t + T / 2, kBlank);
      s.put(t, t + (in >= tv.eq && in < tv.eq + tv.broad ? T / 2 - 4.7 * kUs : 2.3 * kUs), kTip);
    } else if (g % 2 == 0) {
      s.put(t, t + 4.7 * kUs, kTip);
    }
  }
  if (damage)
    for (int64_t g = 0; g < half_lines; g += 2)
      if (!vertical(g) && !vertical(g + 1) && !vertical(g - 1)) damage(s, g / 2, at(g));
  return s;
}

inline double on_the_grid(int64_t) { return 0; }

constexpr double kT0 = 1000.0;  // when sample 0 was taken, as the decoder is told (sample i at kT0 + i / kFs)

// The signal into a decoder in blocks of 4096 (or `size`), each with the time its last sample was taken.
// before(at): called ahead of each block, with the sample the block begins at.
inline void feed(FrontEnd &fe, const Signal &s, const std::function<void(size_t)> &before = nullptr,
                 size_t size = 4096) {
  Demodulated block;
  for (size_t at = 0; at < s.d.size(); at += size) {
    if (before) before(at);
    block.d.assign(s.d.begin() + at, s.d.begin() + std::min(s.d.size(), at + size));
    block.t_end = kT0 + static_cast<double>(at + block.d.size() - 1) / kFs;
    fe.decode(block);
  }
}

inline DecoderStats decode(const Signal &s, const DecoderOpts &o = DecoderOpts{}) {
  FrontEnd fe(kFs, 0, [](const Frame &) {}, o);
  feed(fe, s);
  return fe.stats();
}

// What the decoder makes of 0.4 s of the clean signal.
inline const DecoderStats &clean() {
  static const DecoderStats st = decode(video(0.4, on_the_grid, nullptr));
  return st;
}

// A picture that differs from line to line and across each line: diagonal stripes. Moving: from one field to the
// next as well (the stripes go down), so that a line out of place or a frame's line from the wrong field shows.
// Still: the same in every frame (a line's place in its frame sets them, not its number).
inline Signal stripes(double seconds, bool moving, const Tv &tv = kNtscTv) {
  return video(seconds, on_the_grid, [&](Signal &s, int64_t line, double start) {
    for (double us = tv.pic0; us < tv.pic1; us += 0.05) {
      const double ph = us * 0.9 + static_cast<double>(moving ? line : line % tv.per_field) * 0.71;
      s.put(start + us * kUs, start + (us + 0.05) * kUs, static_cast<float>(0.3 + 4.0 * (0.5 + 0.5 * std::sin(ph))));
    }
  }, tv);
}
inline Signal moving_stripes(double seconds, const Tv &tv = kNtscTv) { return stripes(seconds, true, tv); }
inline Signal still_stripes(double seconds, const Tv &tv = kNtscTv) { return stripes(seconds, false, tv); }

// ---------------------------------------------------------------------------------------- its pictures

struct Picture {
  std::vector<uint8_t> px;
  LineTimes times;  // of the whole picture: its first line drawn, and its last
};

// What a decoder made of a signal: its finished pictures, and its counts at the end.
struct Watched {
  DecoderStats st;
  std::vector<Picture> pics;
  float widest = 0;  // the channel filter at its widest (a stream through the whole front end, the discriminator too)
};

// The signal through a decoder with the switches p (feed): its finished pictures and its counts. Checks as it goes
// that a picture's frames (several with strips) run down the picture without gaps or overlaps, and come out a
// strip's worth at a time as the lines are decoded.
// (late: how many lines after its newest line a frame may come out. A block is three of them.)
inline Watched watched(const Signal &s, PictureOpts p, int *strips_per_frame = nullptr,
                       const DecoderOpts &o = DecoderOpts{}, double late = 6) {
  Watched w;
  int next_y = 0, strips = 0, most = 0;
  double t_block = 0;  // when the first sample of the block being decoded was taken
  double t_top = 0;    // when the top of the picture in hand was
  bool order_ok = true, early_ok = true;
  FrontEnd fe(kFs, 0, [&](const Frame &f) {
    order_ok &= f.y0 == next_y && f.y1 > f.y0 && f.y1 <= f.height && (p.strips || f.finished());
    next_y = f.finished() ? 0 : f.y1;
    if (f.y0 == 0) t_top = f.times.t_first;
    // drawn in order; out within a few lines of the newest of them being drawn
    early_ok &= f.times.t_first >= kT0 && f.times.t_first <= f.times.t_last && f.times.t_last + late * kT / kFs > t_block;
    strips++;
    if (!f.finished()) return;
    const size_t bytes = static_cast<size_t>(f.width) * f.height * 4;
    w.pics.push_back(Picture{std::vector<uint8_t>(f.data, f.data + bytes), LineTimes{t_top, f.times.t_last}});
    most = std::max(most, strips);
    strips = 0;
  }, o, p);
  feed(fe, s, [&](size_t at) { t_block = kT0 + static_cast<double>(at) / kFs; });
  w.st = fe.stats();
  CHECK(order_ok);
  CHECK(early_ok);
  if (strips_per_frame) *strips_per_frame = most;
  return w;
}

// ... its pictures alone
inline std::vector<Picture> frames_of(const Signal &s, PictureOpts p, int *strips_per_frame = nullptr,
                                      const DecoderOpts &o = DecoderOpts{}, double late = 6) {
  return watched(s, p, strips_per_frame, o, late).pics;
}

// The decoder without its vertical flywheel, without its following of level jumps, with neither. Each without the
// hold as well, which keeps the lock through a jump of the levels too (a few lines later than following them does);
// kNoHold: without the hold alone.
constexpr DecoderOpts kNoFlywheel{.flywheel = false, .hold = false}, kNoLevels{.follow_levels = false, .hold = false},
    kNeither{.follow_levels = false, .flywheel = false, .hold = false}, kNoHold{.hold = false},
    kNoCoast{.coast = false};

// back: only that many of the last pictures of each are compared (0: all of them, and as many of them). within: how
// far a pixel's red, green or blue may differ (the same signal at other sample numbers is drawn the same to a
// rounding; a line out of place in these pictures is off by most of the range).
inline bool same_pictures(const std::vector<Picture> &a, const std::vector<Picture> &b, size_t back = 0, int within = 0) {
  if (back == 0 && a.size() != b.size()) return false;
  const size_t n = back ? back : a.size();
  if (a.size() < n || b.size() < n) return false;
  for (size_t i = 1; i <= n; i++) {
    const std::vector<uint8_t> &x = a[a.size() - i].px, &y = b[b.size() - i].px;
    if (x.size() != y.size()) return false;
    if (within == 0 && x != y) return false;
    for (size_t k = 0; within > 0 && k < x.size(); k++)
      if (std::abs(x[k] - y[k]) > within) return false;
  }
  return true;
}

// Whether frame line y of a picture is one of a row that was not drawn (FieldFrames, deinterlace.h): the picture
// before's line there, to the byte; or with smooth lines one made up from the lines either side of it alone (where one
// of the rows it would be held against was not drawn: Deinterlacer), so that every byte of it lies between theirs.
inline bool undrawn_line(const Picture &got, const Picture &before, size_t y, bool smooth) {
  constexpr size_t kRowB = 720 * 4;
  const size_t H = got.px.size() / kRowB;
  if (before.px.size() != got.px.size()) return false;
  const auto line = [&](const Picture &p, size_t at) { return p.px.data() + at * kRowB; };
  const auto kept = [&](size_t at) { return std::equal(line(got, at), line(got, at) + kRowB, line(before, at)); };
  if (kept(y)) return true;
  const size_t up = y > 0 ? y - 1 : y + 1, down = y + 1 < H ? y + 1 : y - 1;  // (at the frame's edge, one line twice)
  if (!smooth) return false;
  const uint8_t *g = line(got, y), *u = line(got, up), *d = line(got, down);
  for (size_t i = 0; i < kRowB; i++)
    if (g[i] < std::min(u[i], d[i]) || g[i] > std::max(u[i], d[i])) return false;
  return true;
}

// The frame lines of picture i of a decode against the clean signal's picture of the same field: how many are its own
// (nowhere more than `within` off it), how many a row's that was not drawn (undrawn_line), and how many neither; of
// these, how many are those of the picture before the one before, to the byte: older than what was on the screen.
struct LinesShown {
  int clean = 0, before = 0, neither = 0, older = 0;
};
inline LinesShown lines_of(const Picture &clean, const std::vector<Picture> &pics, size_t i, int within, bool smooth) {
  constexpr size_t kRowB = 720 * 4;
  const Picture &got = pics[i];
  const size_t H = got.px.size() / kRowB;
  if (clean.px.size() != got.px.size()) return {.neither = static_cast<int>(H)};
  const auto near = [&](size_t y) {
    for (size_t k = y * kRowB; k < (y + 1) * kRowB; k++)
      if (std::abs(clean.px[k] - got.px[k]) > within) return false;
    return true;
  };
  LinesShown n;
  for (size_t y = 0; y < H; y++) {
    if (near(y)) n.clean++;
    else if (i >= 1 && undrawn_line(got, pics[i - 1], y, smooth)) n.before++;
    else n.neither++, n.older += i >= 2 && undrawn_line(got, pics[i - 2], y, false);
  }
  return n;
}
// A decode of a signal with lines missing against that of the clean one, their last `back` pictures (0: all, and as
// many of them): every line the clean picture's or the picture before's, and these no more than a quarter.
inline bool same_but_for_kept(const std::vector<Picture> &clean, const std::vector<Picture> &got, size_t back, int within,
                              bool smooth) {
  if (back == 0 && clean.size() != got.size()) return false;
  const size_t n = back ? back : got.size();
  if (clean.size() < n || got.size() < n) return false;
  LinesShown all;
  for (size_t i = 1; i <= n; i++) {
    const LinesShown l = lines_of(clean[clean.size() - i], got, got.size() - i, within, smooth);
    all.clean += l.clean, all.before += l.before, all.neither += l.neither;
  }
  return all.neither == 0 && all.before * 3 < all.clean;
}

// The whole signal, sync and picture alike, moved by by(seconds) MHz. A transmitter whose video input is AC-coupled
// does that when the picture's brightness changes: seen from a camera pointed at a light flashing at 7 Hz, which
// moved the sync by 1.3 times its depth with every flash (a Pixel 8 Pro's log, 2026-11-25).
inline Signal moved(Signal s, const std::function<double(double)> &by) {
  for (size_t i = 0; i < s.d.size(); i++) s.d[i] += static_cast<float>(by(static_cast<double>(i) / kFs));
  return s;
}

// ... for a camera under a bright sky over dark ground: down by mhz through the upper part of every field and up again
// through the lower
inline std::function<double(double)> sliding(double mhz) {
  return [=](double t) {
    const double ph = t * 59.94 - std::floor(t * 59.94);  // 0..1 through a field
    return -mhz * (ph < 0.45 ? ph / 0.45 : (1 - ph) / 0.55);
  };
}

// The signal as a receiver far from the transmitter gives it, from t0 to t1 (seconds). The discriminator is
// captured by the noise part of the time, which pulls every level towards the middle of the band (left: how much
// of the signal's swing is left), and the noise is on top (sd MHz a sample, white: about a third of it gets through
// the sync path's low-pass).
inline Signal faded(Signal s, double t0, double t1, float left, float sd, float centre = 0.5f) {
  Noise noise{0x9e3779b97f4a7c15ull};
  const size_t a = static_cast<size_t>(t0 * kFs), b = std::min(s.d.size(), static_cast<size_t>(t1 * kFs));
  for (size_t i = a; i < b; i += 2) {
    const auto [n0, n1] = noise.normal2(sd);
    s.d[i] = centre + left * (s.d[i] - centre) + static_cast<float>(n0);
    if (i + 1 < b) s.d[i + 1] = centre + left * (s.d[i + 1] - centre) + static_cast<float>(n1);
  }
  return s;
}

// How many of the pictures in got begin where one of the clean signal's does, to 0.3 of a line (a line off, or the
// other field's half line off, is not in place): their lines and their fields are where the signal's are.
inline size_t in_place(const std::vector<Picture> &clean, const std::vector<Picture> &got) {
  size_t n = 0;
  for (const Picture &g : got) {
    double best = 1e9;
    for (const Picture &c : clean) best = std::min(best, std::fabs(c.times.t_first - g.times.t_first));
    if (best < 0.3 * kT / kFs) n++;
  }
  return n;
}

// ---------------------------------------------------------------------------------------- colour

// The clean signal in colour, every line alike: a burst on the back porch, and across the picture what paint(us)
// gives for the place us microseconds after the hsync's edge: brightness (MHz), and U and V on the subcarrier (MHz
// each way), against the burst. NTSC's subcarrier makes 227.5 cycles a line, PAL's 283.75, with V the other way
// round on every second line and the burst 45 degrees either side of the reference to say which. burst_share: the
// burst's size, of a whole one's.
struct Yuv {
  double y, u, v;
};
inline Signal colour_video(const Tv &tv, double seconds, const std::function<Yuv(double)> &paint,
                           double burst_share = 1) {
  const double sub = 2 * M_PI * tv.sub_hz / kFs;  // the subcarrier, rad a sample
  const double burst = burst_share * 0.5 * (kBlank - kTip);  // (a whole one: half the sync depth each way)
  return video(seconds, on_the_grid, [&](Signal &s, int64_t line, double start) {
    const auto at = [&](double us) {
      return std::min(static_cast<int64_t>(s.d.size()), static_cast<int64_t>(std::llround(start + us * kUs)));
    };
    const double sw = tv.v_switch && line % 2 ? -1 : 1;  // V's sign on this line
    const double swing = tv.v_switch ? sw * M_PI / 4 : 0;
    for (int64_t i = at(tv.burst0); i < at(tv.burst1); i++)
      s.d[i] += static_cast<float>(burst * std::cos(sub * i - swing));
    for (int64_t i = at(tv.pic0); i < at(tv.pic1); i++) {
      const Yuv c = paint((static_cast<double>(i) - start) / kUs);
      s.d[i] = static_cast<float>(c.y - c.u * std::cos(sub * i) + sw * c.v * std::sin(sub * i));
    }
  }, tv);
}

// A stretch of a picture (of the standard std), from the place `from` to the place `to` microseconds after the
// hsync's edge, rows row0 to row1 - 1 (the picture's middle, unless said): its mean red, green and blue; how far its
// green ripples along the rows (rms about each row's mean); and how far its pixels are from grey (the mean of each
// one's red or blue against its green, whichever is further).
struct Stretch {
  double r = 0, g = 0, b = 0, ripple = 0, tint = 0;
};
inline Stretch stretch(const Picture &p, double from, double to, const VideoStd &std, int row0 = 100, int row1 = 380) {
  constexpr int kWidth = 720;
  const auto px = [&](double us) {
    return static_cast<int>(std::lround((us - std.window.start_us) / std.window.width_us * kWidth));
  };
  const int x0 = px(from), x1 = px(to);
  const double across = x1 - x0, n = across * (row1 - row0);
  Stretch m;
  for (int y = row0; y < row1; y++) {
    const uint8_t *row = p.px.data() + static_cast<size_t>(y) * kWidth * 4;
    double g = 0, gg = 0;
    for (int x = x0; x < x1; x++) {
      const int r = row[4 * x], gr = row[4 * x + 1], bl = row[4 * x + 2];
      m.r += r;
      m.b += bl;
      g += gr;
      gg += gr * gr;
      m.tint += std::max(std::abs(r - gr), std::abs(bl - gr));
    }
    m.g += g;
    m.ripple += gg / across - (g / across) * (g / across);
  }
  return {m.r / n, m.g / n, m.b / n, std::sqrt(m.ripple / (row1 - row0)), m.tint / n};
}

constexpr PictureOpts kComb{.comb = true};

// Five bars of flat colour, the last one white, on every line.
constexpr Yuv kBars[] = {{3.0, 0.5, 0}, {2.0, 0, 0.5}, {2.5, -0.4, -0.4}, {1.0, 0.3, -0.3}, {3.5, 0, 0}};
constexpr double kBarUs = 10, kBar0 = 10;  // each this wide, the first from here, microseconds after the hsync's edge
// ... so many seconds of them in a standard, with the burst and the colours at a share of their size (the same
// colours: colour is drawn against the burst)
inline Signal bar_video(const Tv &tv, double seconds, double share = 1) {
  return colour_video(tv, seconds, [share](double us) {
    const int bar = static_cast<int>((us - kBar0) / kBarUs);
    if (us < kBar0 || bar >= 5) return Yuv{0.4, 0, 0};
    return Yuv{kBars[bar].y, share * kBars[bar].u, share * kBars[bar].v};
  }, share);
}
// ... a bar of a picture of them (its middle, clear of its edges; rows row0 to row1 - 1): as drawn, the colour sent,
// and how far the one's red, green or blue is from the other's. (Brightness: blanking to white is Tv::white sync
// depths. Colour: U and V against the burst, which is 0.215 of black to white.)
struct BarDrawn {
  Stretch m;
  double r, g, b, off;
};
inline BarDrawn bar_drawn(const Picture &p, const Tv &tv, int bar, int row0 = 100, int row1 = 380) {
  const double depth = kBlank - kTip, white = tv.white * depth, burst = 0.5 * depth;
  const double from = kBar0 + kBarUs * bar + 3, to = from + 4;
  const Stretch m = stretch(p, from, to, tv.std, row0, row1);
  const Yuv &sent = kBars[bar];
  const double y = (sent.y - kBlank) / white, u = 0.215 * sent.u / burst, v = 0.215 * sent.v / burst;
  const double r = 255 * (y + 1.140 * v), g = 255 * (y - 0.395 * u - 0.581 * v), b = 255 * (y + 2.032 * u);
  return {m, r, g, b, std::max({std::fabs(m.r - r), std::fabs(m.g - g), std::fabs(m.b - b)})};
}
// ... and the furthest of the five bars' off
inline double bars_off(const Picture &p, const Tv &tv) {
  double off = 0;
  for (int bar = 0; bar < 5; bar++) off = std::max(off, bar_drawn(p, tv, bar).off);
  return off;
}

// One signal after the other, in one stream
inline Signal then(Signal a, const Signal &b) {
  a.d.insert(a.d.end(), b.d.begin(), b.d.end());
  return a;
}
// One camera's bars and then another's, on one channel: the first cut off somewhere in a field, the second begun
// somewhere in one of its own, and `gap` seconds of noise between them
struct TwoCameras {
  Signal s;
  double at;  // when the second one's begin (s)
};
inline TwoCameras two_cameras(const Tv &a, double gap, const Tv &b) {
  Signal s = bar_video(a, 1.6031);
  if (gap > 0) s = then(std::move(s), faded(video(gap, on_the_grid, nullptr), 0, gap, 0, 4));
  const double at = static_cast<double>(s.d.size()) / kFs;
  Signal second = bar_video(b, 0.9113);
  second.d.erase(second.d.begin(), second.d.begin() + std::lround(0.0113 * kFs));
  return {then(std::move(s), second), at};
}
// When the first of the pictures is a standard's by its size, and every one after it (seconds; none: 1e9)
inline double from_when(const std::vector<Picture> &pics, const VideoStd &std) {
  const size_t bytes = static_cast<size_t>(kPictureWidth) * std.window.frame_lines() * 4;
  double at = 1e9;
  for (size_t i = pics.size(); i-- > 0 && pics[i].px.size() == bytes;) at = pics[i].times.t_first - kT0;
  return at;
}

// A wave of `cycles` cycles a line (on the samples' clock) added to the signal over [from_us, to_us) of the line
// that begins at start, as far as that lies inside the signal.
inline void wave(Signal &s, double start, double from_us, double to_us, double cycles, double amp, double ph) {
  const double w = 2 * M_PI * cycles / kT;
  const int64_t a = std::max<int64_t>(0, std::llround(start + from_us * kUs));
  const int64_t b = std::min<int64_t>(static_cast<int64_t>(s.d.size()), std::llround(start + to_us * kUs));
  for (int64_t i = a; i < b; i++) s.d[i] += static_cast<float>(amp * std::cos(w * static_cast<double>(i) + ph));
}

// The grey picture in one colour: a burst on every picture line's back porch (40 IRE peak to peak, as the sync is
// deep) and a subcarrier across the picture, `hue` radians from the burst. NTSC: 227.5 cycles a line. more: what
// else is done to each picture line (video()'s damage).
inline Signal coloured(double seconds, double hue,
                       const std::function<void(Signal &, int64_t, double)> &more = nullptr) {
  return video(seconds, on_the_grid, [&](Signal &s, int64_t line, double start) {
    wave(s, start, 5.3, 7.8, 227.5, 1.0, M_PI);
    wave(s, start, 9.4, 62.0, 227.5, 0.6, M_PI + hue);
    if (more) more(s, line, start);
  });
}

// How large a carrier is in the streams made here, in the adapter's 12-bit counts (DecoderOpts::full_scale), as a good
// signal's samples are. What a test adds to such a stream, noise or a burst, is to be as many times larger too.
// In 16-bit floats (half.h: an arm64 core's) the size matters: two samples in a row of under half a count are too small
// for the discriminator there, which reads them too near 0 MHz (discriminator.h: Angle::least). The adapter's are not,
// its noise alone being ten counts. Those of a carrier of 1 were, wherever a second way took most of it off: a sync
// 1.60 MHz deep read as 1.81 (sync_levels_tests.cpp: a_fade_by_two_ways_is_over_with_it).
// (A power of two: 32-bit floats give the same numbers as with a carrier of 1.)
constexpr float kCarrier = 256;

// The signal on its carrier, as the adapter gives it: FM with the discriminator's output as its frequency, the
// carrier kCarrier large and `above` MHz over the stream's middle, and white noise `cnr_db` under the carrier (in the
// whole stream).
// (the signal's levels here are the test signal's: sync tip at -2 MHz, white near +4)
inline std::vector<cf> on_a_carrier(const Signal &s, double cnr_db, double above) {
  std::vector<cf> x(s.d.size());
  Noise noise{0x2545f4914f6cdd1dull};
  const double sd = cnr_db > 90 ? 0 : std::sqrt(0.5 / std::pow(10, cnr_db / 10));
  double ph = 0;
  for (size_t i = 0; i < x.size(); i++) {
    ph = std::remainder(ph + 2 * M_PI * (s.d[i] + above) * 1e6 / kFs, 2 * M_PI);
    const auto [nr, ni] = noise.normal2(sd);
    x[i] = kCarrier * cf(static_cast<float>(std::cos(ph) + nr), static_cast<float>(std::sin(ph) + ni));
  }
  return x;
}

// The stream through a whole front end (the discriminator too), the carrier `above` MHz over its middle
inline Watched watch(const std::vector<cf> &x, double above, const DecoderOpts &o = DecoderOpts{}, PictureOpts p = {}) {
  Watched w;
  FrontEnd fe(kFs, above * 1e6, [&](const Frame &f) {
    if (!f.finished()) return;
    const size_t bytes = static_cast<size_t>(f.width) * f.height * 4;
    w.pics.push_back(Picture{std::vector<uint8_t>(f.data, f.data + bytes), f.times});
  }, o, p);
  Demodulated d;
  for (size_t at = 0; at < x.size(); at += 4096) {
    const size_t n = std::min<size_t>(4096, x.size() - at);
    fe.demod(x.data() + at, n, d);
    d.t_end = kT0 + static_cast<double>(at + n - 1) / kFs;
    fe.decode(d);
    w.widest = std::max(w.widest, fe.stats().filter_mhz);
  }
  w.st = fe.stats();
  return w;
}
