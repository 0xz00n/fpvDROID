// fpvDROID radio: the adapter's gain, by hand or left to the app ("Auto").
//
// The chip's own gain control is made for Wi-Fi frames. With it on, the chip's frame detector takes an FM video
// signal for the start of a frame about once a line: the gain steps (up to some 13 dB, for 12 us, and back;
// thousands of times a second). Each step leaves an offset behind the chip's DC filter, decaying over some 4 us at
// the stream's zero frequency. Where the signal is no larger than that offset the discriminator follows the offset
// in place of the signal: black streaks across the picture (at 20 MS/s the stream's zero frequency is under
// blanking). So the chip's control is never on: Auto is a gain the app picks and writes to the chip, as Manual is.
//
// An analog watch's pick is one of three rungs, kTop, kMid and kLow, 15 dB apart:
//   kTop (30 dB)  where every watch of a new carrier starts, where a weak signal is received, and where a watch at
//                 40 MS/s with off-centre tuning stays (below). MEASURED (Pixel 8 Pro, 20 MS/s, a weak NTSC carrier
//                 at the noise, 2026-12-10): the receiver's noise seen from its input is 2.5 dB lower at 22 dB than
//                 at 15, 5.5 to 6 dB lower at 30 and no lower at 40. At 15 dB most of the noise is added after the
//                 gain (the converter and what follows); from 30 on it is the input's own, amplified. Those 6 dB
//                 were the difference between snow (15 dB: 1.9 % of lines locked) and a clear picture in colour
//                 (30 dB: 10 to 48 %).
//   kMid (15 dB), kLow (0 dB)  for a signal too strong for kTop, and for one too strong even for kMid (a
//                 transmitter close by).
// A gain too low costs the picture, and suddenly: a quad flown behind a wall loses 20 to 30 dB from one moment to the
// next, and a stream left at a low rung then is snow, where the pilot crashes. A gain too high costs colour: the
// stream is held at the receiver's ceiling, and at 20 MS/s that is 2 to 5 times the colour noise, with the picture
// still locked. So the gain goes UP at once, and DOWN after a second at the ceiling, backing off when a step down is
// undone soon. At 40 MS/s with off-centre tuning it stays at kTop (below).
//
// The sizes are the stream's (counts rms, less its DC line) at the rung in use. MEASURED on a model of a weak
// carrier (a strong recording scaled down into the receiver's noise at the rung and decoded, which draws the real weak
// recordings' pictures right; logs/rev40/impl/gain2.md): the receiver's noise is some 3 counts at kMid and kLow; the
// lock goes under 6 dB over it (7 counts); the picture is 1.5 times noisier than a clean one at 15 dB over it (18
// counts at kMid, 15 at kLow); at 24 dB (50 counts) luma is within 7 % of clean and the colour within 20 %.
// Up at once: a reading, or a glance of kGlanceMs, at most kDeep (18 counts: where the picture suffers at kMid) takes
// the gain up on the first look that shows it, two rungs from kLow. The glance is for the wall: a stream that has
// collapsed is answered within one to two glances and the chip's write, not a whole reading later. A 50 ms reading's
// own noise is a fraction of a dB at any of these sizes; what a single look can be fooled by is a multipath null
// (20 dB, 30 to 120 ms), and a null of a stream that the rung above would have over its ceiling (142 counts and over)
// reads under kDeep only for streams within 2 dB of that, where a needless step up costs little colour.
// Up soon: kUpReadings readings in a row (0.15 s) at most kUp. Three, because a null of up to 120 ms cannot fill
// three readings, and a fade that lasts longer is followed. What the quick step costs: a strong signal with short dips
// steps up with each of them, and the rung above then has it over the ceiling until the wait down has run. On the
// tests' model with 25 dB dips of 0.3 s, a dip every 6 s takes 2 steps a dip (the wait down backed off to kDownMaxMs:
// over the ceiling 4 s of every 6), and a dip every 3 or 4 s holds the gain a rung too high (each dip starting the
// wait down again: over the ceiling some 90 % of the time). That is colour noise, never a picture left at a low rung;
// a wait of a second there took 1 or 2 steps in all, but stepped up 0.85 s later on the laps and swings. kUp is where
// the rung above has room (x 5.62: 281 counts, 9 dB under kDown, so a stream that has just gone up does not stand
// near the line), and where the picture stops being clean (24 dB over the noise: up to there the rung above takes
// the colour back from 20-50 % more noise to clean). A higher line keeps more fade margin at a lower rung, but the
// glance already gives a collapse its step, and on the test traces (native/tests/gain_tests.cpp) a line of 70, 100 or
// 140 cuts no time too low and only adds steps and time over the ceiling: a strong signal (+9) with 20 dB fades 24
// steps and 86 s over the ceiling in 2 min at 70, against 1 step and 1 s at 50; a level swinging -8 / +8 dB (at 100)
// 4 to 50 steps in 10 min, against 1.
// Down after kDownMs: once the stream has stood at kDown or more for down_wait (kDownMs at first), readings under kDown
// taking back kLeak times their time (a multipath null does not start the wait again), and a dip that the rung below
// would answer with a step up starting it again: such a signal needs this rung. kDownMs is twenty readings, so a
// blip over the ceiling or a null never makes a step; what it does let through is a pass close by the receiver (over
// the ceiling 1 to 3 s): a step down and one back up as the pass ends. With the step up at once that costs nothing,
// where a longer wait left the picture's colour at the ceiling for the whole pass. A step down undone by a step up
// within kBounceMs doubles the wait, up to kDownMaxMs, and a step down that holds kBounceMs has it back at kDownMs:
// laps of 2 s passes take steps for the first two or three, then none; a level that stays over the ceiling longer
// than kDownMaxMs at a time is followed down and up every time. kBounceMs is a little over kDownMaxMs: a step down
// that outlasts the longest wait was right. On the test traces, against the 3 s that doubled to 48 s (30 s to count
// as held): 55 % less time over the ceiling (2125 -> 961 s on the 79 traces of the rule), the same time too low
// (0.4 s: the chip's late writes and the glances), twice the steps (153 -> 326: passes, laps, swings and strong
// signals with deep fades step where they waited). 0.5 s takes another 9 % off the time over the ceiling for 5 % more
// steps (6 to 8 for the laps, against 4 to 5); 2 s keeps 28 % more of it; a ceiling of 8 s has 11 % fewer steps and
// 1 % more time over it, one of 2 s steps for every lap; 10 or 30 s to count as held keep 7 or 19 % more.
// The ceiling, kDown: the chain does not clip at the converter: ahead of it a limiter on I and on Q holds the stream
// to some 1230 to 1380 counts rms (1260 at 40 MS/s), softly: linear to about 750 counts a component. MEASURED (Pixel
// 8 Pro, 2026-12-10; logs/rev40/impl/gain.md): luma hardly minds the limiter (px-20-30, 2.7 dB over: 4.7 levels of
// noise against 4.5 at 15 dB; the VTX next to the phone, 23 to 33 dB over: 6 to 13 % more), but at 20 MS/s the
// COLOUR does: in the picture's dark parts Cb 24.8 and Cr 19.6 levels of noise at 2.7 dB over, against 6.1 and 3.7 at
// 15 dB on the same carrier. A model of the limiter, put on the 15 dB recording at more and more gain, has the dark
// parts' colour noise as it was up to a stream of 780 counts, 3 % more at 860, 11 to 15 % at 940, 30 to 40 % at 1010
// and 65 to 80 % at 1080; it draws less than the real limiter does (16.5 against 24.8 at 2.7 dB over), so kDown is
// where the model shows nothing. The size is the reading: what is over the line is in the limiter whatever the rate.
//
// Held at kTop: a stream of kHoldFs with the carrier kHoldHz or more off its 0 Hz (stream_is(), from the banks' own
// rate and shift_hz). The limiter's colour harm depends on where the carrier sits in the stream, not on the rate
// (logs/rev40/impl/delimit.md): a carrier squared on I and Q has its angle off by an error at four times its
// frequency off 0 Hz, and the levels whose four times land in the colour band are the ones within about 1.2 MHz of
// 0 Hz. At 20 MS/s the carrier is 2 MHz off and those are the dark greys; at 40 MS/s off-centre tuning puts it 5 to
// 7.5 MHz off (Radio::offset_centre), and the levels from blanking up stay clear of it (but for the whites when the
// carrier is 5 MHz under the centre). MEASURED (Pixel 8 Pro, 2026-12-10): the VTX next to the phone at 30 dB,
// 40 MS/s, 7 MHz off, the stream 25 dB over the ceiling: the colour noise 7 % more than at 0 dB, luma no worse. A model
// of the limiter (logs/rev40/impl/gain3.md) brackets that recording when it limits at 160 MS/s (+17 %) or 320 MS/s
// (+1 %) ahead of the 40 MHz band, and not at 80 MS/s (1.9 times) or at 40 MS/s (2.3 times in the bright parts, where
// the real one has 10 % more). At 160 MS/s it puts a darker scene, 7 MHz off, at +1 % at 6 dB over the ceiling (a VTX
// across a room), +5 % at 17, +20 % at 25 and +32 % at 35 (beside the receiver), the bright parts a little more;
// 5 MHz under the centre (the whites nearest 0 Hz) at +31 to +45 % from 17 to 35 dB over, the bright parts 1.5 to 1.7
// times (2.3 on the close scene at 25 dB over). The hold gives that colour noise up for never standing at a lower rung
// when the signal drops (behind a wall). kHoldHz is under the 5 MHz the tuning gives at its nearest; nearer is worse
// on the model (3.5 MHz off: the colour lost on one side, the whites 2.8 times on the other). With off-centre tuning
// off (the carrier on 0 Hz), at 20 MS/s, and after a fallback from 40 to 20 MS/s (from kTop, the reading begun
// again) the steps above apply.
//
// The readings leave the stream's own DC line out (each path's samples less their mean of the reading before). It
// is added after the gain, about 10 counts at every gain: 89 % of a weak stream's power at 15 dB, where the carrier
// and the noise are 3.5 counts rms. A reading is of both paths when both are in use, and the stronger path decides:
// the gain is the same for both (wifi-sdr writes each path's register in turn).
//
// A reading takes only banks the chip captured at the app's pick: wifi-sdr stamps each bank with the gain it has
// (BankMeta::gain_db; none while a change is under way, from the write until the banks queued behind it have gone).
// Banks from before a change, or taken while the chip has not yet got it (a write held up, or tried again), are not
// read, so they cannot be answered with a second step.
//
// A change of gain must not cost picture: the radio has it written to the chip while the stream runs (one register
// for each antenna: wifi-sdr's live gain, StreamCfg::live_igi), never by starting the stream again, which would drop
// 150 ms of samples. What a step does to the samples: the carrier's size changes by the step's ratio from one sample
// to the next, and the mixer's offset, which is ahead of the gain, steps with it; the chip's DC filter takes that
// step out again over its time constant (some 5 us). The discriminator minds neither: the video's levels are in the
// carrier's frequency, which the gain does not move, so the decoder is not told. Nor can the step be put into the
// vertical blanking: the chip takes the new gain as it captures one of the next banks, which may be anything up to
// the queue of banks on their way (tens of ms), and path B's register a few banks after path A's. MEASURED on a
// model of a step put into a strong recording (both ways, the offset's step up to 150 counts; logs/rev40/impl/gain.md):
// no line is drawn (the step's own picture within 3.7 levels); with Blind spot repair on, the pictures differ from a
// stream that had the new gain all along by 1 to 3 levels for 0.4 s or so while the repair settles at the new size.
// Blind spot repair keeps a time constant for each gain (blind_spot_repair.h), and is told the gain from the same
// stamps.
//
// An HDZero watch has another pick: its OFDM is not of one size, and the gain follows the samples' level (hdz_gain.h).
// Whose the gain is, and how a change reaches the chip, are the same.
//
// Whose the gain is, is kept here too, so that the radio only asks (for_tune) and feeds (watch):
//   by hand           the Gain setting holds it, for a watch and for a scan alike;
//   left to the app   the pick above for the carrier being watched (HDZero's for an HDZero watch); a scan, a sweep
//                     and the stream test have kScan;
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
  static constexpr double kTop = 30, kMid = 15, kLow = 0;  // dB on wifi-sdr's scale (RxSettings::gain_db)
  static constexpr double kRung = 15;                      // dB from one to the next
  // A scan, a sweep and the stream test, and the adapter as it is opened: the gain the chip idles at with its own
  // control on (IGI 0x40, what wifi-sdr's bring-up leaves). Weak carriers have been found with it all along.
  static constexpr double kScan = 15;
  static constexpr int64_t kWindowMs = 50;  // a reading of the stream (125,000 samples looked at, at 20 MS/s)
  static constexpr int64_t kGlanceMs = 10;  // a glance, for a collapse alone
  static constexpr float kDeep = 18;        // counts rms, less the DC line: the picture suffers, up at once
  static constexpr float kUp = 50;          // counts rms: the rung above has room (x 5.62: 281, 9 dB under kDown)
  static constexpr int kUpReadings = 3;     // readings in a row at most kUp before the gain goes up (0.15 s)
  static constexpr float kDown = 800;       // counts rms: at the ceiling from here
  static constexpr int64_t kDownMs = 1000, kDownMaxMs = 4000;  // at the ceiling this long before a step down
  static constexpr int kLeak = 2;              // a reading under kDown takes back this many times its time
  static constexpr int64_t kBounceMs = 5000;   // a step up this soon after a step down undoes it
  // A stream of this rate or more with the carrier this far or further off its 0 Hz: kTop, held
  static constexpr double kHoldFs = 40e6, kHoldHz = 4.5e6;
  static constexpr double kStampDb = 1;        // a bank's stamp within this of the pick is the pick (0.95 dB steps)
  static constexpr int kStride = 8;            // every so many samples are looked at
  static constexpr double kSameCarrierHz = 1e6;  // a watch within this of the last one is of the same carrier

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
  // An analog watch of the carrier at hz begins. Another carrier than the last one watched: kTop again, and nothing
  // known of its level. The same one: the rung it had.
  void watch_started(double hz);
  // The watched stream as its banks give it: its rate, and the carrier's distance from its 0 Hz (the bank's
  // shift_hz). At kHoldFs with the carrier kHoldHz or more off, the app's pick is kTop and stays there (held()); a
  // change either way starts the reading over.
  void stream_is(double fs, double shift_hz);
  bool held() const { return _held; }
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
  // What a reading is made from: a path's sums over the samples looked at, of I, of Q and of I^2 + Q^2, and how
  // many those were (the DC line is taken off in watch(), from the sums).
  struct Looked {
    float s1r = 0, s1i = 0, s2 = 0;
    size_t n = 0;
  };
  // The samples looked at among the n at iq (the first, then every stride-th), added to `to` in their order. So a
  // bank can be looked through a stretch at a time, each stretch but the last a whole number of kStride samples,
  // or from its samples to look at picked out beforehand (stride 1): the sums are the ones of the whole bank looked
  // through at once, to the last bit.
  static void look(const std::complex<float> *iq, size_t n, Looked &to, size_t stride = kStride);
  // A bank of the watched stream as the chip gave it: what look() made of path A, and of path B when both are in
  // use (b: null when path A is used alone), taken at t_ms with the gain at_db (the chip's stamp; < 0: not known, a
  // change under way). True: the app's pick has changed, and the receiver is to be given for_tune(true), the gain
  // alone. The stream is read whoever has the gain (size()); while the gain is the app's, only banks at its pick are,
  // and it is only then ever moved.
  bool watch(const Looked &a, const Looked *b, double at_db, int64_t t_ms);
  // the app's pick for the carrier being watched
  double picked_db() const { return _hdz ? _hdz->gain() : _c.db; }
  // The last reading's size (or the glance's that took the gain up): the stronger path's, less its DC line (counts
  // rms).
  float size() const { return _c.size; }

