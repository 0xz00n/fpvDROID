// kp_carrier_track_tests: a weak signal's carrier followed ahead of the discriminator (carrier_track.h,
// PictureOpts::follow_carrier; ctest: "carrier_track.*"), through a whole front end: what it takes out of the noise,
// that the picture stays where it is, that no place in a chunk is worse off than another, and what it does with a
// signal that goes, samples lost and bursts of interference. Its checks and its signals are decoder_tests.h's. On an
// arm64 core with 16-bit floats it counts in those (lanes.h), and here is the only test of
// that: it_is_the_same_all_along_a_chunk and the_same_at_40_in_either_arithmetic, which have 32-bit ones alone on any
// other. So run the arm64 build of it (qemu-aarch64 does) as well, as of demod_tests.cpp.
//
//   kp_carrier_track_tests              every case; exits 1 if any fails
//   kp_carrier_track_tests NAME...      those cases alone (--list: their names), as ctest runs them: an entry a case
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <deque>
#include <functional>
#include <string>
#include <utility>
#include <vector>

#include "carrier_strength.h"
#include "carrier_track.h"
#include "cases.h"
#include "channel_filter.h"
#include "decoder_tests.h"
#include "even_fir.h"
#include "half.h"
#include "history.h"
#include "lanes.h"

constexpr double kAbove = 1.5;  // the carrier over the stream's middle, MHz
constexpr PictureOpts kPlain{.comb = true}, kFollowed{.comb = true, .follow_carrier = true};

// How far the pictures from the i-th on are from the clean one of the same field, rms over their middle, levels.
static double off(const std::vector<Picture> &pics, const std::vector<Picture> &clean, size_t from) {
  double sum = 0, n = 0;
  for (size_t i = from; i < pics.size() && i < clean.size(); i++)
    for (size_t k = 720 * 4 * 60; k < 720 * 4 * 420; k++)
      if (k % 4 != 3) sum += std::pow(static_cast<double>(pics[i].px[k]) - clean[i].px[k], 2), n++;
  return std::sqrt(sum / std::max(n, 1.));
}
// Broad shapes that are the same in every field: blocks of three greys, 8 us wide and 40 rows high.
static Signal shapes(double seconds) {
  return video(seconds, on_the_grid, [](Signal &s, int64_t line, double start) {
    const int64_t row = line % kHalfLinesPerField / 40;
    for (int k = 0; k < 6; k++) {
      const float level = 0.5f + 1.5f * static_cast<float>((k + row) % 3);
      s.put(start + (10 + 8 * k) * kUs, start + (18 + 8 * k) * kUs, level);
    }
  });
}

// A signal 5 dB over the noise in 10 MHz and one at 2: the picture is off the one sent by less than half of what it
// is without, and by less than a third (0.24; 0.38 by the line in hand alone, without the ones before), and more of
// its lines find their hsync. A strong one is drawn to the bit as without, only later.
static void shapes_come_out_of_the_noise() {
  const Signal sent = shapes(0.8);
  const std::vector<Picture> clean = watch(on_a_carrier(sent, 99, kAbove), kAbove, DecoderOpts{}, kPlain).pics;
  for (const double cnr : {2.0, -1.0, 40.0}) {  // (in the stream's 20 MHz: 3 dB less than in 10)
    const std::vector<cf> x = on_a_carrier(sent, cnr, kAbove);
    const Watched a = watch(x, kAbove, DecoderOpts{}, kPlain), b = watch(x, kAbove, DecoderOpts{}, kFollowed);
    const double without = off(a.pics, clean, 20), with = off(b.pics, clean, 20);
    const bool strong = cnr > 20;
    const bool ok = strong ? same_pictures(a.pics, b.pics, 20)
                           : b.pics.size() >= 40 && with < (cnr > 0 ? 0.45 : 0.3) * without &&
                                 b.st.lines_locked > a.st.lines_locked;
    CHECK(ok);
    if (shown(ok))
      std::fprintf(
          stderr,
          "  %.0f dB in 10 MHz: the picture %.1f levels off the one sent, %.1f without; lines locked %llu, %llu "
          "without (of %llu)\n",
          cnr + 3, with, without, (unsigned long long)b.st.lines_locked, (unsigned long long)a.st.lines_locked,
          (unsigned long long)b.st.lines);
  }
}

// The colour comes through it, though its phase turns from line to line, so that the lines before are no help with
// it, and its place is where the narrower filter closes: at 6 dB the whole of what is there without, at 3 half and
// more of it, of the same hue.
static void the_colour_comes_through() {
  const Signal sent = coloured(1.0, 2.4);
  const auto tint = [](const std::vector<Picture> &p) {  // red and blue against green, over the last pictures' middles
    double r = 0, b = 0, n = 0;
    for (size_t i = p.size() - 16; i < p.size(); i++)
      for (size_t k = 720 * 4 * 120; k < 720 * 4 * 360; k += 4)
        if (k % 2880 > 720 && k % 2880 < 2160)
          r += p[i].px[k] - p[i].px[k + 1], b += p[i].px[k + 2] - p[i].px[k + 1], n++;
    return std::pair(r / n, b / n);
  };
  for (const double db : {6., 3.}) {
    const std::vector<cf> x = on_a_carrier(sent, db - 3, kAbove);
    const Watched a = watch(x, kAbove, DecoderOpts{}, kPlain), b = watch(x, kAbove, DecoderOpts{}, kFollowed);
    if (a.pics.size() < 40 || b.pics.size() < 40) {
      CHECK(false);
      continue;
    }
    const auto [r0, b0] = tint(a.pics);
    const auto [r1, b1] = tint(b.pics);
    const double left = std::hypot(r1, b1) / std::hypot(r0, b0);
    const double turn = std::fabs(std::remainder(std::atan2(b1, r1) - std::atan2(b0, r0), 2 * M_PI));
    const bool ok = b.st.colour && turn < 0.3 && left > (db > 5 ? 0.8 : 0.4);
    CHECK(ok);
    if (shown(ok))
      std::fprintf(stderr,
                   "  %.0f dB: red-green %.0f, blue-green %.0f; without %.0f, %.0f (%.0f %% of it, %.2f rad off)\n", db,
                   r1, b1, r0, b0, 100 * left, turn);
  }
}

