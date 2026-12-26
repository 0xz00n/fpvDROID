// fpvDROID radio: one analog watch's decoder, on two threads after the DSP thread, which makes one stream of the
// antennas (radio_watch.cpp):
//   demod thread   that stream through the front end and the discriminator (FrontEnd::demod)
//   decode thread  the discriminator's output to pictures (FrontEnd::decode)
// Three threads for the three, because one core does not do two of them on every signal. On an LG G7 at 40 MS/s
// combining both antennas takes 12 % of a fast core, demodulating 10, but 25 to 33 while a weak signal's carrier is
// followed (carrier_track.h), and decoding 36 to 43; of a slow core combining and demodulating take 32 and 78 % in a deep
// fade.
//
// An AnalogWatch is one watch of one stream: a carrier and a rate. Its threads start with it and end with it, so nothing
// of a watch outlives it: the radio makes one with the watch's first bank, another when the stream becomes another
// (40 MS/s given up for 20), and lets it go with the watch (HdzWatch is the same for HDZero).
#pragma once
#include <algorithm>
#include <atomic>
#include <cstdint>
#include <iosfwd>
#include <mutex>
#include <string>
#include <thread>

#include "analog_queue.h"
#include "bank_holes.h"
#include "frame_gate.h"
#include "video.h"

namespace kp {

class AnalogWatch {
public:
  struct Setup {
    double fs, shift_hz;  // the stream's rate, and where the carrier is in it, from its centre
    DecoderOpts opts;
    bool fast_cores;      // its threads kept off the slowest cores (thread_placement.h)
  };
  // The watch as the status and the log show it. As made: a watch before its first bank.
  struct Status {
    DecoderStats video;
    float fps = 0;
    double load_demod = 0, load_decode = 0;           // each thread's share of its time
    uint64_t dropped_demod = 0, dropped_decode = 0;   // blocks lost to each full queue
    double load() const { return std::max(load_demod, load_decode); }  // the busier thread's
    // The keys every watch has in the radio's status that are its own to fill ("decode_load": the busier of its
    // threads; "video"; the rest is the Radio's), and "demod_load", the thread "Weak signal recovery" fills. Each
    // begins with a comma.
    void json(std::ostream &o) const;
    std::string log() const;  // the same for the log, in a line
  };

  // picture: the picture switches, read as it goes, for as long as the watch lives. gate: where its pictures go, told
  // of the holes that tear them. cores_back: counts the times one of its threads was given its cores back (CoreKeeper).
  AnalogWatch(const Setup &setup, const std::atomic<PictureOpts> &picture, FrameGate &gate,
              std::atomic<uint64_t> &cores_back);
  ~AnalogWatch();
  AnalogWatch(const AnalogWatch &) = delete;
  AnalogWatch &operator=(const AnalogWatch &) = delete;

  const Setup &setup() const { return _setup; }
  bool takes_halves() const { return _fe.takes_halves(); }          // the stream may come in 16-bit floats
  size_t outputs(size_t samples) const { return _fe.outputs(samples); }  // of discriminator output, for StreamCut::lost
  // DSP thread: a bank of the stream, in iq, which gets the buffers of an earlier one for it. cut: how it follows on from
  // the one before; holes: its quarters lost on the way, with noise in their place; t_sampled: when its last sample was
  // taken.
  void bank(IqBlock &iq, const StreamCut &cut, BankHoles holes, double t_sampled);
  Status status() const;  // any thread
  // Blocks its full queues have lost since it was made. Any thread.
  uint64_t lost() const { return _banks.dropped() + _blocks.dropped(); }
  double load() const;  // its busier thread's share of its time. Any thread.
  bool picture() const;  // the decoder has one (as of the last 0.2 s). Any thread.
  // Blocks waiting in its queues now. A caller that can hold its banks back while they are many loses nothing to a full
  // queue: the tests do, on a computer slower than the adapter. Any thread.
  size_t queued() const { return _banks.size() + _blocks.size(); }

private:
  static constexpr int kPopMs = 200;  // how long a thread waits for work before it looks about (at _stop, at its load)
  void demod_loop();
  void decode_loop();

  const Setup _setup;
  const std::atomic<PictureOpts> &_picture;
  FrameGate &_gate;
  std::atomic<uint64_t> &_cores_back;
  FrontEnd _fe;
  AnalogQueue<DemodBank> _banks;
  AnalogQueue<Demodulated> _blocks;
  std::atomic<double> _load_demod{0}, _load_decode{0};
  mutable std::mutex _m;  // the two below, the decode thread's
  DecoderStats _video;
  float _fps = 0;
  std::atomic<bool> _stop{false};
  std::thread _demod, _decode;  // (last: they start with all of the above there)
};

}  // namespace kp
