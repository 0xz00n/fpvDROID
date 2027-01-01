// kp_picture_levels_tests: the picture's black and white points (ctest: "picture_levels.*"). By themselves
// (picture_levels.h), on a line made here: the picture's own black and white, a range that only widens, a weak signal
// that keeps it but teaches nothing, the switch off and on again, the colour left out of the measurement, and the OSD's
// text and logo told from a bright window (passing_white.h, on numbers alone as well). And through the decoder, both
// drawers: the standard's white, a camera's that is over it, and the lines that are not seen. Its checks and signals
// are decoder_tests.h's.
//
//   kp_picture_levels_tests              every case; exits 1 if any fails
//   kp_picture_levels_tests NAME...      those cases alone (--list: their names), as ctest runs them: an entry a case
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <functional>
#include <vector>

#include "cases.h"
#include "decoder_tests.h"
#include "passing_white.h"
#include "picture_levels.h"
#include "rings.h"

// The same line over and over in a ring, its picture two levels side by side (a and b, in black-to-white units: 0 at
// blanking, 1 at the standard's white) and every level between them in the middle, as a camera's has, with a
// subcarrier of size sub on top as the comb filter's ring has it, and the polarity sign.
struct LevelsBench {
  SampleRings R;
  PictureLevels pl;
  double ls;
  BrightnessScale scale{1, kBlank, 5};  // (blanking to white: any so many MHz)
  explicit LevelsBench(bool on = true) : pl(kFs) {
    pl.set_on(on);
    pl.set_std(kNtsc);
    R.n = SampleRings::kSize;
    ls = static_cast<double>(R.n - SampleRings::kLook + 16);
  }
  void paint(float a, float b, float sub = 0, float sgn = 1) {
    scale.sign = sgn;
    const double T = kNtscTv.line_us * kUs, w0 = kNtsc.window.start_us * kUs, w = kNtsc.window.width_us * kUs;
    for (size_t i = 0; i < R.luma.size(); i++) {
      const double x = std::fmod(static_cast<double>(i) - ls + 16 * T, T);
      const float across = static_cast<float>(std::clamp((x - w0) / w * 3 - 1, 0., 1.));  // (the middle third)
      const float y = x < w0 || x >= w0 + w ? 0.f : a + (b - a) * across;
      const double sc = std::sin(2 * M_PI * kNtsc.fsc * static_cast<double>(i) / kFs);
      R.luma[i] = scale.at(y + sub * static_cast<float>(sc));
    }
  }
  // s seconds of a picture, field by field as the decoder tells of them (the lines that are seen): at(x, row) is its
  // brightness, x across the picture window (0..1), row down those lines (0..1).
  void show(double s, const std::function<double(double, double)> &at) {
    constexpr PictureWindow kWindow = kNtsc.window;
    const size_t from = static_cast<size_t>(ls + kWindow.start_us * kUs), rows = kWindow.lit_to - kWindow.lit_from;
    const size_t cnt = static_cast<size_t>(kWindow.width_us * kUs);
    scale.sign = 1;
    std::vector<float> picture(cnt * rows);
    for (size_t i = 0; i < picture.size(); i++)
      picture[i] = scale.at(static_cast<float>(at(static_cast<double>(i % cnt) / (kWindow.width_us * kUs),
                                                  (static_cast<double>(i / cnt) + 0.5) / static_cast<double>(rows))));
    for (int64_t field = std::llround(kNtscTv.fields(s)); field > 0; field--)
      for (size_t row = 0; row < rows; row++) {
        ring_put(R.luma.data(), R.mask, from, &picture[cnt * row], cnt);
        line();
      }
  }
  // One line, clean (the signal fit to learn from) or not, and locked or not; one that is seen.
  void line(bool clean = true, bool locked = true) { pl.line(kNtsc.window.lit_from, R, ls, scale, locked, clean); }
  // s seconds of a signal that is not clean
  void unclean(double s) { run(updates_in(s), false); }
  // n updates' worth of lines (an update is every other line of kUpdateLines * 2)
  void run(int n, bool clean = true, bool locked = true) {
    for (int k = 0; k < 2 * PictureLevels::kUpdateLines * n; k++) line(clean, locked);
  }
  // as many updates' worth of lines as are seen in s seconds of NTSC
  static int updates_in(double s) {
    return static_cast<int>(std::ceil(s * kNtsc.lit_lines_hz() / (2 * PictureLevels::kUpdateLines)));
  }
};