// It comes in and goes out with the channel filter, and the picture stays where it is: an upright edge in the same
// place to a third of a pixel, with it and without, for a signal that fades to 5 dB and back.
static void the_picture_stays_in_its_place() {
  const Signal sent = video(1.6, on_the_grid, [](Signal &s, int64_t, double start) {
    s.put(start + 30 * kUs, start + 62 * kUs, 3.f);
  });
  std::vector<cf> x = on_a_carrier(sent, 99, kAbove);
  Noise noise{77};
  for (size_t i = 0; i < x.size(); i++) {
    const double t = static_cast<double>(i) / kFs, cnr = t < 0.5 || t > 1.0 ? 30 : 2;
    const auto [r, q] = noise.normal2(std::sqrt(0.5 / std::pow(10, cnr / 10)));
    x[i] += kCarrier * cf(static_cast<float>(r), static_cast<float>(q));
  }
  // the mean place of the edge over the pictures [from, to): where the mean row crosses half way
  const auto edge = [](const std::vector<Picture> &p, size_t from, size_t to) {
    std::vector<double> row(720, 0.0);
    for (size_t i = from; i < to; i++)
      for (int y = 80; y < 400; y++)
        for (int c = 0; c < 720; c++) row[c] += p[i].px[(static_cast<size_t>(y) * 720 + c) * 4 + 1];
    double lo = 0, hi = 0;
    for (int c = 100; c < 200; c++) lo += row[c] / 100, hi += row[c + 300] / 100;
    int c = 210;
    while (c < 390 && row[c + 1] < (lo + hi) / 2) c++;
    return c + ((lo + hi) / 2 - row[c]) / (row[c + 1] - row[c]);
  };
  const Watched w = watch(x, kAbove, DecoderOpts{}, kFollowed);
  const size_t n = w.pics.size();
  const double before = edge(w.pics, 10, 26), in = edge(w.pics, 38, 54), after = edge(w.pics, n - 12, n - 2);
  const bool ok =
      n > 90 && w.widest > 0 && std::fabs(in - before) < 0.34 && std::fabs(after - before) < 0.34 && w.st.rephases == 0;
  CHECK(ok);
  if (shown(ok))
    std::fprintf(stderr, "  the edge at %.2f px, %.2f in the fade, %.2f after it; %zu pictures, %llu re-phases\n",
                 before, in, after, n, (unsigned long long)w.st.rephases);
}

// A moment without a signal, 25 and 60 ms, over ten noises: 0.15 s after it the lines find their hsync again as they
// did before. (With the noise followed for the 20 to 30 ms until it was seen that there was no carrier, the sums over
// the lines had pulses in it which the decoder took its levels and its grid from: two of the 20 had a quarter of
// their lines locked for half a second after.)
static void a_moment_without_a_signal_leaves_nothing_behind() {
  constexpr double kFs40 = 2 * kFs, kGoes = 0.35;
  const Signal sent = shapes(1.0);
  int wrong = 0;
  std::string which;
  for (const double gone : {0.025, 0.06})
    for (uint64_t seed = 1; seed <= 10; seed++) {
      Noise noise{seed * 0x9e3779b97f4a7c15ull};
      FrontEnd fe(kFs40, kAbove * 1e6, [](const Frame &) {}, DecoderOpts{}, kFollowed);
      std::vector<cf> x(8192);
      Demodulated d;
      double ph = 0;
      const double goes = kGoes + 0.0031 * static_cast<double>(seed),
                   sd = std::sqrt(0.5 * 4 / std::pow(10, 0.9));  // (9 dB)
      DecoderStats back;
      for (size_t at = 0; at + x.size() <= 2 * sent.d.size(); at += x.size()) {
        const double t0 = static_cast<double>(at) / kFs40;
        if (t0 > goes + gone + 0.5) break;
        for (size_t i = 0; i < x.size(); i++) {
          ph = std::remainder(ph + 2 * M_PI * (sent.d[(at + i) / 2] + kAbove) * 1e6 / kFs40, 2 * M_PI);
          const auto [r, q] = noise.normal2(sd);
          const double t = static_cast<double>(at + i) / kFs40, size = t > goes && t < goes + gone ? 0 : 1;
          x[i] = kCarrier *
                 cf(static_cast<float>(size * std::cos(ph) + r), static_cast<float>(size * std::sin(ph) + q));
        }
        fe.demod(x.data(), x.size(), d);
        fe.decode(d);
        if (t0 < goes + gone + 0.15) back = fe.stats();
      }
      const DecoderStats st = fe.stats();
      const double locked =
          static_cast<double>(st.lines_locked - back.lines_locked) / static_cast<double>(st.lines - back.lines);
      if (locked < 0.8) wrong++, which += " " + std::to_string(seed) + ":" + std::to_string(locked).substr(0, 4);
    }
  CHECK(wrong == 0);
  if (shown(wrong == 0))
    std::fprintf(stderr, "  a moment without a signal: %d of 20 not back 0.15 s after it%s\n", wrong, which.c_str());
}

