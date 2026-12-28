// kp_torn_lines_tests: Hold torn lines (PictureOpts::hold_frames, torn_lines.h) (ctest: "torn_lines.*"). What the
// decoder shows of a signal made here with bursts of interference in it, of a clean one and of one with a dropout,
// by itself and with the app's other picture switches; what a held row shows (the frames' part in it, deinterlace.h,
// by itself as well); and the rule on lines made here: a busy picture with a clean
// sync is not torn, and rows torn by the dozen are a weak signal's. (A signal upside down: weak_signal_tests.cpp.)
// What it shares with the decoder's other test programs is in decoder_tests.h.
//
//   kp_torn_lines_tests              every case; exits 1 if any fails
//   kp_torn_lines_tests NAME...      those cases alone (--list: their names), as ctest runs them: an entry a case
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <functional>
#include <utility>
#include <vector>

#include "cases.h"
#include "decoder_tests.h"
#include "deinterlace.h"
#include "log.h"
#include "torn_lines.h"
#include "video.h"

// PictureOpts::hold_frames, by itself and with the app's other picture switches (the comb filter, smooth lines).
constexpr PictureOpts kHoldAlone{.hold_frames = 2}, kAppPicture{.comb = true, .smooth_lines = true},
    kAppHolding{.comb = true, .smooth_lines = true, .hold_frames = 2};

// Interference strong enough to capture the discriminator: its output anywhere in its range (+-10 MHz at 20 MS/s),
// a fresh value every sample.
static float interference(Noise &nz) { return static_cast<float>((nz.uniform() - 0.5) * 20); }
// ... in place of the signal over [t0, t1) seconds
static void interference(Signal &s, double t0, double t1, uint64_t seed) {
  Noise nz{seed};
  const size_t a = static_cast<size_t>(t0 * kFs), b = std::min(s.d.size(), static_cast<size_t>(t1 * kFs));
  for (size_t i = a; i < b; i++) s.d[i] = interference(nz);
}
// ... or a carrier with nothing on it, 14 dB over the signal: the discriminator reads its frequency, `level`, and a
// little of the signal's beat with it
static void bare_carrier(Signal &s, double t0, double t1, float level) {
  const size_t a = static_cast<size_t>(t0 * kFs), b = std::min(s.d.size(), static_cast<size_t>(t1 * kFs));
  double beat = 0;
  for (size_t i = a; i < b; i++) {
    const double apart = s.d[i] - level;
    beat += 2 * M_PI * apart * 1e6 / kFs;
    s.d[i] = level + static_cast<float>(0.2 * apart * std::cos(beat));
  }
}

// How many rows of got differ from the same rows of the clean decode's picture that began where it did (in over 2 %
// of their pixels, by more than 40 in a colour), and are not held ones, which are the picture before's (undrawn_line).
// A picture that began where none of the clean ones did: all of them.
static int rows_apart(const std::vector<Picture> &clean, const Picture &got, const Picture &before, bool smooth) {
  const Picture *c = nullptr;
  for (const Picture &p : clean)
    if (std::fabs(p.times.t_first - got.times.t_first) < 0.3 * kT / kFs) c = &p;
  const size_t rowb = 720 * 4, rows = got.px.size() / rowb;
  if (!c || c->px.size() != got.px.size()) return static_cast<int>(rows);
  int n = 0;
  for (size_t r = 0; r < rows; r++) {
    if (undrawn_line(got, before, r, smooth)) continue;
    int off = 0;
    for (size_t i = r * rowb; i < (r + 1) * rowb; i++) off += std::abs(c->px[i] - got.px[i]) > 40;
    n += off > static_cast<int>(rowb / 50);
  }
  return n;
}

