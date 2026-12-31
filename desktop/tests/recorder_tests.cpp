// The DVR (record/). First what the recorder does with the decoder's pictures, with an encoder of the test's own: their
// places in time, a slow or a failing encoder, how a clip begins and ends, what is left in the folder; and the pictures
// themselves against the same sums done in doubles. Then clips by this computer's own encoder, looked at with ffprobe
// and ffmpeg, and on Windows with what Windows itself reads of them; clips whose app or encoder was ended in the
// middle, and files cut short: 77 where ffprobe and ffmpeg, or an encoder, are missing. By hand: "recorder_tests cost",
// what recording costs; "recorder_tests full <folder>", on a small disk.
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

#ifdef _WIN32
#include <windows.h>

#include <mfapi.h>
#include <mfidl.h>
#include <mfreadwrite.h>
#include <propsys.h>
#include <shobjidl.h>
#include <wrl/client.h>
#pragma comment(lib, "winmm")  // timeBeginPeriod
#define popen _popen
#define pclose _pclose
#else
#include <sys/resource.h>
#include <unistd.h>
#endif

#include "radio/thread_placement.h"
#include "record/clip_file.h"
#include "record/clip_fragments.h"
#include "record/clip_picture.h"
#include "record/clip_places.h"
#include "record/encoder.h"
#include "record/recorder.h"

using namespace kp::desk;  // (kp has a VideoStd of its own)
using kp::Frame, kp::PictureBuffer, kp::PictureInHand, kp::PictureLayer;
namespace fs = std::filesystem;
using Clock = std::chrono::steady_clock;

