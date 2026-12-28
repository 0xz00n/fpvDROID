// kp_decoder_tests: the decoder's sync tracking on a signal made here (ctest: "decoder"): the lock, strips, the
// picture window, levels that jump or slide, the vertical flywheel and the comb filter's picture. A weak signal has a
// program of its own (weak_signal_tests.cpp), and so have how evenly the lines lie, torn lines, samples lost on the
// way, smooth lines, the picture's black and white points, the levels a noisy signal is drawn against, the depth the
// sync levels learn and the noise filter (line_clock_tests.cpp, torn_lines_tests.cpp, lost_samples_tests.cpp,
// smooth_lines_tests.cpp, picture_levels_tests.cpp, drawn_levels_tests.cpp, sync_levels_tests.cpp,
// noise_filter_tests.cpp); what they share is in decoder_tests.h.
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <functional>
#include <map>
#include <optional>
#include <string_view>
#include <utility>
#include <vector>

#include "biquad.h"
#include "decoder_tests.h"
#include "field_rhythm.h"
#include "log.h"
#include "picture_filters.h"
#include "rings.h"
#include "sync_levels.h"
#include "video.h"

// ---------------------------------------------------------------------------------------- the checks

static void locks_on_a_clean_signal() {
  const DecoderStats &st = clean();
  CHECK(!st.acquiring && st.acquisitions == 1 && st.losses == 0);
  CHECK(st.rephases == 0);
  CHECK(st.lock_recent > 0.95f);
  CHECK(std::fabs(st.line_us - 63.5556) < 0.01);
  CHECK(std::fabs(st.tip - kTip) < 0.1f && std::fabs(st.blank - kBlank) < 0.1f);
}

// A dip that runs into the hsync from the front (the black edge of an OSD character at the end of a line, a
// click): the pulse begins 0.85 us early and is that much longer. The grid stays where it is: no line is lost,
// and nothing re-phases.
static void a_dip_ahead_of_the_hsync() {
  const DecoderStats st = decode(video(0.4, on_the_grid, [](Signal &s, int64_t line, double start) {
    if (line % 97 == 40) s.put(start - 0.85 * kUs, start, kTip - 1.f);
  }));
  CHECK(st.rephases == 0);
  CHECK(st.acquisitions == 1 && st.losses == 0);
  CHECK(st.lines_locked == clean().lines_locked);
}

// One that splits the hsync: 1.3 us of it, a gap, and the rest, which alone is long enough to be an hsync and
// begins 1.6 us late.
static void a_gap_in_the_hsync() {
  const DecoderStats st = decode(video(0.4, on_the_grid, [](Signal &s, int64_t line, double start) {
    if (line % 97 == 40) s.put(start + 1.3 * kUs, start + 1.6 * kUs, kBlank + 1.f);
  }));
  CHECK(st.rephases == 0);
  CHECK(st.lines_locked == clean().lines_locked);
}

// The transmitter's line timing steps: every line from one on comes later. Inside the window (5.1 us either
// side of where the hsync is due) the line PLL follows without losing a line; past it the grid re-phases, once.
static void a_step_in_the_line_timing() {
  for (const double us : {0.5, 1.5, 4.0, -0.5, -4.0}) {
    const DecoderStats st = decode(video(0.4, [us](int64_t line) { return line >= 3000 ? us * kUs : 0.0; }, nullptr));
    CHECK(st.rephases == 0);
    CHECK(st.lines_locked == clean().lines_locked);
    if (st.rephases || st.lines_locked != clean().lines_locked)
      std::fprintf(stderr, "  step %+.1f us: %llu re-phases, %llu lines locked (clean: %llu)\n", us,
                   (unsigned long long)st.rephases, (unsigned long long)st.lines_locked,
                   (unsigned long long)clean().lines_locked);
  }
  const DecoderStats st = decode(video(0.4, [](int64_t line) { return line >= 3000 ? 12.0 * kUs : 0.0; }, nullptr));
  CHECK(st.rephases == 1);
  CHECK(st.acquisitions == 1 && st.losses == 0);
}

// ---------------------------------------------------------------------------------------- strips

// With strips on, the pictures are the same as without them, lines and times, and every field goes out in strips
// that add up to it: whatever smooth lines and the comb filter (which draws each line a line late, a PAL line two
// lines late) do.
static void strips_add_up_to_the_frames() {
  for (const auto &[tv, seconds] : {std::pair{&kNtscTv, 0.3}, std::pair{&kPalTv, 0.31}}) {
    const Signal s = moving_stripes(seconds, *tv);
    // a field's lines, kStripRows to a strip (a strip may wait a line for smooth lines): 8 for NTSC's 242, 9 for
    // PAL's 288
    const int strips = (tv->std.window.lines + kStripRows - 1) / kStripRows;
    for (int combo = 0; combo < 4; combo++) {
      PictureOpts p;
      p.smooth_lines = combo & 1;
      p.comb = combo & 2;
      const std::vector<Picture> plain = frames_of(s, p);
      p.strips = true;
      int per_frame = 0;
      const std::vector<Picture> in_strips = frames_of(s, p, &per_frame);
      CHECK(plain.size() >= tv->fields(seconds - kLockS) && plain.size() == in_strips.size());
      bool same = plain.size() == in_strips.size(), same_times = same;
      for (size_t i = 0; same && i < plain.size(); i++) {
        same = plain[i].px == in_strips[i].px;
        const LineTimes &a = plain[i].times, &b = in_strips[i].times;
        same_times &= a.t_first == b.t_first && a.t_last == b.t_last;
      }
      CHECK(same);
      CHECK(same_times);
      const bool count_ok = per_frame >= strips - 1 && per_frame <= strips + 1;
      CHECK(count_ok);
      if (shown(same && count_ok))
        std::fprintf(stderr, "  %s, smooth %d comb %d: %zu / %zu frames, %d strips a frame\n", tv->std.name,
                     p.smooth_lines, p.comb, plain.size(), in_strips.size(), per_frame);
    }
  }
}