// Bursts of interference 0.6 ms long (a Wi-Fi beacon's length, ~9 lines of a field), one every 102.4 ms (a beacon's
// period) on a still picture: in the picture each lands in, the rows it tears are left as the picture before had them,
// so that picture is the clean one but for those and a row at the burst's edge. Without the switch they are torn.
// (Of noise; and of a bare carrier, which is no noise at all: a flat bar across the picture, bright or dark by where it
// is, and at the sync's own frequency or under it as well.)
// (Only the pictures the bursts land in are looked at: with or without the switch alike, the picture a frame after a
// burst has its top rows a little to one side, and with the comb filter the noise in the burst's place turns colour
// on for a few fields, which here is off.)
// smooth_torn: so many rows of each burst, at least, are to be seen torn with smooth lines (the lines made up between
// two torn ones are not counted, nor are a flat bar's own: rows_apart).
static void bursts_show_the_rows_before(const char *of, int smooth_torn,
                                        const std::function<void(Signal &, double, double, uint64_t)> &burst) {
  const Signal clean = still_stripes(0.9);
  Signal hit = clean;
  std::vector<double> at;  // when each burst begins (s)
  for (double t = 0.2; t + 0.0006 < 0.9; t += 0.1024) {
    burst(hit, t, t + 0.0006, 0x5eed0000u + at.size());
    at.push_back(t);
  }
  const int bursts = static_cast<int>(at.size());
  const DecoderOpts grey{.colour = false};
  for (const auto &[base, holding] : {std::pair{PictureOpts{}, kHoldAlone}, std::pair{kAppPicture, kAppHolding}}) {
    const std::vector<Picture> ref = frames_of(clean, base, nullptr, grey);
    const Watched torn = watched(hit, base, nullptr, grey), held = watched(hit, holding, nullptr, grey);
    // the rows apart in the pictures the bursts land in
    const auto apart = [&](const std::vector<Picture> &got) {
      int n = 0;
      for (size_t i = 1; i < got.size(); i++)
        for (const double t : at)
          if (got[i].times.t_first <= kT0 + t && kT0 + t < got[i].times.t_last)
            n += rows_apart(ref, got[i], got[i - 1], base.smooth_lines);
      return n;
    };
    const int apart_torn = apart(torn.pics), apart_held = apart(held.pics);
    const bool ok = apart_torn >= (base.smooth_lines ? smooth_torn : 12) * bursts && apart_held <= 2 * bursts &&
                    held.st.rows_held > 0 && torn.pics.size() == held.pics.size();
    CHECK(ok);
    if (shown(ok))
      std::fprintf(stderr, "  %d bursts of %s (comb %d, smooth %d): rows apart from the clean one's %d torn, %d held; "
                   "rows torn %llu, held %llu; pictures %zu / %zu\n", bursts, of, base.comb, base.smooth_lines, apart_torn,
                   apart_held, (unsigned long long)held.st.rows_torn, (unsigned long long)held.st.rows_held,
                   torn.pics.size(), held.pics.size());
  }
}
static void a_burst_shows_the_rows_before() {
  bursts_show_the_rows_before("noise", 7, [](Signal &s, double t0, double t1, uint64_t seed) {
    interference(s, t0, t1, seed);
  });
}
static void so_does_one_of_a_bare_carrier() {
  for (const auto &[of, level] : {std::pair{"a carrier at 3 MHz", 3.f}, std::pair{"... 0.5 MHz", 0.5f},
                                  std::pair{"... the tip", kTip}, std::pair{"... under it", -4.f}})
    bursts_show_the_rows_before(of, 1, [&](Signal &s, double t0, double t1, uint64_t) {
      bare_carrier(s, t0, t1, level);
    });
}

// A moving picture with the same bursts, and a dropout of a frame: every row of a picture is the clean one's or the
// picture before's to the byte, the last thing shown there, and none is of the one before that. A few rows are
// neither, torn at a burst's edges.
static void a_held_row_is_the_last_picture_shown() {
  const Signal clean = moving_stripes(0.9);
  Signal hit = clean;
  for (double t = 0.2; t + 0.0006 < 0.6; t += 0.1024) interference(hit, t, t + 0.0006, 0x5eed1000u + std::llround(t * 1e4));
  interference(hit, 0.7, 0.7 + 1 / 30.0, 0xd20a);
  const DecoderOpts grey{.colour = false};
  for (const bool strips : {false, true}) {
    PictureOpts p = kHoldAlone;
    p.strips = strips;
    const std::vector<Picture> ref = frames_of(clean, p, nullptr, grey), got = frames_of(hit, p, nullptr, grey);
    LinesShown all;
    for (size_t i = 4; i < std::min(ref.size(), got.size()); i++) {
      const LinesShown l = lines_of(ref[i], got, i, 40, false);
      all.before += l.before, all.neither += l.neither, all.older += l.older;
    }
    const bool ok = ref.size() == got.size() && all.before > 400 && all.older == 0 && all.neither < all.before / 3;
    CHECK(ok);
    if (shown(ok))
      std::fprintf(stderr, "  moving, strips %d: %zu pictures (clean %zu); lines not the clean picture's: %d the picture "
                   "before's, %d neither, %d of these the one's before that\n", strips, got.size(), ref.size(),
                   all.before, all.neither, all.older);
  }
}

