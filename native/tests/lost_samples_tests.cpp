// kp_lost_samples_tests: samples lost on the way to the decoder, which it is told of (Demodulated::cut) (ctest:
// "lost_samples.*"). What the decoder shows of a signal made here with banks lost from it as a phone's USB lost
// them: its grid and its fields, a still and a moving picture's rows, the colours, holes while it acquires, and a camera
// of the other standard. Banks handed on short, with holes in them: the same, and how far the holes reach. And a stream
// started again.
// What it shares with the decoder's other test programs is in decoder_tests.h.
//
//   kp_lost_samples_tests              every case; exits 1 if any fails
//   kp_lost_samples_tests NAME...      those cases alone (--list: their names), as ctest runs them: an entry a case
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <utility>
#include <vector>

#include "bank_holes.h"
#include "cases.h"
#include "carrier_track.h"
#include "channel_filter.h"
#include "decoder_tests.h"
#include "log.h"
#include "video.h"

// The signal as the radio brings it with banks lost on the way, as a Galaxy S23+ lost them (an IQ capture of
// 2026-12-17: 7 % of its banks, in runs of one to four): a bank of 8192 samples at a time, and from bank `from` on
// (0.2 s: the fields' rhythm is known by then, which begins a field whose vertical sync is lost), of every 17 the
// 6th lost, of every 97 the 51st to the 54th. told: the decoder is told of each hole before the bank after it
// (Demodulated::cut), as the app's watch tells it; else the stream is joined over it, as it was before. Its finished
// pictures (checked to come out in order down the picture, strips or not) and its counts. (size: of a bank, samples)
constexpr size_t kBank = 8192, kLostFrom = 500;
static bool bank_lost(size_t bank, size_t from) {
  return bank >= from && (bank % 17 == 5 || (bank % 97 >= 50 && bank % 97 < 54));
}
static Watched banks_lost(const Signal &s, PictureOpts p, bool told, size_t from = kLostFrom,
                          bool (*is_lost)(size_t bank, size_t from) = bank_lost, size_t size = kBank) {
  Watched w;
  int next_y = 0;
  bool order_ok = true;
  FrontEnd fe(kFs, 0, [&](const Frame &f) {
    order_ok &= f.y0 == next_y && f.y1 > f.y0 && f.y1 <= f.height && (p.strips || f.finished());
    next_y = f.finished() ? 0 : f.y1;
    if (f.finished()) w.pics.push_back(Picture{std::vector<uint8_t>(f.data, f.data + size_t(f.width) * f.height * 4), f.times});
  }, DecoderOpts{}, p);
  Demodulated block;
  uint64_t lost = 0;
  for (size_t bank = 0; bank * size < s.d.size(); bank++) {
    if (is_lost(bank, from)) {
      lost += size;
      continue;
    }
    block.cut.lost = told ? std::exchange(lost, 0) : 0;
    block.d.assign(s.d.begin() + bank * size, s.d.begin() + std::min(s.d.size(), (bank + 1) * size));
    block.t_end = kT0 + static_cast<double>(bank * size + block.d.size() - 1) / kFs;
    fe.decode(block);
  }
  w.st = fe.stats();
  CHECK(order_ok);
  return w;
}

// How far a lost bank's pictures may lie from the clean signal's: the lines after a hole are where the grid ran on to
// at its period, and in the clean signal where the hsyncs it found put them, a few hundredths of a sample either way;
// these stripes go from black to white in four pixels, and that is up to 30 levels of a pixel. A line out of place, or
// one not drawn (black), is off by most of the range.
constexpr int kPllJitter = 40;

