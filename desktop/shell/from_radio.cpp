// fpvDROID desktop: the radio's figures in the app's terms. See from_radio.h.
#include "from_radio.h"

#include <algorithm>
#include <cmath>
#include <limits>
#include <string_view>

#include "app/channels.h"

namespace kp::desk {

namespace {
// (a figure that could not be worked out is a nan or an inf there)
double number(double v) { return std::isfinite(v) ? v : 0; }
std::optional<double> number(const std::optional<double> &v) { return v ? std::optional(number(*v)) : std::nullopt; }
int64_t count(uint64_t n) { return static_cast<int64_t>(n); }

RadioStatus::Mode mode_of(Radio::Mode m) {
  using Mode = RadioStatus::Mode;
  switch (m) {
    case Radio::Mode::Idle: break;
    case Radio::Mode::Scan: return Mode::Scan;
    case Radio::Mode::Watch: return Mode::Watch;
    case Radio::Mode::Test: return Mode::Test;
    case Radio::Mode::Sweep: return Mode::Sweep;
  }
  return Mode::Idle;
}

std::optional<RadioStatus::Stopped> stopped_by(Radio::Stopped s) {
  using Stopped = RadioStatus::Stopped;
  switch (s) {
    case Radio::Stopped::No: break;
    case Radio::Stopped::Wedged: return Stopped::Wedged;
    case Radio::Stopped::Usb2TooSlow: return Stopped::Usb2TooSlow;
    case Radio::Stopped::Other: return Stopped::Other;
  }
  return std::nullopt;
}

RadioStatus::Video video_of(const AnalogWatch::Status &s) {
  RadioStatus::Video v;
  v.locked = s.video.picture();
  v.lock = number(s.video.lock_recent);
  v.std = s.video.std_name;
  v.video_std = video_std_named(v.std);
  v.rate = number(s.video.std_field_hz);
  v.colour = s.video.colour;
  v.fps = number(s.fps);
  return v;
}
RadioStatus::Video video_of(const HdzWatch::Status &s) {
  RadioStatus::Video v;
  v.locked = s.picture();
  v.lock = v.locked ? 1 : 0;
  v.std = s.std_name();
  v.video_std = video_std_named(v.std);
  v.rate = s.rate();
  v.colour = true;
  v.fps = number(s.fps);
  if (v.locked && s.aspect) v.wide = std::string_view(s.aspect) == "16:9";
  return v;
}

// None: antenna A alone, an adapter with one path.
std::optional<RadioStatus::Antennas> antennas_of(Diversity how, int active, double a_db, double b_db, double both_db) {
  if (how == Diversity::Off) return std::nullopt;
  return RadioStatus::Antennas{how == Diversity::Best ? DiversityChoice::Best : DiversityChoice::Combine, active,
                               number(a_db), number(b_db), number(both_db)};
}

RadioStatus::Test test_of(const StreamTest::Result &r) {
  RadioStatus::Test t;
  t.done = r.done, t.tuned = r.tuned;
  t.rate_msps = r.rate_msps, t.seconds = number(r.seconds);
  t.banks = count(r.banks), t.expected = count(r.expected);
  t.lost = count(r.lost), t.reset_lost = count(r.reset_lost);
  t.auto_leaves_s = r.auto_leaves_s;
  t.seq_gaps = count(r.gaps), t.restarts = count(r.since.restarts);
  t.bad_seconds = r.bad_seconds, t.picture_s = r.picture_s;
  t.longest_ms = r.longest_ms;
  t.stale = count(r.since.stale), t.holed = count(r.since.holed);
  t.unwedged = count(r.since.unwedged), t.port_resets = count(r.since.port_resets);
  t.app_dropped = count(r.passed_over + r.since.decode_dropped);
  t.usb_core = r.usb_core;
  t.json = r.json();
  return t;
}
}  // namespace

RadioStatus status_of(const Radio::Status &s) {
  RadioStatus r;
  r.mode = mode_of(s.mode);
  r.open = s.open, r.usb3 = s.superspeed;
  r.stopped = stopped_by(s.stopped);
  r.usb2_mb_s = number(s.usb2_mb_s);
  r.rx_state = s.rx_state, r.rx_error = s.rx_error, r.last_fault = s.last_fault;
  r.banks = count(s.banks), r.restarts = count(s.restarts);
  r.stream_dropped = count(s.stream_dropped), r.queue_dropped = count(s.queue_dropped);
  r.decode_dropped = count(s.decode_dropped), r.late_busy = count(s.late_busy);
  r.load = std::max(number(s.dsp_load), number(s.hdz ? s.hdz->load() : s.analog.load()));
  const double demod = s.hdz ? 0 : number(s.analog.load_demod);
  r.demod_busiest = demod > 0 && demod >= r.load;

  r.watch_hz = number(s.watch_hz), r.watch_msps = s.watch_msps;
  r.hdzero = s.kind == Kind::Hdz;
  r.fallback = s.fallback, r.tunes_beside = s.tunes_beside;
  r.gain_auto = s.gain_auto, r.gain_db = number(s.gain_db);
  r.snr_db = number(s.snr_db);
  if (s.carrier_hz > 0) r.carrier_mhz = number(s.carrier_hz) / 1e6;
  if (s.hdz) {
    r.video = video_of(*s.hdz);
    if (s.hdz->undecoded) r.undecoded_mode = s.hdz->mode_name();
    r.hdz_blocks = {count(s.hdz->blocks), count(s.hdz->bad_blocks)};
    r.antennas = antennas_of(s.hdz->antennas, std::max(0, s.hdz->active), s.hdz->snr_db[0], s.hdz->snr_db[1], 0);
  } else {
    const Combiner::Stats &c = s.combined.s;
    r.video = video_of(s.analog);
    r.antennas = antennas_of(s.combined.mode, c.active, c.snr_a_db, c.snr_b_db, c.snr_c_db);
  }

  r.scan_step = static_cast<int>(s.scan_step), r.scan_steps = static_cast<int>(s.scan_steps);
  for (const Pilot &p : s.pilots)
    r.pilots.push_back({{number(p.mhz), p.name, static_cast<float>(number(p.snr_db)), p.std_name, p.kind == Kind::Hdz},
                        (s.at_ms - p.seen_ms) / 1000});
  if (s.test) r.test = test_of(*s.test);
  return r;
}

PictureDelay delay_of(const LatencyStats &s) {
  // (no top: nothing was measured)
  const auto ends = [](const Delay &d) {
    return d.top > 0 ? std::optional(PictureDelay::Ends{number(d.top), number(d.bottom), number(d.slow)}) : std::nullopt;
  };
  return {ends(s.displayed), ends(s.expected), ends(s.handed), number(s.refresh_hz), s.front};
}

Spectrum spectrum_of(const BandPicture::Look &l) {
  Spectrum s;
  s.first_mhz = l.first_hz / 1e6, s.bin_mhz = l.bin_hz / 1e6;
  s.at_mhz = l.at_hz / 1e6, s.at_width_mhz = l.at_width_hz / 1e6;
  s.sweeps = static_cast<int>(l.sweeps);
  s.db.reserve(l.db.size());
  for (const float db : l.db)
    s.db.push_back(db == BandMap::kNone || !std::isfinite(db) ? std::numeric_limits<float>::quiet_NaN() : db);
  for (const auto &[c, kind] : l.carriers)
    s.carriers.push_back({c.mhz, c.width_mhz, c.snr_db, kind ? signal_kind(kind) : std::nullopt});
  for (const Signal &a : l.signals)
    if (const auto kind = signal_kind(a.kind)) s.signals.push_back({a.lo_hz / 1e6, a.hi_hz / 1e6, *kind, a.label, a.active});
  return s;
}

}  // namespace kp::desk
