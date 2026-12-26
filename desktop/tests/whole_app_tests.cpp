// The whole app, worked as a user works it: its window (shell/app_window.h), the session, the menu, the radio and the
// recorder as they are, over the simulated receiver, which plays a recording back. Its controls are found by their
// names and pressed with the mouse, its shortcuts typed; what came of it is read from the app's state, its settings and
// its files. All it writes goes into FOLDER, with a picture of the window at each station: to be looked at.
//
//   FPVDROID_WINDOW_TESTS=1 KP_SIM_FILE=rec.cs16 desk_whole_app_tests [FOLDER [NAME...]]     (else it is skipped)
//
// rec.json beside it says what it is of (kp_gen writes it): "vtx_hz", which has to be a channel's, and "hdzero". (The
// simulated receiver is true to an HDZero recording only on the adapter's 5 MHz grid: F2, not R4.)
// NAME: the cases whose name begins so; "cost" only when it is named. It puts its window on the screen for a minute or
// more, without taking the keyboard from anybody, and records clips (on Linux with the ffmpeg program): not beside
// other work that needs the computer.
#include <SDL3/SDL.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#if defined(_WIN32)
#include <windows.h>

#include <tlhelp32.h>
#undef NEAR  // (checks.h has one)
#elif defined(__linux__)
#include <dirent.h>
#include <unistd.h>
#endif

#include "app/channels.h"
#include "app/json.h"
#include "app/text.h"
#include "checks.h"
#include "log.h"
#include "platform/platform.h"
#include "record/recorder.h"
#include "shell/app_window.h"
#include "shell/system_ports.h"
#include "tools/sim_receiver_quick.cpp"
#include "ui/core.h"

using namespace kp::desk;
namespace fs = std::filesystem;

namespace {

double now_s() { return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count(); }
void wait(double s) { std::this_thread::sleep_for(std::chrono::duration<double>(s)); }

fs::path g_folder;
bool g_hdzero = false;   // the recording is of HDZero
Channel g_channel;       // ... and on the air there: its .json
std::FILE *g_log = nullptr;
std::mutex g_log_m;

void log_line(kp::LogLevel level, const char *line) {
  const std::lock_guard l(g_log_m);
  if (!g_log) return;
  std::fprintf(g_log, "%9.3f %c %s\n", now_s(), "DIWE"[int(level)], line);
  std::fflush(g_log);
}

// ---- the bus: one adapter, which can be pulled out and plugged in again ----
std::atomic<bool> g_plugged{true};
std::atomic<int> g_opened{0};  // folders and pages the system was asked for
std::atomic<bool> g_screen_on{false};
std::atomic<bool> g_hangs{false};  // the rules' thread is in a call to the system that does not come back

SystemPorts ports() {
  SystemPorts s = simulated_ports();
  s.now_ms = [clock = s.now_ms] {
    while (g_hangs) wait(0.1);
    return clock();
  };
  s.list_adapters = [all = s.list_adapters] { return g_plugged ? all() : std::vector<Adapter>(); };
  s.videos_folder = [] { return (g_folder / "videos").string(); };
  s.downloads_folder = [] { return (g_folder / "downloads").string(); };
  s.log_file = [] { return (g_folder / "app.log").string(); };
  s.open_folder = s.open_url = [](const std::string &) { return g_opened++, true; };
  s.keep_screen_on = [](bool on) { g_screen_on = on; };
  return s;
}

// Pulled out: nothing comes from it any more, and the bus has it no longer.
void plug(bool in) {
  if (wsdr::g_sim) wsdr::g_sim->silent_40 = !in;
  g_plugged = in;
}

// ---- what the threads cost ----
#if defined(_WIN32)
double seconds_of(const FILETIME &f) { return double(uint64_t(f.dwHighDateTime) << 32 | f.dwLowDateTime) * 1e-7; }
unsigned long this_thread() { return GetCurrentThreadId(); }
double process_cpu() {
  FILETIME made, ended, kernel, user;
  GetProcessTimes(GetCurrentProcess(), &made, &ended, &kernel, &user);
  return seconds_of(kernel) + seconds_of(user);
}
// CPU seconds of each thread so far, by its number; and which of them draws
std::map<unsigned long, double> threads_cpu(unsigned long &render) {
  std::map<unsigned long, double> all;
  const HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPTHREAD, 0);
  THREADENTRY32 t{.dwSize = sizeof t};
  for (BOOL more = Thread32First(snap, &t); more; more = Thread32Next(snap, &t)) {
    if (t.th32OwnerProcessID != GetCurrentProcessId()) continue;
    const HANDLE h = OpenThread(THREAD_QUERY_LIMITED_INFORMATION, FALSE, t.th32ThreadID);
    if (!h) continue;
    FILETIME made, ended, kernel, user;
    if (GetThreadTimes(h, &made, &ended, &kernel, &user)) all[t.th32ThreadID] = seconds_of(kernel) + seconds_of(user);
    PWSTR name = nullptr;
    if (SUCCEEDED(GetThreadDescription(h, &name)) && name) {
      if (std::wstring(name) == L"screen") render = t.th32ThreadID;
      LocalFree(name);
    }
    CloseHandle(h);
  }
  CloseHandle(snap);
  return all;
}
#elif defined(__linux__)
unsigned long this_thread() { return static_cast<unsigned long>(gettid()); }
double process_cpu() {
  timespec t{};
  clock_gettime(CLOCK_PROCESS_CPUTIME_ID, &t);
  return double(t.tv_sec) + double(t.tv_nsec) * 1e-9;
}
std::map<unsigned long, double> threads_cpu(unsigned long &render) {
  std::map<unsigned long, double> all;
  for (const auto &d : fs::directory_iterator("/proc/self/task")) {
    std::ifstream f(d.path() / "stat");
    std::string line;
    std::getline(f, line);
    const size_t from = line.find('('), to = line.rfind(')');
    if (to == std::string::npos) continue;
    const unsigned long id = std::stoul(d.path().filename().string());
    if (line.substr(from + 1, to - from - 1) == "screen") render = id;
    std::istringstream rest(line.substr(to + 2));
    std::string skip;
    for (int i = 0; i < 11; i++) rest >> skip;
    double user = 0, kernel = 0;
    rest >> user >> kernel;
    all[id] = (user + kernel) / double(sysconf(_SC_CLK_TCK));
  }
  return all;
}
#else
unsigned long this_thread() { return 0; }
double process_cpu() { return 0; }
std::map<unsigned long, double> threads_cpu(unsigned long &) { return {}; }
#endif

