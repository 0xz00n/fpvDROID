// What a session has around it, faked for the tests: the radio (FakeEngine), the recorder, the system with its bus and
// its clock, workers that work when they are told to, and Bench, a session on all of these driven by hand. The Android
// app's FakeEngine.kt and AppHarness.kt.
#pragma once
#include <algorithm>
#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <deque>
#include <filesystem>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "app/session_core.h"
#include "checks.h"

namespace kp::desk {

inline std::string printed(const char *format, ...) {
  char s[400];
  va_list a;
  va_start(a, format);
  std::vsnprintf(s, sizeof s, format, a);
  va_end(a);
  return s;
}

// The recorder: a clip goes on until the test ends it (finish()).
class FakeRecorder : public Recorder {
public:
  ClipEncoder with{"H.264, a test's"};
  std::string refuses;
  ClipSpec spec;       // of the last clip begun
  int begun = 0;
  bool stopped = false;
  bool by_itself = false;  // a clip told to stop is saved at once

  ClipEncoder encoder() override { return with; }
  std::string start(const ClipSpec &s, std::function<void(bool, std::string)> done) override {
    const std::lock_guard l(_m);
    if (!refuses.empty()) return refuses;
    spec = s;
    begun++;
    stopped = false;
    _done = std::move(done);
    return "";
  }
  void stop() override {
    std::function<void(bool, std::string)> done;
    {
      const std::lock_guard l(_m);
      if (!_done) return;
      stopped = true;
      if (by_itself) done = std::exchange(_done, nullptr);
    }
    if (done) done(true, "Saved by itself");
  }
  bool stopping() override {
    const std::lock_guard l(_m);
    return _done && stopped;
  }
  bool making() override {
    const std::lock_guard l(_m);
    return static_cast<bool>(_done);
  }
  void keep(const Frame &, PictureBuffer &) override {}
  void feed_ends() override { stop(); }
  // The clip under way is saved, or has failed.
  void finish(const std::string &words = "Saved test clip", bool ok = true) {
    CHECK(making());
    if (_done) std::exchange(_done, nullptr)(ok, words);
  }

private:
  std::mutex _m;
  std::function<void(bool, std::string)> _done;
};

// The radio: it notes every call in order, answers open() and usb3_switch() as the test scripts, and keeps a small model
// of the radio, of which status() tells. As the real one where the app depends on it: a mode call takes effect at once, and only while it is open; open() starts the bank counter and clears
// what ended the receiver; a scan ends (when the test says so: finish_scan()) on the channel asked for if it was found,
// else on the strongest found, else on the one asked for, else idle; the calls that send the picture elsewhere end a
// clip. Every call may come from any thread.
class FakeEngine : public Engine {
public:
  struct Pilot {
    double mhz;
    std::string name;
    double snr;
    std::string std = "NTSC";
    bool hdz = false;
  };
  struct Std {
    std::string name;
    double rate;
  };

  Recorder *recorder = nullptr;
  std::function<int64_t()> now_ms;                // for the pilots' ages
  std::function<bool(const Adapter &)> on_bus;    // whether the adapter is there (none given: it is)
  std::function<void()> in_open, in_status;       // called inside those, outside the lock

  // ---- scripting ----
  std::deque<std::string> open_results, switch_results;  // of the next calls; once used up:
  std::string open_result, switch_result = "not_needed";
  bool fast = true;                    // superspeed()

  // ---- the radio ----
  bool is_open = false;
  std::string mode = "idle";
  double watch_hz = 0;
  bool watch_hdz = false;
  Std video_std{"NTSC", 59.94}, hdz_std{"HDZero 720p60", 59.9991};
  std::string hdz_undecoded;                              // the mode a VTX is in, where it is none the decoder takes
  std::string hdz_aspect;                                 // "16:9"
  std::optional<std::pair<int64_t, int64_t>> hdz_blocks;  // all, bad
  int64_t banks = 0;
  bool freeze_banks = false;           // the stream has silently stalled
  std::string stopped;                 // "wedged", "usb2_too_slow", "other": cleared by open()
  double usb2_mb_s = 0;
  std::string rx_state, rx_error;      // "": streaming while it is open
  bool locked = false;
  int64_t generation = 1;              // of the screen's picture: odd while there is one
  int64_t dropped = 0, decode_dropped = 0, stream_dropped = 0, late_busy = 0, restarts = 0;
  int msps = 40;                       // a watch's rate; 20: it has fallen back
  bool fallback_lasts = false;         // ... and so will the watches after it
  double dsp_load = 0.3, demod_load = 0;
  std::vector<Pilot> pilots;           // all it has ever seen (the real one lists its last scan's: this is the harder case)
  std::optional<RadioStatus::Test> test;
  PictureDelay delay;
  std::vector<Carrier> carriers;
  Recording::Progress recorded;