// Told of them, the decoder keeps its grid and its fields through the lost banks, whatever the picture switches:
// nothing re-phases, every field the clean signal has is there, and a still picture comes out as it does without
// them, but for the rows of the lines they cut into, which keep what the picture before had. Joined over them, the
// grid moves at nearly every hole.
static void lost_banks_keep_the_grid() {
  for (const Tv *tv : kBothStillTv)
    for (const PictureOpts p : {PictureOpts{}, PictureOpts{.comb = true}, PictureOpts{.strips = true},
                                PictureOpts{.comb = true, .smooth_lines = true, .hold_frames = 2}}) {
      const Signal s = still_stripes(1.0, *tv);
      const Watched clean_w = watched(s, p), lost = banks_lost(s, p, true), joined = banks_lost(s, p, false);
      // (with smooth lines a line made up may lie further off, by as much as its rows moved by that)
      const int within = p.smooth_lines ? 3 * kPllJitter : kPllJitter;
      const bool same = same_but_for_kept(clean_w.pics, lost.pics, 0, within, p.smooth_lines);
      const bool ok = lost.st.rephases == 0 && lost.st.acquisitions == 1 && lost.st.losses == 0 &&
                      lost.st.fields == clean_w.st.fields && lost.st.lines_lost > 0 && same && joined.st.rephases > 20;
      CHECK(ok);
      if (shown(ok))
        std::fprintf(stderr, "  %s, comb %d strips %d smooth %d hold %d: told: %llu re-phases, %llu fields (clean %llu), "
                     "%llu lines lost, pictures %s; joined: %llu re-phases\n",
                     tv->std.name, p.comb, p.strips, p.smooth_lines, p.hold_frames, (unsigned long long)lost.st.rephases,
                     (unsigned long long)lost.st.fields, (unsigned long long)clean_w.st.fields,
                     (unsigned long long)lost.st.lines_lost, same ? "the same" : "NOT the same",
                     (unsigned long long)joined.st.rephases);
    }
}

// A moving picture: each row of a picture is the clean signal's, or where the row's line was lost the picture before's
// at that place, to the byte: the last thing shown there, and nothing older.
static void lost_rows_keep_the_picture_before() {
  for (const Tv *tv : kBothStillTv) {
    const Signal s = moving_stripes(1.0, *tv);
    const std::vector<Picture> clean_p = frames_of(s, PictureOpts{});
    const Watched lost = banks_lost(s, PictureOpts{}, true);
    bool ok = lost.pics.size() == clean_p.size() && lost.st.rephases == 0;
    int held = 0, rows = 0, wrong = 0;
    for (size_t i = 6; ok && i < lost.pics.size(); i++) {
      const LinesShown l = lines_of(clean_p[i], lost.pics, i, kPllJitter, false);
      rows += l.clean + l.before + l.neither;
      held += l.before + l.neither;
      wrong += l.neither;
    }
    // (lines cut into: about a tenth after the losses begin)
    ok &= wrong == 0 && held > rows / 40 && held < rows / 5;
    CHECK(ok);
    if (shown(ok))
      std::fprintf(stderr, "  %s, moving: %zu pictures (clean %zu), %llu re-phases, %d of %d rows held from the "
                   "picture before, %d neither\n", tv->std.name, lost.pics.size(), clean_p.size(),
                   (unsigned long long)lost.st.rephases, held, rows, wrong);
  }
}

// Colour through lost banks: the colour bars, every row of the picture's middle (rows 100 to 380) at the colours sent,
// as they are without the holes (flat_colours_come_out_as_sent), with the comb filter and without. The colour's
// reference runs on over a hole as the grid does: the oscillator the bursts are measured against moves on by the
// samples lost (without it every hole was a step in the reference, and a dozen lines after it were drawn in the
// wrong hues: NTSC's bars 88 levels off. PAL's subcarrier makes nearly a whole number of cycles in a bank).
static void lost_banks_keep_the_colours() {
  for (const Tv *tv : kBothTv)
    for (const bool on : {true, false}) {
      const Watched w = banks_lost(bar_video(*tv, 1.0), on ? kComb : PictureOpts{}, true);
      double worst = 0;
      for (size_t i = w.pics.size() >= 6 ? w.pics.size() - 6 : 0; i < w.pics.size(); i++)
        for (int bar = 0; bar < 5; bar++)
          for (int y = 100; y < 380; y++) worst = std::max(worst, bar_drawn(w.pics[i], *tv, bar, y, y + 1).off);
      const bool ok = w.st.colour && w.st.rephases == 0 && w.st.losses == 0 && w.st.lines_lost > 0 && worst < 4;
      CHECK(ok);
      if (shown(ok))
        std::fprintf(stderr, "  %s, colour bars through lost banks, comb filter %s: colour %s, %llu lines lost, the "
                     "worst row %.1f off the colours sent\n", tv->std.name, on ? "on" : "off", w.st.colour ? "on" : "off",
                     (unsigned long long)w.st.lines_lost, worst);
    }
}