// A keeper (the DVR) takes every finished picture's storage, after the sink has had the frame, and gives a spare for
// the next. The preview the sink builds from the strips, with their lower lines from the picture kept (Frame::rest),
// is after every strip the picture as it stands, and each finished one the plain decoder's.
static void kept_pictures_leave_the_strips_whole() {
  for (const auto *tv : {&kNtscTv, &kPalTv}) {
    const Signal signal = moving_stripes(0.3, *tv);
    PictureOpts p;
    p.strips = p.smooth_lines = true;
    const auto expected = frames_of(signal, p);
    size_t count = 0;
    bool correct = true;
    std::vector<uint8_t> preview, snapshot;
    PictureBuffer spare;
    const uint8_t *finished = nullptr;  // the picture the sink was last given whole
    FrontEnd fe(kFs, 0, [&](const Frame &f) {
      const size_t bytes = size_t(f.width) * f.height * 4;
      snapshot.resize(bytes);
      if (preview.empty()) preview.resize(bytes), f.copy_rows(preview.data(), f.y1, f.height);  // (black, to begin with)
      f.copy_rows(preview.data(), f.y0, f.y1);
      f.copy_rows(snapshot.data(), 0, f.height);
      correct &= preview == snapshot;
      if (!f.finished()) return;
      correct &= count < expected.size() && preview == expected[count].px;
      ++count;
      finished = f.data;
    }, {}, p, [&](const Frame &f, PictureBuffer &picture) {
      correct &= f.finished() && f.data == finished && picture->data() == finished;
      if (!spare) spare = std::make_shared<std::vector<uint8_t>>(picture->size(), 0xa5);
      picture.swap(spare);
    });
    feed(fe, signal, [](size_t) {});
    CHECK(count == expected.size() && count > 1 && correct);
  }
}

// A frame's times: its first line was taken about a field (262.5 lines) before its last, and after the frame
// before's last. A decoder that is not told when its samples were taken says nothing.
static void frames_say_when_their_lines_were_taken() {
  const Signal s = moving_stripes(0.3);
  const std::vector<Picture> f = frames_of(s, PictureOpts{});
  CHECK(f.size() >= 8);
  for (size_t i = 2; i < f.size(); i++) {
    const double lines = (f[i].times.t_last - f[i].times.t_first) * kFs / kT;
    CHECK(lines > 235 && lines < 245);  // first row to last row: 241 lines apart
    if (i > 2) CHECK(f[i].times.t_first > f[i - 1].times.t_last);
  }
  int frames = 0, timed = 0;
  FrontEnd fe(kFs, 0, [&](const Frame &fr) {
    frames++;
    timed += fr.times.t_first != 0 || fr.times.t_last != 0;
  });
  fe.decode({.d = s.d});
  CHECK(frames >= 8 && timed == 0);
}

// ---------------------------------------------------------------------------------------- the picture window

// A camera sends more than the standard's active picture: a lit NTSC one's ran 8.85-62.3 us after the hsync, a PAL OSD
// 9.65-62.85 us, and all of that is in the frame, with blanking either side. Down, a camera's lines lie a line higher or
// lower in the one field than in the other (video_std.h): the lines that both have are in the frame, and black over and
// under them, the same in every picture.
static void the_window_keeps_the_lines_both_fields_have() {
  constexpr float kWhite = 4.f;  // 0.8 of black to white
  constexpr int kLit = 140, kDark = 40;
  struct Camera {
    const Tv &tv;
    double from, to;    // its picture on a line, us after the hsync ...
    int top[2], lines;  // ... the first line of it in each field, and how many there are
  };
  for (const Camera &c : {Camera{kNtscTv, 8.85, 62.3, {19, 20}, 240}, Camera{kNtscTv, 8.85, 62.3, {19, 18}, 240},
                          Camera{kPalTv, 9.65, 62.85, {23, 22}, 288}}) {
    const PictureWindow &w = c.tv.std.window;
    const Signal s = video(0.35, on_the_grid, [&](Signal &s, int64_t line, double start) {
      s.put(start + c.tv.pic0 * kUs, start + c.tv.pic1 * kUs, kBlank);
      // the line's number after the line of its field's first broad pulse
      const int64_t field = 2 * line / c.tv.per_field, broad = (field * c.tv.per_field + c.tv.eq) / 2;
      const int64_t n = line - broad - c.top[field % 2];
      if (n >= 0 && n < c.lines) s.put(start + c.from * kUs, start + c.to * kUs, kWhite);
    }, c.tv);
    for (const bool smooth : {false, true}) {
      const std::vector<Picture> f = frames_of(s, PictureOpts{.smooth_lines = smooth});
      const int height = w.frame_lines(), first = 2 * w.lit_from, last = 2 * w.lit_to;
      int wrong = 0;
      for (size_t i = 4; i < f.size(); i++)
        for (int y = 0; y < height; y++) {
          const auto px = [&](int x) { return f[i].px[(static_cast<size_t>(y) * 720 + x) * 4]; };  // (red)
          const bool lit = px(20) > kLit && px(360) > kLit && px(700) > kLit && px(0) < kDark && px(719) < kDark;
          const bool black = px(0) == 0 && px(20) == 0 && px(360) == 0 && px(700) == 0 && px(719) == 0;
          wrong += y >= first && y < last ? !lit : !black;
        }
      const bool ok = f.size() >= 12 && height == (&c.tv == &kPalTv ? 576 : 484) && wrong == 0;
      CHECK(ok);
      if (shown(ok))
        std::fprintf(stderr, "  %s, a picture from lines %d and %d on, smooth %d: %zu frames, %d of their lines wrong\n",
                     c.tv.std.name, c.top[0], c.top[1], smooth, f.size(), wrong);
    }
  }
}

// ---------------------------------------------------------------------------------------- level jumps

// by() for a light flashing at 7 Hz: the signal down by mhz while it is lit (the second half of each flash), and
// each move taking tau seconds (an RC coupling's exponential; 0: at once).
static std::function<double(double)> flashing(double mhz, double tau) {
  return [=](double t) {
    const double ph = t * 7 - std::floor(t * 7);  // 0..1 through a flash
    if (t * 7 < 0.5) return 0.0;                  // not lit before the first flash
    const bool lit = ph >= 0.5;
    const double since = (lit ? ph - 0.5 : ph) / 7, to = lit ? -mhz : 0, from = lit ? 0 : -mhz;
    return tau > 0 ? to + (from - to) * std::exp(-since / tau) : to;
  };
}