// A signal well under its noise (-3 dB in 10 MHz) has pictures from the start: its fields' vertical syncs are found.
// (With the lines before counting for the broad pulses too, none was, though 95 in a hundred lines found their
// hsync.)
static void a_signal_under_its_noise_has_pictures() {
  const Watched w =
      watch(on_a_carrier(shapes(0.6), -6, kAbove), kAbove, DecoderOpts{.channel_filter_in = true}, kFollowed);
  const bool ok = w.pics.size() > 25;
  CHECK(ok);
  if (shown(ok))
    std::fprintf(stderr, "  3 dB under the noise: %zu pictures in 0.6 s, %llu of %llu lines locked\n", w.pics.size(),
                 (unsigned long long)w.st.lines_locked, (unsigned long long)w.st.lines);
}

// The signal goes, for half a second and for two, and is back at full strength: so is its picture, at once, in its
// place. (Two seconds is longer than the lock had lasted: it is given up and had again. Following on through the
// noise, the sums over the lines made a picture of their own, and the decoder went with that.)
static void a_signal_that_goes_is_back_at_once() {
  for (const double gone : {0.5, 2.0}) {
    const Signal sent = shapes(1.0 + gone);
    const std::vector<Picture> clean = watch(on_a_carrier(sent, 99, kAbove), kAbove, DecoderOpts{}, kPlain).pics;
    std::vector<cf> x = on_a_carrier(sent, 99, kAbove);
    Noise noise{78};
    for (size_t i = 0; i < x.size(); i++) {
      const double t = static_cast<double>(i) / kFs;
      const auto [r, q] = noise.normal2(std::sqrt(0.5 / 100));  // (20 dB)
      x[i] = (t > 0.5 && t < 0.5 + gone ? cf{} : x[i]) + kCarrier * cf(static_cast<float>(r), static_cast<float>(q));
    }
    const Watched w = watch(x, kAbove, DecoderOpts{}, kFollowed);
    // the last half second's pictures, but for the first three of them
    const size_t n = std::min(w.pics.size(), clean.size()), back = 25;
    std::vector<Picture> a(w.pics.end() - back, w.pics.end()), b(clean.end() - back, clean.end());
    const double o = off(a, b, 0);
    const bool ok = n > 40 && o < 12 && w.st.acquisitions <= 2 && w.st.rephases <= 1;
    CHECK(ok);
    if (shown(ok))
      std::fprintf(
          stderr,
          "  without a signal for %.1f s: %.1f levels off from the third picture after it, %llu re-phases, %llu "
          "acquisitions\n",
          gone, o, (unsigned long long)w.st.rephases, (unsigned long long)w.st.acquisitions);
  }
}

// What demod() gives out of a weak signal while it is followed, against the signal sent: a front end that has had
// 0.3 s of it, and then the discriminator's output of 0.2 s more.
struct Output {
  double mean = 0;           // MHz off
  double worst = 0,
         rms = 0;            // rms: over the eight samples of a chunk's (4096) that are worst off, and over all of them
  double after = 0;          // ... and over the second line's worth after each block that was lost
  double stopped = 0;        // ... and over the first of each block from which on it is not followed any more
  double burst = 0;          // ... and over the third to fifth line's worth after each burst of interference
};
static Output demodulated(double fs, double cnr, size_t lose_every, bool in16 = true, size_t turn_every = 0,
                          size_t burst_every = 0) {
  const Signal sent = shapes(0.5);
  constexpr size_t kBlock = 4096;
  const size_t k = static_cast<size_t>(fs / kFs), chunk = kBlock / k;
  std::vector<cf> x(k * sent.d.size());
  Noise noise{81};
  double ph = 0;
  const double sd = std::sqrt(0.5 * static_cast<double>(k) * std::pow(10, -cnr / 10));
  for (size_t i = 0; i < x.size(); i++) {
    ph = std::remainder(ph + 2 * M_PI * (sent.d[i / k] + kAbove) * 1e6 / fs, 2 * M_PI);
    const auto [r, q] = noise.normal2(sd);
    x[i] = cf(static_cast<float>(400 * (std::cos(ph) + r)), static_cast<float>(400 * (std::sin(ph) + q)));
  }
  if (burst_every)  // (30 us of noise 20 dB over the carrier, in the middle of a block)
    for (size_t at = kBlock * burst_every + kBlock / 2; at + kBlock < x.size(); at += kBlock * burst_every)
      for (size_t i = at; i < at + static_cast<size_t>(30e-6 * fs); i++) {
        const auto [r, q] = noise.normal2(400 * std::sqrt(0.5 * 100));
        x[i] = cf(static_cast<float>(r), static_cast<float>(q));
      }
  FrontEnd fe(fs, kAbove * 1e6, [](const Frame &) {}, 
              DecoderOpts{.channel_filter_in = true, .half_floats = in16}, kFollowed);
  // so late is what comes out: by the halfband, the channel filter and the follower
  const size_t late = (k == 2 ? 5 : 0) + ChannelFilter::kHistory / 2 + kTrackDelay;
  std::vector<double> at(chunk, 0.0);  // (squares, by the place in the chunk)
  double sum = 0, all = 0, n = 0, second = 0, seconds = 0;
  Demodulated block;
  const std::vector<float> &d = block.d;
  const size_t from = static_cast<size_t>(0.3 * fs) / kBlock;
  uint64_t lost = 0;
  size_t since = 99;  // blocks since one was lost
  bool on = true;
  double stops = 0, stopped = 0, bursts = 0, lines = 0;
  for (size_t b = 0; (b + 1) * kBlock <= x.size(); b++) {
    if (lose_every && b > from && b % lose_every == 0) {
      lost += chunk, since = 0;
      continue;
    }
    const bool turn = turn_every && b > from && b % turn_every == 0;
    if (turn) fe.set_picture((on = !on) ? kFollowed : kPlain);
    fe.demod(x.data() + b * kBlock, kBlock, block, {.lost = std::exchange(lost, 0)});
    if (turn && !on) stops += std::pow(d[0] - sent.d[b * chunk - late], 2), stopped++;
    fe.decode(block);
    if (b > from)
      for (size_t i = 0; i < d.size(); i++) {
        const double off = d[i] - sent.d[b * chunk + i - late];
        if (since == 0 && i > 64 && i < 1336) second += off * off, seconds++;
        const size_t line =
            burst_every ? ((b * chunk + i + chunk * burst_every - chunk / 2 - late) % (chunk * burst_every)) / 1271 : 0;
        if (burst_every && line >= 3 && line < 6) bursts += off * off, lines++;
        if (since < 4 || (burst_every && line < 12)) continue;
        sum += off, all += off * off, n++, at[i] += off * off;
      }
    since++;
  }
  Output o{.mean = sum / n, .rms = std::sqrt(all / n), .after = std::sqrt(second / std::max(seconds, 1.0)),
           .stopped = std::sqrt(stops / std::max(stopped, 1.0)),
           .burst = std::sqrt(bursts / std::max(lines, 1.0))};
  for (size_t i = 0; i + 8 <= chunk; i++) {
    double w = 0;
    for (size_t j = i; j < i + 8; j++) w += at[j];
    o.worst = std::max(o.worst, std::sqrt(w / 8 / (n / static_cast<double>(chunk))));
  }
  return o;
}

