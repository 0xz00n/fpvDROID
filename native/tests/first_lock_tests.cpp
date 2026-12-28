// kp_first_lock_tests: how soon a weak signal's lock has a picture, and that it is in its place (ctest: "first_lock.*"):
// the vertical sync by the fields before (vert_sync.h), by itself and in the decoder; and how soon a camera of the
// other standard has one. What it shares with the decoder's other test programs is in decoder_tests.h.
//
//   kp_first_lock_tests              every case; exits 1 if any fails
//   kp_first_lock_tests NAME...      those cases alone (--list: their names), as ctest runs them: an entry a case
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <optional>
#include <vector>

#include "cases.h"
#include "decoder_tests.h"
#include "deinterlace.h"
#include "log.h"
#include "rings.h"
#include "vert_sync.h"

// How a transmitter's broad pulses begin, 0 the tip's level and 1 blanking's: at the tip, or sliding down to it over
// the first three (measured on a weak signal of one that does).
constexpr double kSharp[6] = {}, kSliding[6] = {1.0, 0.7, 0.45, 0.25, 0.15, 0.1};

// Lines into a VertSync by what their half lines are, each a flat stretch with an error of its own of sd depths.
struct HalfLines {
  const Tv &tv;
  const double *slide;
  double sd;
  Noise noise;
  int64_t first;  // the half line that a field's first broad pulse is (lines and all counted from 0)
  VertSync vert;
  SyncRing ring;
  int64_t line = 0;   // the next line
  int by_itself = 0;  // how often a line ended a vertical sync by its own half lines
  HalfLines(const Tv &tv, const double *slide, double sd, Noise noise, int64_t first)
      : tv(tv), slide(slide), sd(sd), noise(noise), first(first) {
    vert.set_std(tv.std);
  }
  double level(int64_t half) const {
    const int64_t in = ((half - first) % tv.per_field + tv.per_field) % tv.per_field;
    return in < tv.broad ? slide[6 - tv.broad + in] : in < tv.broad + 14 || in > tv.per_field - 6 ? 1.0 : 2.0;
  }
  void next() {
    constexpr double T = 1280;
    const double at = static_cast<double>(line + 8) * T;
    const auto [a, b] = noise.normal2(sd);
    for (const auto &[half, off] : {std::pair{0, a}, std::pair{1, b}}) {
      const uint64_t from = static_cast<uint64_t>(at + half * T / 2);
      std::fill_n(ring.piece(from), 640, static_cast<float>(level(2 * line + half) + off));
      ring.written(from, 640);
    }
    const SyncSamples s{ring, static_cast<uint64_t>(at + T)};
    by_itself += vert.line(s, at, T, kFs, +1, {0, 1}, line).has_value();
    line++;
  }
  void next(int64_t lines) {
    for (int64_t i = 0; i < lines; i++) next();
  }
  // The last field start there was, and what VertSync has for it.
  FieldStart truth(int64_t off = 0) const {
    const int64_t now = 2 * line - 1, h = now - ((now - first - off) % tv.per_field + tv.per_field) % tv.per_field;
    return {static_cast<int>(h % 2), h / 2};
  }
  std::optional<FieldStart> best(std::optional<FieldStart> in_hand = std::nullopt) const {
    return vert.best(in_hand, line - 1);
  }
};