// A noisy signal's colour runs on over the lost rows (LineSeparator::lost_row, LineDrawer::lost_row): with every third
// bank lost, two rows running of a bar of colour are at most 1.4 times as far from each other as with none (rms). (With
// PAL's colour starting afresh behind each hole, 1.6 times.)
static void a_noisy_signals_colour_runs_on_over_lost_rows() {
  const auto third = [](size_t bank, size_t from) { return bank >= from && bank % 3 == 0; };
  for (const Tv *tv : kBothTv)
    for (const bool comb : {false, true}) {
      const PictureOpts pic{.comb = comb, .noise_filter = comb};
      const Signal s = faded(bar_video(*tv, 0.8), 0, 0.8, 0.5f, 1.5f);
      const auto apart = [&](const std::vector<Picture> &pics) {
        double sum = 0, n = 0;
        for (size_t i = 16; i < pics.size(); i++)
          for (int y = 100; y < 380; y += 2) {  // (rows of one field)
            const Stretch a = bar_drawn(pics[i], *tv, 2, y, y + 1).m, b = bar_drawn(pics[i], *tv, 2, y + 2, y + 3).m;
            sum += std::pow(a.r - a.g - b.r + b.g, 2), n++;
          }
        return n ? std::sqrt(sum / n) : 1e9;
      };
      const double whole = apart(frames_of(s, pic)), holes = apart(banks_lost(s, pic, true, kLostFrom, third).pics);
      const bool ok = holes < 1.5 * whole;
      CHECK(ok);
      if (shown(ok))
        std::fprintf(stderr, "  %s, a noisy bar of colour with every third bank lost, comb filter %s: %.1f levels from "
                     "row to row, %.1f with none\n", tv->std.name, comb ? "on" : "off", holes, whole);
    }
}

// Banks lost while the decoder is acquiring are joined over (there is no grid yet to keep): it acquires all the same,
// and keeps its grid through the holes after.
static void lost_banks_while_acquiring() {
  const Signal s = still_stripes(0.6, kStillNtscTv);
  const Watched lost = banks_lost(s, PictureOpts{}, true, 0);
  const bool ok = lost.st.acquisitions == 1 && lost.st.losses == 0 && lost.st.rephases <= 1 && lost.st.lines_lost > 0 &&
                  same_but_for_kept(frames_of(s, PictureOpts{}), lost.pics, 4, kPllJitter, false);
  CHECK(ok);
  if (shown(ok))
    std::fprintf(stderr, "  lost from the start: %llu acquisitions, %llu losses, %llu re-phases, %llu lines lost\n",
                 (unsigned long long)lost.st.acquisitions, (unsigned long long)lost.st.losses,
                 (unsigned long long)lost.st.rephases, (unsigned long long)lost.st.lines_lost);
}

// ... and as the standard it is, at its line period, however few lines there are from one hole to the next: with a bank in
// 10 lost it is 57 of them, with one in 3 it is 13. (The period taken from hsyncs 32 lines apart, whatever lay between them,
// PAL came up as NTSC, and stayed that way.)
static void many_lost_banks_while_acquiring() {
  const auto one_in = [](size_t bank, size_t every) { return bank % every == 1; };
  for (const Tv *tv : kBothTv) {
    const Signal s = still_stripes(0.4, *tv);
    for (const size_t every : {3, 5, 7, 10}) {
      const DecoderStats st = banks_lost(s, PictureOpts{}, true, every, one_in).st;
      const bool ok = st.acquisitions == 1 && st.losses == 0 && st.rephases <= 1 && st.std_name == tv->std.name;
      CHECK(ok);
      if (shown(ok))
        std::fprintf(stderr, "  %s, a bank in %zu lost from the start: %s, %llu acquisitions, %llu re-phases\n",
                     tv->std.name, every, st.std_name, (unsigned long long)st.acquisitions, (unsigned long long)st.rephases);
    }
  }
}