// No place in a chunk is worse off than another: not where one ends and the next begins, nor where the frequencies
// the carrier is followed by were worked out first (a ring of them too short by one had the first of a chunk's
// written over by its last at 20 MS/s: 8 samples as far as 1.8 MHz off, for 0.6). And what comes out is the signal's
// own frequency, with all that was taken off it on the way back on, each at its own sample (a strong signal shows
// that: with the filter held in it is 0.06 MHz off, and three samples to the side, 0.14).
static void it_is_the_same_all_along_a_chunk() {
  const auto one = [](double fs, bool strong, bool in16) {
    const Output o = demodulated(fs, strong ? 40 : 2, 0, in16);
    const bool ok = std::fabs(o.mean) < 0.06 && o.rms < (strong ? 0.1 : 0.75) && o.worst < 1.35 * o.rms;
    CHECK(ok);
    if (shown(ok))
      std::fprintf(stderr,
                   "  %.0f MS/s, %s%s: the output %.3f MHz off on the whole, %.3f rms, %.3f in the worst eight "
                   "places of a chunk\n",
                   fs / 1e6, strong ? "strong" : "5 dB", in16 ? ", in 16-bit floats" : "", o.mean, o.rms, o.worst);
  };
  for (const double fs : {kFs, 2 * kFs})
    for (const bool strong : {false, true}) {
      one(fs, strong, false);
      if (half::cpu_has_fp16()) one(fs, strong, true);
    }
}

// The line after a hole is followed by the lines before it (CarrierTrack::lost).
static void a_line_after_a_hole_is_as_good_as_any() {
  const Output o = demodulated(kFs, 2, 47);
  const bool ok = o.after < 1.3 * o.rms;
  CHECK(ok);
  if (shown(ok))
    std::fprintf(stderr, "  a block in 47 lost: %.2f MHz off in the line after it (rms), %.2f otherwise\n", o.after,
                 o.rms);
}

// A burst of interference spoils its own line and the next, but not those after: the rest of the chunk it is in is not
// taken for as weak as it was (and put through the narrowest filter: the third to fifth line then 0.57 MHz off, and
// without their colour).
static void a_burst_spoils_no_lines_after_it() {
  const Output o = demodulated(kFs, 5, 0, true, 0, 11);
  const bool ok = o.burst < 1.11 * o.rms;
  CHECK(ok);
  if (shown(ok))
    std::fprintf(stderr, "  the third to fifth line after a burst: %.3f MHz off, %.3f elsewhere\n", o.burst, o.rms);
}

// Nobody sees it stop: the first of the output that is not followed any more is as good as the rest. (With the last
// sample given out before in front of it, turned back by some phase as that was, it was 5 to 12 MHz off: a speck.)
static void it_stops_without_a_click() {
  for (const double fs : {kFs, 2 * kFs}) {
    const Output o = demodulated(fs, 30, 0, true, 23);
    const bool ok = o.stopped > 0 && o.stopped < 4 * o.rms && o.rms < 0.2;
    CHECK(ok);
    if (shown(ok))
      std::fprintf(stderr, "  %.0f MS/s: where it stops the output is %.3f MHz off, %.3f elsewhere\n", fs / 1e6,
                   o.stopped, o.rms);
  }
}