// The frames by themselves (FieldFrames), their fields of noise with rows held, never reached or both, in runs and
// alone: a frame line of such rows alone is the picture before's to the byte, and any other is what the field's rows
// that are drawn make over the picture before; and the pictures are the same whole or in strips, kept by a keeper or
// not. The lines over and under them are black (PictureWindow::lit_from), whatever was drawn for them and whatever the
// keeper's spare had there.
static void rows_not_drawn_stay_as_shown() {
  constexpr PictureWindow kWindow = kNtsc.window;
  // (the rows that are not black, and their lines)
  constexpr int W = 64, kTop = kWindow.lit_from, A = kWindow.lit_to - kTop, H = 2 * A;
  constexpr size_t kRowB = W * 4;
  using Px = std::vector<uint8_t>;
  for (const bool smooth : {false, true}) {
    // Which rows of field n are drawn: all of the first two, then most, less a run, some alone, and at times the end
    const auto drawn = [](int n, int r) {
      if (n < 2) return true;
      const int from = n * 37 % A;
      return !(r >= from && r < from + 40) && (r * 7 + n * 3) % 11 != 0 && !(n % 5 == 4 && r > A - 30);
    };
    const auto run = [&](bool strips, bool keeper) {
      std::vector<Px> pics;
      bool black = true;
      PictureBuffer spare = std::make_shared<Px>(kRowB * kWindow.frame_lines(), uint8_t{0x77});
      const PictureKeeper keep = [&](const Frame &, PictureBuffer &b) { std::swap(b, spare); };
      FieldFrames out(W, true, [&](const Frame &f) {
        if (!f.finished()) return;
        const uint8_t *px = f.data + 2 * kTop * kRowB, *end = px + H * kRowB;
        pics.emplace_back(px, end);
        for (const uint8_t *b = f.data; b < f.data + kRowB * f.height; b += b + 1 == px ? H * kRowB + 1 : 1)
          black &= *b == ((b - f.data) % 4 == 3 ? 0xff : 0);
      }, keeper ? keep : PictureKeeper{});
      out.set_std(kNtsc);
      const PictureOpts p{.smooth_lines = smooth, .strips = strips};
      Noise nz{0xf1e1d};
      for (int n = 0; n < 24; n++) {
        out.begin(n % 2, p);
        for (int k = 0; k < kWindow.lines; k++) {
          const int r = k - kTop;
          uint32_t px[W];
          if (r < 0 || r >= A) std::fill(px, px + W, 0x12345678u);
          else for (uint32_t &x : px) x = static_cast<uint32_t>(nz.uniform() * 4294967295.0);
          if (!drawn(n, r) && r % 3 == 0) continue;  // (its line never came; or else held)
          std::copy(px, px + W, out.row(k, !drawn(n, r)));
          out.drawn(k, 0, p);
        }
      }
      out.begin(0, p);
      CHECK(black);
      return pics;
    };
    const std::vector<Px> whole = run(false, false);
    CHECK(whole.size() == 24);
    CHECK(run(true, false) == whole && run(false, true) == whole && run(true, true) == whole);
    // ... against each field made into a frame here, over the picture before
    Noise nz{0xf1e1d};
    Deinterlacer lines;
    int kept = 0, made = 0, mixed = 0, wrong = 0;
    for (int n = 0; n < 24 && n < static_cast<int>(whole.size()); n++) {
      Px field(static_cast<size_t>(W) * A * 4), frame(static_cast<size_t>(W) * H * 4);
      for (size_t i = 0; i < field.size(); i += 4) {
        const uint32_t x = static_cast<uint32_t>(nz.uniform() * 4294967295.0);
        std::copy_n(reinterpret_cast<const uint8_t *>(&x), 4, field.data() + i);
      }
      const bool upper = n % 2 == 1;
      Px rows(A);
      for (int r = 0; r < A; r++) rows[r] = drawn(n, r);
      if (n > 0) frame = whole[n - 1];
      if (smooth) lines.smooth(field.data(), rows.data(), upper, W, A, frame.data(), 0, H);
      else double_lines(field.data(), rows.data(), W, A, frame.data(), 0, H);
      for (int y = 0; y < H; y++) {
        const int r = y / 2;
        const bool own = (y % 2 == 0) == upper;
        const int other = !smooth || own ? r : upper ? std::min(r + 1, A - 1) : std::max(r - 1, 0);
        const auto same = [&](const Px &as) {
          return std::equal(as.data() + y * kRowB, as.data() + (y + 1) * kRowB, whole[n].data() + y * kRowB);
        };
        if (!drawn(n, r) && !drawn(n, other)) kept++, wrong += !same(whole[n - 1]);
        else made++, mixed += drawn(n, r) != drawn(n, other), wrong += !same(frame);
      }
    }
    const bool ok = wrong == 0 && kept > 1000 && made > 1000 && (mixed > 500) == smooth;
    CHECK(ok);
    if (shown(ok))
      std::fprintf(stderr, "  smooth %d: %d lines of rows not drawn, %d of drawn ones (%d of one of each), %d wrong\n",
                   smooth, kept, made, mixed, wrong);
  }
}

