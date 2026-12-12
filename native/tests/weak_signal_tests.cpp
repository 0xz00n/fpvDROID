// kp_weak_signal_tests: the decoder on a weak signal made here (ctest: "weak_signal.*"): the hold and its fold,
// acquisition's two ways with a buffer, a fade, a weak signal from the start, nothing for a moment, a dropout, a
// block missing, colour in noise, the channel filter and the colour behind it, how noisy a clean signal's sync
// reads, and a signal upside down (from the start, and only at first). What it shares with kp_decoder_tests
// (decoder_tests.cpp) is in decoder_tests.h.
//
//   kp_weak_signal_tests              every case; exits 1 if any fails
//   kp_weak_signal_tests NAME...      those cases alone (--list: their names), as ctest runs them: an entry a case
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <functional>
#include <initializer_list>
#include <optional>
#include <utility>
#include <vector>

#include "acquire.h"
#include "burst_lock.h"
#include "cases.h"
#include "channel_filter.h"
#include "decoder_tests.h"
#include "filter_colour.h"
#include "fold.h"
#include "log.h"
#include "sync_levels.h"
#include "sync_noise.h"
#include "video.h"

// ---------------------------------------------------------------------------------------- a weak signal

// The fold by itself (fold.h), on a fold made here: blanking at 0, an hsync 4.7 us long down at -2 that begins at
// `edge` (bins, to a fraction: a bin an edge falls in has its share of both levels), picture from 9.4 us after it.
// The hsync is found by its shape, its edge to a hundredth of a bin, and its levels. In a whole line's fold too,
// where it lies across the fold's ends, and where something dark in the picture looks like a pulse as well (less
// deep than the sync is): the hsync is the line's best pulse and the lowest thing in it, and the dark bar, looked at
// by itself, is not. A fold of nothing has none. And a fold that does not wrap shows a pulse only by what lies in it:
// looked for past its ends, the hsync is found where it is; and where its edge could only be measured over a stretch
// that begins before the fold's first bin, there is none.
static void the_fold_finds_the_hsync() {
  const auto level = [](Fold &f, double from, double to, float v) {  // bins [from, to) at v, wrapping
    const int K = static_cast<int>(f.v.size());
    for (int i = static_cast<int>(std::floor(from)); i < to; i++) {
      const double share = std::min<double>(i + 1, to) - std::max<double>(i, from);
      float &bin = f.v[static_cast<size_t>(((i % K) + K) % K)];
      bin += static_cast<float>(share) * (v - bin);
    }
  };
  {
    Fold f;  // a stretch around where the hsync is due, a sample to a bin
    f.shape(static_cast<size_t>(21 * kUs), kFs, 1, false);
    const double edge = 7 * kUs + 3.3;
    level(f, edge, edge + 4.7 * kUs, kTip);
    const std::optional<FoldPulse> p = f.pulse(f.bins(2.5), f.bins(11.5));
    CHECK(p && std::fabs(p->edge - edge) < 0.01 && std::fabs(p->tip - kTip) < 0.01f && std::fabs(p->blank - kBlank) < 0.01f &&
          std::fabs(p->depth - (kBlank - kTip)) < 0.01f);
    Fold none;
    none.shape(f.v.size(), kFs, 1, false);
    CHECK(!none.pulse(none.bins(2.5), none.bins(11.5)));
    // (looked for from the fold's first bin to its last: only where all a pulse is first judged by lies in the fold)
    const std::optional<FoldPulse> all = f.pulse(0, static_cast<int>(f.v.size()) - 1);
    CHECK(all && std::fabs(all->edge - edge) < 0.01 && std::fabs(all->depth - (kBlank - kTip)) < 0.01f);
    // As a dropout's noise leaves it now and then: down near the tip's level from its first bin, with a slight
    // rise where the earliest pulse looked for has its front porch. That passes for a pulse by its shape. Its edge:
    // the fold is under half way wherever that begins to look, the area then has the edge 0.3 us into the fold,
    // and the stretch around there would begin 0.4 us before the first bin. No edge, so no pulse: not one whose
    // edge is made of what lies before the fold's sums in memory, or a read that the allocator does not allow.
    Fold low;
    low.shape(f.v.size(), kFs, 1, false);
    level(low, 0, 7 * kUs, kTip);
    level(low, 1.6 * kUs, 2.2 * kUs, kTip + 0.1f);
    CHECK(!low.pulse(low.bins(2.5), low.bins(11.5)));
  }
  {
    Fold f;  // a whole line, four samples to a bin, the hsync two bins before its end
    const int K = static_cast<int>(kT / 4);
    f.shape(static_cast<size_t>(K), kFs, 4, true);
    const double edge = K - 2.4, bar = f.bins(30);
    level(f, edge, edge + f.bins(4.7), kTip);
    level(f, edge + f.bins(9.4), edge + f.bins(62), kGrey);
    level(f, bar, bar + f.bins(5), 0.2f);  // something dark in the picture, as long as a pulse (not as deep)
    const std::optional<FoldPulse> p = f.pulse(0, K - 1), dark = f.pulse(static_cast<int>(bar) - 4, static_cast<int>(bar) + 4);
    CHECK(p && std::fabs(p->edge - edge) < 0.01 && std::fabs(p->tip - kTip) < 0.01f && p->lowest_there());
    // (the bar passes for a pulse by its shape, but lies well above the lowest thing in the line)
    CHECK(dark && std::fabs(dark->edge - bar) < 0.5 && dark->tip > p->lowest + 0.25f * dark->depth);
  }
}