// Blocks lost on the way while it is at work, one of 4096 samples in 20, which the decoder is told of: the lines stay
// where they are, for all that the lines before no longer lie a line back in the stream.
static void samples_lost_while_it_is_followed() {
  const Signal sent = shapes(1.0);
  const std::vector<cf> x = on_a_carrier(sent, 2, kAbove);
  const std::vector<Picture> clean = watch(on_a_carrier(sent, 99, kAbove), kAbove, DecoderOpts{}, kPlain).pics;
  std::vector<Picture> pics;
  FrontEnd fe(
      kFs, kAbove * 1e6,
      [&](const Frame &f) {
        if (f.finished())
          pics.push_back({std::vector<uint8_t>(f.data, f.data + static_cast<size_t>(f.width) * f.height * 4), f.times});
      },
      DecoderOpts{}, kFollowed);
  Demodulated d;
  constexpr size_t kBlock = 4096;
  uint64_t lost = 0;
  for (size_t at = 0; at + kBlock <= x.size(); at += kBlock) {
    if (at > 8000000 && at / kBlock % 20 == 7) {
      lost += kBlock;
      continue;
    }
    IqBlock b;
    b.as_floats(kBlock).assign(x.begin() + at, x.begin() + at + kBlock);
    fe.demod(b, d, {.lost = std::exchange(lost, 0)});
    fe.decode(d);
  }
  const DecoderStats st = fe.stats();
  const double o = off(pics, clean, 30);
  const bool ok = pics.size() > 50 && st.rephases == 0 && st.losses == 0 && st.lines_locked > st.lines * 0.7 && o < 26;
  CHECK(ok);
  if (shown(ok))
    std::fprintf(stderr,
                 "  a block in 20 lost: %zu pictures, %.2f levels off, %llu re-phases, %llu of %llu lines locked\n",
                 pics.size(), o, (unsigned long long)st.rephases, (unsigned long long)st.lines_locked,
                 (unsigned long long)st.lines);
}

// A burst of interference (30 us, ten a field) in a weak signal is known to be one, for all that the discriminator's
// output no longer shows it: the rows it tears for five blocks of torn_lines.h and more, three in ten of them, are
// held (PictureOpts::hold_frames). And they are the same rows with the decoder some blocks behind demod(), as it is on
// a thread of its own: what was found of a block goes with it.
static void a_burst_is_known_by_the_block_it_is_in() {
  std::vector<cf> x = on_a_carrier(shapes(1.0), 5, kAbove);
  Noise noise{79};
  for (size_t at = 9000000; at + 700 < x.size(); at += 33367)  // (ten a field)
    for (size_t i = at; i < at + 600; i++) {
      const auto [r, q] = noise.normal2(3);
      x[i] = kCarrier * cf(static_cast<float>(r), static_cast<float>(q));
    }
  PictureOpts p = kFollowed;
  p.hold_frames = 2;
  uint64_t held[2] = {}, torn[2] = {}, marked = 0;
  for (const size_t behind : {0, 6}) {
    FrontEnd fe(kFs, kAbove * 1e6, [](const Frame &) {}, DecoderOpts{}, p);
    std::deque<Demodulated> queue;
    for (size_t at = 0; at + 4096 <= x.size(); at += 4096) {
      IqBlock b;
      b.as_floats(4096).assign(x.begin() + at, x.begin() + at + 4096);
      queue.emplace_back();
      fe.demod(b, queue.back());
      if (behind == 0 && at > 9000000) marked += std::count(queue.back().noisy.begin(), queue.back().noisy.end(), 1);
      if (queue.size() <= behind) continue;
      fe.decode(queue.front());
      queue.pop_front();
    }
    held[behind > 0] = fe.stats().rows_held, torn[behind > 0] = fe.stats().rows_torn;
  }
  const uint64_t bursts = (x.size() - 9000000) / 33367;
  const bool ok = torn[0] > bursts / 5 && held[0] > bursts / 5 &&
                  std::llabs((long long)(torn[1] - torn[0])) * 20 < (long long)torn[0] &&
                  marked > bursts * 600 / Demodulated::kMark / 2 && marked < bursts * 600 / Demodulated::kMark * 2;
  CHECK(ok);
  if (shown(ok))
    std::fprintf(
        stderr,
        "  %llu bursts: %llu marks of %zu samples, %llu rows torn and %llu held; with the decoder 6 blocks behind "
        "%llu and %llu\n",
        (unsigned long long)bursts, (unsigned long long)marked, Demodulated::kMark, (unsigned long long)torn[0],
        (unsigned long long)held[0], (unsigned long long)torn[1], (unsigned long long)held[1]);
}