static constexpr int kJumpsASecond = 13;  // at 7 Hz, the first after half a flash

// The lock holds through them, whichever way the signal moves, by less or more than the sync depth, at once or
// over a few milliseconds: the line grid stays, no field is started that is none, and all but a few lines at each
// jump find their hsync. (A jump that lands on the lines of a vertical sync hides it: they have no hsync to read
// the new levels from, and are over before the lines after them have said. The flywheel begins that field.)
static void the_levels_jump_with_a_flashing_light() {
  const Signal plain = video(1.0, on_the_grid, nullptr);
  const DecoderStats steady = decode(plain);
  CHECK(steady.acquisitions == 1 && steady.losses == 0);
  for (const double depths : {0.6, 1.3, 2.0, -0.6, -1.3, -2.0})
    for (const double tau : {0.0, 0.5e-3, 2e-3, 5e-3}) {
      const DecoderStats st = decode(moved(plain, flashing(depths * (kBlank - kTip), tau)));
      const long long missed = static_cast<long long>(steady.lines_locked) - static_cast<long long>(st.lines_locked);
      const bool ok = st.acquisitions == 1 && st.losses == 0 && st.rephases == 0 && st.fields == steady.fields &&
                      missed <= kJumpsASecond * 8 &&
                      (tau > 0 || st.level_jumps == kJumpsASecond);  // (a slow move is partly followed without)
      CHECK(ok);
      if (shown(ok))
        std::fprintf(stderr, "  %+.1f depths over %.1f ms: %llu acquisitions, %llu losses, %llu re-phases, %llu fields "
                     "(steady: %llu), %lld lines without their hsync, %llu level jumps\n", depths, tau * 1e3,
                     (unsigned long long)st.acquisitions, (unsigned long long)st.losses,
                     (unsigned long long)st.rephases, (unsigned long long)st.fields,
                     (unsigned long long)steady.fields, missed, (unsigned long long)st.level_jumps);
    }
}

// And the picture keeps its brightness: its grey is drawn against the levels as they are after the jump, the lines
// that showed the jump against their own.
static void the_picture_keeps_its_grey_through_a_jump() {
  const Signal plain = video(1.0, on_the_grid, nullptr);
  const auto mid = [](const Picture &p, int row) { return p.px.data() + (static_cast<size_t>(row) * 720 + 360) * 4; };
  const std::vector<Picture> steady = frames_of(plain, PictureOpts{});
  CHECK(steady.size() >= 50);
  if (steady.size() < 50) return;
  const uint8_t grey[3] = {mid(steady[20], 240)[0], mid(steady[20], 240)[1], mid(steady[20], 240)[2]};
  const auto off_rows = [&](const std::vector<Picture> &f) {
    int off = 0;
    for (size_t i = 4; i < f.size(); i++)
      for (int row = 16; row < 464; row++)
        for (int c = 0; c < 3; c++)
          if (std::abs(mid(f[i], row)[c] - grey[c]) > 6) { off++; break; }
    return off;
  };
  CHECK(off_rows(steady) == 0);
  for (const double depths : {1.3, -1.3}) {
    const std::vector<Picture> f = frames_of(moved(plain, flashing(depths * (kBlank - kTip), 0)), PictureOpts{});
    const int off = off_rows(f);
    // the line the jump is in is off from there on; a field's line is two of the frame's, and smooth lines spread
    // it over one more either side
    const bool ok = f.size() == steady.size() && off <= kJumpsASecond * 4;
    CHECK(ok);
    if (shown(ok))
      std::fprintf(stderr, "  %+.1f depths: %zu frames (steady: %zu), %d rows off their grey\n", depths, f.size(),
                          steady.size(), off);
  }
}

// The same AC coupling under a bright sky over dark ground: the levels slide down through the upper part of every
// field and up again through the lower, by most of a sync depth (one camera: 0.85 depths, a hundredth of the
// depth a line). Followed line by line there is nothing to jump to: the lock holds, no jump is counted, and the
// picture keeps its grey all the way down. Without the following (follow_levels off) the kept levels are a
// quarter of the depth behind before anything is done about it, and rows are off their grey by the hundred.
static void the_levels_slide_down_every_field() {
  const Signal plain = video(1.0, on_the_grid, nullptr);
  const Watched base = watched(plain, PictureOpts{});
  const DecoderStats &steady = base.st;
  const std::vector<Picture> &still = base.pics;
  const auto mid = [](const Picture &p, int row) { return p.px.data() + (static_cast<size_t>(row) * 720 + 360) * 4; };
  CHECK(still.size() >= 50);
  if (still.size() < 50) return;
  const uint8_t grey[3] = {mid(still[20], 240)[0], mid(still[20], 240)[1], mid(still[20], 240)[2]};
  const auto off_rows = [&](const std::vector<Picture> &f) {
    int off = 0;
    for (size_t i = 4; i < f.size(); i++)
      for (int row = 16; row < 464; row++)
        for (int c = 0; c < 3; c++)
          if (std::abs(mid(f[i], row)[c] - grey[c]) > 8) { off++; break; }
    return off;
  };
  for (const double depths : {0.5, 0.85, 1.2}) {
    const Signal s = moved(plain, sliding(depths * (kBlank - kTip)));
    const Watched w = watched(s, PictureOpts{});
    const DecoderStats &st = w.st;
    const std::vector<Picture> &f = w.pics, bare = frames_of(s, PictureOpts{}, nullptr, kNoLevels);
    const int off = off_rows(f), off_bare = off_rows(bare);
    const long long missed = static_cast<long long>(steady.lines_locked) - static_cast<long long>(st.lines_locked);
    const bool ok = st.acquisitions == 1 && st.losses == 0 && st.rephases == 0 && st.fields == steady.fields &&
                    st.level_jumps <= 1 && missed <= 64 && f.size() == still.size() && off == 0 &&
                    (depths < 0.8 || off_bare > 2000 || bare.size() + 10 < still.size());
    CHECK(ok);
    if (shown(ok))
      std::fprintf(stderr, "  %.2f depths down and up a field: %llu losses, %llu re-phases, %llu fields (steady: %llu), "
                   "%lld lines without their hsync, %llu level jumps, %zu pictures (steady: %zu), %d rows off their "
                   "grey (without the following: %d, in %zu pictures)\n", depths, (unsigned long long)st.losses,
                   (unsigned long long)st.rephases, (unsigned long long)st.fields, (unsigned long long)steady.fields,
                   missed, (unsigned long long)st.level_jumps, f.size(), still.size(), off, off_bare, bare.size());
  }
}