// ---- who works it ----
std::vector<Core::Control> g_controls;  // of the menu's last frame (the window's thread)

#if defined(__APPLE__)
constexpr SDL_Keymod kHeld = SDL_KMOD_LGUI;
#else
constexpr SDL_Keymod kHeld = SDL_KMOD_LCTRL;
#endif

class User {
public:
  explicit User(SettingsStore &s) : _settings(s) {}

  // ---- what there is to see ----
  // On the window's thread, after each of its turns
  void look(const Turn &t) {
    if (core().controls != &g_controls) core().controls = &g_controls, core().next = 0;
    const std::lock_guard l(_m);
    _state = t.state;
    _window = t.window;
    if (_frames != t.menu_frames) _controls = g_controls;
    _frames = t.menu_frames;
    _screen = &t.screen;
    _shots = &t.shots;
    _main = this_thread();
    _turns++;
  }
  std::shared_ptr<const AppState> state() const {
    const std::lock_guard l(_m);
    return _state ? _state : std::make_shared<const AppState>();
  }
  Settings settings() const { return _settings.get(); }
  void set(const std::function<void(Settings &)> &f) { _settings.update(f); }
  WindowInfo window() const {
    const std::lock_guard l(_m);
    return _window;
  }
  int frames() const {
    const std::lock_guard l(_m);
    return _frames;
  }
  int turns() const {
    const std::lock_guard l(_m);
    return _turns;
  }
  unsigned long main_thread() const { return _main; }
  Screen *screen() const { return _screen; }

  bool until(const char *what, const std::function<bool()> &so, double seconds = 20) {
    const double t0 = now_s();
    g_checks++;
    while (!so()) {
      if (now_s() - t0 > seconds || _over) {
        g_failed++;
        const auto s = state();
        std::fprintf(stderr, "%s: not within %.0f s: %s (the status: \"%s\" \"%s\")\n", _case.c_str(), seconds, what,
                     s->headline.c_str(), s->detail.c_str());
        return false;
      }
      wait(0.01);
    }
    _took = now_s() - t0;
    return true;
  }
  bool until(const char *what, const std::function<bool(const AppState &)> &so, double seconds = 20) {
    return until(what, [&] { return so(*state()); }, seconds);
  }
  double took() const { return _took; }
  bool picture(double seconds = 20) {
    return until("a picture", [](const AppState &s) { return s.locked; }, seconds);
  }

