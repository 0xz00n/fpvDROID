// fpvDROID JNI: the Kotlin app's view of the radio and the screen (com.fpvdroid.app.Native).
#include <android/native_window_jni.h>
#include <jni.h>
#include <unistd.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#include "dvr.h"
#include "field_delivery.h"
#include "log.h"
#include "radio.h"
#include "../render/screen.h"
#ifdef FPVDROID_QUEST_TOOLS
#include <fcntl.h>
#include "test_card.h"
#endif
#include "usbmode.h"
#include "video.h"
#include "../render/video_renderer.h"

using namespace kp;

RefreshGate questRefresh;

namespace {

std::unique_ptr<Screen> g_screen;
std::unique_ptr<Radio> g_radio;
std::atomic<bool> g_progressive{false};
// Keeps an open and a close from overlapping. Only the worker that opens and closes takes it: the mode calls (scan,
// watch, idle, streamTest) come from the main thread, which must never wait out a radio bring-up, and they need
// no more than the radio's own lock (each only sets the mode, the radio ignores them while it is not open, and
// an open or close sets the mode itself when it is done).
std::mutex g_api;

#ifdef FPVDROID_QUEST_TOOLS
// The moving test pattern feeds the screen like decoded video. The no-signal card belongs to the renderer.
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
#endif

std::string jstring_of(JNIEnv *env, jstring s) {
  const char *p = env->GetStringUTFChars(s, nullptr);
  std::string out = p ? p : "";
  if (p) env->ReleaseStringUTFChars(s, p);
  return out;
}

}  // namespace

