// One pulse from Viewer::frame (quest.cpp) lets Screen submit the strips received since the last draw.
// A surface change can cancel the wait while the decoder continues to post. Whole fields bypass this gate.
#pragma once

#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <mutex>
#include "handover.h"

namespace kp {

// At 120 Hz xrWaitFrame can move by more than a millisecond relative to
// the surface latch. A strip at that boundary then changes refresh twice
// in consecutive fields. Track the phase and slow drift of the XR clock.
// A prediction is good for one tick only, never a free-running timer.
class StripClock {
  using Clock = std::chrono::steady_clock;
  using Time = Clock::time_point;
  using Ns = std::chrono::nanoseconds;
  Time _phase{}, _due{};
  Ns _period{8333333};
  int _samples = 0;

public:
  Time next() const { return _samples >= 12 ? _phase + _period : Time{}; }
  Time due() const { return _due; }
  void observe(Time at, float hz) {
    if (hz != 120) {
      *this = {};
      return;
    }
    const auto expected = _phase + _period;
    const auto error = std::chrono::duration_cast<Ns>(at - expected);
    if (!_samples || std::chrono::abs(error) > Ns(3500000)) {
      *this = {};
      _phase = _due = at;
      _samples = 1;
      return;
    }
    // Bound the cost of deferring an early pulse. Late pulses can already
    // have been consumed by the render thread at the predicted time.
    _due = _samples < 12 ? at : std::clamp(expected, at, at + Ns(750000));
    _phase = expected + error / 12;
    _period = std::clamp(_period + error / 512, Ns(8290000), Ns(8380000));
    if (_samples < 12) ++_samples;
  }
};

// A recovery, timeout or forecast already used part of this refresh. When
// the display speeds up, keep rejecting duplicates but never suppress a
// full tick at the new rate. A slowdown must not extend the guard.
struct PulseGuard {
  using Time = std::chrono::steady_clock::time_point;
  Time from{}, until{};
  int fraction = 0;  // millionths of a refresh interval

  Time deadline(float hz) const { return from + std::chrono::microseconds(int(fraction / std::max(60.f, hz))); }
  void start(Time at, int part, float hz) {
    from = at;
    fraction = part;
    until = deadline(hz);
  }
  bool accepts(Time at, float hz) {
    if (at >= until) return true;
    if (hz > 0) until = std::min(until, deadline(hz));
    return at >= until;
  }
};

// A single opportunity to submit the newest rows. Idle refreshes never accumulate.
// Neither the display thread nor the decoder waits for EGL or for a picture here.
class RefreshGate {
  using Clock = std::chrono::steady_clock;

public:
  std::atomic<float> brightness{1.f};

  static double now() { return std::chrono::duration<double>(Clock::now().time_since_epoch()).count(); }

  // The first field can expire before a surface is available. Arm its warning
  // even on a card swap, but never extend a deadline or credit the card as video.
  void published(const PictureAge &age, bool resumed, bool video) {
    if (!age.last) {
      _last = 0;
      _until = 0;
      return;
    }
    if (!video && _until.load() != 0) return;
    if (video) _last = age.last;
    if (!age.missing)
      _until = age.coverage + PictureAge::stall;
    else if (resumed || _until.load() == 0)
      _until = resumed ? -1. : age.last + PictureAge::stall;
  }
  void holding(bool active) { _held = active; }
  bool recentVideo(double at) const {
    const double last = _last.load(std::memory_order_relaxed);
    return last > 0 && at - last < .5 && !_held.load(std::memory_order_relaxed);
  }
  bool stalled(double at = now()) const {
    const double until = _until.load();
    return _held.load() || (until != 0 && at >= until);
  }

  void reset() {
    {
      std::lock_guard l(_mutex);
      ++_epoch;
      _clock = {};
      _pulse = {};
      _guard = {};
    }
    _ready.notify_one();
  }

  // Recovery gets the first available rows immediately. A very close pulse
  // belongs to this submission, so subsequent strips merge until the next one.
  void resume(float hz) {
    std::lock_guard l(_mutex);
    _clock = {};
    _pulse = {};
    _guard.start(Clock::now(), 500000, hz);
  }

  void pulse(float hz = 0) {
    {
      std::lock_guard<std::mutex> lock(_mutex);
      // A pulse just after a timeout belongs to the submission we already made.
      const auto at = Clock::now();
      _clock.observe(at, hz);
      if (_guard.accepts(at, hz)) {
        const bool pending = _pulse != Clock::time_point{};
        _pulse = at;
        if (pending) return;
      } else if (_clock.next() <= _guard.until)
        return;
      // Even a consumed tick can supply the forecast for a waiting strip.
    }
    _ready.notify_one();
  }

  // Screen takes the ticket before letting go of its lock. A cancellation in the gap before takeStrip
  // must be seen even if the render thread had yet to start waiting.
  using Ticket = uint64_t;
  Ticket ticket() const { return _epoch.load(std::memory_order_relaxed); }
  void cancelStrip() {
    {
      std::lock_guard lock(_mutex);
      ++_epoch;
    }
    _ready.notify_one();
  }

  enum class Result { Pulse, Timeout, Cancelled };
  // Keep the render thread responsive even if the runtime stops sending frames.
  Result takeStrip(Ticket epoch, std::chrono::duration<double> timeout, float hz) {
    std::unique_lock<std::mutex> lock(_mutex);
    // A surface transition cancels the old wait. Never consume the first
    // pulse of the replacement surface or suppress it as a late timeout.
    if (ticket() != epoch) return Result::Cancelled;
    // Once the next opportunity is nearer, coalesce with it instead of
    // consuming an old pulse and then suppressing a fresh one.
    if (hz > 0 && Clock::now() - _pulse >= std::chrono::duration<double>(.5 / hz)) _pulse = {};
    auto ready = [&] { return _pulse != Clock::time_point{}; };
    const auto now = Clock::now();
    const auto limit = now + std::chrono::duration_cast<Clock::duration>(timeout);
    while (!ready()) {
      const auto forecast = _clock.next();
      const bool predict = hz == 120 && forecast > _guard.until && forecast > now - std::chrono::milliseconds(4) &&
                           forecast < limit && timeout.count() > 0;
      if (Clock::now() >= limit) {
        if (hz > 0) _guard.start(Clock::now(), 333333, hz);
        return Result::Timeout;
      }
      if (predict && Clock::now() >= forecast) {
        _guard.start(forecast, 480000, 120);  // 4 ms at 120 Hz
        return Result::Pulse;
      }
      _ready.wait_until(lock, predict ? forecast : limit);
      if (ticket() != epoch) return Result::Cancelled;
    }
    if (hz == 120 && _clock.due() > _pulse) {
      const auto pulse = _pulse;
      _ready.wait_until(lock, std::min(limit, _clock.due()), [&] { return _pulse != pulse || ticket() != epoch; });
      if (ticket() != epoch) return Result::Cancelled;
    }
    _pulse = {};
    return Result::Pulse;
  }

  // At 120 Hz the Quest 2's frame wait regularly returns up to 2.4 ms late.
  // Already pending time counts towards the same fallback deadline.
  static std::chrono::duration<double> remaining(float hz, double age) {
    return std::chrono::duration<double>(std::max(0., 1. / std::max(60.f, hz) + .0025 - age));
  }

private:
  StripClock _clock;
  std::atomic<Ticket> _epoch{0};
  std::mutex _mutex;
  std::condition_variable _ready;
  std::atomic<double> _last{0}, _until{0};
  std::atomic<bool> _held{false};
  Clock::time_point _pulse{};
  PulseGuard _guard;
};

}  // namespace kp