  // ---- what there is to do ----
  // On the window's thread, as SDL asks of nearly all its calls
  void on_main(std::function<void(SDL_Window *)> what) {
    struct Job {
      std::function<void(SDL_Window *)> what;
      std::atomic<bool> done{false};
    };
    const auto job = std::make_shared<Job>();
    job->what = std::move(what);
    SDL_RunOnMainThread(
        [](void *me) {
          const std::unique_ptr<std::shared_ptr<Job>> j(static_cast<std::shared_ptr<Job> *>(me));
          int n = 0;
          SDL_Window **all = SDL_GetWindows(&n);
          if (n) (*j)->what(all[0]);
          SDL_free(all);
          (*j)->done = true;
        },
        new std::shared_ptr<Job>(job), false);
    for (const double end = now_s() + 10; !job->done && now_s() < end && !_over;) wait(0.002);
    CHECK(job->done);
  }
  void push(SDL_Event e) {
    on_main([&](SDL_Window *w) {
      e.window.windowID = SDL_GetWindowID(w);  // (in the same place for all of these)
      SDL_PushEvent(&e);
    });
  }
  void key(SDL_Keycode k, SDL_Keymod mod = SDL_KMOD_NONE) {
    for (const bool down : {true, false}) {
      SDL_Event e{};
      e.type = down ? SDL_EVENT_KEY_DOWN : SDL_EVENT_KEY_UP;
      e.key.key = k, e.key.mod = mod, e.key.down = down;
      push(e);
    }
  }
  // (x, y: in pixels, as the menu has them; SDL's events are in the desktop's units)
  void move(float x, float y) {
    SDL_Event e{};
    e.type = SDL_EVENT_MOUSE_MOTION;
    const float d = shape().density;
    e.motion.x = x / d, e.motion.y = y / d;
    push(e);
  }
  void button(bool down, float x, float y, int clicks = 1) {
    SDL_Event e{};
    e.type = down ? SDL_EVENT_MOUSE_BUTTON_DOWN : SDL_EVENT_MOUSE_BUTTON_UP;
    e.button.button = SDL_BUTTON_LEFT, e.button.down = down, e.button.clicks = Uint8(clicks);
    const float d = shape().density;
    e.button.x = x / d, e.button.y = y / d;
    push(e);
  }
  void wheel(float dy) {
    SDL_Event e{};
    e.type = SDL_EVENT_MOUSE_WHEEL;
    e.wheel.y = dy;
    push(e);
  }
  std::optional<Core::Control> find(const std::string &id, int nth = 0) const {
    const std::lock_guard l(_m);
    for (const Core::Control &c : _controls)
      if (c.id == id && nth-- == 0) return c;
    return std::nullopt;
  }
  // Pressed `across` of the way along it; rolled into sight first
  bool click(const std::string &id, float across = 0.5f, int nth = 0) {
    std::optional<Core::Control> c, was;
    for (int i = 0; i < 80; i++) {
      wait(0.12);
      was = std::exchange(c, find(id, nth));
      if (c && (!was || was->y != c->y || was->x != c->x)) continue;  // (a section is opening, or the page rolls)
      const Shape at = shape();
      const auto rail = find(raw(Txt::tab_channel));
      // only what is on a page rolls
      if (!c || !rail || at.dialog || c->x < rail->x + rail->w || c->x > rail->x + 640 * at.scale) break;
      const float top = rail->y, bottom = float(at.height) - 14 * at.scale;
      if (c->y >= top && c->y + c->h <= bottom) break;
      move(rail->x + rail->w + 12 * at.scale, float(at.height) * 0.7f);
      wheel(c->y < top ? 1.f : -1.f);
      wait(0.1);
    }
    g_checks++;
    if (!c || !c->enabled) {
      g_failed++;
      std::fprintf(stderr, "%s: %s \"%s\"\n", _case.c_str(), c ? "it is grey:" : "there is no", id.c_str());
      return false;
    }
    const float x = c->x + c->w * across, y = c->y + c->h / 2;
    move(x, y), wait(0.03);
    button(true, x, y), wait(0.05), button(false, x, y);
    wait(0.35);  // (so that the next is no double click)
    return true;
  }
  bool click(Txt id, float across = 0.5f, int nth = 0) { return click(std::string(raw(id)), across, nth); }
  bool segment(Txt id, int i, int n) { return click(id, (float(i) + 0.5f) / float(n)); }
  void tab(Tab t) {
    static constexpr Txt kNames[] = {Txt::tab_channel, Txt::tab_spectrum, Txt::tab_view,
                                     Txt::tab_picture, Txt::tab_signal,   Txt::tab_dvr};
    click(kNames[int(t)]);
    CHECK(settings().tab == int(t));
  }
  void size(int w, int h) {
    on_main([=](SDL_Window *win) { SDL_SetWindowSize(win, w, h), SDL_SyncWindow(win); });
  }

  void shot(const std::string &name) {
    move(1, 1);  // (no tooltip in it, nor a control lit)
    wait(0.35);
    const fs::path file = g_folder / (_case + "_" + name + ".png");
    std::error_code ec;
    fs::remove(file, ec);
    on_main([&](SDL_Window *) { _shots->take(file.string()), _screen->redraw(); });
    until("the picture of the window", [&] { return fs::exists(file, ec) && fs::file_size(file, ec) > 1000; }, 10);
    wait(0.1);
  }

  void over() { _over = true; }
  std::string _case;

private:
  // The window as it is now
  struct Shape {
    int height = 0;  // px
    float density = 1, scale = 1;
    bool dialog = false;  // one is open
  };
  Shape shape() {
    Shape s;
    on_main([&](SDL_Window *w) {
      int width = 0;
      SDL_GetWindowSizeInPixels(w, &width, &s.height);
      s.density = SDL_GetWindowPixelDensity(w);
      s.scale = core().scale;
      s.dialog = dialog_open(core());
    });
    return s;
  }

  SettingsStore &_settings;
  mutable std::mutex _m;
  std::shared_ptr<const AppState> _state;
  WindowInfo _window;
  std::vector<Core::Control> _controls;
  int _frames = 0, _turns = 0;
  Screen *_screen = nullptr;
  Shots *_shots = nullptr;
  std::atomic<unsigned long> _main{0};
  std::atomic<bool> _over{false};
  double _took = 0;
};

// One run of the app, `use` working it.
struct Case {
  const char *name;
  void (*use)(User &);
  bool first = false;     // the first start there ever was: with no settings
  bool measures = false;  // the cost: no screenshots, whose Display takes its time too
};
void run(const Case &k) {
  const std::string file = (g_folder / "settings.json").string();
  std::error_code ec;
  if (k.first) fs::remove(file, ec);
  const auto settings = std::make_shared<SettingsStore>(file);
  if (!k.first)  // one who has watched this channel before
    settings->update([](Settings &s) {
      s = Settings();
      s.channel_mhz = g_channel.mhz, s.band = g_channel.band, s.hdzero = g_hdzero;
    });
  plug(true);
  Command c;
  c.width = k.measures ? 1600 : 1280, c.height = k.measures ? 900 : 800;
  c.quit_after = 300;  // (whatever comes)
  if (!k.measures) c.shots = {{"", 1e5}};
  OneApp one("fpvdroid_whole_app_test");
  CHECK(one.first());
  User user(*settings);
  user._case = k.name;
  std::thread works([&] {
    if (user.until("the window", [&] { return user.turns() > 2; })) k.use(user);
    std::ofstream(g_folder / "asked") << std::to_string(now_s());  // (for the process that waits for this one's end)
    user.key(SDLK_Q, kHeld);
  });
  const std::string why = run_app(c, settings, ports(), one, [&](const Turn &t) { user.look(t); });
  user.over();
  works.join();
  SAME(why, "");
}