// Acquisition's two ways with a buffer of the sync path (acquire.h), on lines made here at any rate: an hsync, a grey
// picture, noise.
//  - By its pulses: the pulses a scan of one sample at a time finds, the score and the line period that follow from
//    them, at every length of buffer from a whole number of the scan's 64 samples to two more than the next (and so
//    with the buffer's end inside a pulse and outside one), with a little noise and with enough of it to split
//    pulses and make short ones.
//  - By the fold: in noise as large as the sync is deep, the line period to a part in a hundred thousand and the last
//    hsync in the buffer to a third of a microsecond, at 10, 20 and 40 MS/s, where the fold takes its samples in runs
//    of one bin after the other, and at 25 MS/s, whose step of 5 samples it takes a sample at a time.
static void acquisition_by_pulses_and_by_fold() {
  const double line_us = 63.5556;
  const auto lines = [&](double fs, double seconds, double sd, uint64_t seed) {
    const double us = fs * 1e-6, T = line_us * us;
    std::vector<float> d(static_cast<size_t>(seconds * fs));
    Noise nz{seed};
    for (size_t i = 0; i < d.size(); i += 2) {
      const std::pair<double, double> n2 = nz.normal2(sd);
      for (size_t k = i; k < std::min(i + 2, d.size()); k++) {
        const double in = std::fmod(static_cast<double>(k), T);
        d[k] = (in < 4.7 * us ? kTip : in >= 9.4 * us && in < 62.0 * us ? kGrey : kBlank) +
               static_cast<float>(k == i ? n2.first : n2.second);
      }
    }
    return d;
  };
  for (const double sd : {0.1, 0.42}) {
    const std::vector<float> buf = lines(kFs, kAcqS, sd, 77);
    size_t scored = 0, agreed = 0, most = 0;
    const size_t whole = (buf.size() - 2) / 64 * 64;  // the last whole number of 64 that has two samples behind it
    for (size_t cut = 0; cut <= 66; cut++) {
      const size_t cnt = whole + 2 - cut;
      const std::optional<LevelPair> lv = SyncLevels::survey(buf, cnt, +1);
      const std::optional<PulseScore> ps = score_pulses(buf, cnt, kFs, +1);
      // a sample at a time
      std::vector<double> edges, good;
      if (lv) {
        const float thr = 0.5f * (lv->tip + lv->blank);
        bool lo = false;
        size_t ls = 0;
        for (size_t i = 0; i < cnt; i++) {
          if (!lo && buf[i] < thr) {
            lo = true;
            ls = i;
          } else if (lo && buf[i] >= thr) {
            lo = false;
            const double w = (i - ls) / kFs * 1e6;
            if (w > 3.0 && w < 6.5) edges.push_back(static_cast<double>(ls));
          }
        }
        for (size_t k = 1; k < edges.size(); k++) {
          const double iv = (edges[k] - edges[k - 1]) / kFs * 1e6;
          if (iv > 62.5 && iv < 65.0) good.push_back(iv);
        }
        std::sort(good.begin(), good.end());
      }
      most = std::max(most, edges.size());
      if (edges.size() < 30) {
        agreed += !ps;
        continue;
      }
      scored++;
      agreed += ps && ps->pulses == edges.size() &&
                std::fabs(ps->score - static_cast<float>(good.size()) / (edges.size() - 1)) < 1e-6f &&
                std::fabs(ps->T_us - (good.empty() ? 0 : good[good.size() / 2])) < 1e-9;
    }
    const bool ok = agreed == 67 && scored == 67;
    CHECK(ok);
    if (shown(ok))
      std::fprintf(stderr, "  acquisition by pulses, noise %.2f: as a sample at a time in %zu of 67 lengths (%zu scored), "
                   "%zu pulses at most\n", sd, agreed, scored, most);
  }
  for (const double fs : {10e6, 20e6, 25e6, 40e6}) {
    const double us = fs * 1e-6, T = line_us * us;
    const std::vector<float> buf = lines(fs, kAcqS, 2.0, 5);
    const std::optional<FoldLock> got = acquire_by_fold(buf, buf.size(), fs, +1, 0, &kNtsc, std::nullopt);
    const double last = T * std::floor(static_cast<double>(buf.size()) / T);  // the last hsync in the buffer
    const bool ok = got && got->std == &kNtsc && got->parts >= 7 && std::fabs(got->T / T - 1) < 1e-5 &&
                    std::fabs(got->edge - last) < 0.33 * us && std::fabs(got->tip - kTip) < 0.3f &&
                    std::fabs(got->blank - kBlank) < 0.3f;
    CHECK(ok);
    if (shown(ok)) {
      if (got)
        std::fprintf(stderr, "  acquisition by the fold at %.0f MS/s: %s, %d parts, line %.5f us (%.5f), the last hsync "
                     "%+.2f us off, tip %.2f blank %.2f\n", fs / 1e6, got->std->name, got->parts, got->T / us, line_us,
                     (got->edge - last) / us, got->tip, got->blank);
      else
        std::fprintf(stderr, "  acquisition by the fold at %.0f MS/s: nothing\n", fs / 1e6);
    }
  }
}

// Noisy or not goes by how much of the time (sync_noise.h): one noisy moment in ten is not noise; noisy most of
// the time is, after some thirty measurements at a fiftieth each; between the two limits it stays what it was;
// and it is clean again once it has been over the upper one for four fifths of the time.
static void noisy_by_how_much_of_the_time() {
  NoisyLatch l{12, 16};
  for (int i = 0; i < 300; i++) l.update(i % 10 == 0 ? 5.f : 30.f, 0.02f);
  CHECK(!l.noisy);
  int n = 0;
  while (!l.noisy && n < 1000) l.update(5.f, 0.02f), n++;
  CHECK(l.noisy && n > 20 && n < 40);
  for (int i = 0; i < 300; i++) l.update(14.f, 0.02f);
  CHECK(l.noisy);
  n = 0;
  while (l.noisy && n < 1000) l.update(30.f, 0.02f), n++;
  CHECK(!l.noisy && n > 60 && n < 100);
}

// The channel filter goes by the sync's noise with two measures of "lately" (channel_filter.h): in within a tenth
// of a second of a noisy sync, out only when the sync has been clean for about a second. A sync that is noisy for
// 0.2 s and clean for 0.3 s, over and over (a signal at the edge), keeps the filter in all through.
static void the_channel_filter_stays_through_a_wavering_sync() {
  ChannelFilter f(kFs);
  const double block = 65536 / kFs;
  auto feed = [&](float snr, double seconds) {
    for (double t = 0; t < seconds; t += block) f.steer({false, snr, kTip, kBlank, kBlank - kTip}, block);
  };
  feed(60, 0.5);
  CHECK(f.width() == 0);
  feed(15, 0.15);
  CHECK(f.width() > 0);  // in
  int out = 0;
  for (int i = 0; i < 8; i++) {
    feed(15, 0.2);
    feed(60, 0.3);
    if (f.width() == 0) out++;
  }
  CHECK(out == 0);
  feed(60, 0.5);
  CHECK(f.width() > 0);  // not yet
  feed(60, 1.0);
  CHECK(f.width() == 0);  // out, a second and a half after the sync turned clean for good
}