// The levels got are those wanted, to within `within`.
static bool near(BlackWhite got, BlackWhite want, float within = 0.012f) {
  return std::fabs(got.black - want.black) <= within && std::fabs(got.white - want.white) <= within;
}

// The picture's darkest and brightest go to black and white; a picture of a narrow range is stretched no more than
// 1 / kMinSpan, and black is no higher than kBlackHi. Either polarity.
static void the_picture_gets_its_own_black_and_white() {
  struct Case {
    float a, b, sign, black, white;
  };
  constexpr float kTop = PictureLevels::kBlackHi, kSpan = PictureLevels::kMinSpan;
  for (const Case &c : {Case{0.1f, 0.85f, 1, 0.1f, 0.85f}, Case{0.1f, 0.85f, -1, 0.1f, 0.85f},
                        Case{-0.05f, 1.3f, 1, -0.05f, 1.3f}, Case{0.25f, 0.5f, 1, 0.25f, 0.25f + kSpan},
                        Case{0.45f, 0.55f, 1, kTop, kTop + kSpan}}) {
    LevelsBench b;
    b.paint(c.a, c.b, 0, c.sign);
    b.run(100);
    const BlackWhite d = b.pl.drawn();
    const bool ok = near(d, {c.black, c.white}) && d.gain() <= 1 / kSpan + 1e-3f;
    CHECK(ok);
    if (shown(ok))
      std::fprintf(stderr, "  picture %.2f / %.2f (sign %+.0f): black %.3f white %.3f (want %.2f, %.2f)\n", c.a, c.b,
                   c.sign, d.black, d.white, c.black, c.white);
  }
}

// The camera's range only widens: a brighter sky and a darker shadow within a tenth of a second, and a dull scene
// after them leaves it where it was. A single field brighter and darker does not widen it, nor does a picture seen
// while the signal is not clean, though the range is in use then. Lines whose hsync was not found teach nothing, and
// switched off it learns nothing and draws the standard's levels.
static void the_camera_range_only_widens() {
  LevelsBench b;
  b.paint(0.1f, 0.85f);
  b.run(100);
  b.paint(-0.05f, 1.3f);
  b.run(1);
  b.paint(0.1f, 0.85f);
  b.run(10);
  const bool flash = near(b.pl.drawn(), {0.1f, 0.85f});
  b.paint(-0.05f, 1.3f);
  b.run(LevelsBench::updates_in(0.1));
  const BlackWhite wide = b.pl.drawn();
  const bool out = wide.white >= 1.25f && wide.black <= -0.03f;
  b.paint(0.1f, 0.85f);
  b.run(2000);
  const bool kept = near(b.pl.drawn(), wide, 0.001f);
  b.paint(-0.09f, 1.45f);
  b.run(100, false);
  const bool unclean = near(b.pl.drawn(), wide, 0.001f);
  CHECK(flash && out && kept && unclean);
  if (shown(flash && out && kept && unclean))
    std::fprintf(stderr, "  a field's flash left alone %d, out in 0.1 s %d (black %.3f white %.3f), kept through a "
                 "dull scene %d (%.3f, %.3f), not by a picture of a signal that is not clean %d\n",
                 flash, out, wide.black, wide.white, kept, b.pl.drawn().black, b.pl.drawn().white, unclean);

  LevelsBench unlocked;
  unlocked.paint(0.1f, 0.85f);
  unlocked.run(500, true, false);
  LevelsBench off(false);
  off.paint(0.1f, 0.85f);
  off.run(500);
  CHECK(near(unlocked.pl.drawn(), {}, 0) && near(off.pl.drawn(), {}, 0) && off.pl.drawn().gain() == 1);
}