namespace {

int failures = 0;
#define CHECK(cond, ...)                                          \
  do {                                                            \
    if (!(cond)) {                                                \
      failures++;                                                 \
      std::printf("FAILED %s:%d: %s: ", __func__, __LINE__, #cond); \
      std::printf(__VA_ARGS__);                                   \
      std::printf("\n");                                          \
    }                                                             \
  } while (0)

void sleep_ms(double ms) { std::this_thread::sleep_for(std::chrono::duration<double, std::milli>(ms)); }
double now_s() { return std::chrono::duration<double>(Clock::now().time_since_epoch()).count(); }

// ---------------------------------------------------------------- a decoder's pictures

struct Colour {
  int r, g, b;
};
constexpr Colour kPatches[] = {{200, 40, 40},  {40, 180, 60},   {50, 60, 210},
                               {210, 200, 40}, {128, 128, 128}, {235, 235, 235}};
constexpr Colour kOsd{250, 30, 220};
constexpr int kBits = 12;

// Picture n: its number in black and white fields along the top, six fields of colour below, and a bar that moves.
void draw(uint8_t *px, int w, int h, int n) {
  const auto fill = [&](int x0, int x1, int y0, int y1, Colour c) {
    const uint32_t v = uint32_t(c.r) | uint32_t(c.g) << 8 | uint32_t(c.b) << 16 | 0xff000000u;
    for (int y = y0; y < y1; y++) {
      auto *line = reinterpret_cast<uint32_t *>(px + size_t(y) * w * 4);
      std::fill(line + x0, line + x1, v);
    }
  };
  for (int i = 0; i < kBits; i++) {
    const int v = n >> i & 1 ? 235 : 16;
    fill(w * i / kBits, w * (i + 1) / kBits, 0, h / 4, {v, v, v});
  }
  for (int i = 0; i < 6; i++) fill(w * i / 6, w * (i + 1) / 6, h / 4, h * 3 / 4, kPatches[i]);
  fill(0, w, h * 3 / 4, h, {60, 60, 60});
  const int at = n * 7 % (w - 24);
  fill(at, at + 24, h * 3 / 4, h, {220, 220, 220});
}

// HDZero's OSD: a field of one colour in the middle of the fourth patch
std::shared_ptr<PictureLayer> osd() {
  auto l = std::make_shared<PictureLayer>(1280, 720);
  l->draw(320, 400, [](uint8_t *px, int lo, int hi) {
    for (int y = lo; y < hi; y++)
      for (int x = 700; x < 780; x++) {
        uint8_t *p = px + (size_t(y) * 1280 + x) * 4;
        p[0] = kOsd.r, p[1] = kOsd.g, p[2] = kOsd.b, p[3] = 255;
      }
  });
  return l;
}

// As the decoders hand their pictures over: the storage of each finished one is offered, and may be swapped.
struct Decoder {
  Decoder(VideoStd std, Recorder &r) : in(info(std)), rec(r) {
    hand.now = std::make_shared<std::vector<uint8_t>>(size_t(in.width) * in.height * 4);
    hz = std == VideoStd::Ntsc ? 60000.0 / 1001 : in.fps;
  }
  // Picture n, taken at `at` seconds. True: the recorder has it.
  bool give(int n, double at) {
    draw(hand.now->data(), in.width, in.height, n);
    return offer(at);
  }
  // Picture n until the recorder takes it: a clip begins only once its encoder has opened, and this way it has them all
  // however slow the computer is. False: the clip is over, or it took none for two minutes.
  bool give_until_kept(int n, double at) {
    draw(hand.now->data(), in.width, in.height, n);
    for (const double end = now_s() + 120; now_s() < end && rec.making() && !rec.stopping(); sleep_ms(1))
      if (offer(at)) return true;
    return false;
  }
  bool offer(double at) {
    const Frame f{hand.now->data(), in.width, in.height, 0, in.height, {at - 0.01, at}, nullptr, layer};
    hand.finished();
    const auto t0 = Clock::now();
    const bool kept = hand.offer([&](const Frame &g, PictureBuffer &b) { rec.keep(g, b); }, f);
    calls++, waits += Clock::now() - t0 > std::chrono::milliseconds(3);
    return kept;
  }
  const VideoStdInfo &in;
  Recorder &rec;
  PictureInHand hand;
  std::shared_ptr<const PictureLayer> layer;
  double hz = 0;
  int calls = 0, waits = 0;  // keep() calls, and those that took longer than a swap can (or lost their core meanwhile)
};

// What became of a clip: done()'s word.
struct Done {
  std::mutex m;
  std::condition_variable cv;
  int times = 0;
  bool ok = false;
  std::string words;
  std::function<void(bool, std::string)> tell() {
    return [this](bool o, std::string w) {
      std::lock_guard l(m);
      times++, ok = o, words = std::move(w);
      cv.notify_all();
    };
  }
  bool wait(double s = 120) {
    std::unique_lock l(m);
    return cv.wait_for(l, std::chrono::duration<double>(s), [&] { return times > 0; });
  }
};

// A folder of the test's own, gone at the end
struct Folder {
  explicit Folder(const char *name) {
    p = fs::temp_directory_path() / (std::string("fpvdroid recorder tests ") + std::to_string(std::time(nullptr))) /
        name;
    fs::create_directories(p);
  }
  ~Folder() {
    std::error_code e;
    fs::remove_all(p, e);
    fs::remove(p.parent_path(), e);  // (the last one takes it)
  }
  std::string str() const { return utf8_of(p); }
  std::vector<std::string> files() const {
    std::vector<std::string> all;
    for (const auto &f : fs::directory_iterator(p)) all.push_back(utf8_of(f.path().filename()));
    std::sort(all.begin(), all.end());
    return all;
  }
  fs::path p;
};

// ---------------------------------------------------------------- an encoder of the test's own

struct Taken {
  std::mutex m;
  std::vector<int64_t> places;
  std::vector<int> numbers;  // of the pictures, read back from their fields
  std::vector<ClipFormat> formats;
  std::vector<EncoderKind> kinds;  // what each clip was made with
  int opened = 0, finished = 0;
  int not_normal = 0;  // pictures that came on a thread of another priority than normal (Windows)
};
struct Ways {
  double open_ms = 0, frame_ms = 0;
  bool no_h265 = false, no_hardware = false, none = false, sixteens = false, no_file = false;
  bool h265_trial_only = false;  // the H.265 one takes the trial, and no clip
  int fails_at = -1;         // its n-th picture is refused
  bool never_whole = false;  // finish() fails
  bool mp4 = false;          // ... but what it leaves in the file is an MP4 of two seconds
  size_t bytes = 7;          // written for each picture
};

std::string small_mp4(double seconds, bool wide_header);

int number_of(const uint8_t *luma, int w, int h) {
  int n = 0;
  for (int i = 0; i < kBits; i++) n |= (luma[size_t(h / 8) * w + w * (2 * i + 1) / (2 * kBits)] > 128) << i;
  return n;
}

class TestEncoder : public Encoder {
public:
  TestEncoder(Taken &t, const Ways &w, EncoderKind kind) : _t(t), _w(w), _kind(kind) {}
  bool open(const ClipFormat &f, const std::string &path) override {
    const bool hardware = _kind != EncoderKind::Processor, h265 = _kind == EncoderKind::ChipH265;
    if (_w.none || (_w.no_hardware && hardware) || (_w.sixteens && hardware && f.height % 16)) return false;
    if (h265 && (_w.no_h265 || (_w.h265_trial_only && !path.empty()))) return false;
    _f = f, _trial = path.empty(), _path = path;
    if (_trial) return true;
    sleep_ms(_w.open_ms);
    _file.open(path_of(path), std::ios::binary);
    std::lock_guard l(_t.m);
    _t.opened++, _t.formats.push_back(f), _t.kinds.push_back(_kind);
    return _file.good();
  }
  bool frame(const uint8_t *nv12, int64_t n) override {
    if (_trial) return true;
    sleep_ms(_w.frame_ms);
    std::lock_guard l(_t.m);
#ifdef _WIN32
    _t.not_normal += GetThreadPriority(GetCurrentThread()) != THREAD_PRIORITY_NORMAL;
#endif
    if (_count++ == _w.fails_at) return false;
    _t.places.push_back(n), _t.numbers.push_back(number_of(nv12, _f.width, _f.height));
    _file << std::string(_w.bytes, 'p');
    return _file.good();
  }
  bool finish() override {
    _file.close();
    if (_w.mp4 && !_trial) std::ofstream(path_of(_path), std::ios::binary) << small_mp4(2, false);
    if (!_trial) _t.finished++;
    return _trial || !_w.never_whole;
  }
  std::string name() const override {
    return _kind == EncoderKind::ChipH265 ? "test, H.265" : _kind == EncoderKind::ChipH264 ? "test, H.264"
                                                                                           : "test, software";
  }

private:
  Taken &_t;
  const Ways _w;
  const EncoderKind _kind;
  bool _trial = false;
  int _count = 0;
  ClipFormat _f;
  std::string _path;
  std::ofstream _file;
};
std::unique_ptr<Recorder> test_recorder(Taken &t, const Ways &w) {
  return make_recorder([&t, w](EncoderKind kind) { return std::make_unique<TestEncoder>(t, w, kind); });
}

constexpr ClipBitrate kBitrate{7000000, 8000000};
ClipSpec spec_of(VideoStd std, const Folder &f, bool wide = false, bool with_osd = true) {
  return {std, wide, with_osd, kBitrate, f.str()};
}
// The system's encoder of that kind, and no other
EncoderMaker only(EncoderKind kind) {
  return [kind](EncoderKind k) { return k == kind ? make_encoder(k) : nullptr; };
}
const char *said(EncoderKind kind) {
  return kind == EncoderKind::ChipH265 ? "H.265" : kind == EncoderKind::ChipH264 ? "H.264" : "software";
}

// ---------------------------------------------------------------- the recorder

void places_on_the_grid() {
  // A camera a thousandth slow, its times a few milliseconds uneven: one place each, for as long as it goes on
  uint32_t seed = 7;
  const auto uneven = [&] { return ((seed = seed * 1664525u + 1013904223u) >> 16) / 65536.0 - 0.5; };
  for (const double hz : {60000 / 1001.0, 50.0, 90.0, 30.0}) {
    ClipPlaces p(hz);
    int64_t want = 0, wrong = 0;
    for (int i = 0; i < 100000; i++, want++)
      wrong += p.next(int64_t((1000 + i / (hz * 0.999) + uneven() * 0.004) * 1e9)) != want;
    CHECK(wrong == 0, "%.2f Hz: %lld of 100000 pictures not one after the other", hz, static_cast<long long>(wrong));
  }
  // Pictures left out leave their places out, a long loss as well; one that comes at the same time has the next place
  ClipPlaces p(50);
  std::vector<int64_t> got;
  for (const double at : {10.0, 10.02, 10.08, 10.10, 20.10, 20.12, 20.12, 20.14})
    got.push_back(p.next(int64_t(at * 1e9)));
  CHECK((got == std::vector<int64_t>{0, 1, 4, 5, 505, 506, 507, 508}), "places %lld %lld %lld %lld %lld %lld %lld",
        (long long)got[1], (long long)got[2], (long long)got[3], (long long)got[4], (long long)got[5],
        (long long)got[6], (long long)got[7]);
}

void a_clip_has_every_picture_in_its_place() {
  Folder f("places");
  Taken t;
  auto r = test_recorder(t, {.open_ms = 100});
  Done d;
  CHECK(!r->making() && !r->stopping(), "a clip before there was one");
  CHECK(r->start(spec_of(VideoStd::Ntsc, f, true), d.tell()).empty(), "refused");
  CHECK(r->making(), "not making");
  CHECK(!r->start(spec_of(VideoStd::Ntsc, f), {}).empty(), "a second clip beside the first");
  Decoder dec(VideoStd::Ntsc, *r);
  CHECK(!dec.give(0, 100), "a picture taken before the encoder was open");
  CHECK(dec.give_until_kept(1, 100), "no picture taken");
  int given = 1;
  for (int i = 2; i <= 200; i++) {
    if (i >= 50 && i < 60) continue;  // ten the decoder did not have
    sleep_ms(5);
    given += dec.give(i, 100 + (i - 1) / dec.hz);
  }
  CHECK(given > 3, "%d of 190 pictures taken", given);  // (all of them, on a computer with nothing else to do)
  CHECK(f.files().size() == 1 && f.files()[0].ends_with(".mp4.part"), "the clip under way is not hidden as a .part");
  CHECK(clips_in(f.str()).empty(), "a clip is counted before it is whole");
  r->stop();
  CHECK(r->stopping() || !r->making(), "told to stop, and not stopping");
  CHECK(!dec.give(201, 104), "a picture taken after the stop");
  CHECK(d.wait() && d.ok && d.words.starts_with("Saved fpvDROID "), "done: %s", d.words.c_str());
  CHECK(!r->making() && !r->stopping(), "still making after done");
  CHECK(dec.waits * 20 <= dec.calls, "the decoder waited at %d of %d pictures", dec.waits, dec.calls);
  CHECK(int(t.numbers.size()) == given && int(t.places.size()) == given, "%zu pictures of %d", t.numbers.size(), given);
  for (size_t i = 0; i < t.numbers.size(); i++)
    if (t.places[i] != t.numbers[i] - 1) {
      CHECK(false, "picture %d is at place %lld", t.numbers[i], static_cast<long long>(t.places[i]));
      break;
    }
  CHECK(t.formats.size() == 1 && t.formats[0].width == 860 && t.formats[0].height == 484 &&
            std::abs(t.formats[0].rate.hz() - 59.94) < 0.001 && t.kinds[0] == EncoderKind::ChipH265 &&
            t.formats[0].bitrate_bps == kBitrate.h265, "the clip's format");
  const auto files = f.files();
  CHECK(files.size() == 1 && files[0].ends_with(".mp4") && d.words.starts_with("Saved " + files[0]), "%zu files",
        files.size());
  CHECK(d.times == 1, "done %d times", d.times);
  // (Windows: below normal a busy computer leaves the clip's thread no time, and the live picture gains nothing)
  CHECK(t.not_normal == 0, "%d pictures were encoded at another priority than normal", t.not_normal);
}

void a_slow_encoder_costs_pictures_and_no_time() {
  Folder f("slow");
  Taken t;
  auto r = test_recorder(t, {.frame_ms = 150});
  Done d;
  r->start(spec_of(VideoStd::Hdz540p90, f), d.tell());
  Decoder dec(VideoStd::Hdz540p90, *r);
  CHECK(dec.give_until_kept(0, 50), "no picture taken");
  int kept = 1;
  for (int i = 1; i < 90; i++) {
    sleep_ms(1000 / 90.0);
    kept += dec.give(i, 50 + i / 90.0);
  }
  const auto t0 = Clock::now();
  r->stop();
  CHECK(Clock::now() - t0 < std::chrono::milliseconds(30), "stop() waited for the encoder");
  CHECK(r->stopping() && r->making(), "stopped, with pictures still to save");
  CHECK(d.wait() && d.ok, "done: %s", d.words.c_str());
  CHECK(kept < 80 && kept > 3, "%d pictures taken", kept);
  CHECK(int(t.numbers.size()) == kept, "%zu pictures of %d", t.numbers.size(), kept);
  CHECK(d.words.find("(" + std::to_string(90 - kept) + " DVR frames dropped)") != std::string::npos, "%d kept: %s",
        kept, d.words.c_str());
  for (size_t i = 0; i < t.numbers.size(); i++)
    if (t.places[i] != t.numbers[i]) {
      CHECK(false, "picture %d is at place %lld", t.numbers[i], static_cast<long long>(t.places[i]));
      break;
    }
  CHECK(dec.waits * 20 <= dec.calls, "the decoder waited at %d of %d pictures", dec.waits, dec.calls);
}

void how_a_clip_ends() {
  Folder f("ends");
  Taken t;
  auto r = test_recorder(t, {.open_ms = 50});
  {  // at once: no picture, and nothing left
    Done d;
    r->start(spec_of(VideoStd::Pal, f), d.tell());
    r->stop();
    CHECK(d.wait() && !d.ok && d.words == "DVR: No complete pictures to save", "done: %s", d.words.c_str());
    CHECK(f.files().empty(), "%zu files left", f.files().size());
  }
  {  // the picture is of another size: the clip has those before it
    Done d;
    r->start(spec_of(VideoStd::Pal, f), d.tell());
    Decoder pal(VideoStd::Pal, *r), ntsc(VideoStd::Ntsc, *r);
    pal.give_until_kept(1, 10), pal.give(2, 10.02);
    CHECK(!ntsc.give(3, 10.04), "another standard's picture taken");
    CHECK(!pal.give(4, 10.06), "a picture taken after the clip's end");
    CHECK(d.wait() && d.ok, "done: %s", d.words.c_str());
    CHECK((t.numbers == std::vector<int>{1, 2}), "%zu pictures", t.numbers.size());
  }
  {  // the radio sends the picture elsewhere
    Done d;
    r->start(spec_of(VideoStd::Pal, f), d.tell());
    Decoder pal(VideoStd::Pal, *r);
    pal.give_until_kept(1, 10);
    r->feed_ends();
    CHECK(!pal.give(2, 10.02), "a picture taken after the feed's end");
    CHECK(d.wait() && d.ok, "done: %s", d.words.c_str());
  }
  {  // the next clip while the word of the last is still being taken in, which waits for whoever starts it
    std::atomic<bool> started{false}, in_time{false};
    Done d1, d2;
    auto first = d1.tell();
    r->start(spec_of(VideoStd::Pal, f), [&](bool ok, std::string w) {
      for (const double end = now_s() + 20; now_s() < end && !started; sleep_ms(1)) {
      }
      in_time = started.load();
      first(ok, w);
    });
    r->stop();
    while (r->making()) sleep_ms(1);
    CHECK(r->start(spec_of(VideoStd::Pal, f), d2.tell()).empty(), "refused");
    started = true;
    CHECK(d1.wait() && in_time, "start() waited for the last clip's done()");
    r->stop();
    CHECK(d2.wait(), "no word of the second");
  }
  {  // another from within done(), and the recorder gone while it is made: it is saved first
    Done d1, d2;
    auto first = d1.tell();
    std::string refused = "?";
    r->start(spec_of(VideoStd::Pal, f), [&](bool ok, std::string w) {
      refused = r->start(spec_of(VideoStd::Pal, f), d2.tell());
      first(ok, w);
    });
    Decoder pal(VideoStd::Pal, *r);
    pal.give_until_kept(1, 10);
    r->stop();
    CHECK(d1.wait() && d1.ok && refused.empty(), "done: %s, then: %s", d1.words.c_str(), refused.c_str());
    pal.give_until_kept(5, 20);
    r.reset();
    CHECK(d2.times == 1 && d2.ok, "a clip was lost with the recorder: %s", d2.words.c_str());
    // ... and the word of the last clip begins no other
    auto last = test_recorder(t, {});
    std::string late = "";
    Recorder *raw = last.get();
    last->start(spec_of(VideoStd::Pal, f),
                [&, raw](bool, std::string) { late = raw->start(spec_of(VideoStd::Pal, f), {}); });
    last.reset();
    CHECK(!late.empty(), "a clip begun as the recorder went");
    CHECK(t.numbers.back() == 5, "the last picture is %d", t.numbers.back());
  }
  CHECK(f.files().size() == 4 && clips_in(f.str()).size() == 4, "%zu files of 4",
        f.files().size());  // (all of one second)
}

void encoders_that_fail() {
  Folder f("fails");
  const auto clip = [&](const Ways &w, Taken &t, Done &d, VideoStd std = VideoStd::Ntsc) {
    auto r = test_recorder(t, w);
    const std::string name = r->encoder().name;
    r->start(spec_of(std, f), d.tell());
    Decoder dec(std, *r);
    for (int i = 0; i < 10 && r->making(); i++) dec.give_until_kept(i, 5 + i / dec.hz);
    r->stop();
    d.wait();
    return name;
  };
  {
    Taken t;
    Done d;
    CHECK(clip({.no_hardware = true}, t, d) == "test, software" && d.ok && t.kinds[0] == EncoderKind::Processor &&
              t.formats[0].bitrate_bps == kBitrate.h264, "no hardware: %s", d.words.c_str());
  }
  {  // a graphics chip without H.265: H.264 of the chip's, at the bitrate that needs
    Taken t;
    Done d;
    CHECK(clip({.no_h265 = true}, t, d) == "test, H.264" && d.ok && t.kinds[0] == EncoderKind::ChipH264 &&
              t.formats[0].bitrate_bps == kBitrate.h264, "no H.265: %s", d.words.c_str());
  }
  {  // ... and one whose H.265 encoder takes the trial, but not the clip
    Taken t;
    Done d;
    CHECK(clip({.h265_trial_only = true}, t, d) == "test, H.265" && d.ok && t.kinds[0] == EncoderKind::ChipH264 &&
              t.formats[0].bitrate_bps == kBitrate.h264 && t.formats[0].height == 484, "a clip refused: %s",
          d.words.c_str());
  }
  {  // one that takes only multiples of 16: fewer lines, before the processor's
    Taken t;
    Done d;
    clip({.sixteens = true}, t, d);
    CHECK(d.ok && t.kinds[0] == EncoderKind::ChipH265 && t.formats[0].width == 640 &&
              t.formats[0].height == 480, "16s: %s", d.words.c_str());
    CHECK(t.numbers.size() == 10 && t.numbers[3] == 3, "its pictures");
  }
  {  // it fails part-way: what it had is kept
    Taken t;
    Done d;
    clip({.fails_at = 4}, t, d);
    CHECK(d.ok && d.words.starts_with("DVR: Cannot submit picture to encoder. Saved fpvDROID "), "%s", d.words.c_str());
  }
  {  // it never ends its file, which is one that can be read all the same: kept
    Taken t;
    Done d;
    clip({.never_whole = true, .mp4 = true}, t, d);
    CHECK(d.ok && d.words.starts_with("DVR: Encoder timed out finishing the clip. Saved fpvDROID "), "%s",
          d.words.c_str());
  }
  {  // ... as Windows' does once it has failed at a picture
    Taken t;
    Done d;
    clip({.fails_at = 4, .never_whole = true, .mp4 = true}, t, d);
    CHECK(d.ok && d.words.starts_with("DVR: Cannot submit picture to encoder. Saved fpvDROID "), "%s", d.words.c_str());
  }
  const size_t before = f.files().size();
  CHECK(before == 7 && clips_in(f.str()).size() == 7, "%zu files", before);
  {  // what it leaves cannot be read: nothing
    Taken t;
    Done d;
    clip({.never_whole = true}, t, d);
    CHECK(!d.ok && d.words.starts_with("DVR: Encoder timed out finishing the clip"), "a clip that is not whole: %s",
          d.words.c_str());
  }
  {
    Taken t;
    Done d;
    CHECK(clip({.fails_at = 0}, t, d).size() && !d.ok, "an empty clip was saved");
  }
  {
    Taken t;
    Done d;
    auto r = test_recorder(t, {.none = true});
    CHECK(r->encoder().name.empty(), "an encoder where there is none");
    r->start(spec_of(VideoStd::Ntsc, f), d.tell());
    CHECK(d.wait() && !d.ok, "a clip without an encoder");
  }
  CHECK(f.files().size() == before, "a failed clip left a file: %zu, %zu before", f.files().size(), before);
}

// By hand, on a disk with little more than 300 MB free: the clip ends by itself while there is still room to save it,
// and the next does not begin.
void a_disk_that_fills_up(const std::string &folder) {
  Taken t;
  auto r = test_recorder(t, {.bytes = 200000});
  ClipSpec s{VideoStd::Pal, false, true, kBitrate, folder};
  Done d1, d2;
  r->start(s, d1.tell());
  Decoder pal(VideoStd::Pal, *r);
  for (int i = 0; r->making() && i < 3000; i++) sleep_ms(5), pal.give(i % 4000, 10 + i / 50.0);
  r->stop();
  CHECK(d1.wait() && d1.ok && d1.words.starts_with("DVR: The disk is almost full. Saved "), "%s", d1.words.c_str());
  r->start(s, d2.tell());
  CHECK(d2.wait() && !d2.ok && d2.words == "DVR: The disk is almost full", "%s", d2.words.c_str());
  CHECK(clips_in(folder).size() == 1, "%zu clips", clips_in(folder).size());
  std::printf("a full disk: %s\n", d1.words.c_str());
}

void folders_that_cannot_be_written() {
  Folder f("folders");
  Taken t;
  auto r = test_recorder(t, {});
  const auto refused = [&](const std::string &folder) {
    Done d;
    ClipSpec s = spec_of(VideoStd::Pal, f);
    s.folder = folder;
    r->start(s, d.tell());
    return d.wait() && !d.ok && d.words == "DVR: Cannot create DVR file";
  };
  std::ofstream(f.p / "a file") << "no folder";
  CHECK(refused(f.str() + "/a file"), "a file for a folder");
  CHECK(refused(f.str() + "/a file/below"), "a folder below a file");
  CHECK(refused(""), "no folder named");
#ifndef _WIN32  // (Windows' read-only folders take files)
  fs::create_directory(f.p / "locked");
  fs::permissions(f.p / "locked", fs::perms::owner_read | fs::perms::owner_exec);
  if (geteuid() != 0) CHECK(refused(f.str() + "/locked"), "a read-only folder");
  fs::permissions(f.p / "locked", fs::perms::owner_all);
#endif
  CHECK(t.opened == 0, "an encoder was opened for nothing");
  // One that is not there yet is made, whatever letters it has
  Done d;
  ClipSpec s = spec_of(VideoStd::Pal, f);
  s.folder = f.str() + "/Vid\xc3\xa9os \xe5\xbd\xb1/fpvDROID";
  r->start(s, d.tell());
  Decoder pal(VideoStd::Pal, *r);
  pal.give_until_kept(1, 10);
  r->stop();
  CHECK(d.wait() && d.ok && clips_in(s.folder).size() == 1, "a new folder: %s", d.words.c_str());
}

std::string big_endian(uint64_t v, int bytes) {
  std::string s;
  for (int i = bytes - 1; i >= 0; i--) s += char(v >> (8 * i));
  return s;
}
std::string mp4_box(const char *kind, const std::string &body) { return big_endian(body.size() + 8, 4) + kind + body; }

// The bytes of an MP4 whose header says so long a clip
std::string small_mp4(double seconds, bool wide_header) {
  std::string mvhd(wide_header ? 112 : 100, '\0');
  const auto put = [&](size_t at, uint64_t v, int n) {
    for (int i = 0; i < n; i++) mvhd[at + i] = char(v >> (8 * (n - 1 - i)));
  };
  mvhd[0] = wide_header;
  put(wide_header ? 20 : 12, 1000, 4);
  put(wide_header ? 24 : 16, uint64_t(seconds * 1000), wide_header ? 8 : 4);
  // (mdat with its size in 64 bits, as a long clip's)
  std::string mdat{"\0\0\0\1mdat\0\0\0\0\0\0\0\x18pictures", 24};
  return mp4_box("ftyp", "isom") + mdat + mp4_box("moov", mp4_box("free", "x") + mp4_box("mvhd", mvhd));
}

// The bytes of a clip in fragments, as ffmpeg lays them out: so many of a second each, of ten pictures of 1000 bytes
std::string small_fragments(int fragments) {
  const auto none = [](size_t n) { return std::string(n, '\0'); };
  const std::string track =
      mp4_box("tkhd", none(12) + big_endian(1, 4) + none(68)) +
      mp4_box("mdia", mp4_box("mdhd", none(12) + big_endian(1000, 4) + none(8)) +
                          mp4_box("minf", mp4_box("stbl", mp4_box("stsz", none(12)))));
  // (what a fragment does not say of its pictures: a tenth of a second and 1000 bytes each, and no key frame)
  const std::string usual = none(4) + big_endian(1, 4) + big_endian(1, 4) + big_endian(100, 4) + big_endian(1000, 4) +
                            big_endian(0x01010000, 4);
  std::string s = mp4_box("ftyp", "isom") +
                  mp4_box("moov", mp4_box("mvhd", none(12) + big_endian(1000, 4) + none(84)) + mp4_box("trak", track) +
                                      mp4_box("mvex", mp4_box("trex", usual)));
  // (ten pictures, the first a key frame; their bytes begin 88 + 8 after the moof does)
  const std::string run = big_endian(0x000005, 4) + big_endian(10, 4) + big_endian(96, 4) + big_endian(0x02000000, 4);
  for (int i = 0; i < fragments; i++) {
    const std::string about = mp4_box("tfhd", big_endian(0x020000, 4) + big_endian(1, 4)) +
                              mp4_box("tfdt", none(4) + big_endian(i * 1000, 4)) + mp4_box("trun", run);
    s += mp4_box("moof", mp4_box("mfhd", none(4) + big_endian(i + 1, 4)) + mp4_box("traf", about));
    s += mp4_box("mdat", std::string(10 * 1000, char('a' + i)));
  }
  return s;
}

void the_folder_as_the_app_sees_it() {
  Folder f("list");
  const auto put = [&](const char *name, const std::string &bytes, int minutes_ago) {
    std::ofstream(f.p / name, std::ios::binary) << bytes;
    fs::last_write_time(f.p / name, fs::file_time_type::clock::now() - std::chrono::minutes(minutes_ago));
  };
  put("fpvDROID 2026-12-25 10.00.00.mp4", small_mp4(12.5, false), 30);
  put("fpvDROID 2026-12-24 10.00.00.mp4", small_mp4(90, true), 60);
  put("fpvDROID 2026-12-23 10.00.00.mp4", "not an mp4 at all", 90);
  put("holiday.mp4", small_mp4(5, false), 5);
  // What a crash left, as the app finds it when it is started again at once
  put("fpvDROID 2026-12-25 11.00.00.mp4.part", small_mp4(7, false), 0);  // whole, but for its name
  put("fpvDROID 2026-12-25 12.00.00.mp4.part", "half an mp4", 40);
  put("fpvDROID 2026-12-25 13.00.00.mp4.part", "being written", 0);  // (another fpvDROID may be at it)
  put("fpvDROID 2026-12-24 10.00.00.mp4.part", small_mp4(4, false), 60);  // whole, and its name is taken
  // ... and what is not the app's, though it begins and ends as its clips do: a download that waits to go on
  put("fpvDROID review by somebody.mp4.part", small_mp4(7, false), 24 * 60);
  put("fpvDROID.v2.edit.mp4.part", "half a download", 24 * 60);
  // ... nor a leftover: the clip this process is making, between its encoder's end and its name
  PartFile mine(f.str(), std::time(nullptr));
  std::ofstream(path_of(mine.part()), std::ios::binary) << small_mp4(3, false);
  auto c = clips_in(f.str());  // the first look into the folder
  CHECK(c.size() == 4, "%zu clips of 4", c.size());
  if (c.size() == 4) {
    CHECK(c[0].seconds == 0 && c[1].seconds == 90 && c[2].seconds == 12.5 && c[3].seconds == 7, "lengths %g %g %g %g",
          c[0].seconds, c[1].seconds, c[2].seconds, c[3].seconds);
    CHECK(c[2].bytes == int64_t(small_mp4(12.5, false).size()), "%lld bytes", static_cast<long long>(c[2].bytes));
    CHECK(std::abs(double(std::time(nullptr) - c[2].modified) - 1800) < 60, "its date");
  }
  CHECK(fs::exists(f.p / "fpvDROID 2026-12-25 11.00.00.mp4"), "a whole clip was not given its name at once");
  CHECK(!fs::exists(f.p / "fpvDROID 2026-12-25 12.00.00.mp4.part"), "half a clip, long left, is still there");
  CHECK(fs::exists(f.p / "fpvDROID 2026-12-25 13.00.00.mp4.part"), "a clip under way was deleted");
  CHECK(fs::exists(f.p / "fpvDROID 2026-12-24 10.00.00.mp4.part"), "a clip with pictures in it was deleted");
  CHECK(fs::exists(f.p / "fpvDROID review by somebody.mp4.part") && fs::exists(f.p / "fpvDROID.v2.edit.mp4.part"),
        "a file that is not the app's was taken");
  CHECK(fs::exists(path_of(mine.part())), "this process's own clip was taken for a leftover");
  CHECK(mine.publish() && clips_in(f.str()).size() == 5, "its name");
  // Only the first look does that; later, a clip's start
  put("fpvDROID 2026-12-25 14.00.00.mp4.part", small_mp4(3, false), 0);
  CHECK(clips_in(f.str()).size() == 5, "every count looks for leftovers");
  clear_leftovers(f.str());
  CHECK(clips_in(f.str()).size() == 6 && f.files().size() == 11, "%zu files", f.files().size());
  CHECK(clips_in(f.str() + "/not there").empty(), "clips in no folder");
}

// A clip in fragments that a crash left, long ago, and that cannot be written, or not read all of it, just now: that is
// no clip without pictures, nor one that ends there. It stays as it is, and is taken up another time.
void a_clip_that_cannot_be_read_just_now() {
  Folder f("out of reach");
  const std::string written = small_fragments(5), name = "fpvDROID 2026-12-25 15.00.00.mp4";
  const fs::path part = f.p / (name + ".part"), whole = f.p / name;
  const auto bytes = [&] {
    std::ifstream in(part, std::ios::binary);
    return std::string((std::istreambuf_iterator<char>(in)), {});
  };
  // reach: takes it out of reach, and gives back what puts it in reach again
  const auto stays = [&](const char *why, const std::function<std::function<void()>()> &reach) {
    std::error_code e;
    fs::remove(whole, e);
    std::ofstream(part, std::ios::binary) << written;
    fs::last_write_time(part, fs::file_time_type::clock::now() - std::chrono::minutes(11));
    const std::function<void()> back = reach();
    const double seconds = mp4_made_whole(part);
    clear_leftovers(f.str());
    back();
    CHECK(seconds < 0 && f.files() == std::vector<std::string>{name + ".part"} && bytes() == written,
          "%s: %.3f s, %zu files, %s", why, seconds, f.files().size(), bytes() == written ? "as it was" : "changed");
    clear_leftovers(f.str());
    CHECK(f.files() == std::vector<std::string>{name} && mp4_seconds(whole) == 5, "%s, and then not: %.3f s", why,
          mp4_seconds(whole));
  };
#ifndef __APPLE__  // (where no clip is in fragments, and a file does not say it)
  stays("another program is writing it", [&]() -> std::function<void()> {
    const auto other = std::make_shared<std::fstream>(part, std::ios::in | std::ios::out | std::ios::binary);
    return [other] { other->close(); };
  });
#endif
#ifndef _WIN32
  if (geteuid() != 0)  // (who may write everything)
#endif
    stays("read-only", [&]() -> std::function<void()> {
      fs::permissions(part, fs::perms::owner_read);
      return [&] {
        std::error_code e;
        fs::permissions(part, fs::perms::owner_all, e);
      };
    });
#ifdef _WIN32
  // (a part of it that another program has locked reads as a bad place on the disk does)
  const auto locked = [&](size_t at, size_t n) {
    return [&, at, n]() -> std::function<void()> {
      const HANDLE h = CreateFileW(part.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                                   nullptr, OPEN_EXISTING, 0, nullptr);
      CHECK(LockFile(h, DWORD(at), 0, DWORD(n), 0), "the test's own lock");
      return [h] { CloseHandle(h); };
    };
  };
  constexpr size_t kFragment = 88 + 8 + 10 * 1000;  // (small_fragments')
  stays("its header cannot be read", locked(0, 1000));
  stays("its third fragment cannot be read", locked(written.size() - 3 * kFragment + 2000, 1));
#endif
}

#ifdef _WIN32
// Another program (a scanner, a backup) has the clip's file open when it is to get its name, in the way that keeps
// Windows from renaming it: for a moment, and for longer than the recorder waits.
void a_clip_that_another_program_holds() {
  Folder f("held");
  for (const int ms : {300, 4500}) {
    Taken t;
    auto r = test_recorder(t, {});
    Done d;
    r->start(spec_of(VideoStd::Pal, f), d.tell());
    Decoder pal(VideoStd::Pal, *r);
    pal.give_until_kept(1, 10);
    fs::path part;
    for (const auto &name : f.files())
      if (name.ends_with(".part")) part = f.p / path_of(name);
    const HANDLE held =
        CreateFileW(part.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, 0, nullptr);
    CHECK(held != INVALID_HANDLE_VALUE, "the test's own handle");
    std::thread lets_go([&] {
      sleep_ms(ms);
      CloseHandle(held);
    });
    r->stop();
    d.wait();
    const std::string name = utf8_of(part.filename());
    if (ms < 1000) {
      CHECK(d.ok && d.words == "Saved " + name.substr(0, name.size() - 5) && !fs::exists(part), "held %d ms: %s", ms,
            d.words.c_str());
    } else {  // it is whole all the same: not deleted, and said where it is
      CHECK(d.ok && d.words == "DVR: Cannot finish DVR file. Saved " + name && fs::exists(part), "held %d ms: %s", ms,
            d.words.c_str());
    }
    lets_go.join();
  }
  CHECK(f.files().size() == 2, "%zu files", f.files().size());
}
#endif

// ---------------------------------------------------------------- the pictures

double lanczos3(double x) {
  constexpr double kPi = 3.14159265358979323846;
  if (std::abs(x) < 1e-12) return 1;
  if (std::abs(x) >= 3) return 0;
  return std::sin(kPi * x) / (kPi * x) * std::sin(kPi * x / 3) / (kPi * x / 3);
}

// Noise, hard edges and an OSD through ClipPicture against the same in doubles, for every raster a clip has.
void pictures_against_the_definition() {
  struct Case {
    int w, h, out_w, out_h;
    bool bt709 = false;
  };
  for (const Case c : {Case{720, 484, 646, 484}, {720, 484, 860, 484}, {720, 484, 640, 480}, {720, 484, 864, 480},
                       {720, 576, 768, 576}, {720, 576, 1024, 576}, {960, 720, 960, 720}, {960, 720, 1280, 720},
                       {720, 536, 720, 528}, {1440, 1080, 1920, 1080}, {960, 720, 960, 720, true}}) {
    CHECK(ClipPicture::takes(c.w, c.out_w), "%d to %d", c.w, c.out_w);
    std::vector<uint8_t> px(size_t(c.w) * c.h * 4);
    uint32_t seed = 99;
    for (size_t i = 0; i < px.size(); i++) {
      const size_t x = i / 4 % c.w, y = i / 4 / c.w;
      px[i] = y % 7 == 3 ? (x / 5 % 2 ? 255 : 0) : uint8_t((seed = seed * 1664525u + 1013904223u) >> 24);
    }
    auto layer = std::make_shared<PictureLayer>(1280, 720);
    layer->draw(100, 260, [](uint8_t *p, int lo, int hi) {
      for (int y = lo; y < hi; y++)
        for (int x = 200; x < 900; x++)
          if ((x / 9 + y / 11) % 3 == 0) {
            uint8_t *q = p + (size_t(y) * 1280 + x) * 4;
            q[0] = 255, q[1] = uint8_t(x), q[2] = uint8_t(y), q[3] = 255;
          }
    });
    // each column's weights over the input's
    std::vector<std::vector<double>> weight(c.out_w, std::vector<double>(c.w, 0));
    const double scale = double(c.w) / c.out_w, stretch = std::max(scale, 1.0);
    for (int o = 0; o < c.out_w; o++) {
      const double centre = (o + 0.5) * scale - 0.5;
      double sum = 0;
      for (int i = int(std::floor(centre - 3 * stretch)); i <= int(std::ceil(centre + 3 * stretch)); i++) {
        const double v = c.w == c.out_w ? i == o : lanczos3((i - centre) / stretch);
        weight[o][std::clamp(i, 0, c.w - 1)] += v, sum += v;
      }
      for (auto &v : weight[o]) v /= sum;
    }
    std::vector<uint8_t> layer_px;
    uint64_t seen = 0;
    layer_px.resize(1280 * 720 * 4);
    layer->changes(seen, [&](int lo, int hi, const uint8_t *p) {
      std::memcpy(layer_px.data() + size_t(lo) * 1280 * 4, p, size_t(hi - lo) * 1280 * 4);
    });
    const int first = (c.h - c.out_h) / 2;
    const auto want = [&](int o, int y, int ch) {  // the clip's R, G or B
      const int row = first + y;
      double v = 0;
      const int from = std::max(int(o * scale) - 8, 0), to = std::min(int(o * scale) + 10, c.w);
      for (int i = from; i < to; i++) v += weight[o][i] * px[(size_t(row) * c.w + i) * 4 + ch];
      v = std::clamp(v, 0.0, 255.0);
      const double lx = std::clamp((o + 0.5) * 1280 / c.out_w - 0.5, 0.0, 1279.0);
      const double ly = std::clamp((row + 0.5) * 720 / c.h - 0.5, 0.0, 719.0);
      const int x0 = int(lx), y0 = int(ly), x1 = std::min(x0 + 1, 1279), y1 = std::min(y0 + 1, 719);
      const auto at = [&](int k) {
        const auto p = [&](int x, int yy) { return double(layer_px[(size_t(yy) * 1280 + x) * 4 + k]); };
        return (p(x0, y0) * (1 - lx + x0) + p(x1, y0) * (lx - x0)) * (1 - ly + y0) +
               (p(x0, y1) * (1 - lx + x0) + p(x1, y1) * (lx - x0)) * (ly - y0);
      };
      return std::min(v * (1 - at(3) / 255) + at(ch), 255.0);
    };
    const double red = c.bt709 ? 0.2126 : 0.299, blue = c.bt709 ? 0.0722 : 0.114, green = 1 - red - blue;
    ClipPicture picture(c.w, c.h, c.out_w, c.out_h, c.bt709);
    std::vector<uint8_t> got(size_t(c.out_w) * c.out_h * 3 / 2);
    picture.make(px.data(), nullptr, got.data());
    picture.make(px.data(), layer, got.data());
    double worst_y = 0, worst_c = 0;
    for (int y = 0; y < c.out_h; y += y < 200 ? 1 : 13)
      for (int o = 0; o < c.out_w; o += 1) {
        const double r = want(o, y, 0), g = want(o, y, 1), b = want(o, y, 2);
        const double luma = 16 + 219 / 255.0 * (red * r + green * g + blue * b);
        worst_y = std::max(worst_y, std::abs(luma - got[size_t(y) * c.out_w + o]));
      }
    for (int y = 0; y < c.out_h; y += y < 200 ? 2 : 26)
      for (int o = 0; o < c.out_w; o += 2) {
        double s[3] = {};
        for (int ch = 0; ch < 3; ch++)
          for (int dx = -1; dx <= 1; dx++)
            for (int dy = 0; dy < 2; dy++)
              s[ch] += want(std::clamp(o + dx, 0, c.out_w - 1), y + dy, ch) * (dx ? 1 : 2) / 8;
        const double luma = red * s[0] + green * s[1] + blue * s[2];
        const uint8_t *uv = got.data() + size_t(c.out_w) * c.out_h + size_t(y / 2) * c.out_w + o;
        worst_c = std::max({worst_c, std::abs(128 + 224 / 255.0 * (s[2] - luma) / (2 - 2 * blue) - uv[0]),
                            std::abs(128 + 224 / 255.0 * (s[0] - luma) / (2 - 2 * red) - uv[1])});
      }
    // (a rounding after the resize, one after the layer and one here)
    CHECK(worst_y < 2 && worst_c < 2, "%dx%d to %dx%d: off by %.2f in luma, %.2f in colour", c.w, c.h, c.out_w, c.out_h,
          worst_y, worst_c);
    // The layer cleared again, and a line of it drawn: only what changed is taken, and nothing of before is left
    layer->draw(0, 720, [](uint8_t *, int, int) {});
    std::vector<uint8_t> clean(got.size()), again(got.size());
    ClipPicture(c.w, c.h, c.out_w, c.out_h, c.bt709).make(px.data(), nullptr, clean.data());
    picture.make(px.data(), layer, again.data());
    CHECK(clean == again, "%dx%d: something of a cleared layer is left", c.out_w, c.out_h);
  }
  CHECK(!ClipPicture::takes(720, 530) && !ClipPicture::takes(720, 2900), "widths the kernel does not fit");
}

// ---------------------------------------------------------------- this computer's own encoder

// What a program writes; errors_too: with what it says of its troubles.
std::string output_of(const std::string &command, bool errors_too = false) {
#ifdef _WIN32
  FILE *p = popen((command + (errors_too ? " 2>&1" : " 2>NUL")).c_str(), "rb");
#else
  FILE *p = popen((command + (errors_too ? " 2>&1" : " 2>/dev/null")).c_str(), "r");
#endif
  std::string out;
  if (!p) return out;
  char b[65536];
  for (size_t n; (n = std::fread(b, 1, sizeof b, p)) > 0;) out.append(b, n);
  pclose(p);
  return out;
}
std::string value(const std::string &text, const std::string &key) {
  std::istringstream s(text);
  for (std::string line; std::getline(s, line);)
    if (line.starts_with(key + "=")) {
      while (!line.empty() && (line.back() == '\r' || line.back() == '\n')) line.pop_back();
      return line.substr(key.size() + 1);
    }
  return "";
}

std::string quoted(const fs::path &p) { return "\"" + utf8_of(p) + "\""; }
std::string bytes_of(const fs::path &p) {
  std::ifstream in(p, std::ios::binary);
  return std::string((std::istreambuf_iterator<char>(in)), {});
}
void write_bytes(const fs::path &p, const std::string &bytes) { std::ofstream(p, std::ios::binary) << bytes; }
size_t lines_in(const std::string &text) { return size_t(std::count(text.begin(), text.end(), '\n')); }

// Every picture in a file as ffprobe reads it, a line each: its times, its size, whether it is a key frame, and a sum
// over its bytes. The same lines from two files: the same clip. (Not for how long it stands: of fragments ffmpeg 6 does
// not say. The next one's time does, and for the last the clip's length.)
std::string packets_of(const fs::path &p) {
  return output_of("ffprobe -v error -select_streams v -show_entries packet=pts,dts,size,flags,data_hash "
                   "-show_data_hash md5 -of csv=p=0 " + quoted(p));
}

// The same with the times counted from the first picture's
std::string from_its_first(const std::string &packets) {
  std::istringstream lines(packets);
  std::string out;
  long long first = 0, pts = 0, dts = 0;
  int rest = 0;
  for (std::string line; std::getline(lines, line);) {
    if (std::sscanf(line.c_str(), "%lld,%lld,%n", &pts, &dts, &rest) < 2) return "?";
    if (out.empty()) first = pts;
    out += std::to_string(pts - first) + "," + std::to_string(dts - first) + "," + line.substr(size_t(rest)) + "\n";
  }
  return out;
}

// The boxes an MP4 is made of, one after another
struct TopBox {
  std::string kind;
  uint64_t at = 0, size = 0;
  uint64_t end() const { return at + size; }
};
std::vector<TopBox> boxes_of(const fs::path &p) {
  std::vector<TopBox> all;
  std::ifstream f(p, std::ios::binary);
  const uint64_t end = fs::file_size(p);
  const auto number = [](const uint8_t *b, int n) {
    uint64_t v = 0;
    for (int i = 0; i < n; i++) v = v << 8 | b[i];
    return v;
  };
  for (uint64_t at = 0; at + 8 <= end;) {
    uint8_t h[16]{};
    f.clear();
    f.seekg(std::streamoff(at));
    f.read(reinterpret_cast<char *>(h), 16);
    uint64_t size = number(h, 4);
    if (size == 1) size = number(h + 8, 8);
    else if (size == 0) size = end - at;
    if (size < 8 || size > end - at) break;
    all.push_back({std::string(reinterpret_cast<char *>(h + 4), 4), at, size});
    at += size;
  }
  return all;
}
std::string kinds_of(const std::vector<TopBox> &boxes) {
  std::string s;
  for (const auto &b : boxes) s += (s.empty() ? "" : " ") + b.kind;
  return s;
}

#ifdef _WIN32
using Microsoft::WRL::ComPtr;

// What Windows itself reads of a clip: the length its file manager shows (System.Media.Duration), the length Media
// Foundation's reader says, and the time of the picture that reader gives once it was sent to `seek` seconds. -1: none.
struct WindowsSays {
  double shown = -1, length = -1, sought = -1;
};
WindowsSays windows_says(const fs::path &p, double seek) {
  WindowsSays w;
  const bool com = SUCCEEDED(CoInitializeEx(nullptr, COINIT_MULTITHREADED));
  {
    static const PROPERTYKEY kDuration{{0x64440490, 0x4C8B, 0x11D1, {0x8B, 0x70, 0x08, 0x00, 0x36, 0xB1, 0x1A, 0x03}},
                                       3};
    ComPtr<IPropertyStore> store;
    PROPVARIANT v;
    PropVariantInit(&v);
    if (SUCCEEDED(SHGetPropertyStoreFromParsingName(p.c_str(), nullptr, GPS_DEFAULT, IID_PPV_ARGS(&store))) &&
        SUCCEEDED(store->GetValue(kDuration, &v)) && v.vt == VT_UI8)
      w.shown = double(v.uhVal.QuadPart) * 1e-7;
    PropVariantClear(&v);
  }
  // (looked up, as the app does: this program is to start where Media Foundation is missing)
  const HMODULE plat = LoadLibraryW(L"mfplat.dll"), rw = LoadLibraryW(L"mfreadwrite.dll");
  const auto find = [](HMODULE m, const char *name) {
    return m ? reinterpret_cast<void *>(GetProcAddress(m, name)) : nullptr;
  };
  const auto startup = reinterpret_cast<decltype(&MFStartup)>(find(plat, "MFStartup"));
  const auto shutdown = reinterpret_cast<decltype(&MFShutdown)>(find(plat, "MFShutdown"));
  const auto reader_of =
      reinterpret_cast<decltype(&MFCreateSourceReaderFromURL)>(find(rw, "MFCreateSourceReaderFromURL"));
  if (startup && shutdown && reader_of && SUCCEEDED(startup(MF_VERSION, MFSTARTUP_LITE))) {
    {
      ComPtr<IMFSourceReader> reader;
      ComPtr<IMFSample> sample;
      PROPVARIANT v, to;
      PropVariantInit(&v), PropVariantInit(&to);
      to.vt = VT_I8, to.hVal.QuadPart = LONGLONG(seek * 1e7);
      DWORD stream = 0, flags = 0;
      LONGLONG at = 0;
      if (SUCCEEDED(reader_of(p.c_str(), nullptr, &reader))) {
        if (SUCCEEDED(reader->GetPresentationAttribute(DWORD(MF_SOURCE_READER_MEDIASOURCE), MF_PD_DURATION, &v)) &&
            v.vt == VT_UI8)
          w.length = double(v.uhVal.QuadPart) * 1e-7;
        if (SUCCEEDED(reader->SetCurrentPosition(GUID_NULL, to)) &&
            SUCCEEDED(reader->ReadSample(DWORD(MF_SOURCE_READER_FIRST_VIDEO_STREAM), 0, &stream, &flags, &at,
                                         &sample)) &&
            sample)
          w.sought = double(at) * 1e-7;
      }
    }
    shutdown();
  }
  if (com) CoUninitialize();
  return w;
}
#endif

// An ordinary MP4, which every player and editor opens and seeks: one index of all its pictures and no fragments, the
// first picture at time 0, and its length where a file manager looks for it.
void an_ordinary_mp4(const fs::path &clip, size_t pictures, double seconds, const std::string &what) {
  const std::string kinds = kinds_of(boxes_of(clip));
  CHECK(kinds.ends_with("mdat moov") && kinds.find("moof") == std::string::npos &&
            kinds.find("moov") == kinds.rfind("moov"), "%s: its boxes are %s", what.c_str(), kinds.c_str());
  const std::string head = output_of("ffprobe -v error -select_streams v -show_entries "
                                     "stream=nb_frames,start_time,duration:format=duration -of default=nw=1 " +
                                         quoted(clip), true);
  // (nb_frames is the index's count; a line that is no figure is ffprobe's word of something wrong)
  CHECK(value(head, "nb_frames") == std::to_string(pictures) && std::atof(value(head, "start_time").c_str()) == 0 &&
            lines_in(head) == 4, "%s: ffprobe says %s", what.c_str(), head.c_str());
  CHECK(std::abs(std::atof(value(head, "duration").c_str()) - seconds) < 0.002 &&
            std::abs(mp4_seconds(clip) - seconds) < 0.002, "%s: %s s by ffprobe, %.3f by its header, not %.3f",
        what.c_str(), value(head, "duration").c_str(), mp4_seconds(clip), seconds);
#ifdef _WIN32
  const double seek = seconds * 0.6;
  const WindowsSays w = windows_says(clip, seek);
  CHECK(std::abs(w.shown - seconds) < 0.002 && std::abs(w.length - seconds) < 0.002, "%s: Windows shows %.3f s, its "
        "reader says %.3f, not %.3f", what.c_str(), w.shown, w.length, seconds);
  // (the key frame at or before it, and there is one a second)
  CHECK(w.sought <= seek + 0.001 && w.sought > seek - kKeyFrameSeconds - 0.05, "%s: sent to %.3f s, Windows' reader "
        "gave the picture of %.3f", what.c_str(), seek, w.sought);
#endif
}

struct Real {
  VideoStd std;
  bool wide, osd;
  int w, h;
};

void a_clip_that_plays(Recorder &rec, const Real &c, const Folder &f) {
  const std::string what = std::string(info(c.std).title) + (c.wide ? " 16:9" : "") + (c.osd ? "" : " without OSD");
  Done d;
  ClipSpec spec = spec_of(c.std, f, c.wide, c.osd);
  CHECK(rec.start(spec, d.tell()).empty(), "%s: refused", what.c_str());
  Decoder dec(c.std, rec);
  if (info(c.std).hdzero) dec.layer = osd();
  // A second and a half of them as fast as they are taken, ten missing on the way
  const int count = int(dec.hz * 1.5);
  std::vector<int> sent;
  for (int i = 0; i < count; i++) {
    if (i >= 30 && i < 40) continue;
    if (dec.give_until_kept(i, 1000 + i / dec.hz)) sent.push_back(i);
  }
  CHECK(int(sent.size()) == count - 10, "%s: only %zu pictures taken", what.c_str(), sent.size());
  if (sent.empty() || sent[0] != 0) return;
  rec.stop();
  CHECK(d.wait() && d.ok, "%s: %s", what.c_str(), d.words.c_str());
  const auto clips = clips_in(f.str());
  if (!d.ok || clips.empty()) return;
  const std::string path = "\"" + clips.back().path + "\"";
  const std::string head = output_of(
      "ffprobe -v error -select_streams v -count_packets -show_entries stream=codec_name,codec_tag_string,"
      "width,height,sample_aspect_ratio,color_range,color_space,r_frame_rate,avg_frame_rate,nb_read_packets,duration,"
      "bit_rate,has_b_frames -of default=nw=1 " +
      path);
  const auto is = [&](const char *key, const std::string &want) {
    CHECK(value(head, key) == want, "%s: %s is %s, not %s", what.c_str(), key, value(head, key).c_str(), want.c_str());
  };
  is("codec_name", rec.encoder().codec == Codec::H265 ? "hevc" : "h264");
  is("codec_tag_string", rec.encoder().codec == Codec::H265 ? "hvc1" : "avc1");  // (Apple's players know H.265 by that name alone)
  is("width", std::to_string(c.w));
  is("height", std::to_string(c.h));
  is("sample_aspect_ratio", "1:1");
  is("color_range", "tv");
  const std::string matrix =
      value(head, "color_space");  // (the first two are the same: BT.601's of 525 and of 625 lines)
  CHECK(matrix == "smpte170m" || matrix == "bt470bg" || matrix == "bt709", "%s: the colours are %s", what.c_str(),
        matrix.c_str());
  int num = 0, den = 1;  // (Windows' writer says 2997/50 for 60000/1001: a millionth less)
  std::sscanf(value(head, "r_frame_rate").c_str(), "%d/%d", &num, &den);
  CHECK(std::abs(double(num) / den - dec.hz) < 0.001, "%s: %d/%d a second", what.c_str(), num, den);
  is("has_b_frames", "0");
  is("nb_read_packets", std::to_string(sent.size()));
  const double length = (sent.back() + 1) / dec.hz;
  CHECK(std::abs(std::atof(value(head, "duration").c_str()) - length) < 0.002, "%s: %s s, not %.3f", what.c_str(),
        value(head, "duration").c_str(), length);
  CHECK(std::abs(clips.back().seconds - length) < 0.02, "%s: the header says %.3f s, not %.3f", what.c_str(),
        clips.back().seconds, length);
  an_ordinary_mp4(path_of(clips.back().path), sent.size(), length, what);
  // Each picture at its place, and a key frame a second at least
  const std::string packets =
      output_of("ffprobe -v error -select_streams v -show_entries packet=pts_time,flags -of csv=p=0 " + path);
  std::istringstream lines(packets);
  size_t n = 0;
  double worst = 0;
  size_t key = 0, longest = 0;  // (in pictures: encoders count those, whatever the time they stand)
  for (std::string line; std::getline(lines, line) && n < sent.size(); n++) {
    const double at = std::atof(line.c_str());
    worst = std::max(worst, std::abs(at - sent[n] / dec.hz));
    if (line.find('K') != std::string::npos) key = n;
    longest = std::max(longest, n - key + 1);
  }
  CHECK(n == sent.size() && worst < 0.0011, "%s: a picture %.4f s from its place", what.c_str(), worst);
  CHECK(double(longest) <= kKeyFrameSeconds * dec.hz + 1, "%s: %zu pictures without a key frame", what.c_str(),
        longest);
  // What is in them
  const std::string rgb =
      output_of("ffmpeg -v error -i " + path + " -fps_mode passthrough -f rawvideo -pix_fmt rgb24 -");
  const size_t bytes = size_t(c.w) * c.h * 3;
  CHECK(rgb.size() == bytes * sent.size(), "%s: %zu bytes of pictures", what.c_str(), rgb.size());
  if (rgb.size() != bytes * sent.size()) return;
  int wrong = 0, off = 0;
  std::string where;
  for (size_t i = 0; i < sent.size(); i++) {
    const auto *px = reinterpret_cast<const uint8_t *>(rgb.data()) + i * bytes;
    const auto at = [&](double x, double y) { return px + (size_t(y * c.h) * c.w + size_t(x * c.w)) * 3; };
    int number = 0;
    for (int b = 0; b < kBits; b++) number |= (at((b + 0.5) / kBits, 0.125)[1] > 128) << b;
    wrong += number != sent[i];
    const auto miss = [&](const uint8_t *p, Colour k) {
      return std::max({std::abs(p[0] - k.r), std::abs(p[1] - k.g), std::abs(p[2] - k.b)});
    };
    const auto look = [&](const uint8_t *got, Colour want) {
      if (miss(got, want) > off)
        off = miss(got, want), where = "picture " + std::to_string(i) + ": " + std::to_string(got[0]) + " " +
                                       std::to_string(got[1]) + " " + std::to_string(got[2]) + " for " +
                                       std::to_string(want.r) + " " + std::to_string(want.g) + " " +
                                       std::to_string(want.b);
    };
    for (int p = 0; p < 6; p++) look(at((p + 0.5) / 6, 0.35), kPatches[p]);
    if (info(c.std).hdzero) look(at(740 / 1280.0, 0.5), c.osd ? kOsd : kPatches[3]);
    const int bar = sent[i] * 7 % (dec.in.width - 24);
    wrong += at((bar + 12.0) / dec.in.width, 0.9)[1] < 180 ||
             at(std::fmod((bar + 12.0) / dec.in.width + 0.5, 1), 0.9)[1] > 100;
  }
  CHECK(wrong == 0, "%s: %d pictures out of order, or their bar in the wrong place", what.c_str(), wrong);
  CHECK(off <= 16, "%s: a colour is off by %d (%s)", what.c_str(), off, where.c_str());
  std::printf("%-30s %4d x %-4d %3zu pictures, colours within %d levels (%s), %d kb/s\n", what.c_str(), c.w, c.h,
              sent.size(), off, where.c_str(), std::atoi(value(head, "bit_rate").c_str()) / 1000);
}

#ifdef __linux__
// ffmpeg as a program that is started, fed and ended (encoder_linux.cpp), with scripts in its place: there, not there,
// one that dies and one that takes nothing.
void ffmpeg_as_a_program() {
  Folder f("program");
  const std::string old = std::getenv("PATH") ? std::getenv("PATH") : "";
  // (chips: what it does when asked for a graphics chip's encoder; as it is, there is none)
  const auto stand_in = [&](const char *name, const std::string &script, const std::string &chips = "") {
    fs::create_directories(f.p / name);
    const fs::path file = f.p / name / "ffmpeg";
    std::ofstream(file) << "#!/bin/sh\nPATH='" << old << "'\nhere='" << (f.p / name).string() << "'\n"
                        << chips << "case \" $* \" in *nvenc*|*vaapi*|*qsv*) echo no such encoder >&2; exit 1;; esac\n"
                        << script;
    fs::permissions(file, fs::perms::owner_all);
    setenv("PATH", (f.p / name).c_str(), 1);
  };
  const auto clip = [&](Recorder &r, int pictures, Done &d) {
    fs::create_directories(f.p / "clips");
    ClipSpec s = spec_of(VideoStd::Hdz540p60, f);
    s.folder = f.str() + "/clips";
    r.start(s, d.tell());
    Decoder dec(VideoStd::Hdz540p60, r);
    for (int i = 0; i < pictures; i++)
      if (!dec.give_until_kept(i, 5 + i / 60.0)) break;
    r.stop();
    d.wait();
  };
  {  // not installed
    fs::create_directories(f.p / "nothing");
    setenv("PATH", (f.p / "nothing").c_str(), 1);
    auto r = make_recorder();
    CHECK(r->encoder().name.empty(), "an encoder without ffmpeg: %s", r->encoder().name.c_str());
    Done d;
    r->start(spec_of(VideoStd::Pal, f), d.tell());
    CHECK(d.wait() && !d.ok && d.words.find("install") != std::string::npos, "%s", d.words.c_str());
    // ... and then it is
    stand_in("good",
             "for last; do :; done\ncase $last in\n"
             "file:*) echo \"$*\" > \"${last#file:}\"; cat >> \"${last#file:}\";;\n*) cat > /dev/null;;\nesac\n");
    Done d2;
    clip(*r, 40, d2);
    CHECK(d2.ok && r->encoder().name == "H.264, x264", "%s: %s", r->encoder().name.c_str(), d2.words.c_str());
    const auto clips = clips_in(f.str() + "/clips");
    CHECK(clips.size() == 1, "%zu clips", clips.size());
    if (clips.size() == 1) {
      std::ifstream in(path_of(clips[0].path), std::ios::binary);
      std::string args;
      std::getline(in, args);
      const std::string all((std::istreambuf_iterator<char>(in)), {});
      CHECK(args.find("-c:v libx264") != std::string::npos && args.find(" -f mp4 file:") != std::string::npos, "%s",
            args.c_str());
      CHECK(all.starts_with("\x1a\x45\xdf\xa3") && all.size() > 40 * 720 * 536 * 3 / 2 &&
                all.size() < 40 * (720 * 536 * 3 / 2 + 100) + 1000, "%zu bytes", all.size());
      const uint8_t *last = reinterpret_cast<const uint8_t *>(all.data()) + all.size() - 720 * 536 * 3 / 2;
      CHECK(number_of(last, 720, 536) == 39, "the last picture is %d", number_of(last, 720, 536));
    }
  }
  {  // it dies after a few pictures: nothing is left, and the app lives on
    stand_in("dies",
             "case \" $* \" in *' null '*) cat > /dev/null; exit 0;; esac\nhead -c 2000000 > /dev/null\necho no more "
             ">&2\nexit 3\n");
    auto r = make_recorder();
    Done d;
    clip(*r, 100, d);
    CHECK(!d.ok, "a clip whose ffmpeg died was saved: %s", d.words.c_str());
    CHECK(clips_in(f.str() + "/clips").size() == 1 && fs::exists(f.p / "clips"), "clips");
    size_t files = 0;
    for ([[maybe_unused]] const auto &e : fs::directory_iterator(f.p / "clips")) files++;
    CHECK(files == 1, "%zu files", files);
  }
  {  // ... or is killed (no memory was left, a graphics driver crashed): what it had written is in fragments, as it is
     // asked to, and that much is kept
    const std::string left = small_fragments(4);
    std::ofstream(f.p / "fragments.mp4", std::ios::binary) << left.substr(0, left.size() - 500);
    stand_in("killed",
             "case \" $* \" in *' null '*) cat > /dev/null; exit 0;; *' +frag_keyframe+'*) ;; *) exit 3;; esac\n"
             "for last; do :; done\nhead -c 2000000 > /dev/null\ncat '" + (f.p / "fragments.mp4").string() +
                 "' > \"${last#file:}\"\nkill -9 $$\n");
    auto r = make_recorder();
    const auto before = clips_in(f.str() + "/clips");
    Done d;
    clip(*r, 100, d);
    CHECK(d.ok && d.words.starts_with("DVR: Cannot submit picture to encoder. Saved fpvDROID "), "%s", d.words.c_str());
    const auto clips = clips_in(f.str() + "/clips");
    CHECK(clips.size() == before.size() + 1, "%zu clips", clips.size());
    double longest = 0;
    for (const auto &c : clips) longest = std::max(longest, c.seconds);
    CHECK(longest == 3, "%.3f s of it", longest);
  }
  {  // it takes nothing, and is given up: at once
    stand_in("sleeps", "case \" $* \" in *' null '*) cat > /dev/null; exit 0;; esac\nexec sleep 1000\n");
    auto e = make_encoder(EncoderKind::Processor);
    const ClipFormat format{720, 536, {60000, 1000}, 8000000};
    CHECK(e->open(format, f.str() + "/given up.mp4"), "not opened");
    const std::vector<uint8_t> grey(format.bytes(), 128);
    for (int n = 0; n < 10; n++) CHECK(e->frame(grey.data(), n), "picture %d", n);
    const double t0 = now_s();
    e.reset();
    CHECK(now_s() - t0 < 5, "%.1f s to give it up", now_s() - t0);
  }
  // What a working ffmpeg does: its arguments and its input into the file, or nowhere
  const std::string good = "for last; do :; done\ncase $last in\n"
                           "file:*) echo \"$*\" > \"${last#file:}\"; cat >> \"${last#file:}\";;\n"
                           "*) cat > /dev/null;;\nesac\n";
  const auto saved = [&] { return clips_in(f.str() + "/clips").size(); };
  {  // The graphics chip's encoder works when the app starts, and then no more (another program has all its sessions):
    // the clip it refuses is lost, and from the next on the processor makes them.
    stand_in("taken", good,
             "case \" $* \" in *nvenc*)\n  case \" $* \" in *' null '*) ;; *) touch \"$here/taken\";; esac\n"
             "  [ -e \"$here/taken\" ] && { echo 'OpenEncodeSessionEx failed: out of memory (10)' >&2; exit 1; }\n"
             "  cat > /dev/null; exit 0;;\nesac\n");
    auto r = make_recorder();
    CHECK(r->encoder().name == "H.265, NVIDIA", "%s", r->encoder().name.c_str());
    const size_t before = saved();
    Done d1, d2, d3;
    clip(*r, 40, d1);
    CHECK(!d1.ok && saved() == before, "the clip the chip refused: %s", d1.words.c_str());
    clip(*r, 40, d2);
    CHECK(d2.ok && r->encoder().name == "H.264, x264" && saved() == before + 1, "the clip after it, by %s: %s",
          r->encoder().name.c_str(), d2.words.c_str());
    clip(*r, 40, d3);
    CHECK(d3.ok && saved() == before + 2, "and the next: %s", d3.words.c_str());
  }
  {  // The chip's encoder takes the trial's pictures and refuses the clip's, which come at another rate: found out
    // before the clip begins, which the processor then makes.
    stand_in("refuses", good,
             "case \" $* \" in *nvenc*)\n  case \" $* \" in *' -g 60 '*) echo 'no such rate' >&2; exit 1;; esac\n"
             "  cat > /dev/null; exit 0;;\nesac\n");
    auto r = make_recorder();
    CHECK(r->encoder().name == "H.265, NVIDIA", "%s", r->encoder().name.c_str());
    const size_t before = saved();
    Done d;
    clip(*r, 40, d);
    CHECK(d.ok && r->encoder().name == "H.264, x264" && saved() == before + 1, "by %s: %s", r->encoder().name.c_str(),
          d.words.c_str());
  }
  // A chip that has the one codec and not the other, or refuses this clip in the one: the other, of the chip's too
  for (const char *refused : {"*hevc_nvenc*)", "*hevc_nvenc*' -g 60 '*)"}) {
    stand_in("no h265", good, "case \" $* \" in " + std::string(refused) + " echo 'not this' >&2; exit 1;;\n"
                              "*nvenc*' null '*) cat > /dev/null; exit 0;;\n*nvenc*) " + good + "exit 0;;\nesac\n");
    auto r = make_recorder();
    const size_t before = saved();
    Done d;
    clip(*r, 40, d);
    CHECK(d.ok && r->encoder().name == "H.264, NVIDIA" && r->encoder().codec == Codec::H264 && saved() == before + 1, "%s, by %s: %s",
          refused, r->encoder().name.c_str(), d.words.c_str());
  }
  {  // Its encoder fails after a few pictures; ffmpeg ends the file with those and says so by its exit code: kept
    write_bytes(f.p / "whole.mp4", small_mp4(2, false));
    stand_in("fails",
             "case \" $* \" in *' null '*) cat > /dev/null; exit 0;; esac\nfor last; do :; done\n"
             "head -c 2000000 > /dev/null\ncat '" + (f.p / "whole.mp4").string() + "' > \"${last#file:}\"\nexit 1\n");
    auto r = make_recorder();
    const size_t before = saved();
    Done d;
    clip(*r, 100, d);
    CHECK(d.ok && d.words.starts_with("DVR: Cannot submit picture to encoder. Saved fpvDROID ") &&
              saved() == before + 1, "%s", d.words.c_str());
  }
  setenv("PATH", old.c_str(), 1);
}
#endif

// A clip in fragments as the encoder wrote it (`written`, its pictures `all` as packets_of() has them), cut short at
// every kind of place, as a power cut or a full disk would: what is made of it has the pictures of every fragment that
// is whole, and is an ordinary MP4. And the making itself ended at every step: readable, and finished the next time.
void cut_short_anywhere(const Folder &f, const std::string &written, const std::string &all, const std::string &who) {
  const fs::path as_written = f.p / "as written.mp4", p = f.p / "cut.mp4";
  write_bytes(as_written, written);
  const auto boxes = boxes_of(as_written);
  struct Fragment {
    TopBox list, bytes;  // moof, mdat
  };
  std::vector<Fragment> fragments;
  TopBox header;
  for (size_t i = 0; i + 1 < boxes.size(); i++) {
    if (boxes[i].kind == "moov") header = boxes[i];
    if (boxes[i].kind == "moof" && boxes[i + 1].kind == "mdat") fragments.push_back({boxes[i], boxes[i + 1]});
  }
  CHECK(header.size && fragments.size() >= 4, "%s: %zu fragments in %s", who.c_str(), fragments.size(),
        kinds_of(boxes).substr(0, 60).c_str());
  if (!header.size || fragments.size() < 4) return;
  // where each picture's bytes are, by ffprobe
  std::vector<uint64_t> places;
  {
    std::istringstream lines(output_of("ffprobe -v error -select_streams v -show_entries packet=pos -of csv=p=0 " +
                                       quoted(as_written)));
    for (std::string line; std::getline(lines, line);) places.push_back(std::strtoull(line.c_str(), nullptr, 10));
  }
  CHECK(places.size() == lines_in(all), "%s: %zu places", who.c_str(), places.size());
  const auto first_lines = [&](size_t n) {
    size_t at = 0;
    for (size_t i = 0; i < n; i++) at = all.find('\n', at) + 1;
    return all.substr(0, at);
  };
  const Fragment &a = fragments[0], &b = fragments[1], &m = fragments[fragments.size() / 2], &z = fragments.back();
  for (const uint64_t cut :
       {uint64_t(10), header.at + header.size / 2, a.list.at, a.list.at + 20, a.list.end() + 4,
        a.bytes.at + a.bytes.size / 2, a.bytes.end(), a.bytes.end() + 6, b.list.end() - 1, b.bytes.end() - 1,
        m.list.at + 12, m.bytes.at + 100, z.list.at + 30, z.bytes.end() - 1, z.bytes.end()}) {
    uint64_t whole_until = 0;
    for (const Fragment &g : fragments)
      if (g.bytes.end() <= cut) whole_until = g.bytes.end();
    const size_t pictures =
        size_t(std::count_if(places.begin(), places.end(), [&](uint64_t at) { return at < whole_until; }));
    const std::string left = written.substr(0, size_t(cut));
    write_bytes(p, left);
    const double seconds = mp4_made_whole(p);
    const std::string where = who + ", cut at " + std::to_string(cut) + " of " + std::to_string(written.size());
    if (!pictures) {
      CHECK(seconds == 0 && bytes_of(p) == left, "%s: %.3f s of nothing", where.c_str(), seconds);
      continue;
    }
    CHECK(seconds > 0 && packets_of(p) == first_lines(pictures), "%s: not the %zu pictures that were whole",
          where.c_str(), pictures);
    an_ordinary_mp4(p, pictures, seconds, where);
  }
  // Ended before the last write: the fragments it was, with the index behind them
  write_bytes(p, written);
  const double seconds = mp4_made_whole(p);
  const std::string done = bytes_of(p);
  const size_t index_at = size_t(boxes_of(p).back().at);
  std::string between = done;
  between.replace(size_t(header.at), 16, written, size_t(header.at), 16);
  const auto ended_as = [&](const std::string &bytes, const char *when) {
    write_bytes(p, bytes);
    CHECK(packets_of(p) == all, "%s: not readable when the making ended %s", who.c_str(), when);
    CHECK(mp4_made_whole(p) == seconds && bytes_of(p) == done, "%s: not finished after it ended %s", who.c_str(), when);
  };
  ended_as(between, "before its last write");
  ended_as(between.substr(0, index_at + 200), "in the middle of the index");
  ended_as(between + std::string(5000, 'j'), "before the file was cut at the index's end");
  ended_as(done, "(it had not: whole already)");
}

// The same clip as one of more than 4 GB: a box of nothing, that long, between its fragments (a hole in the file, where
// the disk has such), so that the pictures behind it lie where 32 bits do not reach.
void beyond_4_gb(const Folder &f, const std::string &written, const std::string &all) {
  const fs::path as_written = f.p / "as written.mp4", p = f.p / "long.mp4";
  write_bytes(as_written, written);
  const auto boxes = boxes_of(as_written);
  size_t second = 0;  // the second fragment's list
  for (size_t i = 0, lists = 0; i < boxes.size() && !second; i++)
    if (boxes[i].kind == "moof" && ++lists == 2) second = i;
  if (!second) return;
  const uint64_t hole = 4'400'000'000u, split = boxes[second].at;
  write_bytes(p, written.substr(0, size_t(split)));
#ifdef _WIN32
  const HANDLE h = CreateFileW(p.c_str(), GENERIC_WRITE, 0, nullptr, OPEN_EXISTING, 0, nullptr);
  DWORD n = 0;
  const bool holes =
      h != INVALID_HANDLE_VALUE && DeviceIoControl(h, FSCTL_SET_SPARSE, nullptr, 0, nullptr, 0, &n, nullptr);
  CloseHandle(h);
  if (!holes) {
    std::printf("this disk has no files with holes: a clip beyond 4 GB not tried\n");
    return;
  }
#endif
  std::string rest = written.substr(size_t(split));
  // (a fragment of Windows' says where in the file its pictures are, 48 bytes into its list; one of ffmpeg's, how far
  // from its own beginning)
  for (size_t i = second; i < boxes.size(); i++) {
    if (boxes[i].kind != "moof") continue;
    const size_t at = size_t(boxes[i].at - split);
    if (rest.compare(at + 36, 4, "tfhd") == 0 && !(rest[at + 43] & 1) && (rest[at + 41] & 2)) continue;
    if (rest.compare(at + 36, 4, "tfhd") != 0 || !(rest[at + 43] & 1)) {
      std::printf("fragments of another make: a clip beyond 4 GB not tried\n");
      return;
    }
    uint64_t base = 0;
    for (int k = 0; k < 8; k++) base = base << 8 | uint8_t(rest[at + 48 + k]);
    base += hole;
    for (int k = 0; k < 8; k++) rest[at + 48 + k] = char(base >> (8 * (7 - k)));
  }
  {
    std::fstream o(p, std::ios::in | std::ios::out | std::ios::binary);
    std::string head{"\0\0\0\1free", 8};
    for (int k = 7; k >= 0; k--) head += char(hole >> (8 * k));
    o.seekp(std::streamoff(split));
    o << head;
    o.seekp(std::streamoff(split + hole));
    o << rest;
  }
  const double seconds = mp4_made_whole(p);
  const auto made = boxes_of(p);
  CHECK(seconds > 0 && made.size() >= 2 && made[made.size() - 2].kind == "mdat" && made[made.size() - 2].size > hole,
        "beyond 4 GB: %.3f s, %s", seconds, kinds_of(made).c_str());
  CHECK(packets_of(p) == all, "beyond 4 GB: the pictures are not what they were");
  an_ordinary_mp4(p, lines_in(all), seconds, "beyond 4 GB");
  std::error_code e;
  fs::remove(p, e);
}

// A file in fragments, made by ffmpeg with B-frames, which are shown in another order than they lie in the file: the
// ordinary MP4 made of it has every picture as it was, at the same times.
void fragments_with_b_frames() {
  Folder f("b-frames");
  // (the last: times ahead of a picture's turn. ffmpeg reads those a picture later in fragments than in an ordinary
  // MP4, all of them: the same clip)
  for (const char *how : {"frag_keyframe+empty_moov+default_base_moof", "frag_keyframe+empty_moov",
                          "frag_keyframe+empty_moov+default_base_moof+negative_cts_offsets"}) {
    const fs::path as_written = f.p / "as written.mp4", p = f.p / "made whole.mp4";
    output_of("ffmpeg -v error -f lavfi -i testsrc2=size=320x240:rate=30 -t 3 -c:v libx264 -bf 2 -g 15 -pix_fmt "
              "yuv420p -movflags " + std::string(how) + " -y " + quoted(as_written));
    const std::string all = packets_of(as_written);
    if (lines_in(all) != 90) {
      std::printf("this ffmpeg makes no H.264 with B-frames: not tried\n");
      return;
    }
    write_bytes(p, bytes_of(as_written));
    const double seconds = mp4_made_whole(p);
    CHECK(seconds == 3, "%s: %.3f s", how, seconds);
    CHECK(from_its_first(packets_of(p)) == from_its_first(all), "%s: the pictures are not what they were", how);
    const std::string kinds = kinds_of(boxes_of(p));
    const std::string head = output_of("ffprobe -v error -select_streams v -show_entries "
                                       "stream=nb_frames,has_b_frames -of default=nw=1 " + quoted(p), true);
    CHECK(kinds.ends_with("mdat moov") && kinds.find("moof") == std::string::npos && value(head, "nb_frames") == "90" &&
              value(head, "has_b_frames") != "0" && lines_in(head) == 2, "%s: %s: %s", how, kinds.c_str(),
          head.c_str());
    const std::string done = bytes_of(p);
    CHECK(mp4_made_whole(p) == seconds && bytes_of(p) == done, "%s: made whole twice", how);
  }
  // ... and ffmpeg's fragments without them, which lie in the file in another way than Windows' (each says where its
  // pictures are from its own beginning, and when it begins): cut short, and long.
  const fs::path as_written = f.p / "as written.mp4";
  output_of("ffmpeg -v error -f lavfi -i testsrc2=size=320x240:rate=30 -t 3 -c:v libx264 -bf 0 -g 15 -pix_fmt yuv420p "
            "-movflags frag_keyframe+empty_moov+default_base_moof -y " + quoted(as_written));
  const std::string written = bytes_of(as_written), all = packets_of(as_written);
  cut_short_anywhere(f, written, all, "ffmpeg's fragments");
  beyond_4_gb(f, written, all);
}

// H.265 pictures as an encoder hands them over (libx265's here, so that it is looked at without a graphics chip too),
// written in fragments (clip_fragments.h): every picture is what it was, at its place, also of a file cut short.
void h265_in_fragments() {
  Folder f("h265");
  const fs::path stream = f.p / "stream.h265", as_written = f.p / "as written.mp4";
  output_of("ffmpeg -v error -f lavfi -i testsrc2=size=646x484:rate=60 -frames:v 150 -pix_fmt yuv420p -c:v libx265 "
            "-x265-params log-level=none:aud=1:repeat-headers=1:bframes=0:keyint=60 -y " + quoted(stream));
  const std::string all = bytes_of(stream);
  const std::string delimiter("\0\0\0\1\x46\1", 6);  // one ahead of each picture
  std::vector<std::string> pictures;
  for (size_t at = all.find(delimiter); at < all.size();) {
    const size_t next = std::min(all.find(delimiter, at + 6), all.size());
    pictures.push_back(all.substr(at, next - at));
    at = next;
  }
  if (pictures.size() != 150) {
    std::printf("this ffmpeg makes no H.265: not tried\n");
    return;
  }
  const ClipFormat format{646, 484, {60000, 1001}, 7000000};
  const auto add = [](ClipFragments &h, const std::string &p, int64_t n) {
    return h.add(reinterpret_cast<const uint8_t *>(p.data()), p.size(), n);
  };
  const auto place = [](size_t i) { return int64_t(i < 70 ? i : i + 25); };  // (25 the decoder did not have)
  {
    ClipFragments h(format, Codec::H265, false, as_written);
    for (size_t i = 0; i < pictures.size(); i++) CHECK(add(h, pictures[i], place(i)), "picture %zu", i);
    CHECK(h.end(), "the end");
  }
  const std::string written = bytes_of(as_written), packets = packets_of(as_written);
  CHECK(lines_in(packets) == 150, "%zu pictures", lines_in(packets));
  const fs::path p = f.p / "made whole.mp4";
  write_bytes(p, written);
  const double seconds = mp4_made_whole(p), length = 175 * 1001 / 60000.0;
  CHECK(std::abs(seconds - length) < 0.001, "%.4f s, not %.4f", seconds, length);
  CHECK(packets_of(p) == packets, "the pictures are not what they were");
  an_ordinary_mp4(p, 150, length, "H.265 in fragments");
  const std::string head = output_of("ffprobe -v error -select_streams v -show_entries stream=codec_name,"
                                     "codec_tag_string,width,height,r_frame_rate,sample_aspect_ratio -of default=nw=1 " +
                                         quoted(p), true);
  CHECK(value(head, "codec_name") == "hevc" && value(head, "codec_tag_string") == "hvc1" &&
            value(head, "width") == "646" && value(head, "height") == "484" &&
            value(head, "r_frame_rate") == "60000/1001" && value(head, "sample_aspect_ratio") == "1:1" &&
            lines_in(head) == 6, "%s", head.c_str());
  // (its colours: ffprobe goes by the stream, where libx265 leaves them open)
  CHECK(written.find(std::string("colrnclx\0\5\0\6\0\6\0", 15)) != std::string::npos, "its colours are not said");
  // each at its place, and decoded what libx265's own stream is
  std::istringstream times(output_of("ffprobe -v error -select_streams v -show_entries packet=pts -of csv=p=0 " +
                                     quoted(p)));
  size_t i = 0, wrong = 0;
  for (std::string line; std::getline(times, line); i++) wrong += std::atoll(line.c_str()) != place(i) * 1001;
  CHECK(i == 150 && !wrong, "%zu of %zu pictures not at their places", wrong, i);
  const auto decoded = [&](const fs::path &of) {
    return output_of("ffmpeg -v error -i " + quoted(of) + " -fps_mode passthrough -f md5 -", true);
  };
  const std::string md5 = decoded(p);
  CHECK(md5.starts_with("MD5=") && md5 == decoded(stream), "decoded it is another: %s", md5.c_str());
  cut_short_anywhere(f, written, packets, "H.265's fragments");
  // What is no such picture is refused, and nothing after it is taken; what came before it is a clip
  ClipFragments late(format, Codec::H265, false, {}), none(format, Codec::H265, false, {}),
      again(format, Codec::H265, false, f.p / "again.mp4");
  CHECK(!add(late, pictures[1], 0) && !add(late, pictures[0], 1) && !late.end(), "begun without a key frame");
  CHECK(!none.end(), "a clip of no picture");
  CHECK(add(again, pictures[0], 0) && add(again, pictures[1], 1) && !add(again, pictures[2], 1) && !again.end() &&
            lines_in(packets_of(f.p / "again.mp4")) == 2, "two pictures at one place");
}

#ifdef _WIN32
// This program again, as an app that records `pictures` of a clip and is then ended as the Task Manager ends one.
int a_child_that_is_ended(const std::string &folder, EncoderKind kind, int pictures) {
  auto rec = make_recorder(only(kind));
  Done d;
  if (!rec->start(ClipSpec{VideoStd::Hdz540p60, false, true, kBitrate, folder}, d.tell()).empty()) return 2;
  Decoder dec(VideoStd::Hdz540p60, *rec);
  for (int i = 0; i < pictures; i++) {
    if (!dec.give_until_kept(i, 1000 + i / dec.hz)) return 2;
    sleep_ms(4);
  }
  TerminateProcess(GetCurrentProcess(), 3);
  return 2;
}
bool run_child(const Folder &f, EncoderKind kind, int pictures) {
  wchar_t exe[1024]{};
  GetModuleFileNameW(nullptr, exe, 1023);
  std::wstring line = L"\"" + std::wstring(exe) + L"\" child \"" + f.p.wstring() + L"\" " + std::to_wstring(int(kind)) +
                      L" " + std::to_wstring(pictures);
  STARTUPINFOW how{};
  how.cb = sizeof how;
  PROCESS_INFORMATION child{};
  if (!CreateProcessW(exe, line.data(), nullptr, nullptr, FALSE, 0, nullptr, nullptr, &how, &child)) return false;
  DWORD code = 0;
  const bool ended = WaitForSingleObject(child.hProcess, 120000) == WAIT_OBJECT_0;
  GetExitCodeProcess(child.hProcess, &code);
  if (!ended) TerminateProcess(child.hProcess, 4);
  CloseHandle(child.hProcess), CloseHandle(child.hThread);
  return ended && code == 3;
}

// The app ended in the middle of a clip (a crash, the Task Manager, a power cut): what was on the disk is a clip that
// plays as it lies there, and at the app's next start it is an ordinary MP4 under its name.
void a_clip_whose_app_was_ended(EncoderKind kind, bool long_too) {
  Folder f("ended");
  const std::string who = std::string("ended, ") + said(kind);
  const int given = 300;
  CHECK(run_child(f, kind, given), "%s: the child did not record", who.c_str());
  const auto files = f.files();
  CHECK(files.size() == 1 && files[0].ends_with(".mp4.part"), "%s: %zu files", who.c_str(), files.size());
  if (files.size() != 1) return;
  const std::string written = bytes_of(f.p / path_of(files[0]));
  const std::string all = packets_of(f.p / path_of(files[0]));
  const size_t pictures = lines_in(all);
  CHECK(pictures > size_t(given) / 2 && pictures <= size_t(given), "%s: %zu of %d pictures can be read", who.c_str(),
        pictures, given);
  const auto clips = clips_in(f.str());  // the first look into the folder, as at the app's start
  CHECK(clips.size() == 1 && f.files().size() == 1 && files[0] == f.files()[0] + ".part", "%s: not given its name",
        who.c_str());
  if (clips.size() != 1) return;
  CHECK(packets_of(path_of(clips[0].path)) == all, "%s: the pictures are not what they were", who.c_str());
  an_ordinary_mp4(path_of(clips[0].path), pictures, clips[0].seconds, who);
  std::printf("%-30s %zu of %d pictures, %.2f s\n", who.c_str(), pictures, given, clips[0].seconds);
  cut_short_anywhere(f, written, all, who);
  if (long_too) beyond_4_gb(f, written, all);
}

// The system's encoder, as one that fails at a picture (its graphics driver was reset): it takes no more, and never
// ends its file.
class FailingEncoder : public Encoder {
public:
  FailingEncoder(std::unique_ptr<Encoder> real, int fails_at) : _real(std::move(real)), _fails_at(fails_at) {}
  bool open(const ClipFormat &f, const std::string &path) override { return _real && _real->open(f, path); }
  bool frame(const uint8_t *nv12, int64_t n) override { return _count++ < _fails_at && _real->frame(nv12, n); }
  bool finish() override { return _count <= _fails_at && _real->finish(); }
  std::string name() const override { return _real->name(); }
  bool bt709() const override { return _real->bt709(); }

private:
  const std::unique_ptr<Encoder> _real;
  const int _fails_at;
  int _count = 0;
};

void an_encoder_that_fails_part_way(EncoderKind kind) {
  Folder f("fails part-way");
  const std::string who = std::string("failed, ") + said(kind);
  const int fails_at = 200;
  auto rec = make_recorder([=](EncoderKind k) -> std::unique_ptr<Encoder> {
    if (k != kind) return nullptr;
    return std::make_unique<FailingEncoder>(make_encoder(k), fails_at);
  });
  Done d;
  rec->start(spec_of(VideoStd::Hdz540p60, f), d.tell());
  Decoder dec(VideoStd::Hdz540p60, *rec);
  for (int i = 0; i < 2 * fails_at && dec.give_until_kept(i, 1000 + i / dec.hz); i++) sleep_ms(4);
  CHECK(d.wait() && d.ok && d.words.starts_with("DVR: Cannot submit picture to encoder. Saved fpvDROID "), "%s: %s",
        who.c_str(), d.words.c_str());
  const auto clips = clips_in(f.str());
  CHECK(clips.size() == 1 && f.files().size() == 1, "%s: %zu clips", who.c_str(), clips.size());
  if (clips.size() != 1) return;
  const size_t pictures = lines_in(packets_of(path_of(clips[0].path)));
  CHECK(pictures > size_t(fails_at) / 2 && pictures <= size_t(fails_at), "%s: %zu of %d pictures", who.c_str(),
        pictures, fails_at);
  an_ordinary_mp4(path_of(clips[0].path), pictures, clips[0].seconds, who);
  std::printf("%-30s %zu of %d pictures, %.2f s\n", who.c_str(), pictures, fails_at, clips[0].seconds);
}
#endif

double cpu_seconds() {
#ifdef _WIN32
  FILETIME a, b, kernel, user;
  GetProcessTimes(GetCurrentProcess(), &a, &b, &kernel, &user);
  const auto s = [](FILETIME t) { return (uint64_t(t.dwHighDateTime) << 32 | t.dwLowDateTime) * 1e-7; };
  return s(kernel) + s(user);
#else
  rusage a, b;
  getrusage(RUSAGE_SELF, &a), getrusage(RUSAGE_CHILDREN, &b);
  const auto s = [](timeval t) { return double(t.tv_sec) + t.tv_usec * 1e-6; };
  return s(a.ru_utime) + s(a.ru_stime) + s(b.ru_utime) + s(b.ru_stime);
#endif
}

// A clip at the true rate: what is left out, and what it costs. (A computer that is busy with other things leaves some
// out: that is only said.)
void at_the_true_rate(EncoderMaker make, VideoStd std, bool wide, double seconds, const Folder &f) {
  auto rec = make_recorder(std::move(make));
  if (rec->encoder().name.empty()) return;
  Done d;
  ClipSpec spec = spec_of(std, f, wide, true);
  spec.bitrate = {12000000, 12000000};
  const double asked = now_s();
  rec->start(spec, d.tell());
  Decoder dec(std, *rec);
  dec.layer = osd();
  dec.give_until_kept(0, now_s());
  const double t0 = now_s(), opened = t0 - asked, cpu0 = cpu_seconds();
  auto next = Clock::now();
  const int count = int(seconds * dec.hz);
  int kept = 0;
  double drawing = 0;
  for (int i = 1; i <= count; i++) {
    next += std::chrono::duration_cast<Clock::duration>(std::chrono::duration<double>(1 / dec.hz));
    std::this_thread::sleep_until(next);
    const double before = now_s();
    kept += dec.give(i, before);
    drawing += now_s() - before;
  }
  const double took = now_s() - t0, cpu = cpu_seconds() - cpu0 - drawing;
  rec->stop();
  CHECK(d.wait() && d.ok, "%s", d.words.c_str());
  CHECK(kept > count / 10, "%s: %d of %d pictures taken", info(std).title, kept, count);
  CHECK(dec.waits * 20 <= dec.calls, "the decoder waited at %d of %d pictures", dec.waits, dec.calls);
  std::printf("%-16s %-18s open after %.2f s; %d of %d pictures; %.1f %% of a core\n", info(std).title,
              rec->encoder().name.c_str(), opened, kept, count, cpu / took * 100);
}

void cost_of_a_picture() {
  for (const VideoStd s : {VideoStd::Ntsc, VideoStd::Hdz540p60, VideoStd::Hdz720p60, VideoStd::Hdz1080p30}) {
    const auto &i = info(s);
    const int out_w = s == VideoStd::Ntsc ? 646 : s == VideoStd::Hdz1080p30 ? 1920 : i.width;
    std::vector<uint8_t> px(size_t(i.width) * i.height * 4), out(size_t(out_w) * i.height * 3 / 2);
    draw(px.data(), i.width, i.height, 1234);
    ClipPicture p(i.width, i.height, out_w, i.height);
    const auto layer = osd();
    p.make(px.data(), layer, out.data());
    const double t0 = now_s();
    for (int k = 0; k < 200; k++) p.make(px.data(), layer, out.data());
    const double ms = (now_s() - t0) * 1e3 / 200;
    std::printf("%-16s %d to %d wide: %.2f ms a picture, %.1f %% of a core\n", i.title, i.width, out_w, ms,
                ms * i.fps / 10);
  }
}

}  // namespace

int main(int argc, char **argv) {
#ifdef _WIN32
  timeBeginPeriod(1);
#endif
#ifdef _WIN32
  if (argc > 4 && std::string(argv[1]) == "child")
    return a_child_that_is_ended(argv[2], EncoderKind(std::atoi(argv[3])), std::atoi(argv[4]));
#endif
  // This thread is the decoder in all that follows, with the priority of the app's own. Each picture kept wakes the
  // clip's thread, which on a busy computer takes the core of one that is no more than its equal: a keep() that takes
  // long, and has waited for nothing.
  kp::boost_thread("decode");
  if (argc > 1 && std::string(argv[1]) == "cost") {
    Folder f("cost");
    cost_of_a_picture();
    for (const EncoderKind kind : kEncoderKinds)
      for (const VideoStd s : {VideoStd::Hdz540p60, VideoStd::Hdz720p60, VideoStd::Hdz1080p30})
        at_the_true_rate(only(kind), s, false, 5, f);
    return failures != 0;
  }
  if (argc > 2 && std::string(argv[1]) == "full") {
    a_disk_that_fills_up(argv[2]);
    return failures != 0;
  }
  places_on_the_grid();
  pictures_against_the_definition();
  a_clip_has_every_picture_in_its_place();
  a_slow_encoder_costs_pictures_and_no_time();
  how_a_clip_ends();
  encoders_that_fail();
  folders_that_cannot_be_written();
  the_folder_as_the_app_sees_it();
  a_clip_that_cannot_be_read_just_now();
#ifdef _WIN32
  a_clip_that_another_program_holds();
#endif
#ifdef __linux__
  if (argc < 2) ffmpeg_as_a_program();
#endif
  std::printf("the recorder: %d failures\n", failures);

  if (output_of("ffprobe -version").empty() || output_of("ffmpeg -version").empty()) {
    std::printf("no ffprobe and ffmpeg here to look at a clip with\n");
    return failures ? 1 : 77;
  }
  fragments_with_b_frames();
  h265_in_fragments();
  bool any = false;
  [[maybe_unused]] bool any_long = false;  // (a clip beyond 4 GB: once)
  for (const EncoderKind kind : kEncoderKinds) {
    auto rec = make_recorder(only(kind));
    const std::string name = rec->encoder().name;
    std::printf("%s: %s\n", said(kind), name.empty() ? "none" : name.c_str());
    if (name.empty()) continue;
    any = true;
    for (const Real &c : {Real{VideoStd::Ntsc, false, true, 646, 484}, {VideoStd::Ntsc, true, true, 860, 484},
                          {VideoStd::Pal, false, true, 768, 576}, {VideoStd::Pal, true, true, 1024, 576},
                          {VideoStd::Hdz720p60, false, true, 960, 720}, {VideoStd::Hdz720p60, true, false, 1280, 720},
                          {VideoStd::Hdz540p90, false, true, 720, 536}, {VideoStd::Hdz540p60, false, false, 720, 536},
                          {VideoStd::Hdz1080p30, false, true, 1920, 1080}}) {
      if (kind == EncoderKind::Processor && c.wide) continue;  // (the same but for their width)
      Folder f("clips");
      a_clip_that_plays(*rec, c, f);
    }
#ifdef _WIN32
    a_clip_whose_app_was_ended(kind, !any_long);
    any_long = true;
    an_encoder_that_fails_part_way(kind);
#endif
  }
  if (any) {
    Folder f("rate");
    at_the_true_rate(make_encoder, VideoStd::Hdz720p60, false, 3, f);
  }
  std::printf("%d failures\n", failures);
  return failures ? 1 : any ? 0 : 77;
}