  // ---- what was asked ----
  std::vector<std::string> calls, logged;
  std::vector<std::string> named(const std::string &name) const {
    const std::lock_guard l(_m);
    std::vector<std::string> some;
    for (const std::string &c : calls)
      if (c == name || c.starts_with(name + " ")) some.push_back(c);
    return some;
  }
  int count(const std::string &name) const { return static_cast<int>(named(name).size()); }
  std::string last(const std::string &name) const {
    const auto some = named(name);
    return some.empty() ? "" : some.back();
  }
  // The calls of these names, in order, by name alone.
  std::string order(const std::vector<std::string> &names) const {
    const std::lock_guard l(_m);
    std::string s;
    for (const std::string &c : calls) {
      const std::string name = c.substr(0, c.find(' '));
      if (std::find(names.begin(), names.end(), name) != names.end()) s += (s.empty() ? "" : " ") + name;
    }
    return s;
  }
  int said(const std::string &part) const {  // lines of the log with it
    const std::lock_guard l(_m);
    return static_cast<int>(std::count_if(logged.begin(), logged.end(),
                                          [&](const std::string &s) { return s.find(part) != std::string::npos; }));
  }

  void finish_scan(const std::vector<Pilot> &found) {
    const std::lock_guard l(_m);
    CHECK(mode == "scan");
    for (const Pilot &f : found) {
      std::erase_if(pilots, [&](const Pilot &p) { return std::abs(p.mhz - f.mhz) < 4; });
      pilots.push_back(f);
      _seen[f.mhz] = now_ms ? now_ms() : 0;
    }
    const auto near = [&](const Pilot &p) { return _asked_hz > 0 && std::abs(p.mhz * 1e6 - _asked_hz) < 4e6; };
    const Pilot *to = nullptr;
    for (const Pilot &f : found)
      if (!to && near(f) && f.hdz == _asked_hdz) to = &f;
    for (const Pilot &f : found)
      if (!to && near(f)) to = &f;
    if (!to)
      for (const Pilot &f : found)
        if (!to || f.snr > to->snr) to = &f;
    watch_hdz = to ? to->hdz : _asked_hdz;
    watch_hz = to ? to->mhz * 1e6 : _asked_hz;
    mode = watch_hz > 0 && (fast || !watch_hdz) ? "watch" : "idle";
  }

  // The stream test under way is so many seconds in, or over.
  void test_runs(double rate_msps, double seconds, bool done = false) {
    const std::lock_guard l(_m);
    CHECK(mode == "test");
    const auto expected = static_cast<int64_t>(seconds * rate_msps * 1e6 / 8192);
    test = RadioStatus::Test();
    test->done = done, test->tuned = true;
    test->rate_msps = rate_msps, test->seconds = seconds;
    test->banks = test->expected = expected;
    test->longest_ms = 2, test->usb_core = 1;
    if (done) mode = "idle";
  }