// A clean picture, moving, is never held: the same pictures with the switch as without it, to the byte.
static void a_clean_picture_is_never_held() {
  const Signal s = moving_stripes(0.5);
  for (const auto &[base, holding] : {std::pair{PictureOpts{}, kHoldAlone}, std::pair{kAppPicture, kAppHolding}}) {
    const Watched w = watched(s, holding);
    CHECK(same_pictures(frames_of(s, base), w.pics));
    CHECK(w.st.rows_torn == 0 && w.st.rows_held == 0);
  }
}

// A dropout of 0.2 s (interference in place of the signal): each row is held one frame or two in a row at most, as
// set, so the first or the first two frames of it (two or four pictures, a field each) are the last one before it, and
// the rest is noise. Without the switch none is. Once the signal is back, so is the picture.
static void a_dropout_is_held_as_many_frames_as_set() {
  const Signal clean = still_stripes(0.9);
  Signal hit = clean;
  const double t0 = 0.4, t1 = 0.6;
  interference(hit, t0, t1, 0xd209);
  for (const auto &[base, holding] : {std::pair{PictureOpts{}, kHoldAlone}, std::pair{kAppPicture, kAppHolding}}) {
    const std::vector<Picture> ref = frames_of(clean, base);
    const auto like_clean = [&](const std::vector<Picture> &got, double from, double to) {
      int n = 0;
      for (size_t i = 1; i < got.size(); i++)
        if (const Picture &p = got[i]; p.times.t_first > kT0 + from && p.times.t_last < kT0 + to)  // under 5 % of its rows
          n += rows_apart(ref, p, got[i - 1], base.smooth_lines) * 20 < static_cast<int>(p.px.size() / (720 * 4));
      return n;
    };
    const int in_torn = like_clean(frames_of(hit, base), t0 + kT / kFs, t1);
    const int pictures_after = like_clean(ref, t1 + 2 * kLockS, 0.9);
    int in_held[3] = {in_torn};
    for (const int frames : {1, 2}) {
      PictureOpts p = holding;
      p.hold_frames = static_cast<uint8_t>(frames);
      const std::vector<Picture> held = frames_of(hit, p);
      in_held[frames] = like_clean(held, t0 + kT / kFs, t1);
      const int after = like_clean(held, t1 + 2 * kLockS, 0.9);
      // (the pictures the dropout begins in and the last one held may be noise in part)
      const bool ok = in_torn == 0 && in_held[frames] >= 2 * frames - 2 && in_held[frames] <= 2 * frames &&
                      after == pictures_after && after > 0;
      CHECK(ok);
      if (shown(ok))
        std::fprintf(stderr, "  a dropout (comb %d, smooth %d): pictures in it like the clean one %d torn, %d held for "
                     "%d frames at most; after it %d of %d\n", base.comb, base.smooth_lines, in_torn, in_held[frames],
                     frames, after, pictures_after);
    }
    CHECK(in_held[2] == in_held[1] + 2);  // a frame more: two pictures
  }
}