// With an error half as large as the sync is deep on each half line, the vertical sync's own eight half lines are all
// right one time in three, and with a transmitter that slides into its broad pulses hardly ever. By the fields before it is
// found: after one field where it is for three in four, after four fields nearly always. A field in hand that is
// right is left, one half a line off is put right; lines that went by unmeasured change nothing; and a signal without a
// vertical sync has none.
static void the_vertical_sync_by_the_fields_before() {
  constexpr int kRuns = 40;
  for (const Tv *tv : kBothTv) {
    for (const bool sharp : {true, false}) {
      int one = 0, four = 0, left = 0, moved = 0, over = 0, itself = 0;
      for (int r = 0; r < kRuns; r++) {
        HalfLines h{*tv, sharp ? kSharp : kSliding, sharp ? 0.5 : 0.25, Noise{0x9e3779b97f4a7c15ull + static_cast<uint64_t>(r) * 77}, 13 * r + 5};
        const int64_t field = tv->per_field / 2 + 1;
        h.next(field - 1);
        CHECK(!h.best());  // (not a whole field yet)
        h.next();
        one += h.best() == std::optional(h.truth());
        h.next(3 * field);
        four += h.best() == std::optional(h.truth());
        itself += h.by_itself;
        left += !h.best(h.truth());
        moved += h.best(h.truth(r % 2 ? 1 : -1)) == std::optional(h.truth());
        h.vert.cut();
        h.line += 100;
        h.next(8);
        over += h.best() == std::optional(h.truth());
        h.vert.reset();
        h.next(field - 1);
        CHECK(!h.best());
      }
      const bool ok = one >= 28 && four >= 36 && left >= 38 && moved >= 32 && over >= 36 && itself <= (sharp ? 60 : 20);
      CHECK(ok);
      if (shown(ok))
        std::fprintf(stderr, "  %s, broad pulses %s, %d runs: right after one field %d, after four %d (by its own half lines "
                     "%d of %d), a right one left %d, one off put right %d, right after 100 lines unmeasured %d\n",
                     tv->std.name, sharp ? "sharp" : "sliding", kRuns, one, four, itself, 4 * kRuns, left,
                     moved, over);
    }
  }
  constexpr double kNone[6] = {2, 2, 2, 2, 2, 2};
  int found = 0;
  for (int r = 0; r < kRuns; r++) {
    HalfLines h{kNtscTv, kNone, 0.5, Noise{0x2545f4914f6cdd1dull + static_cast<uint64_t>(r) * 77}, 0};
    for (int f = 0; f < 6; f++) h.next(263), found += h.best().has_value();
  }
  CHECK(found <= 5);
  if (shown(found <= 5)) std::fprintf(stderr, "  no vertical sync: found %d times in %d fields\n", found, 6 * kRuns);
}

// The signal as a transmitter sends it that slides into its broad pulses.
static Signal sliding_in(Signal s, const Tv &tv) {
  const double half = tv.line_us * kUs / 2;
  for (int64_t f = 0; static_cast<double>(f * tv.per_field) * half < static_cast<double>(s.d.size()); f++)
    for (int k = 0; k < tv.broad; k++) {
      const double at = static_cast<double>(f * tv.per_field + tv.eq + k) * half;
      s.put(at, at + half - 4.7 * kUs, static_cast<float>(kTip + kSliding[6 - tv.broad + k] * (kBlank - kTip)));
    }
  return s;
}

// A weak signal from its first sample on, of a transmitter that slides into its broad pulses: the picture is there
// within a field of the lock, in its place after three more at the latest, and stays there. In strips too, whose first
// field begins in its middle.
static void a_weak_signals_first_pictures() {
  for (const Tv *tv : kBothTv) {
    const Signal s = moving_stripes(0.6, *tv);
    const std::vector<Picture> whole = frames_of(s, PictureOpts{});
    const Signal weak = faded(sliding_in(s, *tv), 0, 0.6, 0.5f, 5.f);
    for (const bool strips : {false, true}) {
      const Watched w = watched(weak, PictureOpts{.strips = strips}, nullptr, DecoderOpts{}, 18);
      const size_t placed = in_place(whole, w.pics);
      const double first = w.pics.empty() ? 1 : w.pics[0].times.t_last - kT0;
      const bool ok = w.st.acquisitions == 1 && w.st.losses == 0 && first < kLockS + 1 / tv->std.field_hz() &&
                      w.pics.size() + 2 >= whole.size() && placed + 3 >= w.pics.size();
      CHECK(ok);
      if (shown(ok))
        std::fprintf(stderr, "  %s, strips %d: the first picture done after %.0f ms, %zu pictures (the clean signal %zu), "
                     "%zu in place\n", tv->std.name, strips, 1e3 * first, w.pics.size(), whole.size(), placed);
    }
  }
}

// ... and on its carrier, from four places in its first two fields on. Acquisition may take a peak of the noise for blanking
// there, and by such levels no vertical sync looks like one: they are put right by the lines before any field is known.
static void first_pictures_with_the_levels_wrong() {
  const auto grey = [](double seconds, const Tv &tv) { return video(seconds, on_the_grid, nullptr, tv); };
  const std::pair<Signal (*)(double, const Tv &), double> weak[] = {{grey, 3}, {moving_stripes, 4}};  // (dB)
  for (const Tv *tv : kBothTv) {
    for (const auto &[picture, cnr] : weak) {
      const Signal s = picture(0.35, *tv);
      const std::vector<Picture> whole = frames_of(s, PictureOpts{});
      const std::vector<cf> x = on_a_carrier(sliding_in(s, *tv), cnr, 1.9);
      double latest = 0;
      size_t out = 0;
      for (int start = 0; start < 4; start++) {
        const auto from = static_cast<std::ptrdiff_t>(start * 0.4 / tv->std.field_hz() * kFs);
        Watched w = watch({x.begin() + from, x.end()}, 1.9);
        latest = std::max(latest, w.pics.empty() ? 1 : w.pics[0].times.t_last - kT0);
        for (Picture &p : w.pics) p.times.t_first += static_cast<double>(from) / kFs;
        out = std::max(out, w.pics.size() - in_place(whole, w.pics));
      }
      const bool ok = latest < kLockS + 1 / tv->std.field_hz() && out <= 3;
      CHECK(ok);
      if (shown(ok))
        std::fprintf(stderr, "  %s, %.0f dB: the first picture done after %.0f ms at the latest, %zu out of place at most\n",
                     tv->std.name, cnr, 1e3 * latest, out);
    }
  }
}