// A faded signal through a decoder with the switches o, once (whole: the clean signal's pictures). What came out, how
// many of its pictures begin where the clean signal's do, whether the last 8 are the clean signal's to a rounding, and
// whether the signal was kept all through: the lock never lost, one acquisition, no re-phase, every picture out and
// each in its place, the last 8 the clean signal's.
struct Kept {
  Watched w;
  size_t placed = 0;
  bool same = false, ok = false;
};
static Kept kept_through(const std::vector<Picture> &whole, const Signal &f, const DecoderOpts &o = DecoderOpts{}) {
  Kept k{watched(f, PictureOpts{}, nullptr, o, 18)};
  const DecoderStats &st = k.w.st;
  k.placed = in_place(whole, k.w.pics);
  k.same = same_pictures(whole, k.w.pics, 8, 3);
  k.ok = st.losses == 0 && st.acquisitions == 1 && st.rephases == 0 && k.w.pics.size() == whole.size() &&
         k.placed == k.w.pics.size() && k.same;
  return k;
}

// 0.4 s of a signal in which a line's own hsync is a matter of chance (noise through the sync path as large as
// half the sync is deep, or as large as all of it, and the sync half as deep as it was): the lock is not lost,
// every picture comes out and begins where the signal's does, and afterwards the pictures are the clean signal's
// again, to the pixel: no line and no field was slipped. Without the hold the lock goes, and pictures with it.
static void the_grid_is_held_through_a_fade() {
  const Signal s = moving_stripes(1.0);
  const std::vector<Picture> whole = frames_of(s, PictureOpts{});
  for (const float sd : {3.f, 6.f}) {
    const Signal f = faded(s, 0.3, 0.7, 0.5f, sd);
    const Kept k = kept_through(whole, f);
    const DecoderStats &st = k.w.st;
    const DecoderStats bare = decode(f, kNoHold);
    const bool ok = k.ok && st.holds >= 1 && !st.holding && bare.losses >= 1 && bare.frames + 5 <= whole.size();
    CHECK(ok);
    if (shown(ok))
      std::fprintf(stderr, "  a fade, noise %.0f MHz: %zu pictures of %zu, %zu in place, the last 8 the same %d; %llu holds, "
                   "%llu losses, %llu re-phases, %llu coasted; without the hold %llu pictures, %llu losses\n", sd,
                   k.w.pics.size(), whole.size(), k.placed, k.same, (unsigned long long)st.holds,
                   (unsigned long long)st.losses, (unsigned long long)st.rephases,
                   (unsigned long long)st.fields_coasted, (unsigned long long)bare.frames,
                   (unsigned long long)bare.losses);
  }
}

// Such a signal from the first sample: it is acquired, the fold holds its lines, and its fields are found by what
// their half lines are (the broad pulses do not show as one run under the threshold in that noise): nearly every
// picture comes out, in its place. Without the hold next to none does.
static void a_weak_signal_from_the_start() {
  const Signal s = moving_stripes(1.0);
  const std::vector<Picture> whole = frames_of(s, PictureOpts{});
  const Signal f = faded(s, 0, 1.0, 0.5f, 6.f);
  const Kept k = kept_through(whole, f);
  const DecoderStats &st = k.w.st;
  const DecoderStats bare = decode(f, kNoHold);
  const size_t got = k.w.pics.size();
  const bool ok = st.losses == 0 && st.holding && got + 8 >= whole.size() && k.placed + 2 >= got && bare.frames * 2 < got;
  CHECK(ok);
  if (shown(ok))
    std::fprintf(stderr, "  weak from the start: %zu pictures of %zu, %zu in place; %llu acquisitions, %llu losses, %llu "
                 "holds; without the hold %llu pictures\n", got, whole.size(), k.placed,
                 (unsigned long long)st.acquisitions, (unsigned long long)st.losses, (unsigned long long)st.holds,
                 (unsigned long long)bare.frames);
}

// No signal at all, only noise, for 0.2 s: the grid runs on at the line period, pictures of noise come out in
// their places, and when the signal is back so are its pictures, to the pixel. For 0.8 s, after a lock of 0.6 s:
// the lock is given up after as long as it had lasted, and found again when the signal is back.
static void nothing_for_a_moment_and_for_long() {
  const Signal s = moving_stripes(1.8);
  const std::vector<Picture> whole = frames_of(s, PictureOpts{});
  const Kept k = kept_through(whole, faded(s, 0.6, 0.8, 0.f, 6.f));
  const DecoderStats &st = k.w.st;
  const DecoderStats gone = decode(faded(s, 0.6, 1.4, 0.f, 6.f));
  CHECK(k.ok);
  CHECK(gone.losses == 1 && gone.acquisitions == 2 && !gone.acquiring && gone.lock_recent > 0.9f);
  if (shown(k.ok && gone.losses == 1))
    std::fprintf(stderr, "  nothing for 0.2 s: %zu pictures of %zu, %zu in place, the last 8 the same %d, %llu losses, %llu "
                 "re-phases; for 0.8 s: %llu losses, %llu acquisitions, lock %.2f\n", k.w.pics.size(), whole.size(),
                 k.placed, k.same, (unsigned long long)st.losses, (unsigned long long)st.rephases,
                 (unsigned long long)gone.losses, (unsigned long long)gone.acquisitions, gone.lock_recent);
}

// The signal gone altogether for a second, after 1.4 s of it, as when the transmitter is out of reach for a
// moment: the lines and the fields coast through the noise (nothing found in it moves them), the lock is kept,
// and when the signal is back so are its pictures, in their places, to the pixel. Without coasting the lock is
// given up after half a second and found again only after the signal is back: pictures are missing.
static void a_dropout_is_coasted_through() {
  const Signal s = moving_stripes(2.8);
  const std::vector<Picture> whole = frames_of(s, PictureOpts{});
  const Signal f = faded(s, 1.4, 2.4, 0.f, 6.f);
  const Kept k = kept_through(whole, f);
  const DecoderStats &st = k.w.st;
  const DecoderStats bare = decode(f, kNoCoast);
  const bool ok = k.ok && bare.losses == 1 && bare.acquisitions == 2 && bare.frames + 5 <= whole.size();
  CHECK(ok);
  if (shown(ok))
    std::fprintf(stderr, "  gone for 1 s: %zu pictures of %zu, %zu in place, the last 8 the same %d; %llu losses, %llu "
                 "re-phases, %llu coasted; without coasting %llu pictures, %llu losses, %llu acquisitions\n",
                 k.w.pics.size(), whole.size(), k.placed, k.same, (unsigned long long)st.losses,
                 (unsigned long long)st.rephases, (unsigned long long)st.fields_coasted,
                 (unsigned long long)bare.frames, (unsigned long long)bare.losses,
                 (unsigned long long)bare.acquisitions);
}