// ---------------------------------------------------------------------------------------- the rule by itself
// TornLines as the decoder drives it with the comb filter off, on lines made here at the test signal's levels: each
// kept a piece at a time, measured as it ends, and judged as its row is about to be drawn.
constexpr int kRows = kNtsc.window.lines;
struct Rule {
  TornLines torn{kFs};
  uint64_t at = 0;  // the next line's first sample
  std::function<std::vector<uint8_t>(int)> noisy;  // the marks of line(row) (Demodulated::noisy); none: not known
  SampleRings R;                                   // the decoder's rings, and is piece i of a field's in them?
  std::function<bool(int)> in_rings = [](int) { return false; };
  Rule() {
    torn.set_std(kNtsc);
    torn.set_frames(2);
  }
  // A field (0 or 1) of the lines line(row): how many of its rows are held
  int field(int which, const std::function<std::vector<float>(int)> &line) {
    torn.begin_field();
    int held = 0, piece = 0;
    for (int k = 0; k < kRows; k++) {
      const Demodulated b{.d = line(k), .noisy = noisy ? noisy(k) : std::vector<uint8_t>{}};
      const std::vector<float> &d = b.d;
      for (size_t i = 0; i < d.size(); i += 512) {
        const size_t n = std::min<size_t>(512, d.size() - i);
        const bool in = in_rings(piece++);
        torn.keep(at + i, b, i, n, in);
        std::vector<float> others(n);  // (what the notch chain would have put there, say: nothing like them)
        for (size_t j = 0; j < n; j++) others[j] = j % 2 ? 99.f : -99.f;
        R.put_raw(in ? d.data() + i : others.data(), n);
      }
      torn.line(k, R, static_cast<double>(at), static_cast<double>(d.size()), +1.f, {kTip, kBlank});
      held += torn.hold_row(which, k, 0);
      at += d.size();
    }
    return held;
  }
};

// A line: its sync, and a picture at one level from end to end
static std::vector<float> a_line(float level) {
  std::vector<float> d(static_cast<size_t>(kT), kBlank);
  std::fill(d.begin(), d.begin() + std::lround(4.7 * kUs), kTip);
  std::fill(d.begin() + std::lround(kNtscTv.pic0 * kUs), d.begin() + std::lround(kNtscTv.pic1 * kUs), level);
  return d;
}
// ... with interference over [from, to) us of it
static std::vector<float> hit(std::vector<float> d, double from_us, double to_us, Noise &nz) {
  const size_t a = static_cast<size_t>(from_us * kUs), b = std::min(d.size(), static_cast<size_t>(to_us * kUs));
  for (size_t i = a; i < b; i++) d[i] = interference(nz);
  return d;
}

// A lamp shone into the camera: the picture far over white on every line, out of the video's reach from one end of
// it to the other. No line of it is torn, for its sync is clean. With interference over the sync as well, every
// line is.
static void a_busy_picture_with_a_clean_sync_is_not_torn() {
  const float lamp = 12;  // MHz: white is near 4, and nothing over 7 is the video's
  Rule clean, noisy;
  Noise nz{0x1a3b};
  int held = 0;
  for (int f = 0; f < 4; f++) held += clean.field(f % 2, [&](int) { return a_line(lamp); });
  CHECK(clean.torn.rows_torn() == 0 && held == 0);
  for (int f = 0; f < 4; f++) noisy.field(f % 2, [&](int) { return hit(a_line(lamp), 0, 9, nz); });
  CHECK(noisy.torn.rows_torn() == 4u * kRows);
}

