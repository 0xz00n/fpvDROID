// fpvDROID radio: whether a watch at 40 MS/s is holding up, and what follows when it is not.
#pragma once
#include <cstdint>
#include <deque>
#include <mutex>
#include <utility>

namespace kp {

// A watch at 40 MS/s whose stream does not hold up goes on at 20 MS/s (the same picture: the BW20 RX filter is
// +-10 MHz either way) until the radio is opened again or the watch rate is set anew. Two kinds of evidence:
//  - restarts: kFaults of them within kWindowMs. A link that cannot carry 40 MS/s restarts every 0.2-0.3 s
//    (Chrome's WebUSB: ~14k transfers/s against the 24.4k needed); a healthy one runs minutes without one.
//  - lost blocks: banks the stream dropped without restarting (collected late or overrun: wifi-sdr
//    RxStatus::mid_drops), kDrops of them within kWindowMs. At 40 MS/s a bank is 205 us, ~4900 of them a second,
//    and each one lost takes 3 lines out of the picture. A host that stalls now and then loses one to three a
//    minute, at most four at one go: left alone. kDrops in the window is two a second kept up.
// Neither counts in the first kGraceMs of a watch. On some hosts a fresh stream starts badly for a while: a
// Pixel 8 Pro loses the run at bank 51-55 for one to four seconds, a restart each time, before it keeps up for
// good. A link that cannot carry 40 MS/s goes on restarting past the grace, and still falls back.
// And none at all once a stream that had fallen back wedged at 20 MS/s for good (the receiver stopped: the wedge
// was back straight after being freed): on such a host 20 MS/s is worse than a 40 MS/s that restarts, so there is
// no more falling back for as long as this object lives (adapter_opened() keeps that).
// A third kind of evidence needs no grace: a 40 MS/s watch whose receiver gives up altogether (its stream failed
// five starts in a row without a bank). The app then opens the adapter again, and a fallback that the open
// cleared would never get past the grace, so the watch would go round for ever. Such a stop falls back at once,
// and that fallback holds over the reopens until the watch rate is set anew (watch_rate_set()). Not after a
// wedge, nor once the falling back has been given up.
// A watch that may not fall back (HDZero's: it is only ever decoded at 40 MS/s) takes no evidence of any kind.
// What these rules were measured against on the phones is in patches/c2h-wedge.md ("The app's fallback").
//
// The lost blocks are also counted at every sample rate, and in a watch that may not fall back, for late_busy(): how
// many the current watch has lost lately while the host was busy, which is what tells that the host is not keeping
// up. Each poll gives the busier processing thread's load, and the blocks lost since the poll before count only
// when it is over kBusyLoad. A link that stalls by itself (the C2H wedge of patches/c2h-wedge.md: 10 to 40 at one
// go on a Pixel 8 Pro) loses them with the processing idle, and that says nothing of the host. Not the ones a stream
// loses in its first kSettleMs either: on some hosts every fresh stream loses a few blocks about 55 blocks in (a
// Pixel 8 Pro: three or four, 11 ms after its first), which says nothing of how the host keeps up from there on.
//
// The clock is the caller's: every call that needs the time is given it, in ms of one steady clock.
// Thread-safe: the DSP thread feeds it, the status and the setters read and clear it from other threads.
class FallbackPolicy {
public:
  static constexpr int kFaults = 3;
  static constexpr int kDrops = 10;
  static constexpr int64_t kWindowMs = 5000;
  static constexpr int64_t kGraceMs = 10000;
  static constexpr int64_t kPollMs = 200;  // how often the receiver's count of lost blocks is wanted
  static constexpr int64_t kSettleMs = 250;
  static constexpr double kBusyLoad = 0.8;  // a processing thread busier than this: blocks lost count in late_busy()

  // Why the receiver stopped by itself (wifi-sdr's RxGaveUp, without its header: this builds with no radio).
  enum class Stopped {
    Other,          // the adapter lost, a retune that kept failing: says nothing about either rate
    Wedged,         // its C2H path wedged, and the pulse that frees it did not help
    StreamFailing,  // its stream failed start after start
  };

  // ---- any thread
  bool active() const;    // watches asked for at 40 MS/s run at 20 MS/s
  bool disabled() const;  // 20 MS/s wedged after a fallback: no more falling back
  // The rate_sel a watch runs at, asked for at `asked` (1 = 40 MS/s, 2 = 20 MS/s).
  int rate_for(int asked) const;
  // The radio was opened anew: watches run at the rate asked for again, unless 40 MS/s never streamed (Held).
  void adapter_opened();
  // The watch rate was set anew: watches run at the rate asked for again, whatever the fallback came from.
  void watch_rate_set();
  // Blocks the current watch's stream lost while the host was busy, in the last kWindowMs as of the last poll:
  // counted from kSettleMs after that watch's first block (nothing from before its retune, nor the stream's first
  // moments), and again so after the retune of a fallback. 0 outside a watch, and once the polls stop for
  // kWindowMs (a stream that delivers nothing).
  uint64_t late_busy(int64_t now_ms) const;

  // ---- the DSP thread
  // A new watch: nothing counted yet, the grace runs from now. may_fall_back false: its stream is measured for
  // late_busy() alone, and nothing it shows takes it, or a later watch, to 20 MS/s.
  void watch_started(int64_t now_ms, bool may_fall_back = true);
  void watch_ended();                  // the radio left the watch for another mode
  // The stream restarted during a watch at fs. True: fall back now (active() from here on).
  bool stream_restarted(int64_t now_ms, double fs);
  // The receiver's count of lost blocks is due: read it and call blocks_lost(). Asked with every bank of a watch.
  bool poll_due(int64_t now_ms);
  // lost_total: the receiver's count, which only ever rises. load: the busier processing thread's share of its
  // time, as last measured (for late_busy(); the fallback goes by every block lost, busy or not). True: fall back
  // now (active() from here on).
  bool blocks_lost(int64_t now_ms, double fs, uint64_t lost_total, double load);
  // The receiver stopped by itself; watching: the radio was in a watch, asked for at fs (none if that watch may not
  // fall back).
  //  - Wedged after a fallback on evidence: 20 MS/s is the worse rate on this host, so no more falling back
  //    (disabled()). Not after a held fallback: there 20 MS/s is all the host has.
  //  - StreamFailing in a 40 MS/s watch with no fallback yet: it falls back now, and that holds over reopens.
  void receiver_stopped(Stopped why, bool watching, double fs);

private:
  // Evidence: restarts or lost blocks took the watch to 20 MS/s; opening the adapter again clears it.
  // Held: 40 MS/s never streamed (the receiver gave up); kept when the adapter is opened again.
  enum class Fallback { None, Evidence, Held };

  // One poll's counts.
  struct Mark {
    int64_t ms;
    uint64_t lost;       // the receiver's count
    uint64_t lost_busy;  // the blocks lost while the host was busy, since this stream's first poll
  };

  bool counts(int64_t now_ms, double fs) const;
  void fall_back(Fallback to);

  mutable std::mutex _m;
  Fallback _fb = Fallback::None;
  bool _disabled = false, _watching = false;
  bool _may_fall_back = true;                         // the current watch's (watch_started)
  int64_t _t0_ms = 0;                                 // when the watch began
  int64_t _next_poll_ms = 0;
  int64_t _first_ms = -1;                             // the first poll of this watch's stream (-1: none yet)
  std::deque<int64_t> _restarts;                      // the restarts that count, the last kWindowMs of them
  std::deque<Mark> _marks;                            // each poll's, the last kWindowMs of them
};

}  // namespace kp