// ---------------------------------------------------------------------------------------- the vertical flywheel

// The rhythm by itself (field_rhythm.h), on line numbers alone: where a field begins for the starts found, or for
// none found. NTSC: an odd field (kind 0) of 262 lines, then an even one (kind 1) of 263.
static void the_rhythm_on_line_numbers() {
  using Start = std::optional<FieldStart>;
  const int64_t lines = 262;
  const FieldStart none{-1, 0}, odd{0, 100}, even{1, 362}, next_odd{0, 625};
  {
    FieldRhythm r;
    CHECK(r.overdue(none, 5000) == std::nullopt);  // no rhythm before the first start
    // the standard's rhythm is taken as read from the first start found
    CHECK(r.found(none, odd, lines) == Start(odd));
    CHECK(r.overdue(odd, even.line + 1) == std::nullopt);  // a start may yet be found a line late
    CHECK(r.overdue(odd, even.line + 2) == Start(even));   // none two lines on: the field begins where it was due
    CHECK(r.found(odd, even, lines) == Start(even));
    // a start a line or two off, or on its line as the other kind, is put where it was due
    CHECK(r.found(even, FieldStart{0, 626}, lines) == Start(next_odd));
    CHECK(r.found(even, FieldStart{0, 627}, lines) == Start(next_odd));
    CHECK(r.found(even, FieldStart{1, 625}, lines) == Start(next_odd));
    CHECK(r.found(even, FieldStart{0, 624}, lines) == Start(next_odd));
    CHECK(r.found(even, next_odd, lines) == Start(next_odd));
    // far off: passed over. The third in a row is where the field begins, and the standard's rhythm is forgotten
    CHECK(r.found(even, FieldStart{0, 500}, lines) == std::nullopt);
    CHECK(r.found(even, FieldStart{0, 501}, lines) == std::nullopt);
    CHECK(r.found(even, FieldStart{0, 502}, lines) == Start(FieldStart{0, 502}));
    CHECK(r.overdue(FieldStart{0, 502}, 5000) == std::nullopt);
    // the source's own is learnt once it is seen twice running: here fields that are all alike, 262 lines each,
    // the first of them found three fields on
    CHECK(r.found(FieldStart{0, 502}, FieldStart{0, 1288}, lines) == Start(FieldStart{0, 1288}));
    CHECK(r.overdue(FieldStart{0, 1288}, 5000) == std::nullopt);
    CHECK(r.found(FieldStart{0, 1288}, FieldStart{0, 1550}, lines) == Start(FieldStart{0, 1550}));
    CHECK(r.overdue(FieldStart{0, 1550}, 1812 + 2) == Start(FieldStart{0, 1812}));
    // ... and the standard's again when it leads from one start found to the next
    r.forget();
    CHECK(r.found(FieldStart{0, 1550}, FieldStart{1, 1812}, lines) == Start(FieldStart{1, 1812}));
    CHECK(r.overdue(FieldStart{1, 1812}, 2075 + 2) == Start(FieldStart{0, 2075}));
  }
  {
    // a jump in the stream loses the count of lines: nothing is due, and the next start found is taken as it is
    FieldRhythm r;
    CHECK(r.found(none, odd, lines) == Start(odd));
    r.forget();
    CHECK(r.overdue(odd, 5000) == std::nullopt);
    CHECK(r.found(odd, FieldStart{1, 437}, lines) == Start(FieldStart{1, 437}));
    CHECK(r.overdue(FieldStart{1, 437}, 700 + 2) == Start(FieldStart{0, 700}));
  }
  {
    // ... and in a faint signal, whose next vertical sync may be many fields off, the fields go on as they were
    // until one shows: that one is taken as it is, and the rhythm runs on from it
    FieldRhythm r;
    CHECK(r.found(none, odd, lines) == Start(odd));
    r.doubt();
    CHECK(r.overdue(odd, even.line + 2) == Start(even));
    CHECK(r.seen(even, FieldStart{0, 600}, lines, FieldRhythm::Signal::held) == Start(FieldStart{0, 600}));
    CHECK(r.overdue(FieldStart{0, 600}, 862 + 2) == Start(FieldStart{1, 862}));
    CHECK(r.seen(FieldStart{0, 600}, FieldStart{1, 880}, lines, FieldRhythm::Signal::held) == std::nullopt);  // (no longer)
  }
  {
    // Vertical syncs seen off the rhythm (FieldRhythm::seen), 15 lines early here and ten fields apart: in a faint
    // signal, which shows few of them, the second is where the fields begin; in any other it takes three, and
    // each within eight fields of the one before.
    for (const FieldRhythm::Signal signal : {FieldRhythm::Signal::held, FieldRhythm::Signal::faint, FieldRhythm::Signal::steady}) {
      const bool faint = signal != FieldRhythm::Signal::steady;
      FieldRhythm r;
      CHECK(r.found(none, odd, lines) == Start(odd));
      CHECK(r.seen(even, FieldStart{0, 610}, lines, signal) == std::nullopt);
      const Start second = r.seen(FieldStart{1, 2987}, FieldStart{0, 3235}, lines, signal);
      CHECK(second == (faint ? Start(FieldStart{0, 3235}) : std::nullopt));
    }
  }
}