// The channel filter moves while it is followed, and the mixer with it, 1.5 MHz to one side and back, every eight blocks:
// the line after that is followed by the lines before it as any other (CarrierTrack::tuned), but for its first 2 us,
// where the filter has samples of either side. (Not told of it: 0.93 MHz off for 0.50.)
template <class N> static void moves(const char *in) {
  const Signal sent = shapes(0.12);
  constexpr int kBlock = 2048, kFront = 64, kBlocks = 1000;
  float taps[kFirTaps];
  ChannelFilter::taps(9, kFs, taps);
  EvenFir<N> fir;
  fir.set(taps);
  double off[2] = {};
  for (const bool move : {false, true}) {
    CarrierTrack<N> track(kFs);
    track.tuned(0, taps);
    using Row = WithHistory<typename N::T, kFront>;
    Row x[2] = {Row(kBlock + 64), Row(kBlock + 64)}, y[2] = {x[0], x[1]};
    Noise noise{83};
    double ph = 0, sum = 0, n = 0, at = 0;  // (at: where the mixer is, MHz)
    std::vector<float> out(kBlock);
    for (int b = 0; b < kBlocks; b++) {
      const bool here = b > 100 && b % 8 == 0;
      if (move && here) {
        const double to = at > 0 ? 0 : 1.5;
        track.tuned((to - at) * 1e6 / kFs, taps);
        at = to;
      }
      typename N::T *r = x[0].next(kBlock), *q = x[1].next(kBlock), *fr = y[0].next(kBlock), *fq = y[1].next(kBlock);
      for (int i = 0; i < kBlock; i++) {
        ph = std::remainder(ph + 2 * M_PI * (sent.d[static_cast<size_t>(b * kBlock + i)] - at) * 1e6 / kFs, 2 * M_PI);
        const auto [nr, nq] = noise.normal2(6 * std::sqrt(0.5 * std::pow(10, -0.3)));  // (6 dB over it in 10 MHz)
        r[i] = N::from(6 * std::cos(ph) + nr), q[i] = N::from(6 * std::sin(ph) + nq);
      }
      fir.run(r, kBlock, fr), fir.run(q, kBlock, fq);
      track.demod({fr, fq}, {r - kFirHistory / 2, q - kFirHistory / 2}, kBlock, {.period = kT},
                  static_cast<float>(at), out.data());
      constexpr int kLate = kFirHistory / 2 + kTrackDelay;
      for (int i = 64; here && i < 1271; i++, n++)
        sum += std::pow(out[static_cast<size_t>(i)] - sent.d[static_cast<size_t>(b * kBlock + i - kLate)], 2);
    }
    off[move] = std::sqrt(sum / n);
  }
  const bool ok = off[1] < 1.1 * off[0];
  CHECK(ok);
  if (shown(ok))
    std::fprintf(stderr, "  the filter moved by 1.5 MHz%s: %.2f MHz off in the line after it, %.2f where it stays\n", in,
                 off[1], off[0]);
}
static void the_filter_moves_while_it_is_followed() {
  moves<Lanes32>("");
#if defined(__aarch64__)
  if (half::cpu_has_fp16()) moves<Lanes16>(", in 16-bit floats");
#endif
}

// How strong the carrier is said to be: as strong as it is, to a dB, beside a transmitter of five times its power as
// well (by what the channel filter takes off alone there was none then, and every block noise more than signal),
// through bursts of interference far louder than it (30 us; by the envelope of a whole chunk each hid the carrier for
// all of its chunk) and with its level going up in steps; and that there is none where there is noise alone, or that
// other one. Of the samples the bursts' are marked, and next to no others.
template <class N> static void strengths(const char *in) {
  struct Link {
    const char *with;
    double cnr;  // (-99: no carrier)
    bool other = false, bursts = false, steps = false;
  };
  constexpr Link kLinks[] = {
      {"noise alone", 5},
      {"noise alone", 12},
      {"nothing of ours", -99},
      {"another beside it", 5, true},
      {"another beside it", 12, true},
      {"another, and nothing of ours", -99, true},
      {"bursts", 12, false, true},
      {"another beside it and bursts", 5, true, true},
      {"another beside it and bursts", 12, true, true},
      {"its level in steps", 12, false, false, true},
      {"another beside it and its level in steps", 12, true, false, true},
  };
  const Signal sent = shapes(0.03);
  constexpr int kChunk = 2048, kFront = 64, kEvery = 24000, kBurst = 600, kLate = kTrackDelay + kFirHistory / 2;
  float taps[kFirTaps];
  ChannelFilter::taps(9, kFs, taps);
  EvenFir<N> fir;
  fir.set(taps);
  for (const Link &l : kLinks) {
    CarrierStrength s(kFs, kTrackDelay);
    using Row = WithHistory<typename N::T, kFront>;
    Row x[2] = {Row(kChunk + 64), Row(kChunk + 64)}, y[2] = {x[0], x[1]};
    Noise noise{84};
    const double quiet = 6 * std::sqrt(std::pow(10, -std::max(l.cnr, 5.) / 10));
    double ph = 0, by = 0, db = 0, chunks = 0, marked[2] = {}, n[2] = {};  // (outside a burst, and in one)
    s.begin();
    for (size_t at = 0; at + kChunk <= sent.d.size(); at += kChunk) {
      typename N::T *r = x[0].next(kChunk), *q = x[1].next(kChunk), *fr = y[0].next(kChunk), *fq = y[1].next(kChunk);
      for (int i = 0; i < kChunk; i++) {
        const size_t k = at + static_cast<size_t>(i);
        ph = std::remainder(ph + 2 * M_PI * sent.d[k] * 1e6 / kFs, 2 * M_PI);
        by = std::remainder(by + 2 * M_PI * (9 + 0.8 * std::sin(1e-3 * static_cast<double>(k))) * 1e6 / kFs, 2 * M_PI);
        const auto [nr, nq] = noise.normal2(l.bursts && k % kEvery < kBurst ? 18 : quiet);
        const double size = l.cnr < 0 ? 0 : l.steps && k % 4000 < 800 ? 15 : 6, much = l.other ? 6 * std::sqrt(5.) : 0;
        r[i] = N::from(size * std::cos(ph) + much * std::cos(by) + nr);
        q[i] = N::from(size * std::sin(ph) + much * std::sin(by) + nq);
      }
      fir.run(r, kChunk, fr), fir.run(q, kChunk, fq);
      s.measure<N>({fr, fq}, {r - kFirHistory / 2, q - kFirHistory / 2}, kChunk, taps);
      if (at < 10 * kChunk) continue;
      db += s.db(), chunks++;
      for (int i = 0; i < kChunk; i++) {
        // (a mark is two blocks': those that have samples of either side are left out)
        const size_t k = (at + static_cast<size_t>(i) - kLate) % kEvery;
        if (!l.bursts || (k > kBurst + 128 && k < kEvery - 128)) marked[0] += s.noisy()[i], n[0]++;
        else if (k > 128 && k < kBurst - 128) marked[1] += s.noisy()[i], n[1]++;
      }
    }
    const double clear = marked[0] / n[0], burst = l.bursts ? marked[1] / n[1] : 1;
    const bool ok =
        l.cnr < 0 ? s.none() : !s.none() && std::fabs(db / chunks - l.cnr) < 1 && clear < 0.02 && burst > 0.95;
    CHECK(ok);
    if (shown(ok))
      std::fprintf(stderr,
                   "  %.0f dB over the noise, %s%s: said to be %.1f dB%s; marked: %.1f %%, of the bursts %.0f %%\n",
                   l.cnr, l.with, in, db / chunks, s.none() ? " and none" : "", 100 * clear,
                   l.bursts ? 100 * burst : 0);
  }
}
static void it_knows_how_strong_the_carrier_is() {
  strengths<Lanes32>("");
#if defined(__aarch64__)
  if (half::cpu_has_fp16()) strengths<Lanes16>(", in 16-bit floats");
#endif
}

