#include "native_engine.h"

#include <algorithm>
#include <thread>
#include <utility>

#include "from_radio.h"
#include "log.h"
#include "osd_font.h"
#include "radio.h"
#include "receiver.h"
#include "usbmode.h"

namespace kp::desk {

namespace {
Kind kind(bool hdzero) { return hdzero ? Kind::Hdz : Kind::Analog; }
}  // namespace

struct NativeEngine::Impl {
  Impl(Screen &s, Recorder &r)
      : screen(s),
        recorder(r),
        radio([this](const Frame &f) { screen.post(f); },
              [this](const Frame &f, PictureBuffer &p) { recorder.keep(f, p); },
              FallbackRule::Computer),  // (its USB loses blocks all the time, but few: fallback_policy.h)
        font([this] {  // (a bitmap of 1.3 MB: not on the thread that makes the window)
          const auto b = read_bmp(kOsdFont, kOsdFontBytes);
          if (!b || !radio.set_osd_font(b->argb.data(), b->width, b->height))
            KP_LOGW("app: the OSD's font was not taken");
        }) {}
  ~Impl() { font.join(); }

  Screen &screen;
  Recorder &recorder;
  Radio radio;
  std::thread font;
};

NativeEngine::NativeEngine(Screen &screen, Recorder &recorder) : _i(std::make_unique<Impl>(screen, recorder)) {}
NativeEngine::~NativeEngine() { close(); }

// ---- the adapter ----

std::string NativeEngine::usb3_switch(const Adapter &a) {
  // (the bus has said so already: nothing is to be opened for it, and in fpvdroid_sim there is nothing)
  if (a.speed >= 4) return wsdr::usb3_switch_name(wsdr::Usb3Switch::NotNeeded);
  std::string detail;
  wsdr::Usb3Switch r = wsdr::request_usb3(wsdr::kPid8812bu, a.bus, a.port, &detail);
#if defined(__APPLE__)
  // On a Mac an adapter has come up as if it had tried USB 3 already, when it had not (wifi-sdr's usbmode.h): it is
  // switched all the same. Where the port has no USB 3 it comes back as it was, and would for ever: the link asks no
  // more than Link::kMaxSwitchRequests times for each time it is plugged in.
  if (r == wsdr::Usb3Switch::AlreadyTried) r = wsdr::request_usb3(wsdr::kPid8812bu, a.bus, a.port, &detail, true);
#endif
  std::string out = wsdr::usb3_switch_name(r);
  if (!detail.empty()) out += ": " + detail;
  KP_LOGI("usb3 switch: %s", out.c_str());
  return out;
}

std::string NativeEngine::open(const Adapter &a) {
  KP_LOGI("app: opening the adapter at %s", a.key().c_str());
  try {
    _i->radio.open(-1, a.bus, a.port);
    return "";
  } catch (const std::exception &e) {
    KP_LOGE("open failed: %s", e.what());
    return e.what()[0] ? e.what() : "open failed";
  }
}

// Each call below that sends the picture elsewhere ends a clip being recorded (feed_ends) before it does, so that no
// picture of what comes next goes into it.
void NativeEngine::close() {
  _i->recorder.feed_ends();
  _i->radio.close();
  _i->screen.clear();
}

bool NativeEngine::superspeed() { return _i->radio.superspeed(); }

// ---- the radio ----

void NativeEngine::scan(double prefer_hz, bool hdzero) {
  _i->recorder.feed_ends();
  _i->radio.scan(prefer_hz, kind(hdzero));
  _i->screen.clear();
}

void NativeEngine::watch(double hz, bool fresh, bool hdzero) {
  if (fresh) _i->recorder.feed_ends();
  _i->radio.watch(hz, kind(hdzero));
  if (fresh) _i->screen.clear();
}

// (the picture stays, and grows stale)
void NativeEngine::idle() {
  _i->recorder.feed_ends();
  _i->radio.idle();
}

void NativeEngine::sweep(double lo_hz, double hi_hz) {
  _i->recorder.feed_ends();
  _i->radio.sweep(lo_hz, hi_hz);
  _i->screen.clear();
}

Spectrum NativeEngine::spectrum(double lo_hz, double hi_hz) { return spectrum_of(_i->radio.spectrum(lo_hz, hi_hz)); }

void NativeEngine::stream_test(int rate_sel, double seconds) {
  _i->recorder.feed_ends();
  _i->radio.stream_test(rate_sel, seconds);
}

// ---- the settings ----

bool NativeEngine::set_signal(const Settings &s) {
  Radio &r = _i->radio;
  // Auto is 40 MS/s that may fall back to 20; 40 stays at 40 whatever happens. (20 has nothing to fall back to.)
  const bool rate = r.set_watch_rate(s.sample_rate == RateChoice::R20 ? 2 : 1, s.sample_rate != RateChoice::R40);
  const bool gain = r.set_gain(s.gain_auto ? -1 : std::clamp(s.gain_db, 0.f, Settings::kGainMax));
  r.set_diversity(s.diversity == DiversityChoice::Best ? Diversity::Best : Diversity::Combine);
  r.set_blind_spot_repair(s.blind_spot_repair);
  const bool tuning = r.set_offset_tuning(s.offset_tune);
  return rate || gain || tuning;
}

void NativeEngine::set_picture(const Settings &s) {
  PictureOpts p;
  p.comb = s.comb;
  p.smooth_lines = s.smooth_lines;
  p.hold_frames = static_cast<uint8_t>(s.hold_frames);
  p.auto_levels = s.auto_levels;
  p.noise_filter = s.noise_filter;
  p.follow_carrier = s.weak_signal;
  p.strips = !s.vsync;  // (one switch with the screen's: whole pictures, each shown whole)
  _i->radio.set_picture(p);
  _i->radio.set_osd_shown(s.osd);
  _i->radio.set_hdz_hide(s.hdz_hide);
  _i->screen.set_vsync(s.vsync);
}

void NativeEngine::set_view(const Settings &s) {
  _i->screen.set_view({s.aspect(), s.fit == 1 ? Fit::Stretch : s.fit == 2 ? Fit::Crop : Fit::Fit,
                       std::clamp(s.scale, Settings::kScaleMin, Settings::kScaleMax)});
}

void NativeEngine::set_card_label(const std::string &label) { _i->screen.set_card_label(label); }
void NativeEngine::hold_picture(int ms) { _i->screen.hold(ms); }
int64_t NativeEngine::picture_generation() { return _i->screen.picture_generation(); }

// ---- how it does ----

RadioStatus NativeEngine::status() { return status_of(_i->radio.status()); }
PictureDelay NativeEngine::latency() { return delay_of(_i->screen.latency()); }
void NativeEngine::record_iq(double seconds, const std::string &prefix, Recording::File into) {
  _i->radio.record(seconds, prefix, std::move(into));
}
Recording::Progress NativeEngine::recording() { return _i->radio.recording(); }
void NativeEngine::log(const std::string &line) { KP_LOGI("app: %s", line.c_str()); }

}  // namespace kp::desk