private:
  // One path's reading and glance under way, and its DC line as of the last reading.
  struct Path {
    double s1r = 0, s1i = 0, s2 = 0, g2 = 0;
    float dc_r = 0, dc_i = 0;
    size_t n = 0, gn = 0;
    void add(const Looked &l);
    void restart() { s1r = s1i = s2 = 0, n = 0; }
  };
  // What is known of the carrier being watched, and the reading under way.
  struct Carrier {
    double db = kTop;
    Path path[2];
    int64_t t0 = -1, g0 = -1;     // when the reading, the glance, under way began (< 0: with the next samples read)
    int low_n = 0;                // readings in a row at most kUp
    int dip_n = 0;                // readings in a row that the rung below would have at most kUp
    int64_t over_ms = 0;          // time at the ceiling, less what readings under it took back
    int64_t down_ms = -1;         // when the gain last went down (< 0: never, or undone or held since)
    int64_t down_wait = kDownMs;  // how long the stream must be at the ceiling
    float size = 0;
  };
  bool step_up(int64_t t_ms);
  void next_window(int64_t t_ms);
  void changed();
  // The gain is the app's to move: not held by hand, nor given to the chip's own gain control (set_enabled).
  bool ours() const { return automatic() && _enabled.load(); }

  std::atomic<double> _hand_db{-1};        // set_by_hand()
  std::atomic<bool> _enabled{true};        // set_enabled()
  std::atomic<double> _asked_db{kScan};    // for_tune()
  Carrier _c;
  double _hz = 0;  // the carrier _c is of
  bool _held = false;  // stream_is()
  std::optional<HdzGain> _hdz;  // the pick of the HDZero watch that is on (none: an analog watch's, _c)
};

