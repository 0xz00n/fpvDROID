// NativeEngine (shell/native_engine.h): the radio, the screen and the recorder as the app's rules have them. The radio
// is the app's own, over the simulated receiver (native/tools/sim_receiver.cpp), which plays back a signal made here:
// NTSC stripes on a carrier at 5769 MHz. What is checked is what the engine adds: a clip ends before the picture goes
// elsewhere and not after, the screen is cleared after it, Vsync is two switches in one, every setting gets there, an
// adapter that cannot be opened is told of in words, and an IQ capture is in its zip (app/dev_tools.h) as the radio wrote it
// there. Waits are for things to happen, up to half a minute.
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <random>
#include <string>
#include <thread>
#include <vector>

#include "app/dev_tools.h"
#include "app/files.h"
#include "app/json.h"
#include "app/radio_status.h"
#include "radio/crc32.h"
#include "radio/recording.h"
#include "decoder_tests.h"  // native/tests: the signal, and CHECK
#include "log.h"
#include "shell/native_engine.h"
#include "tools/sim_receiver_quick.cpp"

namespace {

using kp::desk::Adapter;
using kp::desk::Composition;
using kp::desk::Display;
using kp::desk::Json;
using kp::desk::NativeEngine;
using kp::desk::NativeWindow;
using kp::desk::RectI;
using kp::desk::Screen;
using kp::desk::Settings;

constexpr Adapter kSim{.bus = 1, .port = "1", .vid = 0x0bda, .pid = 0xb812, .speed = 4};

bool wait_for(const std::function<bool()> &there, double seconds = 30) {
  const auto end = std::chrono::steady_clock::now() + std::chrono::duration<double>(seconds);
  while (!there()) {
    if (std::chrono::steady_clock::now() > end) return false;
    std::this_thread::sleep_for(std::chrono::milliseconds(5));
  }
  return true;
}

void set_env(const char *name, const std::string &value) {
#if defined(_WIN32)
  _putenv_s(name, value.c_str());
#else
  setenv(name, value.c_str(), 1);
#endif
}

// Four frames of moving stripes, 40 MS/s, on the carrier the .json beside it names. Played over and over by the
// receiver: a whole number of frames, so that its end goes on as its beginning.
std::string make_recording() {
  const Tv &tv = kNtscTv;
  const Signal s = moving_stripes(8 * tv.per_field / 2 * tv.line_us * 1e-6, tv);
  std::vector<int16_t> iq;
  iq.reserve(s.d.size() * 4);
  double phase = 0;
  for (const float mhz : s.d)
    for (int k = 0; k < 2; k++) {  // (the signal is at 20 MS/s)
      phase += 2 * M_PI * mhz / 40;
      iq.push_back(int16_t(std::lround(600 * std::cos(phase)) * 16));
      iq.push_back(int16_t(std::lround(600 * std::sin(phase)) * 16));
    }
  const auto base = std::filesystem::temp_directory_path() / "fpvdroid_engine_test";
  std::ofstream(base.string() + ".cs16", std::ios::binary)
      .write(reinterpret_cast<const char *>(iq.data()), std::streamsize(iq.size() * sizeof iq[0]));
  std::ofstream(base.string() + ".json") << R"({"sample_rate": 40000000, "centre_hz": 5769000000})";
  return base.string() + ".cs16";
}

// What is drawn, as numbers
struct Seen {
  std::mutex m;
  Composition last;                       // under m
  std::atomic<bool> vsync{false};
  std::atomic<int> whole{0}, parts{0};  // pictures given to the display, whole or a strip
};
class Stub final : public Display {
public:
  Stub(Seen &s, int w, int h, bool vsync) : _s(s) {
    const std::lock_guard l(_s.m);
    _s.last.width = w, _s.last.height = h, _s.vsync = vsync;
  }
  const char *name() const override { return "stub"; }
  bool resize(int, int) override { return true; }
  void set_vsync(bool on) override { _s.vsync = on; }
  bool wait_room(int) override { return true; }
  void picture(const uint8_t *, int, int height, int y0, int y1) override {
    (y0 == 0 && y1 == height ? _s.whole : _s.parts)++;
  }
  void layer(std::shared_ptr<const kp::PictureLayer>) override {}
  void card(const uint8_t *, int, int) override {}
  void ui(const uint8_t *, int, int, size_t, const RectI *, int) override {}
  Presented present(const Composition &c, const RectI *, int) override {
    const std::lock_guard l(_s.m);
    _s.last = c;
    return {.t = std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count()};
  }
  float refresh_hz() override { return 60; }
  Path path() override { return Path::Direct; }

private:
  Seen &_s;
};

// Of a clip being recorded, only its ends: how many there were, and what the radio was at just then
struct Clips final : kp::desk::Recorder {
  std::atomic<int> kept{0}, ends{0};
  std::function<std::string()> radio;
  std::string at_end;
  kp::desk::ClipEncoder encoder() override { return {}; }
  std::string start(const kp::desk::ClipSpec &, std::function<void(bool, std::string)>) override { return ""; }
  void stop() override {}
  bool stopping() override { return false; }
  bool making() override { return false; }
  void keep(const kp::Frame &, kp::PictureBuffer &) override { kept++; }
  void feed_ends() override {
    ends++;
    if (radio) at_end = radio();
  }
};

struct Rig {
  Seen seen;
  Clips clips;
  Screen screen{[this](const NativeWindow &, int w, int h, bool vsync, std::string &) -> std::unique_ptr<Display> {
    return std::make_unique<Stub>(seen, w, h, vsync);
  }};
  NativeEngine engine{screen, clips};
  Rig() {
    screen.attach({NativeWindow::Kind::Offscreen, nullptr, nullptr}, 1000, 500);
    screen.set_stage({0, 0, 1000, 500});
    clips.radio = [this] { return mode(); };
  }
  std::string mode() {  // "watch 5769"
    const auto st = engine.status();
    static const char *modes[] = {"idle", "scan", "watch", "test", "sweep"};
    const std::string m = modes[static_cast<int>(st.mode)];
    return m + (m == "watch" ? " " + std::to_string(int(std::lround(st.watch_hz / 1e6))) : "");
  }
  bool picture() { return engine.picture_generation() % 2 == 1; }
  Composition last() {
    const std::lock_guard l(seen.m);
    return seen.last;
  }
};

std::string g_recording;

void an_adapter_that_cannot_be_opened() {
  set_env("KP_SIM_FILE", "no such file.cs16");
  Rig r;
  const std::string why = r.engine.open(kSim);
  CHECK(why.find("no such file") != std::string::npos);
  CHECK(!r.engine.superspeed());
  // (and nothing that is asked of it then does any harm)
  r.engine.watch(5769e6, true, false);
  r.engine.idle();
  r.engine.close();
  CHECK(!r.engine.status().open && r.mode() == "idle");
  CHECK(!r.picture());
}

void usb3_is_not_asked_for_where_it_is() {
  Rig r;
  CHECK(r.engine.usb3_switch(kSim) == "not_needed");
}

void the_picture_comes_and_goes() {
  set_env("KP_SIM_FILE", g_recording);
  Rig r;
  Settings s;
  r.engine.set_picture(s);
  r.engine.set_signal(s);
  r.engine.set_view(s);
  CHECK(r.engine.open(kSim).empty());
  CHECK(r.engine.superspeed());
  CHECK(!r.picture());
  r.engine.watch(5769e6, true, false);
  CHECK(wait_for([&] { return r.picture(); }));
  CHECK(wait_for([&] { return r.clips.kept > 3; }));
  CHECK(wait_for([&] {
    const auto st = r.engine.status();
    return st.video.locked && st.video.video_std == kp::desk::VideoStd::Ntsc && st.video.fps > 0 && st.snr_db;
  }));
  CHECK(r.mode() == "watch 5769");
  const auto st = r.engine.status();
  CHECK(st.open && st.usb3 && !st.stopped && !st.hdzero && st.watch_msps == 40 && st.banks > 0 && st.load > 0);
  CHECK(wait_for([&] { return r.engine.latency().queued.has_value(); }));

  // strips with Vsync off; on, whole pictures, and the display waits: the two are one switch
  CHECK(wait_for([&] { return r.seen.parts > 20; }));
  CHECK(!r.seen.vsync);
  s.vsync = true;
  r.engine.set_picture(s);
  CHECK(wait_for([&] { return r.seen.vsync.load(); }));
  // (the field under way may still end in strips)
  CHECK(wait_for([&] {
    const int whole = r.seen.whole;
    r.seen.parts = 0;
    return wait_for([&] { return r.seen.whole >= whole + 5; }, 5) && r.seen.parts == 0;
  }));

  // the same channel again, for a setting: the picture and the clip go on
  const int64_t generation = r.engine.picture_generation();
  const int ends = r.clips.ends;
  r.engine.watch(5769e6, false, false);
  CHECK(r.clips.ends == ends);
  CHECK(!wait_for([&] { return r.engine.picture_generation() != generation; }, 0.6));

  // another: the clip ends while it is still the old one, and then the picture goes
  CHECK(wait_for([&] { return r.picture(); }));
  r.engine.watch(5880e6, true, false);
  CHECK(r.clips.ends == ends + 1);
  CHECK(r.clips.at_end == "watch 5769");
  CHECK(wait_for([&] { return !r.picture(); }));
  r.engine.watch(5769e6, true, false);
  CHECK(wait_for([&] { return r.picture(); }));

  // ... and so with everything else that takes the radio away
  const auto takes_it_away = [&](const char *what, const std::function<void()> &call, bool cleared) {
    const int64_t was = r.engine.picture_generation();
    r.engine.watch(5769e6, true, false);
    const bool came = wait_for([&] { return r.picture() && r.engine.picture_generation() > was; });  // (a new one)
    const int n = r.clips.ends;
    r.clips.at_end.clear();
    call();
    const bool good = came && r.clips.ends == n + 1 && r.clips.at_end == "watch 5769" && r.mode() != "watch 5769";
    if (!good)
      std::fprintf(stderr, "  %s: came %d, ends %d, at \"%s\"\n", what, came, r.clips.ends - n, r.clips.at_end.c_str());
    // (at once: a picture that nobody clears goes by itself, more than 1.2 s after its last line)
    return good && (!cleared || wait_for([&] { return !r.picture(); }, 1));
  };
  // (three goes, for a computer that is held up for a second)
  const auto takes = [&](const char *what, const std::function<void()> &call, bool cleared) {
    bool so = false;
    for (int i = 0; i < 3 && !so; i++) so = takes_it_away(what, call, cleared);
    CHECK(so);
    if (!so) std::fprintf(stderr, "  %s\n", what);
  };
  takes("scan", [&] { r.engine.scan(5769e6, false); }, true);
  takes("sweep", [&] { r.engine.sweep(5635e6, 5955e6); }, true);
  takes("idle", [&] { r.engine.idle(); }, false);
  takes("stream test", [&] { r.engine.stream_test(1, 5); }, false);
  takes("close", [&] { r.engine.close(); }, true);
}

// The Developer options over the radio itself: a capture is written by its threads straight into the zip, and what is in
// that is what kp_replay reads.
void a_capture_is_in_its_zip() {
  namespace fs = std::filesystem;
  using kp::desk::DevState;
  // No longer than the radio's queue for its packer holds, so that none of it is left out however late the packer gets
  // a core: it has no raised priority, as the radio's other threads have. (MEASURED 2026-12-31, two cores with three
  // busy programs on them: up to 0.37 s late. What a full queue leaves out is native/tests/radio_tests.cpp's.)
  constexpr double kSeconds = 0.2;
  constexpr auto kSamples = int64_t(kSeconds * 40e6);
  static_assert((kSamples + kp::BankHoles::kBank) * 8 <= kp::Recording::kRawQueueBytes);  // (its last block a whole one)
  struct Now final : kp::desk::Worker {
    void run(const char *, std::function<void()> job, std::function<void()> done) override { job(), done(); }
  } worker;
  const fs::path home = fs::temp_directory_path() / ("fpvdroid_engine_capture_" + std::to_string(std::random_device()()));
  fs::create_directories(home);
  Rig r;
  kp::desk::SettingsStore settings("");
  kp::desk::SystemPorts system;
  system.now_ms = [] { return int64_t(0); };
  system.downloads_folder = [&] { return kp::desk::utf8_of(home); };
  system.log_file = [&] { return kp::desk::utf8_of(home / "none.log"); };
  system.system_line = [] { return std::string("a computer"); };
  system.free_bytes = [](const std::string &) { return std::optional<int64_t>(); };
  {
    kp::desk::DevTools dev(r.engine, settings, system, worker, worker, [](const std::string &) {});
    CHECK(r.engine.open(kSim).empty());
    r.engine.watch(5769e6, true, false);
    dev.start_capture(kSeconds, false);
    CHECK(wait_for([&] {
      dev.poll();
      return dev.state().capture >= DevState::Capture::Saved;
    }));
    CHECK(dev.state().capture == DevState::Capture::Saved);
    if (dev.state().capture != DevState::Capture::Saved) std::fprintf(stderr, "  %s\n", dev.state().words.c_str());
  }
  std::vector<fs::path> files;
  for (const auto &f : fs::directory_iterator(home / "fpvDROID")) files.push_back(f.path());
  CHECK(files.size() == 1);
  const std::string zip = files.empty() ? "" : kp::desk::read_file(kp::desk::utf8_of(files[0])).value_or("");
  const auto field = [&](size_t at, int bytes) {
    size_t v = 0;
    while (bytes-- > 0) v = v << 8 | static_cast<uint8_t>(zip.at(at + size_t(bytes)));
    return v;
  };
  if (zip.size() > 1000) {
    const size_t size = field(18, 4), samples = 30 + field(26, 2), next = samples + size;
    CHECK(field(0, 4) == 0x04034b50 && zip.substr(samples, 4) == "PK48");
    CHECK(kp::crc32(0, zip.data() + samples, size) == field(14, 4));
    CHECK(field(next, 4) == 0x04034b50);
    const std::string json = zip.substr(next + 30 + field(next + 26, 2), field(next + 18, 4));
    const auto meta = Json::parse(json);
    const bool whole = meta && (*meta)["pk48_bytes"].whole() == int64_t(size) &&
                       (*meta)["samples"].whole() == kSamples && (*meta)["left_out"].whole() == 0;
    CHECK(whole);
    if (!whole) std::fprintf(stderr, "  %zu bytes, and the .json: %s\n", size, json.c_str());
  } else {
    CHECK(!"there is a zip");
  }
  std::error_code e;
  r.engine.close();
  fs::remove_all(home, e);
}

// Each of those that a watch takes only when it starts says so once, also where several change at a time
void the_settings_that_need_a_tune() {
  Rig r;
  Settings s;
  r.engine.set_signal(s);
  CHECK(!r.engine.set_signal(s));
  const auto needs_one = [&](const std::function<void(Settings &)> &change) {
    change(s);
    const bool first = r.engine.set_signal(s);
    return first && !r.engine.set_signal(s);
  };
  using kp::desk::DiversityChoice;
  using kp::desk::RateChoice;
  CHECK(needs_one([](Settings &x) { x.sample_rate = RateChoice::R40; }));  // (Auto is 40 too, but may fall back)
  CHECK(needs_one([](Settings &x) { x.sample_rate = RateChoice::R20; }));
  CHECK(needs_one([](Settings &x) { x.sample_rate = RateChoice::Auto; }));
  CHECK(needs_one([](Settings &x) { x.offset_tune = false; }));
  CHECK(needs_one([](Settings &x) { x.gain_auto = false, x.gain_db = 12; }));
  CHECK(needs_one([](Settings &x) { x.gain_db = 13; }));
  CHECK(needs_one([](Settings &x) { x.sample_rate = RateChoice::R40, x.offset_tune = true, x.gain_auto = true; }));
  // at once, with no tune
  s.diversity = DiversityChoice::Best, s.blind_spot_repair = false;
  CHECK(!r.engine.set_signal(s));
}

void the_view() {
  Rig r;
  Settings s;
  r.engine.set_card_label("R4");
  const auto placed = [&](const std::function<bool(const Composition &)> &so) {
    r.engine.set_view(s);
    return wait_for([&] {
      r.screen.redraw();
      return so(r.last());
    }, 10);
  };
  const auto about = [](float a, float b) { return std::fabs(a - b) < 1.5f; };
  // (of 1000 x 500, the NO SIGNAL card in the picture's place and shape)
  CHECK(placed([&](const Composition &c) { return about(c.card.w / c.card.h, 4.f / 3) && c.card.h <= 500.5f; }));
  s.wide = true;
  CHECK(placed([&](const Composition &c) { return about(c.picture.w, 500 * 16 / 9.f) && about(c.picture.h, 500); }));
  s.hdzero = true;  // its own shape, not the analog camera's
  CHECK(placed([&](const Composition &c) { return about(c.picture.w, 500 * 4 / 3.f); }));
  s.scale = 0.5f;
  CHECK(placed([&](const Composition &c) { return about(c.picture.h, 250); }));
  s.scale = 1, s.fit = 1;
  CHECK(placed([&](const Composition &c) { return about(c.picture.w, 1000) && about(c.picture.h, 500); }));
  s.fit = 2;
  CHECK(placed([&](const Composition &c) { return about(c.picture.w, 1000) && about(c.picture.h, 750); }));
}

}  // namespace

int main() {
  static std::atomic<int> no_font{0};
  kp::set_log_sink([](kp::LogLevel l, const char *line) {
    if (std::string(line).find("font was not taken") != std::string::npos) no_font++;
    if (l >= kp::LogLevel::Error || std::getenv("KP_TEST_VERBOSE")) std::fprintf(stderr, "    %s\n", line);
  });
  g_recording = make_recording();
  an_adapter_that_cannot_be_opened();
  usb3_is_not_asked_for_where_it_is();
  the_settings_that_need_a_tune();
  the_view();
  the_picture_comes_and_goes();
  a_capture_is_in_its_zip();
  CHECK(no_font == 0);
  std::error_code ec;
  std::filesystem::remove(g_recording, ec);
  std::filesystem::remove(std::filesystem::path(g_recording).replace_extension(".json"), ec);
  std::printf("native_engine_tests: %d checks, %d failed\n", g_checks, g_failed);
  return g_failed ? 1 : 0;
}
