// fpvDROID radio: the adapter's gain, by hand or left to the app ("Auto").
//
// The chip's own gain control is made for Wi-Fi frames. With it on, the chip's frame detector takes an FM video
// signal for the start of a frame about once a line: the gain steps (up to some 13 dB, for 12 us, and back;
// thousands of times a second). Each step leaves an offset behind the chip's DC filter, decaying over some 4 us at
// the stream's zero frequency. Where the signal is no larger than that offset the discriminator follows the offset
// in place of the signal: black streaks across the picture (at 20 MS/s the stream's zero frequency is under
// blanking). Where it is larger the steps are noise in the picture. And the stepping buys nothing: an FM signal has
// one size and only must not be clipped, and it stands as far over the noise in the chip's idle gain as in the
// raised one (measured in both states of the same recordings).
//
// So Auto is a fixed gain with the frame detector off, like Manual, and this picks it:
//   kHigh  the gain the chip idles at with its own control on (IGI 0x40, what wifi-sdr's bring-up leaves; with no
//          signal the stream has the same size, 29 counts, under the chip's control and under this): weak signals
//          have been received with it all along.
//   kLow   the chip's least, while the stream is clipped at kHigh (a transmitter a metre or two away).
// Clipped is read from the samples' shape, sum(I^4 + Q^4) / sum((I^2 + Q^2)^2): 3/4 for a signal of one size at any
// phase, and for noise; less once I and Q are cut off at a limit and the round carrier turns into a square. Where
// the chip's limits are need not be known (they differ from gain to gain). On recordings: clipped ones read
// 0.67-0.70, the others 0.749-0.78.
// Back up to kHigh once the stream, as kHigh would show it, has stayed under kMargin of the size it was clipped at
// for kUpMs. A step up that is clipped again within kBounceMs halves the margin for the next one.
//
// A change of gain must not cost picture: the radio has it written to the chip while the stream runs (one register
// for each antenna: wifi-sdr's live gain, StreamCfg::live_igi), never by starting the stream again, which
// would drop 150 ms of samples. What a change does show is the line it falls in, for a few microseconds (one
// step's offset, as above). That is why the times below are short.
//
// An HDZero watch has another pick: its OFDM is not of one size, and the gain follows the samples' level (hdz_gain.h).
// Whose the gain is, and how a change reaches the chip, are the same.
//
// The stream's size with no signal, for scale (Pixel 8 Pro, 20 MS/s, counts rms, with the stream's own DC line of
// about 10 in it): 0 dB 10, 5 dB 12.5, 10 dB 20, 15 dB 29, 20 dB 57, 30 dB 128, 40 dB 393.
//
// Whose the gain is, is kept here too, so that the radio only asks (for_tune) and feeds (watch):
//   by hand           the Gain setting holds it, for a watch and for a scan alike;
//   left to the app   the pick above for the carrier being watched (HDZero's for an HDZero watch); a scan, a sweep
//                     and the stream test have kHigh;
//   the chip's own    never, but for the debug switch KP_APP_GAIN=0 (to see its steps beside the app's gain).
//
// The clock is the caller's, in ms of one steady clock. The Gain setting, the debug switch, automatic() and
// asked_db() are for any thread; the rest is the DSP thread's.
#pragma once
#include <atomic>
#include <cmath>
#include <complex>
#include <cstddef>
#include <cstdint>
#include <optional>

#include "hdz_gain.h"

namespace kp {

class GainControl {
public:
  static constexpr double kHigh = 15, kLow = 0;  // dB on wifi-sdr's scale (RxSettings::gain_db)
  // A clipped stream has its gain down a tenth of a second on, and gets it back under half a second after there is
  // room.
  static constexpr int64_t kWindowMs = 50;       // a reading of the stream (125,000 samples looked at, at 20 MS/s)
  static constexpr int kClippedWindows = 2;      // clipped readings in a row before the gain goes down
  static constexpr int64_t kUpMs = 400, kBounceMs = 5000;
  static constexpr int64_t kSettleMs = 100;      // after a change nothing is read: samples from before it are on their
                                                 // way, and the chip may take a few tries to have the new gain
  static constexpr float kClipped = -0.01f;      // the shape, less 3/4: clipped under this ...
  static constexpr float kClipSize = 250;        // ... on a stream at least this large (counts rms)
  static constexpr float kMargin = 0.5f, kMinMargin = 0.125f;
  static constexpr int kStride = 8;              // every so many samples are looked at
  static constexpr double kSameCarrierHz = 1e6;  // a watch within this of the last one is of the same carrier
  // How much larger the stream is at kHigh than at kLow.
  static float high_over_low() { return static_cast<float>(std::pow(10.0, (kHigh - kLow) / 20)); }

