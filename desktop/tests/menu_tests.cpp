// The menu, its pages and what lies over the picture (desktop/ui/menu.h): every control worked by mouse and keyboard
// through a UiHost, over Actions that only write down what was called and settings that are kept nowhere. The clock is
// moved by hand. ctest: "menu_tests"; desk_menu_tests <name>: the cases whose name begins so.
#include <algorithm>
#include <cmath>
#include <functional>
#include <set>
#include <string>
#include <vector>

#include "app/dvr_rules.h"
#include "app/channels.h"
#include "app/info_place.h"
#include "app/status_words.h"
#include "app/text.h"
#include "checks.h"
#include "imgui_internal.h"  // which control the keyboard is on
#include "ui/core.h"
#include "ui/dialogs.h"
#include "ui/graph.h"
#include "ui/host.h"
#include "ui/menu.h"
#include "ui/pages.h"

using namespace kp::desk;

namespace {

using Calls = std::vector<std::string>;

struct Written final : Actions {
  Calls calls;
  void put(std::string s) { calls.push_back(std::move(s)); }
  void tune() override { put("tune"); }
  void scan() override { put("scan"); }
  void record() override { put("record"); }
  void view() override { put("view"); }
  void picture() override { put("picture"); }
  void signal() override { put("signal"); }
  void sweep(bool on) override { put(on ? "sweep on" : "sweep off"); }
  void spectrum_span() override { put("span"); }
  void spectrum_shown(bool on) override { put(on ? "spectrum on" : "spectrum off"); }
  void count_clips() override { put("count"); }
  void open_clips_folder() override { put("open clips"); }
  void capture(double s, bool again) override {
    put("capture " + std::to_string(std::lround(s)) + (again ? " again" : ""));
  }
  void stop_capture() override { put("stop capture"); }
  void save_logs() override { put("logs"); }
  void usb_check() override { put("usb check"); }
  void open_dev_folder() override { put("open files"); }
  void status_action() override { put("status action"); }
  void set_up_adapter() override { put("set up"); }
  void give_adapter_back() override { put("give back"); }
  void pick_adapter() override { put("pick adapter"); }
  void open_update() override { put("open update"); }
  void skip_update() override { put("skip update"); }
};

AppState live() {
  AppState s;
  s.tone = Tone::Live, s.headline = "R8 · 5917 MHz", s.detail = "NTSC · 60 fps · 27 dB";
  s.locked = s.radio_ready = true;
  s.video_std = VideoStd::Ntsc;
  s.record = {RecordState::Kind::Ready, VideoStd::Ntsc, 0};
  s.stats = "USB 3 · 40 MS/s · gain 30 dB";
  s.adapters = {{"1:1.4", "RTL8812BU, port 1.4"}};
  s.can_give_back = true;
  s.clips = {true, 3, 12'000'000'000, 552, 41'000'000'000};
  WatchInfo w;
  w.channel = "R8", w.mhz = 5917, w.format = "NTSC", w.offset_mhz = 0.3, w.snr_a = 27, w.snr_b = 24,
  w.lock_percent = 98;
  w.usb_percent = 100, w.rate_msps = 40, w.gain_db = 30, w.load = 46;
  s.info = w;
  return s;
}
Spectrum seen(double lo = 5635, double hi = 5955) {
  Spectrum s;
  s.first_mhz = lo, s.bin_mhz = 1, s.sweeps = 2;
  for (double f = lo; f <= hi; f++) s.db.push_back(f > 5910 && f < 5924 ? 27.f : 0.f);
  s.carriers = {{5917, 12, 27, {}}, {5695, 20, 24, SignalKind::Dji}, {5806, 17, 14, SignalKind::Hdzero}};
  s.signals = {{5735, 5755, SignalKind::Wifi, "Wi-Fi 149", true}};
  return s;
}

// Trouble, or the lack of a picture, as it is said over the picture too
AppState looking() {
  AppState s = live();
  s.tone = Tone::Busy, s.headline = "R4 · 5769 MHz", s.detail = tr(Txt::status_looking), s.locked = false;
  s.record = {};
  return s;
}
AppState slow() {
  AppState s = live();
  s.tone = Tone::Warn, s.detail = tr(Txt::overload_advice);
  return s;
}
AppState in_trouble() {
  LinkStatus l;
  l.state = LinkState::Failed, l.message = tr(Txt::link_usb2_too_slow, {8});
  return link_words(l);
}
// ... and every way in which the set-up of an adapter is asked for, is under way or has come to nothing
std::vector<AppState> set_ups() {
  std::vector<AppState> all;
  for (const SetupNeeded what : {SetupNeeded::Driver, SetupNeeded::Access}) {
    LinkStatus l;
    l.state = LinkState::Setup, l.setup = what;
    for (const std::string &why :
         {std::string(), tr(Txt::status_held_detail), tr(Txt::setup_failed, {tr(Txt::setup_refused)}),
          tr(Txt::setup_failed, {tr(Txt::setup_files_missing)}), tr(Txt::setup_failed, {tr(Txt::setup_cannot_ask)}),
          tr(Txt::setup_failed, {tr(Txt::setup_too_long)}),
          // (the longest that a helper says: linux/fpvdroid-setup-adapter)
          tr(Txt::setup_failed, {"this computer is on a network through another Wi-Fi stick with the same chip (wlx00c0caa1b2c3), "
                                 "which would lose its driver too. Disconnect it from the Wi-Fi first"})}) {
      l.message = why;
      all.push_back(link_words(l));
    }
    l.setting_up = true;
    all.push_back(link_words(l));
  }
  return all;
}

#ifdef __APPLE__
constexpr int kHeld = kSuper;  // (ImGui takes Cmd there for what is Ctrl elsewhere)
#else
constexpr int kHeld = kCtrl;
#endif

struct Stand {
  UiHost host;
  Written on;
  SettingsStore store{""};
  Menu menu{store, on};
  std::vector<Core::Control> controls;
  AppState state = live();
  WindowInfo window;
  int w, h;
  float scale;
  double t = 100;
  std::vector<RectI> changed;

  explicit Stand(Tab tab = Tab::Channel, int width = 1280, int height = 1000, float s = 1)
      : w(static_cast<int>(width * s)), h(static_cast<int>(height * s)), scale(s) {
    store.update([&](Settings &x) { x.tab = static_cast<int>(tab), x.channel_mhz = 5917; });
  }
  Settings s() const { return store.get(); }
  void set(const std::function<void(Settings &)> &f) { store.update(f); }
  void frame(double dt = 1 / 60.) {
    t += dt;
    controls.clear();
    set_core(nullptr);  // (as if another host had been used: this one says so itself)
    changed = host.frame(w, h, scale, t, [&] {
                    core().controls = &controls;
                    menu.build(state, window, w, h);
                  }).changed;
  }
  void settle(double seconds = 0.6) {
    for (const double end = t + seconds; t < end;) frame();
  }
  Calls took() {
    Calls c;
    std::swap(c, on.calls);
    return c;
  }

  const Core::Control *find(const std::string &id, int nth = 0) const {
    for (const Core::Control &c : controls)
      if (c.id == id && nth-- == 0) return &c;
    return nullptr;
  }
  const Core::Control *find(Txt id) const { return find(raw(id)); }
  // Rolls the page until the control is in it, from a place that has no control of its own.
  const Core::Control *show(const std::string &id, int nth = 0) {
    for (int i = 0; i < 60; i++) {
      const Core::Control *c = find(id, nth), *rail = find(raw(Txt::tab_channel)), *last = find(raw(Txt::tab_dvr));
      const Core::Control *edge = find("edge");  // (drawn after the page)
      if (!c || !rail || host.dialog_open() || c <= last || (edge && c >= edge)) return c;
      const float top = rail->y + 4 * scale, bottom = static_cast<float>(h) - 14 * scale;
      if (c->y >= top && c->y + c->h <= bottom) return c;
      host.mouse_moved(90 * scale, static_cast<float>(h) * 0.7f);
      host.wheel(0, c->y < top ? 1.f : -1.f);
      settle(0.4);
    }
    return nullptr;
  }
  bool press_at(float x, float y) {
    const bool ours = host.mouse_button(0, true, x, y);
    frame();
    host.mouse_button(0, false, x, y);
    settle();
    return ours;
  }
  // `across`: where on it, 0..1
  bool click(const std::string &id, float across = 0.5f, int nth = 0) {
    settle(0.5);
    const Core::Control *c = show(id, nth);
    if (!c) {
      std::fprintf(stderr, "  no \"%s\"\n", id.c_str());
      return false;
    }
    const bool ours = press_at(c->x + c->w * across, c->y + c->h / 2);
    settle(0.5);  // (so that the next click makes no double one of it)
    return ours;
  }
  bool click(Txt id, float across = 0.5f) { return click(raw(id), across); }
  // The segment `i` of `n`
  bool segment(const std::string &id, int i, int n) {
    return click(id, (static_cast<float>(i) + 0.5f) / static_cast<float>(n));
  }
  bool segment(Txt id, int i, int n) { return segment(std::string(raw(id)), i, n); }