// On a weak signal (not clean: a noisy sync, or the hold carrying the lines) the learned range stays in use, and
// nothing is learned. Lines clean for less than an update at a time, between weak ones, teach nothing either.
static void a_weak_signal_keeps_the_range_but_teaches_nothing() {
  LevelsBench b;
  b.paint(0.1f, 0.85f);
  b.run(100);
  const bool learned = near(b.pl.drawn(), {0.1f, 0.85f});
  b.paint(-0.09f, 1.45f);  // (not learned: the signal is weak)
  b.run(200, false);
  const bool kept = near(b.pl.drawn(), {0.1f, 0.85f});
  // clean for half an update at a time, between weak lines: never an update
  for (int n = 0; n < 200; n++) {
    for (int k = 0; k < PictureLevels::kUpdateLines; k++) b.line();
    b.line(false);
  }
  const bool unmixed = near(b.pl.drawn(), {0.1f, 0.85f});
  CHECK(learned && kept && unmixed);
  if (shown(learned && kept && unmixed))
    std::fprintf(stderr, "  learned %d, kept in use %d, half an update not mixed in %d (%.3f, %.3f)\n", learned, kept,
                 unmixed, b.pl.drawn().black, b.pl.drawn().white);
}

// ... and a signal that is weak at first (each is: its snr is not known yet) has its range in use kInS after it is
// clean, as one that is clean from the start.
static void a_weak_start_does_not_hold_the_range_up() {
  LevelsBench b;
  b.paint(0.1f, 0.7f);
  b.unclean(1);
  b.run(2 + LevelsBench::updates_in(PictureLevels::kInS));
  const bool ok = near(b.pl.drawn(), {0.1f, 0.7f});
  CHECK(ok);
  if (shown(ok))
    std::fprintf(stderr, "  %.1f s after a weak start: black %.3f white %.3f\n", PictureLevels::kInS,
                 b.pl.drawn().black, b.pl.drawn().white);
}

// Auto levels switched off: the standard's levels at once, and nothing learned meanwhile; on again, the range as it
// was learned, back within kInS.
static void switched_off_and_on_again() {
  LevelsBench b;
  b.paint(0.1f, 0.85f);
  b.run(100);
  const bool learned = near(b.pl.drawn(), {0.1f, 0.85f});
  b.pl.set_on(false);
  b.line();
  const bool off_at_once = near(b.pl.drawn(), {}, 0) && b.pl.drawn().gain() == 1;
  b.paint(-0.09f, 1.45f);  // (not learned: off)
  b.run(100);
  const bool off = near(b.pl.drawn(), {}, 0) && near(b.pl.camera(), {0.1f, 0.85f});
  b.pl.set_on(true);
  b.paint(0.1f, 0.85f);
  b.run(1);
  const bool easing = b.pl.drawn().black > 0 && b.pl.drawn().black < 0.09f;
  b.run(LevelsBench::updates_in(PictureLevels::kInS));
  const bool back = near(b.pl.drawn(), {0.1f, 0.85f});
  CHECK(learned && off_at_once && off && easing && back);
  if (shown(learned && off_at_once && off && easing && back))
    std::fprintf(stderr, "  learned %d, off at once %d, nothing learned while off %d, eased in %d, back %d "
                 "(%.3f, %.3f)\n",
                 learned, off_at_once, off, easing, back, b.pl.drawn().black, b.pl.drawn().white);
}

// The comb filter's ring has the colour in with the brightness: each point is the mean over a subcarrier period,
// and a subcarrier a seventh of the range big moves the points by little.
static void the_colour_does_not_move_the_points() {
  LevelsBench b;
  b.paint(0.1f, 0.85f, 0.15f);
  b.run(100);
  const bool ok = near(b.pl.drawn(), {0.1f, 0.85f}, 0.03f);
  CHECK(ok);
  if (shown(ok))
    std::fprintf(stderr, "  with a subcarrier of 0.15: black %.3f white %.3f\n", b.pl.drawn().black,
                 b.pl.drawn().white);
}

// A camera's picture, 0.08 to 0.8 of white: at(x, row) of LevelsBench::show, as those below.
static double camera(double x, double row) { return 0.08 + 0.72 * (0.7 * row + 0.3 * x); }

constexpr double kOverlay = 1.22;  // an OSD's own white