// A field that is moved before it had a line of picture is no picture of its own, and takes none from the field before:
// not as whole fields, nor of the two that make a woven frame.
static void a_field_moved_is_no_picture() {
  for (const bool fields : {true, false}) {
    int out = 0;
    FieldFrames f(720, fields, [&](const Frame &) { out++; }, nullptr);
    f.set_std(kNtsc);
    const auto field = [&](int kind) {
      f.begin(kind, PictureOpts{});
      for (int k = 0; k < kNtsc.window.lines; k++) {
        std::fill_n(f.row(k, false), 720, 0xff808080u);
        f.drawn(k, 0, PictureOpts{});
      }
    };
    field(0);
    f.begin(1, PictureOpts{});
    f.discard();  // (the same field, begun a line later)
    field(1);
    f.begin(0, PictureOpts{});
    CHECK(out == (fields ? 2 : 1));
  }
}

// ---------------------------------------------------------------------------------------- the other standard
// A camera of the other standard on the same channel: its picture is there within 0.2 s, in its own size and its own
// colours, clean or noisy; within 0.85 s with noise between the two, which the decoder looks at every half a second
// (Misread). (By the lock alone, which is lost only once nothing has shown the grid to be right for as long as it had
// lasted, an NTSC camera had its picture after 3 to 5 seconds, or here with noise between the two after one, and a PAL
// one was drawn as NTSC for good: its lines were followed.) With banks lost as well: lost_samples_tests.cpp.
static void a_camera_of_the_other_standard() {
  for (const auto &[a, b] : {std::pair{&kNtscTv, &kPalTv}, std::pair{&kPalTv, &kNtscTv}})
    for (const bool gap : {false, true})
      for (const float sd : {0.f, 0.6f}) {
        auto [s, at] = two_cameras(*a, gap ? 0.5 : 0, *b);
        if (sd > 0) s = faded(std::move(s), 0, 9, 1, sd);
        const Watched w = watched(s, kComb);
        const double late = from_when(w.pics, b->std) - at;
        const double off = w.pics.empty() || late > 1 ? 1e9 : bars_off(w.pics.back(), *b);
        const bool ok = late < (gap ? 0.85 : 0.2) && off < 25;
        CHECK(ok);
        if (shown(ok))
          std::fprintf(stderr, "  %s, then %s%s, noise %.1f: its first picture after %.0f ms, the last one's bars "
                       "off by %.0f\n",
                       a->std.name, gap ? "0.5 s of noise and " : "", b->std.name, sd, 1e3 * std::min(late, 99.), off);
      }
  // ... but not where the standard is given (DecoderOpts::std_force): it stays that one's
  const Signal s = then(bar_video(kNtscTv, 0.4), bar_video(kPalTv, 0.4));
  const std::vector<Picture> forced = watched(s, kComb, nullptr, DecoderOpts{.std_force = 1}).pics;
  CHECK(!forced.empty() && from_when(forced, kNtsc) < 0.1);
}

// Every case, in the order they are run in (cases.h; ctest has an entry for each: native/CMakeLists.txt).
static const TestCase kCases[] = {
    KP_CASE(the_vertical_sync_by_the_fields_before),
    KP_CASE(a_weak_signals_first_pictures),
    KP_CASE(first_pictures_with_the_levels_wrong),
    KP_CASE(a_field_moved_is_no_picture),
    KP_CASE(a_camera_of_the_other_standard),
};

int main(int argc, char **argv) {
  if (std::getenv("KP_TEST_DEBUG")) set_log_debug(true);
  run_cases(kCases, argc, argv);
  std::printf("%d checks, %d failed\n", g_checks, g_failed);
  return g_failed ? 1 : 0;
}
