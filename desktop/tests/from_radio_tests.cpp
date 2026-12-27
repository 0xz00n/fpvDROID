// What the radio and the screen say of themselves, in the app's terms (shell/from_radio.h). Every figure the app goes by is
// set here on the radio's side and looked for on the app's.
#include "shell/from_radio.h"

#include <cmath>

#include "checks.h"

using namespace kp::desk;
using kp::AnalogWatch;
using kp::BandPicture;
using kp::Diversity;
using kp::HdzWatch;
using kp::Kind;
using kp::LatencyStats;
using kp::Radio;

namespace {
void a_radio_that_is_closed() {
  const RadioStatus st = status_of(Radio::Status());
  CHECK(st.mode == RadioStatus::Mode::Idle && !st.open && !st.usb3 && !st.stopped && !st.video.locked && !st.antennas &&
        !st.test && !st.snr_db && !st.carrier_mhz && !st.hdz_blocks && st.pilots.empty() && st.undecoded_mode.empty());
  SAME(st.banks + st.stream_dropped + st.queue_dropped + st.decode_dropped + st.restarts + st.late_busy, int64_t{0});
  CHECK(!st.demod_busiest && !st.tunes_beside);
}

void the_adapter_and_its_stream() {
  Radio::Status s;
  s.open = s.superspeed = s.fallback = s.gain_auto = s.tunes_beside = true;
  s.usb2_mb_s = 6.2;
  s.rx_state = "lost", s.rx_error = "pipe", s.last_fault = "x";
  s.banks = 12, s.queue_dropped = 1, s.stream_dropped = 2, s.decode_dropped = 3, s.restarts = 4, s.late_busy = 5;
  s.dsp_load = 0.4, s.analog.load_demod = 0.6, s.analog.load_decode = 0.5;
  s.watch_hz = 5769.2e6, s.watch_msps = 20, s.gain_db = 29.5;
  const RadioStatus st = status_of(s);
  CHECK(st.open && st.usb3 && st.fallback && st.fell_back() && st.gain_auto && st.tunes_beside && st.demod_busiest);
  SAME(st.rx_state + st.rx_error + st.last_fault, "lostpipex");
  SAME(st.fault(), "pipe");  // what it says now, else what went wrong last
  s.rx_error = "";
  SAME(status_of(s).fault(), "x");
  SAME(st.banks * 100000 + st.queue_dropped * 10000 + st.stream_dropped * 1000 + st.decode_dropped * 100 + st.restarts * 10 +
           st.late_busy,
       int64_t{1212345});
  SAME(st.load, 0.6);
  SAME(st.watch_hz, 5769.2e6);
  SAME(st.gain_db + st.usb2_mb_s, 29.5 + 6.2);
  s.dsp_load = 0.7;
  CHECK(!status_of(s).demod_busiest && status_of(s).load == 0.7);

  using Mode = RadioStatus::Mode;
  using Stopped = RadioStatus::Stopped;
  const auto mode = [&](Radio::Mode m) { return s.mode = m, status_of(s).mode; };
  CHECK(mode(Radio::Mode::Idle) == Mode::Idle && mode(Radio::Mode::Scan) == Mode::Scan &&
        mode(Radio::Mode::Watch) == Mode::Watch && mode(Radio::Mode::Test) == Mode::Test &&
        mode(Radio::Mode::Sweep) == Mode::Sweep);
  const auto stopped = [&](Radio::Stopped by) { return s.stopped = by, status_of(s).stopped; };
  CHECK(!stopped(Radio::Stopped::No) && stopped(Radio::Stopped::Wedged) == Stopped::Wedged &&
        stopped(Radio::Stopped::Usb2TooSlow) == Stopped::Usb2TooSlow && stopped(Radio::Stopped::Other) == Stopped::Other);
}

void an_analog_watch() {
  Radio::Status s;
  s.mode = Radio::Mode::Watch;
  s.snr_db = 27.5, s.carrier_hz = 5769.4e6;
  s.analog.video.acquiring = false, s.analog.video.lock_recent = 0.75f, s.analog.video.std_name = "PAL";
  s.analog.video.std_field_hz = 50, s.analog.video.colour = true, s.analog.fps = 50;
  s.combined.mode = Diversity::Best;
  s.combined.s.active = 1, s.combined.s.snr_a_db = 24, s.combined.s.snr_b_db = 19, s.combined.s.snr_c_db = 26;
  const RadioStatus st = status_of(s);
  CHECK(!st.hdzero && st.video.locked && st.video.colour && !st.video.wide && st.video.video_std == VideoStd::Pal);
  SAME(st.video.std, "PAL");
  SAME(st.video.lock + st.video.rate + st.video.fps, 100.75);
  SAME(st.snr_db, std::optional(27.5));
  NEAR(st.carrier_mhz, 5769.4, 1e-9);
  CHECK(st.antennas && st.antennas->diversity == DiversityChoice::Best && st.antennas->active == 1 &&
        st.antennas->snr_a == 24 && st.antennas->snr_b == 19 && st.antennas->snr_c == 26);
  s.combined.mode = Diversity::Combine;
  CHECK(status_of(s).antennas->diversity == DiversityChoice::Combine);
  s.combined.mode = Diversity::Off;  // an adapter with one path
  CHECK(!status_of(s).antennas);
  // held by the fold of the lines, few of which find their sync: a picture all the same
  s.analog.video.lock_recent = 0.1f;
  CHECK(!status_of(s).video.locked);
  s.analog.video.holding = true;
  CHECK(status_of(s).video.locked);
}

void an_hdzero_watch() {
  Radio::Status s;
  s.mode = Radio::Mode::Watch, s.kind = Kind::Hdz;
  HdzWatch::Status &h = s.hdz.emplace();
  h.fe.locked = true, h.fps = 60, h.aspect = "4:3";
  h.antennas = Diversity::Combine, h.snr_db[0] = 21, h.snr_db[1] = 17;
  h.blocks = 100, h.bad_blocks = 7, h.load_eq = 0.8, s.dsp_load = 0.3;
  RadioStatus st = status_of(s);
  CHECK(st.hdzero && st.video.locked && st.video.lock == 1 && st.video.video_std == VideoStd::Hdz720p60 &&
        st.video.wide == false);
  SAME(st.video.std, "HDZero 720p60");
  CHECK(st.hdz_blocks && st.hdz_blocks->all == 100 && st.hdz_blocks->bad == 7 && st.undecoded_mode.empty());
  CHECK(st.antennas && st.antennas->active == 0 && st.antennas->snr_a == 21 && st.antennas->snr_b == 17);
  CHECK(st.load == 0.8 && !st.demod_busiest);
  h.aspect = "16:9";
  CHECK(status_of(s).video.wide == true);
  h.fps = 0;  // no picture: nor is its shape known
  st = status_of(s);
  CHECK(!st.video.locked && st.video.lock == 0 && !st.video.wide);
  h.fps = 60, h.undecoded = &hdz::kStatusModes[2];  // a mode the decoder does not take: whatever comes is no picture
  st = status_of(s);
  CHECK(!st.video.locked && !st.video.video_std);
  SAME(st.undecoded_mode, "720p50");
}

void a_scan_and_what_it_found() {
  Radio::Status s;
  s.mode = Radio::Mode::Scan;
  s.scan_step = 3, s.scan_steps = 48, s.at_ms = 20000;
  kp::Pilot p;
  p.mhz = 5769.2, p.kind = Kind::Hdz, p.name = "R4", p.std_name = "HDZero", p.snr_db = 18.5f, p.seen_ms = 12500;
  s.pilots.push_back(p);
  p.mhz = NAN, p.kind = Kind::Analog, p.name = "", p.snr_db = NAN;
  s.pilots.push_back(p);
  const RadioStatus st = status_of(s);
  SAME(st.scan_step * 100 + st.scan_steps, 348);
  CHECK(st.pilots.size() == 2 && st.pilots[0].found == (Found{5769.2, "R4", 18.5f, "HDZero", true}) &&
        st.pilots[0].age_s == 7 && !st.pilots[1].found.hdz && st.pilots[1].found.mhz == 0);
}

void a_stream_test() {
  Radio::Status s;
  s.test.emplace();
  s.test->rate_msps = 40, s.test->seconds = 12.5, s.test->tuned = true, s.test->done = true;
  s.test->banks = 60000, s.test->expected = 60100, s.test->lost = 100, s.test->reset_lost = 40, s.test->bad_seconds = 3;
  s.test->picture_s = 8;
  s.test->auto_leaves_s = 11, s.test->gaps = 9, s.test->longest_ms = 34, s.test->usb_core = 2;
  s.test->since = {1, 2, 3, 4, 5, 6}, s.test->passed_over = 10;
  const auto t = status_of(s).test;
  CHECK(t.has_value());
  if (!t) return;
  CHECK(t->done && t->tuned && t->rate_msps == 40 && t->seconds == 12.5 && t->banks == 60000 && t->expected == 60100 &&
        t->lost == 100 && t->reset_lost == 40 && t->bad_seconds == 3 && t->picture_s == 8 && t->auto_leaves_s == 11 &&
        t->seq_gaps == 9 && t->longest_ms == 34 && t->usb_core == 2);
  CHECK(t->stale == 1 && t->holed == 2 && t->unwedged == 3 && t->restarts == 4 && t->port_resets == 5 &&
        t->app_dropped == 16);
  CHECK(t->json.starts_with("{\"rate_msps\":40,\"tuned\":true,"));
}

// C++'s nan and inf in the measurements: none of them gets to the app
void no_figure_is_not_a_number() {
  Radio::Status s;
  s.mode = Radio::Mode::Watch;
  s.dsp_load = s.gain_db = s.usb2_mb_s = s.watch_hz = s.carrier_hz = NAN;
  s.snr_db = -INFINITY;
  s.analog.fps = INFINITY, s.analog.video.lock_recent = NAN, s.analog.load_decode = NAN;
  s.combined.mode = Diversity::Combine, s.combined.s.snr_a_db = -INFINITY;
  const RadioStatus st = status_of(s);
  SAME(st.load + st.gain_db + st.usb2_mb_s + st.watch_hz + st.video.fps + st.video.lock + st.snr_db.value_or(1) +
           st.antennas->snr_a,
       0.0);
  CHECK(!st.carrier_mhz);
}

void how_old_the_picture_is() {
  LatencyStats s;
  const PictureDelay none = delay_of(s);
  CHECK(!none.shown && !none.expected && !none.queued && !none.front && none.refresh_hz == 0);
  s.expected = {8.5f, 7.25f, 20}, s.handed = {3, 4, 0}, s.front = true, s.refresh_hz = 144;
  const PictureDelay d = delay_of(s);
  CHECK(!d.shown && d.expected && d.expected->top_ms == 8.5 && d.expected->bottom_ms == 7.25 && d.expected->slow_ms == 20 &&
        d.queued && d.queued->top_ms == 3 && d.front && d.refresh_hz == 144);
  s.displayed = {9, 8, 0};
  CHECK(delay_of(s).shown && delay_of(s).shown->top_ms == 9);
}

void the_bands() {
  BandPicture::Look l;
  l.first_hz = 5635e6, l.bin_hz = 0.5e6, l.at_hz = 5700e6, l.at_width_hz = 30e6, l.sweeps = 4;
  l.db = {1.5f, kp::BandMap::kNone, NAN, -2};
  l.carriers = {{{5806.2, 17.5, 31.5f}, "hdzero_narrow"}, {{5769, 12, 20}, nullptr}};
  l.signals = {{5735e6, 5815e6, "wifi", "Wi-Fi 149", false}, {5700e6, 5720e6, "dji", "DJI", true}};
  const Spectrum s = spectrum_of(l);
  SAME(s.first_mhz + s.bin_mhz + s.at_mhz + s.at_width_mhz + s.sweeps, 5635 + 0.5 + 5700 + 30 + 4);
  CHECK(s.db.size() == 4 && s.db[0] == 1.5f && std::isnan(s.db[1]) && std::isnan(s.db[2]) && s.db[3] == -2);
  CHECK(s.carriers.size() == 2 && s.carriers[0].kind == SignalKind::HdzeroNarrow && !s.carriers[1].kind);
  CHECK(s.signals.size() == 2 && s.signals[0].label == "Wi-Fi 149" && !s.signals[0].active &&
        s.signals[0].kind == SignalKind::Wifi && s.signals[1].kind == SignalKind::Dji && s.signals[1].hi_mhz == 5720);
}
}  // namespace

int main() {
  a_radio_that_is_closed();
  the_adapter_and_its_stream();
  an_analog_watch();
  an_hdzero_watch();
  a_scan_and_what_it_found();
  a_stream_test();
  no_figure_is_not_a_number();
  how_old_the_picture_is();
  the_bands();
  return done("from_radio_tests");
}