  // ---- Engine ----
  std::string usb3_switch(const Adapter &a) override {
    const std::lock_guard l(_m);
    note("switch " + a.key());
    return next(switch_results, switch_result);
  }
  std::string open(const Adapter &a) override {
    {
      const std::lock_guard l(_m);
      note("open " + a.key());
    }
    if (in_open) in_open();
    const std::lock_guard l(_m);
    std::string error = next(open_results, open_result);
    if (error.empty() && on_bus && !on_bus(a)) error = "adapter not found";
    if (!error.empty()) return error;
    _adapter = a;
    is_open = true;
    mode = "idle";
    banks = 0;
    stopped = "";
    rx_state = "";
    usb2_mb_s = 0;
    return "";
  }
  void close() override {
    const std::lock_guard l(_m);
    note("close");
    ends_clip();
    is_open = false;
    mode = "idle";
  }
  bool superspeed() override {
    const std::lock_guard l(_m);
    return fast;
  }
  void scan(double prefer_hz, bool hdzero) override {
    const std::lock_guard l(_m);
    note("scan " + mhz(prefer_hz) + (hdzero ? " hdzero" : ""));
    ends_clip();
    if (!is_open) return;
    _asked_hdz = prefer_hz > 0 ? hdzero : watch_hdz;
    _asked_hz = prefer_hz > 0 ? prefer_hz : mode == "watch" ? watch_hz : 0;
    mode = "scan";
  }
  void watch(double hz, bool fresh, bool hdzero) override {
    const std::lock_guard l(_m);
    note("watch " + mhz(hz) + (fresh ? " fresh" : " again") + (hdzero ? " hdzero" : ""));
    if (fresh) ends_clip();
    if (!is_open) return;
    watch_hz = hz;
    watch_hdz = hdzero;
    mode = hdzero && !fast ? "idle" : "watch";  // (USB 2 carries no HDZero: the radio waits)
  }
  void idle() override {
    const std::lock_guard l(_m);
    note("idle");
    ends_clip();
    if (is_open) mode = "idle";
  }
  void sweep(double lo_hz, double hi_hz) override {
    const std::lock_guard l(_m);
    note("sweep " + mhz(lo_hz) + " " + mhz(hi_hz));
    ends_clip();
    if (is_open) mode = "sweep";
  }
  Spectrum spectrum(double lo_hz, double hi_hz) override {
    const std::lock_guard l(_m);
    return {lo_hz / 1e6, 0.5, {0, 1, NAN, 3}, carriers, mode == "sweep" ? (lo_hz + hi_hz) / 2e6 : 0, 33, 0, {}};
  }
  void stream_test(int rate_sel, double seconds) override {
    const std::lock_guard l(_m);
    note(printed("test %d %g", rate_sel, seconds));
    ends_clip();
    if (!is_open) return;
    mode = "test";
    test = RadioStatus::Test();
    test->tuned = true, test->rate_msps = rate_sel == 1 ? 40 : 20;
  }
  bool set_signal(const Settings &s) override {
    const std::lock_guard l(_m);
    note("signal");
    const auto [rate, gain, offset] = std::tuple(s.sample_rate, s.gain_auto ? -1.f : s.gain_db, s.offset_tune);
    return std::exchange(_signal, {rate, gain, offset}) != std::tuple(rate, gain, offset);
  }
  void set_picture(const Settings &s) override {
    const std::lock_guard l(_m);
    note("picture");
    picture = s;
  }
  void set_view(const Settings &s) override {
    const std::lock_guard l(_m);
    note(printed("view %.3f %d %.2f", s.aspect(), s.fit, s.scale));
  }
  void set_card_label(const std::string &label) override {
    const std::lock_guard l(_m);
    note("card " + label);
  }
  void hold_picture(int ms) override {
    const std::lock_guard l(_m);
    note("hold " + std::to_string(ms));
  }
  int64_t picture_generation() override {
    const std::lock_guard l(_m);
    return generation;
  }
  PictureDelay latency() override {
    const std::lock_guard l(_m);
    return delay;
  }
  void record_iq(double seconds, const std::string &prefix, Recording::File) override {
    const std::lock_guard l(_m);
    note(printed("record %g", seconds));
    recorded.waiting = seconds > 0 ? prefix : "";  // (none is ever taken up)
  }
  Recording::Progress recording() override {
    const std::lock_guard l(_m);
    return recorded;
  }
  void log(const std::string &line) override {
    const std::lock_guard l(_m);
    logged.push_back(line);
  }