// A line without a sync is one of a bare carrier's only if nothing else is on it either. A black picture has its syncs,
// and a line of picture whose sync was lost has its picture: a weak signal's sync tip goes first, by itself, and what
// is left is worth showing. A flat line is held whatever level it is at, with some noise on it, and however many there
// are, for as long as is set: a transmitter that loses its camera shows what it sends from then on.
static void a_line_with_nothing_on_it_is_not_the_cameras() {
  Noise nz{0xf1a7};
  const auto noisy = [&](std::vector<float> d, double sd) {
    for (float &x : d) x += static_cast<float>(nz.normal2(sd).first);
    return d;
  };
  const auto flat = [](float level) { return std::vector<float>(static_cast<size_t>(kT), level); };
  const auto no_sync = [](float level) {
    std::vector<float> d = a_line(level);
    std::fill(d.begin(), d.begin() + std::lround(4.7 * kUs), kBlank);
    return d;
  };
  // a line in ten of these, and then every one: the rows held in a field of each
  const auto held = [&](const std::function<std::vector<float>()> &line) {
    Rule r;
    for (int f = 0; f < 2; f++) r.field(f, [&](int) { return noisy(a_line(kGrey), 0.2); });
    const int some = r.field(0, [&](int k) { return k % 10 == 5 ? line() : noisy(a_line(kGrey), 0.2); });
    std::vector<int> all;
    for (int f = 0; f < 6; f++) all.push_back(r.field(f % 2, [&](int) { return line(); }));
    all.insert(all.begin(), some);
    return all;
  };
  constexpr int kSome = 2 * ((kRows + 4) / 10);  // (the row after each is held with it)
  for (const float level : {3.f, 0.5f, kBlank, kTip, -4.f}) {
    const std::vector<int> n = held([&] { return noisy(flat(level), 0.3); });
    // (those held in the first of these fields have had one of their two frames)
    const bool ok = n == std::vector{kSome, kRows, kRows, kRows - kSome, kRows, 0, 0};
    CHECK(ok);
    if (shown(ok))
      std::fprintf(stderr, "  flat at %.1f MHz: held one in ten %d, then %d %d %d %d %d %d\n", level, n[0], n[1], n[2],
                   n[3], n[4], n[5], n[6]);
  }
  const std::vector<int> none(7, 0);
  for (const float level : {kBlank, kGrey, 4.f}) CHECK(held([&] { return noisy(a_line(level), 0.3); }) == none);
  for (const float level : {kGrey, 4.f}) CHECK(held([&] { return noisy(no_sync(level), 0.3); }) == none);
}

// The lines are read off the decoder's rings where the output is in those as it is (with the comb filter), and off a
// ring of its own where it is not: either way the same rows are torn and held. Where it goes from the one to the other
// in the middle of a line, that line is not measured, and is not torn for what the rings had in its place.
static void either_ring_says_the_same() {
  uint64_t torn[3], held[3];
  for (int way = 0; way < 3; way++) {
    Rule r;
    Noise nz{0x77};
    if (way == 1) r.in_rings = [](int) { return true; };
    if (way == 2) r.in_rings = [](int piece) { return piece / 100 % 2 == 1; };  // (three pieces to a line)
    for (int f = 0; f < 6; f++) r.field(f % 2, [&](int k) { return k % 40 < 3 ? hit(a_line(kGrey), 0, 40, nz) : a_line(kGrey); });
    torn[way] = r.torn.rows_torn(), held[way] = r.torn.rows_held();
  }
  const bool ok = torn[0] >= 100 && held[0] >= 100 && torn[1] == torn[0] && held[1] == held[0] && torn[2] <= torn[0] &&
                  torn[2] + 6 * 8 >= torn[0];
  CHECK(ok);
  if (shown(ok))
    std::fprintf(stderr, "  rows torn / held off its own ring %llu / %llu, off the decoder's %llu / %llu, by turns %llu / %llu\n",
                 (unsigned long long)torn[0], (unsigned long long)held[0], (unsigned long long)torn[1],
                 (unsigned long long)held[1], (unsigned long long)torn[2], (unsigned long long)held[2]);
}

