// The adapter's life under random plugging, faults, slow jobs and the user's actions, through SessionCore: after each run
// comes calm, and then an adapter that is plugged in and can be opened must be running within 90 s, on the channel asked
// for. Then it is plugged in once more, and must run as soon as it is back at USB 3: nothing of all that went before may
// have it waited for any longer. Fixed seeds, so it finds the same each time; with arguments it is the long run:
//   desk_link_fuzz_tests <seeds> <lines of each kind shown> <1 in so many switches told of by the bus first>
//                        <one variant alone>
#include <map>
#include <random>

#include "app/text.h"
#include "fake_engine.h"

using namespace kp::desk;

namespace {
const char *name(LinkState s) {
  static const char *n[] = {"NoAdapter", "Setup", "Switching", "Opening", "Reopening", "Running", "Waiting", "Failed"};
  return n[static_cast<int>(s)];
}
struct ChipEngine : FakeEngine {
  std::function<std::string(const Adapter &)> on_switch;
  std::function<std::string(const Adapter &)> drops_off;  // ... in the middle of its open, which fails with this ("": no)
  std::function<bool(const Adapter &)> held;       // another program has it
  std::string open(const Adapter &a) override {
    if (held(a)) open_results.push_front("permission denied opening the adapter (udev rule missing?)");
    if (const std::string error = drops_off(a); !error.empty()) open_results.push_front(error);
    return FakeEngine::open(a);
  }
  std::string usb3_switch(const Adapter &a) override {
    FakeEngine::usb3_switch(a);
    return on_switch(a);
  }
};
struct Dev {
  std::string port;
  std::string port3 = port;  // ... and at USB 3: a hub gives both the same number, the computer's own ports seldom have it
  bool present = false, usb3 = false, has3 = true, tried = false;
  bool dropped = false;  // away because it dropped off, not for the switch
  bool held = false, held_shows = false;  // another program has it, and the system's list says so
  Adapter::Access access = Adapter::Access::Ok;
  int64_t back_at = -1, ok_at = -1;
  Adapter adapter() const {
    return with(usb3 ? at_usb3(port3) : at_usb2(port), held && held_shows ? Adapter::Access::Busy : access);
  }
};
// The user's choice (Settings::adapter) names this one, by the key it has now.
bool names(const std::string &choice, const Adapter &a) {
  return ("|" + choice + "|").find("|" + a.key() + "|") != choice.npos;
}
struct Fuzz {
  FakeSystem system;
  ChipEngine engine;
  FakeRecorder recorder;
  SettingsStore settings{""};
  HandWorker usb, files, asks;
  std::unique_ptr<SessionCore> core;
  SystemPorts ports;
  std::deque<std::function<void()>> posted;
  std::mt19937 rng;
  std::vector<Dev> devs;
  std::vector<std::string> trace;
  int64_t t0 = 0;
  bool tell_after = false, raced = false;  // the bus tells of a leaving before the call that caused it is back
  bool tell_late = false;                  // ... and after it
  bool hubs = false;  // it is behind hubs: two in three times it drops off as it is opened, and is back at once or in seconds
  bool both = false;  // two are there at USB 2 from the start, and the user picks one or the other while they switch
  bool one_key = false;  // the picker has had the two of them under one key
  bool warm = false;     // the first one is at USB 3 from the start, as after a restart of the app
  bool calm = false;     // nothing goes wrong any more
  int race_p = 0, picked = -1;