  RadioStatus status() override {
    if (in_status) in_status();
    const std::lock_guard l(_m);
    statuses++;
    if (is_open && !freeze_banks && (!on_bus || on_bus(_adapter))) banks += 10;
    const bool watching = mode == "watch", undecoded = watch_hdz && !hdz_undecoded.empty(), picture = locked && !undecoded;
    const Std none{"", 0}, other{"HDZero " + hdz_undecoded, 0};
    const Std &std = undecoded ? other : !locked ? none : watch_hdz ? hdz_std : video_std;
    using Mode = RadioStatus::Mode;
    using Stopped = RadioStatus::Stopped;
    RadioStatus st;
    st.mode = watching          ? Mode::Watch
              : mode == "scan"  ? Mode::Scan
              : mode == "sweep" ? Mode::Sweep
              : mode == "test"  ? Mode::Test
                                : Mode::Idle;
    st.open = is_open, st.usb3 = fast;
    if (!stopped.empty())
      st.stopped = stopped == "wedged" ? Stopped::Wedged : stopped == "usb2_too_slow" ? Stopped::Usb2TooSlow : Stopped::Other;
    st.usb2_mb_s = usb2_mb_s;
    st.rx_state = !rx_state.empty() ? rx_state : is_open ? "streaming" : "closed", st.rx_error = rx_error;
    st.banks = banks, st.restarts = restarts;
    st.stream_dropped = stream_dropped, st.queue_dropped = dropped, st.decode_dropped = decode_dropped;
    st.late_busy = watching ? late_busy : 0;
    st.load = std::max(dsp_load, demod_load), st.demod_busiest = demod_load > 0 && demod_load >= dsp_load;
    st.watch_hz = watch_hz, st.watch_msps = watching ? msps : 0;
    st.hdzero = watch_hdz, st.fallback = msps == 20;
    const auto [rate, gain, offset] = _signal;
    st.tunes_beside = offset && fast && rate != RateChoice::R20 && !(st.fallback && fallback_lasts);
    st.gain_db = 30;
    if (watching && locked) st.snr_db = 27;
    if (mode == "scan") st.scan_step = 3, st.scan_steps = 29;
    st.video.locked = picture, st.video.lock = picture ? 0.95 : 0;
    st.video.std = std.name, st.video.video_std = video_std_named(std.name);
    st.video.rate = std.rate, st.video.fps = picture ? 59.94 : 0, st.video.colour = picture;
    if (picture && watch_hdz && !hdz_aspect.empty()) st.video.wide = hdz_aspect == "16:9";
    if (watching && watch_hdz) {
      if (undecoded) st.undecoded_mode = hdz_undecoded;
      st.hdz_blocks = hdz_blocks ? RadioStatus::Blocks{hdz_blocks->first, hdz_blocks->second} : RadioStatus::Blocks{};
    }
    st.test = test;
    for (const Pilot &p : pilots) {
      const auto seen = _seen.find(p.mhz);
      st.pilots.push_back({{p.mhz, p.name, static_cast<float>(p.snr), p.std, p.hdz},
                           seen == _seen.end() || !now_ms ? 0 : (now_ms() - seen->second) / 1000});
    }
    return st;
  }
  int statuses = 0;
  Settings picture;  // as last given

  mutable std::recursive_mutex _m;

private:
  static std::string mhz(double hz) { return printed("%.7g", hz / 1e6); }
  void note(std::string call) { calls.push_back(std::move(call)); }
  void ends_clip() {
    if (recorder) recorder->feed_ends();
  }
  static std::string next(std::deque<std::string> &some, const std::string &otherwise) {
    if (some.empty()) return otherwise;
    std::string s = std::move(some.front());
    some.pop_front();
    return s;
  }