// Strokes `stroke` us wide in an OSD's white, with as much between them, from the left edge on and `off` us further. An
// edge takes 0.15 us, the video's bandwidth.
static double strokes(double x, double row, double stroke, double off = 0) {
  constexpr double kEdge = 0.15;
  const double in = std::fmod(x * kNtsc.window.width_us - off + 2 * stroke, 2 * stroke), under = camera(x, row);
  return in < kEdge ? under + (kOverlay - under) * in / kEdge : in < stroke ? kOverlay
       : in < stroke + kEdge ? kOverlay + (under - kOverlay) * (in - stroke) / kEdge : under;
}

// A flight's first picture as the flight controller sends it: the camera's, and over it the OSD in its own white: text
// (strokes of 0.3 us) all over, and a logo a third of the picture wide and an eighth high, its letters' strokes
// `stroke` us wide, and a bar through them all.
static double under_an_osd(double x, double row, double stroke) {
  constexpr double kInk = 0.05;
  if (x > 0.35 && x < 0.68 && row > 0.2 && row < 0.325)
    return row > 0.255 && row < 0.265 ? kOverlay : strokes(x, row, stroke);
  const double in = std::fmod(x * kNtsc.window.width_us, 1.6);
  if (std::fmod(row, 0.1) < 0.04 && in < 0.6) return in < 0.3 ? kOverlay : kInk;
  return camera(x, row);
}

// A logo that is a solid block, a quarter of the picture.
static double under_a_block(double x, double row) {
  return x > 0.1 && x < 0.9 && row > 0.1 && row < 0.4 ? kOverlay : camera(x, row);
}

// The OSD's text and the Betaflight logo are not the camera's white, however bright: the range is the camera's from the
// first, in what is drawn as well.
static void the_osd_is_not_the_cameras_white() {
  LevelsBench b;
  b.show(1, [](double x, double row) { return under_an_osd(x, row, 1.1); });
  const bool ok = near(b.pl.camera(), {0.09f, 0.77f}, 0.04f) && near(b.pl.drawn(), b.pl.camera(), 0.001f);
  CHECK(ok);
  if (shown(ok))
    std::fprintf(stderr, "  under the logo: black %.3f white %.3f, drawn %.3f, %.3f\n", b.pl.camera().black,
                 b.pl.camera().white, b.pl.drawn().black, b.pl.drawn().white);
}

// Nor are the edges of a bold logo's strokes, half way up to its white, wherever on the line they lie and however wide
// the strokes are.
static void a_bold_logos_edges_are_not_the_cameras_white() {
  for (const double stroke : {2.6, 3.5, 4., 6., 12.}) {
    float highest = 0;
    double at = 0;
    for (double off = 0; off < 0.8; off += 0.05) {  // (the points are 0.79 us apart)
      LevelsBench b;
      b.show(0.2, [&](double x, double row) {
        return row > 0.1 && row < 0.4 ? strokes(x, row, stroke, off) : camera(x, row);
      });
      if (b.pl.camera().white > highest) highest = b.pl.camera().white, at = off;
    }
    const bool ok = highest > 0.7f && highest <= 0.81f;
    CHECK(ok);
    if (shown(ok))
      std::fprintf(stderr, "  strokes of %4.1f us: the camera's white %.3f at the most, with them %.2f us along\n",
                   stroke, highest, at);
  }
}

// A picture that is mostly fine detail, in which little holds across the line (leaves against a sky), has its white from
// what does, and no gap for the rest.
static void a_picture_of_fine_detail_has_no_gap() {
  LevelsBench b;
  b.show(0.2, [](double x, double row) {
    return row > 0.7 ? camera(x, row) : std::fmod(x * kNtsc.window.width_us, 1.6) < 0.8 ? 0.1 : 0.6;
  });
  const bool ok = near(b.pl.camera(), {0.1f, 0.77f}, 0.03f);
  CHECK(ok);
  if (shown(ok)) std::fprintf(stderr, "  black %.3f white %.3f\n", b.pl.camera().black, b.pl.camera().white);
}

