// desk_ui_shots <folder> [name...]: the menu as it looks in many states, beside or over a picture, as PNGs: for a look at a
// page while it is worked on, and for the docs. No window, no radio: the states are made up here. With names, only the
// shots whose name begins with one of them.
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <functional>
#include <random>
#include <string>
#include <vector>

#include "app/actions.h"
#include "app/channels.h"
#include "app/status_words.h"
#include "app/text.h"
#include "no_signal.h"
#include "ui/core.h"
#include "ui/host.h"
#include "ui/menu.h"
#include "ui/png.h"

using namespace kp::desk;

namespace {

struct NoActions final : Actions {
  void tune() override {}
  void scan() override {}
  void record() override {}
  void view() override {}
  void picture() override {}
  void signal() override {}
  void sweep(bool) override {}
  void spectrum_span() override {}
  void spectrum_shown(bool) override {}
  void count_clips() override {}
  void open_clips_folder() override {}
  void capture(double, bool) override {}
  void stop_capture() override {}
  void save_logs() override {}
  void usb_check() override {}
  void open_dev_folder() override {}
  void status_action() override {}
  void set_up_adapter() override {}
  void give_adapter_back() override {}
  void pick_adapter() override {}
  void open_update() override {}
  void skip_update() override {}
};

// ---- the picture under it: a field with trees under a sky, or the card of colour bars ----
struct Image {
  int w = 0, h = 0;
  std::vector<uint8_t> px;  // R G B X
};
Image field() {
  Image m{960, 720, std::vector<uint8_t>(960 * 720 * 4, 255)};
  std::mt19937 rng(7);
  std::uniform_real_distribution<float> any(0, 1);
  struct Tree {
    float x, y, r;
  };
  std::vector<Tree> trees;
  for (int i = 0; i < 90; i++) trees.push_back({any(rng) * 960, 380 + any(rng) * 60, 14 + any(rng) * 34});
  for (int y = 0; y < m.h; y++)
    for (int x = 0; x < m.w; x++) {
      const float fy = static_cast<float>(y), fx = static_cast<float>(x), t = fy / 420;
      float c[3] = {120 + 100 * t, 160 + 60 * t, 200 + 25 * t};
      if (fy > 420 + 12 * std::sin(fx / 90)) {
        const float d = (fy - 420) / 300;
        c[0] = 96 - 24 * d, c[1] = 112 - 14 * d, c[2] = 58 - 14 * d;
      }
      for (const Tree &tr : trees) {
        const float dx = fx - tr.x, dy = (fy - tr.y) * 0.8f;
        if (dx * dx + dy * dy < tr.r * tr.r) c[0] = 74 + dx * 0.4f, c[1] = 86 - dy * 0.6f, c[2] = 40;
      }
      for (int k = 0; k < 3; k++)
        m.px[static_cast<size_t>(y * m.w + x) * 4 + static_cast<size_t>(k)] =
            static_cast<uint8_t>(std::clamp(c[k] + (any(rng) - 0.5f) * 10, 0.f, 255.f));
    }
  return m;
}
Image card(const std::string &label) {
  Image m{960, 720, {}};
  kp::no_signal_card(m.px, m.w, m.h, label);
  return m;
}

// ---- the states ----
AppState ready() {
  AppState s;
  s.radio_ready = true;
  s.headline = tr(Txt::status_ready), s.detail = tr(Txt::status_ready_detail);
  s.stats = "USB 3 · processing 4% · 0 dropped · 0 restarts";
  s.adapters = {{"1:1.4", "RTL8812BU, port 1.4"}};
  s.can_give_back = true;
  s.clips = {true, 3, 412'000'000, 552, 412'000'000'000};
  s.encoder = {"H.265, NVIDIA", Codec::H265};
  s.dev.folder = "Downloads\\fpvDROID";
  return s;
}
AppState live(bool hdzero = false) {
  AppState s = ready();
  s.tone = Tone::Live, s.locked = true;
  s.headline = hdzero ? "HDZero R4 · 5769 MHz" : "R8 · 5917 MHz";
  s.detail = hdzero ? "HDZero 720p60 · 60 fps · 24 dB" : "NTSC · 60 fps · 27 dB";
  s.video_std = hdzero ? VideoStd::Hdz720p60 : VideoStd::Ntsc;
  s.record = {RecordState::Kind::Ready, *s.video_std, 0};
  s.stats =
      "USB 3 · 40 MS/s · gain 30 dB · processing 46% · 0 dropped · 0 restarts\nPicture delay 5 ms at the top, 3 at the "
      "bottom · 240 Hz display\nAntenna A 27 dB · B 24 dB · together 29 dB";
  WatchInfo w;
  w.channel = hdzero ? "R4" : "R8", w.mhz = hdzero ? 5769 : 5917, w.offset_mhz = 0.3;
  w.format = hdzero ? "720p60" : "NTSC", w.snr_a = 27, w.snr_b = 24;
  if (hdzero) w.corrupt = 0.02;
  else w.lock_percent = 98;
  w.usb_percent = 100, w.rate_msps = 40, w.gain_db = 30, w.load = 46, w.hdzero = hdzero;
  s.info = w;
  return s;
}
AppState looking() {
  AppState s = ready();
  s.tone = Tone::Busy, s.headline = "R4 · 5769 MHz", s.detail = tr(Txt::status_looking);
  WatchInfo w;
  w.channel = "R4", w.mhz = 5769, w.snr_a = 3, w.snr_b = 2, w.lock_percent = 12, w.usb_percent = 100, w.rate_msps = 40;
  w.gain_db = 45, w.load = 31;
  s.info = w;
  return s;
}
const std::vector<Found> kFound = {{5917, "R8", 27, "NTSC", false}, {5769, "R4", 18, "PAL", false},
                                   {5658, "R1", 9, "NTSC", false}, {5880, "R7", 22, "720p60", true},
                                   {5750, "", 12, "NTSC", false}};
AppState finds() {
  AppState s = live();
  s.found = kFound;
  return s;
}
AppState scanning() {
  AppState s = ready();
  s.tone = Tone::Busy, s.scanning = true, s.scan_step = 12, s.scan_steps = 48;
  s.headline = tr(Txt::status_scanning), s.detail = tr(Txt::status_scanning_detail);
  s.found = {kFound.begin(), kFound.begin() + 3};
  return s;
}
AppState no_adapter() {
  AppState s;
  s.headline = tr(Txt::status_no_adapter), s.detail = tr(Txt::status_no_adapter_detail);
  s.clips = {true, 0, 0, 0, 412'000'000'000};
  return s;
}
AppState setup(SetupNeeded what, bool busy, const std::string &why = "") {
  LinkStatus l;
  l.state = LinkState::Setup, l.setup = what, l.setting_up = busy, l.message = why;
  return link_words(l);
}
AppState trouble() {
  LinkStatus l;
  l.state = LinkState::Failed;
  l.message = tr(Txt::link_usb2_too_slow, {8});
  l.cause = "stream: 0 banks in 5.0 s (libusb: LIBUSB_ERROR_TIMEOUT)";
  return link_words(l);
}

Spectrum spectrum(double lo, double hi, bool sweeping) {
  Spectrum s;
  s.first_mhz = lo, s.bin_mhz = 0.25, s.sweeps = sweeping ? 0 : 4;
  std::mt19937 rng(3);
  std::normal_distribution<float> noise(0, 0.5f);
  const auto bump = [](double mhz, double at, double half, double db, double soft) {
    const double off = std::max(std::fabs(mhz - at) - half, 0.) / soft;
    return db * std::exp(-off * off);
  };
  for (double f = lo; f <= hi; f += s.bin_mhz) {
    double db =
        std::max({bump(f, 5695, 9, 24, 3), bump(f, 5745, 2, 21, 7), bump(f, 5917, 1, 27, 6), bump(f, 5806, 7, 14, 2)});
    s.db.push_back(sweeping && f > 5800 ? NAN : static_cast<float>(db) + noise(rng));
  }
  s.carriers = {{5695, 20, 24, SignalKind::Dji},
                {5745, 16, 21, SignalKind::Wifi},
                {5917, 12, 27, {}},
                {5806, 17, 14, SignalKind::Hdzero}};
  s.signals = {{5735, 5755, SignalKind::Wifi, "Wi-Fi 149", true}, {5815, 5835, SignalKind::Wifi, "Wi-Fi 165", false}};
  if (sweeping) {
    s.at_mhz = 5805;
    s.carriers.resize(2);
    s.signals.resize(1);
  }
  return s;
}
AppState sweeping() {
  AppState s = ready();
  s.tone = Tone::Busy, s.sweeping = true;
  s.headline = tr(Txt::status_sweeping), s.detail = tr(Txt::status_sweeping_detail);
  s.spectrum = spectrum(5635, 5955, true);
  return s;
}

// ---- one shot ----
struct Shot {
  std::string name;
  AppState state;
  std::function<void(Settings &)> settings = [](Settings &) {};
  std::function<void(struct Stand &)> then = [](Stand &) {};
  int w = 1280, h = 800;  // dp
  float scale = 1;
  std::function<void(WindowInfo &)> window = [](WindowInfo &) {};
};

struct Stand {
  UiHost host;
  NoActions on;
  SettingsStore store{""};
  Menu menu{store, on};
  std::vector<Core::Control> controls;
  AppState state;
  WindowInfo window;
  int w, h;
  float scale;
  double t = 1000;
  UiHost::Frame last;

  explicit Stand(const Shot &s)
      : state(s.state),
        w(static_cast<int>(std::lround(s.w * s.scale))),
        h(static_cast<int>(std::lround(s.h * s.scale))),
        scale(s.scale) {
    window.path = WindowInfo::Path::Direct, window.display = "Direct3D 11", window.refresh_hz = 240;
    window.clips_folder = "C:\\Users\\Pilot\\Videos\\fpvDROID",
    window.files_folder = "C:\\Users\\Pilot\\Downloads\\fpvDROID";
    store.update([&](Settings &x) {
      x.channel_mhz = 5917;
      s.settings(x);
    });
    s.window(window);
    if (state.record.kind == RecordState::Kind::Recording) state.record.since = t - 83;
    settle();
  }
  const UiHost::Frame &frame() {
    t += 1 / 60.;
    controls.clear();
    set_core(nullptr);
    return host.frame(w, h, scale, t, [&] {
      core().controls = &controls;
      menu.build(state, window, w, h);
    });
  }
  void settle(double seconds = 0.4) {
    for (const double end = t + seconds; t < end;) frame();
  }
  const Core::Control *find(const std::string &id) const {
    for (const Core::Control &c : controls)
      if (c.id == id) return &c;
    std::printf("  no control \"%s\"\n", id.c_str());
    return nullptr;
  }
  void point(const std::string &id) {
    if (const Core::Control *c = find(id)) host.mouse_moved(c->x + c->w / 2, c->y + c->h / 2);
    settle(1);
  }
  void press(const std::string &id) {
    const Core::Control *c = find(id);
    if (!c) return;
    const float x = c->x + c->w / 2, y = c->y + c->h / 2;
    host.mouse_button(0, true, x, y);
    frame();
    host.mouse_button(0, false, x, y);
    settle(0.7);
  }
  void scroll(float notches) {
    host.mouse_moved(static_cast<float>(w) * 0.2f, static_cast<float>(h) * 0.6f);
    host.wheel(0, -notches);
    settle(0.8);
  }
};

bool save(const Shot &s, const std::string &folder) {
  Stand d(s);
  s.then(d);
  const UiHost::Frame f = d.frame();
  const Settings now = d.store.get();
  // the window's own picture: black, with the video where the settings put it
  static const Image video = field();
  const Image none = card(now.channel_mhz > 0 && d.state.radio_ready ? (now.hdzero ? "HDZERO R4" : "R8") : "");
  const Image &m = d.state.locked ? video : none;
  std::vector<uint8_t> under(static_cast<size_t>(d.w) * d.h * 4, 0);
  const Rect stage = d.menu.stage(d.w, d.h, d.scale);
  const Rect at = layout(stage, now.aspect(), static_cast<Fit>(now.fit), now.scale);
  for (int y = std::max(0, static_cast<int>(at.y)); y < std::min(static_cast<float>(d.h), at.y + at.h); y++)
    for (int x = static_cast<int>(std::max(stage.x, at.x)); x < std::min(static_cast<float>(d.w), at.x + at.w); x++) {
      const int sx = std::clamp(static_cast<int>((x - at.x) / at.w * m.w), 0, m.w - 1),
                sy = std::clamp(static_cast<int>((y - at.y) / at.h * m.h), 0, m.h - 1);
      std::memcpy(&under[static_cast<size_t>(y * d.w + x) * 4], &m.px[static_cast<size_t>(sy * m.w + sx) * 4], 4);
    }
  const std::vector<uint8_t> px =
      over_picture(f.rgba, f.width, f.height, f.stride, under.data(), static_cast<size_t>(d.w) * 4);
  const std::string path = folder + "/" + s.name + ".png";
  std::printf("%s\n", path.c_str());
  return write_png(path, px.data(), d.w, d.h, static_cast<size_t>(d.w) * 4, 3);
}

std::function<void(Settings &)> on_tab(Tab t, std::function<void(Settings &)> more = {}) {
  return [=](Settings &s) {
    s.tab = static_cast<int>(t);
    if (more) more(s);
  };
}
void away(Settings &s) { s.menu_open = false; }

std::vector<Shot> shots() {
  std::vector<Shot> all;
  const auto add = [&](Shot s) { all.push_back(std::move(s)); };
  const auto dev = [](std::function<void(AppState &)> change) {
    AppState s = live();
    change(s);
    return s;
  };
  using Capture = DevState::Capture;
  using Usb = UsbCheckState::Kind;

  // another program has the adapter, and the USB link goes on losing data
  const auto in_use = [](const std::string &by) {
    LinkStatus l;
    l.state = LinkState::Waiting, l.in_use = true;
    l.message = by.empty() ? tr(Txt::link_in_use) : tr(Txt::link_in_use_by, {by});
    l.cause = "permission denied opening the adapter (udev rule missing?)";
    return link_words(l);
  };
  const auto loses = [](bool hdzero) {
    AppState s = live(hdzero);
    s.info->usb_loses = true, s.info->usb_percent = 98, s.detail += "\n" + tr(Txt::status_usb_loses);
    return s;
  };
  for (const auto &[name, state] : std::vector<std::pair<std::string, AppState>>{
           {"in_use", in_use("Google Chrome")}, {"in_use_long", in_use("A program with a name of forty characters")},
           {"in_use_unknown", in_use("")}, {"loses", loses(false)}, {"loses_hdzero", loses(true)}}) {
    for (const float wide : {440.f, 380.f})
      add({name + "_" + std::to_string(static_cast<int>(wide)), state, on_tab(Tab::Signal, [=](Settings &s) {
             s.menu_width = wide;
             if (state.info) s.sample_rate = RateChoice::R40;
             if (state.info && state.info->hdzero) s.hdzero = s.hdz_wide = true, s.channel_mhz = 5769;
           })});
    add({name + "_away", state, away, {[](Stand &) {}}, 1920, 1080});
  }
  // the USB data stopped for a moment, and another program keeps the computer from keeping up
  const auto stopped = [](bool said) {
    AppState s = live();
    if (said) s.usb_stop = tr(Txt::usb_stopped, {"0.3", "14:02:11"});
    return s;
  };
  const auto busy_with = [](const std::string &program) {
    AppState s = live();
    s.tone = Tone::Warn, s.info->load = 97;
    s.stats.replace(s.stats.find("46%"), 3, "97%");
    s.detail = tr(Txt::overload_by, {program, 62});
    s.stats = s.detail + "\n" + s.stats;
    return s;
  };
  const AppState busy = busy_with("ffmpeg"), busy_long = busy_with("A program with a name of forty characters");
  for (const float wide : {440.f, 380.f}) {
    const std::string at = "_" + std::to_string(static_cast<int>(wide));
    const auto set = on_tab(Tab::Signal, [=](Settings &s) { s.menu_width = wide; });
    const std::function<void(Stand &)> foot = [](Stand &d) { d.scroll(20); };
    add({"usb_stop" + at, stopped(true), set, foot});
    add({"usb_no_stop" + at, stopped(false), set, foot});
    add({"busy" + at, busy, set});
    add({"busy_long" + at, busy_long, set});
    add({"busy_foot" + at, busy, set, foot});
  }
  add({"busy_away", busy, away});
  add({"channel_no_adapter", no_adapter(), [](Settings &s) { s.channel_mhz = 0; }});
  add({"channel_looking", looking(), [](Settings &s) { s.channel_mhz = 5769; }});
  add({"channel_live", finds(), {on_tab(Tab::Channel)}});
  AppState swept = finds();
  swept.spectrum.emplace();
  swept.spectrum->first_mhz = 5635, swept.spectrum->bin_mhz = 1, swept.spectrum->db.assign(320, 0.f);
  swept.spectrum->at_mhz = 5700, swept.spectrum->sweeps = 1;
  swept.spectrum->signals = {{5735, 5755, SignalKind::Wifi, "Wi-Fi 149", true}, {5830, 5849, SignalKind::Dji, "DJI", true}};
  add({"channel_swept", swept, on_tab(Tab::Channel, [](Settings &s) { s.channel_mhz = 5732; })});
  AppState centred = finds();
  centred.tunes_beside = false;
  add({"channel_at_20", centred, on_tab(Tab::Channel, [](Settings &s) {
         s.channel_mhz = 5806, s.sample_rate = RateChoice::R20;
       })});
  add({"channel_hdzero", live(true), [](Settings &s) { s.hdzero = s.hdz_wide = true, s.channel_mhz = 5769; }});
  add({"channel_scanning", scanning()});
  add({"channel_tooltip", finds(), on_tab(Tab::Channel), [](Stand &d) { d.point("R4"); }});
  add({"channel_keyboard", finds(), on_tab(Tab::Channel), [](Stand &d) {
         for (int i = 0; i < 13; i++)
           d.host.key(Key::Tab, true, 0), d.frame(), d.host.key(Key::Tab, false, 0), d.settle(0.1);
       }});
  add({"setup_driver", setup(SetupNeeded::Driver, false), [](Settings &s) { s.channel_mhz = 0; }});
  add({"setup_driver_busy", setup(SetupNeeded::Driver, true)});
  add({"setup_driver_failed", setup(SetupNeeded::Driver, false, tr(Txt::setup_failed, {tr(Txt::setup_refused)}))});
  add({"setup_access", setup(SetupNeeded::Access, false)});
  const AppState cannot_ask = setup(SetupNeeded::Access, false, tr(Txt::setup_failed, {tr(Txt::setup_cannot_ask)}));
  add({"setup_access_failed", cannot_ask});
  AppState update = finds();
  update.update = "1.3.0";
  const std::function<void(Stand &)> a_moment = [](Stand &d) { d.settle(1); };  // (until the card's buttons work)
  add({"update", update, on_tab(Tab::Channel), a_moment});
  add({"update_signal", update, on_tab(Tab::Signal), a_moment});
  add({"trouble", trouble(), on_tab(Tab::Signal)});

  add({"spectrum_empty", looking(), on_tab(Tab::Spectrum)});
  add({"spectrum_empty_live", live(), on_tab(Tab::Spectrum)});
  add({"spectrum_sweeping", sweeping(), on_tab(Tab::Spectrum)});
  AppState after = live();
  after.spectrum = spectrum(5635, 5955, false);
  add({"spectrum_after", after, on_tab(Tab::Spectrum)});
  AppState lost = looking();
  lost.spectrum = after.spectrum;
  add({"spectrum_after_no_picture", lost, on_tab(Tab::Spectrum)});
  add({"spectrum_no_radio", after, on_tab(Tab::Spectrum), [](Stand &d) { d.state = no_adapter(), d.settle(); }});
  add({"spectrum_hover", after, on_tab(Tab::Spectrum), [](Stand &d) {
         if (const Core::Control *g = d.find("graph")) d.host.mouse_moved(g->x + g->w * 0.55f, g->y + g->h * 0.4f);
         d.settle();
       }});
  add({"spectrum_hdzero", after,
       on_tab(Tab::Spectrum, [](Settings &s) { s.spectrum_system = ChannelSystem::Hdzero; })});
  add({"spectrum_dji", after, on_tab(Tab::Spectrum, [](Settings &s) { s.spectrum_system = ChannelSystem::Dji; })});
  add({"spectrum_dji_o4_380", after, on_tab(Tab::Spectrum, [](Settings &s) {
         s.spectrum_system = ChannelSystem::Dji, s.dji_model = 2, s.menu_width = 380;
       })});

  add({"view", live(), on_tab(Tab::View)});
  add({"picture", live(), on_tab(Tab::Picture), [](Stand &d) { d.press("Analog"); }});
  add({"picture_60hz", live(), on_tab(Tab::Picture), [](Stand &d) { d.press("HDZero"); }, 1280, 800, 1,
       [](WindowInfo &w) { w.refresh_hz = 59.94f; }});
  add({"signal", live(), on_tab(Tab::Signal)});
  AppState at_20 = live();
  at_20.info->rate_msps = 20, at_20.info->fell_back = true;
  at_20.stats.replace(at_20.stats.find("40 MS/s"), 7, "20 MS/s " + tr(Txt::stats_fallback));
  add({"signal_at_20", at_20, on_tab(Tab::Signal)});
  AppState two = live();
  two.adapters.push_back({"2:3", "RTL8812BU, port 3"});
  add({"signal_adapters", two, on_tab(Tab::Signal, [](Settings &s) { s.gain_auto = false; }),
       [](Stand &d) { d.scroll(12); }, 1280, 800, 1, [](WindowInfo &w) { w.path = WindowInfo::Path::Composited; }});
  add({"signal_path_unknown", live(), on_tab(Tab::Signal), [](Stand &d) { d.scroll(12); }, 1280, 800, 1,
       [](WindowInfo &w) { w.path = WindowInfo::Path::Unknown; }});
  const auto open_dev = [](Stand &d) {
    d.scroll(20);
    d.press("Developer options");
    d.scroll(20);
  };
  add({"dev_idle", live(), on_tab(Tab::Signal), open_dev});
  add({"dev_waiting", dev([](AppState &s) { s.dev.capture = Capture::Waiting; }), on_tab(Tab::Signal), open_dev});
  add({"dev_capturing",
       dev([](AppState &s) { s.dev.capture = Capture::Capturing, s.dev.done_s = 1.2, s.dev.total_s = 5; }),
       on_tab(Tab::Signal), open_dev});
  add({"dev_series", dev([](AppState &s) {
         s.dev.capture = Capture::Saved, s.dev.nth = 3, s.dev.goes_on = true;
         s.dev.words =
             tr(Txt::dev_capture_saved, {"rec-20261225-134602.zip", "590 MB"}) + ". " + tr(Txt::dev_capture_next, {2});
         s.dev.logs = tr(Txt::dev_logs_saved, {"fpvdroid-log-20261225-134602.txt", s.dev.folder});
       }),
       on_tab(Tab::Signal), open_dev});
  add({"dev_usb_check",
       dev([](AppState &s) { s.usb_check.kind = Usb::Measuring, s.usb_check.msps = 40, s.usb_check.done_s = 23; }),
       on_tab(Tab::Signal), open_dev});
  add({"dev_usb_saved", dev([](AppState &s) {
         s.usb_check = {Usb::Saved, 0, 0,
                        tr(Txt::usb_check_drops, {40, 7, 60}) + " " + tr(Txt::usb_check_no_drops, {20, 60}) + " " +
                            tr(Txt::usb_check_use_20) + " " + tr(Txt::usb_check_programs),
                        "usb-check-20261225-134602.txt"};
         s.dev.capture = Capture::Failed;
         s.dev.words = tr(Txt::dev_capture_no_room, {"3.4 GB", "1.1 GB"});
       }),
       on_tab(Tab::Signal), open_dev});

  add({"dvr", live(), on_tab(Tab::Dvr), [](Stand &d) { d.menu.on_pick_clips_folder = [] {}, d.settle(); }});
  add({"dvr_quality", live(), on_tab(Tab::Dvr), [](Stand &d) { d.press("Quality"); }});
  add({"dvr_custom", live(), on_tab(Tab::Dvr), [](Stand &d) {
         d.press("Quality");
         for (int i = 0; i < 2; i++)
           d.host.key(Key::Down, true, 0), d.frame(), d.host.key(Key::Down, false, 0), d.settle(0.1);
         d.host.key(Key::Enter, true, 0), d.frame(), d.host.key(Key::Enter, false, 0), d.settle(0.5);
         d.host.text("2000"), d.settle(0.2);  // (at which no clip is made)
         d.host.key(Key::Enter, true, 0), d.frame(), d.host.key(Key::Enter, false, 0), d.settle(0.5);
       }});
  AppState rec = live();
  rec.record.kind = RecordState::Kind::Recording;
  add({"recording", rec, on_tab(Tab::Dvr)});

  // with the menu away
  add({"away_live", live(), away});
  add({"away_buttons", rec, away, [](Stand &d) { d.menu.pointer_over_picture(), d.settle(); }});
  add({"away_hdzero", live(true), [](Settings &s) { away(s), s.hdzero = s.hdz_wide = true; },
       [](Stand &d) { d.menu.pointer_over_picture(), d.settle(); }});
  add({"away_wide_monitor", rec, away, [](Stand &d) { d.menu.pointer_over_picture(), d.settle(); }, 1920, 1080, 1,
       [](WindowInfo &w) { w.fullscreen = true; }});
  const std::function<void(Stand &)> buttons = [](Stand &d) { d.menu.pointer_over_picture(), d.settle(); };
  add({"away_looking", looking(), away, buttons});
  add({"away_looking_wide", looking(), away, buttons, 1920, 1080});
  add({"away_smallest", live(), away, buttons, 640, 400});
  add({"away_smallest_looking", looking(), away, buttons, 640, 400});
  add({"away_smallest_trouble", trouble(), away, buttons, 640, 400});
  add({"away_no_bars", live(), [](Settings &s) { away(s), s.fit = 2; },
       [](Stand &d) { d.menu.pointer_over_picture(), d.settle(); }});
  add({"away_trouble", trouble(), away, [](Stand &d) { d.menu.pointer_over_picture(), d.settle(); }});
  AppState slow = live();
  slow.tone = Tone::Warn, slow.detail = tr(Txt::overload_advice);
  add({"away_overload", slow, away});
  add({"away_overload_buttons", slow, away, buttons});
  add({"away_overload_narrow_bars", slow, away, buttons, 1024, 700});
  add({"away_overload_wide", slow, away, buttons, 1920, 1080});
  add({"away_trouble_wide", trouble(), away, {[](Stand &) {}}, 1920, 1080});
  add({"away_narrow_bars", live(), away, [](Stand &d) { d.menu.pointer_over_picture(), d.settle(); }, 1100, 720});
  add({"away_typed", live(), away, {[](Stand &) {}}, 1280, 800, 1, [](WindowInfo &w) { w.typed = "R"; }});
  AppState said = live();
  said.notices = {tr(Txt::dvr_saved, {"fpvDROID 2026-12-25 14.03.12.mp4"})}, said.notice_seq = 1;
  add({"away_notice", said, away, {[](Stand &) {}}, 1920, 1080});

  // sizes and scales
  for (const float scale : {1.25f, 1.5f, 2.f}) {
    const std::string at = std::to_string(static_cast<int>(scale * 100));
    add({"scale_" + at + "_channel", finds(), on_tab(Tab::Channel), {[](Stand &) {}}, 1280, 800, scale});
    add({"scale_" + at + "_spectrum", after, on_tab(Tab::Spectrum), {[](Stand &) {}}, 1280, 800, scale});
    add({"scale_" + at + "_signal", live(), on_tab(Tab::Signal), {[](Stand &) {}}, 1280, 800, scale});
    add({"scale_" + at + "_dev", live(), on_tab(Tab::Signal), open_dev, 1280, 800, scale});
    add({"scale_" + at + "_update", update, on_tab(Tab::Channel), a_moment, 1280, 800, scale});
    add({"scale_" + at + "_setup", cannot_ask, on_tab(Tab::Channel), {[](Stand &) {}}, 1280, 800, scale});
    add({"scale_" + at + "_away", slow, away, buttons, 1280, 800, scale});
  }
  for (const float wide : {380.f, 520.f, 640.f}) {
    const std::string at = std::to_string(static_cast<int>(wide));
    const auto set = [wide](Settings &s) { s.menu_width = wide; };
    add({"width_" + at + "_channel", finds(), on_tab(Tab::Channel, set)});
    add({"width_" + at + "_channel_hdzero", live(true), on_tab(Tab::Channel, [=](Settings &s) {
           set(s), s.hdzero = s.hdz_wide = true, s.channel_mhz = 5769;
         })});
    add({"width_" + at + "_spectrum", after, on_tab(Tab::Spectrum, set)});
    add({"width_" + at + "_view", live(), on_tab(Tab::View, set)});
    add({"width_" + at + "_signal", two, on_tab(Tab::Signal, set)});
    add({"width_" + at + "_signal_at_20", at_20, on_tab(Tab::Signal, set)});
    add({"width_" + at + "_signal_dev", two, on_tab(Tab::Signal, set), open_dev});
    add({"width_" + at + "_dvr", live(), on_tab(Tab::Dvr, set)});
    add({"width_" + at + "_trouble", trouble(), on_tab(Tab::Channel, set)});
    add({"width_" + at + "_scanning", scanning(), on_tab(Tab::Channel, set)});
    add({"width_" + at + "_update", update, on_tab(Tab::Channel, set), a_moment});
    add({"width_" + at + "_setup", cannot_ask, on_tab(Tab::Channel, set)});
  }
  add({"narrow", finds(), on_tab(Tab::Channel), {[](Stand &) {}}, 620, 700});
  add({"narrow_signal", live(), on_tab(Tab::Signal), {[](Stand &) {}}, 620, 700});
  add({"low", setup(SetupNeeded::Driver, false), on_tab(Tab::Channel), {[](Stand &) {}}, 900, 480});
  add({"lowest", cannot_ask, on_tab(Tab::Channel), {[](Stand &) {}}, 900, 400});
  add({"lowest_narrow", cannot_ask, on_tab(Tab::Channel), {[](Stand &) {}}, 700, 400});
  add({"lowest_update", update, on_tab(Tab::Channel), a_moment, 700, 400});
  return all;
}

}  // namespace

int main(int argc, char **argv) {
  if (argc < 2) {
    std::printf("desk_ui_shots <folder> [name...]\n");
    return 2;
  }
  std::filesystem::create_directories(argv[1]);
  bool ok = true;
  for (const Shot &s : shots()) {
    bool wanted = argc == 2;
    for (int i = 2; i < argc; i++) wanted |= s.name.rfind(argv[i], 0) == 0;
    if (wanted) ok &= save(s, argv[1]);
  }
  return ok ? 0 : 1;
}