  Adapter _adapter;
  double _asked_hz = 0;
  bool _asked_hdz = false;
  std::map<double, int64_t> _seen;
  // what a watch takes only when it starts, as the real radio has it at first
  std::tuple<RateChoice, float, bool> _signal{RateChoice::Auto, -1, false};
};

// A folder of the test's own, gone with it.
class TestFolder {
public:
  TestFolder() {
    static int n = 0;
    std::error_code e;
    const auto at = std::filesystem::temp_directory_path(e) /
                    printed("fpvdroid-test-%p-%d", static_cast<const void *>(&n), n++);
    std::filesystem::remove_all(at, e);
    std::filesystem::create_directories(at, e);
    _path = at.generic_string();
  }
  ~TestFolder() {
    std::error_code e;
    std::filesystem::remove_all(_path, e);
  }
  TestFolder(const TestFolder &) = delete;
  const std::string &path() const { return _path; }

private:
  std::string _path;
};

// The system: a clock moved by hand, a bus the test plugs adapters into, folders of its own.
struct FakeSystem {
  int64_t now = 1'000'000;
  std::vector<Adapter> bus;
  int lists = 0;
  std::string set_up_answer;  // "": it went well, and set_up_does is what that does
  GivenBack give_back_answer;
  std::function<void()> set_up_does, give_back_does;
  bool set_up_there = false;
  std::string holder;  // the program that has the adapter open, as who_has() finds it
  std::vector<std::string> asked_who;  // which adapters that was asked of
  ProcessorUse use;                    // what processor_use() answers
  std::vector<int64_t> asked_use;      // when it was asked for that ...
  std::vector<int64_t> looks;          // ... and when only to look
  std::vector<std::string> set_ups;  // "set up 1:4", "give back 1:4"
  std::vector<bool> screen;          // what keep_screen_on was told
  TestFolder folder;
  std::optional<int64_t> free = 50'000'000'000;
  int frees = 0;  // how often that was asked
  int folders = 0;  // how often the videos or the downloads folder was asked for
  std::string web;
  std::vector<std::string> asked, opened;
  bool opens = true;

  std::string videos() const { return folder.path() + "/Videos"; }
  std::string clips() const { return videos() + "/fpvDROID"; }

  SystemPorts ports() {
    SystemPorts p;
    p.now_ms = [this] { return now; };
    p.list_adapters = [this] {
      lists++;
      return bus;
    };
    p.set_up_adapter = [this](const Adapter *a) {
      set_ups.push_back("set up " + (a ? a->key() : "none"));
      if (set_up_answer.empty()) set_up_there = true;
      if (set_up_answer.empty() && set_up_does) set_up_does();
      return set_up_answer;
    };
    p.give_adapter_back = [this](const Adapter *a) {
      set_ups.push_back("give back " + (a ? a->key() : "none"));
      if (give_back_answer.failed.empty()) set_up_there = false;
      if (give_back_answer.failed.empty() && give_back_does) give_back_does();
      return give_back_answer;
    };
    p.set_up_there = [this] { return set_up_there; };
    p.who_has = [this](const Adapter &a) {
      asked_who.push_back(a.key());
      return holder;
    };
    p.processor_use = [this](bool answer) {
      (answer ? asked_use : looks).push_back(now);
      return answer ? use : ProcessorUse();
    };
    p.keep_screen_on = [this](bool on) { screen.push_back(on); };
    p.videos_folder = [this] {
      folders++;
      return videos();
    };
    p.downloads_folder = [this] {
      folders++;
      return folder.path() + "/Downloads";
    };
    p.log_file = [this] { return folder.path() + "/fpvdroid.log"; };
    p.system_line = [] { return std::string("a test's system"); };
    p.free_bytes = [this](const std::string &) {
      frees++;
      return free;
    };
    p.open_folder = p.open_url = [this](const std::string &what) {
      opened.push_back(what);
      return opens;
    };
    p.https_get = [this](const std::string &url, int) {
      asked.push_back(url);
      return web;
    };
    return p;
  }
};

// A worker that does its jobs when the bench settles, unless it is held: then it sits in the first of them.
class HandWorker : public Worker {
public:
  using Posts = std::deque<std::function<void()>>;
  bool held = false;
  size_t waiting() const { return _jobs.size(); }
  void run(const char *, std::function<void()> job, std::function<void()> done) override {
    _jobs.push_back({std::move(job), std::move(done)});
  }
  bool work(Posts &posts) {
    if (held || _jobs.empty()) return false;
    auto [job, done] = std::move(_jobs.front());
    _jobs.pop_front();
    job();
    if (done) posts.push_back(std::move(done));
    return true;
  }

private:
  std::deque<std::pair<std::function<void()>, std::function<void()>>> _jobs;
};

// An adapter the app knows, a TP-Link Archer T4U v3, in the computer's port 4: it comes up at USB 2, and at USB 3 it is on
// another bus.
inline Adapter at_usb2(const std::string &port = "4") {
  Adapter a;
  a.bus = 1, a.port = port, a.vid = 0x2357, a.pid = 0x0115, a.speed = 3;
  return a;
}
inline Adapter at_usb3(const std::string &port = "4") {
  Adapter a = at_usb2(port);
  a.bus = 2, a.speed = 4;
  return a;
}
inline Adapter with(Adapter a, Adapter::Access access, const std::string &driver = "") {
  a.access = access, a.driver = driver;
  return a;
}

// A session, as its thread runs it: what has been posted, then a turn if anything was or one is due.
class Bench {
public:
  FakeSystem system;
  FakeEngine engine;
  FakeRecorder recorder;
  SettingsStore settings{""};
  HandWorker usb, files, asks;
  Build build{false, "1.2.2"};
  std::unique_ptr<SessionCore> core;
  int changes = 0;  // how often a new state was told of