  // What the receiver is given (wifi-sdr's RxSettings::agc and gain_db; this builds without its header).
  struct Setting {
    bool chip;  // the chip's own gain control
    double db;  // otherwise: fixed at this
  };

  // ---- any thread
  // The Gain setting: db >= 0 holds the adapter there; below 0 leaves the gain to the app (as at the start).
  // True: that is a change, which the next tune takes up.
  bool set_by_hand(double db) { return _hand_db.exchange(db) != db; }
  // The debug switch (KP_APP_GAIN): off, a gain left to the app goes to the chip's own gain control instead, as
  // it did before there was this. From the next tune.
  void set_enabled(bool on) { _enabled = on; }
  bool automatic() const { return _hand_db.load() < 0; }  // the Gain setting leaves it to the app
  double asked_db() const { return _asked_db.load(); }    // the gain the receiver was last given (for_tune)

  // ---- the DSP thread
  // An analog watch of the carrier at hz begins. Another carrier than the last one watched: kHigh again, and nothing
  // known about where it clips.
  void watch_started(double hz);
  // An HDZero watch begins: the app's pick is HdzGain's until the next analog watch, from HdzGain::kStart, up to the
  // receiver's top gain max_db. What is known of the analog carrier watched last stays.
  void hdz_watch_started(double max_db) { _hdz.emplace(max_db); }
  // One stretch's level of the HDZero watch (rms: HdzGain::update). True: the app's pick has changed, as watch()
  // says it. Like the analog pick it only moves while the gain is the app's.
  bool hdz_level(double rms) {
    if (!_hdz || !ours()) return false;
    const double before = _hdz->gain();
    return _hdz->update(rms) != before;
  }
  // What the receiver is to be given: at a tune, and after watch() has said true. watching: for the carrier being
  // watched; otherwise for a scan, a sweep or the stream test.
  Setting for_tune(bool watching);
  // What a reading is made from: sums over the samples looked at, of I^4 + Q^4, of (I^2 + Q^2)^2 and of I^2 + Q^2,
  // and how many those were.
  struct Looked {
    float s4 = 0, p2 = 0, pw = 0;
    size_t n = 0;
  };
  // The samples looked at among the n at iq (the first, then every stride-th), added to `to` in their order. So a
  // bank can be looked through a stretch at a time, each stretch but the last a whole number of kStride samples,
  // or from its samples to look at picked out beforehand (stride 1): the sums are the ones of the whole bank looked
  // through at once, to the last bit.
  static void look(const std::complex<float> *iq, size_t n, Looked &to, size_t stride = kStride);
  // A bank of the watched stream as the chip gave it (either path), taken at t_ms: what look() made of it. True:
  // the app's pick has changed, and the receiver is to be given for_tune(true), the gain alone. The stream is read
  // whoever has the gain (shape(), size()); it is only ever moved while it is left to the app.
  bool watch(const Looked &looked, int64_t t_ms);
  // the app's pick for the carrier being watched
  double picked_db() const { return _hdz ? _hdz->gain() : _c.low ? kLow : kHigh; }
  // The last reading: the shape less 3/4, and the stream's size (counts rms).
  float shape() const { return _c.shape; }
  float size() const { return _c.size; }

private:
  // What is known of the carrier being watched, and the reading under way.
  struct Carrier {
    bool low = false;
    double s4 = 0, p2 = 0, pw = 0;  // the reading under way
    size_t n = 0;
    int64_t t0 = -1;         // when it began (< 0: with the next samples)
    int64_t settle_ms = 0;   // nothing is read before this
    int64_t up_ms = -1;      // when the gain last went up (< 0: never)
    int clipped_n = 0, calm_n = 0;
    float clip_size = 0;     // the stream's size at kHigh when it was found clipped
    float margin = kMargin;
    float shape = 0, size = 0;
  };
  void next_window(int64_t t_ms);
  void changed(int64_t t_ms);
  // The gain is the app's to move: not held by hand, nor given to the chip's own gain control (set_enabled).
  bool ours() const { return automatic() && _enabled.load(); }

  std::atomic<double> _hand_db{-1};        // set_by_hand()
  std::atomic<bool> _enabled{true};        // set_enabled()
  std::atomic<double> _asked_db{kHigh};    // for_tune()
  Carrier _c;
  double _hz = 0;  // the carrier _c is of
  std::optional<HdzGain> _hdz;  // the pick of the HDZero watch that is on (none: an analog watch's, _c)
};

}  // namespace kp