// ... and a camera of the other standard, after half a second of noise, as soon as with no bank lost, or nearly: the fresh
// look at the signal while the lock is poor (Misread, acquire.h) tells it by its line period too. A bank in ten lost here is
// one in every 32 lines, at 40 MS/s, where a bank is 4096 samples of the discriminator's output: each two hsyncs that far
// apart have a hole between them, and it puts them 0.4 us a line nearer to each other. (Read off every fourth sample, PAL
// was NTSC still, and had no picture in the 0.9 s it is there for.)
static void a_camera_of_the_other_standard_through_lost_banks() {
  const auto one_in_ten = [](size_t bank, size_t) { return bank % 10 == 5; };
  for (const auto &[a, b] : {std::pair{&kNtscTv, &kPalTv}, std::pair{&kPalTv, &kNtscTv}}) {
    const auto [s, at] = two_cameras(*a, 0.5, *b);
    const Watched w = banks_lost(s, kComb, true, 0, one_in_ten, 4096);
    const double late = from_when(w.pics, b->std) - at, off = late > 1 ? 1e9 : bars_off(w.pics.back(), *b);
    const bool ok = late < 0.4 && off < 25;
    CHECK(ok);
    if (shown(ok))
      std::fprintf(stderr, "  %s, then 0.5 s of noise and %s, a bank in ten lost: its first picture after %.0f ms, the "
                   "last one's bars off by %.0f\n", a->std.name, b->std.name, 1e3 * std::min(late, 99.), off);
  }
}

// The banks above handed on short instead (bank_holes.h: a quarter or two of each lost on the way), every
// pattern of one and two holes in turn, with what the discriminator makes of the noise the radio puts in them (here
// uniform over +-8 MHz). told: the decoder is told of them as the radio's decode thread tells it (Demodulated::holes; this signal is the discriminator's output, so a hole reaches no further than itself); else it takes them
// for samples.
static Watched banks_with_holes(const Signal &s, PictureOpts p, bool told, size_t from = kLostFrom) {
  Watched w;
  FrontEnd fe(kFs, 0, [&](const Frame &f) {
    if (f.finished()) w.pics.push_back(Picture{std::vector<uint8_t>(f.data, f.data + size_t(f.width) * f.height * 4), {}});
  }, DecoderOpts{}, p);
  Demodulated block;
  uint32_t seed = 1;
  for (size_t bank = 0, holed = 0; (bank + 1) * kBank <= s.d.size(); bank++) {
    block.d.assign(s.d.begin() + bank * kBank, s.d.begin() + (bank + 1) * kBank);
    block.holes.clear();
    if (bank_lost(bank, from))
      BankHoles::pattern(holed++).runs(kBank, [&](size_t a, size_t b, bool hole) {
        if (!hole) return;
        for (size_t i = a; i < b; i++) {
          seed = seed * 1664525u + 1013904223u;
          block.d[i] = static_cast<float>(seed >> 8) / static_cast<float>(1u << 23) * 8 - 8;
        }
        if (told) block.holes.push_back({a, b});
      });
    block.t_end = kT0 + static_cast<double>((bank + 1) * kBank - 1) / kFs;
    fe.decode(block);
  }
  w.st = fe.stats();
  return w;
}

// Told of a bank's holes, the decoder keeps its grid and its fields through them, and a still picture comes out as it
// does without them, as through banks lost whole (lost_banks_keep_the_grid): the lines they cut into keep what the
// picture before had. Taking what is in them for samples, it draws them (and the radio's noise had it put its levels
// wrong: kp_replay --holes --joined).
static void a_banks_holes_keep_the_grid() {
  for (const Tv *tv : kBothStillTv)
    for (const PictureOpts p : {PictureOpts{}, PictureOpts{.comb = true}}) {
      const Signal s = still_stripes(1.0, *tv);
      const Watched clean_w = watched(s, p), told = banks_with_holes(s, p, true), taken = banks_with_holes(s, p, false);
      const bool same = same_but_for_kept(clean_w.pics, told.pics, 0, kPllJitter, false);
      const bool ok = told.st.rephases == 0 && told.st.acquisitions == 1 && told.st.losses == 0 &&
                      told.st.fields == clean_w.st.fields && told.st.lines_lost > 0 && same &&
                      !same_but_for_kept(clean_w.pics, taken.pics, 0, kPllJitter, false);
      CHECK(ok);
      if (shown(ok))
        std::fprintf(stderr, "  %s, comb %d: told: %llu re-phases, %llu fields (clean %llu), %llu lines lost, pictures "
                     "%s; taken for samples: %llu re-phases, %llu level jumps\n", tv->std.name, p.comb,
                     (unsigned long long)told.st.rephases, (unsigned long long)told.st.fields,
                     (unsigned long long)clean_w.st.fields, (unsigned long long)told.st.lines_lost,
                     same ? "the same" : "NOT the same", (unsigned long long)taken.st.rephases,
                     (unsigned long long)taken.st.level_jumps);
    }
}