  Bench() {
    engine.recorder = &recorder;
    engine.now_ms = [this] { return system.now; };
    engine.on_bus = [this](const Adapter &a) {
      return std::any_of(system.bus.begin(), system.bus.end(), [&](const Adapter &x) { return x.key() == a.key(); });
    };
  }

  void channel(int mhz, char band, bool hdzero = false) {
    settings.update([&](Settings &s) { s.channel_mhz = mhz, s.band = band, s.hdzero = hdzero; });
  }
  void start() {
    _ports = system.ports();
    core = std::make_unique<SessionCore>(
        engine, recorder, settings, _ports, SessionCore::Workers{usb, files, asks},
        [this](std::function<void()> f) { _posted.push_back(std::move(f)); }, [this] { changes++; }, build);
    core->start();
    settle();
  }
  // F2 chosen, an adapter at USB 3 plugged in: it runs, and watches.
  void run() {
    if (settings.get().channel_mhz == 0) channel(5760, 'F');
    if (system.bus.empty()) system.bus = {at_usb3()};
    start();
    SAME(core->link().state, LinkState::Running);
    pass(300);
  }

  // All that there is to do at this time.
  void settle() {
    for (int i = 0;; i++) {
      bool any = false;
      for (HandWorker *w : {&usb, &files, &asks})
        if (w->work(_posted)) any = true;
      while (!_posted.empty()) {
        const auto f = std::move(_posted.front());
        _posted.pop_front();
        f();
        core->happened();
        any = true;
      }
      if (any || system.now >= core->turn_at()) core->turn();
      else return;
      if (i > 1000) {
        CHECK(!"the session comes to rest");
        return;
      }
    }
  }
  void pass(int64_t ms, int64_t step = 50) {
    for (const int64_t end = system.now + ms; system.now < end;) {
      system.now = std::min(end, system.now + step);
      settle();
    }
  }
  // Until it is so, `most` ms at the longest: how long that took.
  int64_t until(const char *what, int64_t most, const std::function<bool()> &so) {
    const int64_t from = system.now;
    while (!so() && system.now - from <= most) pass(50);
    if (!so()) {
      g_failed++;
      std::fprintf(stderr, "not within %lld ms: %s (link: %d %s)\n", static_cast<long long>(most), what,
                   static_cast<int>(core->link().state), core->link().message.c_str());
    }
    return system.now - from;
  }
  // The user does something: back when it has shown.
  template <class F>
  void act(F &&f) {
    f(*core);
    core->happened();
    settle();
    pass(50);
  }

  const AppState &state() {
    _shown = core->state();
    return *_shown;
  }
  LinkState link() const { return core->link().state; }
  std::string message() const { return core->link().message; }

  void plug(const Adapter &a, bool told = true) {
    std::erase_if(system.bus, [&](const Adapter &x) { return x.key() == a.key(); });
    system.bus.push_back(a);
    if (told) bus_changed();
  }
  void unplug(const Adapter &a, bool told = true) {
    std::erase_if(system.bus, [&](const Adapter &x) { return x.key() == a.key(); });
    if (told) bus_changed();
  }
  void bus_changed() {
    core->bus_changed();
    core->happened();
    settle();
  }

private:
  SystemPorts _ports;
  std::deque<std::function<void()>> _posted;
  std::shared_ptr<const AppState> _shown;
};

}  // namespace kp::desk