// What a front end that has the channel filter in and follows the carrier makes of a signal 400 counts large and noise,
// noise_at(i) counts of it on I and on Q at sample i: out[i] is the output for sent.d[i].
template <class F> static std::vector<float> followed(const Signal &sent, bool half, F noise_at) {
  constexpr size_t kBlock = 4096;
  FrontEnd fe(kFs, kAbove * 1e6, [](const Frame &) {}, DecoderOpts{.channel_filter_in = true, .half_floats = half},
              kFollowed);
  Noise noise{86};
  std::vector<cf> x(kBlock);
  std::vector<float> out;
  Demodulated d;
  double ph = 0;
  for (size_t at = 0; at + kBlock <= sent.d.size(); at += kBlock) {
    for (size_t i = 0; i < kBlock; i++) {
      ph = std::remainder(ph + 2 * M_PI * (sent.d[at + i] + kAbove) * 1e6 / kFs, 2 * M_PI);
      const auto [r, q] = noise.normal2(noise_at(at + i));
      x[i] = cf(static_cast<float>(400 * std::cos(ph) + r), static_cast<float>(400 * std::sin(ph) + q));
    }
    fe.demod(x.data(), kBlock, d);
    out.insert(out.end(), d.d.begin(), d.d.end());
    fe.decode(d);
  }
  out.erase(out.begin(), out.begin() + ChannelFilter::kHistory / 2 + kTrackDelay);
  return out;
}
// The noise, counts on I and on Q, that such a signal is `db` over in 10 MHz
static double noise_under(double db) { return 400 * std::pow(10, -db / 20); }

// Thin white strokes with black either side, as the OSD's letters are made of, 9 dB over the noise: they keep 0.90 of
// their contrast (0.65 with all of them through the narrower filter). And the sync pulses are let through that all the
// same: the output there is 0.44 MHz off (0.60 with the noise that their edges let in). A signal that is upside down in
// the stream is no other.
static void thin_strokes_stay() {
  std::vector<double> strokes, pulses;  // (where they begin)
  const Signal sent = video(0.5, on_the_grid, [&](Signal &s, int64_t, double start) {
    pulses.push_back(std::round(start));
    for (double at = std::round(start + 16 * kUs); at < start + 58 * kUs; at += 40) {
      s.put(at - 3, at + 7, 0.f), s.put(at, at + 4, 4.f);
      strokes.push_back(at);
    }
  });
  Signal turned = sent;
  for (float &v : turned.d) v = -v;
  for (const bool half : {false, true})
    for (const bool upside_down : {false, true}) {
      if (half && !half::cpu_has_fp16()) continue;
      const std::vector<float> out =
          followed(upside_down ? turned : sent, half, [](size_t) { return noise_under(9); });
      const auto got = [&](double at) { return (upside_down ? -1 : 1) * out[static_cast<size_t>(at)]; };
      const auto counts = [&](double at) { return at > 0.25 * kFs && at + 100 < static_cast<double>(out.size()); };
      double contrast = 0, off = 0, n = 0, m = 0;
      for (const double at : strokes)
        if (counts(at)) contrast += (got(at + 1) + got(at + 2)) / 2 - (got(at - 12) + got(at + 16)) / 2, n++;
      for (const double at : pulses)
        for (int i = 12; i < 90 && counts(at); i++) off += std::pow(got(at + i) - kTip, 2), m++;
      contrast /= n * 2.5, off = std::sqrt(off / m);
      const bool ok = contrast > 0.8 && off < 0.52;
      CHECK(ok);
      if (shown(ok))
        std::fprintf(stderr, "  thin strokes%s%s: %.2f of their contrast; in the sync pulses %.3f MHz off\n",
                     half ? ", in 16-bit floats" : "", upside_down ? ", upside down" : "", contrast, off);
    }
}

