// fpvDROID desktop: the adapter's whole life: found, set up if the system does not let the app open it, switched to USB 3,
// opened, watched over while it runs, and brought back when anything goes wrong. The Android app's UsbLink.kt, with its
// times and its order. Nothing here waits for the user where trying again may help: a failed start is tried again by
// itself, a radio that stops delivering is closed and reopened, and every wait has an end. What would only go the same
// way again is left, with the reason said (LinkState::Failed).
//
// It has no thread and no timer of its own: turn() does what is due by the clock it is given, and the calls to the
// adapter that block go through a Worker, in order.
//
// Android tells of an adapter by name as it comes and goes; here the bus is asked who is there. It is asked when the bus
// has changed, before each open, and every kLookMs besides while no adapter is in use, and never opens one to find out.
#pragma once
#include <atomic>
#include <cstdint>
#include <deque>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "engine.h"
#include "link_state.h"
#include "ports.h"
#include "radio_status.h"
#include "settings.h"
#include "state.h"

namespace kp::desk {

class Link {
public:
  static constexpr int64_t kFirstRetryMs = 2500, kRetryMs = 5000, kSlowRetryMs = 10'000;
  static constexpr int kPersistentFailures = 4;  // in a row, with no healthy spell between
  static constexpr int64_t kHealthyMs = 10'000;
  static constexpr int64_t kSwitchWaitMs = 14'000;  // re-enumeration takes "well over 4 s" on some controllers
  static constexpr int64_t kStallMs = 4000;
  static constexpr int64_t kSlowOpenMs = 25'000;
  static constexpr int64_t kStrayMs = 2 * kSwitchWaitMs;  // one that nobody waits for any more is thought of for so long
  static constexpr int kMaxSwitchRequests = 2;  // a link without USB 3 lines would otherwise bounce for ever
  static constexpr int64_t kWedgeWindowMs = 120'000;
  static constexpr int kWedgeAdviceCount = 3;  // wedges within that before the note says what to try
  static constexpr int kLossReopens = 3;       // reopens at once within that for an adapter that stopped answering
  static constexpr int kHoldPictureMs = 6000;  // a reopen takes ~3 s; the picture goes black if it takes longer than this
  // the desktop's own
  // An adapter may drop off the bus as its radio starts and be back at once, time after time (seen behind two hubs, 16
  // times in a row), and it does get through in the end. So it is opened again at once each time.
  static constexpr int kDropAdviceCount = 3;    // drops in a row before the status says what to try
  static constexpr int64_t kDropBackMs = 1500;  // one that stays away for longer has been unplugged ...
  // ... but once the status says that it keeps dropping off, only after this. MEASURED over a poor USB 3 link (issue 211):
  // 316 drops in 282 s, half of them for up to 0.5 s, but one in six for more than 1.5 s, and the longest for 6.1 s.
  static constexpr int64_t kKeepsDroppingBackMs = 7000;
  // An adapter that another program has is refused at once (MEASURED on Windows: in 0.05 ms), while a radio takes 2 s to
  // start. So a try is told of only once it has lasted for so long: until then the status stays "in use".
  static constexpr int64_t kRefusedMs = 1000;
  // Which program that is (SystemPorts::who_has), is asked at the first refusal, when the user has it tried again, and so
  // often while it goes on: the search looks into every program there is.
  static constexpr int64_t kWhoMs = 60'000;
  static constexpr int64_t kLookMs = 2000, kSwitchLookMs = 1000;  // how often the bus is asked besides
  // An adapter is on the bus before its driver is bound, or the user given the right to it (platform/bus.cpp): on Windows
  // that can take seconds, in a port it has not been in before. For so long after it came, and after a set-up, it is not
  // said yet that it cannot be opened.
  static constexpr int64_t kSettleMs = 5000, kSettleLookMs = 300;
  static constexpr char kBoth = '|';  // between an adapter's two keys in Settings::adapter

  struct Events {
    std::function<void()> changed;                // status() or adapters() did
    std::function<void()> radio_up;               // it has just opened: settings and channel. Also after each reopen
    // What came of giving the adapter back, or of a set-up where the status has no place for it
    std::function<void(const std::string &)> say;
  };
  Link(Engine &engine, const SystemPorts &system, SettingsStore &settings, Worker &worker, Events events);

  void start();
  void stop();                            // lets go of the adapter
  bool ended() const { return _ended; }   // ... and that is done

  void turn();         // at each of the session's turns: the waits that are over
  void bus_changed();  // an adapter may have come or gone
  // Once a status poll while Running: is the radio still alive? One that is not is closed, and reopened.
  void check(const RadioStatus &st);

  void retry_now();  // the user asks for another go
  void picked();     // Settings::adapter changed
  void set_up();     // LinkState::Setup: what is missing is put in place
  void give_back();  // ... and undone: a Wi-Fi adapter again

  const LinkStatus &status() const { return _status; }
  bool running() const { return _status.state == LinkState::Running; }
  std::vector<AdapterChoice> choices() const;  // those on the bus, for the picker
  // There is something to give back: an adapter the app can open, or what the set-up left on the computer, which holds
  // for the next one that is plugged in.
  bool can_give_back() const;
  void set_up_is_there(bool yes);  // SystemPorts::set_up_there()'s answer at the start: looked for by the session

private:
  enum class Setting { No, Up, Back };
  // The adapter that was asked for USB 3, and has not come back yet. Kept when the wait for it is over (_switch_deadline
  // 0) until an adapter is taken: back late, it is still known for the one it is.
  struct Away {
    Adapter was;
    std::vector<std::string> others;  // those that were on the bus beside it: none of them is this one, back
    std::string dropped;              // ... nor is the one in hand before, that had dropped off from beside it, by this key
    int64_t asked_at = 0;
    bool gone = false;                // it has been seen to leave
    std::string back;                 // of _strays: the key it has come back by
  };
  struct Who {
    std::string name;  // as SystemPorts::who_has answered
    int64_t until = 0;
  };