// The pictures of v begun from t0 s on, and before t1, as when they began, without their pixels (in_place).
static std::vector<Picture> begun(const std::vector<Picture> &v, double t0, double t1 = 1e9) {
  std::vector<Picture> out;
  for (const Picture &p : v)
    if (p.times.t_first >= kT0 + t0 && p.times.t_first < kT0 + t1) out.push_back(Picture{{}, p.times});
  return out;
}

// A block of samples missing from such a signal, as when the phone drops one: 30 lines and a part of a line. From
// there on the signal's lines are not where the grid has them, and its fields begin 30 lines early. The fold of
// the whole line shows where the hsync has gone, and the grid is put there; the pictures go on coming meanwhile,
// at the rhythm they had, and 0.2 s on they begin where the signal's do. Two ways for it to go: nothing like a
// pulse is left where the grid is (stripes, the signal 20 us early); or there is the dark edge of something in the
// picture there, which passes for a pulse (a bar 15 us into each line, the signal 15 us early), and the hsync,
// lower than anything in the picture, is the whole line's best pulse all the same.
static void a_block_missing_from_a_weak_signal() {
  struct Case {
    const char *name;
    Signal s;
    double us;
  };
  const Signal bar = video(1.6, on_the_grid, [](Signal &s, int64_t, double start) {
    s.put(start + 15 * kUs, start + 20 * kUs, 0.2f);
  });
  for (Case c : {Case{"stripes, 20 us early", moving_stripes(1.6), 20}, Case{"a dark bar where the grid is", bar, 15}}) {
    const size_t at = static_cast<size_t>(0.6 * kFs);
    c.s.d.erase(c.s.d.begin() + at, c.s.d.begin() + at + static_cast<size_t>(30 * kT + c.us * kUs));
    // (as a strong signal, its lines found again at once, no field is begun between the jump and the next
    // vertical sync found: the picture in hand at the jump comes out a field late)
    const std::vector<Picture> whole = frames_of(c.s, PictureOpts{}, nullptr, DecoderOpts{}, 300);
    const Signal f = faded(c.s, 0, 1.6, 0.5f, 6.f);
    const Watched w = watched(f, PictureOpts{}, nullptr, DecoderOpts{}, 18);
    const std::vector<Picture> &got = w.pics;
    const DecoderStats &st = w.st;
    const std::vector<Picture> after = begun(got, 0.8, 1.6);
    const size_t meanwhile = begun(got, 0.6, 0.8).size(), due = begun(whole, 0.8, 1.6).size(), placed = in_place(whole, after);
    const bool ok = st.losses == 0 && st.acquisitions == 1 && st.rephases >= 1 && st.rephases <= 2 && meanwhile >= 10 &&
                    after.size() + 1 >= due && placed + 1 >= after.size();
    CHECK(ok);
    if (shown(ok))
      std::fprintf(stderr, "  a block missing, %s: %llu re-phases, %llu losses; %zu pictures in the 0.2 s after it, then %zu "
                   "of %zu, %zu in place\n", c.name, (unsigned long long)st.rephases, (unsigned long long)st.losses,
                   meanwhile, after.size(), due, placed);
  }
}

// ---------------------------------------------------------------------------------------- colour in noise

// A wave of `cycles` cycles a line (on the samples' clock) added to the signal over [from_us, to_us) of the line
// that begins at start, as far as that lies inside the signal.
static void wave(Signal &s, double start, double from_us, double to_us, double cycles, double amp, double ph) {
  const double w = 2 * M_PI * cycles / kT;
  const int64_t a = std::max<int64_t>(0, std::llround(start + from_us * kUs));
  const int64_t b = std::min<int64_t>(static_cast<int64_t>(s.d.size()), std::llround(start + to_us * kUs));
  for (int64_t i = a; i < b; i++) s.d[i] += static_cast<float>(amp * std::cos(w * static_cast<double>(i) + ph));
}

// The grey picture in one colour: a burst on every picture line's back porch (40 IRE peak to peak, as the sync is
// deep) and a subcarrier across the picture, `hue` radians from the burst. NTSC: 227.5 cycles a line. more: what
// else is done to each picture line (video()'s damage).
static Signal coloured(double seconds, double hue,
                       const std::function<void(Signal &, int64_t, double)> &more = nullptr) {
  return video(seconds, on_the_grid, [&](Signal &s, int64_t line, double start) {
    wave(s, start, 5.3, 7.8, 227.5, 1.0, M_PI);
    wave(s, start, 9.4, 62.0, 227.5, 0.6, M_PI + hue);
    if (more) more(s, line, start);
  });
}

// What colour the middle of the last `back` pictures has on average: red and blue against green, 0..255.
static std::pair<double, double> tint(const std::vector<Picture> &v, size_t back) {
  double rg = 0, bg = 0, n = 0;
  for (size_t k = 1; k <= back && k <= v.size(); k++) {
    const std::vector<uint8_t> &px = v[v.size() - k].px;
    const size_t w = 720, h = px.size() / 4 / w;
    for (size_t y = h / 4; y < 3 * h / 4; y += 2)
      for (size_t x = w / 4; x < 3 * w / 4; x += 2) {
        const uint8_t *p = &px[4 * (y * w + x)];
        rg += p[0] - p[1];
        bg += p[2] - p[1];
        n++;
      }
  }
  return {rg / std::max(n, 1.0), bg / std::max(n, 1.0)};
}