// A logo that does hold across the line (a bolder one, and one that is a solid white block) is drawn with while it is
// up, 5 s, and white is the camera's again when it is gone, not with a jump: about half way back after 0.6 s, and there
// after 3. So it is the next time: after a change of battery, the signal gone for a second, and with the flight
// controller started again half a minute later, the signal there all along.
static void a_logo_goes_and_white_comes_back() {
  for (const bool solid : {false, true}) {
    const auto logo = [&](double x, double row) { return solid ? under_a_block(x, row) : under_an_osd(x, row, 3.5); };
    LevelsBench b;
    for (int start = 0; start < 3; start++) {
      if (start == 1) b.unclean(PassingWhite::kUncleanS);
      if (start == 2) b.show(PassingWhite::kGoneS, camera);
      b.show(5, logo);
      const float up = b.pl.drawn().white, learned = b.pl.camera().white;
      b.show(PassingWhite::kBackS * 0.3, camera);
      const float left = (b.pl.drawn().white - learned) / (up - learned);
      b.show(PassingWhite::kBackS * 1.2, camera);
      const bool ok = up >= 1.05f && learned <= 0.82f && left > 0.4f && left < 0.6f &&
                      near(b.pl.drawn(), {0.09f, 0.77f}, 0.05f);
      CHECK(ok);
      if (shown(ok))
        std::fprintf(stderr, "  solid %d, start %d: white with the logo up %.3f (the camera's %.3f), %.0f %% of it left "
                     "after 0.6 s, then %.3f\n", solid, start, up, learned, 100 * left, b.pl.drawn().white);
    }
  }
}

// The signal turns weak with a logo up: white goes back to the camera's all the same.
static void a_logo_is_not_kept_through_a_weak_signal() {
  LevelsBench b;
  b.show(3, under_a_block);
  const float up = b.pl.drawn().white;
  b.unclean(2 * PassingWhite::kBackS);
  const bool ok = up >= 1.05f && near(b.pl.drawn(), {0.09f, 0.77f}, 0.05f);
  CHECK(ok);
  if (shown(ok))
    std::fprintf(stderr, "  with the logo up %.3f, on the weak signal after it %.3f\n", up, b.pl.drawn().white);
}

// Auto levels switched off with a logo up, and on again: what was there before is not added to what is there now.
static void a_logo_is_forgotten_as_it_is_switched_off() {
  LevelsBench b;
  b.show(5, under_a_block);
  b.pl.set_on(false);
  b.pl.set_on(true);
  b.show(2, under_a_block);
  const float learned = b.pl.camera().white;
  CHECK(learned <= 0.82f);
  if (shown(learned <= 0.82f))
    std::fprintf(stderr, "  5 s of a logo, off, on, 2 s of one: the camera's %.3f\n", learned);
}

// ---- PassingWhite by itself: a white of 1.2 past a gap, over a picture that ends at 0.6
static constexpr float kPicture = 0.6f, kPast = 1.2f;

// s seconds of it, from a camera that has shown `camera` so far: is it the camera's at the end?
static bool learned_after(PassingWhite &p, double s, float camera = kPicture) {
  float white = 0;
  for (double t = 0; t < s; t += 0.25) white = p.seen(kPicture, kPast, camera, 0.25);
  return white == kPast;
}
// s seconds of the picture without it, or with something that is `past` of white
static void without_it(PassingWhite &p, double s, float past = kPicture, float camera = kPicture) {
  for (double t = 0; t < s; t += 0.25) p.seen(kPicture, past, camera, 0.25);
}

// It is the camera's once it has been there for kStaysS.
static void a_white_is_the_cameras_once_it_has_stayed() {
  PassingWhite p;
  CHECK(!learned_after(p, PassingWhite::kStaysS - 0.25));
  CHECK(learned_after(p, 0.25));
}

// No more than kStaysS is kept, however long it was there, and that fades over kGoneS.
static void no_more_than_that_is_kept() {
  PassingWhite p;
  CHECK(learned_after(p, 10 * PassingWhite::kStaysS));
  without_it(p, PassingWhite::kGoneS / 2);
  CHECK(!learned_after(p, PassingWhite::kStaysS / 2 - 0.5));
  CHECK(learned_after(p, 1));
}

// A white that the camera has shown before counts for nothing: a brighter one has to stay for as long as any.
static void a_white_shown_before_counts_for_nothing() {
  constexpr float kShown = 1.1f;
  PassingWhite p;
  without_it(p, 10 * PassingWhite::kStaysS, 1.0f, kShown);
  CHECK(!learned_after(p, PassingWhite::kStaysS - 0.25, kShown));
  CHECK(learned_after(p, 0.25, kShown));
}