// Interference that the discriminator's output does not show, its carrier followed (carrier_track.h), but the front end
// knows of (Demodulated::noisy), tears a line as what shows does: here the sync is hit as well. A few marks are not
// enough, and a line whose sync came out clean, marked or not, is not torn.
static void a_line_known_to_be_noise_is_torn() {
  Noise nz{0x5eed};
  const auto line = [](int) { return a_line(kGrey); };
  const auto hit_sync = [&](int) { return hit(a_line(kGrey), 0, 9, nz); };
  const auto marked = [](double from_us, double to_us) {
    return [=](int) {
      std::vector<uint8_t> m((static_cast<size_t>(kT) + Demodulated::kMark - 1) / Demodulated::kMark, 0);
      for (size_t i = 0; i < m.size(); i++) {
        const double us = static_cast<double>(i * Demodulated::kMark) / kUs;
        m[i] = us >= from_us && us < to_us;
      }
      return m;
    };
  };
  const auto torn = [&](const std::function<std::vector<float>(int)> &of, double from_us, double to_us) {
    Rule r;
    r.noisy = marked(from_us, to_us);
    for (int f = 0; f < 4; f++) r.field(f % 2, of);
    return r.torn.rows_torn();
  };
  const uint64_t known = torn(hit_sync, 0, 35), shown_only = torn(hit_sync, 0, 0), few = torn(hit_sync, 20, 26),
                 clean_sync = torn(line, 0, 99);
  const bool ok = known == 4u * kRows && shown_only == 0 && few == 0 && clean_sync == 0;
  CHECK(ok);
  if (shown(ok))
    std::fprintf(stderr, "  rows torn: %llu with 35 us known to be noise, %llu with none, %llu with 6 us, %llu with "
                 "all of it and a clean sync\n", (unsigned long long)known, (unsigned long long)shown_only,
                 (unsigned long long)few, (unsigned long long)clean_sync);
}

// Rows torn by the dozen are a weak signal's, whose noise is shown as it is. Here every fourth line is torn, over
// its sync and half of its picture: the first of them are held, until enough of the last few hundred rows were
// torn, and from there on none is. A line that is noise from end to end is held all the same.
static void many_torn_rows_are_a_weak_signals() {
  Rule r;
  Noise nz{0x77ee};
  const auto clean = [](int) { return a_line(kGrey); };
  const auto weak = [&](int k) { return k % 4 == 0 ? hit(a_line(kGrey), 0, 35, nz) : a_line(kGrey); };
  const auto lost = [&](int k) { return k >= 101 && k <= 103 ? hit(a_line(kGrey), 0, 64, nz) : weak(k); };
  for (int f = 0; f < 2; f++) r.field(f, clean);  // (every row shown: a row is held only once it has been)
  const int first = r.field(0, weak);
  int later = r.field(1, weak);
  const uint64_t torn_before = r.torn.rows_torn();
  for (int f = 0; f < 4; f++) later += r.field(f % 2, weak);
  const uint64_t torn_later = r.torn.rows_torn() - torn_before;
  const int with_lost = r.field(0, lost);
  const bool ok = first > 0 && later == 0 && torn_later == 4u * ((kRows + 3) / 4) && with_lost == 3;
  CHECK(ok);
  if (shown(ok))
    std::fprintf(stderr, "  every fourth row torn: %d rows held in the first field of it, %d in the five after (%llu "
                 "torn in the last four); with three rows lost from end to end, %d held\n", first, later,
                 (unsigned long long)torn_later, with_lost);
}

// Rows that stay lost are held for as many frames as is set, a frame being a field of either kind, and then drawn as
// they are. Set lower or higher on the way, the new number counts from the first frame they were held.
static void rows_are_held_as_long_as_is_set() {
  Noise nz{0x4e1d};
  const auto clean = [](int) { return a_line(kGrey); };
  const auto lost = [&](int k) { return k >= 101 && k <= 103 ? hit(a_line(kGrey), 0, 64, nz) : a_line(kGrey); };
  // the rows held in six fields of it: at most `most` frames, and `then` from the second frame on
  const auto held = [&](int most, int then) {
    Rule r;
    for (int f = 0; f < 2; f++) r.field(f, clean);
    std::vector<int> n;
    for (int f = 0; f < 6; f++) {
      r.torn.set_frames(f < 2 ? most : then);
      n.push_back(r.field(f % 2, lost));
    }
    return n;
  };
  // (four: the clean row after them is held with them, and as it has been drawn it may be held anew)
  CHECK((held(1, 1) == std::vector{4, 4, 0, 0, 1, 1}));
  CHECK((held(2, 2) == std::vector{4, 4, 4, 4, 0, 0}));
  CHECK((held(2, 1) == std::vector{4, 4, 0, 0, 1, 1}));
  CHECK((held(1, 2) == std::vector{4, 4, 4, 4, 0, 0}));
}