  int64_t now() const { return _system.now_ms(); }
  bool opening() const { return _hand && !running(); }  // (whatever the status says meanwhile: set())
  bool just_opened() const { return opening() || now() - _opened_at <= kHealthyMs; }
  // A failure now may be one more drop that the bus has yet to tell of. A second in a row, with the adapter there since the
  // first, is another trouble.
  bool may_be_a_drop() const { return _drops > 0 && _failures == 0; }
  bool keeps_dropping() const { return _drops >= kDropAdviceCount; }  // so often in a row that the status says so
  void log(const std::string &line) { _engine.log(line); }
  void set(LinkStatus s);
  void set(LinkState s, std::string message = "", std::string cause = "") {
    set(LinkStatus{s, std::move(message), std::move(cause)});
  }

  void list();
  std::vector<std::string> others_than(const std::string &key) const;
  bool chosen(const std::string &key) const;
  bool chosen(const Adapter &a) const { return chosen(a.key()); }
  bool one_port(const std::string &usb2, const std::string &usb3) const;
  bool anothers_place(const Adapter &a, const Away &s) const;
  bool is_back(const Adapter &a) const;
  bool is_another(const Adapter &a) const;
  void stray_back(const Adapter &a);
  void learn(const std::pair<std::string, std::string> &move);
  void not_awaited();
  bool is_the_dropped(const Adapter &a) const;
  bool keeps_its_place(const Adapter &other) const;
  const Adapter *find() const;
  void look();
  void connect();
  void try_again();
  void open(LinkState how, const std::string &note = "");
  bool usable(const Adapter &a);
  void came_back(const Adapter &a);
  void keep_both(const std::pair<std::string, std::string> &move);
  void await_switch();
  void fail_later(const std::string &message, const std::string &cause = "");
  void in_use(const Adapter &a, const std::string &cause = "");
  void fail_for_good(const std::string &message, const std::string &cause);
  void give_up();
  void detached();
  void count_drop();
  void reopen_after_wedge(const RadioStatus &st);
  bool reopen_after_loss(const RadioStatus &st);
  void reopen_at_once(const std::string &note);

  Engine &_engine;
  const SystemPorts &_system;
  SettingsStore &_settings;
  Worker &_worker;
  const Events _on;

  LinkStatus _status;
  bool _started = false, _ended = false;
  std::vector<Adapter> _adapters;  // on the bus, as last listed
  std::optional<Adapter> _hand;    // the one in hand: being opened, or running
  bool _missing = false;           // ... and not on that list
  std::string _last;               // the one last in hand or awaited, by its key: taken again where nothing was chosen
  std::vector<std::string> _beside;  // ... and those that were on the bus beside it when it was last there
  std::string _seen;               // the choice (Settings::adapter), once that adapter has been there
  // The same adapter's keys at USB 2 and at USB 3 (another bus, often another port), as learned from switching it.
  std::vector<std::pair<std::string, std::string>> _moves;
  std::optional<std::pair<std::string, int64_t>> _came;  // the adapter that came last, and when
  // Bumped whenever the adapter in hand is given up: an open not begun by then does nothing, and one in flight stands down
  // when it lands. (The opens share it, as they look at it on the worker's thread.)
  const std::shared_ptr<std::atomic<int>> _generation = std::make_shared<std::atomic<int>>(0);
  std::shared_ptr<bool> _held = std::make_shared<bool>(false);  // the engine has it open, or half (the worker's to touch)

  int _failures = 0;
  int _drops = 0;  // in a row: it went from the bus as it was being opened, or before it had run for kHealthyMs
  int64_t _back_by = 0;  // it has just gone like that, and is waited for until then (0: no wait)
  bool _ran = false;     // a radio has run since the last open began
  int _switch_requests = 0;  // how often the adapter now plugged in has been asked for USB 3
  std::optional<Away> _away;
  std::vector<Away> _strays;     // others that were asked for it, longest ago first, and that nobody waits for any more
  bool _unsure = false;          // two were away at once, and which came back first was a guess: until the next pick
  int64_t _switch_deadline = 0;  // until then it is waited for, and no other is taken (0: no wait)
  std::optional<int64_t> _retry_at, _slow_at;
  std::string _theirs;                  // the adapter that another program had, by its key: a free one goes before it ...
  bool _theirs_first = false;           // ... but for this once (try_again())
  std::map<std::string, Who> _who;      // which program has the adapter with this key, as last asked
  std::string _told_of;                 // the adapter that the status is about while it says "in use", by its key
  std::optional<int64_t> _say_open_at;  // the try under way is told of then (kRefusedMs)
  int64_t _look_at = 0;
  std::deque<int64_t> _wedges, _losses;  // when they were, over the last kWedgeWindowMs
  bool _holding = false;                 // the last picture is being kept on screen for a reopen

  Setting _setting = Setting::No;  // a set-up is under way, or its undoing
  std::string _setup_failed;       // why the last one came to nothing: said until the next, or until none is needed
  int64_t _settled_at = 0;         // after one that went well: until then its effect may be yet to come
  bool _given_back = false;        // ... undone: the adapter is not to be opened, though it still could be
  std::string _back_words;         // ... and what is said of that
  std::optional<bool> _set_up_there;  // as last asked (none: not yet)

  // the bank counter of the last status, and when it last moved (a stream that has silently stopped)
  int64_t _last_banks = -1, _moved_at = 0, _checked_at = 0;
  int64_t _opened_at = 0;  // when the last open was over, well or not: a radio that runs has run since then
};

}  // namespace kp::desk