  void key(Key k, int mods = 0) {
    host.key(k, true, mods);
    frame();
    host.key(k, false, mods);
    if (mods) host.key(Key::Other, false, 0);  // (Ctrl goes up after it)
    settle(0.1);
  }
  const Core::Control *focused() const {
    for (const Core::Control &c : controls)
      if (c.item == core().im->NavId) return &c;
    return nullptr;
  }
  bool focus(const std::string &id) {
    for (int i = 0; i < 80; i++) {
      key(Key::Tab);
      if (const Core::Control *c = focused(); c && c->id == id) return true;
    }
    std::fprintf(stderr, "  the keyboard does not come to \"%s\"\n", id.c_str());
    return false;
  }
  bool type(const std::string &id, Key k) { return focus(id) && (key(k), true); }
};

std::string str(Txt t) { return tr(t); }

bool apart(const Core::Control &a, const Core::Control &b) {
  return a.x + a.w <= b.x + 0.5f || b.x + b.w <= a.x + 0.5f || a.y + a.h <= b.y + 0.5f || b.y + b.h <= a.y + 0.5f;
}

// ---- the cases ----
void nothing_is_called_by_being_shown() {
  AppState none;
  AppState scanning = live();
  scanning.scanning = true, scanning.locked = false;
  scanning.found = {{5917, "R8", 27, "NTSC", false}};
  AppState setup;
  setup.setup = SetupNeeded::Driver;
  AppState update = live();
  update.update = "1.3.0";
  AppState swept = live();
  swept.spectrum = seen();
  for (const AppState &st : {live(), none, scanning, setup, update, swept})
    for (int tab = 0; tab < kTabs; tab++)
      for (const bool open : {true, false}) {
        Stand d(static_cast<Tab>(tab));
        d.state = st;
        d.window.refresh_hz = 60, d.window.path = WindowInfo::Path::Composited;
        d.set([&](Settings &s) { s.menu_open = open, s.gain_auto = false; });
        const Settings before = d.s();
        d.settle(1);
        Calls want;
        if (open && tab == static_cast<int>(Tab::Spectrum)) want = {"spectrum on"};
        if (open && tab == static_cast<int>(Tab::Dvr)) want = {"count"};
        SAME(d.took(), want);
        CHECK(d.s() == before);
        // and at rest: no more frames are asked for, and one that is made all the same changes nothing
        CHECK(d.host.wanted_at() == Core::kNever);
        for (int i = 0; i < 20; i++) {
          d.frame(0.25);
          CHECK(d.changed.empty());
        }
        CHECK(d.took().empty());
      }
}

void the_rail() {
  Stand d;
  d.settle();
  const Txt tabs[] = {Txt::tab_channel, Txt::tab_spectrum, Txt::tab_view,
                      Txt::tab_picture, Txt::tab_signal,   Txt::tab_dvr};
  // in that order, down the menu's left side
  for (int i = 1; i < kTabs; i++) CHECK(d.find(tabs[i])->y > d.find(tabs[i - 1])->y);
  d.click(Txt::tab_spectrum);
  SAME(d.took(), Calls{"spectrum on"});
  SAME(d.s().tab, 1);
  d.click(Txt::tab_spectrum);  // (it is there already)
  SAME(d.took(), Calls{});
  d.click(Txt::tab_dvr);
  SAME(d.took(), (Calls{"spectrum off", "count"}));
  d.click(Txt::tab_view);
  SAME(d.took(), Calls{});
  // by the keyboard, and from the window's shortcuts
  CHECK(d.type(str(Txt::tab_picture), Key::Enter));
  SAME(d.s().tab, 3);
  d.menu.show_tab(Tab::Spectrum);
  SAME(d.took(), Calls{"spectrum on"});
  d.settle();
  d.menu.show_menu(false);
  SAME(d.took(), Calls{"spectrum off"});
  d.settle();
  CHECK(!d.menu.menu_open() && !d.find(Txt::tab_channel));
  d.menu.show_menu(true);
  SAME(d.took(), Calls{"spectrum on"});
  d.menu.show_menu(false), d.menu.show_tab(Tab::Dvr);
  CHECK(d.menu.menu_open());
  SAME(d.took(), (Calls{"spectrum off", "count"}));
}

void the_head() {
  Stand d;
  std::vector<bool> asked;
  d.menu.on_fullscreen = [&](bool on) { asked.push_back(on); };
  d.settle();
  d.click("full screen");
  d.window.fullscreen = true;
  d.click("full screen");
  CHECK((asked == std::vector<bool>{true, false}));
  CHECK(core().tip.empty());  // (the pointer still rests on it, but it has been pressed)
  const Core::Control f = *d.find("full screen");
  d.host.mouse_moved(f.x - 40, f.y + 5), d.settle(0.1), d.host.mouse_moved(f.x + 5, f.y + 5), d.settle();
  CHECK(core().tip.find(raw(pages::kFullScreenKeys)) != std::string::npos);
  CHECK(!d.find("status action"));
  d.state.action = "Try again";
  d.click("status action");
  SAME(d.took(), Calls{"status action"});
  d.click("hide menu");
  CHECK(!d.menu.menu_open());
  SAME(d.took(), Calls{});
  // nothing to draw with: that is what is said, and there is nothing to be done about it here
  d.menu.show_menu(true);
  d.window.trouble = "no device";
  d.settle();
  CHECK(!d.find("status action"));
}

void the_channel_tab() {
  Stand d;
  d.settle();
  d.segment("band", 2, 6);
  SAME(d.s().band, 'A');
  SAME(d.took(), Calls{});  // (another band is no other channel yet)
  d.click("A3");
  SAME(d.s().channel_mhz, 5825);
  SAME(d.took(), Calls{"tune"});
  d.segment("system", 1, 2);
  CHECK(d.s().hdzero);
  SAME(d.took(), Calls{"tune"});
  CHECK(d.find("E1") && d.find("F4") && !d.find("A3"));
  d.segment("HDZero band", 1, 2);
  SAME(d.s().band, 'L');
  d.click("L2");
  SAME(d.took(), Calls{"tune"});
  SAME(d.s().channel_mhz, channel_named("L2")->mhz);
  d.click("scan");
  SAME(d.took(), Calls{"scan"});
  d.state.scanning = true;
  d.click("scan");
  d.state.scanning = false, d.state.radio_ready = false;
  d.click("scan");
  SAME(d.took(), Calls{});
  // nothing picked yet: another system tunes nothing
  d.set([](Settings &s) { s.channel_mhz = 0; });
  d.segment("system", 0, 2);
  CHECK(!d.s().hdzero);
  SAME(d.took(), Calls{});
  // what was found: the strongest first, on its channel, or by its own frequency; HDZero as such
  d.set([](Settings &s) { s.band = 'R'; });
  d.state.found = {{5658, "R1", 9, "NTSC", false},
                   {5881, "", 30, "720p60", true},
                   {5615, "", 20, "PAL", false},
                   {NAN, "", 40, "", false}};
  d.settle();
  CHECK(d.find("HDZ R7##0") && d.find("5615##1") && d.find("R1##2"));
  d.click("HDZ R7##0");
  CHECK(d.s().hdzero);
  SAME(d.s().channel_mhz, 5880);
  d.click("5615##1");
  CHECK(!d.s().hdzero);
  SAME(d.s().channel_mhz, 5615);
  SAME(d.took(), (Calls{"tune", "tune"}));
  // by the keyboard
  CHECK(d.type("R3", Key::Space));
  SAME(d.s().channel_mhz, 5732);
  CHECK(d.type("band", Key::Right));
  SAME(d.s().band, 'F');
  SAME(d.took(), Calls{"tune"});
}

// What a sweep finds is kept for the channels' marks once the Spectrum tab is left, and Scan under them stays where it is
// whatever is said there.
void the_channels_marks() {
  for (const float width : {380.f, 440.f, 640.f}) {
    Stand d;
    d.set([&](Settings &s) { s.menu_width = width, s.channel_mhz = 5658; });
    d.settle();
    const float scan = d.find("scan")->y;
    d.click(Txt::tab_spectrum);
    d.state.sweeping = true, d.state.spectrum = seen(), d.state.spectrum->at_mhz = 5700;
    d.settle();
    d.state.sweeping = false, d.state.spectrum.reset();
    d.click(Txt::tab_channel);
    SAME(d.find("scan")->y, scan);
    for (const char *name : {"R3", "R8", "R1"}) {  // Wi-Fi there, the adapter's clock, nothing
      d.click(name);
      SAME(d.find("scan")->y, scan);
    }
  }
}

// The chips of what was found hold still as the scan ends: that is when they are clicked
void what_was_found_stays_where_it_is() {
  const std::vector<Found> all = {{5917, "R8", 27, "NTSC", false},
                                  {5880, "R7", 22, "720p60", true},
                                  {5769, "R4", 18, "PAL", false},
                                  {5658, "R1", 9, "NTSC", false},
                                  {5752, "", 8, "NTSC", false}};
  for (const float width : {380.f, 440.f, 520.f, 640.f})
    for (size_t n = 1; n <= all.size(); n++) {
      Stand d;
      d.set([&](Settings &s) { s.menu_width = width; });
      d.state = looking();
      d.state.found = {all.begin(), all.begin() + static_cast<long>(n)};
      d.state.scanning = true, d.state.scan_step = 12, d.state.scan_steps = 48;
      d.settle();
      const auto chips = [&] {
        std::vector<std::pair<float, float>> at;
        for (const Core::Control &c : d.controls)
          if (c.id.find("##") != std::string::npos && c.id != "##scroll") at.push_back({c.x, c.y});
        return at;
      };
      const auto was = chips();
      SAME(was.size(), n);
      d.state.scanning = false;
      d.settle();
      CHECK(chips() == was);
    }
}

void the_spectrum_tab() {
  Stand d(Tab::Spectrum);
  d.settle();
  SAME(d.took(), Calls{"spectrum on"});
  d.click("sweep");
  SAME(d.took(), Calls{"sweep on"});
  d.state.sweeping = true, d.state.locked = false;
  d.state.spectrum = seen();
  d.click("sweep");
  SAME(d.took(), Calls{"sweep off"});
  d.state.sweeping = false, d.state.scanning = true;
  d.click("sweep");
  SAME(d.took(), Calls{});
  d.state.scanning = false;

  // the graph: a carrier near the pointer, else the nearest channel; a name under it is that channel
  const auto graph_at = [&](double mhz, float down) {
    d.settle(0.5);
    const Core::Control *g = d.find("graph");
    d.press_at(g->x + static_cast<float>((mhz - 5635) / 320) * g->w, g->y + down * g->h);
  };
  graph_at(5922, 0.5f);
  SAME(d.s().channel_mhz, 5917);
  graph_at(5770, 0.5f);
  SAME(d.s().channel_mhz, 5769);
  SAME(d.took(), (Calls{"tune", "tune"}));
  graph_at(5700, 0.5f);  // DJI's: nothing to be watched
  SAME(d.took(), Calls{});
  SAME(d.s().channel_mhz, 5769);
  graph_at(5808, 0.5f);  // HDZero's: watched as such
  CHECK(d.s().hdzero);
  SAME(d.s().channel_mhz, 5806);
  SAME(d.took(), Calls{"tune"});
  d.click("air0");  // DJI R2
  SAME(d.took(), Calls{});
  d.click("air2");  // R8
  CHECK(!d.s().hdzero);
  SAME(d.s().channel_mhz, 5917);
  d.click("wifi3");
  SAME(d.took(), Calls{"tune"});

  // what was seen stays when the radio watches again, but not over another span
  d.state.spectrum.reset(), d.state.locked = true;
  d.settle();
  CHECK(d.find("air2") && d.find("wifi3"));
  // ... and is said to be from then with a picture or without one: that is no news of the band
  d.state.locked = false;
  d.frame();
  CHECK(d.changed.empty());
  d.state.locked = true;
  // ... but not when the radio has gone
  d.state.radio_ready = false;
  d.settle();
  CHECK(!d.find("air0") && !d.find("wifi3"));
  d.state.radio_ready = true;
  d.settle();
  CHECK(!d.find("air0"));
  d.state.spectrum = seen(), d.settle(), d.state.spectrum.reset(), d.settle();
  d.segment("band", 1, 6);
  SAME(d.s().band, 'F');
  SAME(d.took(), Calls{});  // (the same span)
  CHECK(d.find("air2"));
  d.segment("band", 5, 6);
  SAME(d.took(), Calls{"span"});
  CHECK(!d.find("air0") && !d.find("wifi3"));
  d.segment("system", 1, 3);
  SAME(d.s().spectrum_system, ChannelSystem::Dji);
  SAME(d.took(), Calls{"span"});
  d.segment("DJI", 2, 3);
  SAME(d.s().dji_model, 2);
  graph_at(5768, 0.5f);
  SAME(d.took(), Calls{});  // (a DJI channel)
  d.segment("system", 2, 3);
  SAME(d.took(), Calls{"span"});  // (the Lowband again)
  d.segment("HDZero band", 0, 2);
  SAME(d.s().band, 'R');
  graph_at(5732, 0.5f);
  CHECK(d.s().hdzero);
  SAME(d.s().channel_mhz, 5732);
  SAME(d.took(), (Calls{"span", "tune"}));
  // the pointer over it changes nothing but the image
  const Settings before = d.s();
  const Core::Control g = *d.find("graph");
  for (float x = 0; x < g.w; x += 9) d.host.mouse_moved(g.x + x, g.y + g.h / 3), d.frame();
  CHECK(d.s() == before);
  d.settle(1);
  SAME(d.took(), Calls{});
  CHECK(d.host.wanted_at() == Core::kNever);
}

void labels_in_rows() {
  using pages::label_rows;
  SAME(label_rows({{10, 5}, {30, 5}, {50, 5}}, 5, 3), (std::vector<int>{0, 0, 0}));
  SAME(label_rows({{10, 8}, {20, 8}, {25, 8}, {60, 8}}, 5, 3), (std::vector<int>{0, 1, 2, 0}));
  SAME(label_rows({{10, 8}, {12, 8}, {14, 8}}, 5, 2),
       (std::vector<int>{0, 1, 0}));  // (no room: the one that ends first)
}

void the_view_tab() {
  Stand d(Tab::View);
  d.settle();
  d.segment(Txt::aspect_ratio, 1, 2);
  CHECK(d.s().wide);
  d.segment(Txt::scaling, 2, 3);
  SAME(d.s().fit, 2);
  SAME(d.took(), (Calls{"view", "view"}));
  // the picture follows the slider as it is dragged
  const Core::Control c = *d.show(raw(Txt::size));
  d.host.mouse_button(0, true, c.x + c.w * 0.7f, c.y + c.h / 2);
  d.frame();
  for (float x = 0.7f; x > 0.2f; x -= 0.05f) d.host.mouse_moved(c.x + c.w * x, c.y + c.h / 2), d.frame();
  const Calls during = d.took();
  CHECK(during.size() > 5 &&
        std::all_of(during.begin(), during.end(), [](const std::string &x) { return x == "view"; }));
  d.host.mouse_button(0, false, c.x + c.w * 0.2f, c.y + c.h / 2);
  d.settle();
  CHECK(d.s().scale < 0.6f);
  d.took();
  CHECK(d.type(str(Txt::size), Key::Right));
  CHECK(!d.took().empty());
  d.segment(Txt::info_detail, 1, 3);
  SAME(d.s().info_detail, InfoDetail::Minimal);
  SAME(d.took(), Calls{});
  d.menu.next_info();
  SAME(d.s().info_detail, InfoDetail::Full);
  d.menu.next_info();
  SAME(d.s().info_detail, InfoDetail::None);
}

void the_picture_tab() {
  Stand d(Tab::Picture);
  d.settle();
  const auto turns = [&](Txt id, bool Settings::*what) {
    for (int i = 0; i < 2; i++) {
      const bool was = d.s().*what;
      Settings want = d.s();
      want.*what = !was;
      if (i == 0) CHECK(d.click(id));
      else CHECK(d.type(raw(id), Key::Space));
      CHECK(d.s() == want);  // (that one, and no other)
      SAME(d.took(), Calls{"picture"});
    }
  };
  turns(Txt::vsync, &Settings::vsync);
  CHECK(!d.find(Txt::comb_filter));
  d.click(Txt::system_analog);
  SAME(d.took(), Calls{});
  turns(Txt::comb_filter, &Settings::comb);
  turns(Txt::smooth_lines, &Settings::smooth_lines);
  for (const int frames : {1, 0, 2}) {
    Settings want = d.s();
    want.hold_frames = frames;
    CHECK(d.segment(Txt::hold_torn, frames, 3));
    CHECK(d.s() == want);
    SAME(d.took(), Calls{"picture"});
  }
  turns(Txt::auto_levels, &Settings::auto_levels);
  turns(Txt::noise_filter, &Settings::noise_filter);
  turns(Txt::weak_signal, &Settings::weak_signal);
  d.click(Txt::system_analog);
  CHECK(!d.find(Txt::comb_filter));
  d.click(Txt::system_hdzero);
  turns(Txt::hdzero_osd, &Settings::osd);
  turns(Txt::hdzero_hide, &Settings::hdz_hide);
}

void the_signal_tab() {
  Stand d(Tab::Signal);
  d.settle();
  d.segment(Txt::sample_rate, 1, 3);
  SAME(d.s().sample_rate, RateChoice::R40);
  d.segment(Txt::diversity, 0, 2);
  SAME(d.s().diversity, DiversityChoice::Best);
  d.click(Txt::offset_tune);
  CHECK(!d.s().offset_tune);
  d.click(Txt::blind_spot_repair);
  CHECK(!d.s().blind_spot_repair);
  SAME(d.took(), Calls(4, "signal"));
  d.segment(Txt::sample_rate, 2, 3);  // at 20 there is no tuning beside the channel
  d.took();
  d.click(Txt::offset_tune);
  CHECK(!d.s().offset_tune);
  SAME(d.took(), Calls{});

  CHECK(!d.find(Txt::manual_gain));
  d.segment(Txt::gain, 1, 2);
  CHECK(!d.s().gain_auto);
  SAME(d.took(), Calls{"signal"});
  // a new gain interrupts the picture: told once the slider is let go
  const auto drag = [&](float from, float to) {
    const Core::Control c = *d.show(raw(Txt::manual_gain));
    d.host.mouse_button(0, true, c.x + c.w * from, c.y + c.h / 2);
    d.frame();
    for (int i = 1; i <= 8; i++)
      d.host.mouse_moved(c.x + c.w * (from + (to - from) * static_cast<float>(i) / 8), c.y + c.h / 2), d.frame();
  };
  drag(0.66f, 0.3f);
  SAME(d.took(), Calls{});
  const float db = d.s().gain_db;
  CHECK(db < 20 && db == std::round(db));
  d.host.mouse_button(0, false, 0, 0);
  d.settle();
  SAME(d.took(), Calls{"signal"});
  // away and back again is no new one
  const Core::Control g = *d.show(raw(Txt::manual_gain));
  const float here = 9 / g.w + db / 45 * (1 - 18 / g.w);
  d.settle(1);
  d.host.mouse_button(0, true, g.x + g.w * here, g.y + g.h / 2), d.frame();
  d.host.mouse_moved(g.x + g.w * 0.9f, g.y + g.h / 2), d.frame();
  d.host.mouse_moved(g.x + g.w * here, g.y + g.h / 2), d.frame();
  d.host.mouse_button(0, false, g.x + g.w * here, g.y + g.h / 2);
  d.settle();
  SAME(d.s().gain_db, db);
  SAME(d.took(), Calls{});
  CHECK(d.type(str(Txt::manual_gain), Key::Right));
  SAME(d.s().gain_db, db + 1);
  SAME(d.took(), Calls{});  // (the keys come in steps: once they have come to rest)
  d.settle(1);
  SAME(d.took(), Calls{"signal"});
  // ... or the page is left first
  drag(0.3f, 0.8f);
  d.menu.show_tab(Tab::View);
  SAME(d.took(), Calls{"signal"});
}

// Auto goes from 40 MS/s to 20 by itself: its row then says so, there is no tuning beside the channel, and nothing moves.
void auto_gone_to_20() {
  for (int menu = 380; menu <= 640; menu += 20)
    for (const float scale : {1.f, 1.5f}) {
      Stand d(Tab::Signal, 1280, 1600, scale);
      d.set([&](Settings &s) { s.menu_width = static_cast<float>(menu); });
      d.settle();
      const auto fall = [&](bool fell_back) {
        d.state.info->fell_back = fell_back;
        d.state.info->rate_msps = fell_back ? 20 : 40;
        d.frame();
      };
      const auto places = [&] {
        std::vector<float> y;
        for (const Core::Control &c : d.controls) y.push_back(c.y);
        return y;
      };
      // the words of the rate's row are others than in the frame before
      const auto other_words = [&] {
        const Core::Control *rate = d.find(Txt::sample_rate);
        return std::any_of(d.changed.begin(), d.changed.end(),
                           [&](const RectI &r) { return static_cast<float>(r.y0) < rate->y + rate->h; });
      };
      const std::vector<float> were = places();
      CHECK(d.find(Txt::offset_tune)->enabled);
      for (const bool hdzero : {false, true}) {  // and as it says that the link loses data (UsbLoss)
        d.state.info->usb_loses = true, d.state.info->hdzero = hdzero;
        d.frame();
        CHECK(other_words() && places() == were);
      }
      d.state.info->usb_loses = d.state.info->hdzero = false;
      d.frame();
      fall(true);
      CHECK(other_words());
      CHECK(!d.find(Txt::offset_tune)->enabled && d.find(Txt::blind_spot_repair)->enabled);
      CHECK(places() == were);
      const Settings before = d.s();
      d.click(Txt::offset_tune);
      CHECK(d.s() == before);
      SAME(d.took(), Calls{});
      // chosen by hand, a rate is what it was chosen for, whatever the radio said last
      d.segment(Txt::sample_rate, 1, 3);
      CHECK(d.find(Txt::offset_tune)->enabled);
      SAME(d.took(), Calls{"signal"});
      fall(false);
      CHECK(!other_words());
      d.segment(Txt::sample_rate, 0, 3);
      d.frame();
      fall(true);
      CHECK(other_words());
      fall(false);  // ... another channel, at 40 again
      CHECK(other_words() && d.find(Txt::offset_tune)->enabled && places() == were);
      d.settle();
      d.state.info.reset();  // no watch: nothing to say of one
      d.frame();
      CHECK(!other_words());
    }
}

// The wheel rolls the page, whatever comes under the pointer and however long it rests there: a new gain interrupts the
// picture. Only a slider that has just been pressed takes it, until the pointer leaves it.
void the_wheel_on_the_signal_tab() {
  for (const int menu : {380, 440, 520})
    for (int place = 0; place < 20; place++) {
      Stand d(Tab::Signal, 1280, 800);
      d.set([&](Settings &s) { s.menu_width = static_cast<float>(menu), s.gain_auto = false; });
      d.settle();
      if (place % 2) {  // (it has been used before)
        d.click(Txt::manual_gain, 0.4f);
        d.host.mouse_moved(700, 400), d.settle();
        d.host.mouse_moved(200, 400), d.host.wheel(0, 20), d.settle();
      }
      const Settings before = d.s();
      d.took();
      d.host.mouse_moved(static_cast<float>(menu) * 0.8f, 100 + static_cast<float>(place) * 34);
      for (int i = 0; i < 14; i++) d.host.wheel(0, i < 9 ? -1.f : 1.f), d.settle(0.6);
      CHECK(d.s() == before);
      SAME(d.took(), Calls{});
    }
  Stand d(Tab::Signal);
  d.set([](Settings &s) { s.gain_auto = false; });
  d.settle();
  d.click(Txt::manual_gain, 0.4f);
  d.settle(1);
  const float db = d.s().gain_db;
  d.took();
  d.host.wheel(0, 1), d.host.wheel(0, 1), d.settle(1);
  SAME(d.s().gain_db, db + 2);
  SAME(d.took(), Calls{"signal"});
}

// The path is learnt some seconds after the window has changed, and lines of the figures go with the picture: a button
// under them stays under the pointer.
void nothing_moves_under_the_pointer() {
  using Path = WindowInfo::Path;
  for (const int menu : {380, 400, 440, 520, 640}) {
    Stand d(Tab::Signal, 1280, 1600);
    d.set([&](Settings &s) { s.menu_width = static_cast<float>(menu); });
    d.settle();
    const Core::Control *was = d.find("Developer options");
    CHECK(was);
    if (!was) return;
    const float y = was->y;
    for (const Path path : {Path::Direct, Path::Composited, Path::Unknown})
      for (const bool full : {false, true}) {
        d.window.path = path, d.window.fullscreen = full;
        d.settle();
        SAME(d.find("Developer options")->y, y);
      }
    d.state.stats += "\nAntenna A 27 dB · B 24 dB · together 29 dB";
    d.settle();
    const float with = d.find("Developer options")->y;
    CHECK(with > y);
    d.state.stats = "USB 3";
    d.settle();
    SAME(d.find("Developer options")->y, with);
    d.click(Txt::tab_view), d.click(Txt::tab_signal);  // (and is given back in time)
    CHECK(d.find("Developer options")->y < with);
    // The line on the last stop of the USB data comes by itself, at any time
    const std::vector<Core::Control> were = d.controls;
    for (const char *stop : {"USB data stopped for 0.3 s at 14:02:11", "USB data stopped for 0.04 s at 08:08:08", ""}) {
      d.state.usb_stop = stop;
      d.frame();
      CHECK(!d.changed.empty());
      d.settle();
      SAME(d.controls.size(), were.size());
      for (size_t i = 0; i < were.size() && i < d.controls.size(); i++) SAME(d.controls[i].y, were[i].y);
    }
  }
}

// The status changes by itself: the tabs under it stay, and with them the pages
void the_tabs_stay_whatever_the_status_says() {
  std::vector<AppState> all = {AppState{}, live(), looking(), slow(), in_trouble()};
  for (const Txt t : {Txt::usb2_advice, Txt::hdzero_needs_usb3, Txt::overload_advice_weak_signal, Txt::status_waiting,
                      Txt::status_other_adapter_detail})
    for (const char *action : {"", "Try again"}) {
      all.push_back(in_trouble());
      all.back().detail = tr(t), all.back().action = action;
    }
  all.push_back(live());
  all.back().detail.clear();  // (the app's name stands there)
  for (const AppState &st : set_ups()) all.push_back(st);
  for (const float width : {380.f, 440.f, 520.f, 640.f}) {
    Stand d;
    d.set([&](Settings &s) { s.menu_width = width; });
    d.settle(0.1);
    const float first = d.find(Txt::tab_channel)->y, last = d.find(Txt::tab_dvr)->y, page = d.find("system")->y;
    for (const AppState &st : all) {
      d.state = st;
      d.settle(0.1);
      SAME(d.find(Txt::tab_channel)->y, first);
      SAME(d.find(Txt::tab_dvr)->y, last);
      if (st.setup == SetupNeeded::None) SAME(d.find("system")->y, page);
      const Core::Control *act = d.find("status action");
      CHECK(!act || act->y + act->h <= first);
    }
    d.window.trouble = "no device";
    d.settle(0.1);
    SAME(d.find(Txt::tab_channel)->y, first);
  }
}

// The sentences on other programs are whole over the tabs at the usual width and above it, with the longest name there is,
// and so is the one on an adapter that keeps dropping off.
// (In a narrower menu their end may be under the pointer, and on the Signal tab.)
void what_is_said_of_other_programs_fits() {
  const std::string longest = "A program with a name of forty characters";
  const std::string now = tr(Txt::status_waiting_action);
  const std::vector<std::pair<std::string, std::string>> all = {
      {tr(Txt::link_in_use), now}, {tr(Txt::link_in_use_by, {"Google Chrome"}), now}, {tr(Txt::overload_by, {longest, 100}), ""},
      {tr(Txt::link_keeps_dropping), now}, {"HDZero 960x720p60 · 60 fps · 27 dB\n" + tr(Txt::status_usb_loses), ""}};
  for (const float width : {380.f, 440.f, 520.f, 640.f})
    for (const auto &[words, action] : all) {
      Stand d;
      d.set([&](Settings &s) { s.menu_width = width; });
      d.state = in_trouble();
      d.state.detail = words, d.state.action = action;
      d.settle(0.1);
      const bool cut = d.find("detail");
      if (width >= 440 || action.empty()) CHECK(!cut);
      if (width < 440 && words == all[0].first) CHECK(cut);  // (so this does look at it)
    }
}

void the_adapters() {
  Stand d(Tab::Signal);
  d.settle();
  CHECK(!d.find(Txt::adapter));
  d.state.adapters.push_back({"2:3", "RTL8812BU, port 3"});
  d.settle();
  d.click(Txt::adapter);
  CHECK(d.host.dialog_open());
  SAME(d.took(), Calls{});
  d.click("row", 0.5f, 2);
  SAME(d.s().adapter, std::string("2:3"));
  SAME(d.took(), Calls{"pick adapter"});
  d.click(Txt::adapter), d.click("row", 0.5f, 2);  // the same again
  SAME(d.took(), Calls{});
  d.state.adapters.resize(1);  // unplugged: it is still the one chosen, and can be given up
  d.settle();
  CHECK(d.find(Txt::adapter));
  // ... by its port, also once it is known at both its places
  const float says = d.find(Txt::adapter)->w;
  d.set([](Settings &s) { s.adapter = "1:3|2:3"; });
  d.settle();
  SAME(d.find(Txt::adapter)->w, says);
  d.click(Txt::adapter), d.click("row", 0.5f, 0);
  SAME(d.s().adapter, std::string());
  SAME(d.took(), Calls{"pick adapter"});
}

#ifndef __APPLE__
void the_adapter_is_given_back() {
  Stand d;
  d.settle();
  d.click(Txt::give_back);
  d.click("cancel");
  SAME(d.took(), Calls{});
  d.click(Txt::give_back);
  d.click("yes");
  SAME(d.took(), Calls{"give back"});
  // with none plugged in, and with one that is a Wi-Fi adapter for now
  d.state.adapters.clear(), d.state.radio_ready = false;
  d.settle();
  CHECK(d.find(Txt::give_back));
  d.state.setup = SetupNeeded::Driver;
  d.settle();
  CHECK(d.find(Txt::give_back));
  d.state.can_give_back = false;
  d.settle();
  CHECK(!d.find(Txt::give_back));
}

// It is the last thing on the Channel tab, at the foot of the window, and stays there while a scan finds more and more;
// where the window is too low for that it comes after what was found, and can be rolled to.
void giving_back_is_at_the_foot_of_the_channel_tab() {
  const std::vector<Found> all = {{5917, "R8", 27, "NTSC", false}, {5880, "R7", 22, "720p60", true},
                                  {5769, "R4", 18, "PAL", false},  {5658, "R1", 9, "NTSC", false},
                                  {5752, "", 8, "NTSC", false}};
  const auto under_the_rest = [](const Stand &d) {
    const Core::Control *const row = d.find(Txt::give_back), *const tab = d.find(Txt::tab_dvr);
    if (!row) return false;
    for (const Core::Control &c : d.controls)
      if (&c > tab && &c != row && c.id != "##scroll" && c.id != "edge" && c.x < d.s().menu_width * d.scale &&
          c.y + c.h > row->y)
        return false;
    return true;
  };
  for (const float scale : {1.f, 1.25f, 1.5f})
    for (const float width : {380.f, 440.f, 520.f, 640.f})
      for (const bool hdzero : {false, true}) {
        Stand d(Tab::Channel, 1280, 800, scale);
        d.set([&](Settings &s) { s.menu_width = width, s.hdzero = hdzero; });
        d.settle();
        const Core::Control *row = d.find(Txt::give_back);
        CHECK(row);
        if (!row) continue;
        const float y = row->y;
        // (what is under its button is the row's own padding and the page's, and the panel's edge)
        CHECK(y + row->h > static_cast<float>(d.h) - 60 * scale && y + row->h < static_cast<float>(d.h));
        CHECK(!d.find("##scroll"));
        for (size_t n = 1; n <= all.size(); n++) {
          d.state.found = {all.begin(), all.begin() + static_cast<long>(n)};
          d.settle();
          SAME(d.find(Txt::give_back)->y, y);
          CHECK(under_the_rest(d) && !d.find("##scroll"));
        }
        // another band has more or fewer rows of channels
        d.segment(hdzero ? "HDZero band" : "band", 1, hdzero ? 2 : 6);
        SAME(d.find(Txt::give_back)->y, y);
        CHECK(under_the_rest(d));
      }
  for (const int height : {400, 480, 560}) {
    Stand d(Tab::Channel, 900, height);
    d.state.found = all;
    d.settle();
    CHECK(under_the_rest(d));
    d.click(Txt::give_back);
    CHECK(d.host.dialog_open());
    d.click("yes");
    SAME(d.took(), Calls{"give back"});
  }
  Stand signal(Tab::Signal);
  signal.settle();
  CHECK(!signal.find(Txt::give_back));
}
#endif

void the_developer_options() {
  Stand d(Tab::Signal);
  d.settle();
  const std::string button = "Developer options";
  CHECK(!d.find(Txt::usb_check));
  CHECK(d.click(button));
  SAME(d.took(), Calls{});
  d.click(Txt::usb_check);
  SAME(d.took(), Calls{"usb check"});
  d.click(Txt::dev_capture);
  SAME(d.took(), Calls{"capture 5"});
  d.segment(Txt::dev_capture_length, 2, 3);
  d.click(Txt::dev_capture_again);
  SAME(d.took(), Calls{});
  CHECK(d.type(str(Txt::dev_capture), Key::Enter));
  SAME(d.took(), Calls{"capture 10 again"});
  d.click(Txt::dev_logs);
  d.click(Txt::dev_files);
  SAME(d.took(), (Calls{"logs", "open files"}));

  using Capture = DevState::Capture;
  const auto press = [&](Capture c, bool goes_on = false) {
    d.state.dev.capture = c, d.state.dev.goes_on = goes_on, d.state.dev.nth = goes_on ? 2 : 0;
    d.settle();
    d.click(Txt::dev_capture);
    return d.took();
  };
  SAME(press(Capture::Waiting), Calls{"stop capture"});
  SAME(press(Capture::Capturing), Calls{});
  SAME(press(Capture::WritingOut), Calls{});
  SAME(press(Capture::Saving), Calls{});
  SAME(press(Capture::Capturing, true), Calls{"stop capture"});
  SAME(press(Capture::Saved, true), Calls{"stop capture"});
  d.click(Txt::usb_check);  // not beside a capture
  SAME(d.took(), Calls{});
  SAME(press(Capture::Saved), Calls{"capture 10 again"});
  SAME(press(Capture::Failed), Calls{"capture 10 again"});
  using Kind = UsbCheckState::Kind;
  for (const Kind k : {Kind::Measuring, Kind::Waiting}) {
    d.state.usb_check.kind = k;
    d.click(Txt::usb_check);
    SAME(d.took(), Calls{"usb check"});  // (Stop)
    d.click(Txt::dev_capture);
    SAME(d.took(), Calls{});
  }
  d.state.usb_check.kind = Kind::Saving;
  d.click(Txt::usb_check);
  SAME(d.took(), Calls{});
  d.state.usb_check.kind = Kind::Saved, d.state.dev.saving_logs = true;
  d.click(Txt::usb_check), d.click(Txt::dev_logs);
  SAME(d.took(), Calls{"usb check"});
  d.click(button);
  CHECK(!d.find(Txt::usb_check));
}

// A row says more or less as it works, and its button something else: the buttons stay where they were pressed, at the
// page's foot too, where every line more or less moves all that is over it
void the_developer_rows_stay_where_they_are() {
  using Capture = DevState::Capture;
  using Kind = UsbCheckState::Kind;
  for (const float width : {380.f, 440.f, 520.f, 640.f}) {
    Stand d(Tab::Signal, 1280, 800);
    d.set([&](Settings &s) { s.menu_width = width; });
    d.state.dev.folder = "Downloads\\fpvDROID";
    d.settle();
    d.click("Developer options");
    d.host.mouse_moved(200, 400), d.host.wheel(0, -40), d.settle();
    const auto places = [&] {
      std::vector<float> y;
      for (const Txt t : {Txt::usb_check, Txt::dev_capture, Txt::dev_logs, Txt::dev_files}) y.push_back(d.find(t)->y);
      return y;
    };
    const std::vector<float> was = places();
    CHECK(was[1] > 100 && was[3] < 800);
    const auto stays = [&](const char *what) {
      d.settle(0.3);
      const bool same = places() == was;
      CHECK(same);
      if (!same) std::fprintf(stderr, "  %s at %g dp\n", what, static_cast<double>(width));
    };
    for (const int nth : {0, 3})
      for (const Capture c : {Capture::Idle, Capture::Waiting, Capture::Capturing, Capture::WritingOut, Capture::Saving,
                              Capture::Saved, Capture::Failed}) {
        d.state.dev.capture = c, d.state.dev.nth = nth, d.state.dev.goes_on = nth > 0 && c != Capture::Failed;
        d.state.dev.total_s = 10, d.state.dev.written = 0.5;
        d.state.dev.words = c == Capture::Failed
                                ? tr(Txt::dev_capture_no_room, {"3.4 GB", "1.1 GB"})
                                : tr(Txt::dev_capture_saved, {"rec-20261225-134602.zip", "590 MB"}) +
                                      (nth ? ". " + tr(Txt::dev_capture_next, {2}) : "");
        stays("a capture");
      }
    d.state.dev.capture = Capture::Idle, d.state.dev.nth = 0, d.state.dev.goes_on = false;
    for (const Kind k : {Kind::Measuring, Kind::Waiting, Kind::Saving, Kind::Saved}) {
      d.state.usb_check = {k, 40, 23, tr(Txt::usb_check_no_drops, {40, 60}) + " " + tr(Txt::usb_check_use_40),
                           "fpvdroid-usb-check-20261225-134602.txt"};
      stays("the USB check");
    }
    d.state.dev.saving_logs = true;
    stays("the logs");
    d.state.dev.saving_logs = false;
    d.state.dev.logs = tr(Txt::dev_logs_saved, {"fpvdroid-log-20261225-134602.txt", d.state.dev.folder});
    stays("the logs saved");
  }
}

void the_dvr_tab() {
  Stand d(Tab::Dvr);
  d.settle();
  SAME(d.took(), Calls{"count"});
  d.click(Txt::dvr_auto_record), d.click(Txt::dvr_record_osd);
  CHECK(d.s().auto_record && !d.s().dvr_osd);
  d.click(Txt::dvr_quality), d.click("row", 0.5f, 2);
  SAME(d.s().dvr_quality, DvrQuality::Best);
  SAME(d.took(), Calls{});
  // its own figure: a wrong one is said, and the box stays open
  const auto type = [&](const char *words) {
    d.key(Key::A, kHeld);
    d.host.text(words);
    d.settle(0.2);
    d.key(Key::Enter);
    d.settle(0.4);
  };
  d.click(Txt::dvr_quality), d.click("row", 0.5f, 3);
  CHECK(d.host.dialog_open());
  const int bitrate = d.s().dvr_bitrate_bps;
  for (const char *wrong : {"0", "0.3", "2000"}) {  // (no figure at all, and two that no clip is made at)
    type(wrong);
    CHECK(d.host.dialog_open());
    SAME(d.s().dvr_quality, DvrQuality::Best);
    SAME(d.s().dvr_bitrate_bps, bitrate);
  }
  type("7.5");
  CHECK(!d.host.dialog_open());
  SAME(d.s().dvr_quality, DvrQuality::Custom);
  SAME(d.s().dvr_bitrate_bps, 7'500'000);
  d.click(Txt::dvr_quality), d.click("row", 0.5f, 3), d.click("other");
  SAME(d.s().dvr_quality, DvrQuality::Balanced);
  SAME(d.took(), Calls{});

  // the space for the clips: 12 GB are there
  d.click(Txt::dvr_keep), d.click("row", 0.5f, 3);  // 20 GB: they fit
  SAME(d.s().dvr_keep_gb, 20);
  SAME(d.took(), Calls{"count"});
  d.click(Txt::dvr_keep), d.click("row", 0.5f, 2);  // 5 GB: the oldest would go
  CHECK(d.host.dialog_open());
  d.click("cancel");
  SAME(d.s().dvr_keep_gb, 20);
  SAME(d.took(), Calls{});
  d.click(Txt::dvr_keep), d.click("row", 0.5f, 4);
  type("9");
  CHECK(d.host.dialog_open());  // (asked for its own figure too)
  SAME(d.s().dvr_keep_gb, 20);
  d.click("yes");
  SAME(d.s().dvr_keep_gb, 9);
  SAME(d.took(), Calls{"count"});

  d.click(Txt::dvr_recordings);
  SAME(d.took(), Calls{"open clips"});
  // another folder: only where the window can ask for one
  CHECK(!d.find(Txt::dvr_folder));
  int asked = 0;
  d.menu.on_pick_clips_folder = [&] { asked++; };
  d.settle();
  d.click(Txt::dvr_folder);
  SAME(asked, 1);
  CHECK(!d.find("default folder"));
  d.set([](Settings &s) { s.dvr_folder = "/clips"; });
  d.settle();
  d.click("default folder");
  SAME(d.s().dvr_folder, std::string());
  SAME(d.took(), Calls{"count"});
  // a dialog goes with the menu
  d.click(Txt::dvr_quality);
  d.menu.show_menu(false);
  d.settle();
  CHECK(!d.host.dialog_open());
}

// The space set for the clips of one folder clears no other: not before its clips are counted, and not without a question
void another_folder_for_the_clips() {
  Stand d(Tab::Dvr);
  d.menu.on_pick_clips_folder = [] {};
  d.set([](Settings &s) { s.dvr_keep_gb = 5; });
  d.state.clips = {true, 3, 4'000'000'000, 552, {}, ""};
  d.settle();
  d.took();
  d.menu.save_clips_in("/flights");
  SAME(d.s().dvr_folder, std::string("/flights"));
  SAME(d.s().dvr_keep_gb, 5);  // (kept, whenever the app ends)
  SAME(keep_in_force(d.s()), 0);
  SAME(d.took(), Calls{"count"});
  d.settle();
  SAME(keep_in_force(d.s()), 0);
  CHECK(!d.host.dialog_open());
  // what the last folder held says nothing of this one: a limit chosen meanwhile is asked about
  d.click(Txt::dvr_keep), d.click("row", 0.5f, 3);
  CHECK(d.host.dialog_open());
  d.click("cancel");
  SAME(d.s().dvr_keep_gb, 5);
  SAME(keep_in_force(d.s()), 0);
  // counted: the old limit would delete some. The question comes by itself: a press that was meant for what was there
  // does not answer it
  d.state.clips = {true, 60, 60'000'000'000, 9000, {}, "/flights"};
  d.frame(), d.frame();
  CHECK(d.host.dialog_open());
  if (const Core::Control *yes = d.find("yes")) d.press_at(yes->x + yes->w / 2, yes->y + yes->h / 2);
  else CHECK(!"the question is there");
  CHECK(d.host.dialog_open());
  SAME(keep_in_force(d.s()), 0);
  SAME(d.took(), Calls{});
  // with the menu the question goes unanswered, and is asked again
  d.menu.show_menu(false);
  d.settle();
  CHECK(!d.host.dialog_open());
  SAME(d.s().dvr_keep_gb, 5);
  d.menu.show_menu(true);
  d.settle(2);
  CHECK(d.host.dialog_open());
  d.took();
  d.click("cancel");
  d.settle(2);
  CHECK(!d.host.dialog_open());  // (no: all of them are kept, and it is not asked again)
  SAME(d.s().dvr_keep_gb, 0);
  SAME(d.took(), Calls{});
  // back in the folder it was set for it holds with no question; where the clips fit, DvrControl sees to it
  d.set([](Settings &s) { s.dvr_keep_gb = 100, s.dvr_keep_folder = ""; });
  d.settle();
  CHECK(!d.host.dialog_open());
  d.click("default folder");
  SAME(d.s().dvr_folder, std::string());
  SAME(keep_in_force(d.s()), 100);
  SAME(d.took(), Calls{"count"});
  // yes: and then the oldest go
  d.menu.save_clips_in("/flights");
  d.state.clips = {true, 600, 600'000'000'000, 90000, {}, "/flights"};
  d.settle();
  CHECK(d.host.dialog_open());
  d.took();
  d.click("yes");
  SAME(d.s().dvr_keep_folder, std::string("/flights"));
  SAME(keep_in_force(d.s()), 100);
  SAME(d.took(), Calls{"count"});
}

void the_cards() {
  Stand d;
  d.state = {};
  d.state.setup = SetupNeeded::Driver, d.state.headline = "Driver needed", d.state.action = "Install driver";
  d.state.update = "1.3.0";
  d.settle();
  CHECK(!d.find("update"));         // one thing at a time
  CHECK(!d.find("status action"));  // (the card has it)
  const float under = d.find("system")->y;
  d.click("set up");
  SAME(d.took(), Calls{"set up"});
  d.state.detail = "The adapter was not set up: it was not allowed";
  d.settle();
  CHECK(d.find("system")->y > under);  // that is said too, and the page makes room for it
  d.state.setting_up = true;
  d.click("set up");
  SAME(d.took(), Calls{});
  d.state = live();
  d.state.update = "1.3.0";
  d.click("close update");
  CHECK(!d.find("update") && d.took().empty() && d.s().update_skipped.empty());
  d.state.update = "1.4.0";
  d.settle(1);
  d.click("update");
  CHECK(!d.find("update"));
  SAME(d.took(), Calls{"open update"});
  d.state.update = "1.5.0";
  d.settle(1);
  d.click("skip update");
  CHECK(!d.find("update"));
  SAME(d.took(), Calls{"skip update"});
  SAME(d.s().update_skipped, std::string("1.5.0"));
}

// It comes some seconds after the start, by itself: nothing moves for it, and a press under way is no answer to it
void the_card_of_a_newer_release_is_in_nobodys_way() {
  for (const float width : {380.f, 440.f, 520.f, 640.f})
    for (int tab = 0; tab < kTabs; tab++) {
      Stand d(static_cast<Tab>(tab), 1280, 900);
      d.set([&](Settings &s) { s.menu_width = width; });
      d.settle();
      d.took();
      const std::vector<Core::Control> was = d.controls;
      d.state.update = "1.3.0";
      d.frame();
      const Core::Control *update = d.find("update"), *skip = d.find("skip update");
      CHECK(update && skip);
      if (!update || !skip) return;
      for (const Core::Control &c : was) {
        if (c.id == "##scroll") continue;
        const auto now = std::find_if(d.controls.begin(), d.controls.end(), [&](const auto &x) { return x.id == c.id; });
        const bool same = now != d.controls.end() && now->x == c.x && now->y == c.y && now->w == c.w;
        CHECK(same);
        if (!same) std::fprintf(stderr, "  \"%s\", tab %d at %g dp\n", c.id.c_str(), tab, static_cast<double>(width));
      }
      for (const Core::Control *b : {update, skip}) {
        const float x = b->x + b->w / 2, y = b->y + b->h / 2;
        CHECK(b->x + b->w <= width && b->y + b->h <= 900);
        d.host.mouse_button(0, true, x, y), d.frame(0.1), d.host.mouse_button(0, false, x, y), d.frame(0.1);
      }
      SAME(d.took(), Calls{});
      CHECK(d.s().update_skipped.empty() && d.find("update"));
      if (!d.find("update")) return;
      // what is said in passing is said over it: a click that is to send it away meets none of its buttons
      d.host.mouse_moved(static_cast<float>(width) + 200, 400), d.settle(2);
      const float card = d.find("close update")->y;
      d.state.notices = {"Saved fpvDROID 2026-12-25 14.03.12.mp4"};
      for (d.state.notice_seq = 1; d.state.notice_seq <= 2; d.state.notice_seq++) {
        d.frame(), d.frame();
        CHECK(!d.changed.empty());
        if (d.state.notice_seq == 2)  // (the first may bring letters there were none of yet: then all is drawn anew)
          for (const RectI &r : d.changed) CHECK(static_cast<float>(r.y1) <= card);
        d.settle(8);
      }
      // the page ends over the card: its last control comes into sight, and is the one that a click there is for
      d.host.mouse_moved(static_cast<float>(width) * 0.7f, 200), d.host.wheel(0, -40), d.settle();
      const Core::Control *close = d.find("close update"), *last = nullptr;
      for (const Core::Control &c : d.controls)
        if (&c > close && c.id != "##scroll" && c.id != "edge" && c.id != "record") last = &c;
      CHECK(last && last->y + last->h <= d.find("update")->y - 60);
      d.click("skip update");
      SAME(d.took(), Calls{"skip update"});
    }
}

// The lowest window there is: the tabs are all in it, and so is the button of the set-up's card
void the_set_up_in_a_low_window() {
  for (const int w : {640, 700, 900, 1280})
    for (const AppState &st : set_ups()) {
      Stand d(Tab::Channel, w, 400);
      d.state = st;
      d.settle(0.1);
      for (const Txt t : {Txt::tab_channel, Txt::tab_dvr}) {
        const Core::Control *c = d.find(t);
        CHECK(c && c->y >= 0 && c->y + c->h <= 400);
      }
      const Core::Control *b = d.find("set up");
      CHECK(b && b->y + b->h <= 400);
      if (b && b->y + b->h > 400) std::fprintf(stderr, "  at %d: %g, %s\n", w, b->y + b->h, st.detail.c_str());
    }
}

// Narrower than any window SDL lets there be, but a tiling window manager's
void a_sliver_of_a_window() {
  for (int tab = 0; tab < kTabs; tab++)
    for (int w = 1; w <= 200; w += w < 20 ? 1 : 7)
      for (int what = 0; what < 3; what++) {
        Stand d(static_cast<Tab>(tab), w, 500);
        d.state.spectrum = seen();
        if (what == 1) d.state.update = "1.3.0";
        if (what == 2) d.state = set_ups()[4], d.state.spectrum = seen();
        d.frame(), d.frame();
        CHECK(d.find(Txt::tab_channel));
      }
}

// The menu comes and goes under a mouse that rests, which says nothing: the pointer is told of all the same
void under_a_resting_pointer() {
  Stand d(Tab::Signal, 1280, 800);
  d.settle();
  d.click("hide menu");
  CHECK(!d.menu.menu_open() && !d.host.pointer_inside());
  d.menu.show_menu(true);
  d.settle();
  d.host.mouse_moved(200, 400), d.settle();
  CHECK(d.host.pointer_inside());
  d.menu.show_menu(false);
  d.settle();
  CHECK(!d.host.pointer_inside() && d.host.wanted_at() == Core::kNever);
  // ... and back: the wheel is the menu's at once
  d.menu.show_menu(true);
  d.settle();
  CHECK(d.host.pointer_inside());
  const float y = d.find(Txt::diversity)->y;
  CHECK(d.host.wheel(0, -1));
  d.settle();
  CHECK(d.find(Txt::diversity)->y < y);
  // the Record button goes with the picture
  d.menu.show_menu(false);
  d.settle();
  const Core::Control r = *d.find("record");
  d.host.mouse_moved(r.x + r.w / 2, r.y + r.h / 2), d.settle();
  CHECK(d.host.pointer_inside());
  d.state.record = {};
  d.settle();
  CHECK(!d.host.pointer_inside());
  // it has left the window: nothing that opens where it last was brings it back
  d.host.mouse_moved(200, 400);
  d.host.mouse_left();
  d.menu.show_menu(true);
  d.settle();
  CHECK(!d.host.pointer_inside() && !d.host.wheel(0, -1));
}

void over_the_picture() {
  Stand d;
  std::vector<bool> asked;
  d.menu.on_fullscreen = [&](bool on) { asked.push_back(on); };
  d.settle();
  d.click("record");
  SAME(d.took(), Calls{"record"});
  d.menu.show_menu(false);
  d.settle();
  const Core::Control rec = *d.find("record");
  d.host.mouse_moved(640, 500), d.settle(0.1);
  d.host.mouse_moved(rec.x + rec.w / 2, rec.y + rec.h / 2), d.settle(1);
  CHECK(!core().tip.empty());
  d.click("record");
  SAME(d.took(), Calls{"record"});
  d.settle(5);
  CHECK(core().tip.empty());  // (the pointer is left there for the flight)
  // MENU and full screen come with the pointer, and go 3 s after it has rested
  CHECK(!d.find("menu") && !d.menu.buttons_up());
  CHECK(d.host.wanted_at() == Core::kNever);
  d.menu.pointer_over_picture();
  CHECK(d.menu.buttons_up() && d.host.wanted_at() <= d.t + 0.01);
  d.settle(2);
  CHECK(d.find("menu") != nullptr);
  d.menu.pointer_over_picture();
  d.settle(2);
  CHECK(d.find("menu") != nullptr);
  d.settle(2);
  CHECK(!d.find("menu") && !d.menu.buttons_up());
  CHECK(d.host.wanted_at() == Core::kNever);
  // ... but not from under the pointer
  d.menu.pointer_over_picture(), d.settle(0.1);
  const Core::Control m = *d.find("full screen");
  CHECK(d.host.mouse_moved(m.x + m.w / 2, m.y + m.h / 2));
  d.settle(5);
  CHECK(d.menu.buttons_up());
  d.click("full screen");
  SAME(asked.size(), 1u);
  d.click("menu");
  CHECK(d.menu.menu_open());
  d.menu.show_menu(false);
  d.settle();

  // elsewhere the mouse is the picture's, on the figures too
  CHECK(!d.host.mouse_moved(640, 500));
  CHECK(!d.host.mouse_moved(30, 980));
  // trouble is said, and can be answered; a picture that is well says nothing
  CHECK(!d.find("action"));
  d.state.tone = Tone::Error, d.state.action = "Try again";
  d.settle();
  d.click("action");
  SAME(d.took(), Calls{"status action"});
  CHECK(!d.menu.menu_open());
  // the set-up is not begun before its card has said what it does
  d.state.setup = SetupNeeded::Driver;
  d.settle();
  d.click("action");
  SAME(d.took(), Calls{});
  CHECK(d.menu.menu_open());
  // no picture, nothing to record
  d.state = {};
  d.settle();
  CHECK(!d.find("record"));
  // a clip's time goes on by itself, once a second
  d.state = live();
  d.menu.show_menu(false);
  d.settle(1);
  d.state.record = {RecordState::Kind::Recording, VideoStd::Ntsc, d.t - 5.25};
  d.settle(0.3);
  CHECK(d.host.wanted_at() > d.t && d.host.wanted_at() <= d.t + 1);
  d.state.record.kind = RecordState::Kind::Saving;
  d.click("record");
  SAME(d.took(), Calls{});
}

// What lies over the picture keeps to the black beside it, wherever that has room for a button; and the two buttons that
// come with the pointer have one place, whatever is said there
void kept_to_the_bars() {
  constexpr float kLeast = 34;
  for (const bool open : {false, true})
    for (int w = 640; w <= 2600; w += 115)
      for (int h = 400; h <= 1450; h += 103)
        for (const bool wide : {false, true}) {
          Stand d(Tab::View, w, h);
          d.set([&](Settings &s) { s.menu_open = open, s.wide = wide; });
          d.menu.pointer_over_picture();
          d.frame(), d.frame();
          const Rect stage = d.menu.stage(d.w, d.h, 1), p = layout(stage, d.s().aspect(), Fit::Fit, 1);
          const float side = p.x - stage.x, above = p.y - stage.y;
          const auto within = [&](const Core::Control &c) {
            CHECK(c.x >= stage.x && c.x + c.w <= stage.x + stage.w);
            CHECK(c.y >= 0 && c.y + c.h <= static_cast<float>(d.h));
          };
          const auto clear = [&](const char *id) {
            const Core::Control *c = d.find(id);
            if (!c) return false;
            within(*c);
            return c->x >= p.x + p.w || c->x + c->w <= p.x || c->y >= p.y + p.h || c->y + c->h <= p.y;
          };
          if (d.find("record") && (side >= kLeast || above >= kLeast)) {
            const bool ok = clear("record") && (open || (clear("menu") && clear("full screen")));
            CHECK(ok);
            if (!ok) std::fprintf(stderr, "  at %d x %d, wide %d, open %d\n", w, h, wide, open);
          }
          if (open) continue;
          const Core::Control menu = *d.find("menu"), full = *d.find("full screen");
          CHECK(apart(menu, full));
          for (const AppState &st : {looking(), slow(), in_trouble()}) {
            d.state = st;
            d.frame(), d.frame();
            const Core::Control *m = d.find("menu"), *f = d.find("full screen"), *act = d.find("action");
            const bool same = m && f && m->x == menu.x && m->y == menu.y && f->x == full.x && f->y == full.y;
            CHECK(same);
            if (!same) std::fprintf(stderr, "  at %d x %d, wide %d: %s\n", w, h, wide, st.detail.c_str());
            if (act) within(*act);
            CHECK(!act || (apart(*act, menu) && apart(*act, full)));
          }
        }
}

void how_wide() {
  Stand d;
  SAME(d.menu.stage(1280, 800, 1).x, 440.f);
  SAME(d.menu.stage(2560, 1600, 2).x, 880.f);
  d.set([](Settings &s) { s.menu_width = 5000; });
  SAME(d.menu.stage(1280, 800, 1).x, 640.f);
  d.set([](Settings &s) { s.menu_width = 100; });
  SAME(d.menu.stage(1280, 800, 1).x, 380.f);
  d.set([](Settings &s) { s.menu_width = 600; });
  SAME(d.menu.stage(800, 800, 1).x, 480.f);  // the picture keeps 320 dp
  SAME(d.menu.stage(700, 800, 1).x, 380.f);
  SAME(d.menu.stage(699, 800, 1).w, 699.f);  // with less, the menu covers the window
  SAME(d.menu.stage(1398, 800, 2).x, 0.f);
  d.set([](Settings &s) { s.menu_open = false; });
  SAME(d.menu.stage(1280, 800, 1).x, 0.f);

  d.set([](Settings &s) { s.menu_open = true, s.menu_width = 440; });
  d.settle();
  d.host.mouse_moved(441, 400);
  d.settle(0.1);
  CHECK(d.host.cursor() == UiHost::Cursor::ResizeAcross);
  d.host.mouse_button(0, true, 441, 400), d.frame();
  for (int x = 441; x <= 541; x += 10) d.host.mouse_moved(static_cast<float>(x), 400), d.frame();
  d.host.mouse_button(0, false, 541, 400);
  d.settle();
  SAME(d.s().menu_width, 540.f);
  SAME(d.took(), Calls{});
  // a double click: as it was at first
  for (int i = 0; i < 2; i++) {
    d.host.mouse_button(0, true, 541, 400), d.frame();
    d.host.mouse_button(0, false, 541, 400), d.frame();
  }
  d.settle();
  SAME(d.s().menu_width, Settings().menu_width);

  Stand narrow(Tab::Channel, 620, 700);
  narrow.settle();
  CHECK(narrow.host.over(600, 650));
  CHECK(!narrow.find("edge") && !narrow.find("record"));
  narrow.click("hide menu");
  CHECK(!narrow.host.over(300, 350));
}

// No control lies on another or reaches out of the page, whatever the menu's width and the display's scale; and the
// keyboard comes to each of them.
void laid_out_well() {
  for (const float scale : {1.f, 1.25f, 1.5f, 2.f})
    for (const float width : {380.f, 440.f, 520.f, 640.f})
      for (int tab = 0; tab < kTabs; tab++) {
        Stand d(static_cast<Tab>(tab), 1280, 900, scale);
        d.set([&](Settings &s) { s.menu_width = width, s.gain_auto = false; });
        d.state.adapters.push_back({"2:3", "RTL8812BU, port 3"});
        d.state.spectrum = seen();
        d.state.action = "Try again";
        d.state.found = {{5917, "R8", 27, "NTSC", false}, {5880, "", 20, "720p60", true}, {5615, "", 11, "PAL", false}};
        d.menu.on_pick_clips_folder = [] {};
        d.settle(0.2);
        if (tab == static_cast<int>(Tab::Picture)) d.click(Txt::system_analog), d.click(Txt::system_hdzero);
        if (tab == static_cast<int>(Tab::Signal)) d.click("Developer options");
        d.host.mouse_left();
        d.state.update = "1.3.0";
        d.settle(1);
        std::vector<Core::Control> all;
        for (const Core::Control &c : d.controls)
          if (c.id != "##scroll" && c.id != "edge" && c.id != "record") all.push_back(c);
        const float right = d.menu.stage(d.w, d.h, scale).x;
        size_t card = 0;  // the last control of what is on no page: the head, the tabs, the card
        for (size_t i = 0; i < all.size(); i++)
          if (all[i].id == "close update") card = i;
        CHECK(card > kTabs);
        for (size_t i = 0; i < all.size(); i++) {
          const Core::Control &a = all[i];
          CHECK(a.x >= 0 && a.x + a.w <= right - 8 * scale + 0.5f && a.w > 0 && a.h > 0);
          for (size_t j = i + 1; j < all.size(); j++) {
            const Core::Control &b = all[j];
            // (what is scrolled out of the page lies under the head or the card: only the page's own are held against each
            // other)
            const auto on_page = [&](size_t k) { return k > card; };
            if (on_page(i) != on_page(j)) continue;
            const bool clear = apart(a, b);
            CHECK(clear);
            if (!clear)
              std::fprintf(stderr, "  \"%s\" on \"%s\", tab %d at %g dp, %g\n", a.id.c_str(), b.id.c_str(), tab, width,
                           scale);
          }
        }
        if (scale != 1) continue;
        std::set<ImGuiID> reached;
        for (size_t i = 0; i < all.size() + 4; i++) {
          d.key(Key::Tab);
          if (const Core::Control *c = d.focused()) {
            reached.insert(c->item);
            // brought into sight
            CHECK(c->y >= -1 && c->y + c->h <= static_cast<float>(d.h) + 1);
          }
        }
        for (const Core::Control &c : all)
          if (c.enabled && c.keyboard && !reached.count(c.item)) {
            CHECK(false);
            std::fprintf(stderr, "  the keyboard does not come to \"%s\", tab %d at %g dp\n", c.id.c_str(), tab, width);
          }
        d.took();
      }
}

void in_passing() {
  Stand d;
  d.state.notices = {"one", "two"}, d.state.notice_seq = 7;
  d.frame();
  CHECK(!d.changed.empty());
  d.settle(8);
  CHECK(d.host.wanted_at() == Core::kNever);  // both have gone
  d.frame();
  CHECK(d.changed.empty());  // and do not come again
  d.state.notices = {"two", "three"}, d.state.notice_seq = 8;
  d.frame(), d.frame(0.3);
  CHECK(d.host.wanted_at() < Core::kNever);
  d.settle(8);
  CHECK(d.host.wanted_at() == Core::kNever);
  // the name being typed: up, and gone
  d.menu.show_menu(false);
  d.settle();
  d.window.typed = "R";
  d.frame();
  CHECK(!d.changed.empty());
  d.window.typed.clear();
  d.frame();
  CHECK(!d.changed.empty());
}

void words_in_lines() {
  Stand d;
  d.settle();
  set_core(nullptr);
  d.host.frame(400, 400, 1, d.t + 1, [] {
    const ui::Type t = ui::kDetail;
    const std::string words =
        "Saved fpvdroid-log-20261225-134602.txt in C:\\Users\\Pilot\\Downloads\\fpvDROID and nowhere else";
    for (const float width : {60.f, 90.f, 140.f, 260.f, 2000.f}) {
      const std::string lines = pages::in_lines(words, t, width);
      std::string joined;
      for (size_t from = 0; from <= lines.size();) {
        const size_t to = std::min(lines.find('\n', from), lines.size());
        CHECK(ui::text_width(std::string_view(lines).substr(from, to - from), t) <= width);
        joined += lines.substr(from, to - from);
        from = to + 1;
      }
      const auto bare = [](std::string s) { return std::erase(s, ' '), s; };
      SAME(bare(joined), bare(words));  // nothing is lost
    }
    CHECK(pages::in_lines("C:\\Users\\Pilot\\Videos", t, 80).find("\\\n") != std::string::npos);  // after a slash
    bool cut = false;
    const std::string two = pages::in_lines(words, t, 140, 2, &cut);
    CHECK(cut && std::count(two.begin(), two.end(), '\n') == 1 && two.ends_with("\u2026"));
    pages::in_lines("short", t, 140, 2, &cut);
    CHECK(!cut);
    SAME(pages::in_lines("a\n\nb", t, 140), std::string("a\n\nb"));
    SAME(pages::figures_whole("40 MS/s · gain 30 dB\nPlug it in."),
         std::string("40\u00A0MS/s\u00A0· gain\u00A030\u00A0dB\nPlug it in."));
  });
}

}  // namespace

int main(int argc, char **argv) {
  const std::pair<const char *, void (*)()> cases[] = {
      {"nothing_is_called_by_being_shown", nothing_is_called_by_being_shown},
      {"the_rail", the_rail},
      {"the_head", the_head},
      {"the_channel_tab", the_channel_tab},
      {"the_channels_marks", the_channels_marks},
      {"what_was_found_stays_where_it_is", what_was_found_stays_where_it_is},
      {"the_spectrum_tab", the_spectrum_tab},
      {"labels_in_rows", labels_in_rows},
      {"the_view_tab", the_view_tab},
      {"the_picture_tab", the_picture_tab},
      {"the_signal_tab", the_signal_tab},
      {"auto_gone_to_20", auto_gone_to_20},
      {"the_wheel_on_the_signal_tab", the_wheel_on_the_signal_tab},
      {"nothing_moves_under_the_pointer", nothing_moves_under_the_pointer},
      {"the_tabs_stay_whatever_the_status_says", the_tabs_stay_whatever_the_status_says},
      {"what_is_said_of_other_programs_fits", what_is_said_of_other_programs_fits},
      {"the_adapters", the_adapters},
#ifndef __APPLE__
      {"the_adapter_is_given_back", the_adapter_is_given_back},
      {"giving_back_is_at_the_foot_of_the_channel_tab", giving_back_is_at_the_foot_of_the_channel_tab},
#endif
      {"the_developer_options", the_developer_options},
      {"the_developer_rows_stay_where_they_are", the_developer_rows_stay_where_they_are},
      {"the_dvr_tab", the_dvr_tab},
      {"another_folder_for_the_clips", another_folder_for_the_clips},
      {"the_cards", the_cards},
      {"the_card_of_a_newer_release_is_in_nobodys_way", the_card_of_a_newer_release_is_in_nobodys_way},
      {"the_set_up_in_a_low_window", the_set_up_in_a_low_window},
      {"a_sliver_of_a_window", a_sliver_of_a_window},
      {"under_a_resting_pointer", under_a_resting_pointer},
      {"over_the_picture", over_the_picture},
      {"kept_to_the_bars", kept_to_the_bars},
      {"how_wide", how_wide},
      {"laid_out_well", laid_out_well},
      {"in_passing", in_passing},
      {"words_in_lines", words_in_lines},
  };
  for (const auto &[name, run] : cases) {
    if (argc > 1 && std::string(name).rfind(argv[1], 0) != 0) continue;
    const int failed = g_failed;
    run();
    if (g_failed != failed || argc > 1) std::printf("%s: %s\n", name, g_failed == failed ? "well" : "NOT WELL");
  }
  return done("menu_tests");
}