// Holes from the start: while it acquires, the decoder takes what is in them as it comes (FrontEnd::decode: joined
// over, the acquisition's stretch would not keep the line period), and acquires all the same; after that it is told
// of them, and keeps its grid through them.
static void a_banks_holes_while_acquiring() {
  const Signal s = still_stripes(0.6, kStillNtscTv);
  const Watched w = banks_with_holes(s, PictureOpts{}, true, 0);
  const bool ok = w.st.acquisitions == 1 && w.st.losses == 0 && w.st.rephases <= 1 && w.st.lines_lost > 0 &&
                  same_but_for_kept(frames_of(s, PictureOpts{}), w.pics, 4, kPllJitter, false);
  CHECK(ok);
  if (shown(ok))
    std::fprintf(stderr, "  holes from the start: %llu acquisitions, %llu losses, %llu re-phases, %llu lines lost\n",
                 (unsigned long long)w.st.acquisitions, (unsigned long long)w.st.losses,
                 (unsigned long long)w.st.rephases, (unsigned long long)w.st.lines_lost);
}

// How far a bank's holes reach into the discriminator's output (FrontEnd::reached), at 40 MS/s and 20 MS/s, without
// the channel filter, with it out (as it starts) and with it in. Two front ends given the same banks of an FM signal,
// but for the holes of one (their samples swapped two by two: the same sums, so the same DC taken out), make the same
// output outside the stretches reached() gives (to a rounding), and differ through each nearly to its ends: the
// halfband's taps at its ends are a ten-thousandth, which the rounding allowed takes in at 40 MS/s, and so are the
// channel filter's ends, which in or out delays the stream by half its length, and what follows the carrier behind
// it, by kTrackDelay more. (While that is at work a sample does tell on all that is told: kTrackReach.) Holes at
// a bank's start, at its end (reaching into the next bank's output), and two.
static void holes_reach_no_further_than_told() {
  constexpr size_t kBanks = 4, kHit = 2;  // the bank with the holes
  for (const double fs : {40e6, 20e6})
    for (const DecoderOpts o : {DecoderOpts{.channel_filter = false}, DecoderOpts{}, DecoderOpts{.channel_filter_in = true}})
      for (const uint8_t bits : {0x1, 0x8, 0x5}) {
        // a carrier 1 MHz off the centre, swinging +-3 MHz at 15.7 kHz, in noise, beside a DC
        std::vector<cf> x(kBanks * kBank);
        uint32_t seed = 3;
        const auto noise = [&] {
          seed = seed * 1664525u + 1013904223u;
          return static_cast<float>(seed >> 8) / static_cast<float>(1u << 23) * 60 - 60;
        };
        double ph = 0;
        for (size_t i = 0; i < x.size(); i++) {
          ph += 2 * M_PI * (1e6 + 3e6 * std::sin(2 * M_PI * 15.7e3 * static_cast<double>(i) / fs)) / fs;
          x[i] = cf(static_cast<float>(500 * std::cos(ph)) + 30 + noise(), static_cast<float>(500 * std::sin(ph)) - 20 + noise());
        }
        std::vector<cf> y = x;
        FrontEnd fx(fs, 0, [](const Frame &) {}, o), fy(fs, 0, [](const Frame &) {}, o);
        std::vector<Demodulated::Stretch> told;
        BankHoles{bits}.runs(kBank, [&](size_t from, size_t to, bool hole) {
          if (!hole) return;
          for (size_t i = kHit * kBank + from; i < kHit * kBank + to; i += 2) std::swap(y[i], y[i + 1]);
          told.push_back(fx.reached(from, to));
        });
        std::vector<float> dx, dy;
        Demodulated block;
        for (size_t k = 0; k < kBanks; k++) {
          fx.demod(x.data() + k * kBank, kBank, block);
          dx.insert(dx.end(), block.d.begin(), block.d.end());
          fy.demod(y.data() + k * kBank, kBank, block);
          dy.insert(dy.end(), block.d.begin(), block.d.end());
        }
        const size_t at = kHit * (dx.size() / kBanks);  // the output of the bank with the holes
        const size_t ends =
            (fs >= 40e6 ? 2 : 0) + (o.channel_filter ? ChannelFilter::kHistory / 2 + 1 + kTrackDelay : 0);
        bool ok = dx.size() == dy.size();
        for (const Demodulated::Stretch s : told) {
          size_t first = SIZE_MAX, last = 0;
          for (size_t j = 0; j < dx.size(); j++) {
            if (std::fabs(dx[j] - dy[j]) <= 1e-3f) continue;
            const bool in = j >= at + s.from && j < at + s.to;
            ok &= in || std::any_of(told.begin(), told.end(), [&](Demodulated::Stretch t) {
              return j >= at + t.from && j < at + t.to;
            });
            if (in) first = std::min(first, j), last = j;
          }
          ok &= first <= at + s.from + ends && last + 1 + ends >= at + s.to;
          if (shown(ok))
            std::fprintf(stderr, "  %.0f MS/s, channel filter %s, holes 0x%x: told %zu to %zu of the bank's output, "
                         "differs from %zd to %zd\n", fs / 1e6, !o.channel_filter ? "none" : o.channel_filter_in ? "in" : "out",
                         bits, s.from, s.to, static_cast<ptrdiff_t>(first - at), static_cast<ptrdiff_t>(last + 1 - at));
        }
        CHECK(ok);
      }
}