// A wrong rhythm learnt in a fade is dropped once the source shows the standard's. Every rhythm that can be learnt (a
// step within 3 lines of the standard's, to either kind of field), from every place in the fields it can be taken up at;
// then a good PAL signal, its field starts found both ways, as the decoder asks for them (close_line). Fields then begin
// where the source's do and nowhere else. (Before, 28 of these 9408 never came right: four fields drawn for three, or
// every other field some lines off its place. kepyur's test, which saw the first on a Quest.)
static void a_wrong_rhythm_is_unlearnt() {
  constexpr int64_t kField = 312, kFrame = 2 * kField + 1, kSettled = 20 * kFrame, kEnd = 24 * kFrame;
  int tried = 0, wrong = 0;
  for (int64_t len0 = kField - 3; len0 <= kField + 3; len0++)
    for (int64_t len1 = kField - 3; len1 <= kField + 3; len1++)
      for (int next = 0; next < 4; next++)
        for (int64_t phase = 1; phase < kFrame; phase += 13) {
          FieldRhythm r;
          FieldStart hand{-1, 0};
          const auto at = [&](int kind, int64_t line) {
            if (const auto f = r.found(hand, FieldStart{kind, line}, kField)) hand = *f;
          };
          // the standard's is given up for three starts far off it, and then each step is seen twice
          int64_t n = -20000;
          at(0, n);
          for (int i = 0; i < 3; i++) at(0, n += 100);
          const int64_t len[2] = {len0, len1};
          const int to[2] = {next & 1, next >> 1};
          for (int i = 0; i < 6; i++) at(to[hand.kind], hand.line + len[hand.kind]);
          hand.line = 0;  // (taken up at line 0; the source's fields begin at `phase`)
          const auto source = [&](int64_t line) -> std::optional<FieldStart> {
            const int64_t q = ((line - phase) % kFrame + kFrame) % kFrame;
            if (q != 0 && q != kField) return std::nullopt;
            return FieldStart{q == 0 ? 0 : 1, line};
          };
          bool ok = true;
          for (int64_t line = 1; line < kEnd; line++) {
            const auto begin = [&](const std::optional<FieldStart> &f) {
              if (!f) return;
              hand = *f;
              if (line >= kSettled) ok &= source(f->line) == f;
            };
            if (const auto s = source(line - 3)) begin(r.seen(hand, *s, kField, FieldRhythm::Signal::steady));
            const auto run = source(line - 1);  // (a run is looked at with the line after it: pending_start)
            if (run) begin(r.found(hand, *run, kField));
            if (!source(line)) begin(r.overdue(hand, line));
          }
          tried++, wrong += !ok;
        }
  CHECK(wrong == 0);
  if (shown(wrong == 0)) std::fprintf(stderr, "  %d of %d wrong rhythms stay\n", wrong, tried);
}

// The signal with the vertical sync of some fields damaged: of its 6 half lines of broad pulses, the first
// gone(field) are blanked. 6: the field has no vertical sync; 2 or 3: it shows a line late; 1: it shows as the
// other kind of field's.
static Signal without_vertical_sync(Signal s, const std::function<int(int64_t)> &gone,
                                    int per_field = kHalfLinesPerField) {
  const int64_t fields = static_cast<int64_t>(static_cast<double>(s.d.size()) / (kT / 2)) / per_field + 1;
  for (int64_t f = 0; f < fields; f++) {
    const double t = static_cast<double>(f * per_field + 6) * (kT / 2);
    s.put(t, t + gone(f) * (kT / 2), kBlank);
  }
  return s;
}

// Two fields of three without their vertical sync: every picture comes out, and the same as with it. Interlaced
// fields, the rhythm taken as read; and fields that are all alike, a rhythm the source has to show first (its first
// few fields are begun where the standard's would be, then its own is learnt: after that its pictures are the ones
// a decoder without the flywheel draws). Without the flywheel the fields with no vertical sync are not drawn.
static void fields_coast_through_a_missing_vertical_sync() {
  for (const int per_field : {525, 524}) {
    const Signal s = moving_stripes(1.0, kNtscTv.fields_of(per_field));
    const int from = per_field == 525 ? 8 : 20;  // once the rhythm is had
    const auto two_of_three = [](int64_t f0) { return [f0](int64_t f) { return f >= f0 && f % 3 != 0 ? 6 : 0; }; };
    const Signal hit = without_vertical_sync(s, two_of_three(from), per_field);
    const std::vector<Picture> whole = frames_of(s, PictureOpts{});
    const Watched coasted = watched(hit, PictureOpts{});
    // ... and gone from the very start: the rhythm is had from the fields that are found, a few fields apart
    const DecoderStats sparse = decode(without_vertical_sync(s, two_of_three(0), per_field));
    const bool sparse_ok = sparse.frames + 30 >= whole.size() && sparse.losses == 0;
    CHECK(sparse_ok);
    if (shown(sparse_ok))
      std::fprintf(stderr, "  %d half lines a field, two vertical syncs in three gone from the start: %llu pictures of "
                   "%zu (%llu coasted)\n", per_field, (unsigned long long)sparse.frames, whole.size(),
                   (unsigned long long)sparse.fields_coasted);
    const DecoderStats &st = coasted.st;
    const DecoderStats bare = decode(hit, kNoFlywheel);
    const bool learnt = same_pictures(whole, frames_of(s, PictureOpts{}, nullptr, kNoFlywheel), 40);
    const bool ok = whole.size() >= 50 && same_pictures(whole, coasted.pics) && learnt && st.fields_coasted >= 20 &&
                    st.acquisitions == 1 && st.losses == 0 && bare.frames + 20 <= whole.size() &&
                    bare.fields_coasted == 0;
    CHECK(ok);
    if (shown(ok))
      std::fprintf(stderr, "  %d half lines a field: %zu pictures (the last 40 as without the flywheel: %d), %zu with "
                   "two vertical syncs in three gone (%llu coasted), %llu without the flywheel\n", per_field,
                   whole.size(), learnt, coasted.pics.size(), (unsigned long long)st.fields_coasted,
                   (unsigned long long)bare.frames);
  }
}

// The vertical sync damaged at its start, so that it is found a line late, or as the other kind of field's: the
// field begins where it is due all the same, as the kind it is, and the pictures are the same. Without the
// flywheel they are not: the field is drawn a line off, or into the other field's lines.
static void a_field_start_found_off_is_put_right() {
  const Signal s = moving_stripes(1.0);
  const std::vector<Picture> whole = frames_of(s, PictureOpts{});
  for (const int gone : {1, 2, 3}) {
    const Signal hit = without_vertical_sync(s, [gone](int64_t f) { return f >= 8 && f % 3 != 0 ? gone : 0; });
    const Watched w = watched(hit, PictureOpts{});
    const DecoderStats &st = w.st;
    const bool same = same_pictures(whole, w.pics);
    const bool bare = same_pictures(whole, frames_of(hit, PictureOpts{}, nullptr, kNoFlywheel));
    const bool ok = same && !bare && st.starts_put_right + st.fields_coasted >= 15 && st.losses == 0;
    CHECK(ok);
    if (shown(ok))
      std::fprintf(stderr, "  %d half lines of the vertical sync gone: pictures the same %d (without the flywheel %d), "
                   "%llu starts put right, %llu fields coasted\n", gone, same, bare,
                   (unsigned long long)st.starts_put_right, (unsigned long long)st.fields_coasted);
  }
}