// The gain a watched bank was taken at, from the chip's stamps (wifi-sdr's BankMeta::gain_db, on its 0.95 dB steps):
// the gain asked when the stamp is within GainControl::kStampDb of it, else the whole dB, as the gains asked are. A
// bank with none (a change under way: from the write until the banks queued behind it have gone) has the last
// stamped bank's of the same stream. wifi-sdr stamps the first bank of every stream, and goes on stamping the gain
// from before a change until the write; so a bank taken before the chip has a new gain never reads as at it, and a
// step is never answered twice (GainControl::watch reads only banks at its pick). The radio's DSP thread's.
class StampedGain {
public:
  // A bank's stamp (< 0: none) and stream (wifi-sdr's generation), with the gain last asked for. The gain it was taken
  // at, or -1: not known (no bank of this stream stamped yet: the chip's own gain control never stamps).
  double of(double stamp, uint32_t gen, double asked) {
    if (stamp >= 0) {
      _db = std::fabs(stamp - asked) < GainControl::kStampDb ? asked : std::round(stamp);
      _gen = gen;
      return _db;
    }
    return _gen == gen ? _db : -1;
  }

private:
  double _db = -1;      // the last stamped bank's gain
  uint32_t _gen = ~0u;  // and its stream
};

}  // namespace kp