// How noisy the sync is, is read where a line is flat. A clean signal in colour reads clean: its burst does not
// count (read on the porch alone it got through the sync path's low-pass enough to pass for noise: never more than
// 36 depths of sync to one of noise), and neither does a picture that begins bright 8.7 us after the sync's edge,
// as one camera's does, nor a sync tip that is not flat on a quarter of the lines. The front end's channel filter
// and the colour go by this number.
// In those three the flat tips say so, whatever the porch reads. With a ripple on every tip the porch alone has to:
// its burst and the early picture still leave the reading over 36, where the channel filter stays out. (The porch
// read sample by sample, not in pairs, gave 32 there; read as far as 8.8 us, 10; as it is, 47.)
static void a_clean_signal_reads_clean() {
  // the picture from 8.7 us on, bright; a ripple of 0.9 MHz on the sync tip
  const auto early = [](Signal &s, double start) { s.put(start + 8.7 * kUs, start + 9.4 * kUs, kGrey + 1.5f); };
  const auto ripple = [](Signal &s, double start) { wave(s, start, 0.5, 4.2, 0.9e6 * kT / kFs, 0.15 * (kBlank - kTip), 0); };
  const DecoderStats a = decode(coloured(1.0, 1.0));
  const DecoderStats b = decode(coloured(1.0, 1.0, [&](Signal &s, int64_t, double start) { early(s, start); }));
  const DecoderStats c = decode(coloured(1.0, 1.0, [&](Signal &s, int64_t line, double start) {
    if (line % 4 == 0) ripple(s, start);
  }));
  const DecoderStats d = decode(coloured(1.0, 1.0, [&](Signal &s, int64_t, double start) {
    early(s, start);
    ripple(s, start);
  }));
  const bool ok = a.sync_snr > 60 && b.sync_snr > 60 && c.sync_snr > 60 && d.sync_snr > 36 &&
                  a.losses + b.losses + c.losses + d.losses == 0 && a.colour && b.colour && c.colour && d.colour;
  CHECK(ok);
  if (shown(ok))
    std::fprintf(stderr, "  sync snr of a clean signal in colour %.0f, with a bright picture from 8.7 us %.0f, with a "
                 "ripple on a quarter of the sync tips %.0f, on all of them and with that picture %.0f\n", a.sync_snr,
                 b.sync_snr, c.sync_snr, d.sync_snr);
}

// A moderately noisy signal's colour is still taken line by line, and drawn calm, the more the noisier its sync
// (BurstLock::calm): as it comes while the sync's snr is not known and at 50 and over, three tenths of each line's
// own down the field and 2 cells either side along it at 30 and under, half way there at 40. By the snr of the
// last ten judgements or so: one noisy one does not blur a clean signal's colour. NTSC only.
static void a_moderately_noisy_signal_has_calm_colour() {
  const auto at = [](std::initializer_list<float> snrs, bool pal = false) {
    BurstLock b(true);
    b.set_std(pal);
    for (const float snr : snrs) b.sync_snr(snr);
    return b.calm();
  };
  const Calm unknown = at({}), clean = at({57}), mid = at({40}), most = at({30}), under = at({20});
  CHECK(unknown.share == 0 && clean.share == 0);
  CHECK(std::fabs(mid.share - 0.65f) < 1e-3f && mid.cells == 1);
  CHECK(std::fabs(most.share - 0.3f) < 1e-3f && most.cells == 2);
  CHECK(under.share == most.share && under.cells == most.cells);
  CHECK(at({57, 30}).share == 0 && at({57, 30, 30, 30, 30}).share > 0.5f);
  CHECK(at({30}, true).share == 0);
}

// A noisy signal keeps its colour. One line's burst is mostly noise then, and the decoder used to show no colour
// (with the hold), or bands of wrong colour (without): now the bursts are averaged over many lines, and the
// picture's colour is the clean signal's: the same hue, and the paler the larger the noise (a tenth of the clean
// signal's saturation where the noise through the colour path is some three times the burst). A noisy signal
// without a burst gets no colour from its noise.
static void a_noisy_signal_keeps_its_colour() {
  for (const double hue : {0.6, 2.4, 4.4}) {
    const Signal s = coloured(1.0, hue);
    const std::vector<Picture> whole = frames_of(s, PictureOpts{});
    const auto [r0, b0] = tint(whole, 8);
    const double size0 = std::hypot(r0, b0);
    double left[2] = {};
    bool ok = clean().colour == false && size0 > 20;
    int i = 0;
    for (const float sd : {1.5f, 3.f}) {
      const Signal f = faded(s, 0, 1.0, 0.5f, sd);
      const Watched w = watched(f, PictureOpts{}, nullptr, DecoderOpts{}, 18);
      const std::vector<Picture> &got = w.pics;
      const DecoderStats &st = w.st;
      const auto [r1, b1] = tint(got, 16);
      const double turn = std::fabs(std::remainder(std::atan2(b1, r1) - std::atan2(b0, r0), 2 * M_PI));
      left[i] = std::hypot(r1, b1) / std::max(size0, 1e-9);
      const bool one = st.colour && got.size() + 2 >= whole.size() && turn < 0.3;
      ok = ok && one;
      if (shown(one))
        std::fprintf(stderr, "  colour in noise %.1f MHz, hue %.1f: clean red-green %+.0f blue-green %+.0f; noisy %+.0f %+.0f "
                     "(%.0f %% of the size, %.2f rad off), colour %s, %zu pictures of %zu\n", sd, hue, r0, b0, r1, b1,
                     100 * left[i], turn, st.colour ? "on" : "off", got.size(), whole.size());
      i++;
    }
    CHECK(ok);
    CHECK(left[0] < 1.1 && left[0] > left[1] && left[1] > 0.05);
  }
  const DecoderStats grey = decode(faded(video(1.0, on_the_grid, nullptr), 0, 1.0, 0.5f, 3.f));
  CHECK(!grey.colour && grey.holding);
}

// ---------------------------------------------------------------------------------------- the channel filter

// The signal on its carrier, as the adapter gives it: FM with the discriminator's output as its frequency, the
// carrier `above` MHz over the stream's middle, and white noise `cnr_db` under the carrier (in the whole stream).
// (the signal's levels here are the test signal's: sync tip at -2 MHz, white near +4)
static std::vector<cf> on_a_carrier(const Signal &s, double cnr_db, double above) {
  std::vector<cf> x(s.d.size());
  Noise noise{0x2545f4914f6cdd1dull};
  const double sd = cnr_db > 90 ? 0 : std::sqrt(0.5 / std::pow(10, cnr_db / 10));
  double ph = 0;
  for (size_t i = 0; i < x.size(); i++) {
    ph = std::remainder(ph + 2 * M_PI * (s.d[i] + above) * 1e6 / kFs, 2 * M_PI);
    const auto [nr, ni] = noise.normal2(sd);
    x[i] = cf(static_cast<float>(std::cos(ph) + nr), static_cast<float>(std::sin(ph) + ni));
  }
  return x;
}

