// fpvDROID JNI: the Kotlin app's view of the radio and the screen (com.fpvdroid.app.Native).
#include <android/log.h>
#include <android/native_window_jni.h>
#include <fcntl.h>
#include <jni.h>
#include <unistd.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#include "dvr.h"
#include "log.h"
#include "radio.h"
#include "screen.h"
#include "test_card.h"
#include "usbmode.h"
#include "video.h"
#include "video_renderer.h"

using namespace kp;

namespace {

// ---- log file ----
std::mutex g_log_m;
FILE *g_log = nullptr;
void file_sink(LogLevel l, const char *line) {
  static const int prio[] = {ANDROID_LOG_DEBUG, ANDROID_LOG_INFO, ANDROID_LOG_WARN, ANDROID_LOG_ERROR};
  __android_log_write(prio[static_cast<int>(l)], "fpvdroid", line);
  std::lock_guard<std::mutex> lk(g_log_m);
  if (!g_log) return;
  timespec ts;
  clock_gettime(CLOCK_REALTIME, &ts);
  tm t;
  localtime_r(&ts.tv_sec, &t);
  static const char tag[] = {'D', 'I', 'W', 'E'};
  std::fprintf(g_log, "%02d:%02d:%02d.%03ld %c %s\n", t.tm_hour, t.tm_min, t.tm_sec, ts.tv_nsec / 1000000,
               tag[static_cast<int>(l)], line);
  std::fflush(g_log);
}

std::unique_ptr<Screen> g_screen;
std::unique_ptr<Radio> g_radio;
// Keeps an open and a close from overlapping. Only the worker that opens and closes takes it: the mode calls (scan,
// watch, idle, streamTest) come from the main thread, which must never wait out a radio bring-up, and they need
// no more than the radio's own lock (each only sets the mode, the radio ignores them while it is not open, and
// an open or close sets the mode itself when it is done).
std::mutex g_api;

// ---- test picture ----
// The screen side of the app without an adapter (the "testcard" extra): the test card as if it were decoded
// video, 30 times a second, with its bar moving.
std::mutex g_card_m;
std::thread g_card;
std::atomic<bool> g_card_on{false};

void card_stop() {
  std::lock_guard<std::mutex> l(g_card_m);
  g_card_on = false;
  if (g_card.joinable()) g_card.join();
}

void card_start() {
  card_stop();
  std::lock_guard<std::mutex> l(g_card_m);
  g_card_on = true;
  g_card = std::thread([] {
    std::vector<uint8_t> px;
    const int w = kPictureWidth, h = kNtsc.window.frame_lines();  // the size of an NTSC frame from the decoder
    for (int tick = 1; g_card_on; tick++) {
      test_card(px, w, h, tick);
      if (g_screen) g_screen->post(Frame{px.data(), w, h, 0, h});
      std::this_thread::sleep_for(std::chrono::milliseconds(33));
    }
  });
}

// ---- debug switches for wifi-sdr / devourer (the "env" extra: WSDR_URB_DEPTH and the like) ----
// They read theirs from the environment, on the radio's threads, and setenv is not safe beside a getenv on another
// thread. So the ones asked for wait here, and go into the environment in Native_open with the radio closed.
std::mutex g_env_m;
std::vector<std::pair<std::string, std::string>> g_env_wanted;  // name, value ("" removes it)

void apply_env() {
  std::lock_guard<std::mutex> l(g_env_m);
  for (const auto &[k, v] : g_env_wanted) {
    if (v.empty()) unsetenv(k.c_str());
    else setenv(k.c_str(), v.c_str(), 1);
  }
  g_env_wanted.clear();
}

std::string jstring_of(JNIEnv *env, jstring s) {
  const char *p = env->GetStringUTFChars(s, nullptr);
  std::string out = p ? p : "";
  if (p) env->ReleaseStringUTFChars(s, p);
  return out;
}

// wifi-sdr reports what its stream does (a start that had to be repeated, a bank dropped, where the chip's CPU got
// to) on stderr, which Android sends nowhere. Into the log with it, a line at a time.
void forward_stderr() {
  int p[2];
  if (pipe(p) != 0) return;
  if (dup2(p[1], STDERR_FILENO) < 0) {
    close(p[0]);
    close(p[1]);
    return;
  }
  close(p[1]);
  setvbuf(stderr, nullptr, _IOLBF, 0);
  std::thread([fd = p[0]] {
    std::string line;
    char buf[512];
    for (;;) {
      const ssize_t n = read(fd, buf, sizeof buf);
      if (n <= 0) return;
      for (ssize_t i = 0; i < n; i++) {
        if (buf[i] != '\n') {
          line += buf[i];
          continue;
        }
        if (!line.empty()) KP_LOGW("wsdr: %s", line.c_str());
        line.clear();
      }
    }
  }).detach();
}
}  // namespace