// A burst of interference is no stroke, though the narrower filter takes more off it than off the noise around it. Of a
// signal 8 dB over its noise, with 40 us of 6 dB more in every ms, the output is 1.11 MHz off in those (1.85 with the
// noise of the whole chunk they are in to go by: they went through as they were).
static void a_burst_is_no_stroke() {
  const Signal sent = shapes(0.5);
  const auto burst = [](size_t i) { return i % 20777 < 800; };
  for (const bool half : {false, true}) {
    if (half && !half::cpu_has_fp16()) continue;
    const std::vector<float> out = followed(sent, half, [&](size_t i) { return noise_under(burst(i) ? 2 : 8); });
    double off[2] = {}, n[2] = {};
    for (size_t i = static_cast<size_t>(0.25 * kFs); i < out.size(); i++)
      off[burst(i)] += std::pow(out[i] - sent.d[i], 2), n[burst(i)]++;
    const double in = std::sqrt(off[1] / n[1]), out_of = std::sqrt(off[0] / n[0]);
    const bool ok = in < 1.4;
    CHECK(ok);
    if (shown(ok))
      std::fprintf(stderr, "  bursts of interference%s: %.2f MHz off in them, %.2f elsewhere\n",
                   half ? ", in 16-bit floats" : "", in, out_of);
  }
}

// The same at 40 MS/s, and there in 16-bit floats, where the core has them: the
// picture of a weak signal is as near to the one sent as at 20, and in 16-bit floats what it is in 32-bit ones, to a
// level or so.
static void the_same_at_40_in_either_arithmetic() {
  const Signal sent = shapes(0.6);
  const std::vector<Picture> clean = watch(on_a_carrier(sent, 99, kAbove), kAbove, DecoderOpts{}, kPlain).pics;
  std::vector<cf> x(2 * sent.d.size());
  Noise noise{80};
  double ph = 0;
  for (size_t i = 0; i < x.size();
       i++) {  // (400 counts large, as the radio's samples are; 5 dB over the noise in 10 MHz)
    ph = std::remainder(ph + 2 * M_PI * (sent.d[i / 2] + kAbove) * 1e6 / (2 * kFs), 2 * M_PI);
    const auto [r, q] = noise.normal2(400 * std::sqrt(0.5 * 4 / std::pow(10, 0.5)));
    x[i] = cf(static_cast<float>(400 * std::cos(ph) + r), static_cast<float>(400 * std::sin(ph) + q));
  }
  std::vector<Picture> pics[2];
  uint64_t locked[2] = {};
  for (const bool half : {false, true}) {
    FrontEnd fe(
        2 * kFs, kAbove * 1e6,
        [&](const Frame &f) {
          if (f.finished())
            pics[half].push_back(
                {std::vector<uint8_t>(f.data, f.data + static_cast<size_t>(f.width) * f.height * 4), f.times});
        },
        DecoderOpts{.half_floats = half}, kFollowed);
    Demodulated d;
    for (size_t at = 0; at + 8192 <= x.size(); at += 8192) fe.demod(x.data() + at, 8192, d), fe.decode(d);
    locked[half] = fe.stats().lines_locked;
  }
  const double o32 = off(pics[0], clean, 20), o16 = off(pics[1], clean, 20), apart = off(pics[1], pics[0], 20);
  const bool ok = pics[0].size() > 28 && pics[1].size() == pics[0].size() && o32 < 14 && o16 < 14 && apart < 3 &&
                  std::llabs((long long)(locked[1] - locked[0])) < 100;
  CHECK(ok);
  if (shown(ok))
    std::fprintf(
        stderr,
        "  40 MS/s: %.1f levels off the one sent, with 16-bit floats%s %.1f, %.2f apart; lines locked %llu, %llu\n",
        o32, half::cpu_has_fp16() ? "" : " (none on this core)", o16, apart, (unsigned long long)locked[0],
        (unsigned long long)locked[1]);
}

// Every case, in the order they are run in (cases.h; ctest has an entry for each: native/CMakeLists.txt).
static const TestCase kCases[] = {
    KP_CASE(shapes_come_out_of_the_noise),
    KP_CASE(the_colour_comes_through),
    KP_CASE(the_picture_stays_in_its_place),
    KP_CASE(a_signal_that_goes_is_back_at_once),
    KP_CASE(a_moment_without_a_signal_leaves_nothing_behind),
    KP_CASE(a_signal_under_its_noise_has_pictures),
    KP_CASE(it_is_the_same_all_along_a_chunk),
    KP_CASE(a_line_after_a_hole_is_as_good_as_any),
    KP_CASE(it_stops_without_a_click),
    KP_CASE(a_burst_spoils_no_lines_after_it),
    KP_CASE(samples_lost_while_it_is_followed),
    KP_CASE(the_filter_moves_while_it_is_followed),
    KP_CASE(it_knows_how_strong_the_carrier_is),
    KP_CASE(thin_strokes_stay),
    KP_CASE(a_burst_is_no_stroke),
    KP_CASE(a_burst_is_known_by_the_block_it_is_in),
    KP_CASE(the_same_at_40_in_either_arithmetic),
};

int main(int argc, char **argv) {
  run_cases(kCases, argc, argv);
  std::printf("%d checks, %d failed\n", g_checks, g_failed);
  return g_failed ? 1 : 0;
}