std::vector<fs::path> files(const fs::path &in, const std::string &ending) {
  std::vector<fs::path> all;
  std::error_code ec;
  for (const auto &f : fs::directory_iterator(in, ec))
    if (f.path().string().ends_with(ending)) all.push_back(f.path());
  std::sort(all.begin(), all.end());
  return all;
}
std::vector<fs::path> clips() { return files(g_folder / "videos" / "fpvDROID", ".mp4"); }
std::vector<fs::path> dev(const std::string &ending) { return files(g_folder / "downloads" / "fpvDROID", ending); }

// ------------------------------------------------------------------------------------------------ the cases

// A first start: it scans by itself, finds the VTX, and takes its channel.
void first_start(User &u) {
  if (!u.until("a scan", [](const AppState &s) { return s.scanning && s.scan_step > 2; })) return;
  u.shot("1_scanning");
  u.until("the end of the scan", [](const AppState &s) { return !s.scanning && s.radio_ready; }, 40);
  std::printf("  scanned in %.1f s more\n", u.took());
  if (!u.picture()) return;
  const Settings s = u.settings();
  CHECK(s.hdzero == g_hdzero);
  CHECK(s.channel_mhz == g_channel.mhz && s.band == g_channel.band);
  CHECK(u.state()->found.size() == 1 && u.state()->found[0].hdz == g_hdzero);
  CHECK(u.state()->tone == Tone::Live);
  u.until("the screen kept on", [&] {
#if defined(__linux__)  // (there it is the window's, by SDL)
    u.on_main([](SDL_Window *) { g_screen_on = !SDL_ScreenSaverEnabled(); });
#endif
    return g_screen_on.load();
  });
  std::string title;
  u.until("the channel in the title", [&] {
    u.on_main([&](SDL_Window *w) { title = SDL_GetWindowTitle(w); });
    return title == "fpvDROID" + std::string(kSep) + (g_hdzero ? "HDZero " : "") + g_channel.name();
  });
  wait(1);
  u.shot("2_found");
}

// Every tab, a channel by a tile, by its name, by what the scan found; the sweep and back.
void tabs(User &u) {
  if (!u.picture()) return;
  wait(1.2);  // (the figures are there)
  static constexpr const char *kNames[] = {"channel", "spectrum", "view", "picture", "signal", "dvr"};
  for (int t = 0; t < kTabs; t++) {
    u.tab(Tab(t));
    if (Tab(t) == Tab::Picture) u.click(g_hdzero ? Txt::system_hdzero : Txt::system_analog);
    wait(0.5);
    u.shot(std::string("tab_") + std::to_string(t + 1) + "_" + kNames[t]);
    CHECK(u.state()->locked);
  }

  // another channel: no picture there, and the card says which it is
  u.tab(Tab::Channel);
  u.click("R7");
  const std::string other = g_hdzero ? "HDZero R7" : "R7";
  u.until("another channel", [&](const AppState &s) { return !s.locked && s.headline.starts_with(other); });
  wait(1);
  u.shot("no_picture");
  u.click(g_channel.name());
  u.picture();
  // by its name; the first letter alone is shown
  u.key(SDLK_R);
  u.until("the letter over the picture", [&] { return u.window().typed == "R"; });
  u.key(SDLK_1);
  u.until("R1", [&] { return u.settings().channel_mhz == 5658; });
  const std::string name = g_channel.name();
  u.key(SDL_Keycode(std::tolower(name[0]))), u.key(SDL_Keycode(name[1]));
  u.until("that channel", [&] { return u.settings().channel_mhz == g_channel.mhz && u.settings().hdzero == g_hdzero; });
  u.picture();
}

void sweep(User &u) {
  if (!u.picture()) return;
  u.tab(Tab::Spectrum);
  if (g_hdzero) u.click("system", 5 / 6.f);
  CHECK(u.state()->locked);  // (the tab alone interrupts nothing)
  u.click("sweep");
  u.until("a sweep", [](const AppState &s) { return s.sweeping && s.spectrum && s.spectrum->sweeps > 0; }, 30);
  std::printf("  a pass of the sweep took %.1f s\n", u.took());
  wait(0.5);
  u.shot("sweeping");
  // the VTX is seen where it is: that is picked in the graph, and watched. (There may be a second one 40 MHz from it:
  // the simulated receiver folds the recording there.)
  const auto seen = [](const AppState &s) {
    return s.spectrum && std::any_of(s.spectrum->carriers.begin(), s.spectrum->carriers.end(),
                                     [](const Carrier &c) { return std::abs(c.mhz - g_channel.mhz) < 4; });
  };
  u.until("the VTX in the spectrum", seen);
  const Span span = plan_of(u.settings()).span;
  u.click("graph", float((g_channel.mhz - double(span.lo)) / (span.hi - span.lo)));
  CHECK(u.settings().channel_mhz == g_channel.mhz);
  u.until("the end of the sweep", [](const AppState &s) { return !s.sweeping; });
  u.picture();
  u.shot("back");
  // and given up: the channel comes back by itself
  u.click("sweep");
  u.until("a sweep", [](const AppState &s) { return s.sweeping; });
  u.tab(Tab::Channel);
  u.until("the end of the sweep", [](const AppState &s) { return !s.sweeping; });
  u.picture();
}

