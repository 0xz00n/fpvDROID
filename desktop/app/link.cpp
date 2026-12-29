// fpvDROID desktop: the adapter's whole life. See link.h.
#include "link.h"

#include <algorithm>
#include <cmath>
#include <cstdio>

#include "status_words.h"
#include "text.h"

namespace kp::desk {

namespace {
constexpr int64_t kWindowMin = Link::kWedgeWindowMs / 60'000;

#ifdef _WIN32
constexpr SetupNeeded kSetup = SetupNeeded::Driver;
#else
constexpr SetupNeeded kSetup = SetupNeeded::Access;
#endif

std::string words_of(const Adapter &a) {
  char ids[20];
  std::snprintf(ids, sizeof ids, " %04x:%04x", a.vid & 0xffff, a.pid & 0xffff);
  return a.key() + ids + (a.speed >= 4 ? " USB 3" : a.speed == 3 ? " USB 2" : "");
}

// An open that failed because another program has the adapter, by what wifi-sdr's session.cpp says then. Windows does
// not tell that beforehand (platform/adapters_win.cpp).
bool taken(const std::string &error) {
  for (const char *sign : {"busy", "BUSY", "permission denied", "ERROR_ACCESS"})
    if (error.find(sign) != std::string::npos) return true;
  return false;
}

void drop_old(std::deque<int64_t> &times, int64_t now) {
  while (!times.empty() && now - times.front() > Link::kWedgeWindowMs) times.pop_front();
}

bool is_in(const std::vector<Adapter> &all, const Adapter &a) {
  return std::any_of(all.begin(), all.end(), [&](const Adapter &x) { return x.key() == a.key() && x.speed == a.speed; });
}

bool has(const std::vector<std::string> &keys, const std::string &key) {
  return std::find(keys.begin(), keys.end(), key) != keys.end();
}

// The port as a hub numbers it: 9.2.3 at USB 2 and 4.2.3 at USB 3 are one, as only the computer's own number differs.
std::string on_the_hub(const std::string &port) {
  const size_t dot = port.find('.');
  return dot == port.npos ? port : port.substr(dot);
}

std::string in_window(size_t n) { return std::to_string(n) + " in " + std::to_string(kWindowMin) + " min"; }
}  // namespace

Link::Link(Engine &engine, const SystemPorts &system, SettingsStore &settings, Worker &worker, Events events)
    : _engine(engine), _system(system), _settings(settings), _worker(worker), _on(std::move(events)) {}

void Link::start() {
  if (_started) return;
  _started = true;
  _ended = false;
  list();
  _came.reset();  // (it was there before the app: whatever its driver is, it has it)
  connect();
}

// Quietly: nobody is listening any more.
void Link::stop() {
  if (!_started) {
    _ended = true;
    return;
  }
  _started = false;
  give_up();
  _status = {};
  _retry_at.reset();
  _worker.run("the end", [] {}, [this] { _ended = true; });
}

void Link::set(LinkStatus s) {
  if (!s.in_use && s.state != LinkState::Opening) _who.clear();  // (after another trouble it may be another program)
  if (s.state != LinkState::Setup) _setup_failed.clear();
  if (s.state == LinkState::Setup || s.state == LinkState::Failed) _drops = 0;  // (there is something else to say)
  // One status holds for an adapter that keeps dropping off, while it goes, comes, switches and is opened over and over.
  if (keeps_dropping() && s.state != LinkState::Running) {
    const LinkState meanwhile = s.state;
    s = LinkStatus{};
    s.state = LinkState::Waiting;
    s.meanwhile = meanwhile;
    s.message = tr(Txt::link_keeps_dropping);
  }
  if (s == _status) return;
  // the picture kept for a reopen waits for the reopened radio's first frame: none is coming once the reopen has ended
  // any other way (the open failed, the adapter was unplugged meanwhile)
  if (_holding && s.at() != LinkState::Reopening) {
    _holding = false;
    if (s.state != LinkState::Running) _engine.hold_picture(0);
  }
  _status = std::move(s);
  _on.changed();
}

// ---------------------------------------------------------------------------------------- who is on the bus
void Link::list() {
  const std::vector<Adapter> before = std::exchange(_adapters, _system.list_adapters());
  const int64_t t = now();
  _look_at = t + (_switch_deadline > 0 ? kSwitchLookMs : kLookMs);
  std::erase_if(_strays, [&](const Away &s) { return s.back.empty() && t - s.asked_at > kStrayMs; });
  const std::string choice = _settings.get().adapter;
  for (const Adapter &a : _adapters) {
    if (!is_in(before, a)) {
      _came = {a.key(), t};
      stray_back(a);
    }
    if (chosen(a)) _seen = choice;
  }
  if (std::any_of(_adapters.begin(), _adapters.end(), [&](const Adapter &a) { return a.key() == _last; }))
    _beside = others_than(_last);
  if (_away && !is_in(_adapters, _away->was)) _away->gone = true;
  _missing = _hand && std::none_of(_adapters.begin(), _adapters.end(),
                                   [&](const Adapter &a) { return a.key() == _hand->key(); });
  if (_adapters != before) _on.changed();
}

// The keys of those on the bus but this one.
std::vector<std::string> Link::others_than(const std::string &key) const {
  std::vector<std::string> others;
  for (const Adapter &x : _adapters)
    if (x.key() != key) others.push_back(x.key());
  return others;
}

// The adapter with this key is the one that was chosen, by either of the keys it is known to go by: the choice names both
// once they are known (Settings::adapter), and until then a switch seen in this run tells.
bool Link::chosen(const std::string &key) const {
  const std::string choice = _settings.get().adapter;
  const size_t bar = choice.find(kBoth);
  const auto named = [&](const std::string &k) {
    return k == choice.substr(0, bar) || (bar != choice.npos && k == choice.substr(bar + 1));
  };
  if (choice.empty()) return false;
  return named(key) || std::any_of(_moves.begin(), _moves.end(), [&](const auto &m) {
           return (named(m.first) && m.second == key) || (named(m.second) && m.first == key);
         });
}

// These are one adapter's two keys, by a switch seen in this run.
bool Link::one_port(const std::string &usb2, const std::string &usb3) const {
  return std::find(_moves.begin(), _moves.end(), std::pair(usb2, usb3)) != _moves.end();
}

// a is where another than s is known to have been, or to come back: that one had dropped off.
bool Link::anothers_place(const Adapter &a, const Away &s) const {
  if (one_port(s.was.key(), a.key())) return false;
  return a.key() == s.dropped ||
         std::any_of(_moves.begin(), _moves.end(), [&](const auto &m) { return m.second == a.key(); });
}

// a may be the one asked for USB 3, back on the bus: not one that was there beside it, nor itself, still about to leave.
bool Link::is_back(const Adapter &a) const {
  if (has(_away->others, a.key())) return false;
  // (nor one plugged in meanwhile: that comes up at USB 2, in a port of its own)
  if (a.speed < 4 && a.key() != _away->was.key()) return false;
  const bool as_it_was = a.key() == _away->was.key() && a.speed == _away->was.speed;
  return !as_it_was || _away->gone || now() >= _away->asked_at + kSwitchLookMs;
}

// ... but it is another one that is back: a stray, or one that had dropped off. (That is told by its place, and only for as
// long as the wait lasts: what is known of the places may be wrong.)
bool Link::is_another(const Adapter &a) const {
  if (std::any_of(_strays.begin(), _strays.end(), [&](const Away &s) { return s.back == a.key(); })) return true;
  return _switch_deadline > 0 && anothers_place(a, *_away);
}

// a has just come to the bus: it may be a stray that is back. With the adapter that is wanted now away as well, the two are
// told apart by the places they are known to go between, else by the port's number, which a hub gives the same at USB 2 and
// at USB 3, and else by which was asked first.
void Link::stray_back(const Adapter &a) {
  const auto likeness = [&](const Adapter &was) {
    if (was.key() == a.key() || one_port(was.key(), a.key())) return 2;
    return on_the_hub(was.port) == on_the_hub(a.port) ? 1 : 0;
  };
  Away *it = nullptr;
  for (Away &s : _strays) {
    if (!s.back.empty() || has(s.others, a.key()) || anothers_place(a, s)) continue;
    if (a.speed < 4 && a.key() != s.was.key()) continue;
    if (!it || likeness(s.was) > likeness(it->was)) it = &s;
  }
  if (!it) return;
  // (the one in hand may have left before the call that asked it for USB 3 is back)
  const Adapter *wanted = _away ? &_away->was : opening() && _hand->speed < 4 ? &*_hand : nullptr;
  if (wanted && likeness(*wanted) > likeness(it->was)) return;
  // (one that is still there, about to leave, cannot be back)
  if (wanted && likeness(*wanted) == likeness(it->was) && !is_in(_adapters, *wanted)) {
    _unsure = true;
    if (now() - it->asked_at > kSwitchWaitMs) return;  // not back in its time: the one that is due now goes first
  }
  learn({it->was.key(), a.key()});
  it->back = a.key();
}

// An adapter's two keys. (Not after a guess, as the second may be the other one's: until one is away alone.)
void Link::learn(const std::pair<std::string, std::string> &move) {
  if (_unsure && !_strays.empty()) return;
  if (move.first != move.second && !one_port(move.first, move.second)) _moves.push_back(move);
}

// Another is wanted now. It is still coming back, though, and is not to be taken for that one.
void Link::not_awaited() {
  if (_away) _strays.push_back(std::move(*_away));
  _away.reset();
}

// a is the adapter that dropped off last, back where it was. One that is at USB 2 again, by its other key, has been
// without power: a hub may have had too little for it while its radio started, but if that ran, it was pulled out.
bool Link::is_the_dropped(const Adapter &a) const {
  return a.key() == _last || (!_ran && one_port(a.key(), _last));
}

// The adapter that has just dropped off is about to be back: until then its place is kept from another that cannot be
// opened as it is, and would only have the set-up asked for. Not from one that was chosen, nor from one that has just come:
// that may be the same, in another port.
bool Link::keeps_its_place(const Adapter &other) const {
  if (_drops == 0 || (_back_by > 0 && now() >= _back_by)) return false;
  const bool just_came = _came && _came->first == other.key() && now() - _came->second <= kDropBackMs;
  return other.access != Adapter::Access::Ok && !is_the_dropped(other) && !chosen(other) && !just_came;
}

// The adapter to use, of those on the bus; null: none of them.
const Adapter *Link::find() const {
  const auto first = [&](auto &&is_it) -> const Adapter * {
    const auto a = std::find_if(_adapters.begin(), _adapters.end(), is_it);
    return a == _adapters.end() ? nullptr : &*a;
  };
  const std::string choice = _settings.get().adapter;
  if (_away) {  // (with none chosen, the first one that is back will do, whichever it is)
    const Adapter *a = first([&](const Adapter &x) { return is_back(x) && (choice.empty() || !is_another(x)); });
    if (a || _switch_deadline > 0) return a;
  }
  if (!choice.empty()) {
    if (const Adapter *a = first([&](const Adapter &x) { return chosen(x); })) return a;
    // One that is alone is taken whatever was chosen, as the system may number its buses otherwise at each start: unless
    // the one chosen has been there, and is away. And any, where it may be the one chosen after all.
    if (!_unsure && (_adapters.size() != 1 || _seen == choice)) return nullptr;
  }
  // (Windows lists one that another program has as free: only opening it told)
  const auto theirs = [&](const Adapter &x) { return x.key() == _theirs; };
  const auto free = [](const Adapter &x) { return x.access == Adapter::Access::Ok; };
  if (const Adapter *a = first([&](const Adapter &x) { return _theirs_first && theirs(x) && free(x); })) return a;
  if (const Adapter *a = first([&](const Adapter &x) { return x.key() == _last && !theirs(x); })) return a;
  if (const Adapter *a = first([&](const Adapter &x) { return free(x) && !theirs(x); })) return a;
  if (const Adapter *a = first([&](const Adapter &x) { return x.key() == _last; })) return a;
  return _adapters.empty() ? nullptr : &_adapters.front();
}

std::vector<AdapterChoice> Link::choices() const {
  std::vector<AdapterChoice> all;
  const std::string choice = _settings.get().adapter;
  for (const Adapter &a : _adapters) {
    const bool alike = std::count_if(_adapters.begin(), _adapters.end(),
                                     [&](const Adapter &x) { return x.port == a.port; }) > 1;  // (on two buses)
    all.push_back({chosen(a) ? choice : a.key(), tr(Txt::adapter_on_port, {"RTL8812BU", alike ? a.key() : a.port})});
  }
  return all;
}

bool Link::can_give_back() const {
  if (_given_back || _setting != Setting::No) return false;
  return _set_up_there.value_or(false) || std::any_of(_adapters.begin(), _adapters.end(), [](const Adapter &a) {
           return a.access == Adapter::Access::Ok;
         });
}

void Link::set_up_is_there(bool yes) {
  if (_set_up_there) return;  // (a set-up, or its undoing, has asked since)
  _set_up_there = yes;
  _on.changed();
}

void Link::bus_changed() {
  if (_started) look();
}

void Link::look() {
  const auto last = _came;
  const bool was_there = find();
  list();
  const bool came = _came != last;
  if (running()) return;  // (one that is gone gives no samples either: check() asks for both)
  if (opening()) {
    if (_missing) detached();
    return;
  }
  const bool waits = _status.state == LinkState::Waiting || _status.state == LinkState::Failed;
  if (!waits || _switch_deadline > 0 || came) connect();
  else if (was_there && !find()) detached();
}

void Link::turn() {
  if (!_started) return;
  const int64_t t = now();
  if (_say_open_at && t >= *_say_open_at) {
    _say_open_at.reset();
    if (opening()) set(LinkState::Opening);  // (it was not refused this time: its radio starts)
  }
  if (_slow_at && t >= *_slow_at) {
    // a bring-up cannot be interrupted from here, but pulling the plug ends it: say so if it drags on
    _slow_at.reset();
    if (opening()) {
      _drops = 0;  // (whatever it did before, it has not dropped off this time)
      set(_status.at() == LinkState::Reopening ? LinkState::Reopening : LinkState::Opening,
          tr(Txt::link_too_long) + " " + tr(Txt::link_replug));
    }
  }
  if (_back_by > 0 && t >= _back_by) {  // unplugged, then, unless the bus was slow to tell
    list();
    if (!find()) _drops = 0;
    connect();
    _back_by = 0;
  }
  if (_retry_at && t >= *_retry_at) {
    _retry_at.reset();
    try_again();
  }
  const bool overdue = _switch_deadline > 0 && t >= _switch_deadline;
  if (!running() && !opening() && (t >= _look_at || overdue)) look();
}

// ---------------------------------------------------------------------------------------- connecting
// (After list(), as all that come to open() by whatever way.)
void Link::connect() {
  if (_started && !opening() && !running() && _setting != Setting::Back) open(LinkState::Opening);
}

// ... after a trouble. If that was with the adapter taken in place of one that another program had, that one goes first: it
// may have been let go of.
void Link::try_again() {
  list();
  _theirs_first = !_status.in_use;
  connect();
  _theirs_first = false;
}

// The adapter that is there is brought up: as Opening, or as Reopening with the note that says why.
void Link::open(LinkState how, const std::string &note) {
  _retry_at.reset();
  const Adapter *there = find();
  const bool other = there && keeps_its_place(*there);
  if (!there || other) {
    // gone because it is coming back as a USB 3 device? then that is said until the deadline
    if (now() < _switch_deadline) return await_switch();
    _switch_requests = 0;  // unplugged: the next one found is asked for USB 3 afresh
    _given_back = false;
    if (std::exchange(_switch_deadline, 0) == 0) {
      if (_drops > 0 && _back_by == 0) _back_by = now() + (keeps_dropping() ? kKeepsDroppingBackMs : kDropBackMs);
      return set(LinkState::NoAdapter, _adapters.empty() || other ? "" : tr(Txt::status_other_adapter_detail));
    }
    there = find();  // (another there may take its place now)
    if (!there) return set(LinkState::Failed, tr(Txt::link_gone_after_switch));
  }
  const Adapter a = *there;
  came_back(a);
  _back_by = 0;
  // (another one has a clean slate, and what was said of the drops goes, though its driver may not be there yet)
  if (!is_the_dropped(a) && std::exchange(_drops, 0) >= kDropAdviceCount) set(LinkState::NoAdapter);
  if (!usable(a)) return;

  // (it is the one wanted again; and those that are back count as being there beside it from here on)
  std::erase_if(_strays, [&](const Away &s) { return s.was.key() == a.key() || !s.back.empty(); });
  _hand = a;
  _ran = false;
  const std::string before = std::exchange(_last, a.key());
  const int generation = ++*_generation;
  if (_theirs != a.key() && !_who.contains(a.key())) log("adapter " + words_of(a));
  if (_status.in_use) _say_open_at = now() + kRefusedMs;
  else set(how, note);
  _slow_at = now() + kSlowOpenMs;
  struct Landed {
    std::string asked, error;
    Away away;
  };
  const auto l = std::make_shared<Landed>();
  l->away.was = a;
  l->away.others = others_than(a.key());
  if (has(_beside, a.key())) l->away.dropped = before;
  _beside = l->away.others;
  _worker.run("open",
              [&engine = _engine, held = _held, current = _generation, generation, l, a,
               ask = _switch_requests < kMaxSwitchRequests] {
                if (*current != generation) return;  // given up before its turn came: it is not to touch the adapter
                if (ask) l->asked = engine.usb3_switch(a);
                if (l->asked.starts_with("requested") || *current != generation) return;
                *held = true;  // from here on the radio is to be closed again
                l->error = engine.open(a);
              },
              [this, l, generation, a, drops = _drops] {
                l->away.asked_at = now();
                // Unplugged meanwhile: the close queued behind it tidies up. But one that was asked for USB 3 has left
                // for that, and the bus may have said so before the call was back: it is waited for.
                const bool still_away = !_hand && _status.at() == LinkState::NoAdapter;
                const bool left = l->asked.starts_with("requested") && _started && _setting == Setting::No && still_away &&
                                  !_given_back;
                if (generation != *_generation && !left) {
                  // (nor is it away if it has been plugged in again by now, and is in hand)
                  if (l->asked.starts_with("requested") && !(_hand && _hand->key() == a.key())) _strays.push_back(l->away);
                  return;
                }
                _slow_at.reset();
                if (l->asked.starts_with("requested")) {
                  // it drops off the bus and comes back as SuperSpeed: another device to the system
                  _switch_requests++;
                  ++*_generation;
                  _hand.reset();
                  _drops = std::min(_drops, drops);  // (nor was its leaving a drop)
                  _back_by = 0;
                  l->away.gone = _missing || generation + 1 != *_generation;
                  _away = l->away;
                  _switch_deadline = now() + kSwitchWaitMs;
                  return await_switch();
                }
                _opened_at = now();
                // (Windows may refuse one that is about to drop off as well)
                if (taken(l->error) && !may_be_a_drop()) return in_use(a, l->error);
                if (!l->error.empty()) return fail_later(tr(Txt::link_no_start), l->error);
                // _failures is not forgotten yet: a radio that opens and then never streams is still failing
                _ran = true;
                if (_theirs == a.key()) _theirs.clear();
                _last_banks = -1;
                _moved_at = _checked_at = _opened_at;
                LinkStatus s;
                s.state = LinkState::Running;
                s.usb2 = !_engine.superspeed();
                set(s);
                if (running()) _on.radio_up();
              });
}

// The adapter a is there: if it was being waited for, it goes by another key now.
void Link::came_back(const Adapter &a) {
  const bool it = _away && is_back(a) && !is_another(a);  // (or another, in its place)
  _switch_deadline = 0;  // from here on, its going away is an unplugging like any other
  if (!_away) return;
  const std::pair<std::string, std::string> move{_away->was.key(), a.key()};
  if (!it) return not_awaited();
  const bool the_chosen = chosen(_away->was) || chosen(a);
  _away.reset();
  _last = move.second;
  if (move.first == move.second) return;
  learn(move);
  if (!the_chosen) return;
  keep_both(move);
  _seen = _settings.get().adapter;
}

// The choice names the adapter at both ends of the move from here on: at the app's next start it may be at either.
void Link::keep_both(const std::pair<std::string, std::string> &move) {
  const std::string both = move.first + kBoth + move.second, choice = _settings.get().adapter;
  if (choice == both) return;
  _settings.update([&](Settings &s) { s.adapter = both; });
  if (_seen == choice) _seen = both;
}

// Whether the app may open it. If not: what is said, and when it is looked at again.
bool Link::usable(const Adapter &a) {
  using Access = Adapter::Access;
  if (a.access == Access::Ok) {
    if (_given_back) set(LinkState::NoAdapter, _back_words);  // until it is asked for, or plugged in again
    return !_given_back;
  }
  _given_back = false;
  if (a.access == Access::Busy) {  // another program has it
    in_use(a);
    return false;
  }
  const bool just_came = _came && _came->first == a.key() && now() < _came->second + kSettleMs;
  const bool settling = now() < _settled_at;
  if (just_came || settling) _retry_at = now() + kSettleLookMs;
  if (just_came && !settling && _status.state != LinkState::Setup) return false;  // (what was said still stands)
  LinkStatus s;
  s.state = LinkState::Setup;
  s.setup = kSetup;
  if (kSetup == SetupNeeded::Access && a.access == Access::WrongDriver) s.message = tr(Txt::status_held_detail);
  if (!_setup_failed.empty()) s.message = _setup_failed;
  s.setting_up = _setting == Setting::Up || settling;
  set(s);
  return false;
}

void Link::await_switch() {
  set(LinkState::Switching);
  _look_at = now() + kSwitchLookMs;
}

// Close what there is, say what went wrong (in plain words, and the cause in the radio's), and try again shortly: soon
// the first time, then every kRetryMs, and less often once it keeps failing. It never gives up: the cause may be a
// loose plug.
void Link::fail_later(const std::string &message, const std::string &cause) {
  if (running() || !may_be_a_drop()) _drops = 0;  // (a radio that ran has another trouble, too)
  _failures++;
  log("link: " + message + (cause.empty() ? "" : " (" + cause + ")") + " (failure " + std::to_string(_failures) + ")");
  give_up();
  const bool persistent = _failures >= kPersistentFailures;
  set(LinkState::Waiting, persistent ? message + " " + tr(Txt::link_replug) : message, cause);
  _retry_at = now() + (_failures <= 1 ? kFirstRetryMs : persistent ? kSlowRetryMs : kRetryMs);
}

// Another program has it, by the system's list or by the open that was refused. That is no failure of the adapter's: it is
// tried again every kRetryMs for as long as it takes, under one status that does not change. Of two that are both in use, and
// are tried by turns, it goes on naming the first for as long as that one is there.
void Link::in_use(const Adapter &a, const std::string &cause) {
  const bool still = std::exchange(_theirs, a.key()) == a.key(), first = !_status.in_use;
  if (const Adapter *other = find(); still && first && other && other->key() != a.key()) {
    // try_again() asked for it again. The other, which is the one that fails, goes on, and so does what is said of that.
    give_up();
    return connect();
  }
  _failures = _drops = 0;
  Who &who = _who[a.key()];
  LinkStatus s = _status;
  const auto told_of = [&](const Adapter &x) { return x.key() == _told_of; };
  if (first || told_of(a) || std::none_of(_adapters.begin(), _adapters.end(), told_of)) {
    _told_of = a.key();
    if (now() >= who.until) who = {_system.who_has(a), now() + kWhoMs};
    const std::string &by = who.name;
    s = {};
    s.state = LinkState::Waiting;
    s.in_use = true;
    s.cause = cause;
    s.message = tr(by.empty() ? Txt::link_in_use : Txt::link_in_use_by, {by});
    if (s != _status) log("link: " + s.message + (cause.empty() ? "" : " (" + cause + ")"));
  }
  give_up();
  set(std::move(s));
  _retry_at = now() + (first ? kFirstRetryMs : kRetryMs);
}

// The same, but for what would only go wrong again: left until the adapter is plugged in again, or retry_now().
void Link::fail_for_good(const std::string &message, const std::string &cause) {
  log("link: " + message + " (" + cause + ") (not opened again)");
  give_up();
  set(LinkState::Failed, message, cause);
}

// Stop using the adapter in hand. (An open in flight is not waited for: the close is queued behind it. One that has not
// begun will not.)
void Link::give_up() {
  ++*_generation;
  _hand.reset();
  _missing = false;
  _slow_at.reset();
  _say_open_at.reset();
  _worker.run("close",
              [&engine = _engine, held = _held] {
                if (std::exchange(*held, false)) engine.close();
              },
              [] {});
}

// It is not on the bus any more: another there may take its place.
void Link::detached() {
  count_drop();
  give_up();
  _switch_requests = 0;
  _losses.clear();
  set(LinkState::NoAdapter);
  connect();
}

// It has gone from the bus: unplugged, or dropped off, as its being back soon will tell (kDropBackMs,
// kKeepsDroppingBackMs). Whatever failed before that is over.
void Link::count_drop() {
  const bool counts = just_opened();
  _drops = counts ? _drops + 1 : 0;
  _failures = 0;
  if (opening()) _opened_at = now();
  log("adapter detached" + (counts ? " while or soon after it was opened (" + std::to_string(_drops) + " in a row)" : ""));
}

void Link::retry_now() {
  if (!_started || opening() || running() || _switch_deadline > 0) return;
  _switch_requests = 0;
  _given_back = false;
  _who.clear();
  try_again();
}

void Link::picked() {
  if (!_started || _setting == Setting::Back) return;
  list();
  _told_of.clear();
  _unsure = false;  // (it is one of those that are there)
  for (const auto &m : _moves)
    if (_settings.get().adapter == m.first || _settings.get().adapter == m.second) keep_both(m);
  const std::string choice = _settings.get().adapter;
  if (_away && !choice.empty() && !chosen(_away->was)) {
    not_awaited();
    if (std::exchange(_switch_deadline, 0) > 0) set(LinkState::NoAdapter);
  } else if (_switch_deadline > 0) {
    return;
  } else if (_hand) {
    const Adapter *a = find();
    if (!a || a->key() == _hand->key()) return;  // (none: the one chosen is not there, and this one goes on)
    log("another adapter was chosen: " + a->key());
    give_up();
    set(LinkState::NoAdapter);
  }
  _failures = 0;
  _switch_requests = 0;
  connect();
}

// ---------------------------------------------------------------------------------------- set up, and given back
void Link::set_up() {
  if (!_started || _status.state != LinkState::Setup || _setting != Setting::No) return;
  _setting = Setting::Up;
  _setup_failed.clear();
  LinkStatus s = _status;
  s.setting_up = true;
  set(s);
  const Adapter *a = find();
  const auto why = std::make_shared<std::string>();
  const auto there = std::make_shared<bool>();
  log("setting up the adapter");
  _worker.run("set-up",
              [why, there, a = a ? std::optional(*a) : std::nullopt, set_up = _system.set_up_adapter,
               ask = _system.set_up_there] {
                *why = set_up(a ? &*a : nullptr);
                *there = ask();
              },
              [this, why, there] {
                _setting = Setting::No;
                _set_up_there = *there;
                log("set-up: " + (why->empty() ? "done" : *why));
                const std::string failed = why->empty() ? "" : tr(Txt::setup_failed, {*why});
                if (failed.empty()) _settled_at = now() + kSettleMs;
                if (!_started) return;
                _setup_failed = failed;
                look();
                if (!failed.empty() && _status.state != LinkState::Setup) _on.say(failed);  // (it has no card)
              });
}

void Link::give_back() {
  if (!_started || _setting != Setting::No) return;
  const Adapter *found = find();
  const std::optional<Adapter> a = _hand ? _hand : found ? std::optional(*found) : std::nullopt;
  _setting = Setting::Back;
  _retry_at.reset();
  not_awaited();
  _switch_deadline = _settled_at = 0;
  give_up();
  LinkStatus s;
  s.state = LinkState::Setup;
  s.setting_up = true;
  set(s);
  const auto back = std::make_shared<GivenBack>();
  const auto there = std::make_shared<bool>();
  log("giving the adapter back");
  _worker.run("giving back",
              [back, there, a, give_back = _system.give_adapter_back, ask = _system.set_up_there] {
                *back = give_back(a ? &*a : nullptr);
                *there = ask();
              },
              [this, back, there, plugged_in = !_adapters.empty()] {
                _setting = Setting::No;
                _set_up_there = *there;
                log("giving back: " + (back->failed.empty() ? "done" : back->failed) +
                    (back->restart ? ", but for a restart" : "") +
                    (back->others ? ", another program's driver is left" : ""));
                if (!_started) return;
                _given_back = back->failed.empty();
                set(LinkState::NoAdapter);
                list();
                // (plugged in meanwhile, or away for a moment as its driver changes: it is there all the same)
                _back_words = given_back_words(*back, plugged_in || !_adapters.empty());
                _on.say(_back_words);
                connect();
              });
}

// ---------------------------------------------------------------------------------------- watching over it
// A radio whose receiver has ended ("stopped", or "lost": the adapter no longer answers), one that has been closed under
// the app, or one that says it is streaming while no samples have arrived for kStallMs, is closed and reopened;
// Events::radio_up then tunes the channel again. Reopened after a wait, as a failure, but for the two cases that opening
// the adapter again is known to cure: those are reopened at once. And not at all on a USB 2 link too slow for video,
// which no reopen makes faster.
//
// The receiver's other states are not verdicts. It reads "closed" from the moment it is opened until its own thread
// first runs, and "error" for a fifth of a second before it tries a failed retune again: a poll that lands there must
// not take a healthy radio down. If it does stay there, no samples come, and the stall rule ends it.
void Link::check(const RadioStatus &st) {
  if (!running()) return;
  const int64_t t = now();
  if (t - _checked_at > 1500) _moved_at = t;  // nothing was polled for a while (the computer slept): the clock starts again
  _checked_at = t;
  const bool samples = st.banks != _last_banks;
  if (samples) {
    _last_banks = st.banks;
    _moved_at = t;
  }
  const bool lost = st.rx_state == "lost";
  if (lost || (_missing && !samples)) {  // unplugged? the bus says
    list();
    if (_missing) return detached();
  }
  using Stopped = RadioStatus::Stopped;
  if (st.stopped == Stopped::Wedged) return reopen_after_wedge(st);
  if (st.stopped == Stopped::Usb2TooSlow)
    return fail_for_good(tr(Txt::link_usb2_too_slow, {std::llround(st.usb2_mb_s)}), st.fault());
  // Back already, it was off the bus only for a moment: a drop like those during an open, and handled like them.
  if (lost && just_opened() && _came && _came->first == _hand->key() && _came->second > _opened_at) {
    count_drop();
    return reopen_at_once(tr(Txt::link_not_answering));
  }
  if (lost && reopen_after_loss(st)) return;
  if (lost) return fail_later(tr(Txt::link_not_answering), st.fault());
  if (st.stopped) return fail_later(tr(Txt::link_radio_stopped), st.fault());
  if (!st.open) return fail_later(tr(Txt::link_radio_stopped), "closed under the app");  // nothing will come
  if (t - _moved_at > kStallMs)
    return fail_later(tr(Txt::link_no_data), "no samples for " + std::to_string(kStallMs / 1000) + " s");
  if (t - _opened_at <= kHealthyMs) return;
  _failures = _drops = 0;  // it has run well for a while: a clean slate
  _theirs.clear();
}

// The chip's USB data path has wedged (wifi-sdr's C2H wedge): on some USB 3 ports it happens every few seconds to
// minutes, and only opening the adapter again brings it back. That takes about three seconds, so it is done at once: not
// as a failure (no wait, nothing counted towards slower retries), and quietly. When it keeps happening, the message says
// what to try.
void Link::reopen_after_wedge(const RadioStatus &st) {
  _drops = 0;  // (it has got through, and this is another trouble)
  _wedges.push_back(now());
  drop_old(_wedges, now());
  const size_t n = _wedges.size();
  log("link: the USB data path wedged (" + in_window(n) + "): opening the adapter again at once; " + st.rx_error);
  reopen_at_once(n >= kWedgeAdviceCount ? tr(Plural::link_froze_often, static_cast<long long>(n), {n, kWindowMin})
                                        : tr(Txt::link_froze));
}

// The receiver says the adapter is lost (after a stream fault the chip gave it no answer for half a second) while the bus
// still lists it: not an unplugging, but a chip that stopped answering for a moment. Opening it again is the cure, as
// after a wedge, and is done the same way.
//
// False, for the caller to handle as a failure: it has dropped out kLossReopens times within kWedgeWindowMs already. An
// adapter that keeps doing that has a bad plug or cable, and is not opened at full speed for ever: it gets the advice
// and the waits of one that keeps failing.
bool Link::reopen_after_loss(const RadioStatus &st) {
  drop_old(_losses, now());
  if (_losses.size() >= kLossReopens) {
    // (said here: the failure's own line, which follows, then counts kPersistentFailures with none before it)
    log("link: the adapter stopped answering while still plugged in, after " + std::to_string(_losses.size()) +
        " reopens at once in " + std::to_string(kWindowMin) + " min: now handled as a failure, of a radio that keeps failing");
    _failures = std::max(_failures, kPersistentFailures - 1);  // the next failure is one of a radio that keeps failing
    return false;
  }
  _drops = 0;  // (the bus saw nothing)
  _losses.push_back(now());
  log("link: the adapter stopped answering while still plugged in (" + in_window(_losses.size()) +
      "): opening the adapter again at once; " + st.fault());
  reopen_at_once(tr(Txt::link_not_answering));
  return true;
}

// Open the adapter again with no wait, as Reopening with the note. The last picture stays on screen, dimmed, until the
// reopened radio's first frame, or until the reopen ends without one (set()).
void Link::reopen_at_once(const std::string &note) {
  _engine.hold_picture(kHoldPictureMs);
  _holding = true;
  give_up();
  list();
  open(LinkState::Reopening, note);
  if (running()) set(LinkState::Waiting, note);  // (its driver is not back yet: usable() has it looked at again)
}

}  // namespace kp::desk
