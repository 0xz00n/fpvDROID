// fpvDROID desktop: the session's rules. See session_core.h.
#include "session_core.h"

#include <algorithm>
#include <cmath>
#include <utility>

#include "status_words.h"
#include "text.h"

namespace kp::desk {

SessionCore::SessionCore(Engine &engine, Recorder &recorder, SettingsStore &settings, const SystemPorts &system,
                         Workers workers, std::function<void(std::function<void()>)> post, std::function<void()> changed,
                         Build build)
    : _engine(engine), _settings(settings), _system(system), _workers(workers), _changed(std::move(changed)),
      _link(engine, system, settings, workers.usb,
            {[this] { link_changed(); }, [this] { radio_up(); }, [this](const std::string &s) { say(s); }}),
      _dvr(engine, recorder, settings, system, workers.files, workers.asks, std::move(post),
           [this](const std::string &s) { say(s); }),
      _update(engine, settings, system, workers.asks, std::move(build)),
      _dev(std::make_unique<DevTools>(engine, settings, system, workers.files, workers.asks,
                                      [this](const std::string &s) { say(s); })),
      _check(std::make_unique<UsbCheck>(engine, settings, system, workers.files, [this] { return _link.status(); },
                                        [this] { test_over(); })),
      _keeping_up([&engine](const std::string &s) { engine.log(s); }),
      _state(std::make_shared<const AppState>()) {}

SessionCore::~SessionCore() = default;

void SessionCore::start() {
  _engine.log("start, fpvDROID " + app_version() + " " + app_commit() + ", " + _system.system_line());
  _engine.set_picture(_settings.get());
  _engine.set_signal(_settings.get());
  show_view();
  show_channel();
  _link.start();
  // the clips are counted once the system has said where they are: it may take its time over that, and the adapter is
  // not to wait for it
  const auto videos = std::make_shared<std::string>();
  _workers.asks.run("videos folder", [videos, ask = _system.videos_folder] { *videos = ask(); },
                    [this, videos] {
                      _dvr.videos_folder_is(*videos);
                      if (!_stopping) _dvr.count();
                    });
  const auto there = std::make_shared<bool>();
  _workers.asks.run("set-up there", [there, ask = _system.set_up_there] { *there = ask(); },
                    [this, there] {
                      if (!_stopping) _link.set_up_is_there(*there);
                    });
  _dvr.find_encoder();
  _dev->finish_left();
  _update.start();
  _soon = true;
}

void SessionCore::stop() {
  if (_stopping) return;
  _stopping = true;
  _dvr.stop();
  _check.reset();
  _dev.reset();
  _link.stop();
  _mode.reset();
  if (std::exchange(_screen_until, {})) _system.keep_screen_on(false);
  _workers.files.run("the end", [] {}, [this] { _files_done = true; });
}

int64_t SessionCore::turn_at() const {
  if (_stopping) return now() + kPollMs;
  return _soon ? std::min(_look_at, _looked_at + kSoonestMs) : _look_at;
}

void SessionCore::turn() {
  if (_stopping) {
    _ended = _link.ended() && !_dvr.uses_recorder() && _files_done;
    return;
  }
  _link.turn();
  _update.turn();
  if (now() >= turn_at()) look();
}

std::shared_ptr<const AppState> SessionCore::state() const {
  const std::lock_guard l(_m);
  return _state;
}

void SessionCore::say(const std::string &notice) {
  if (notice.empty()) return;
  _notices.push_back(notice);
  if (_notices.size() > kNotices) _notices.erase(_notices.begin());
  _notice_seq++;
}

// ---------------------------------------------------------------------------------------- settings -> the engine
// Where there is no picture, the screen's card names the chosen channel ("R8"; a frequency off every channel by its MHz),
// or says NO SIGNAL when none has been chosen yet.
void SessionCore::show_channel() {
  const Settings s = _settings.get();
  std::string name;
  if (s.channel_mhz > 0) {
    const auto on = channel_at(s.channel_mhz);
    name = on ? on->name() : std::to_string(s.channel_mhz);
    if (s.hdzero) name = tr(Txt::system_hdzero) + " " + name;
  }
  _engine.set_card_label(name);
}

// Given when it is another than the last. So this is also asked at every look, for what changes the view from outside the
// View tab: an HDZero VTX said its shape, or the channel's system changed.
void SessionCore::show_view() {
  const Settings s = _settings.get();
  if (const View v{s.aspect(), s.fit, s.scale}; v != _view) {
    _engine.set_view(s);
    _view = v;
  }
}

// The channel a frequency is on, the chosen band's if two share it; none: on none (a transmitter off every channel).
std::optional<Channel> SessionCore::channel_at(double mhz) const {
  return nearest_channel(mhz, _settings.get().band, kSameChannelMhz);
}

// The frequency for the chosen channel: where a scan measured its transmitter, if it found one, else the nominal one.
double SessionCore::channel_hz() const {
  const Settings s = _settings.get();
  if (s.channel_mhz <= 0) return 0;
  const Found *best = nullptr;
  for (const Found &f : _found)
    if (f.hdz == s.hdzero && std::abs(f.mhz - s.channel_mhz) < kSameChannelMhz && (!best || f.snr_db > best->snr_db))
      best = &f;
  return (best ? best->mhz : s.channel_mhz) * 1e6;
}

// ---------------------------------------------------------------------------------------- what the radio does
// The chosen channel. fresh: another one, or anew; else the same again, for a setting that only takes effect so.
void SessionCore::watch(bool fresh) {
  if (!radio_free()) return;
  const double hz = channel_hz();
  if (hz <= 0) return;
  _dvr.tuned(fresh);
  _nothing_found = false;
  _usb_stops.begin();
  _engine.watch(hz, fresh, _settings.get().hdzero);
  _mode = Mode::Watch;
}

// The Spectrum tab's sweep, over the span of the channels it shows.
void SessionCore::start_sweep() {
  if (!radio_free()) return;
  const Span span = plan_of(_settings.get()).span;
  _engine.sweep(span.lo * 1e6, span.hi * 1e6);
  _mode = Mode::Sweep;
}

// The sweep that is wanted begins (a scan under way keeps the radio until it ends, and then hands over: radio_state()),
// and one no longer wanted gives way to the channel.
void SessionCore::sync_sweep() {
  if (!_sweep_on) {
    if (_mode == Mode::Sweep) resume();
  } else if (_mode != Mode::Scan && _mode != Mode::Sweep) {
    start_sweep();
  }
}

// The radio does what is wanted of it now: the Spectrum tab's sweep, else the chosen channel; with none chosen, a scan to
// find one when first_run (the radio has just come up), else nothing.
void SessionCore::resume(bool first_run) {
  if (!radio_free()) return;
  if (_sweep_on) {
    start_sweep();
  } else if (_settings.get().channel_mhz > 0) {
    watch(true);
  } else if (first_run) {
    scan();
  } else if (_mode != Mode::Idle) {
    _engine.idle();
    _mode = Mode::Idle;
  }
}

// The radio is on mhz by its own choice (after a scan): the picker and the saved channel follow.
void SessionCore::adopt(double mhz, bool hdzero) {
  if (!std::isfinite(mhz) || mhz <= 0) return;
  // a transmitter further than kSameChannelMhz from a channel is not on it: it is kept by its own frequency
  const auto ch = channel_at(mhz);
  const Settings s = _settings.get();
  const int to = ch ? ch->mhz : static_cast<int>(std::lround(mhz));
  if (to == s.channel_mhz && (!ch || ch->band == s.band) && hdzero == s.hdzero) return;
  _settings.update([&](Settings &set) { choose(set, ch, mhz, hdzero); });
  show_channel();
}

// ---------------------------------------------------------------------------------------- the link's word
void SessionCore::link_changed() {
  _soon = true;
  const bool only_the_list = _link.status() == _link_was;  // (another adapter has come or gone)
  _link_was = _link.status();
  if (_link.status().at() == LinkState::NoAdapter) _usb_loss.clear();  // (it may be put into a better port)
  if (_link.running() || _stopping || only_the_list) return;
  _mode.reset();
  _check->link_changed();
}

void SessionCore::radio_up() {
  _engine.set_picture(_settings.get());
  _engine.set_signal(_settings.get());
  _keeping_up.radio_up();
  if (testing()) _check->radio_up();
  else resume(true);
}

// The USB check has done with the radio.
void SessionCore::test_over() {
  _engine.set_signal(_settings.get());
  resume(true);
}

// ---------------------------------------------------------------------------------------- the menu's
void SessionCore::tune() {
  _sweep_on = false;  // a channel picked on the Spectrum tab: the picture it was looking for
  show_channel();
  watch(true);
  sync_sweep();  // (with no channel yet the sweep ends all the same)
}

void SessionCore::scan() {
  if (!radio_free()) return;
  _nothing_found = false;
  _scanned_at = now();
  _found.clear();  // what earlier scans saw is history: this one starts from nothing
  _engine.scan(channel_hz(), _settings.get().hdzero);
  _mode = Mode::Scan;
}

void SessionCore::record() { _dvr.toggle(_mode == Mode::Watch); }
void SessionCore::view() { show_view(); }
void SessionCore::picture() { _engine.set_picture(_settings.get()); }

void SessionCore::signal() {
  if (_engine.set_signal(_settings.get()) && _mode == Mode::Watch) watch(false);
}

void SessionCore::sweep(bool on) {
  _sweep_on = on;
  sync_sweep();
}

void SessionCore::spectrum_span() {
  if (_mode == Mode::Sweep) start_sweep();  // the sweep moves to the new span
}

void SessionCore::spectrum_shown(bool on) {
  _spectrum_shown = on;
  if (!on) sweep(false);
}

void SessionCore::count_clips() {
  if (_dvr.videos_folder_known()) _dvr.count();  // (else they are about to be: start())
}
void SessionCore::open_clips_folder() { _dvr.open_folder(); }

void SessionCore::capture(double seconds, bool again) {
  if (_dev && !testing()) _dev->start_capture(seconds, again);
}
void SessionCore::stop_capture() {
  if (_dev) _dev->stop_capture();
}
void SessionCore::save_logs() {
  if (_dev) _dev->save_logs();
}

void SessionCore::usb_check() {
  if (!_check) return;
  if (_check->running()) _check->stop();
  else if (!_dev->state().capturing()) _check->start();
}

void SessionCore::open_dev_folder() {
  const auto opened = std::make_shared<std::pair<bool, std::string>>();
  _workers.asks.run("developer files",
                    [opened, system = _system] {
                      opened->second = dev_folder(system);
                      opened->first = !opened->second.empty() && system.open_folder(opened->second);
                      if (opened->second.empty()) opened->second = system.downloads_folder();
                    },
                    [this, opened] {
                      if (!opened->first) say(tr(Txt::dev_no_folder_app, {opened->second}));
                    });
}

void SessionCore::status_action() {
  if (_link.status().state == LinkState::Setup) _link.set_up();
  else _link.retry_now();
}
void SessionCore::set_up_adapter() { _link.set_up(); }
void SessionCore::give_adapter_back() { _link.give_back(); }
void SessionCore::pick_adapter() { _link.picked(); }

void SessionCore::open_update() {
  _update.open([this] { say(tr(Txt::update_no_browser, {kReleases})); });
}
void SessionCore::skip_update() { _update.skip(); }

// ---------------------------------------------------------------------------------------- the look at it all
void SessionCore::look() {
  _soon = false;
  _looked_at = now();
  _look_at = _looked_at + kPollMs;
  if (!_link.running()) _check->poll();
  AppState a = _link.running() ? radio_state() : link_words(_link.status());
  if (!_link.running()) a.tunes_beside = _settings.get().tunes_beside();
  _dvr.update(a.video_std, _mode == Mode::Watch);
  _dev->poll();  // whatever the adapter is doing: a capture is cut short by its closing
  show_view();   // the picture's shape, as the status just said it, on the system picked
  if (_link.running() && _spectrum_shown) {
    const Span span = plan_of(_settings.get()).span;
    a.spectrum = _engine.spectrum(span.lo * 1e6, span.hi * 1e6);
  }
  a.usb_stop = _usb_stop;
  a.record = _dvr.state();
  a.clips = _dvr.clips();
  a.encoder = _dvr.encoder();
  a.dev = _dev->state();
  a.usb_check = _check->state();
  a.adapters = _link.choices();
  a.can_give_back = _link.can_give_back();
  a.notices = _notices;
  a.notice_seq = _notice_seq;
  a.update = _update.version();
  keep_screen(a);
  publish(std::move(a));
}

void SessionCore::keep_screen(const AppState &a) {
  const bool was_on = _screen_until.has_value();
  if (a.locked || _dvr.making()) _screen_until = now() + kScreenOnMs;
  else if (was_on && now() >= *_screen_until) _screen_until.reset();
  if (_screen_until.has_value() != was_on) _system.keep_screen_on(!was_on);
}

void SessionCore::publish(AppState a) {
  if (a == *_state) return;  // (only this thread writes it)
  {
    auto next = std::make_shared<const AppState>(std::move(a));
    const std::lock_guard l(_m);
    _state.swap(next);
  }
  if (_changed) _changed();
}

AppState SessionCore::radio_state() {
  const RadioStatus st = _engine.status();
  _check->note(st);
  _link.check(st);
  if (!_link.running()) return link_words(_link.status());
  const auto before = _mode;
  _mode = st.mode;  // what the radio says it is doing; it may move on below (the end of a check tunes)
  const int64_t t = now();

  // What the menu shows as found is what the last scan saw (a transmitter that has since landed is not "found", and its
  // old frequency is no guide to tuning). The radio lists only its last scan's too, but it empties the list when its own
  // thread takes a scan up, and before this run's first scan the list may be one from before.
  _found.clear();
  if (_scanned_at)
    for (const RadioStatus::Pilot &p : st.pilots)
      if (p.found.mhz > 0 && p.age_s * 1000 <= t - *_scanned_at + 1500) _found.push_back(p.found);
  // a scan has just ended: it left the radio on the channel it judged best, and the picker follows; a sweep the Spectrum
  // tab was waiting for starts now
  if (before == Mode::Scan && st.mode != Mode::Scan) {
    _nothing_found = _found.empty();
    if (st.mode == Mode::Watch) adopt(st.watch_hz / 1e6, st.hdzero);
    if (_sweep_on) start_sweep();
  }
  _check->poll();
  if (testing()) _mode = Mode::Test;  // (the next rate's may have begun just now)
  const bool watching = _mode == Mode::Watch, locked = watching && st.video.locked;
  if (locked) {
    _nothing_found = false;  // there is a picture after all: what the scan missed no longer matters
    // an HDZero VTX says what shape its picture is: kept for its next watch too, and the view follows (look())
    if (st.video.wide && *st.video.wide != _settings.get().hdz_wide)
      _settings.update([&](Settings &s) { s.hdz_wide = *st.video.wide; });
  }
  const bool behind = _keeping_up.update(st, watching, t);
  if (watching) ask_who_is_busy(behind, st.load);
  if (!behind) _busy_said.clear();

  const double watch_mhz = st.watch_hz / 1e6;
  const auto on = channel_at(watch_mhz);
  const std::string name = on ? on->name() : "";
  AppState a;
  a.radio_ready = !testing();
  a.locked = locked;
  a.scanning = _mode == Mode::Scan;
  a.scan_step = st.scan_step;
  a.scan_steps = st.scan_steps;
  a.found = _found;
  a.scan_found_nothing = _nothing_found;
  a.sweeping = _mode == Mode::Sweep;
  a.tunes_beside = st.tunes_beside;
  if (locked) a.video_std = st.video.video_std;
  // (on USB 2 with what that leaves out, and how to get USB 3)
  a.stats = (st.usb3 ? "" : tr(Txt::usb2_advice) + "\n") + figures_words(st, locked ? _engine.latency() : PictureDelay{});
  if (watching) {
    // its frequency: the channel's own, else the one chosen (the radio may be tuned to where a scan measured it)
    const int chosen = _settings.get().channel_mhz;
    a.info = _figures.update(st, name, on ? on->mhz : chosen > 0 ? chosen : static_cast<int>(std::lround(watch_mhz)), t);
    a.info->usb_loses = _usb_loss.update(st, st.hdzero || _settings.get().sample_rate != RateChoice::Auto, behind, t);
    if (const auto stop = _usb_stops.update(st, t)) {
      _usb_stop = usb_stop_words(stop->ms, t - stop->at_ms);
      _engine.log(_usb_stop + ", restarts " + std::to_string(stop->restarts));
    }
  } else {
    _usb_loss.clear();
    _usb_stops.begin();
    _figures.clear();  // (what a scan or a sweep counts on its way is no measure of a channel)
  }

  const auto say = [&](Tone tone, std::string headline, std::string detail) {
    a.tone = tone;
    a.headline = std::move(headline);
    a.detail = std::move(detail);
  };
  switch (_mode.value_or(Mode::Idle)) {
    case Mode::Scan: say(Tone::Busy, tr(Txt::status_scanning), tr(Txt::status_scanning_detail)); break;
    case Mode::Sweep: say(Tone::Busy, tr(Txt::status_sweeping), tr(Txt::status_sweeping_detail)); break;
    case Mode::Test:
      say(Tone::Busy, tr(Txt::status_usb_test),
          st.test ? tr(Txt::status_usb_test_detail, {st.test->rate_msps, std::floor(st.test->seconds), st.test->banks,
                                                     st.test->expected, st.test->seq_gaps, st.test->restarts})
                  : tr(Txt::status_starting));
      break;
    case Mode::Watch: words_of_watch(a, st, channel_words(name, watch_mhz, st.hdzero), behind); break;
    case Mode::Idle: {
      const Settings s = _settings.get();
      if (s.hdzero && s.channel_mhz > 0 && !st.usb3) {  // the radio waits, with nothing to watch there
        const auto ch = channel_at(s.channel_mhz);
        say(Tone::Warn, channel_words(ch ? ch->name() : "", s.channel_mhz, true), tr(Txt::hdzero_needs_usb3));
      } else {
        say(Tone::Idle, tr(Txt::status_ready),
            tr(_nothing_found ? Txt::status_ready_nothing_found : Txt::status_ready_detail));
      }
      break;
    }
  }
  return a;
}

// Which other program keeps the processor busy, while the message that the computer can't keep up is on the screen, or may be
// soon. The answer takes some 10 ms, and comes in a turn of its own.
void SessionCore::ask_who_is_busy(bool behind, double load) {
  const BusyProgram::Ask what = _busy.due(BusyProgram::wanted(behind, load), now());
  if (what == BusyProgram::Ask::Nothing) return;
  const auto use = std::make_shared<ProcessorUse>();
  _workers.asks.run("processor use",
                    [use, ask = _system.processor_use, answer = what == BusyProgram::Ask::Answer] { *use = ask(answer); },
                    [this, use] { _busy.said(*use, now()); });
}

// A watch on the status line. What is wrong is said again on the Signal tab, over its figures: a narrow window may cut
// the status line short.
void SessionCore::words_of_watch(AppState &a, const RadioStatus &st, const std::string &channel, bool behind) {
  a.headline = channel;
  a.tone = Tone::Busy;
  if (!st.undecoded_mode.empty()) {
    // the VTX says it is in a mode the decoder does not take: no picture will come, whatever else is so
    a.tone = Tone::Warn;
    a.detail = tr(Txt::undecoded_mode_advice, {st.undecoded_mode});
    a.stats = a.detail + "\n" + a.stats;
  } else if (behind) {
    const OverloadWords w = overload_words(st, _settings.get(), _keeping_up.demod_filled(), _busy.named());
    // (a program's name is in the log only where the screen has had it, in the same words)
    if (_busy.named() && w.status != _busy_said) _engine.log(_busy_said = w.status);
    a.tone = Tone::Warn;
    a.detail = w.status;
    a.stats = w.signal_tab + "\n" + a.stats;
  } else if (a.locked) {
    a.tone = Tone::Live;
    a.detail = picture_words(st.video, st.snr_db, !st.usb3);
  } else {
    a.detail = tr(_nothing_found ? Txt::status_still_looking : Txt::status_looking);
  }
  // under the picture's own words, whose tone stays: so it is never shown over a live picture
  if (st.undecoded_mode.empty() && a.info && a.info->usb_loses) a.detail += "\n" + tr(Txt::status_usb_loses);
}

}  // namespace kp::desk