// A signal that is not clean costs little for a moment, and all of it in kUncleanS.
static void a_break_costs_little_and_a_second_all() {
  PassingWhite broken, gone;
  CHECK(!learned_after(broken, PassingWhite::kStaysS - 1));
  broken.unclean(kPicture, 0.01);
  CHECK(!learned_after(broken, 0.75));
  CHECK(learned_after(broken, 0.5));
  CHECK(!learned_after(gone, PassingWhite::kStaysS - 1));
  gone.unclean(kPicture, PassingWhite::kUncleanS);
  CHECK(!learned_after(gone, PassingWhite::kStaysS - 0.25));
}

// What is drawn is the camera's white, up to one past a gap in a few updates, and nine tenths of the way back in kBackS,
// with the signal clean or not.
static void white_goes_up_at_once_and_back_slowly() {
  constexpr double kUpdate = 0.03;
  for (const bool clean : {true, false}) {
    PassingWhite p;
    CHECK(p.drawn(kPicture) == kPicture);
    for (int k = 0; k < 6; k++) p.seen(kPicture, kPast, kPicture, kUpdate);
    const float up = p.drawn(kPicture);
    for (double t = 0; t < PassingWhite::kBackS; t += kUpdate) {
      if (clean) p.seen(kPicture, kPicture, kPicture, kUpdate);
      else p.unclean(kPicture, kUpdate);
    }
    const float left = (p.drawn(kPicture) - kPicture) / (up - kPicture);
    const bool ok = up > 1.15f && up <= kPast && left > 0.08f && left < 0.12f;
    CHECK(ok);
    if (shown(ok))
      std::fprintf(stderr, "  clean %d: %.3f after six updates of 1.2, and %.0f %% of that left after %.0f s\n", clean,
                   up, 100 * left, PassingWhite::kBackS);
  }
}

// ---- a window in a dark room, which stands past a gap as well, but stays: 0.8 to 1.1, a fiftieth of the picture
static double room(double x, double row) { return 0.06 + 0.3 * (0.5 * row + 0.5 * x); }
static double window(double x, double row) {
  return x > 0.3 && x < 0.5 && row > 0.2 && row < 0.32 ? 0.8 + 0.3 * (row - 0.2) / 0.12 : room(x, row);
}

// With something to see in it, it is drawn as it is from the first, and is the camera's white after kStaysS, kept once
// it is out of view.
static void a_bright_window_is_the_cameras_white() {
  LevelsBench b;
  b.show(1, window);
  const float at_once = b.pl.drawn().white, not_yet = b.pl.camera().white;
  double stayed_s = 1;
  for (; stayed_s < 10 && b.pl.camera().white < 0.75f; stayed_s += 0.1) b.show(0.1, window);
  b.show(1, window);
  b.show(2, room);
  const float kept = b.pl.drawn().white;
  const bool ok = at_once >= 0.9f && not_yet <= 0.7f && std::fabs(stayed_s - PassingWhite::kStaysS) < 0.25 &&
                  kept >= 0.9f;
  CHECK(ok);
  if (shown(ok))
    std::fprintf(stderr, "  drawn %.3f at once (the camera's %.3f), the camera's after %.1f s, %.3f once it has gone\n",
                 at_once, not_yet, stayed_s, kept);
}

// So it is with the signal unclean for half a field every second ...
static void a_window_is_learned_from_a_signal_with_breaks() {
  LevelsBench b;
  b.show(1, room);
  int s = 0;
  for (; s < 30 && b.pl.camera().white < 0.9f; s++) {
    b.show(1, window);
    for (int k = 0; k < 120; k++) b.line(false);
  }
  CHECK(s >= 6 && s <= 8);
  if (shown(s >= 6 && s <= 8)) std::fprintf(stderr, "  the camera's after %d s\n", s);
}

// ... and by glimpses, a second in every three.
static void a_window_is_learned_by_glimpses() {
  LevelsBench b;
  b.show(1, room);
  int glimpses = 0;
  for (; glimpses < 30 && b.pl.camera().white < 0.9f; glimpses++) {
    b.show(1, window);
    b.show(2, room);
  }
  CHECK(glimpses >= 6 && glimpses <= 14);
  if (shown(glimpses >= 6 && glimpses <= 14)) std::fprintf(stderr, "  the camera's after %d glimpses\n", glimpses);
}