// Every switch of the picture and the signal, both ways, with the picture there after each.
void switches(User &u) {
  if (!u.picture()) return;
  u.tab(Tab::Picture);
  const auto both_ways = [&](Txt what, bool Settings::*is) {
    const bool was = u.settings().*is;
    u.click(what);
    CHECK(u.settings().*is != was);
    wait(0.3);
    CHECK(u.state()->locked);
    u.click(what);
    CHECK(u.settings().*is == was);
    wait(0.2);
  };
  u.click(Txt::vsync);
  CHECK(u.settings().vsync);
  wait(2.5);
  CHECK(u.state()->locked);
  std::printf("  Vsync: %d presents/s, %s\n", u.screen()->status().presents, latency_json(u.screen()->latency()).c_str());
  const int whole = u.screen()->status().presents;
  CHECK(whole > 20 && whole < 130);
  u.click(Txt::vsync);
  wait(2.5);
  std::printf("  strips: %d presents/s, %s\n", u.screen()->status().presents, latency_json(u.screen()->latency()).c_str());
  CHECK(u.screen()->status().presents > whole);  // (on Windows as many as there are strips, 480 a second)
  u.click(g_hdzero ? Txt::system_hdzero : Txt::system_analog);
  wait(0.4);
  if (g_hdzero) {
    both_ways(Txt::hdzero_osd, &Settings::osd);
    both_ways(Txt::hdzero_hide, &Settings::hdz_hide);
  } else {
    both_ways(Txt::comb_filter, &Settings::comb);
    both_ways(Txt::smooth_lines, &Settings::smooth_lines);
    for (const int frames : {0, 1, 2}) {
      u.segment(Txt::hold_torn, frames, 3);
      CHECK(u.settings().hold_frames == frames);
      wait(0.3);
      CHECK(u.state()->locked);
    }
    both_ways(Txt::auto_levels, &Settings::auto_levels);
    both_ways(Txt::noise_filter, &Settings::noise_filter);
    both_ways(Txt::weak_signal, &Settings::weak_signal);
  }

  // the signal's: each tunes anew, and the picture comes back
  u.tab(Tab::Signal);
  const auto back = [&](const char *what) {
    wait(0.6);
    if (u.picture()) std::printf("  %s: a picture again\n", what);
  };
  const auto rate = [&](int msps) {
    return [msps](const AppState &s) { return s.locked && s.info && s.info->rate_msps == msps; };
  };
  if (!g_hdzero) {
    u.segment(Txt::sample_rate, 2, 3);
    u.until("20 MS/s", rate(20));
    u.shot("20msps");
  }
  u.segment(Txt::sample_rate, 1, 3), u.until("40 MS/s", rate(40));
  u.segment(Txt::sample_rate, 0, 3), back("Auto");
  u.segment(Txt::diversity, 0, 2), back("Best");
  CHECK(u.settings().diversity == DiversityChoice::Best);
  u.segment(Txt::diversity, 1, 2), back("Combine");
  both_ways(Txt::blind_spot_repair, &Settings::blind_spot_repair);
  u.click(Txt::offset_tune), back("centred");
  u.click(Txt::offset_tune), back("beside the channel");
  u.segment(Txt::gain, 1, 2);
  back("a gain by hand");
  u.click(Txt::manual_gain, 0.4f);
  CHECK(std::abs(u.settings().gain_db - 30) > 1);
  back("another gain");
  u.shot("signal_by_hand");
  u.segment(Txt::gain, 0, 2), back("its own gain");
}

// The window: full screen, another size, all of the screen, small; the menu away, with the figures in the bars.
void window(User &u) {
  if (!u.picture()) return;
  const auto full = [&](bool on) { return [&u, on] { return u.window().fullscreen == on; }; };
  u.key(SDLK_F11);
  u.until("full screen", full(true));
  wait(1);
  u.shot("1_full_with_menu");
  u.key(SDLK_M);
  wait(3.8);  // (the hint has gone)
  u.shot("2_full");
  const auto s = u.state();
  CHECK(s->info && s->info->rate_msps == 40);
  u.key(SDLK_ESCAPE);
  u.until("the window again", full(false));
  CHECK(!u.settings().menu_open && u.state()->locked);
  u.size(1300, 700);
  wait(0.8);
  u.shot("3_wide_no_menu");
  u.key(SDLK_I), wait(0.5);
  CHECK(u.settings().info_detail == InfoDetail::None);
  u.key(SDLK_I), wait(0.5);
  u.shot("4_minimal");
  u.key(SDLK_I);
  u.size(700, 900);
  wait(0.8);
  u.shot("5_tall");
  u.key(SDLK_M), wait(0.5);
  u.shot("6_menu_covers");
  u.on_main([](SDL_Window *w) { SDL_MaximizeWindow(w); });
  u.until("maximised", [&] { return u.settings().maximized; });
  wait(0.8);
  u.shot("7_maximised");
  u.on_main([](SDL_Window *w) { SDL_RestoreWindow(w); });
  u.until("as it was", [&] { return !u.settings().maximized; });
  for (int i = 0; i < 40; i++) u.size(800 + 13 * i, 600 + 7 * (i % 20)), wait(0.02);
  u.size(1280, 800);
  wait(0.8);
  CHECK(u.state()->locked && u.window().trouble.empty());
  // the picture's shape and size
  u.tab(Tab::View);
  if (!g_hdzero) u.segment(Txt::aspect_ratio, 1, 2);
  u.segment(Txt::scaling, 2, 3);
  wait(0.4);
  u.shot("8_crop");
  u.segment(Txt::scaling, 0, 3);
  u.click(Txt::size, 0.35f);
  CHECK(u.settings().scale < 0.9f);
  wait(0.4);
  u.shot("9_small");
  // put away, nothing is drawn; and it comes back
  u.on_main([](SDL_Window *w) { SDL_MinimizeWindow(w); });
  wait(2.5);
  bool away = false;  // (WSLg's X server leaves it where it is)
  u.on_main([&](SDL_Window *w) { away = SDL_GetWindowFlags(w) & SDL_WINDOW_MINIMIZED; });
  const int frames = u.frames();
  wait(1.5);
  if (away) SAME(u.frames(), frames);
  else std::printf("  the window was not put away\n");
  u.on_main([](SDL_Window *w) { SDL_RestoreWindow(w); });
  u.until("drawn again", [&] { return u.screen()->status().presents > 20; });  // (they are counted once a second)
  CHECK(u.state()->locked);
}