// The source's fields move: 125 lines of it are cut out (a whole number of samples, so the line grid is unbroken).
// The field starts found are then all elsewhere than the rhythm says. Three of them in a row and they are
// believed: the pictures after that are the source's.
static void a_new_rhythm_is_believed() {
  const Signal s = moving_stripes(1.0);
  const size_t at = static_cast<size_t>(std::llround(40 * 125 * kT)), cut = static_cast<size_t>(std::llround(125 * kT));
  Signal moved_on;
  moved_on.d.assign(s.d.begin(), s.d.begin() + at);
  moved_on.d.insert(moved_on.d.end(), s.d.begin() + at + cut, s.d.end());
  const std::vector<Picture> whole = frames_of(s, PictureOpts{});
  const Watched w = watched(moved_on, PictureOpts{});
  const std::vector<Picture> &after = w.pics;
  const DecoderStats &st = w.st;
  const bool same = same_pictures(whole, after, 30, 3), ok = same && after.size() + 6 >= whole.size() && st.losses == 0;
  CHECK(ok);
  if (shown(ok))
    std::fprintf(stderr, "  125 lines cut out: %zu pictures (whole: %zu), the last 30 the same %d, %llu coasted\n",
                 after.size(), whole.size(), same, (unsigned long long)st.fields_coasted);
}

// The two together and each by itself, on the light flashing at 7 Hz: following the levels keeps the lock, and the
// flywheel begins the field whose vertical sync a jump landed on. The flywheel alone does not help there: with
// the lock gone at every flash there is no rhythm left to go by.
static void levels_and_flywheel_together_and_apart() {
  const Signal plain = video(1.0, on_the_grid, nullptr);
  const DecoderStats steady = decode(plain);
  for (const double depths : {1.3, -1.3, -2.0}) {
    const Signal s = moved(plain, flashing(depths * (kBlank - kTip), 0.5e-3));
    const DecoderStats both = decode(s), levels = decode(s, kNoFlywheel),
                       fly = decode(s, kNoLevels), neither = decode(s, kNeither);
    const bool ok = both.losses == 0 && both.fields == steady.fields && levels.losses == 0 &&
                    levels.fields + 1 >= steady.fields && fly.losses >= 5 && neither.losses >= 5 &&
                    fly.frames + 20 < both.frames;
    CHECK(ok);
    if (shown(ok))
      std::fprintf(stderr, "  %+.1f depths: fields / losses with both %llu / %llu, levels alone %llu / %llu, flywheel "
                   "alone %llu / %llu, neither %llu / %llu (steady: %llu)\n", depths,
                   (unsigned long long)both.fields, (unsigned long long)both.losses,
                   (unsigned long long)levels.fields, (unsigned long long)levels.losses,
                   (unsigned long long)fly.fields, (unsigned long long)fly.losses,
                   (unsigned long long)neither.fields, (unsigned long long)neither.losses,
                   (unsigned long long)steady.fields);
  }
}

// ---------------------------------------------------------------------------------------- the comb filter

// Stripes as fine as the subcarrier, the same on every line, are brightness: colour is the other way round on the
// next line (PAL: on the next but one). The notch chain cannot tell (it takes them out of the brightness and draws
// them as colour); the comb filter, with the lines above and below to go by (PAL: two above and two below), keeps
// them as the grey stripes they are. (The decoder finds which standard it is by itself.)
static void stripes_at_the_subcarrier_stay_brightness() {
  for (const Tv *tv : kBothTv) {
    const Signal s = colour_video(*tv, 0.2, [&](double us) {
      return Yuv{1.5 + (us > 20 && us < 50 ? 0.8 * std::sin(2 * M_PI * tv->sub_hz * 1e-6 * us) : 0.0), 0, 0};
    });
    const Watched comb = watched(s, kComb), notch = watched(s, PictureOpts{});
    CHECK(std::string_view(comb.st.std_name) == tv->std.name && comb.st.acquisitions == 1 && comb.st.losses == 0);
    CHECK(comb.st.std_field_hz == tv->std.field_hz());
    CHECK(comb.st.colour && notch.st.colour);
    CHECK(comb.pics.size() >= tv->fields(0.2 - kLockS) && comb.pics.size() == notch.pics.size());
    if (comb.pics.empty() || notch.pics.empty()) continue;
    const Stretch c = stretch(comb.pics.back(), 24, 46, tv->std), n = stretch(notch.pics.back(), 24, 46, tv->std);
    // (0.8 MHz each way is 41 of 255 levels: a ripple of 29 when all of it is drawn)
    const bool ok = c.ripple > 24 && c.tint < 3 && n.ripple < 6 && n.tint > 20;
    CHECK(ok);
    if (shown(ok))
      std::fprintf(stderr, "  %s, stripes at the subcarrier: with the comb filter ripple %.1f, from grey %.1f; with the "
                   "notch chain %.1f, %.1f\n", tv->std.name, c.ripple, c.tint, n.ripple, n.tint);
  }
}

// 0.4 s of the colour bars (bar_video, decoder_tests.h), and what a decoder makes of that with the comb filter and
// with the notch chain (made once for each standard)
struct Bars {
  Signal s;
  Watched comb, notch;
};
static const Bars &bars(const Tv &tv) {
  static std::map<const Tv *, Bars> made;
  auto at = made.find(&tv);
  if (at == made.end()) {
    Signal s = bar_video(tv, 0.4);
    Watched comb = watched(s, kComb), notch = watched(s, PictureOpts{});
    at = made.emplace(&tv, Bars{std::move(s), std::move(comb), std::move(notch)}).first;
  }
  return at->second;
}
// Flat colours come out at the colours that were sent, flat, with the comb filter and without: the comb is another
// way to the same picture, not another picture.
static void flat_colours_come_out_as_sent() {
  for (const Tv *tv : kBothTv)
    for (const bool on : {true, false}) {
      const Watched &w = on ? bars(*tv).comb : bars(*tv).notch;
      CHECK(w.st.colour && w.st.losses == 0);
      if (w.pics.empty()) continue;
      for (int bar = 0; bar < 5; bar++) {
        const BarDrawn d = bar_drawn(w.pics.back(), *tv, bar);
        const bool ok = d.off < 2 && d.m.ripple < 2;
        CHECK(ok);
        if (shown(ok))
          std::fprintf(stderr, "  %s bar %d, comb filter %s: drawn %.0f %.0f %.0f (ripple %.1f), sent %.0f %.0f %.0f: "
                       "off by %.1f\n", tv->std.name, bar, on ? "on" : "off", d.m.r, d.m.g, d.m.b, d.m.ripple, d.r, d.g,
                       d.b, d.off);
      }
    }
}