// Native is a Kotlin object: these are its instance methods, and the second argument is that one instance
// (unused), whatever its type is spelled as.
extern "C" {

// Every new activity calls this on its main thread, possibly while an earlier one's radio is still being opened
// (seconds, or for ever if the adapter hangs): so not under g_api, and the screen and radio are made only once.
JNIEXPORT void JNICALL Java_com_fpvdroid_app_Native_init(JNIEnv *env, jclass, jstring log_path) {
  const std::string p = jstring_of(env, log_path);
  {
    std::lock_guard<std::mutex> lk(g_log_m);
    if (!g_log) g_log = std::fopen(p.c_str(), "a");
  }
  set_log_sink(file_sink);
  static std::once_flag made;
  std::call_once(made, [] {
    forward_stderr();
    // the screen's number for the picture it was last given, for the DVR, which is offered it next on the same thread
    static std::atomic<uint64_t> posted{0};
    g_radio = std::make_unique<Radio>([](const Frame &f) { posted = g_screen->post(f); },
                                      [](const Frame &f, PictureBuffer &p) { keep_dvr_picture(f, p, posted); });
    // (after the radio, which its thread asks; no picture comes before the radio is opened)
    g_screen = std::make_unique<Screen>([] { return g_radio->usb_core(); });
  });
  KP_LOGI("fpvDROID native ready");
}

JNIEXPORT jstring JNICALL Java_com_fpvdroid_app_Native_usb3Switch(JNIEnv *env, jclass, jint fd) {
  std::string detail;
  const auto r = wsdr::request_usb3_fd(fd, &detail);
  std::string out = wsdr::usb3_switch_name(r);
  if (!detail.empty()) out += ": " + detail;
  KP_LOGI("usb3 switch: %s", out.c_str());
  return env->NewStringUTF(out.c_str());
}

JNIEXPORT jstring JNICALL Java_com_fpvdroid_app_Native_open(JNIEnv *env, jclass, jint fd) {
  std::lock_guard<std::mutex> l(g_api);
  try {
    g_radio->close();  // open() would; before the environment changes, so that none of its threads is reading it
    apply_env();
    g_radio->open(fd);
    return env->NewStringUTF("");
  } catch (const std::exception &e) {
    KP_LOGE("open failed: %s", e.what());
    return env->NewStringUTF(e.what()[0] ? e.what() : "open failed");
  }
}

// Each call below that sends the picture elsewhere ends a clip being recorded (end_dvr_clip) before it does, so
// that no picture of what comes next goes into it.
JNIEXPORT void JNICALL Java_com_fpvdroid_app_Native_close(JNIEnv *, jclass) {
  std::lock_guard<std::mutex> l(g_api);
  end_dvr_clip();
  if (g_radio) g_radio->close();
  if (g_screen) g_screen->clear();
}

JNIEXPORT jboolean JNICALL Java_com_fpvdroid_app_Native_superspeed(JNIEnv *, jclass) {
  return g_radio && g_radio->superspeed();
}

// hdzero: what a frequency is watched as (HDZero, else analog)
JNIEXPORT void JNICALL Java_com_fpvdroid_app_Native_scan(JNIEnv *, jclass, jdouble prefer_hz, jboolean hdzero) {
  end_dvr_clip();
  if (g_radio) g_radio->scan(prefer_hz, hdzero ? Kind::Hdz : Kind::Analog);
  if (g_screen) g_screen->clear();
}

// fresh: another channel (the old picture goes at once), not the same one again after a settings change
JNIEXPORT void JNICALL Java_com_fpvdroid_app_Native_watch(JNIEnv *, jclass, jdouble hz, jboolean fresh,
                                                          jboolean hdzero) {
  if (fresh) end_dvr_clip();
  if (g_radio) g_radio->watch(hz, hdzero ? Kind::Hdz : Kind::Analog);
  if (fresh && g_screen) g_screen->clear();
}

JNIEXPORT void JNICALL Java_com_fpvdroid_app_Native_idle(JNIEnv *, jclass) {
  end_dvr_clip();
  if (g_radio) g_radio->idle();
}

// The Spectrum tab: no picture while it sweeps, so the preview shows the channel's card (as in a scan), not a
// frame that looks live.
JNIEXPORT void JNICALL Java_com_fpvdroid_app_Native_sweep(JNIEnv *, jclass, jdouble lo_hz, jdouble hi_hz) {
  end_dvr_clip();
  if (g_radio) g_radio->sweep(lo_hz, hi_hz);
  if (g_screen) g_screen->clear();
}

JNIEXPORT jstring JNICALL Java_com_fpvdroid_app_Native_spectrum(JNIEnv *env, jclass, jdouble lo_hz, jdouble hi_hz) {
  const std::string s = g_radio ? g_radio->spectrum_json(lo_hz, hi_hz) : std::string("{}");
  return env->NewStringUTF(s.c_str());
}

JNIEXPORT void JNICALL Java_com_fpvdroid_app_Native_streamTest(JNIEnv *, jclass, jint rate_sel, jdouble seconds) {
  end_dvr_clip();
  if (g_radio) g_radio->stream_test(rate_sel, seconds);
}

// The setters that return a jboolean: true when the radio says a watch must be started again to have the change.
JNIEXPORT jboolean JNICALL Java_com_fpvdroid_app_Native_setWatchRate(JNIEnv *, jclass, jint rate_sel,
                                                                     jboolean may_fall_back) {
  return g_radio && g_radio->set_watch_rate(rate_sel, may_fall_back);
}

JNIEXPORT jboolean JNICALL Java_com_fpvdroid_app_Native_setGain(JNIEnv *, jclass, jdouble db) {
  return g_radio && g_radio->set_gain(db);
}

// mode: 0 = Off (antenna A), 1 = Combine, 2 = Best (the cleaner antenna alone): Radio::set_diversity
JNIEXPORT void JNICALL Java_com_fpvdroid_app_Native_setDiversity(JNIEnv *, jclass, jint mode) {
  if (g_radio)
    g_radio->set_diversity(mode == 1 ? Diversity::Combine : mode == 2 ? Diversity::Best : Diversity::Off);
}

JNIEXPORT void JNICALL Java_com_fpvdroid_app_Native_setBlindSpotRepair(JNIEnv *, jclass, jboolean on) {
  if (g_radio) g_radio->set_blind_spot_repair(on);
}

JNIEXPORT jboolean JNICALL Java_com_fpvdroid_app_Native_setOffsetTuning(JNIEnv *, jclass, jboolean on) {
  return g_radio && g_radio->set_offset_tuning(on);
}

JNIEXPORT void JNICALL Java_com_fpvdroid_app_Native_setPicture(JNIEnv *, jclass, jboolean comb, jboolean smooth,
                                                             jint hold_frames, jboolean strips,
                                                             jboolean auto_levels, jboolean noise_filter,
                                                             jboolean weak_signal) {
  PictureOpts p;
  p.comb = comb;
  p.smooth_lines = smooth;
  p.hold_frames = static_cast<uint8_t>(std::clamp<jint>(hold_frames, 0, 2));
  p.noise_filter = noise_filter;
  p.follow_carrier = weak_signal;
  p.strips = strips;
  p.auto_levels = auto_levels;
  if (g_radio) g_radio->set_picture(p);
  if (g_screen) g_screen->set_strips(p.strips);
}

JNIEXPORT jlong JNICALL Java_com_fpvdroid_app_Native_pictureGeneration(JNIEnv *, jclass) {
  return g_screen ? g_screen->picture_generation() : 0;
}

// The picture's delay on screen (render/latency.h), over the last second, as JSON.
JNIEXPORT jstring JNICALL Java_com_fpvdroid_app_Native_latency(JNIEnv *env, jclass) {
  const std::string s = g_screen ? g_screen->latency_json() : std::string("{}");
  return env->NewStringUTF(s.c_str());
}

JNIEXPORT void JNICALL Java_com_fpvdroid_app_Native_setView(JNIEnv *, jclass, jfloat aspect, jint fit, jfloat scale,
                                                          jboolean stereo, jfloat eye_shift, jfloat offset_x,
                                                          jfloat offset_y) {
  if (!g_screen) return;
  ViewOpts v;
  v.aspect = aspect > 0 ? aspect : 4.f / 3;
  v.fit = fit == 1 ? Fit::Stretch : fit == 2 ? Fit::Crop : Fit::Fit;
  v.scale = std::clamp(scale, 0.2f, 3.f);
  v.stereo = stereo;
  v.eye_shift = std::clamp(eye_shift, -0.25f, 0.25f);
  v.offset_x = std::clamp(offset_x, -0.5f, 0.5f);
  v.offset_y = std::clamp(offset_y, -0.5f, 0.5f);
  g_screen->set_view(v);
}

JNIEXPORT void JNICALL Java_com_fpvdroid_app_Native_setBackdrop(JNIEnv *, jclass, jboolean on, jboolean now) {
  if (g_screen) g_screen->set_backdrop(on, now);
}

JNIEXPORT void JNICALL Java_com_fpvdroid_app_Native_setCardLabel(JNIEnv *env, jclass, jstring label) {
  if (g_screen) g_screen->set_card_label(jstring_of(env, label));
}

JNIEXPORT void JNICALL Java_com_fpvdroid_app_Native_setPreview(JNIEnv *, jclass, jint left, jint top, jint right,
                                                             jint bottom, jfloat radius) {
  if (!g_screen) return;
  const float w = static_cast<float>(std::max(0, right - left)), h = static_cast<float>(std::max(0, bottom - top));
  g_screen->set_preview(Preview{Rect{static_cast<float>(left), static_cast<float>(top), w, h}, std::max(0.f, radius)});
}

// fd: the file the samples go into, from where it stands (-1: PREFIX.pk48; Radio::record). The radio has a descriptor of
// its own: the app may close this one at once.
JNIEXPORT void JNICALL Java_com_fpvdroid_app_Native_record(JNIEnv *env, jclass, jdouble seconds, jstring prefix, jint fd) {
  const std::string p = jstring_of(env, prefix);
  if (!g_radio) return;
  if (fd < 0) return g_radio->record(seconds, p);
  const int own = fcntl(fd, F_DUPFD_CLOEXEC, 0);
  g_radio->record(seconds, p, Recording::File(own >= 0 ? fdopen(own, "wb") : nullptr));
}

// How the IQ recording stands (Radio::recording_json), polled by the app's IQ capture, the radio open or not.
JNIEXPORT jstring JNICALL Java_com_fpvdroid_app_Native_recording(JNIEnv *env, jclass) {
  const std::string s = g_radio ? g_radio->recording_json() : std::string("{}");
  return env->NewStringUTF(s.c_str());
}

// HDZero's OSD font (the goggles' BTFL_000.bmp, as Bitmap.getPixels gives it: 0xAARRGGBB, w x h), drawn over its pictures
// (dsp/hdz/osd_draw.h). False: no radio, or too small a font.
JNIEXPORT jboolean JNICALL Java_com_fpvdroid_app_Native_setOsdFont(JNIEnv *env, jclass, jintArray argb, jint w, jint h) {
  if (!g_radio || !argb || env->GetArrayLength(argb) < jsize(w) * h) return false;
  std::vector<uint32_t> px(size_t(w) * h);
  env->GetIntArrayRegion(argb, 0, jsize(px.size()), reinterpret_cast<jint *>(px.data()));
  return g_radio->set_osd_font(px.data(), w, h);
}

JNIEXPORT void JNICALL Java_com_fpvdroid_app_Native_setOsd(JNIEnv *, jclass, jboolean on) {
  if (g_radio) g_radio->set_osd_shown(on);
}

JNIEXPORT void JNICALL Java_com_fpvdroid_app_Native_setHdzHide(JNIEnv *, jclass, jboolean on) {
  if (g_radio) g_radio->set_hdz_hide(on);
}

JNIEXPORT jstring JNICALL Java_com_fpvdroid_app_Native_status(JNIEnv *env, jclass) {
  const std::string s = g_radio ? g_radio->status_json() : std::string("{\"open\":false}");
  return env->NewStringUTF(s.c_str());
}

JNIEXPORT void JNICALL Java_com_fpvdroid_app_Native_setSurface(JNIEnv *env, jclass, jobject surface) {
  if (!g_screen) return;
  g_screen->set_window(surface ? ANativeWindow_fromSurface(env, surface) : nullptr);
}

JNIEXPORT void JNICALL Java_com_fpvdroid_app_Native_redraw(JNIEnv *, jclass) {
  if (g_screen) g_screen->redraw();
}

JNIEXPORT void JNICALL Java_com_fpvdroid_app_Native_setDisplayRefresh(JNIEnv *, jclass, jfloat hz) {
  if (g_screen) g_screen->set_display_hz(hz);
}

JNIEXPORT void JNICALL Java_com_fpvdroid_app_Native_testCard(JNIEnv *, jclass, jboolean on) {
  KP_LOGI("test picture %s", on ? "on" : "off");
  if (on) {
    card_start();
  } else {
    card_stop();
    if (g_screen) g_screen->clear();
  }
}

JNIEXPORT void JNICALL Java_com_fpvdroid_app_Native_log(JNIEnv *env, jclass, jstring msg) {
  KP_LOGI("app: %s", jstring_of(env, msg).c_str());
}

// Keep the picture on screen (dimmed once stale) for up to `ms`, through the close and reopen of a wedged adapter.
JNIEXPORT void JNICALL Java_com_fpvdroid_app_Native_holdPicture(JNIEnv *, jclass, jint ms) {
  if (g_screen) g_screen->hold(ms);
}

// Debug: a switch by name. The radio's own (KP_CONCEAL, KP_FAST_CPUS, KP_APP_GAIN and the decoder's helps in
// decoder_helps.h) are set at once ("0" turns one off; anything else, or nothing, on), and so are the screen's:
// KP_FRONT_BUFFER, KP_PRESENT_ALIGN, KP_PRESENT_MARGIN_US (render/screen.h), and KP_HDZ_PIN (a number: below). Any
// other is an environment variable
// for wifi-sdr / devourer, in place from the next open; an empty value removes it.
JNIEXPORT void JNICALL Java_com_fpvdroid_app_Native_setDebugEnv(JNIEnv *env, jclass, jstring key, jstring value) {
  const std::string k = jstring_of(env, key), v = jstring_of(env, value);
  if (k.empty()) return;
  const bool on = v.empty() || v[0] != '0';
  if (k == "KP_CONCEAL") {
    if (g_radio) g_radio->set_conceal(on);
  } else if (k == "KP_FAST_CPUS") {
    if (g_radio) g_radio->set_fast_cores(on);
  } else if (k == "KP_APP_GAIN") {  // "0": Gain on Auto is the chip's own gain control (Radio::set_app_gain)
    if (g_radio) g_radio->set_app_gain(on);
  } else if (DecoderHelps::known(k)) {  // the decoder's helps (kDecoderHelps): taken here even with no radio
    if (g_radio) g_radio->set_decoder_help(k, on);
  } else if (k == "KP_HDZ_PIN") {  // HDZero's front-end thread on the fastest core: 1 always, 0 never, -1 when one is
    if (g_radio) g_radio->set_hdz_pin(v.empty() ? -1 : std::atoi(v.c_str()));  // faster than the rest
  } else if (k == "KP_DC") {  // "0": the adapter's DC filter left as it is, whatever the Signal tab says
    if (g_radio) g_radio->set_blind_spot_repair_debug(on);  // (blind_spot_repair.h)
  } else if (k == "KP_FRONT_BUFFER") {  // "0": no front-buffer drawing with Vsync off (Screen::allow_front_buffer)
    if (g_screen) g_screen->allow_front_buffer(on);
  } else if (k == "KP_PRESENT_ALIGN") {  // how strips go up (Screen::set_present_align, set_present_margin_us)
    if (g_screen) g_screen->set_present_align(on);
  } else if (k == "KP_PRESENT_MARGIN_US") {
    if (g_screen) g_screen->set_present_margin_us(std::atoi(v.c_str()));
  } else {
    std::lock_guard<std::mutex> l(g_env_m);
    g_env_wanted.emplace_back(k, v);
  }
  KP_LOGI("debug: env %s=%s", k.c_str(), v.c_str());
}

}  // extern "C"
