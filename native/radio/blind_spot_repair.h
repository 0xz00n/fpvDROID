// fpvDROID radio: Blind spot repair (the Signal tab's setting): the adapter's DC filter undone on the watched
// stream, each antenna's samples by a stage of their own (dsp/dc_restore.h has what the filter does to a picture,
// and the undoing), ahead of the combiner. What is the radio's about it is here:
//  - Whether. The setting, and the debug switch (KP_DC: off leaves the filter as it is whatever the setting
//    says, to see what undoing it does); and only where the chip's DC point is near enough the carrier for its
//    stripes to be in the picture (DcRestore::kNearHz: always at 20 MS/s, at 40 MS/s without off-centre tuning).
//    Taken up with the next bank: no retune.
//  - A new stream (another carrier or rate, a watch started again) has the stages start afresh. What they have
//    measured of the adapter, its time constant at each gain, stays: they are the process's, like the Radio.
//  - The gain. The chip's filter is not as long at every gain, and each stage keeps what it measured at each one
//    (DcRestore::at_gain). They are told the gain each bank was taken at, as the chip stamps it (Radio::bank_gain;
//    while a change is under way, the gain before it), whether they are at work or not.
//  - The log, every kLookMs while at work, by path A's stage: the time constant, once a measurement has moved it
//    by a twentieth; the chip's gain stepping (its own control, KP_APP_GAIN=0: the stage stands aside meanwhile)
//    and keeping still again; and a signal too strong for the adapter: over half of the samples clipped since the
//    last look, until it is under a tenth.
//
// The setting and the debug switch are for any thread; the rest is the DSP thread's. The clock is the caller's, in
// ms of one steady clock.
#pragma once
#include <atomic>
#include <complex>
#include <cstdint>
#include <vector>

#include "dc_restore.h"

namespace kp {

using cf = std::complex<float>;

class BlindSpotRepair {
public:
  static constexpr int64_t kLookMs = 2000;  // the stages' numbers are looked at this often, for the log

  // ---- any thread
  // The setting (on, unless a phone short of processing does without), and the debug switch.
  void set_wanted(bool on) { _wanted.store(on, std::memory_order_relaxed); }
  void set_allowed(bool on) { _allowed.store(on, std::memory_order_relaxed); }

  // ---- the DSP thread
  // What a bank's samples were taken with: the stream's rate, the carrier's offset from the hardware centre, which
  // is the chip's DC point (Hz), and the gain the bank was taken at (dB).
  struct Stream {
    double fs, shift_hz, gain_db;
  };
  // The next bank is of a new stream.
  void new_stream() { _on = false; }
  // Whether a bank of a stream whose carrier is shift_hz off its centre is to be repaired: the setting, the debug
  // switch, and the DC point near enough the carrier. Asked once a bank, by a caller that has to know before it
  // lays the samples out, and handed to bank() as `on`.
  bool wanted(double shift_hz) const;
  // A watched bank, taken at t_ms: path A's samples, and path B's where the two are to be combined (null: A
  // alone). In place. Not on: the samples are not looked at (they need not be the bank's), and the stages are only
  // told the gain.
  void bank(const Stream &s, bool on, int64_t t_ms, std::vector<cf> &a, std::vector<cf> *b);

private:
  void log_news(const DcRestore::Stats &s);

  std::atomic<bool> _wanted{true}, _allowed{true};
  DcRestore _path[2];     // path A's, path B's
  bool _on = false;       // at work, as of the last bank
  double _gain_db = -1;   // the gain the stages were last told of
  // what the log has said
  int64_t _look_ms = 0;   // when the stages' numbers were last looked at
  double _tau_us = DcRestore::kTauS * 1e6;  // the time constant as last logged (or as taken up at a change of gain)
  uint64_t _seen = 0, _clipped = 0;         // path A's samples seen and clipped as of the last look
  bool _overload = false, _stepping = false;
};

}  // namespace kp
