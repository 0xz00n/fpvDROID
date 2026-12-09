// fpvDROID radio: the Radio's HDZero half, on the DSP thread: an HDZero watch's start, its banks to its decoder
// (hdz_watch.h) and its gain (gain_control.h, hdz_gain.h); and the scan's last part, a step on each of HDZero's
// channels worth a try (hdz_scan.h). What the two systems' watches share (the bank's test, a restarted stream, the
// gain's write, the debug recording, the lost blocks) is radio.cpp's.
#include <cmath>
#include <memory>
#include <mutex>
#include <optional>
#include <utility>
#include <vector>

#include "log.h"
#include "radio.h"

namespace kp {

// An HDZero watch begins: always at 40 MS/s, with nothing of analog's fallback (its lost blocks are measured for
// late_busy alone). Its decoder comes with its first bank, in the band of the scan's pilot on that channel if there is
// one, else the band watched last; a watch in the wrong band shows it (HdzWatch::band) and is made again.
void Radio::begin_watch_hdz(double hz) {
  {
    std::lock_guard<std::mutex> l(_m);
    for (const Pilot &p : _pilots.list())
      if (p.kind == Kind::Hdz && std::fabs(p.mhz - hz / 1e6) < Pilots::kSameMhz) _hdz_band = p.band;
  }
  KP_LOGI("radio: watch %.3f MHz, HDZero%s", hz / 1e6, _hdz_band == hdz::Band::Narrow ? " (narrow band)" : "");
  _fb.watch_started(now_ms(), /*may_fall_back=*/false);
  _gain.hdz_watch_started(_gain_max);
  tune(hz, 1, true, Kind::Hdz);
}

// One bank of an HDZero watch, to its decoder (hdz_watch.h): made here for the watch's first bank, and again when
// the antennas asked for change (another front end: it locks within a frame or two).
void Radio::handle_watch_hdz(Bank &b) {
  double req;
  {
    std::lock_guard<std::mutex> l(_m);
    req = _req_hz;
  }
  if (!b.tuned_to(req, kFs)) return;
  const Diversity asked = _diversity.load(), div = _paths >= 2 ? asked : Diversity::Off;
  if (!_hdz || _hdz->setup().shift_hz != b.shift_hz || _hdz->setup().antennas != div || _hdz->setup().band != _hdz_band) {
    end_hdz();
    if (div != asked) KP_LOGW("radio: HDZero on one antenna (the adapter has one path)");
    KP_LOGI("radio: HDZero, carrier at %+.3f MHz of the centre %.1f MHz, %s%s", b.shift_hz / 1e6, b.centre_hz / 1e6,
            div == Diversity::Combine ? "two antennas, combined"
            : div == Diversity::Best  ? "two antennas, the better one at a time"
                                      : "one antenna",
            _hdz_band == hdz::Band::Narrow ? ", narrow band" : "");
    auto made = std::make_unique<HdzWatch>(HdzWatch::Setup{b.shift_hz, div, _fast_cores.load(), _hdz_band},
                                           _hdz_settings, _gate.sink());
    std::lock_guard<std::mutex> l(_m);
    _hdz = std::move(made);
  } else if (b.gen != _watch_gen) {
    stream_restarted(b, now_ms());
  }
  _watch_gen = b.gen;
  if (_rec.wanted()) {  // the debug recording has the samples in its own form: unpacked for it alone
    unpack(b, kPathA, _iq);
    _iqb_fresh = false;
    record_bank(b);
  }
  if (const std::optional<double> level = _hdz->bank(b.data, b.t_sampled)) hdz_gain(*level);
  if (const hdz::Band band = _hdz->band(); band != _hdz->setup().band) {  // the VTX is in the other band: made again
    KP_LOGI("radio: HDZero in the %s band", hdz::band_name(band));
    _hdz_band = band;
  }
  blocks_lost(b, now_ms());  // what the stream lost while the phone was busy, for late_busy
}

// The HDZero watch's level, another stretch on: the gain follows it while it is left to the app (GainControl,
// hdz_gain.h).
void Radio::hdz_gain(double level) {
  const double before = _gain.asked_db();
  if (!_gain.hdz_level(level)) return;
  const double db = write_watch_gain();
  KP_LOGI("radio: HDZero gain %.0f -> %.0f dB (level %.0f)", before, db, level);
}

// The HDZero watch that was on, if one was, is over: its decoder goes, and its threads with it. Out of the status's
// sight first (the threads take a moment to end), with what it lost kept for the status's count.
void Radio::end_hdz() {
  std::unique_ptr<HdzWatch> over;
  std::lock_guard<std::mutex> l(_m);
  if (_hdz) _hdz_lost += _hdz->lost();
  over = std::move(_hdz);
}

// The scan's last part: a step on each HDZero channel the analog plan saw something wide on (hdz_scan.h).
// False: none.
bool Radio::start_hdz_steps() {
  {
    std::lock_guard<std::mutex> l(_m);
    _hdz_try = hdz_tries(_band.band());
    _scan_analog_n = _steps.size();
    if (_mode_epoch == _epoch_seen) {
      _step = _scan_analog_n;
      _plan_n = _scan_analog_n + _hdz_try.size();
    }
  }
  KP_LOGI("scan: HDZero, %zu of %zu channels to try", _hdz_try.size(), kHdzChannels.size());
  if (_hdz_try.empty()) return false;
  std::vector<double> plan;
  for (const HdzTry &t : _hdz_try) plan.push_back(t.ch.hz);
  _steps.start(std::move(plan), static_cast<size_t>(kHdzCapture * kFs));
  tune(_steps.hz(), 1);
  return true;
}

// A bank for the HDZero channel under way: once its capture is whole, the next channel's retune, and this one's try.
void Radio::handle_scan_hdz(Bank &b) {
  if (_steps.done() || !capture_step(b)) return;
  const HdzTry tried = _hdz_try[_steps.at()];
  const double centre = _steps.centre_hz();
  const std::vector<cf> x = _steps.iq();
  next_step();  // the chip settles on the next channel while this one is tried
  const std::optional<Pilot> found = try_hdz(tried, x, centre, now_ms());
  bool current;
  {
    std::lock_guard<std::mutex> l(_m);
    current = _mode_epoch == _epoch_seen;  // (as in scan_step_done)
    if (current) _step = _scan_analog_n + _steps.at();
    if (found) _pilots.add({*found}, _resume_hz / 1e6);
  }
  if (_steps.done() && current) finish_scan();
}

}  // namespace kp