// The stream through a whole front end (the discriminator too), the carrier `above` MHz over its middle
static Watched watch(const std::vector<cf> &x, double above, const DecoderOpts &o = DecoderOpts{}, PictureOpts p = {}) {
  Watched w;
  FrontEnd fe(kFs, above * 1e6, [&](const Frame &f) {
    if (!f.finished()) return;
    const size_t bytes = static_cast<size_t>(f.width) * f.height * 4;
    w.pics.push_back(Picture{std::vector<uint8_t>(f.data, f.data + bytes), f.times});
  }, o, p);
  std::vector<float> d;
  for (size_t at = 0; at < x.size(); at += 4096) {
    const size_t n = std::min<size_t>(4096, x.size() - at);
    fe.demod(x.data() + at, n, d);
    fe.decode(d, kT0 + static_cast<double>(at + n - 1) / kFs);
    w.widest = std::max(w.widest, fe.stats().filter_mhz);
  }
  w.st = fe.stats();
  return w;
}

// A clean signal never has the filter in, and its pictures are the ones a front end without the filter draws (the
// stream only comes 11 samples later). A noisy one has it in within a tenth of a second, as wide as six of the
// transmitter's sync depths, not retuned over and over, with the decoder's levels where they were, and more of
// the lines find their hsync than without it. From the first sample too, when the signal has never been better:
// the filter is put by a weak signal's own shrunken levels, and does not run off with them.
static void a_noisy_signal_gets_a_channel_filter() {
  DecoderOpts none;
  none.channel_filter = false;
  const Signal s = moving_stripes(0.8);
  const double above = 1.5;
  {
    const std::vector<cf> x = on_a_carrier(s, 99, above);
    const Watched with = watch(x, above), without = watch(x, above, none);
    const bool ok = with.widest == 0 && with.st.filter_changes == 0 && with.st.losses == 0 &&
                    with.pics.size() == without.pics.size() && same_pictures(with.pics, without.pics, 20, 3);
    CHECK(ok);
    if (shown(ok))
      std::fprintf(stderr, "  clean: filter %.0f MHz at its widest, %llu changes, %zu pictures (without: %zu), sync snr "
                   "%.0f\n", with.widest, (unsigned long long)with.st.filter_changes, with.pics.size(),
                   without.pics.size(), with.st.sync_snr);
  }
  for (const double cnr : {6.0, 3.0}) {
    // clean for 0.25 s, then the noise; and the noise from the start
    for (const bool from_start : {false, true}) {
      std::vector<cf> x = on_a_carrier(s, cnr, above);
      if (!from_start) {
        const std::vector<cf> clean = on_a_carrier(s, 99, above);
        std::copy(clean.begin(), clean.begin() + static_cast<long>(0.25 * kFs), x.begin());
      }
      const Watched with = watch(x, above), without = watch(x, above, none);
      const float depth = kBlank - kTip;
      const bool ok = with.st.filter_mhz >= 7 && with.st.filter_mhz <= 13 && with.st.filter_changes <= 4 &&
                      with.st.losses == 0 && with.st.lines_locked > without.st.lines_locked &&
                      std::fabs(with.st.tip - without.st.tip) < 0.25f * depth &&
                      std::fabs(with.st.blank - without.st.blank) < 0.25f * depth &&
                      with.pics.size() + 3 >= without.pics.size();
      CHECK(ok);
      if (shown(ok))
        std::fprintf(stderr, "  carrier %.0f dB over the noise%s: filter %.0f MHz, %llu changes, lines locked %llu "
                     "(without: %llu), tip %.2f blank %.2f (without: %.2f %.2f), sync snr %.1f (without: %.1f), %zu "
                     "pictures (without: %zu), %llu losses\n", cnr, from_start ? " from the start" : "",
                     with.st.filter_mhz, (unsigned long long)with.st.filter_changes,
                     (unsigned long long)with.st.lines_locked, (unsigned long long)without.st.lines_locked,
                     with.st.tip, with.st.blank, without.st.tip, without.st.blank, with.st.sync_snr,
                     without.st.sync_snr, with.pics.size(), without.pics.size(), (unsigned long long)with.st.losses);
    }
  }
}

// ---------------------------------------------------------------------------------------- the colour behind it

// What the channel filter takes of a colour (filter_colour.h), measured here on the filter itself: a carrier at one
// level with a small wobble at the subcarrier's rate, through the filter and a discriminator, against the same
// without the filter. FilterColour::gain is one over that to 3 %, for both standards' subcarriers, a narrow filter
// and a wide one, at every level from the sync tip to white. And what is taken is not the same at every level, or
// there would be nothing to even out. With the filter out there is not.
static void the_filter_takes_of_a_colour_by_its_brightness() {
  // how much of the wobble is left: level and centre in MHz above the tuned carrier, fsc in Hz
  const auto left_of = [](ChannelFilter &f, float centre, double level, double fsc) {
    constexpr int n = 4096, H = ChannelFilter::kHistory;
    std::vector<float> r(n + H), q(n + H);  // (mixed as demod() mixes: the filter's middle at 0)
    const double w = 2 * M_PI * fsc / kFs;
    double ph = 0;
    for (int i = 0; i < n; i++) {
      ph += 2 * M_PI * (level - centre + 0.3 * std::cos(w * i)) * 1e6 / kFs;
      r[H + i] = static_cast<float>(std::cos(ph));
      q[H + i] = static_cast<float>(std::sin(ph));
    }
    // the wobble's size in what a discriminator makes of n samples (the first 64 left out: the filter fills)
    const auto size = [&](const float *yr, const float *yi) {
      std::vector<double> d;
      double mean = 0;
      for (int i = 65; i < n; i++) {
        d.push_back(std::atan2(yi[i] * yr[i - 1] - yr[i] * yi[i - 1], yr[i] * yr[i - 1] + yi[i] * yi[i - 1]));
        mean += d.back();
      }
      mean /= static_cast<double>(d.size());
      std::complex<double> acc = 0;
      for (size_t i = 0; i < d.size(); i++) acc += (d[i] - mean) * std::polar(1.0, -w * static_cast<double>(i));
      return std::abs(acc);
    };
    const double plain = size(r.data() + H, q.data() + H);
    const ChannelFilter::Stream s = f.run(r.data(), q.data(), n);
    return size(s.r, s.q) / plain;
  };
  for (const VideoStd *std_ : {&kNtsc, &kPal})
    for (const float depth : {1.3f, 2.0f}) {
      // a noisy sync brings the filter in: six sync depths wide, its middle 1.75 depths above the tip (here 0.5)
      ChannelFilter f(kFs);
      const float tip = 0.5f - 1.75f * depth;
      for (int i = 0; i < 100; i++) f.steer({false, 15, tip, tip + depth, depth}, 65536 / kFs);
      f.retune();
      const ChannelFilter::Shape shape = f.in_use();
      FilterColour colour(kFs);
      colour.set_std(*std_);
      colour.set_filter(shape);
      double least = 1e9, most = 0, worst = 0;
      for (int k = 0; k <= 14; k++) {  // tip .. white, 3.5 depths above it
        const float level = tip + 0.25f * depth * static_cast<float>(k);
        const double left = left_of(f, shape.centre, level, std_->fsc);
        least = std::min(least, left);
        most = std::max(most, left);
        worst = std::max(worst, std::fabs(left * colour.gain(level) - 1));
      }
      const bool ok = shape.width == std::round(6 * depth) && shape.centre == 0.5f && colour.on() && worst < 0.03 &&
                      most > 1.1 * least;
      CHECK(ok);
      if (shown(ok))
        std::fprintf(stderr, "  %s, filter %.0f MHz wide at %+.2f MHz: %.2f to %.2f of a colour left between tip and "
                     "white, the gain off by %.1f %% at worst\n", std_->name, shape.width, shape.centre, least, most,
                     100 * worst);
    }
  FilterColour none(kFs);
  none.set_std(kNtsc);
  none.set_filter({});
  CHECK(!none.on());
}