// A sky that comes up behind the OSD, with no gap under it, is the camera's at once.
static void a_sky_behind_the_osd_is_the_cameras_at_once() {
  const auto ground = [](double x, double row) { return under_an_osd(x, row, 1.1); };
  LevelsBench b;
  b.show(0.2, ground);
  b.show(0.2, [&](double x, double row) { return row < 0.4 ? 0.7 + 0.4 * x : ground(x, row); });
  const float white = b.pl.camera().white;
  CHECK(white >= 1.03f && white <= 1.12f);
  if (shown(white >= 1.03f && white <= 1.12f)) std::fprintf(stderr, "  a sky of 0.7 to 1.1: %.3f\n", white);
}

// Through the decoder: black is at blanking and white where the standard has it (100 IRE over a sync of 40; PAL
// 700 mV over one of 300), both ways of drawing. A picture of that range comes out as sent, white as 255 and what is
// just under it not, and Auto levels leaves it as it is.
static void white_is_where_the_standard_has_it() {
  constexpr float kSent[4] = {0, 0.5f, 0.95f, 1};
  for (const Tv *tv : kBothTv) {
    const double q = (tv->pic1 - tv->pic0) / 4;
    const float white = tv->white * (kBlank - kTip);
    const Signal s = video(1.0, on_the_grid, [&](Signal &sg, int64_t, double start) {
      for (int k = 0; k < 4; k++)
        sg.put(start + (tv->pic0 + k * q) * kUs, start + (tv->pic0 + (k + 1) * q) * kUs, kBlank + kSent[k] * white);
    }, *tv);
    for (const bool comb : {false, true})
      for (const bool own : {false, true}) {
        const std::vector<Picture> f = frames_of(s, PictureOpts{.comb = comb, .auto_levels = own});
        CHECK(!f.empty());
        if (f.empty()) continue;
        double got[4], off = 0;
        for (int k = 0; k < 4; k++) {
          const double from = tv->pic0 + (k + 0.3) * q;
          got[k] = stretch(f.back(), from, from + 0.4 * q, tv->std).g;
          off = std::max(off, std::fabs(got[k] - 255 * kSent[k]));
        }
        const bool ok = off < 2;
        CHECK(ok);
        if (shown(ok))
          std::fprintf(stderr, "  %s, comb %d, own black and white %d: black %.0f, half %.0f, 95 %% %.0f, white %.0f "
                       "(at most %.1f off)\n", tv->std.name, comb, own, got[0], got[1], got[2], got[3], off);
      }
  }
}

// ... and a picture brighter than the standard's white (as a camera that overshoots it sends) keeps its highlights
// apart, both ways of drawing, within a second; with the standard's levels they are one white.
static void highlights_over_the_standard_white_are_kept() {
  constexpr float kWhite = kNtscTv.white * (kBlank - kTip);
  const Signal s = video(1.0, on_the_grid, [&](Signal &sg, int64_t, double start) {
    const double q = (kNtscTv.pic1 - kNtscTv.pic0) / 4;
    const float lv[4] = {0.05f, 0.4f, 1.1f, 1.3f};
    for (int k = 0; k < 4; k++)
      sg.put(start + (kNtscTv.pic0 + k * q) * kUs, start + (kNtscTv.pic0 + (k + 1) * q) * kUs, lv[k] * kWhite);
  });
  // the green of the pixel in the middle of quarter k of row 240 (grey: all three the same)
  const auto at = [](const Picture &p, int k) { return p.px[(240 * 720 + 90 + 180 * k) * 4 + 1]; };
  for (const bool comb : {false, true}) {
    PictureOpts p = comb ? kComb : PictureOpts{};
    const std::vector<Picture> fixed = frames_of(s, p);
    p.auto_levels = true;
    const std::vector<Picture> own = frames_of(s, p);
    CHECK(!fixed.empty() && !own.empty());
    if (fixed.empty() || own.empty()) continue;
    const Picture &f = fixed.back(), &o = own.back();
    const bool ok = at(f, 2) >= 250 && at(f, 3) >= 250 && at(o, 3) >= 245 && at(o, 2) + 25 <= at(o, 3) &&
                    at(o, 0) <= 20;
    CHECK(ok);
    if (shown(ok))
      std::fprintf(stderr, "  comb %d: fixed %d %d %d %d, own black and white %d %d %d %d\n", comb, at(f, 0), at(f, 1),
                   at(f, 2), at(f, 3), at(o, 0), at(o, 1), at(o, 2), at(o, 3));
  }
}