// Behind the front end's channel filter a weak signal's burst comes out smaller, and its colours with it. The filter
// is 6 sync depths wide round the middle of the signal's swing, and of PAL's subcarrier on the burst it cuts most of
// the side below blanking: at 8 MHz (a sync 1.31 MHz deep, as shallow as a PAL transmitter's comes) a third of the
// burst is left. That still counts as a burst (more than 0.08 of the sync depth; a whole one is a
// quarter), and the comb filter keeps the colour on as the notch chain does, at the colours sent. (The comb filter's
// way to the burst has the resampler onto the pixel grid in it, whose edge is not far above PAL's subcarrier: it
// keeps 0.92 of the burst, and of the picture's colour as much. What counts is the burst's size in the signal,
// which the separator gives back: LineSeparator::burst_of.)
static void a_third_of_the_burst_keeps_the_colour() {
  for (const Tv *tv : kBothTv) {
    const Signal s = bar_video(*tv, 0.3, 1.0 / 3);
    for (const bool on : {true, false}) {
      const Watched w = watched(s, on ? kComb : PictureOpts{});
      CHECK(w.st.acquisitions == 1 && w.st.losses == 0 && !w.pics.empty());
      if (w.pics.empty()) continue;
      const double off = bars_off(w.pics.back(), *tv);
      const bool ok = w.st.colour && off < 2;
      CHECK(ok);
      if (shown(ok))
        std::fprintf(stderr, "  %s, a third of the burst, comb filter %s: colour %s, the bars at most %.1f off the "
                     "colours sent\n", tv->std.name, on ? "on" : "off", w.st.colour ? "on" : "off", off);
    }
  }
}

// The comb filter switched on and off again while the decoder runs: the lock is kept, no picture is lost, the
// pictures up to the first change are the notch chain's to the byte, and from the second picture after a change
// they are what a decoder makes that had the switch that way all along. (Switched on, from the second after the frame
// that the comb over frames looks back on: frame_comb.h.)
static void the_comb_comes_and_goes_while_decoding() {
  constexpr double kField = 1 / 59.94, kSettled = 2 * kField, kLooksBack = 2 * kField;  // seconds
  constexpr double kOn = 0.14, kOff = 0.31;
  const Signal &s = bars(kNtscTv).s;
  std::vector<Picture> got;
  FrontEnd fe(kFs, 0, [&](const Frame &f) {
    const size_t bytes = static_cast<size_t>(f.width) * f.height * 4;
    if (f.finished()) got.push_back(Picture{std::vector<uint8_t>(f.data, f.data + bytes), f.times});
  }, DecoderOpts{}, PictureOpts{});
  feed(fe, s, [&](size_t at) {
    const double t = static_cast<double>(at) / kFs;
    fe.set_picture(t >= kOn && t < kOff ? kComb : PictureOpts{});
  });
  const DecoderStats st = fe.stats();
  const std::vector<Picture> &comb = bars(kNtscTv).comb.pics, &notch = bars(kNtscTv).notch.pics;
  CHECK(st.acquisitions == 1 && st.losses == 0 && st.colour);
  CHECK(got.size() >= 16 && got.size() == comb.size() && got.size() == notch.size());
  if (got.size() != comb.size() || got.size() != notch.size()) return;
  const auto furthest = [](const Picture &a, const Picture &b) {
    int d = 0;
    for (size_t k = 0; k < a.px.size(); k++) d = std::max(d, std::abs(a.px[k] - b.px[k]));
    return d;
  };
  int before = 0, on = 0, off = 0;  // pictures checked in each stretch
  bool ok = true;
  for (size_t i = 0; i < got.size(); i++) {
    const double t = got[i].times.t_last - kT0;  // when its last line was taken
    const int dc = furthest(got[i], comb[i]), dn = furthest(got[i], notch[i]);
    bool good = true;
    if (t < kOn) before++, good = dn == 0;
    else if (t >= kOn + kSettled + kLooksBack && t < kOff) on++, good = dc <= 3;
    else if (t >= kOff + kSettled) off++, good = dn <= 3;
    ok &= good;
    if (shown(good))
      std::fprintf(stderr, "  picture %zu (%.3f s): furthest from the comb filter's %d levels, from the notch chain's "
                   "%d\n", i, t, dc, dn);
  }
  CHECK(ok);
  CHECK(before >= 3 && on >= 4 && off >= 3);
}