// Whether clips can be made here (on Linux they take the ffmpeg program).
bool records(User &u) {
  u.until("the encoder", [](const AppState &s) { return !s.encoders.empty(); });
  const bool any = !u.state()->encoders.empty() && u.state()->encoders[0] != tr(Txt::dvr_encoder_none);
  if (!any) std::printf("  no encoder here: no clip\n");
  return any;
}

// A clip by the button, one by itself on another start of the picture, and one that a change of channel ends.
void clip(User &u) {
  if (!u.picture() || !records(u)) return;
  const size_t before = clips().size();
  std::printf("  %s\n", u.state()->encoders[0].c_str());
  using Kind = RecordState::Kind;
  const auto is = [](Kind k) { return [k](const AppState &s) { return s.record.kind == k; }; };
  u.until("a Record button", is(Kind::Ready));
  // With the menu away: an arrow that is left on the button goes from over the picture, and so does what it says of the
  // button, whether that was pressed or not
  u.key(SDLK_M);
  const auto over_the_picture = [&] {
    std::pair<bool, bool> there;  // the arrow, the tooltip
    u.on_main([&](SDL_Window *) { there = {SDL_CursorVisible(), !core().tip.empty()}; });
    return there;
  };
  if (const auto b = u.find("record")) {
    u.move(b->x + b->w / 3, b->y + b->h / 2);  // (not where the click comes: a move brings the arrow back)
    wait(1.5);
    CHECK(over_the_picture() == std::pair(true, true));
    wait(2.5);
    CHECK(over_the_picture() == std::pair(false, false));
  }
  u.click("record");
  u.until("a clip", is(Kind::Recording));
  wait(1);
  CHECK(over_the_picture() == std::pair(true, false));
  wait(3);
  CHECK(over_the_picture() == std::pair(false, false));
  wait(1);
  u.key(SDLK_M);
  u.shot("recording");
  u.key(SDLK_R, kHeld);
  u.until("its end", is(Kind::Ready));
  u.until("the clip", [&] { return clips().size() == before + 1; });
  u.until("the word of it", [](const AppState &s) { return !s.notices.empty(); });
  std::printf("  \"%s\"\n", u.state()->notices.empty() ? "" : u.state()->notices.back().c_str());
  // by itself: at once, as a picture is there; ended by another channel
  u.tab(Tab::Dvr);
  u.click(Txt::dvr_auto_record);
  u.until("a clip by itself", is(Kind::Recording));
  wait(3);
  u.shot("auto_record");
  u.tab(Tab::Channel);
  u.click("R7");
  u.until("its clip", [&] { return clips().size() == before + 2; });
  u.click(g_channel.name());
  u.picture();
  u.until("another", is(Kind::Recording));
  wait(2);
  u.tab(Tab::Dvr);
  u.click(Txt::dvr_recordings, 0.95f);
  u.until("the folder", [] { return g_opened > 0; });
  u.click(Txt::dvr_auto_record);
  if (u.state()->record.kind == Kind::Recording) u.click("record");
  u.until("the last clip", [&] { return clips().size() == before + 3; });
  u.until("three clips told of", [&](const AppState &s) { return s.clips.known && s.clips.count == int(before) + 3; });
  u.shot("after");
}

// The developer options: a capture's zip, the logs, the USB check.
void tools(User &u) {
  if (!u.picture()) return;
  u.tab(Tab::Signal);
  u.click("Developer options");
  using Capture = DevState::Capture;
  u.segment(Txt::dev_capture_length, 0, 3);
  u.click(Txt::dev_capture);
  u.until("a capture", [](const AppState &s) { return s.dev.capture == Capture::Capturing; });
  SAME(u.state()->dev.total_s, 2.);
  u.shot("capturing");
  const auto over = [](auto kind, auto saved, auto failed) { return kind == saved || kind == failed; };
  u.until("its zip", [&](const AppState &s) { return over(s.dev.capture, Capture::Saved, Capture::Failed); }, 60);
  std::printf("  \"%s\"\n", u.state()->dev.words.c_str());
  CHECK(u.state()->dev.capture == Capture::Saved);
  SAME(dev(".zip").size(), size_t(1));
  CHECK(dev(".pk48").empty() && dev(".part").empty());
  CHECK(u.state()->locked);  // (the picture went on)
  u.click(Txt::dev_logs);
  u.until("the logs", [](const AppState &s) { return !s.dev.logs.empty(); });
  std::printf("  \"%s\"\n", u.state()->dev.logs.c_str());
  u.click(Txt::usb_check);
  using Kind = UsbCheckState::Kind;
  u.until("the USB check", [](const AppState &s) { return s.usb_check.kind == Kind::Measuring; });
  wait(2);
  u.shot("usb_check");
  u.until("its report", [&](const AppState &s) { return over(s.usb_check.kind, Kind::Saved, Kind::Failed); }, 150);
  std::printf("  \"%s\" %s\n", u.state()->usb_check.words.c_str(), u.state()->usb_check.file.c_str());
  CHECK(u.state()->usb_check.kind == Kind::Saved);
  u.picture();
  u.shot("after");
}