extern "C" {

// Every new activity calls this on its main thread, possibly while an earlier one's radio is still being opened
// (seconds, or for ever if the adapter hangs): so not under g_api, and the screen and radio are made only once.
JNIEXPORT void JNICALL Java_com_fpvdroid_app_Native_init(JNIEnv *, jobject) {
  static std::once_flag made;
  std::call_once(made, [] {
    // The shared core otherwise writes its diagnostics to stderr.
    set_log_sink([](LogLevel, const char *) {});
    // The keeper follows the final post on the same decoder thread. The shared radio
    // has no picture epoch, so Screen guards live retunes by time.
    static thread_local uint64_t posted = 0;
    static thread_local double last_strip = 0;
    auto post = [](const Frame &f) {
      static thread_local FieldDelivery delivery;
      posted = delivery.post(f, g_progressive.load(std::memory_order_relaxed),
                             [](const Frame &ready) { return g_screen->post(ready); });
      // Analog strips start at zero and run in order. Never inherit a timestamp
      // from a previous picture, even if the decoder abandoned it mid-field.
      if (f.y0 == 0 || f.times.t_last > 0) last_strip = f.times.t_last;
    };
    auto keep = [](const Frame &f, PictureBuffer &p) { keep_dvr_picture(f, p, posted, last_strip); };
    g_radio = std::make_unique<Radio>(post, keep, FallbackRule::Phone);
    // A stream gap must not hide two pictures from both the screen and DVR.
    // The pilot's separate Hold torn lines setting is applied in setPicture.
    g_radio->set_conceal(false);
    // (after the radio, which its thread asks; no picture comes before the radio is opened)
    g_screen = std::make_unique<Screen>([] { return g_radio->usb_core(); }, &questRefresh);
  });
}

JNIEXPORT jstring JNICALL Java_com_fpvdroid_app_Native_usb3Switch(JNIEnv *env, jobject, jint fd) {
  std::string detail;
  const auto r = wsdr::request_usb3_fd(fd, &detail);
  std::string out = wsdr::usb3_switch_name(r);
  if (!detail.empty()) out += ": " + detail;
  return env->NewStringUTF(out.c_str());
}

JNIEXPORT jstring JNICALL Java_com_fpvdroid_app_Native_open(JNIEnv *env, jobject, jint fd) {
  std::lock_guard<std::mutex> l(g_api);
  try {
    g_radio->open(fd);
    g_screen->receiver_opened();
    return env->NewStringUTF("");
  } catch (const std::exception &e) {
    return env->NewStringUTF(e.what()[0] ? e.what() : "open failed");
  }
}

// Each call below that sends the picture elsewhere ends a clip being recorded (end_dvr_clip) before it does, so
// that no picture of what comes next goes into it.
JNIEXPORT void JNICALL Java_com_fpvdroid_app_Native_close(JNIEnv *, jobject) {
  std::lock_guard<std::mutex> l(g_api);
  end_dvr_clip();
  if (g_radio) g_radio->close();
  if (g_screen) g_screen->receiver_closed();
}

JNIEXPORT jboolean JNICALL Java_com_fpvdroid_app_Native_superspeed(JNIEnv *, jobject) {
  return g_radio && g_radio->superspeed();
}

// hdzero: what a frequency is watched as (HDZero, else analog)
JNIEXPORT void JNICALL Java_com_fpvdroid_app_Native_scan(JNIEnv *, jobject, jdouble prefer_hz, jboolean hdzero) {
  end_dvr_clip();
  if (g_radio) g_radio->scan(prefer_hz, hdzero ? Kind::Hdz : Kind::Analog);
  if (g_screen) g_screen->clear();
}

// fresh: another channel (the old picture goes at once), not the same one again after a settings change
JNIEXPORT void JNICALL Java_com_fpvdroid_app_Native_watch(JNIEnv *, jobject, jdouble hz, jboolean fresh,
                                                          jboolean hdzero) {
  if (fresh) end_dvr_clip();
  if (g_screen) g_screen->watch_requested(fresh);
  if (g_radio) g_radio->watch(hz, hdzero ? Kind::Hdz : Kind::Analog);
}

JNIEXPORT void JNICALL Java_com_fpvdroid_app_Native_idle(JNIEnv *, jobject) {
  end_dvr_clip();
  if (g_radio) g_radio->idle();
}

// The Spectrum tab: no picture while it sweeps, so the preview shows the channel's card (as in a scan), not a
// frame that looks live.
JNIEXPORT void JNICALL Java_com_fpvdroid_app_Native_sweep(JNIEnv *, jobject, jdouble lo_hz, jdouble hi_hz) {
  end_dvr_clip();
  if (g_radio) g_radio->sweep(lo_hz, hi_hz);
  if (g_screen) g_screen->clear();
}

JNIEXPORT jstring JNICALL Java_com_fpvdroid_app_Native_spectrum(JNIEnv *env, jobject, jdouble lo_hz, jdouble hi_hz) {
  const std::string s = g_radio ? g_radio->spectrum_json(lo_hz, hi_hz) : std::string("{}");
  return env->NewStringUTF(s.c_str());
}

#ifdef FPVDROID_QUEST_TOOLS
JNIEXPORT void JNICALL Java_com_fpvdroid_app_Native_streamTest(JNIEnv *, jobject, jint rate_sel, jdouble seconds) {
  end_dvr_clip();
  if (g_radio) g_radio->stream_test(rate_sel, seconds);
}
#endif

// The setters that return a jboolean: true when the radio says a watch must be started again to have the change.
JNIEXPORT jboolean JNICALL Java_com_fpvdroid_app_Native_setWatchRate(JNIEnv *, jobject, jint rate_sel,
                                                                     jboolean may_fall_back) {
  return g_radio && g_radio->set_watch_rate(rate_sel, may_fall_back);
}

JNIEXPORT jboolean JNICALL Java_com_fpvdroid_app_Native_setGain(JNIEnv *, jobject, jdouble db) {
  return g_radio && g_radio->set_gain(db);
}

// mode: 0 = Off (antenna A), 1 = Combine, 2 = Best (the cleaner antenna alone): Radio::set_diversity
JNIEXPORT void JNICALL Java_com_fpvdroid_app_Native_setDiversity(JNIEnv *, jobject, jint mode) {
  if (g_radio)
    g_radio->set_diversity(mode == 1 ? Diversity::Combine : mode == 2 ? Diversity::Best : Diversity::Off);
}

JNIEXPORT void JNICALL Java_com_fpvdroid_app_Native_setBlindSpotRepair(JNIEnv *, jobject, jboolean on) {
  if (g_radio) g_radio->set_blind_spot_repair(on);
}

JNIEXPORT jboolean JNICALL Java_com_fpvdroid_app_Native_setOffsetTuning(JNIEnv *, jobject, jboolean on) {
  return g_radio && g_radio->set_offset_tuning(on);
}

JNIEXPORT void JNICALL Java_com_fpvdroid_app_Native_setPicture(JNIEnv *, jobject, jboolean comb, jboolean smooth,
                                                             jint hold_frames, jboolean strips,
                                                             jboolean auto_levels, jboolean noise_filter,
                                                             jboolean weak_signal, jboolean prepare_analog) {
  PictureOpts p;
  p.comb = comb;
  p.smooth_lines = smooth;
  p.hold_frames = static_cast<uint8_t>(std::clamp<jint>(hold_frames, 0, 2));
  p.noise_filter = noise_filter;
  p.follow_carrier = weak_signal;
  g_progressive.store(strips, std::memory_order_relaxed);
  p.strips = strips || prepare_analog;
  p.auto_levels = auto_levels;
  if (g_radio) g_radio->set_picture(p);
}

JNIEXPORT jlong JNICALL Java_com_fpvdroid_app_Native_pictureGeneration(JNIEnv *, jobject) {
  return g_screen ? g_screen->picture_generation() : 0;
}

// Sample to swap return over the last second (render/latency.h), as JSON.
JNIEXPORT jstring JNICALL Java_com_fpvdroid_app_Native_latency(JNIEnv *env, jobject) {
  const std::string s = g_screen ? g_screen->latency_json() : std::string("{}");
  return env->NewStringUTF(s.c_str());
}

JNIEXPORT void JNICALL Java_com_fpvdroid_app_Native_setView(JNIEnv *, jobject, jfloat aspect, jint fit, jfloat scale) {
  if (!g_screen) return;
  ViewOpts v;
  v.aspect = aspect > 0 ? aspect : 4.f / 3;
  v.fit = fit == 1 ? Fit::Stretch : fit == 2 ? Fit::Crop : Fit::Fit;
  v.scale = std::clamp(scale, 0.2f, 3.f);
  g_screen->set_view(v);
}

JNIEXPORT void JNICALL Java_com_fpvdroid_app_Native_setBackdrop(JNIEnv *, jobject, jboolean on, jboolean now) {
  if (g_screen) g_screen->set_backdrop(on, now);
}

JNIEXPORT void JNICALL Java_com_fpvdroid_app_Native_setCardLabel(JNIEnv *env, jobject, jstring label) {
  if (g_screen) g_screen->set_card_label(jstring_of(env, label));
}

JNIEXPORT void JNICALL Java_com_fpvdroid_app_Native_setPreview(JNIEnv *, jobject, jint left, jint top, jint right,
                                                             jint bottom, jfloat radius) {
  if (!g_screen) return;
  const float w = static_cast<float>(std::max(0, right - left)), h = static_cast<float>(std::max(0, bottom - top));
  g_screen->set_preview(Preview{Rect{static_cast<float>(left), static_cast<float>(top), w, h}, std::max(0.f, radius)});
}

#ifdef FPVDROID_QUEST_TOOLS
// fd: the file the samples go into, from where it stands (-1: PREFIX.pk48; Radio::record). The radio has a descriptor of
// its own: the app may close this one at once.
JNIEXPORT void JNICALL Java_com_fpvdroid_app_Native_record(JNIEnv *env, jobject, jdouble seconds, jstring prefix, jint fd) {
  const std::string p = jstring_of(env, prefix);
  if (!g_radio) return;
  if (fd < 0) return g_radio->record(seconds, p);
  const int own = fcntl(fd, F_DUPFD_CLOEXEC, 0);
  Recording::File file(own >= 0 ? fdopen(own, "wb") : nullptr);
  if (own >= 0 && !file) close(own);  // fdopen only takes ownership on success
  g_radio->record(seconds, p, std::move(file));
}

// How the IQ recording stands (Radio::recording_json), polled by the app's IQ capture, the radio open or not.
JNIEXPORT jstring JNICALL Java_com_fpvdroid_app_Native_recording(JNIEnv *env, jobject) {
  const std::string s = g_radio ? g_radio->recording_json() : std::string("{}");
  return env->NewStringUTF(s.c_str());
}
#endif

// HDZero's OSD font (the goggles' BTFL_000.bmp, as Bitmap.getPixels gives it: 0xAARRGGBB, w x h), drawn over its pictures
// (dsp/hdz/osd_draw.h). False: no radio, or too small a font.
JNIEXPORT jboolean JNICALL Java_com_fpvdroid_app_Native_setOsdFont(JNIEnv *env, jobject, jintArray argb, jint w, jint h) {
  if (!g_radio || !argb || w <= 0 || h <= 0 || w > env->GetArrayLength(argb) / h) return false;
  std::vector<uint32_t> px(size_t(w) * h);
  env->GetIntArrayRegion(argb, 0, jsize(px.size()), reinterpret_cast<jint *>(px.data()));
  return !env->ExceptionCheck() && g_radio->set_osd_font(px.data(), w, h);
}

JNIEXPORT void JNICALL Java_com_fpvdroid_app_Native_setOsd(JNIEnv *, jobject, jboolean on) {
  if (g_radio) g_radio->set_osd_shown(on);
}

JNIEXPORT void JNICALL Java_com_fpvdroid_app_Native_setHdzHide(JNIEnv *, jobject, jboolean on) {
  if (g_radio) g_radio->set_hdz_hide(on);
}

JNIEXPORT jstring JNICALL Java_com_fpvdroid_app_Native_status(JNIEnv *env, jobject) {
  const std::string s = g_radio ? g_radio->status_json() : std::string("{\"open\":false}");
  return env->NewStringUTF(s.c_str());
}

JNIEXPORT void JNICALL Java_com_fpvdroid_app_Native_setSurface(JNIEnv *env, jobject, jobject surface) {
  if (!g_screen) return;
  g_screen->set_window(surface ? ANativeWindow_fromSurface(env, surface) : nullptr);
}

JNIEXPORT void JNICALL Java_com_fpvdroid_app_Native_setDisplayRefresh(JNIEnv *, jobject, jfloat hz) {
  if (g_screen) g_screen->set_display_hz(hz);
}

JNIEXPORT void JNICALL Java_com_fpvdroid_app_Native_setFramePacing(JNIEnv *, jobject, jboolean enabled) {
  if (g_screen) g_screen->set_frame_pacing(enabled);
}

#ifdef FPVDROID_QUEST_TOOLS
JNIEXPORT void JNICALL Java_com_fpvdroid_app_Native_testCard(JNIEnv *, jobject, jboolean on) {
  if (on) {
    card_start();
  } else {
    card_stop();
    if (g_screen) g_screen->clear();
  }
}
#endif

// Cut off both sinks before the USB worker closes the old receiver. A
// picture rejected by Screen can still reach the keeper with shown_id 0.
JNIEXPORT void JNICALL Java_com_fpvdroid_app_Native_receiverInterrupted(JNIEnv *, jobject, jboolean active) {
  if (active) end_dvr_clip();
  if (g_screen) g_screen->receiver_interrupted(active);
}

}  // extern "C"
