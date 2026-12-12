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
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <optional>
#include <sstream>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>

#include "hdz_tx.h"
#include "hdz_watch.h"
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
// the low 24 bits, path B's in the next 24 (kDmaBothPaths8822b). In the VTX mode `mode`; status: the mode its data
// link says it is in (hdztx::Options::status; -1: no data link), and ratio its camera's shape (Options::ratio).
// `seconds` of it, and of those `missing.pairs` samples after `missing.after_s` that are in no bank (they never reach
// the watch).
struct Missing {
  double after_s = 0;
  size_t pairs = 0;  // (fewer than a bank)
};
static Banks banks_of_the_vtx(const hdz::Mode &mode = hdz::k720p60, int status = -1, int ratio = 0xAA,
                              double seconds = kSeconds, Missing missing = {}) {
  hdztx::Options o;
  o.mode = &mode;
  o.status = status;
  o.ratio = ratio;
  o.offset_hz = kOffsetHz;
  o.snr_db = 30;
  o.b_gain = 0.8;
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
static Played play(HdzWatch &watch, const Banks &banks, int rounds, bool wait_for_decoder = true) {
  using Clock = std::chrono::steady_clock;
  const auto behind = [&] {
    const HdzWatch::Queued q = watch.queued();
    return q.blocks >= 64 || q.batches >= 64 || (wait_for_decoder && q.frames > 0);
  };
  Played played;
  const auto t0 = Clock::now();
  Clock::duration waited{};
  bool waits = true;  // until a wait of 2 s was not enough
  size_t n = 0;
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
      const double now = std::chrono::duration<double>(Clock::now().time_since_epoch()).count();
      if (const std::optional<double> lv = watch.bank(bank, now)) played.levels++, played.level = *lv;
    }
  played.waited_s = std::chrono::duration<double>(waited).count();
  return played;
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
  // what it says of itself (the front end's part is renewed every 0.1 s)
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

// A watch in strips (low latency, Settings::strips): each frame comes as strips of kHdzStripRows rows (80 lines) down
// the picture, in order, each with the times of its own lines; and the pictures they finish are the whole-frame
// watch's, picture for picture. (A strip may be larger: one joins the one before it while that waits for a decoder
// that is behind, as under the thread sanitizer.)
static void a_watch_in_strips(const Banks &banks, const hdz::Mode &mode) {
  const auto hash = [](const uint8_t *p, size_t n) {
    uint64_t h = 1469598103934665603ull;
    for (size_t i = 0; i < n; i++) h = (h ^ p[i]) * 1099511628211ull;
    return h;
  };
  struct Got {
    std::vector<uint64_t> pictures;  // each finished picture's hash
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
        if (f.finished()) g.pictures.push_back(hash(f.data, size_t(f.width) * f.height * 4));
      });
      g.waited = play(watch, banks, 2).waited_s;
      std::this_thread::sleep_for(std::chrono::milliseconds(100));
      g.lost = watch.lost();
    }
  }
  const auto in_whole = [&](uint64_t h) { return std::count(got[0].pictures.begin(), got[0].pictures.end(), h) > 0; };
  const int same = static_cast<int>(std::count_if(got[1].pictures.begin(), got[1].pictures.end(), in_whole));
  if (g_verbose)
    std::printf("%s in strips: %zu pictures from %d strips (%d the whole-frame watch's), whole: %zu; lost %llu, %llu; "
                "banks waited %.0f, %.0f ms\n",
                mode.name, got[1].pictures.size(), got[1].parts, same, got[0].pictures.size(),
                (unsigned long long)got[1].lost, (unsigned long long)got[0].lost, got[1].waited * 1e3,
                got[0].waited * 1e3);
  CHECK(got[0].parts == static_cast<int>(got[0].pictures.size()));  // whole frames: one part each
  CHECK(got[1].pictures.size() >= got[0].pictures.size() * 9 / 10 && !got[1].pictures.empty());
  CHECK(same == static_cast<int>(got[1].pictures.size()));
  CHECK(got[1].parts >= static_cast<int>(got[1].pictures.size()) * 3);  // (9 a 720p60 frame when the decoder keeps up)
  CHECK(got[1].out_of_order == 0 && got[1].odd_size == 0 && got[1].bad_times == 0);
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
    for (size_t i = 0; i < 300 && i < banks.size(); i++) watch.bank(banks[i], 0);  // as fast as they go in
  }
  CHECK(frames >= 0);  // (it came back)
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
  a_watch_in_strips(banks, hdz::k720p60);
  a_watch_in_strips(banks_of_the_vtx(hdz::k540p90crop), hdz::k540p90crop);
  a_watch_that_falls_behind(banks);
  a_watch_cut_short(banks);
  std::printf("kp_hdz_watch_tests: %d checks, %d failed\n", g_checks, g_failed);
  return g_failed ? 1 : 0;
}