  Fuzz(unsigned seed, bool two) : rng(seed) {
    devs.push_back({"4"});
    if (two) devs.push_back({"7"});
    engine.recorder = &recorder;
    engine.now_ms = [this] { return system.now; };
    engine.on_bus = [this](const Adapter &a) {
      return std::any_of(system.bus.begin(), system.bus.end(), [&](const Adapter &x) { return x.key() == a.key(); });
    };
    for (Dev &d : devs) d.held_shows = seed % 2;
    engine.held = [this](const Adapter &a) {
      return std::any_of(devs.begin(), devs.end(),
                         [&](const Dev &d) { return d.held && d.present && d.adapter().key() == a.key(); });
    };
    engine.on_switch = [this](const Adapter &a) -> std::string {
      for (Dev &d : devs) {
        if (!d.present || d.adapter().key() != a.key()) continue;
        if (d.held) return "failed: LIBUSB_ERROR_ACCESS";
        if (d.usb3) return "not_needed";
        if (d.tried) return "already_tried";
        d.tried = true;
        d.present = false;
        const int k = r(10);
        d.back_at = system.now + (calm ? 1000 : k == 0 && !warm ? 16000 : k == 1 ? 60 : 500 + r(4000));
        say("switch requested " + a.key());
        bus(false);
        tell_after = race_p > 0 && r(race_p) == 0;
        if (tell_after) raced = true;
        return "requested";
      }
      return "failed: adapter not found";
    };
    engine.drops_off = [this](const Adapter &a) -> std::string {
      if (!hubs || r(3) == 0) return "";
      for (Dev &d : devs) {
        if (!d.present || d.adapter().key() != a.key()) continue;
        d.present = false, d.dropped = true, d.ok_at = -1;
        d.back_at = system.now + 50 + r(r(5) ? 300 : 6000);
        if (r(4) == 0) d.usb3 = d.tried = false;  // (its power dipped)
        say("drops off " + a.key());
        bus(false);
        (r(3) ? tell_after : tell_late) = true;
        return r(8) ? "rtw_read: iostream stream error" : "claim failed (adapter busy?)";
      }
      return "";
    };
    settings.update([&](Settings &s) { s.channel_mhz = 5760, s.band = 'F'; });
    t0 = system.now;
  }
  int r(int n) { return std::uniform_int_distribution<int>(0, n - 1)(rng); }
  LinkState link() const { return core->link().state; }
  void say(const std::string &s) {
    trace.push_back(printed("%7lld %-10s ", static_cast<long long>(system.now - t0), core ? name(link()) : "-") + s);
  }
  void bus(bool told) {
    system.bus.clear();
    for (const Dev &d : devs)
      if (d.present) system.bus.push_back(d.adapter());
    if (told) {
      core->bus_changed();
      core->happened();
    }
  }
  void settle() {
    for (int i = 0;; i++) {
      bool any = false;
      for (HandWorker *w : {&usb, &files, &asks})
        if (w->work(posted)) any = true;
      if (std::exchange(tell_after, false)) core->bus_changed(), core->happened(), any = true;
      while (!posted.empty()) {
        const auto f = std::move(posted.front());
        posted.pop_front();
        f();
        core->happened();
        any = true;
      }
      if (std::exchange(tell_late, false)) core->bus_changed(), core->happened(), any = true;
      if (any || system.now >= core->turn_at()) core->turn();
      else return;
      if (i > 2000) {
        say("DOES NOT COME TO REST");
        return;
      }
    }
  }
  void tick() {
    for (Dev &d : devs) {
      if (d.back_at >= 0 && system.now >= d.back_at) {
        d.back_at = -1;
        d.present = true;
        if (!std::exchange(d.dropped, false)) d.usb3 = d.has3;
        if (r(4) == 0 && !calm) d.access = Adapter::Access::WrongDriver, d.ok_at = system.now + 200 + r(8000);
        say("back on the bus " + d.adapter().key());
        bus(r(5) != 0 || calm);
      }
      if (d.ok_at >= 0 && system.now >= d.ok_at) {
        d.ok_at = -1;
        d.access = Adapter::Access::Ok;
        say("driver bound " + d.port);
        bus(r(2) == 0);
      }
    }
  }
  void pass(int64_t ms) {
    for (const int64_t end = system.now + ms; system.now < end;) {
      system.now = std::min<int64_t>(end, system.now + 50);
      tick();
      settle();
      const auto &all = core->state()->adapters;
      if (all.size() == 2 && all[0].key == all[1].key && !one_key) one_key = true, say("both go by " + all[0].key);
    }
  }
  void start() {
    ports = system.ports();
    core = std::make_unique<SessionCore>(engine, recorder, settings, ports, SessionCore::Workers{usb, files, asks},
                                         [this](std::function<void()> f) { posted.push_back(std::move(f)); }, [] {},
                                         Build{false, "1.2.2"});
    core->start();
    settle();
  }
  int want_mhz = 5760;
  bool sweep_on = false, acts = false;
  void action() {
    static const int kR[] = {5658, 5695, 5732, 5769, 5806, 5843, 5880, 5917};
    switch (r(9)) {
      case 0:
      case 1:
      case 2: {
        want_mhz = kR[r(8)];
        settings.update([&](Settings &s) { s.channel_mhz = want_mhz, s.band = 'R', s.hdzero = false; });
        say(printed("channel %d", want_mhz));
        core->tune();
        sweep_on = false;
        break;
      }
      case 3: say("scan"), core->scan(); break;
      case 4: sweep_on = r(2), say(sweep_on ? "sweep on" : "sweep off"), core->sweep(sweep_on); break;
      case 5: say("usb check"), core->usb_check(); break;
      case 6:
        say("signal");
        settings.update([&](Settings &s) { s.gain_auto = false, s.gain_db = static_cast<float>(r(40)); });
        core->signal();
        break;
      case 7: say("spectrum hidden"), core->spectrum_shown(false), sweep_on = false; break;
      case 8:
        if (engine.mode == "scan") say("scan ends"), engine.finish_scan({});
        break;
    }
    core->happened();
    settle();
  }
  void event(bool picks) {
    if (acts && r(2)) return action();
    if (both && r(2)) return pick();
    Dev &d = devs[static_cast<size_t>(r(static_cast<int>(devs.size())))];
    switch (r(picks ? 15 : 13)) {
      case 0:
      case 1:  // plugged in (at USB 2, as a chip that has been without power)
        if (d.present || d.back_at >= 0) break;
        d.present = true, d.usb3 = false, d.tried = false, d.dropped = false, d.has3 = r(4) != 0;
        d.access = Adapter::Access::Ok, d.ok_at = -1;
        if (r(4) == 0) d.access = Adapter::Access::WrongDriver, d.ok_at = system.now + 200 + r(8000);
        say("plug " + d.adapter().key() + (d.has3 ? "" : " (no USB 3 lines)"));
        bus(r(5) != 0);
        break;
      case 2:  // pulled out
        if (!d.present && d.back_at < 0) break;
        d.present = d.held = false, d.back_at = -1, d.ok_at = -1;
        say("unplug " + d.port);
        bus(r(5) != 0);
        break;
      case 3: say("wedge"), engine.stopped = "wedged"; break;
      case 4: say("lost"), engine.rx_state = "lost"; break;
      case 5: say("stopped"), engine.stopped = "other"; break;
      case 6:
        say("banks freeze"), engine.freeze_banks = true;
        pass(1000 + r(6000));
        engine.freeze_banks = false;
        break;
      case 7:
        say("next open fails");
        engine.open_results.push_back(r(2) ? "LIBUSB_ERROR_BUSY" : "bring-up failed");
        break;
      case 8:
        say("worker slow"), usb.held = true;
        pass(100 + r(6000));
        usb.held = false, say("worker free");
        break;
      case 9: say("retry"), core->status_action(), core->happened(); break;
      case 10: say("scan"), core->scan(), core->happened(); break;
      case 11: say("tune"), core->tune(), core->happened(), sweep_on = false; break;
      case 12:  // another program takes it, or lets go of it
        if (!d.present || (!d.held && engine.is_open && engine.last("open") == "open " + d.adapter().key())) break;
        d.held = !d.held;
        say((d.held ? "taken by another " : "let go of ") + d.port);
        bus(false);
        break;
      default: return pick();
    }
    settle();
  }
  void pick() {
    const auto choices = core->state()->adapters;
    const std::string key = choices.empty() || r(5) == 0 ? "" : choices[r(static_cast<int>(choices.size()))].key;
    picked = -1;  // (the list may be older than the bus)
    for (size_t d = 0; d < devs.size(); d++)
      if (devs[d].present && names(key, devs[d].adapter())) picked = static_cast<int>(d);
    say("pick '" + key + "'" + printed(" (dev %d)", picked));
    settings.update([&](Settings &s) { s.adapter = key; });
    core->pick_adapter(), core->happened();
    settle();
  }
  // All are pulled out, and the one picked, or else the first, is plugged in again.
  std::string again() {
    Dev &d = devs[static_cast<size_t>(std::max(picked, 0))];
    const std::string choice = settings.get().adapter;
    if (!choice.empty() && (picked < 0 || !names(choice, at_usb2(d.port)))) return "";
    calm = true;
    for (Dev &x : devs) x.present = false;
    say("all pulled out");
    bus(true);
    pass(3000);
    d.present = d.has3 = true, d.usb3 = d.tried = d.dropped = false, d.access = Adapter::Access::Ok;
    say("plug " + d.adapter().key());
    bus(true);
    pass(2000);
    say("a second after it was back");
    const bool runs = link() == LinkState::Running && engine.last("open") == "open " + d.adapter().key();
    return runs ? "" : std::string("plugged in again it does not run, and the link is ") + name(link());
  }
  // "": all is well in the end
  std::string run(int events, bool picks) {
    devs[0].usb3 = devs[0].tried = warm;
    for (size_t d = 0; d < devs.size(); d++)
      if (both || (warm && d == 0)) devs[d].present = true, system.bus.push_back(devs[d].adapter());
    start();
    if (both && r(4)) {
      pass(r(300));
      pick();
    }
    for (int i = 0; i < events; i++) {
      event(picks);
      pass(r(3) == 0 ? r(300) : r(both ? 3000 : 8000));
    }
    // calm
    engine.open_results.clear();
    engine.freeze_banks = false, usb.held = false, hubs = false;
    for (Dev &d : devs) d.held = false;
    bus(false);
    if (acts) {
      const UsbCheckState::Kind check = core->state()->usb_check.kind;
      if (check == UsbCheckState::Kind::Measuring || check == UsbCheckState::Kind::Waiting)
        say("usb check stopped"), core->usb_check(), core->happened(), settle();
    }
    say("calm");
    pass(3000);
    if (engine.mode == "scan") engine.finish_scan({});
    pass(30'000);
    say("after 30 s");
    pass(60'000);
    say("after 90 s");
    if (engine.mode == "scan") engine.finish_scan({}), pass(1000);
    const auto usable = [](const Dev &d) { return d.present && d.access == Adapter::Access::Ok; };
    bool any = std::any_of(devs.begin(), devs.end(), usable);
    if (!settings.get().adapter.empty() && link() != LinkState::Running)
      any = picked >= 0 && usable(devs[static_cast<size_t>(picked)]) &&
            // (one picked at USB 3 is not known at USB 2 if the app has never seen it there)
            (!warm || names(settings.get().adapter, devs[static_cast<size_t>(picked)].adapter()));
    const bool coming =
        std::any_of(devs.begin(), devs.end(), [](const Dev &d) { return d.back_at >= 0 || d.ok_at >= 0; });
    if (coming) return "";
    if (any && link() != LinkState::Running)
      return std::string("an adapter is there, and the link is ") + name(link()) + ": " + core->link().message;
    if (!any && link() == LinkState::Running) return "running with no adapter";
    // (told apart by the port alone, two that were away at once may be taken one for the other)
    if (both && picked >= 0 && any && devs[0].port == devs[0].port3 &&
        engine.last("open") != "open " + devs[static_cast<size_t>(picked)].adapter().key())
      return "the one picked is there, and the other is running";
    if (one_key && devs[0].port == devs[0].port3) return "both went by one key in the picker";
    if (core->link().message == tr(Txt::link_keeps_dropping)) return "said to keep dropping off, and it does not";
    // running: on the right channel, and watching
    if (!acts && link() == LinkState::Running && engine.mode != "watch")
      return "running, and the radio is in mode " + engine.mode;
    if (acts && link() == LinkState::Running) {
      const std::string want = sweep_on ? "sweep" : "watch";
      if (engine.mode != want) return "running, the radio is in mode " + engine.mode + ", wanted " + want;
      if (!sweep_on && std::abs(engine.watch_hz - settings.get().channel_mhz * 1e6) > 1) return "on the wrong channel";
      if (settings.get().channel_mhz != want_mhz) return "the chosen channel changed";
      return "";
    }
    if (link() == LinkState::Running && std::abs(engine.watch_hz - 5760e6) > 1) return "on the wrong channel";
    return "";
  }
};
}  // namespace

int main(int argc, char **argv) {
  const int seeds = argc > 1 ? atoi(argv[1]) : 150, show = argc > 2 ? atoi(argv[2]) : 1;
  const int race = argc > 3 ? atoi(argv[3]) : 3, only = argc > 4 ? atoi(argv[4]) : -1;
  std::map<std::string, int> kinds;
  // 0: one adapter; 1: two; 2: two, and the picker; 3: one, with scans, sweeps and the USB check; 4 and 5: behind hubs,
  // one, and two; 6 and 7: two that switch to USB 3 at once, and the picker, in ports of the same number there (half of
  // them behind hubs), and of others; 8 and 9: as 6 and 2, with the first one at USB 3 from the start
  for (int variant = 0; variant < 10; variant++) {
    for (int seed = 1; seed <= seeds && (only < 0 || only == variant); seed++) {
      Fuzz f(static_cast<unsigned>(seed * 3 + variant), variant == 1 || variant == 2 || variant >= 5);
      f.acts = variant == 3;
      f.warm = variant >= 8;
      f.hubs = variant == 4 || variant == 5 || ((variant == 6 || variant == 8) && seed % 2);
      f.both = variant >= 6 && variant <= 8;
      if (variant == 7) f.devs[0].port3 = "18", f.devs[1].port3 = "17";
      f.race_p = race;
      std::string why = f.run(f.both ? seed % 8 : 4 + seed % (variant == 3 ? 30 : 12), variant == 2 || variant == 9 || f.both);
      if (why.empty()) why = f.again();
      g_checks++;
      if (why.empty()) continue;
      g_failed++;
      why = printed("variant %d: ", variant) + why + (f.raced ? " [after a raced switch]" : "");
      if (kinds[why]++ >= show) continue;
      std::fprintf(stderr, "--- seed %d, %s\n", seed, why.c_str());
      for (const std::string &l : f.trace) std::fprintf(stderr, "   %s\n", l.c_str());
      std::fprintf(stderr, "   settings.adapter='%s' bus:", f.settings.get().adapter.c_str());
      for (const Adapter &a : f.system.bus)
        std::fprintf(stderr, " %s/%d/%d", a.key().c_str(), a.speed, static_cast<int>(a.access));
      std::fprintf(stderr, "\n");
    }
  }
  for (const auto &[kind, n] : kinds) std::fprintf(stderr, "%5d  %s\n", n, kind.c_str());
  return done("link_fuzz_tests");
}