// Pulled out in the middle of a picture and a clip, and plugged in again.
void lost(User &u) {
  if (!u.picture()) return;
  const bool clip = records(u);
  const size_t before = clips().size();
  if (clip) {
    u.key(SDLK_R, kHeld);
    u.until("a clip", [](const AppState &s) { return s.record.kind == RecordState::Kind::Recording; });
    wait(2.5);
  }
  plug(false);
  u.until("no picture", [](const AppState &s) { return !s.locked; }, 30);
  std::printf("  no picture any more after %.1f s: \"%s\" \"%s\"\n", u.took(), u.state()->headline.c_str(),
              u.state()->detail.c_str());
  u.until("no adapter", [](const AppState &s) { return s.headline == raw(Txt::status_no_adapter); }, 30);
  std::printf("  no adapter after %.1f s more\n", u.took());
  if (clip) u.until("the clip", [&] { return clips().size() == before + 1; });
  wait(1.8);
  u.shot("1_no_adapter");
  plug(true);
  if (u.picture(30)) std::printf("  a picture %.1f s after it was plugged in\n", u.took());
  // silent, but still on the bus: it is opened again by itself
  if (wsdr::g_sim) wsdr::g_sim->silent_40 = true;
  u.until("no picture", [](const AppState &s) { return !s.locked; }, 30);
  wait(0.5);
  u.shot("2_silent");
  if (u.picture(60)) std::printf("  a picture again %.1f s after it fell silent\n", u.took());
}

// ---- closed in the middle of things: the window goes, what is under way is brought to an end, and it does end ----
void closed_scanning(User &u) {
  u.until("a scan", [](const AppState &s) { return s.scanning && s.scan_step > 2; });
}
void closed_capturing(User &u) {
  if (!u.picture()) return;
  u.tab(Tab::Signal);
  u.click("Developer options");
  u.segment(Txt::dev_capture_length, 1, 3);
  u.click(Txt::dev_capture);
  u.until("a capture", [](const AppState &s) { return s.dev.capture == DevState::Capture::Capturing; });
  wait(1);
}
void closed_recording(User &u) {
  if (!u.picture() || !records(u)) return;
  u.key(SDLK_R, kHeld);
  u.until("a clip", [](const AppState &s) { return s.record.kind == RecordState::Kind::Recording; });
  wait(4);
}

// ... with the rules' thread stuck: the clip is saved all the same, and the process ends by itself, 10 s later
void closed_hanging(User &u) {
  closed_recording(u);
  g_hangs = true;
}

// ---- what it costs ----
void cost(User &u) {
  if (!u.picture()) return;
  std::printf("  %-26s %8s %7s %7s %7s %9s %9s   %s\n", "", "process", "screen", "main", "frames", "presents",
              "draw ms", "the picture's delay, taken -> handed over; -> expected on the screen");
  const auto measure = [&](const char *what, double seconds = 5) {
    wait(2.2);  // (the last second's figures are of this)
    unsigned long render = 0;
    const double t0 = now_s(), all0 = process_cpu();
    auto a = threads_cpu(render);
    const int frames = u.frames();
    std::string delay;
    double presents = 0, draw = 0, top = 0, bottom = 0, shown_top = 0, shown_bottom = 0;
    int n = 0;
    while (now_s() - t0 < seconds) {
      wait(1);
      const Screen::Status s = u.screen()->status();
      const kp::LatencyStats delay = u.screen()->latency();
      presents += s.presents, draw += s.draw_ms, n++;
      top += delay.handed.top, bottom += delay.handed.bottom;
      shown_top += delay.expected.top, shown_bottom += delay.expected.bottom;
    }
    auto b = threads_cpu(render);
    const double dt = now_s() - t0, all = process_cpu() - all0;
    const auto share = [&](unsigned long id) { return 100 * (b[id] - a[id]) / dt; };
    std::printf("  %-26s %7.0f%% %6.1f%% %6.1f%% %5.1f/s %7.0f/s %9.2f   top %.1f, bottom %.1f ms; %.1f, %.1f\n",
                what, 100 * all / dt, share(render), share(u.main_thread()), (u.frames() - frames) / dt, presents / n,
                draw / n, top / n, bottom / n, shown_top / n, shown_bottom / n);
    std::fflush(stdout);
  };
  u.key(SDLK_M);
  u.set([](Settings &s) { s.info_detail = InfoDetail::None; });
  measure("menu closed, as it came");
  u.on_main([](SDL_Window *w) { SDL_SetWindowAlwaysOnTop(w, true); });  // (what lies behind others costs less, and is
  measure("menu closed");                                               // presented less often)
  u.set([](Settings &s) { s.info_detail = InfoDetail::Full; });
  measure("... with the figures");
  u.key(SDLK_1, kHeld), measure("Channel");
  const int frames = u.frames();
  wait(3);
  std::printf("  the Channel tab, still, for 3 s: %d frames\n", u.frames() - frames);
  u.key(SDLK_4, kHeld), measure("Picture");
  u.key(SDLK_5, kHeld), measure("Signal");
  u.key(SDLK_1, kHeld);
  u.key(SDLK_F11), wait(1), u.key(SDLK_M), measure("full screen, menu closed");
  u.key(SDLK_F11), wait(1), u.key(SDLK_M);
  u.key(SDLK_R, kHeld), measure("Channel, recording"), u.key(SDLK_R, kHeld);
  wait(1);
  // where the rest goes
  unsigned long render = 0;
  auto a = threads_cpu(render);
  wait(4);
  std::vector<std::pair<double, unsigned long>> all;
  for (const auto &[id, s] : threads_cpu(render)) all.push_back({25 * (s - a[id]), id});
  std::sort(all.rbegin(), all.rend());
  std::printf("  the busiest threads:");
  for (size_t i = 0; i < std::min<size_t>(all.size(), 8); i++) {
    const unsigned long id = all[i].second;
    std::printf(" %.0f%%%s", all[i].first, id == render ? " (screen)" : id == u.main_thread() ? " (main)" : "");
  }
  std::printf("\n");
}