// The lines that are black in the frame, whatever is on them, are not measured: a camera that has blanking there is
// not taken to be that dark. Both ways of drawing.
static void lines_that_are_not_seen_are_not_measured() {
  constexpr float kWhite = kNtscTv.white * (kBlank - kTip);
  constexpr int kSteps = 16;
  const Signal s = video(1.0, on_the_grid, [&](Signal &sg, int64_t line, double start) {
    // (which of its field's picture lines this is, counted from the field's first broad pulse as the decoder does)
    const int64_t field = 2 * line / kNtscTv.per_field, first = (field * kNtscTv.per_field + kNtscTv.eq) / 2;
    const int64_t k = line - first - kNtsc.window.first_line;
    const bool seen = kNtsc.window.lit(k);
    const double q = (kNtscTv.pic1 - kNtscTv.pic0) / kSteps;
    for (int i = 0; i < kSteps; i++)
      sg.put(start + (kNtscTv.pic0 + i * q) * kUs, start + (kNtscTv.pic0 + (i + 1) * q) * kUs,
             seen ? (0.2f + 0.7f * static_cast<float>(i) / (kSteps - 1)) * kWhite : kBlank);
  });
  for (const bool comb : {false, true}) {
    const BlackWhite got = watched(s, PictureOpts{.comb = comb, .auto_levels = true}).st.camera_range;
    const bool ok = near(got, {0.2f, 0.9f}, 0.03f);
    CHECK(ok);
    if (shown(ok))
      std::fprintf(stderr, "  comb %d: black %.3f white %.3f (sent: 0.2, 0.9)\n", comb, got.black, got.white);
  }
}

// Every case, in the order they are run in (cases.h; ctest has an entry for each: native/CMakeLists.txt).
static const TestCase kCases[] = {
    KP_CASE(the_picture_gets_its_own_black_and_white),
    KP_CASE(the_camera_range_only_widens),
    KP_CASE(a_weak_signal_keeps_the_range_but_teaches_nothing),
    KP_CASE(a_weak_start_does_not_hold_the_range_up),
    KP_CASE(switched_off_and_on_again),
    KP_CASE(the_colour_does_not_move_the_points),
    KP_CASE(the_osd_is_not_the_cameras_white),
    KP_CASE(a_bold_logos_edges_are_not_the_cameras_white),
    KP_CASE(a_picture_of_fine_detail_has_no_gap),
    KP_CASE(a_logo_goes_and_white_comes_back),
    KP_CASE(a_logo_is_not_kept_through_a_weak_signal),
    KP_CASE(a_logo_is_forgotten_as_it_is_switched_off),
    KP_CASE(a_white_is_the_cameras_once_it_has_stayed),
    KP_CASE(no_more_than_that_is_kept),
    KP_CASE(a_white_shown_before_counts_for_nothing),
    KP_CASE(a_break_costs_little_and_a_second_all),
    KP_CASE(white_goes_up_at_once_and_back_slowly),
    KP_CASE(a_bright_window_is_the_cameras_white),
    KP_CASE(a_window_is_learned_from_a_signal_with_breaks),
    KP_CASE(a_window_is_learned_by_glimpses),
    KP_CASE(a_sky_behind_the_osd_is_the_cameras_at_once),
    KP_CASE(white_is_where_the_standard_has_it),
    KP_CASE(highlights_over_the_standard_white_are_kept),
    KP_CASE(lines_that_are_not_seen_are_not_measured),
};

int main(int argc, char **argv) {
  run_cases(kCases, argc, argv);
  std::printf("%d checks, %d failed\n", g_checks, g_failed);
  return g_failed ? 1 : 0;
}