// ... and in the picture: the grey picture in one pale colour, once dark and once bright, on a carrier through a
// whole front end. The signal is clean, so the filter is held in (DecoderOpts::channel_filter_in). As the filter
// leaves the colour, the bright picture's is a seventh and more paler than the dark one's. Evened out the two are
// alike to 3 %, and as large as without the filter to 5 %. The hue stays where it was all through. Both ways a
// line is drawn: by the line drawer (the comb filter off) and by the whole-line comb (on).
static void the_colour_is_evened_out_behind_the_filter() {
  struct Seen {
    double size, hue;  // of the picture's colour: red and blue against green, as tint() has them
    DecoderStats st;
  };
  const auto seen = [](float level, const DecoderOpts &o, bool comb) {
    const Signal s = video(0.6, on_the_grid, [&](Signal &sig, int64_t, double start) {
      sig.put(start + 9.4 * kUs, start + 62.0 * kUs, level);
      wave(sig, start, 5.3, 7.8, 227.5, 1.0, M_PI);
      wave(sig, start, 9.4, 62.0, 227.5, 0.3, M_PI + 1.0);
    });
    const double above = 1.5;
    PictureOpts pic;
    pic.comb = comb;
    const Watched w = watch(on_a_carrier(s, 99, above), above, o, pic);
    const auto [rg, bg] = tint(w.pics, 8);
    return Seen{std::hypot(rg, bg), std::atan2(bg, rg), w.st};
  };
  constexpr DecoderOpts kOut{}, kLeft{.filter_colour = false, .channel_filter_in = true},
      kEvened{.channel_filter_in = true};
  constexpr float kDark = 0.75f, kBright = 4.0f;  // (blanking at 0, white at 5)
  for (const bool comb : {false, true}) {
    const Seen out_d = seen(kDark, kOut, comb), out_b = seen(kBright, kOut, comb);
    const Seen left_d = seen(kDark, kLeft, comb), left_b = seen(kBright, kLeft, comb);
    const Seen even_d = seen(kDark, kEvened, comb), even_b = seen(kBright, kEvened, comb);
    const auto near = [](double a, double b, double by) { return std::fabs(a / b - 1) < by; };
    const bool filters = out_d.st.filter_mhz == 0 && out_b.st.filter_mhz == 0 && left_d.st.filter_mhz == 12 &&
                         left_b.st.filter_mhz == 12 && even_d.st.filter_mhz == 12 && even_b.st.filter_mhz == 12;
    bool colour = true, hue = true;
    for (const Seen *s : {&out_d, &out_b, &left_d, &left_b, &even_d, &even_b}) {
      colour &= s->st.colour && s->st.losses == 0 && s->size > 10;
      hue &= std::fabs(s->hue - out_d.hue) < 0.08;
    }
    const bool ok = filters && colour && hue && near(out_b.size, out_d.size, 0.03) &&
                    left_b.size < 0.86 * left_d.size && near(even_b.size, even_d.size, 0.03) &&
                    near(even_d.size, out_d.size, 0.05) && near(even_b.size, out_b.size, 0.05);
    CHECK(ok);
    if (shown(ok))
      std::fprintf(stderr, "  comb filter %s: the colour's size, dark and bright: without the filter %.1f %.1f, behind "
                   "it as it leaves them %.1f %.1f, evened out %.1f %.1f (hues %.2f %.2f, %.2f %.2f, %.2f %.2f; filter "
                   "%.0f MHz)\n", comb ? "on" : "off", out_d.size, out_b.size, left_d.size, left_b.size, even_d.size,
                   even_b.size, out_d.hue, out_b.hue, left_d.hue, left_b.hue, even_d.hue, even_b.hue,
                   even_d.st.filter_mhz);
  }
}

// ---------------------------------------------------------------------------------------- a signal upside down