constexpr Case kCases[] = {{"first", first_start, true},
                           {"tabs", tabs},
                           {"sweep", sweep},
                           {"switches", switches},
                           {"window", window},
                           {"clip", clip},
                           {"tools", tools},
                           {"lost", lost},
                           {"closed_scanning", closed_scanning, true},
                           {"closed_capturing", closed_capturing},
                           {"closed_recording", closed_recording},
                           {"closed_hanging", closed_hanging},
                           {"cost", cost, false, true}};

// The case in a process of its own, as the app is: this program again. It has to end soon after it was asked to.
bool run_alone(const char *program, const Case &k) {
  std::printf("%s\n", k.name);
  std::fflush(stdout);
  std::error_code ec;
  fs::remove(g_folder / "asked", ec);
  const std::string folder = g_folder.string();
  const char *const args[] = {program, "--case", k.name, folder.c_str(), nullptr};
  SDL_Process *const p = SDL_CreateProcess(args, false);
  if (!p) return std::printf("  not started: %s\n", SDL_GetError()), false;
  int code = -1;
  const double t0 = now_s();
  while (!SDL_WaitProcess(p, false, &code) && now_s() - t0 < 330) wait(0.01);
  const double end = now_s();
  if (end - t0 >= 330) SDL_KillProcess(p, true);
  SDL_DestroyProcess(p);
  double asked = 0;
  std::ifstream(g_folder / "asked") >> asked;
  std::printf("  its process ended %.2f s after it was asked to, with %d\n", end - asked, code);
  return k.use == closed_hanging ? code == 1 && end - asked < 14 : code == 0 && end - asked < 8;
}

}  // namespace

int main(int argc, char **argv) {
  const char *rec = std::getenv("KP_SIM_FILE");
  if (!std::getenv("FPVDROID_WINDOW_TESTS") || !rec) {
    std::printf("FPVDROID_WINDOW_TESTS and KP_SIM_FILE are not both set: no window is opened\n");
    return 77;
  }
  const fs::path meta = fs::path(rec).replace_extension(".json");
  std::ifstream f(meta);
  if (const auto j = Json::parse(std::string(std::istreambuf_iterator<char>(f), {}))) {
    g_hdzero = (*j)["hdzero"].flag();
    const double mhz = (*j)["vtx_hz"].num() / 1e6;
    if (const auto ch = g_hdzero ? hdz_channel_at(mhz, 1) : nearest_channel(mhz, 'R', 1)) g_channel = *ch;
  }
  if (g_channel.mhz <= 0) return std::printf("%s names no channel: vtx_hz\n", meta.string().c_str()), 1;

  if (argc == 4 && std::string(argv[1]) == "--case") {
    g_folder = argv[3];
    // as main.cpp does (Windows' timers are 15 ms without it), but with stderr left where it is
#if defined(_WIN32)
    _putenv_s("FPVDROID_LOG", "-");
#else
    setenv("FPVDROID_LOG", "-", 1);
#endif
    process_starts();
    g_log = std::fopen((g_folder / "app.log").string().c_str(), "ab");
    kp::set_log_sink(log_line);
    log_line(kp::LogLevel::Info, (std::string("test: ======== ") + argv[2]).c_str());
    for (const Case &k : kCases)
      if (std::string(k.name) == argv[2]) run(k);
    return done(argv[2]);
  }

  g_folder = argc > 1 ? fs::absolute(argv[1]) : fs::temp_directory_path() / "fpvdroid_whole_app";
  std::error_code ec;
  for (const char *sub : {"videos", "downloads", "app.log"}) fs::remove_all(g_folder / sub, ec);
  for (const char *sub : {"videos", "downloads"}) fs::create_directories(g_folder / sub);
  int ran = 0, failed = 0;
  for (const Case &k : kCases) {
    bool wanted = argc < 3 && !k.measures;
    for (int i = 2; i < argc; i++) wanted |= std::string(k.name).starts_with(argv[i]);
    if (!wanted) continue;
    const size_t before = clips().size();
    bool well = run_alone(argv[0], k);
    if ((k.use == closed_recording || k.use == closed_hanging) && clips().size() != before + 1)
      well = false, std::printf("  no clip was saved\n");
    // (a capture under way: its zip lacks its end alone, and the radio's account of it says where. The next start ends it)
    const size_t halves = dev(".part").size(), ends_later = k.use == closed_capturing ? 1 : 0;
    if (halves != ends_later || dev(".json").size() != ends_later ||
        !files(g_folder / "videos" / "fpvDROID", ".part").empty())
      well = false, std::printf("  half a file was left behind, or no capture for the next start to end\n");
    if (!well) std::printf("  FAILED\n");
    ran++, failed += !well;
  }
  std::printf("whole_app_tests: %d cases, %d failed\n", ran, failed);
  return failed ? 1 : 0;
}