// A line torn by interference, on a signal that is clean but for it, is grey (Decoder::colour): so its noise stays out of
// what the others' colour is made with, the reference and the lines they are combed with. Bars of colour with every 60th
// line or so torn, two at a time, the hsync after them gone too, and Hold torn lines off, so that all of it is drawn: how
// far the colours of the rows clear of a torn one are off the clean signal's, rms: 2.4 levels in NTSC and 1.9 in PAL. (In
// colour, as a noisy signal's lines are whose hsync is not found, 3.7 in both.)
static void a_torn_line_leaves_the_others_colours() {
  for (const Tv *tv : kBothTv) {
    const Signal s = bar_video(*tv, 0.7);
    Signal hit = s;
    Noise nz{0x9e3779b97f4a7c15ull};
    const double line = tv->line_us * kUs;
    for (double at = 0.3 * kFs; at < static_cast<double>(s.d.size()) - 4 * line; at += (40 + 40 * nz.uniform()) * line)
      for (size_t i = static_cast<size_t>(at); i < static_cast<size_t>(at + 2.1 * line); i++)
        hit.d[i] = static_cast<float>(std::clamp(nz.normal2(6).first, -10.0, 10.0));
    const std::vector<Picture> want = frames_of(s, kComb), got = frames_of(hit, kComb);
    double sum = 0, n = 0;
    for (size_t p = 24; p < std::min(want.size(), got.size()); p++) {
      const int rows = tv->std.window.frame_lines();
      std::vector<double> colour(rows), bright(rows);
      for (int i = 0; i < rows * 720; i++) {
        const uint8_t *a = &want[p].px[4 * i], *b = &got[p].px[4 * i];
        colour[i / 720] += std::pow(a[0] - a[1] - b[0] + b[1], 2) + std::pow(a[2] - a[1] - b[2] + b[1], 2);
        bright[i / 720] += std::abs(a[1] - b[1]);
      }
      for (int y = 2; y < rows - 2; y++) {
        const auto here = bright.begin() + y;
        const bool clear = std::all_of(here - 2, here + 3, [](double d) { return d < 30 * 720; });
        if (clear) sum += colour[y], n += 720;
      }
    }
    const double off = n ? std::sqrt(sum / n) : 1e9;
    const bool ok = want.size() == got.size() && off < 3;
    CHECK(ok);
    if (shown(ok)) std::fprintf(stderr, "  %s, lines torn by twos: the colours %.1f levels off\n", tv->std.name, off);
  }
}

// Every case, in the order they are run in (cases.h; ctest has an entry for each: native/CMakeLists.txt).
static const TestCase kCases[] = {
    KP_CASE(a_burst_shows_the_rows_before),
    KP_CASE(so_does_one_of_a_bare_carrier),
    KP_CASE(a_held_row_is_the_last_picture_shown),
    KP_CASE(rows_not_drawn_stay_as_shown),
    KP_CASE(a_clean_picture_is_never_held),
    KP_CASE(a_dropout_is_held_as_many_frames_as_set),
    KP_CASE(a_busy_picture_with_a_clean_sync_is_not_torn),
    KP_CASE(a_line_with_nothing_on_it_is_not_the_cameras),
    KP_CASE(either_ring_says_the_same),
    KP_CASE(a_line_known_to_be_noise_is_torn),
    KP_CASE(many_torn_rows_are_a_weak_signals),
    KP_CASE(rows_are_held_as_long_as_is_set),
    KP_CASE(a_torn_line_leaves_the_others_colours),
};

int main(int argc, char **argv) {
  if (std::getenv("KP_TEST_DEBUG")) set_log_debug(true);
  run_cases(kCases, argc, argv);
  std::printf("%d checks, %d failed\n", g_checks, g_failed);
  return g_failed ? 1 : 0;
}