// A transmitter with inverted video sends the signal upside down: the sync at the high-frequency end. Here that is
// the stream turned over (every sample's Q negated: every frequency becomes its negative, the noise's with it): the
// same signal with the same noise the other way up, of which the decoder has to make the same pictures, every one,
// to a level of any byte (a rounding: the burst's reference is half a turn round). The decoder is tuned 1 MHz under
// the carrier, so that neither blanking nor the middle of the signal's swing is at 0 (where the two sides of 0
// cannot be told apart):
//  - a clean signal in colour, drawn by the line drawer (the comb filter off) and by the whole-line comb (on). The
//    comb took its lines against blanking on the wrong side of 0, and the picture was darker by twice blanking's
//    distance from 0: most of it black;
//  - a noisy one, with the channel filter in, and its middle where the signal's is: at minus the upright one's. It
//    was put on the upright one's side, off by twice the middle's distance from the carrier.
// (The levels are kept the signal's right way up, sync_levels.h: what works in the stream has to turn them back.)
static void a_signal_upside_down_is_the_same_picture() {
  const auto over = [](std::vector<cf> x) {
    for (cf &v : x) v = std::conj(v);
    return x;
  };
  const double above = 1.5, tuned = above - 1.0;  // the carrier, and where the decoder is tuned (MHz over the middle)
  {
    const std::vector<cf> up = on_a_carrier(coloured(0.6, 1.0), 99, above), down = over(up);
    for (const bool comb : {false, true}) {
      PictureOpts pic;
      pic.comb = comb;
      const Watched u = watch(up, tuned, {}, pic), d = watch(down, -tuned, {}, pic);
      const auto [rg, bg] = tint(d.pics, 8);
      const bool ok = u.st.sign > 0 && d.st.sign < 0 && std::fabs(d.st.blank - 1.f) < 0.05f && u.st.colour &&
                      d.st.colour && d.st.losses == 0 && std::hypot(rg, bg) > 10 && same_pictures(u.pics, d.pics, 0, 1);
      CHECK(ok);
      if (shown(ok))
        std::fprintf(stderr, "  upside down, comb filter %s: sign %+.0f (upright %+.0f), tip %.2f blank %.2f, %zu "
                     "pictures (upright %zu), the same: %s\n", comb ? "on" : "off", d.st.sign, u.st.sign, d.st.tip,
                     d.st.blank, d.pics.size(), u.pics.size(), same_pictures(u.pics, d.pics, 0, 1) ? "yes" : "no");
    }
  }
  {
    const std::vector<cf> up = on_a_carrier(moving_stripes(0.8), 6, above), down = over(up);
    const Watched u = watch(up, tuned), d = watch(down, -tuned);
    const bool ok = u.st.sign > 0 && d.st.sign < 0 && u.st.filter_mhz >= 7 && d.st.filter_mhz == u.st.filter_mhz &&
                    d.st.lines_locked == u.st.lines_locked && d.st.losses == u.st.losses &&
                    same_pictures(u.pics, d.pics, 0, 1);
    CHECK(ok);
    if (shown(ok))
      std::fprintf(stderr, "  upside down, carrier 6 dB over the noise: filter %.0f MHz (upright %.0f), lines locked "
                   "%llu (upright %llu), %zu pictures (upright %zu), the same: %s\n", d.st.filter_mhz, u.st.filter_mhz,
                   (unsigned long long)d.st.lines_locked, (unsigned long long)u.st.lines_locked, d.pics.size(),
                   u.pics.size(), same_pictures(u.pics, d.pics, 0, 1) ? "yes" : "no");
  }
  // ... and the filter's middle by itself: 1.75 sync depths above the tip for an upright signal, at minus that
  // for one upside down
  for (const float sign : {+1.f, -1.f}) {
    ChannelFilter f(kFs);
    for (int i = 0; i < 100; i++) f.steer({false, 15, -1.f, 1.f, 2.f, sign}, 65536 / kFs);
    f.retune();
    CHECK(f.in_use().width == 12 && f.in_use().centre == sign * 2.5f);
  }
}

// ... and a signal acquired upside down that is the right way up after it. A VTX that was just powering up passed
// acquisition with its sync at the wrong end (2026-12-06: "sync high end ... score 0.44"); once its picture was
// there, the grid found the picture's bright parts for pulses, re-phased from one to the next, and the lock was never
// given up: a grey flicker until the channel was changed. Here the first 0.1 s of a clean signal in colour are
// upside down (acquired as such, rightly), and the rest upright: the decoder sees that it is plainly the other way up
// now (UpsideDown, acquire.h), acquires it again within a few tenths of a second, and from half a second on every
// picture is there, in its place, the last 8 the upright signal's to a rounding.
static void acquired_upside_down_then_upright() {
  const double above = 1.5, tuned = above - 1.0;  // as above
  const Signal s = coloured(1.2, 1.0);
  Signal f = s;
  for (size_t i = 0; i < static_cast<size_t>(0.1 * kFs); i++) f.d[i] = -f.d[i];
  const Watched up = watch(on_a_carrier(s, 99, above), tuned), w = watch(on_a_carrier(f, 99, above), tuned);
  const DecoderStats &st = w.st;
  const std::vector<Picture> after = begun(w.pics, 0.5);
  const size_t due = begun(up.pics, 0.5).size(), placed = in_place(up.pics, after);
  const bool ok = st.losses == 1 && st.acquisitions == 2 && st.sign > 0 && st.colour && st.lock_recent > 0.9f &&
                  after.size() == due && placed == due && same_pictures(up.pics, w.pics, 8, 3);
  CHECK(ok);
  if (shown(ok))
    std::fprintf(stderr, "  acquired upside down, then upright: %llu losses, %llu acquisitions, sign %+.0f, lock %.2f; "
                 "%zu pictures in all (upright %zu), from 0.5 s %zu of %zu, %zu in place, the last 8 the same: %s\n",
                 (unsigned long long)st.losses, (unsigned long long)st.acquisitions, st.sign, st.lock_recent,
                 w.pics.size(), up.pics.size(), after.size(), due, placed,
                 same_pictures(up.pics, w.pics, 8, 3) ? "yes" : "no");
}

// Every case, in the order they are run in (cases.h; ctest has an entry for each: native/CMakeLists.txt).
static const TestCase kCases[] = {
    KP_CASE(the_fold_finds_the_hsync),
    KP_CASE(acquisition_by_pulses_and_by_fold),
    KP_CASE(noisy_by_how_much_of_the_time),
    KP_CASE(the_channel_filter_stays_through_a_wavering_sync),
    KP_CASE(the_grid_is_held_through_a_fade),
    KP_CASE(a_weak_signal_from_the_start),
    KP_CASE(nothing_for_a_moment_and_for_long),
    KP_CASE(a_dropout_is_coasted_through),
    KP_CASE(a_block_missing_from_a_weak_signal),
    KP_CASE(a_clean_signal_reads_clean),
    KP_CASE(a_moderately_noisy_signal_has_calm_colour),
    KP_CASE(a_noisy_signal_keeps_its_colour),
    KP_CASE(a_noisy_signal_gets_a_channel_filter),
    KP_CASE(the_filter_takes_of_a_colour_by_its_brightness),
    KP_CASE(the_colour_is_evened_out_behind_the_filter),
    KP_CASE(a_signal_upside_down_is_the_same_picture),
    KP_CASE(acquired_upside_down_then_upright),
};

int main(int argc, char **argv) {
  if (std::getenv("KP_TEST_DEBUG")) set_log_debug(true);
  run_cases(kCases, argc, argv);
  std::printf("%d checks, %d failed\n", g_checks, g_failed);
  return g_failed ? 1 : 0;
}