// The stream is started again (Demodulated::cut's gap), so many lines further on in a still picture: on the old grid's
// lines, where nothing re-phases, and off them. From the third picture after it on, the first the app shows, all is in its
// place. (Not told, the fields went on where the old stream had them until the vertical syncs had said otherwise three
// times running: on the grid, that picture and mostly the next were out of place.)
static void a_restarted_stream_begins_its_fields_anew() {
  for (const Tv *tv : kBothStillTv) {
    const Signal s = still_stripes(0.6, *tv);
    const Watched whole = watched(s, PictureOpts{});
    for (const double lines : {55.0, 130.0, 205.0, 130.4}) {
      const size_t cut = 1000 * kBank, on = cut + static_cast<size_t>(lines * tv->line_us * kUs);
      std::vector<Picture> after;
      FrontEnd fe(kFs, 0, [&](const Frame &f) {
        after.push_back(Picture{std::vector<uint8_t>(f.data, f.data + size_t(f.width) * f.height * 4), {}});
      });
      Demodulated block;
      const auto decode = [&](size_t from, size_t to) {
        for (size_t at = from; at < to; at += kBank) {
          block.cut.gap = at == on;
          block.d.assign(s.d.begin() + static_cast<ptrdiff_t>(at), s.d.begin() + static_cast<ptrdiff_t>(std::min(to, at + kBank)));
          fe.decode(block);
        }
      };
      decode(0, cut);
      after.clear();
      decode(on, s.d.size());
      // pictures from the third on that are neither field's still one (but for a line or two of the frame)
      int wrong = 0;
      for (size_t i = 2; i < after.size(); i++) {
        const auto off = [&](size_t back) {
          return lines_of(whole.pics[whole.pics.size() - back], after, i, kPllJitter, false).neither;
        };
        wrong += std::min(off(1), off(2)) > 2;
      }
      const bool ok = after.size() > 6 && wrong == 0;
      CHECK(ok);
      if (shown(ok))
        std::fprintf(stderr, "  %s, on again %.1f lines further: %d of %zu pictures from the third on out of place, %llu "
                     "re-phases\n", tv->std.name, lines, wrong, after.size() - 2, (unsigned long long)fe.stats().rephases);
    }
  }
}

// Every case, in the order they are run in (cases.h; ctest has an entry for each: native/CMakeLists.txt).
static const TestCase kCases[] = {
    KP_CASE(lost_banks_keep_the_grid),
    KP_CASE(lost_rows_keep_the_picture_before),
    KP_CASE(lost_banks_keep_the_colours),
    KP_CASE(a_noisy_signals_colour_runs_on_over_lost_rows),
    KP_CASE(lost_banks_while_acquiring),
    KP_CASE(many_lost_banks_while_acquiring),
    KP_CASE(a_camera_of_the_other_standard_through_lost_banks),
    KP_CASE(a_banks_holes_keep_the_grid),
    KP_CASE(a_banks_holes_while_acquiring),
    KP_CASE(holes_reach_no_further_than_told),
    KP_CASE(a_restarted_stream_begins_its_fields_anew),
};

int main(int argc, char **argv) {
  if (std::getenv("KP_TEST_DEBUG")) set_log_debug(true);
  run_cases(kCases, argc, argv);
  std::printf("%d checks, %d failed\n", g_checks, g_failed);
  return g_failed ? 1 : 0;
}
