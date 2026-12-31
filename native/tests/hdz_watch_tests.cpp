// kp_hdz_watch_tests: one HDZero watch's decoder (radio/hdz_watch.h) as the radio runs it, on the synthetic
// transmitter (tools/hdz_tx.h): the adapter's banks in at the adapter's pace, pictures out of its threads (ctest:
// "hdz_watch"). Built with the radio only: it packs the samples as the adapter's stream has them (wifi-sdr
// stream88xx.h).
//
// A watch that falls behind loses blocks, and each costs it the frame under way. Built plain, it keeps the adapter's
// pace; under the sanitizers its threads are at their limit (the front end with two antennas) and fall behind whenever
// the computer is busy with anything else, so a bank waits while the watch is behind (play): what comes does not
// depend on the computer's speed. The bounds are loose all the same (a third of what was sent): what kp_hdz_tests
// checks of the decoder itself is exact.
//
//   kp_hdz_watch_tests          every case; exits 1 if any fails
//   kp_hdz_watch_tests -v       ... with each watch's numbers
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <functional>
#include <optional>
#include <sstream>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>

#include "hdz_tx.h"
#include "hdz_watch.h"
#include "osd_draw.h"
#include "stream88xx.h"

using namespace kp;

static int g_checks = 0, g_failed = 0;
static bool g_verbose = false;
#define CHECK(c)                                                                  \
  do {                                                                            \
    g_checks++;                                                                   \
    if (!(c)) {                                                                   \
      g_failed++;                                                                 \
      std::fprintf(stderr, "%s:%d: CHECK failed: %s\n", __FILE__, __LINE__, #c);  \
    }                                                                             \
  } while (0)

constexpr size_t kBank = wsdr::Stream8822b::kBankSamples;
// of the transmitter: 18 frames (27 at 90 fps, 9 at 30); R4 on 5770 MHz
constexpr double kSeconds = 0.3, kOffsetHz = 1e6;

using Banks = std::vector<std::vector<uint8_t>>;

// The transmitter on both antennas (B at 0.8 of A) as the adapter's banks: 64-bit words, path A's 12-bit I and Q in
// the low 24 bits, path B's in the next 24 (kDmaBothPaths). In the VTX mode `mode`; status: the mode its data
// link says it is in (hdztx::Options::status; -1: no data link), and ratio its camera's shape (Options::ratio).
// `seconds` of it, and of those `missing.pairs` samples after `missing.after_s` that are in no bank (they never reach
// the watch). At snr_db over the noise, and B's noise b_noise_db over A's.
struct Missing {
  double after_s = 0;
  size_t pairs = 0;  // (fewer than a bank)
};
static Banks banks_of_the_vtx(const hdz::Mode &mode = hdz::k720p60, int status = -1, int ratio = 0xAA,
                              double seconds = kSeconds, Missing missing = {}, double snr_db = 30, int osd_char = 0,
                              double b_noise_db = 0) {
  hdztx::Options o;
  o.mode = &mode;
  o.status = status;
  o.ratio = ratio;
  o.osd_char = osd_char;
  o.offset_hz = kOffsetHz;
  o.snr_db = snr_db;
  o.b_gain = 0.8;
  o.b_noise_db = b_noise_db;
  o.dc_notch_hz = hdz::kDcCornerHz;  // through the adapter's DC filter, as its banks are (the watch takes it out)
  hdztx::Transmitter tx(o);
  std::vector<int16_t> a(2 * kBank), b(2 * kBank);
  Banks out;
  const auto field = [](int16_t v) { return static_cast<uint64_t>(v / 16) & 0xFFF; };  // (the value x 16 -> 12 bits)
  for (size_t done = 0; done < static_cast<size_t>(seconds * hdztx::kFs); done += kBank) {
    if (missing.pairs && done >= static_cast<size_t>(missing.after_s * hdztx::kFs)) {
      tx.next(a.data(), b.data(), missing.pairs);
      missing.pairs = 0;
    }
    tx.next(a.data(), b.data(), kBank);
    std::vector<uint8_t> bank(8 * kBank);
    for (size_t i = 0; i < kBank; i++) {
      const uint64_t w = field(a[2 * i]) | field(a[2 * i + 1]) << 12 | field(b[2 * i]) << 24 | field(b[2 * i + 1]) << 36;
      std::memcpy(bank.data() + 8 * i, &w, 8);
    }
    out.push_back(std::move(bank));
  }
  return out;
}

// What a play gave: the watch's level readings (how many, and the last), and how long its banks waited for it, s.
struct Played {
  int levels = 0;
  double level = 0, waited_s = 0;
};

// The banks into a watch, `rounds` times over (the stream jumps where they start again, as a restarted stream does,
// and the decoder locks again), at the adapter's pace.
//
// A bank waits while the watch is behind: 64 blocks (13 ms) for its front end or batches for its equalizer, or, with
// wait_for_decoder, anything for its decoder (a strip that waits there takes in the next: fewer, larger strips). It
// then loses none to a full queue, where a front end slower than the adapter loses a block each time its queue is
// full, and with it the frame under way (under the address sanitizer: 15 % of the blocks lost, half the frames).
// After a wait the pace is the adapter's again. A watch that keeps up seldom waits (built plain: a few banks a watch,
// while the decoder finishes the frame before, 4 ms at most). A wait of 2 s is a play's last: a watch that stands
// still fails the checks, it does not hang them.
// on_the_way: what becomes of a bank (counted on through the rounds) on its way to the watch. Lost, it never reaches
// it, and the bank after it goes with how many were (HdzWatch::bank's `missing`, as the radio counts them: BankOrder).
// Or it comes with holes: quarters lost, zeros in their place as the stream hands such a bank on, and the watch told
// which (BankHoles).
struct OnTheWay {
  bool lost = false;
  BankHoles holes = {};
};
static Played play(HdzWatch &watch, const Banks &banks, int rounds, bool wait_for_decoder = true,
                   const std::function<OnTheWay(size_t)> &on_the_way = nullptr) {
  using Clock = std::chrono::steady_clock;
  const auto behind = [&] {
    const HdzWatch::Queued q = watch.queued();
    return q.blocks >= 64 || q.batches >= 64 || (wait_for_decoder && q.frames > 0);
  };
  Played played;
  HdzLevel level;  // the banks' level, a stretch at a time, as the gain reads it
  const auto t0 = Clock::now();
  Clock::duration waited{};
  bool waits = true;  // until a wait of 2 s was not enough
  size_t n = 0;
  uint64_t missing = 0;  // banks left out since the last one given
  for (int r = 0; r < rounds; r++)
    for (const auto &bank : banks) {
      std::this_thread::sleep_until(t0 + waited + std::chrono::duration<double>(double(n++) * kBank / hdztx::kFs));
      if (waits && behind()) {
        const auto tw = Clock::now();
        do {
          std::this_thread::sleep_for(std::chrono::microseconds(200));
          waits = Clock::now() - tw < std::chrono::seconds(2);
        } while (waits && behind());
        waited += Clock::now() - tw;
      }
      const OnTheWay way = on_the_way ? on_the_way(n - 1) : OnTheWay{};
      if (way.lost) {
        missing++;
        continue;
      }
      const double now = std::chrono::duration<double>(Clock::now().time_since_epoch()).count();
      std::vector<uint8_t> holed;
      if (way.holes) holed = bank, way.holes.zero(holed.data());
      level.add(watch.bank(way.holes ? holed : bank, now, std::exchange(missing, 0), way.holes));
      if (const std::optional<HdzLevel::Read> lv = level.stretch(40e6)) played.levels++, played.level = lv->rms();
    }
  played.waited_s = std::chrono::duration<double>(waited).count();
  return played;
}

// The banks into a watch twice over, as play(watch, banks, 2) gives them, and how many pictures it had finished when
// they started again (`finished`, which its sink counts): those of the first time through, but for the last one or
// two while its threads still have them. Up to there two watches of the same banks give the same pictures, strips or
// not. Where the banks start again the decoder locks again, and how depends on its threads' timing: with any cells
// wrong (from noise, or the few near the DC that the adapter's filter, taken out, leaves) the pictures after that may
// differ from one watch to the next. The decoder's own test compares strips with whole frames through fades and lost
// banks, single-threaded (kp_hdz_hide_tests strips_give_the_whole_frames_pictures).
struct TwicePlayed {
  size_t first = 0;     // pictures finished when the banks started again
  double waited_s = 0;  // the banks, for the watch (play), both times
};
static TwicePlayed play_twice(HdzWatch &watch, const Banks &banks, const std::atomic<size_t> &finished) {
  TwicePlayed p;
  p.waited_s = play(watch, banks, 1).waited_s;
  p.first = finished;
  p.waited_s += play(watch, banks, 1).waited_s;
  return p;
}

// A watch of the banks, `rounds` times over, at the adapter's pace: its pictures, its level readings, what it says
// of itself. The banks are of a VTX in `mode`, whose picture is shown at `aspect` ("4:3", "16:9": the mode's own, or
// in 720p60 and 960x720p60 the camera's as the VTX's data link gives it; nullptr: not known, there being no data link).
static void a_watch(const Banks &banks, Diversity antennas, int rounds, const hdz::Mode &mode = hdz::k720p60,
                    const char *aspect = nullptr) {
  HdzWatch::Settings settings;
  std::atomic<int> frames{0}, wrong{0};
  Played played;
  HdzWatch::Status st;
  {
    HdzWatch watch({kOffsetHz, antennas, true, mode.band}, settings, [&](const Frame &f) {
      // a whole picture of the test card, of the mode's size: its first bar is 75 % grey
      const bool card = f.width == mode.w && f.height == mode.h && f.y0 == 0 && f.y1 == mode.h &&
                        std::abs(f.data[(100 * mode.w + 60) * 4] - 191) <= 8 && f.times.t_first < f.times.t_last;
      frames++;
      if (!card) wrong++;
    });
    played = play(watch, banks, rounds);
    std::this_thread::sleep_for(std::chrono::milliseconds(100));  // what is still on its way through the threads
    st = watch.status();
    CHECK(watch.lost() == st.dropped_fe + st.dropped_eq + st.dropped_decode);
  }  // the watch ends here, and its threads with it
  const int ended_with = frames;
  std::this_thread::sleep_for(std::chrono::milliseconds(50));
  CHECK(frames == ended_with);  // nothing of it comes after it
  const int sent = static_cast<int>(rounds * kSeconds * mode.fps());
  if (g_verbose)
    std::printf("%s, %s: %d frames of %d sent (%d wrong), %d level readings (last %.0f), front end %s frames %llu, "
                "fps %.0f, aspect %s, snr %.1f / %.1f dB, active %d, loads b %.2f fe %.2f eq %.2f decode %.2f, "
                "dropped %llu %llu %llu, banks waited %.0f ms\n",
                mode.name, diversity_name(antennas), frames.load(), sent, wrong.load(), played.levels, played.level,
                st.fe.locked ? "locked" : "unlocked", (unsigned long long)st.fe.frames, st.fps,
                st.aspect ? st.aspect : "none", st.snr_db[0], st.snr_db[1], st.active, st.load_b, st.load_fe,
                st.load_eq, st.load_decode, (unsigned long long)st.dropped_fe, (unsigned long long)st.dropped_eq,
                (unsigned long long)st.dropped_decode, played.waited_s * 1e3);
  CHECK(frames >= sent / 3);
  CHECK(wrong == 0);
  CHECK(played.levels >= static_cast<int>(rounds * kSeconds * 10) - 1);  // one every 100 ms
  CHECK(played.level > 120 && played.level < 180);  // the transmitter's 150, the stronger antenna's
  // what it says of itself
  CHECK(st.antennas == antennas);
  CHECK(st.fe.mode == &mode && st.std_name() == std::string("HDZero ") + mode.name);
  CHECK(st.fe.frames >= static_cast<uint64_t>(sent / 3) && st.fps > 0);  // (fps: by the clock, whatever the pace)
  CHECK(st.level == played.level && st.level_a > 120 &&
        (antennas == Diversity::Off ? st.level_b == 0 : st.level_b > 90));
  CHECK(st.active == (antennas == Diversity::Best ? 0 : -1));  // A is the stronger
  if (st.fe.locked) {  // (not while it is locking again after a jump)
    CHECK(st.snr_db[0] > 20);
    CHECK(antennas == Diversity::Off ? st.snr_db[1] == 0 : st.snr_db[1] > 15);  // Best: the idle one's, estimated
  }
  CHECK(st.load_fe > 0 && st.load_eq > 0 && st.load_decode > 0 && (st.load_b > 0) == (antennas == Diversity::Combine));
  std::ostringstream o;
  st.json(o);
  const std::string json = o.str();
  CHECK(json.rfind(",\"decode_load\":", 0) == 0);
  CHECK(json.find("\"video\":{\"locked\":") != std::string::npos &&
        json.find("\"std\":\"" + st.std_name() + "\"") != std::string::npos);
  CHECK(json.find(std::string("\"mode\":\"") + mode.name + "\"") != std::string::npos);
  CHECK(json.find(std::string("\"diversity\":\"") + diversity_name(antennas) + "\"") != std::string::npos);
  CHECK(json.find(",\"hdz\":{") != std::string::npos && json.find(",\"link\":{\"packets\":") != std::string::npos);
  CHECK(st.band == mode.band);
  // nothing is held back: these banks have no data link, or one that names the mode their frames are in
  CHECK(!st.undecoded && st.fe.held == 0 && json.find("\"decoded\":true,\"held\":0,") != std::string::npos);
  // the picture's shape, which "video" says while a picture is coming (not while it is locking again after a jump)
  CHECK(std::string_view(st.aspect ? st.aspect : "none") == (aspect ? aspect : "none"));
  if (st.picture())
    CHECK(aspect ? json.find(std::string(",\"aspect\":\"") + aspect + "\"}") != std::string::npos
                 : json.find("\"aspect\"") == std::string::npos);
  CHECK(!st.log().empty());
}

// Blocks received badly hidden (Settings::hide, on by default; dsp/hdz/blocks.h Hide): on a weak signal (12 dB) a
// watch with it on gives pictures that one with it off does not, its equalizer giving the cells' doubts and its decoder
// taking the Hide. (The rule's own tests are kp_hdz_hide_tests'.)
static void a_watch_hides_blocks_received_badly() {
  const hdz::Mode &m = hdz::k720p60;
  const Banks banks = banks_of_the_vtx(m, -1, 0xAA, kSeconds, {}, 12);
  const auto hash = [](const uint8_t *p, size_t n) {
    uint64_t h = 1469598103934665603ull;
    for (size_t i = 0; i < n; i++) h = (h ^ p[i]) * 1099511628211ull;
    return h;
  };
  std::vector<uint64_t> pictures[2];  // hiding off, on: each whole picture's hash
  for (int on = 0; on < 2; on++) {
    HdzWatch::Settings settings;
    settings.hide = on == 1;
    {
      HdzWatch watch({kOffsetHz, Diversity::Off, true}, settings, [&](const Frame &f) {
        if (f.finished() && f.y0 == 0) pictures[on].push_back(hash(f.data, size_t(f.width) * f.height * 4));
      });
      play(watch, banks, 2);
      std::this_thread::sleep_for(std::chrono::milliseconds(100));
    }
  }
  const auto off = [&](uint64_t h) { return std::count(pictures[0].begin(), pictures[0].end(), h) > 0; };
  const int kept =
      static_cast<int>(std::count_if(pictures[1].begin(), pictures[1].end(), [&](uint64_t h) { return !off(h); }));
  if (g_verbose)
    std::printf("hiding at 12 dB: %zu pictures off, %zu on, %d of them not among those off\n", pictures[0].size(),
                pictures[1].size(), kept);
  CHECK(pictures[0].size() >= 10 && pictures[1].size() >= 10);
  CHECK(kept >= static_cast<int>(pictures[1].size()) / 2);
}

// Hiding turned off and on again in a watch (Settings::hide): what it kept before is of pictures long gone, and a
// block kept is shown from the cells it was last shown from, so nothing is before the first picture after it is on
// again: it is the one a watch gives that never had it on before. Each watch takes the same weak signal (12 dB) three
// times over, its setting changed in between, when it has finished the pictures before: half a second, so that the
// stream has stalled (over 200 ms) and each time takes a front end of its own, in both watches alike.
static void a_watch_turns_hiding_off_and_on() {
  const Banks banks = banks_of_the_vtx(hdz::k720p60, -1, 0xAA, kSeconds, {}, 12);
  std::vector<uint64_t> pictures[2][3];  // each watch's, each time's
  for (int w = 0; w < 2; w++) {
    std::atomic<int> time{0};
    HdzWatch::Settings settings;
    HdzWatch watch({kOffsetHz, Diversity::Off, true}, settings, [&](const Frame &f) {
      if (!f.finished() || f.y0 != 0) return;
      uint64_t h = 1469598103934665603ull;
      for (size_t i = 0; i < size_t(f.width) * f.height * 4; i++) h = (h ^ f.data[i]) * 1099511628211ull;
      pictures[w][time].push_back(h);
    });
    for (int k = 0; k < 3; k++) {
      time = k, settings.hide = k == 2 || (k == 0 && w == 0);  // on, off, on; and off, off, on
      play(watch, banks, 1);
      std::this_thread::sleep_for(std::chrono::milliseconds(500));
    }
  }
  bool enough = true;
  for (const auto &w : pictures)
    for (const auto &t : w) enough &= t.size() >= 5;
  if (g_verbose)
    for (const auto &w : pictures) std::printf("hiding off and on: %zu, %zu and %zu pictures\n", w[0].size(), w[1].size(), w[2].size());
  CHECK(enough);
  if (enough) {
    CHECK(pictures[0][2][0] == pictures[1][2][0]);  // (nothing kept from the first time)
    CHECK(pictures[0][0][0] != pictures[1][0][0] && pictures[0][1][0] == pictures[1][1][0]);  // (and it does something)
  }
}

// A watch in strips (low latency, Settings::strips): each frame comes as strips of kHdzStripRows rows (80 lines) down
// the picture, in order, each with the times of its own lines; and the pictures they finish are the whole-frame
// watch's, picture for picture, the first time through the banks (play_twice). (A strip may be larger: one joins the
// one before it while that waits for a decoder that is behind, as under the thread sanitizer.)
static void a_watch_in_strips(const Banks &banks, const hdz::Mode &mode) {
  const auto hash = [](const uint8_t *p, size_t n) {
    uint64_t h = 1469598103934665603ull;
    for (size_t i = 0; i < n; i++) h = (h ^ p[i]) * 1099511628211ull;
    return h;
  };
  struct Got {
    std::vector<uint64_t> pictures;  // each finished picture's hash
    std::atomic<size_t> finished{0};  // ... counted as it comes
    size_t first = 0;                 // of them, the first time through the banks (play_twice)
    int parts = 0, out_of_order = 0, odd_size = 0, bad_times = 0;
    double waited = 0;  // the banks, for the watch (play)
    uint64_t lost = 0;
  } got[2];  // whole frames, strips
  for (int k = 0; k < 2; k++) {
    HdzWatch::Settings settings;
    settings.strips = k == 1;
    Got &g = got[k];
    int next_y = 0;
    {
      HdzWatch watch({kOffsetHz, Diversity::Off, true}, settings, [&](const Frame &f) {
        g.parts++;
        g.out_of_order += f.y0 != 0 && f.y0 != next_y;
        g.odd_size += !f.finished() && (f.y1 - f.y0) % (8 * kHdzStripRows) != 0;
        g.bad_times += !(f.times.t_first < f.times.t_last);
        next_y = f.finished() ? 0 : f.y1;
        if (f.finished()) g.pictures.push_back(hash(f.data, size_t(f.width) * f.height * 4)), g.finished++;
      });
      const TwicePlayed p = play_twice(watch, banks, g.finished);
      g.first = p.first, g.waited = p.waited_s;
      std::this_thread::sleep_for(std::chrono::milliseconds(100));
      g.lost = watch.lost();
    }
  }
  const auto in_whole = [&](uint64_t h) { return std::count(got[0].pictures.begin(), got[0].pictures.end(), h) > 0; };
  const int same = static_cast<int>(std::count_if(got[1].pictures.begin(), got[1].pictures.end(), in_whole));
  const size_t first = std::min(got[0].first, got[1].first);  // the first time through, as far as both had it
  if (g_verbose)
    std::printf("%s in strips: %zu pictures from %d strips (%d the whole-frame watch's; the first %zu compared), "
                "whole: %zu; lost %llu, %llu; banks waited %.0f, %.0f ms\n",
                mode.name, got[1].pictures.size(), got[1].parts, same, first, got[0].pictures.size(),
                (unsigned long long)got[1].lost, (unsigned long long)got[0].lost, got[1].waited * 1e3,
                got[0].waited * 1e3);
  CHECK(got[0].parts == static_cast<int>(got[0].pictures.size()));  // whole frames: one part each
  CHECK(first >= static_cast<size_t>(kSeconds * mode.fps() / 3) &&
        std::equal(got[1].pictures.begin(), got[1].pictures.begin() + static_cast<std::ptrdiff_t>(first),
                   got[0].pictures.begin()));
  CHECK(got[1].pictures.size() >= got[0].pictures.size() * 9 / 10);  // and the second time through as many, near enough
  CHECK(got[1].parts >= static_cast<int>(got[1].pictures.size()) * 3);  // (9 a 720p60 frame when the decoder keeps up)
  CHECK(got[1].out_of_order == 0 && got[1].odd_size == 0 && got[1].bad_times == 0);
}

// A keeper (the DVR) takes every finished picture's storage, after the sink has had the frame, and gives a spare for
// the next, as the DVR's queue does (render/dvr_queue.h): one of the size of the mode's picture, holding a picture long
// gone, and never one the watch still reads (Frame::rest). The pictures it keeps are the whole-frame watch's (the
// first time through the banks: play_twice), none written to after it took them; and in strips the preview the sink
// builds from the new lines alone is, after every strip, the picture as it stands (its lower lines from the picture
// kept).
static void a_watch_keeps_pictures_for_the_dvr(const Banks &banks, const hdz::Mode &mode) {
  const auto hash = [](const uint8_t *p, size_t n) {
    uint64_t h = 1469598103934665603ull;
    for (size_t i = 0; i < n; i++) h = (h ^ p[i]) * 1099511628211ull;
    return h;
  };
  const size_t bytes = size_t(mode.w) * mode.h * 4;
  std::vector<uint64_t> whole;  // the whole-frame watch's pictures, without a keeper
  {
    HdzWatch::Settings settings;
    HdzWatch watch({kOffsetHz, Diversity::Off, true, mode.band}, settings, [&](const Frame &f) {
      if (f.finished()) whole.push_back(hash(f.data, size_t(f.width) * f.height * 4));
    });
    play(watch, banks, 2);
    std::this_thread::sleep_for(std::chrono::milliseconds(100));
  }
  for (const bool strips : {false, true}) {
    HdzWatch::Settings settings;
    settings.strips = strips;
    struct Kept {
      PictureBuffer picture;
      uint64_t hash;
    };
    std::deque<Kept> kept;  // the last few, as the queue's slots hold them
    std::vector<uint64_t> pictures;
    std::atomic<size_t> finished{0};  // (pictures, counted as they come)
    size_t first = 0;                 // of them, the first time through the banks
    std::vector<uint8_t> preview, snapshot;
    int strips_seen = 0, torn = 0, wrong_size = 0, written_after = 0, not_finished = 0;
    {
      HdzWatch watch({kOffsetHz, Diversity::Off, true, mode.band}, settings, [&](const Frame &f) {
        strips_seen++;
        preview.resize(bytes);
        snapshot.resize(bytes);
        f.copy_rows(preview.data(), f.y0, f.y1);
        f.copy_rows(snapshot.data(), 0, f.height);
        torn += preview != snapshot;
      }, [&](const Frame &f, PictureBuffer &picture) {
        not_finished += !f.finished();
        wrong_size += picture->size() < bytes || f.data != picture->data();
        PictureBuffer spare;
        while (kept.size() >= 3) {  // the oldest goes back to the pool once the watch reads it no more
          Kept &k = kept.front();
          written_after += hash(k.picture->data(), bytes) != k.hash;
          if (k.picture.use_count() == 1) spare = std::move(k.picture);
          kept.pop_front();
        }
        if (!spare) spare = std::make_shared<std::vector<uint8_t>>(bytes);
        std::fill(spare->begin(), spare->end(), 0xa5);  // a picture long gone
        const uint64_t h = hash(picture->data(), bytes);
        pictures.push_back(h);
        finished++;
        picture.swap(spare);
        kept.push_back({std::move(spare), h});
      });
      first = play_twice(watch, banks, finished).first;
      std::this_thread::sleep_for(std::chrono::milliseconds(100));
    }
    for (const Kept &k : kept) written_after += hash(k.picture->data(), bytes) != k.hash;
    const auto in_whole = [&](uint64_t h) { return std::count(whole.begin(), whole.end(), h) > 0; };
    const int same = static_cast<int>(std::count_if(pictures.begin(), pictures.end(), in_whole));
    const auto first_end = pictures.begin() + static_cast<std::ptrdiff_t>(first);
    const int same_first = static_cast<int>(std::count_if(pictures.begin(), first_end, in_whole));
    if (g_verbose)
      std::printf("%s kept%s: %zu pictures (%d the whole-frame watch's; of the first %zu, %d) of %zu, %d frames; torn "
                  "previews %d, written after keeping %d\n",
                  mode.name, strips ? " in strips" : "", pictures.size(), same, first, same_first, whole.size(),
                  strips_seen, torn, written_after);
    CHECK(pictures.size() >= whole.size() * 9 / 10 && !pictures.empty());
    CHECK(first >= static_cast<size_t>(kSeconds * mode.fps() / 3) && same_first == static_cast<int>(first));
    CHECK(torn == 0 && wrong_size == 0 && written_after == 0 && not_finished == 0);
    CHECK(strips ? strips_seen >= static_cast<int>(pictures.size()) * 3 : strips_seen == static_cast<int>(pictures.size()));
  }
}

// HDZero's OSD is a layer over the pictures (Frame::layer), not in them: from a VTX whose data link sends character 65
// at the OSD's top left, whole frames and strips. The pictures the keeper takes (the DVR's) are those of a watch that
// shows no OSD (the first time through the banks: play_twice). Once the data link's row has come (a matter of the
// threads' timing) every frame has the layer, the goggles' screen: the character as OsdPainter draws it, the rest
// clear. A watch that shows no OSD has none.
static void the_osd_is_a_layer_over_the_pictures() {
  const hdz::Mode &m = hdz::k720p60;
  const Banks banks = banks_of_the_vtx(m, 0x99, 0xAA, kSeconds, {}, 30, 65);
  // a font of 16 x 32 glyphs: glyph g's pixels all (g, 255 - g, 7) but its left column, transparent grey
  const int fw = 16 * OsdPainter::kGlyphW, fh = 32 * OsdPainter::kGlyphH;
  std::vector<uint32_t> font(size_t(fw) * fh);
  for (int y = 0; y < fh; y++)
    for (int x = 0; x < fw; x++) {
      const uint32_t g = uint32_t((y / OsdPainter::kGlyphH) * 16 + x / OsdPainter::kGlyphW) & 0xff;
      font[size_t(y) * fw + x] = x % OsdPainter::kGlyphW == 0 ? 0xff7f7f7fu : 0xff000000u | g << 16 | (255 - g) << 8 | 7u;
    }
  const size_t bytes = size_t(m.w) * m.h * 4, line = size_t(OsdPainter::kScreenW) * 4;
  std::vector<uint8_t> expected(line * OsdPainter::kScreenH);  // the layer
  {
    OsdPainter painter;
    CHECK(painter.set_font(font.data(), fw, fh));
    hdz::Osd osd;
    osd.cols = 50, osd.rows = 18, osd.cell[0][0] = 65;
    painter.draw_row(osd, 0, expected.data());
  }
  const auto hash = [](const uint8_t *p, size_t n) {
    uint64_t h = 1469598103934665603ull;
    for (size_t i = 0; i < n; i++) h = (h ^ p[i]) * 1099511628211ull;
    return h;
  };
  std::vector<uint64_t> plain;  // the pictures of the watch that shows no OSD
  for (const bool shown : {false, true})
    for (const bool strips : {false, true}) {
      HdzWatch::Settings settings;
      CHECK(settings.osd.set_font(font.data(), fw, fh));
      settings.osd_shown = shown;
      settings.strips = strips;
      std::vector<uint64_t> pictures;
      std::atomic<size_t> finished{0};  // (pictures, counted as they come)
      size_t first = 0;                 // of them, the first time through the banks
      int frames = 0, layered = 0, wrong = 0, after_none = 0;
      {
        HdzWatch watch({kOffsetHz, Diversity::Off, true, m.band}, settings, [&](const Frame &f) {
          frames++;
          if (!f.layer) {
            after_none += layered > 0;  // once there it stays
            return;
          }
          layered++;
          std::vector<uint8_t> got(expected.size(), 1);
          uint64_t seen = 0;
          f.layer->changes(seen, [&](int lo, int hi, const uint8_t *px) {
            std::copy_n(px, size_t(hi - lo) * line, got.data() + size_t(lo) * line);
          });
          wrong += got != expected;
        }, [&](const Frame &, PictureBuffer &picture) {
          pictures.push_back(hash(picture->data(), bytes));
          finished++;
        });
        first = play_twice(watch, banks, finished).first;
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
      }
      if (!shown) plain.insert(plain.end(), pictures.begin(), pictures.end());
      const auto first_end = pictures.begin() + static_cast<std::ptrdiff_t>(first);
      const int unlike = static_cast<int>(std::count_if(pictures.begin(), first_end, [&](uint64_t h) {
        return std::find(plain.begin(), plain.end(), h) == plain.end();
      }));
      if (g_verbose)
        std::printf("OSD %s%s: %zu pictures (of the first %zu, %d not the plain watch's), %d frames, %d with the layer "
                    "(%d wrong)\n",
                    shown ? "shown" : "not shown", strips ? ", in strips" : "", pictures.size(), first, unlike, frames,
                    layered, wrong);
      CHECK(static_cast<int>(pictures.size()) >= static_cast<int>(2 * kSeconds * m.fps()) / 3);  // (a_watch's third)
      CHECK(first >= static_cast<size_t>(kSeconds * m.fps() / 3) && unlike == 0 && wrong == 0 && after_none == 0);
      CHECK(shown ? 2 * layered > frames : layered == 0);
    }
}

// The stream stalls: once the front end has gone (0.2 s) and a new one takes the samples after it, the pictures still have
// the OSD that was on them. Those samples' data link sends no row of it (a real VTX's sends each about once a second: a
// screen begun empty by each front end was that long filling).
static void the_osd_stays_through_a_stall() {
  HdzWatch::Settings settings;
  const std::vector<uint32_t> font(size_t(16 * OsdPainter::kGlyphW) * 32 * OsdPainter::kGlyphH, 0xffffffffu);
  CHECK(settings.osd.set_font(font.data(), 16 * OsdPainter::kGlyphW, 32 * OsdPainter::kGlyphH));
  std::atomic<int> frames{0}, layered{0};
  HdzWatch watch({kOffsetHz, Diversity::Off, true}, settings, [&](const Frame &f) {
    frames++;
    if (f.layer) layered++;
  });
  play(watch, banks_of_the_vtx(hdz::k720p60, 0x99, 0xAA, kSeconds, {}, 30, 65), 1);
  for (int i = 0; i < 300 && watch.status().fe.locked; i++) std::this_thread::sleep_for(std::chrono::milliseconds(10));
  const HdzWatch::Status stalled = watch.status();
  CHECK(!stalled.fe.locked && stalled.osd_cols == 50 && layered > 0);
  frames = 0, layered = 0;
  play(watch, banks_of_the_vtx(hdz::k720p60, 0x99), 1);
  const HdzWatch::Status after = watch.status();
  if (g_verbose)
    std::printf("after a stall: %d frames, %d with the OSD that was there, packets %llu then %llu\n", frames.load(),
                layered.load(), (unsigned long long)stalled.link_packets, (unsigned long long)after.link_packets);
  CHECK(frames > 0 && layered == frames);
  CHECK(after.osd_cols == 50 && after.link_packets > stalled.link_packets);
}

// Samples that never reach the watch (as when the adapter loses a bank, or the front end's queue a block): here as many
// as move the symbols after them 256 samples on, where the continual pilots do not show that the front end's window is
// off them (kp_hdz_tests samples_go_missing). The equalizer's thread says that it cannot read the symbols, the front
// end's thread asks the cyclic prefix and moves its window onto them, and the pictures go on: of the half second, all
// but those of the first lock and of the break. (A watch as it was gave none after the break: its front end held the
// lock until half a second had passed without a picture.)
static void a_watch_through_missing_samples() {
  constexpr double kPlay = 0.5, kBreakAt = 0.1;
  const Missing missing{kBreakAt,  // as many of the 40 MS/s as are 256 of the band's
                        static_cast<size_t>(std::lround(256 * hdztx::kFs / (hdz::msps(hdz::Band::Wide) * 1e6)))};
  const Banks banks = banks_of_the_vtx(hdz::k720p60, -1, 0xAA, kPlay, missing);
  HdzWatch::Settings settings;
  std::atomic<int> frames{0};
  HdzWatch::Status st;
  {
    HdzWatch watch({kOffsetHz, Diversity::Off, true, hdz::Band::Wide}, settings, [&](const Frame &) { frames++; });
    play(watch, banks, 1);
    std::this_thread::sleep_for(std::chrono::milliseconds(100));  // what is still on its way through the threads
    st = watch.status();
  }
  const int sent = static_cast<int>(kPlay * hdz::k720p60.fps());
  if (g_verbose)
    std::printf("%zu samples missing after %.1f s: %d frames of %d sent, front end %s, its frames %llu dropped %llu\n",
                missing.pairs, kBreakAt, frames.load(), sent, st.fe.locked ? "locked" : "unlocked",
                (unsigned long long)st.fe.frames, (unsigned long long)st.fe.dropped);
  CHECK(frames >= 2 * sent / 3);  // (as it was: the 5 from before the break)
  CHECK(st.fe.locked);
}

// Banks lost on the way (a full USB queue, the stream's own drops; the radio's bank numbers step over them): a bank in
// every 37 from the first 0.1 s on, about two a frame. The watch stands placeholders in for each
// (HdzWatch::fill_lost), so the symbols after it come when due and the frame goes on, the lost symbols' blocks kept
// from the picture before: every picture after the lock comes, the test card each time. With that off
// (Setup::fill_lost) the lost banks are left out, and each costs the watch the frame under way: far fewer.
static void a_watch_through_lost_banks() {
  constexpr double kPlay = 0.5;
  const Banks banks = banks_of_the_vtx(hdz::k720p60, -1, 0xAA, kPlay);
  const auto left_out = [](size_t seq) { return seq * kBank > 0.1 * hdztx::kFs && seq % 37 == 17; };
  int pictures[2] = {}, wrong = 0;  // left out, stood in for
  for (int fill = 1; fill >= 0; fill--) {
    HdzWatch::Settings settings;
    std::atomic<int> frames{0}, bad{0};
    {
      HdzWatch watch({kOffsetHz, Diversity::Off, true, hdz::Band::Wide, fill == 1}, settings, [&](const Frame &f) {
        frames++;
        if (std::abs(f.data[(100 * f.width + 60) * 4] - 191) > 8) bad++;  // (the card's first bar: 75 % grey)
      });
      play(watch, banks, 1, true, [&](size_t seq) { return OnTheWay{left_out(seq)}; });
      std::this_thread::sleep_for(std::chrono::milliseconds(100));
    }
    pictures[fill] = frames, wrong += fill ? bad.load() : 0;
  }
  const int sent = static_cast<int>(kPlay * hdz::k720p60.fps());
  if (g_verbose)
    std::printf("a bank in 37 lost: %d pictures of %d sent with them stood in for (%d not the card), %d with them left out\n",
                pictures[1], sent, wrong, pictures[0]);
  CHECK(pictures[1] >= sent - 6);  // (the lock, and the first frames that settle the mode)
  CHECK(pictures[1] >= pictures[0] + sent / 4);
  CHECK(wrong == 0);
}

// Banks with a quarter or two lost on the way (BankHoles: the stream hands them on with zeros there, where it once
// dropped them), as often as the lost banks above, every pattern of one or two holes in turn; and now and then a
// bank's last quarter and the next bank's first, two runs of placeholders 16 samples apart. The watch stands
// placeholders in for the holes as for a lost bank, what came of the bank going on around them: every picture after
// the lock comes, and each is the test card all over, with one antenna, with both through the decoder and with the
// better one taken. As many as with the same banks lost whole and stood in for, and the level the gain reads is not
// pulled down by the zeros.
static void a_watch_through_holed_banks() {
  constexpr double kPlay = 0.5;
  const Banks banks = banks_of_the_vtx(hdz::k720p60, -1, 0xAA, kPlay);
  const auto holes_of = [](size_t seq) -> BankHoles {
    if (seq * kBank <= 0.1 * hdztx::kFs) return {};
    if (seq % 37 == 17) return BankHoles::pattern(seq / 37);
    if (seq % 111 == 60) return {0x8};
    if (seq % 111 == 61) return {0x1};
    return {};
  };
  const int sent = static_cast<int>(kPlay * hdz::k720p60.fps());
  std::vector<uint8_t> card;  // the card: the last picture of the banks as they are
  {
    HdzWatch::Settings settings;
    HdzWatch watch({kOffsetHz, Diversity::Off, true, hdz::Band::Wide, true}, settings, [&](const Frame &f) {
      card.assign(f.data, f.data + static_cast<size_t>(f.width) * f.height * 4);
    });
    play(watch, banks, 1);
    std::this_thread::sleep_for(std::chrono::milliseconds(100));
  }
  for (const Diversity antennas : {Diversity::Off, Diversity::Combine, Diversity::Best}) {
    int pictures[2] = {}, wrong[2] = {}, most_off[2] = {};  // the holes told; the same banks lost whole
    double level[2] = {};
    for (int arm = 0; arm < 2; arm++) {
      HdzWatch::Settings settings;
      std::atomic<int> frames{0}, bad{0}, most{0};
      bool whole = false;  // a picture has been the card (the first ones are not yet all of it)
      Played played;
      {
        HdzWatch watch({kOffsetHz, antennas, true, hdz::Band::Wide, true}, settings, [&](const Frame &f) {
          frames++;
          int off = 0;  // its points far off the card's: every 4th of every 4th line, by their first colour
          for (int y = 0; y < f.height; y += 4)
            for (int x = 0; x < f.width; x += 4) {
              const size_t at = (static_cast<size_t>(y) * f.width + x) * 4;
              off += at >= card.size() || std::abs(f.data[at] - card[at]) > 48;
            }
          if (off <= 16) whole = true;
          else if (whole) bad++, most = std::max(most.load(), off);
        });
        played = play(watch, banks, 1, true, [&](size_t seq) {
          const BankHoles holes = holes_of(seq);
          return arm == 0 ? OnTheWay{false, holes} : OnTheWay{static_cast<bool>(holes)};
        });
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
      }
      pictures[arm] = frames, wrong[arm] = bad, most_off[arm] = most, level[arm] = played.level;
    }
    if (g_verbose)
      std::printf("%s, a bank in 37 with holes: %d pictures of %d sent (%d not the card: %d of its points off at the "
                  "most), %d with those banks lost whole (%d, %d); level %.1f, %.1f\n",
                  antennas == Diversity::Off ? "one antenna" : antennas == Diversity::Combine ? "combined" : "the better",
                  pictures[0], sent, wrong[0], most_off[0], pictures[1], wrong[1], most_off[1], level[0], level[1]);
    CHECK(pictures[0] >= sent - 6);  // (the lock, and the first frames that settle the mode)
    CHECK(pictures[0] >= pictures[1] - 2);
    CHECK(wrong[0] == 0);
    CHECK(std::abs(level[0] - level[1]) < 0.02 * level[1]);
  }
}

// The status is of the moment it is asked, as the radio's around it is: the front end's frames, EVM and signal as of
// its last block, not of up to 0.1 s before. Asked after every bank of a watch at the adapter's pace, its frames are
// as many as the decoder has already given, or one fewer (the front end counts a frame before the decoder has it, but
// the decoder may finish one while the front end waits for its next block; two leaves room for a busy computer); a
// copy renewed every 0.1 s falls behind by as many frames as 0.1 s holds (6 at 60 fps), which on a phone's bench read
// as 9 frames lost at 90 fps and, the EVM of a fading signal being of its last few ms, as 3 to 8 dB of it.
static void the_status_is_of_the_moment() {
  const Banks banks = banks_of_the_vtx();
  HdzWatch::Settings settings;
  std::atomic<int> given{0};
  int behind = 0, most_behind = 0, asked = 0;
  {
    HdzWatch watch({kOffsetHz, Diversity::Off, true}, settings, [&](const Frame &) { given++; });
    using Clock = std::chrono::steady_clock;
    const auto t0 = Clock::now();
    size_t n = 0;
    for (int r = 0; r < 4; r++)
      for (const auto &bank : banks) {
        std::this_thread::sleep_until(t0 + std::chrono::duration<double>(double(n++) * kBank / hdztx::kFs));
        watch.bank(bank, std::chrono::duration<double>(Clock::now().time_since_epoch()).count(), 0, {});
        const int had = given;  // (before the status is asked: a frame given since is not held against it)
        const int short_by = had - static_cast<int>(watch.status().fe.frames);
        asked++, behind += short_by > 1, most_behind = std::max(most_behind, short_by);
      }
  }
  if (g_verbose)
    std::printf("status of the moment: asked %d times, %d frames given at most ahead of its count, %d times more than "
                "one; %d frames given\n", asked, most_behind, behind, given.load());
  CHECK(given >= 4 * static_cast<int>(kSeconds * hdz::k720p60.fps()) / 3);
  CHECK(most_behind <= 2);
}

// A VTX in the narrow band (540p60), watched first in the wide band: its front end never locks, and the samples show
// the narrow band (band(), dsp/hdz/band.h) within half a second; the watch the radio then makes in the narrow band
// gives its pictures, and its band stays.
static void a_watch_in_the_wrong_band() {
  const Banks banks = banks_of_the_vtx(hdz::k540p60, 0x33);
  HdzWatch::Settings settings;
  int frames = 0;
  {
    HdzWatch watch({kOffsetHz, Diversity::Off, true, hdz::Band::Wide}, settings, [&](const Frame &) { frames++; });
    play(watch, banks, 2);
    std::this_thread::sleep_for(std::chrono::milliseconds(100));
    CHECK(watch.band() == hdz::Band::Narrow);
    CHECK(!watch.status().fe.locked);
  }
  CHECK(frames == 0);
  {
    HdzWatch watch({kOffsetHz, Diversity::Off, true, hdz::Band::Narrow}, settings, [&](const Frame &) {});
    play(watch, banks, 2);
    CHECK(watch.band() == hdz::Band::Narrow);
  }
}

// Best: the idle antenna's signal over noise is over its own noise, not the other's. B hears 10 dB more noise than A here and
// the same VTX at 0.8 of A, 12 dB worse, while its level is A's within 2 dB.
static void the_idle_antennas_signal_is_over_its_own_noise() {
  HdzWatch::Settings settings;
  HdzWatch watch({kOffsetHz, Diversity::Best, true}, settings, [](const Frame &) {});
  play(watch, banks_of_the_vtx(hdz::k720p60, -1, 0xAA, kSeconds, {}, 30, 0, 10), 1);
  const HdzWatch::Status st = watch.status();
  if (g_verbose) std::printf("Best: A %.1f dB, idle B %.1f dB\n", st.snr_db[0], st.snr_db[1]);
  CHECK(st.fe.locked && st.active == 0);
  CHECK(std::abs(st.snr_db[0] - st.snr_db[1] - 11.9f) < 1.5f);
}

// A watch whose pictures go nowhere (a screen that takes one and then no more): its decode queue fills and loses
// frames, and lost() counts them with the status's own count. Whatever the computer's speed: the queue loses its
// first frame once the decoder has made six, however long that takes it (under the thread sanitizer it makes ten a
// second, and a screen that only took its time kept up with it).
static void a_watch_that_falls_behind(const Banks &banks) {
  HdzWatch::Settings settings;
  std::atomic<int> frames{0};
  std::atomic<bool> stuck{true};
  HdzWatch watch({kOffsetHz, Diversity::Off, true}, settings, [&](const Frame &) {
    frames++;
    while (stuck) std::this_thread::sleep_for(std::chrono::milliseconds(2));
  });
  play(watch, banks, 3, false);  // (its decoder stands still: the banks do not wait for it)
  // what is still on its way through the threads: until a frame is lost, for 10 s at most
  for (int i = 0; i < 1000 && watch.status().dropped_decode == 0; i++)
    std::this_thread::sleep_for(std::chrono::milliseconds(10));
  const auto sum = [](const HdzWatch::Status &s) { return s.dropped_fe + s.dropped_eq + s.dropped_decode; };
  const HdzWatch::Status st = watch.status();
  const uint64_t lost = watch.lost();
  const HdzWatch::Status later = watch.status();  // (frames may still be coming, and going)
  const int shown = frames;
  stuck = false;  // the watch ends with its decode thread free
  if (g_verbose)
    std::printf("behind: %d frames shown, lost %llu (front end %llu, equalizer %llu, decode %llu)\n", shown,
                (unsigned long long)lost, (unsigned long long)st.dropped_fe, (unsigned long long)st.dropped_eq,
                (unsigned long long)st.dropped_decode);
  CHECK(st.dropped_decode > 0);
  CHECK(lost >= sum(st) && lost <= sum(later));
  CHECK(shown == 1);  // the one the screen took
}

// A watch that ends with its queues full and its threads at work ends all the same.
static void a_watch_cut_short(const Banks &banks) {
  HdzWatch::Settings settings;
  std::atomic<int> frames{0};
  for (const Diversity d : {Diversity::Off, Diversity::Combine, Diversity::Best}) {
    HdzWatch watch({kOffsetHz, d, true}, settings, [&](const Frame &) { frames++; });
    for (size_t i = 0; i < 300 && i < banks.size(); i++) watch.bank(banks[i], 0, 0, {});  // as fast as they go in
  }
  CHECK(frames >= 0);  // (it came back)
}

// Samples that stop, as when the stream stalls: once the front-end thread has waited 0.2 s for a block, its front end
// goes and the status says so at once (no lock, no frames, no antenna's signal), where the next block would make a
// new one.
static void a_watch_whose_samples_stop(const Banks &banks) {
  HdzWatch::Settings settings;
  HdzWatch watch({kOffsetHz, Diversity::Combine, true}, settings, [](const Frame &) {});
  play(watch, banks, 2);
  const HdzWatch::Status during = watch.status();
  HdzWatch::Status after = during;
  for (int i = 0; i < 300 && after.fe.locked; i++) {  // (3 s at most)
    std::this_thread::sleep_for(std::chrono::milliseconds(10));
    after = watch.status();
  }
  if (g_verbose)
    std::printf("samples stop: during %s, %llu frames; after %s, %llu frames, signal %.1f / %.1f dB\n",
                during.fe.locked ? "locked" : "unlocked", (unsigned long long)during.fe.frames,
                after.fe.locked ? "locked" : "unlocked", (unsigned long long)after.fe.frames, after.snr_db[0],
                after.snr_db[1]);
  CHECK(during.fe.locked && during.fe.frames > 0);
  CHECK(!after.fe.locked && after.fe.frames == 0 && after.snr_db[0] == 0 && after.snr_db[1] == 0);
}

// A watch before its first bank says so in the same keys.
static void a_watch_not_yet_begun() {
  std::ostringstream o;
  HdzWatch::Status().json(o);
  const std::string json = o.str();
  CHECK(json.find("\"video\":{\"locked\":false") != std::string::npos);
  CHECK(json.find("\"snr_db\"") == std::string::npos);  // none until it locks
  CHECK(json.find("\"antennas\":{\"diversity\":\"off\",\"active\":0") != std::string::npos);
  CHECK(json.find("\"frame_age_ms\":-1") != std::string::npos);
}

// The status says each mode's frames a second beside its name (the app asks the display for them, to the hundredth).
static void the_status_says_each_modes_rate() {
  for (const hdz::Mode *mode : hdz::kModes) {
    HdzWatch::Status st;
    st.fe.mode = mode;
    std::ostringstream o;
    st.json(o);
    const std::string json = o.str(), key = "\"std\":\"" + st.std_name() + "\",\"rate\":";
    const size_t at = json.find(key);
    const double rate = at == std::string::npos ? -1 : std::strtod(json.c_str() + at + key.size(), nullptr);
    CHECK(std::abs(rate - mode->fps()) < 1e-3);
  }
}

// A VTX whose status packet names a mode the decoder does not take (dsp/hdz/mode.h, undecoded_mode): the front end
// gives none of its frames, and the status says so in the same keys: no picture, and the VTX's mode, not the one its
// frames read as. Here the keys, of a status made by hand; below, a watch of such a VTX.
static void a_vtx_in_a_mode_not_decoded() {
  HdzWatch::Status st;
  st.fe.locked = true;
  st.fe.mode = &hdz::k540p90crop;  // (what the frames of a mode not decoded read as: one of the decoder's)
  st.fps = 45;                     // frames decoded a moment ago, before the status packet came
  const auto json_of = [&] {
    std::ostringstream o;
    st.json(o);
    return o.str();
  };
  std::string json = json_of();
  CHECK(st.std_name() == "HDZero 540p90 crop" && json.find("\"video\":{\"locked\":true") != std::string::npos);
  CHECK(json.find("\"mode\":\"540p90 crop\",\"decoded\":true") != std::string::npos);

  st.undecoded = hdz::status_mode(0xBB);
  st.fe.held = 12;
  json = json_of();
  CHECK(st.std_name() == "HDZero 1080p24");
  CHECK(json.find("\"video\":{\"locked\":false") != std::string::npos);
  CHECK(json.find("\"std\":\"HDZero 1080p24\",\"rate\":0,") != std::string::npos);  // (no frame of it is shown)
  CHECK(json.find(",\"hdz\":{\"locked\":true,\"mode\":\"1080p24\",\"decoded\":false,\"held\":12,") != std::string::npos);
  CHECK(st.log().find(" locked 1080p24 (not decoded) carrier ") != std::string::npos);
}

// ... and a watch of one: the transmitter's frames are 720p60's, and its data link says 1080p24. No picture comes
// but what came before the first packet, and the watch names the mode the VTX said.
static void a_watch_of_a_vtx_in_a_mode_not_decoded() {
  const int rounds = 4;
  const Banks banks = banks_of_the_vtx(hdz::k720p60, 0xBB);
  HdzWatch::Settings settings;
  std::atomic<int> frames{0};
  HdzWatch watch({kOffsetHz, Diversity::Off, true}, settings, [&](const Frame &) { frames++; });
  play(watch, banks, rounds);
  std::this_thread::sleep_for(std::chrono::milliseconds(100));  // what is still on its way through the threads
  const HdzWatch::Status st = watch.status();
  std::ostringstream o;
  st.json(o);
  const std::string json = o.str();
  const int sent = static_cast<int>(rounds * kSeconds * hdz::k720p60.fps());
  if (g_verbose)
    std::printf("mode not decoded: %d frames shown of %d sent, front end frames %llu held %llu, link packets %llu, "
                "%s\n", frames.load(), sent, (unsigned long long)st.fe.frames, (unsigned long long)st.fe.held,
                (unsigned long long)st.link_packets, st.std_name().c_str());
  CHECK(frames <= 2);
  CHECK(st.link_packets > 0 && st.undecoded == hdz::status_mode(0xBB) && st.std_name() == "HDZero 1080p24");
  CHECK(st.fe.mode == &hdz::k720p60 && st.fe.held >= static_cast<uint64_t>(sent / 3) && st.fe.held <= st.fe.frames);
  CHECK(json.find("\"video\":{\"locked\":false") != std::string::npos);
  CHECK(json.find("\"mode\":\"1080p24\",\"decoded\":false,\"held\":") != std::string::npos);
}

// The shape to show the picture at, in "video" while one is coming (dsp/hdz/mode.h picture_aspect). Here the keys, of
// a status made by hand; each watch below says its own (a_watch).
static void the_status_says_the_pictures_shape() {
  HdzWatch::Status st;
  st.fe.locked = true;
  st.fe.mode = &hdz::k1080p30;
  st.fps = 30;
  st.aspect = "16:9";
  const auto json_of = [&] {
    std::ostringstream o;
    st.json(o);
    return o.str();
  };
  CHECK(json_of().find(",\"evm_db\":0,\"aspect\":\"16:9\"},\"antennas\":{") != std::string::npos);
  CHECK(st.log().find(" locked 1080p30 16:9 carrier ") != std::string::npos);
  st.aspect = nullptr;  // not known yet
  CHECK(json_of().find("\"aspect\"") == std::string::npos);
  st.aspect = "4:3";
  st.fe.locked = false;  // no picture: no shape
  CHECK(json_of().find("\"aspect\"") == std::string::npos && st.log().find(" 4:3") == std::string::npos);
  st.fe.locked = true;
  st.undecoded = hdz::status_mode(0xBB);
  CHECK(json_of().find("\"aspect\"") == std::string::npos);
}

// The banks with path B made path A, value for value: a watch's two antennas hold the same samples.
static Banks with_b_as_a(Banks banks) {
  constexpr uint64_t kPathA = 0xFFFFFF;  // its I and Q, 12 bits each
  for (auto &bank : banks)
    for (size_t i = 0; i < kBank; i++) {
      uint64_t w;
      std::memcpy(&w, bank.data() + 8 * i, 8);
      w = (w & kPathA) | (w & kPathA) << 24;
      std::memcpy(bank.data() + 8 * i, &w, 8);
    }
  return banks;
}

// With both antennas through the decoder, antenna B's samples reach the front end lined up with A's, to the sample. The
// pictures do not tell: with B a few samples off they come all the same, the combiner taking a delay for a slope of
// phase across the carriers. So the watch gets banks whose path B is path A: the front end works through the same
// numbers twice and reads the same signal over noise on both antennas, to the last bit. With
// B a sample or more off, its symbols hold other noise and the two never read alike (hundredths of a dB apart).
// (Read with each picture. The status takes the two readings one after the other while the equalizer thread renews
// them, so a pair can be from either side of a renewal: most of the readings alike is what is asked.)
static void antenna_b_lined_up_with_a(const Banks &banks) {
  const Banks twice = with_b_as_a(banks);  // one signal, on both paths
  HdzWatch::Settings settings;
  std::atomic<HdzWatch *> the_watch{nullptr};  // (its sink is made before it)
  int read = 0, alike = 0;  // the decode thread's, until the watch has ended
  float apart = 0;          // the most the two differed, dB
  {
    HdzWatch watch({kOffsetHz, Diversity::Combine, true}, settings, [&](const Frame &) {
      const HdzWatch::Status st = the_watch.load()->status();
      if (!st.fe.locked || st.snr_db[0] <= 0) return;
      read++;
      alike += st.snr_db[0] == st.snr_db[1];
      apart = std::max(apart, std::abs(st.snr_db[0] - st.snr_db[1]));
    });
    the_watch = &watch;
    play(watch, twice, 4);
    std::this_thread::sleep_for(std::chrono::milliseconds(100));  // what is still on its way through the threads
  }
  if (g_verbose)
    std::printf("B lined up with A: %d readings of both antennas, %d alike, at most %.4f dB apart\n", read, alike,
                apart);
  CHECK(read >= 12);
  CHECK(2 * alike > read);
}

int main(int argc, char **argv) {
  g_verbose = argc > 1 && std::strcmp(argv[1], "-v") == 0;
  a_watch_not_yet_begun();
  the_status_says_each_modes_rate();
  a_vtx_in_a_mode_not_decoded();
  a_watch_of_a_vtx_in_a_mode_not_decoded();
  the_status_says_the_pictures_shape();
  // (no data link: a 720p60 picture's shape, the camera's, is not known; the other modes have their own)
  const Banks banks = banks_of_the_vtx();
  a_watch(banks, Diversity::Off, 4);
  a_watch(banks, Diversity::Combine, 4);
  antenna_b_lined_up_with_a(banks);
  // ... and 720p60 with its data link, as a real VTX has one: it says the camera's shape, here a 4:3 camera's
  a_watch(banks_of_the_vtx(hdz::k720p60, 0x99, 0xAA), Diversity::Best, 4, hdz::k720p60, "4:3");
  a_watch(banks_of_the_vtx(hdz::k540p90crop), Diversity::Combine, 4, hdz::k540p90crop, "4:3");
  // (1080p30 with one antenna. With two combined the front end cannot keep the adapter's pace under the thread
  // sanitizer, and its pictures are too long to lose: 9 to 18 of the 36 came, where a third is asked for. The decoder
  // with two antennas in 1080p30 is in kp_hdz_tests.)
  a_watch(banks_of_the_vtx(hdz::k1080p30), Diversity::Off, 4, hdz::k1080p30, "16:9");
  // the modes the status byte tells, the narrow band's among them (its front end at 17 MS/s): 960x720p60 with a 16:9
  // camera, and the 540 modes, shown at 4:3 whatever the camera
  a_watch(banks_of_the_vtx(hdz::k960x720p60, 0x55, 0x55), Diversity::Off, 4, hdz::k960x720p60, "16:9");
  a_watch(banks_of_the_vtx(hdz::k540p90, 0xEE, 0x55), Diversity::Best, 4, hdz::k540p90, "4:3");
  a_watch(banks_of_the_vtx(hdz::k540p60, 0x33), Diversity::Combine, 4, hdz::k540p60, "4:3");
  a_watch_in_the_wrong_band();
  a_watch_through_missing_samples();
  a_watch_through_lost_banks();
  a_watch_through_holed_banks();
  the_status_is_of_the_moment();
  a_watch_hides_blocks_received_badly();
  a_watch_turns_hiding_off_and_on();
  a_watch_in_strips(banks, hdz::k720p60);
  a_watch_in_strips(banks_of_the_vtx(hdz::k540p90crop), hdz::k540p90crop);
  a_watch_keeps_pictures_for_the_dvr(banks, hdz::k720p60);
  a_watch_keeps_pictures_for_the_dvr(banks_of_the_vtx(hdz::k1080p30), hdz::k1080p30);
  the_osd_is_a_layer_over_the_pictures();
  the_osd_stays_through_a_stall();
  the_idle_antennas_signal_is_over_its_own_noise();
  a_watch_that_falls_behind(banks);
  a_watch_cut_short(banks);
  a_watch_whose_samples_stop(banks);
  std::printf("kp_hdz_watch_tests: %d checks, %d failed\n", g_checks, g_failed);
  return g_failed ? 1 : 0;
}