// The filters run a piece of samples ahead of the pulse tracking, and a change to them falls on a sample inside a
// piece: the standard, found as the decoder locks on (PAL), and the comb filter, switched on or off at a line's
// start. It is taken back to that sample (Decoder::filters_change), so where the pieces fall makes no difference:
// blocks of 300 samples (a piece each) give the same pictures as blocks of 4096 (pieces of 512), with the comb
// filter switched every 15 ms. To the byte without fast-math; with it (the decoder's own flags) a filter's last bits
// change where a run of it ends, as they did when the filters followed the tracking: by a level at most.
static void the_pieces_do_not_show_in_the_picture() {
  constexpr size_t kSwitch = 307200;  // samples between switches: a block start in both
  DecoderOpts o;
  o.channel_filter = false;  // (it is steered block by block)
  for (const Tv *tv : kBothTv) {
    const Signal &s = bars(*tv).s;
    std::vector<std::vector<uint8_t>> got[2];
    DecoderStats st[2];
    for (int k = 0; k < 2; k++) {
      FrontEnd fe(kFs, 0, [&](const Frame &f) {
        if (f.finished()) got[k].emplace_back(f.data, f.data + static_cast<size_t>(f.width) * f.height * 4);
      }, o, PictureOpts{});
      feed(fe, s, [&](size_t at) { fe.set_picture(at / kSwitch % 2 ? kComb : PictureOpts{}); }, k ? 300 : 4096);
      st[k] = fe.stats();
    }
    CHECK(std::string_view(st[1].std_name) == tv->std.name && st[1].acquisitions == 1 && st[1].losses == 0);
    int furthest = 0;
    size_t differ = 0;
    for (size_t i = 0; i < std::min(got[0].size(), got[1].size()); i++)
      for (size_t q = 0; q < got[0][i].size(); q++) {
        const int d = std::abs(got[0][i][q] - got[1][i][q]);
        furthest = std::max(furthest, d);
        differ += d > 0;
      }
    const bool ok = got[0].size() >= 16 && got[0].size() == got[1].size() && furthest <= 1;
    CHECK(ok);
    if (shown(ok))
      std::fprintf(stderr, "  %s: %zu pictures in blocks of 4096, %zu in blocks of 300: %zu bytes differ, by %d at "
                   "most\n", tv->std.name, got[0].size(), got[1].size(), differ, furthest);
  }
}

// With the comb filter the sync path's low-pass goes four samples a step (FourAhead): the same filter in another
// order of arithmetic. Its outputs are the section's own, a sample at a time, to 5 millionths of a MHz at the
// decoder's 20 MS/s (22 at 40 MS/s, where the section's state is larger against what it gives; the levels it is
// read against are half a MHz and more apart), with a state the section's own steps go on from; and through
// PictureFilters the sync path is that low-pass and the middle one of three, the same to the last bit however the
// samples are cut into pieces where a four ends, and as near as that cut anywhere.
static void the_sync_path_four_samples_a_step() {
  // discriminator output as the sync path has it: a level, a pulse every so often, noise as large as both (MHz)
  std::vector<float> d(200000);
  unsigned seed = 12345;
  for (size_t i = 0; i < d.size(); i++) {
    seed = seed * 1664525u + 1013904223u;
    d[i] = (i % 1271 < 94 ? -3.3f : -1.2f) + 5.f * (static_cast<float>(seed >> 8) / 16777216.f - 0.5f);
  }
  constexpr float kNear = 2e-5f, kNearAnyRate = 1e-4f;
  for (const double fs : {10e6, 20e6, 40e6}) {
    Biquad one, four;
    one.design(1.0e6, fs);
    four = one;
    FourAhead ahead;
    ahead.design(one);
    std::vector<float> y1(d.size()), y4(d.size());
    for (size_t i = 0; i < d.size(); i++) y1[i] = one.run(d[i]);
    // (in pieces of every length from 1 to 511: the samples before a piece's first four and behind its last go
    // through the section's own steps)
    for (size_t at = 0, piece = 1; at < d.size(); at += piece, piece = piece % 511 + 1) {
      const size_t n = std::min(piece, d.size() - at);
      ahead.run(four, d.data() + at, n, y4.data() + at, at);
    }
    float worst = 0;
    for (size_t i = 0; i < d.size(); i++) worst = std::max(worst, std::fabs(y1[i] - y4[i]));
    const bool ok = worst < (fs == 20e6 ? kNear : kNearAnyRate);
    CHECK(ok);
    if (shown(ok))
      std::fprintf(stderr, "  %.0f MS/s: four samples a step, %.2g MHz from one at a time at most\n", fs / 1e6,
                   worst);
  }
  // through the filters, raw: in pieces of 512, of 300 (a four ends where each does) and of 301
  const auto sync_of = [&](size_t piece) {
    PictureFilters f(20e6, true);
    SampleRings R;
    std::vector<float> m(d.size());
    for (size_t at = 0; at < d.size(); at += piece) {
      const size_t n = std::min(piece, d.size() - at);
      f.run(R, d.data() + at, n, m.data() + at, true, true);
    }
    return m;
  };
  const std::vector<float> m512 = sync_of(512), m300 = sync_of(300), m301 = sync_of(301);
  CHECK(m512 == m300);
  Biquad lp;
  lp.design(1.0e6, 20e6);
  float a = 0, b = 0, worst = 0, worst301 = 0;  // the last two of the low-pass (a: the later)
  for (size_t i = 0; i < d.size(); i++) {
    const float y = lp.run(d[i]);
    const float mid = std::max(std::min(a, b), std::min(std::max(a, b), y));
    b = a, a = y;
    worst = std::max(worst, std::fabs(m512[i] - mid));
    worst301 = std::max(worst301, std::fabs(m301[i] - mid));
  }
  const bool ok = worst < kNear && worst301 < kNear;
  CHECK(ok);
  if (shown(ok))
    std::fprintf(stderr, "  the sync path with the comb filter: %.2g MHz from a sample at a time at most (pieces of "
                 "301: %.2g)\n", worst, worst301);
}

int main() {
  if (std::getenv("KP_TEST_DEBUG")) set_log_debug(true);
  locks_on_a_clean_signal();
  a_dip_ahead_of_the_hsync();
  a_gap_in_the_hsync();
  a_step_in_the_line_timing();
  strips_add_up_to_the_frames();
  kept_pictures_leave_the_strips_whole();
  frames_say_when_their_lines_were_taken();
  the_window_keeps_the_lines_both_fields_have();
  the_levels_jump_with_a_flashing_light();
  the_picture_keeps_its_grey_through_a_jump();
  the_levels_slide_down_every_field();
  the_rhythm_on_line_numbers();
  a_wrong_rhythm_is_unlearnt();
  fields_coast_through_a_missing_vertical_sync();
  a_field_start_found_off_is_put_right();
  a_new_rhythm_is_believed();
  levels_and_flywheel_together_and_apart();
  stripes_at_the_subcarrier_stay_brightness();
  flat_colours_come_out_as_sent();
  a_third_of_the_burst_keeps_the_colour();
  the_comb_comes_and_goes_while_decoding();
  the_pieces_do_not_show_in_the_picture();
  the_sync_path_four_samples_a_step();
  std::printf("%d checks, %d failed\n", g_checks, g_failed);
  return g_failed ? 1 : 0;
}
