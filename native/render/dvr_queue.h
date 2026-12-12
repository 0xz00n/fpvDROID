// One analog clip's decoded pictures, between the decode thread and Android's encoder input thread.
#pragma once
#include <semaphore.h>

#include <array>
#include <atomic>
#include <cerrno>
#include <chrono>
#include <ctime>
#include <vector>

#include "video.h"

namespace kp {

class DvrQueue {
public:
  struct Picture {
    FrameBuffer rgbx;
    uint64_t preview_id = 0;
    std::chrono::steady_clock::time_point offered;
    int64_t captured_ns = 0;  // steady clock, last row of the field; independent of when the encoder runs
  };

  DvrQueue(int width, int height) : _width(width), _height(height) {
    sem_init(&_wake, 0, 0);
    for (auto &p : _slots) p.rgbx = std::make_shared<std::vector<uint8_t>>(size_t(width) * height * 4);
  }
  ~DvrQueue() { sem_destroy(&_wake); }
  DvrQueue(const DvrQueue &) = delete;
  DvrQueue &operator=(const DvrQueue &) = delete;

  // The reader asleep until offer() publishes a picture or a change of standard, someone calls wake(), or `until`
  // (the steady clock) has passed. What woke it is for the reader to look at (front(), changed): a wake that comes
  // between its look and its sleep cuts the sleep short instead of being lost. wake() is a semaphore's post, an
  // atomic add with a futex wake only while the reader sleeps: the decode thread never waits in it.
  void wait_until(std::chrono::steady_clock::time_point until) {
    const auto left = until - std::chrono::steady_clock::now();
    if (left > std::chrono::nanoseconds::zero()) {
      // (sem_timedwait counts on the wall clock: a jump in it makes this one sleep shorter or longer)
      timespec t;
      clock_gettime(CLOCK_REALTIME, &t);
      const long long ns = std::chrono::duration_cast<std::chrono::nanoseconds>(left).count() + t.tv_nsec;
      t.tv_sec += static_cast<time_t>(ns / 1000000000);
      t.tv_nsec = static_cast<long>(ns % 1000000000);
      while (sem_timedwait(&_wake, &t) != 0 && errno == EINTR) {
      }
    }
    while (sem_trywait(&_wake) == 0) {  // the wakes so far are all answered by the reader's next look
    }
  }
  void wake() { sem_post(&_wake); }

  // Screen has already taken the current rows. The decoder writes every row of a completed
  // field into its own vector, so that entire allocation can move to the worker in O(1).
  // A full queue leaves the decoder's vector in place. Neither thread waits for the other.
  void offer(const Frame &f, uint64_t preview_id = 0) {
    if (changed.load(std::memory_order_relaxed)) return;
    if (f.width != _width || f.height != _height) {  // another standard's picture, or HDZero's: the clip ends
      changed.store(true, std::memory_order_release);
      wake();
      return;
    }
    if (f.y0 == 0) _started = true;
    if (!f.finished() || !_started) return;
    _started = false;
    const unsigned w = _write.load(std::memory_order_relaxed);
    auto &p = _slots[w];
    if (next(w) == _read.load(std::memory_order_acquire) || !f.storage ||
        p.rgbx.use_count() != 1) {
      ++dropped;
      return;
    }
    f.storage->exchange(p.rgbx);
    p.preview_id = preview_id;
    p.offered = std::chrono::steady_clock::now();
    p.captured_ns = f.times.t_last > 0 ? int64_t(f.times.t_last * 1e9) :
        std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
    _write.store(next(w), std::memory_order_release);
    wake();
  }

  // Single reader. Publishing the write index makes every row visible together. A slot stays the reader's
  // until release(), including while the GPU driver is copying its pixels. No codec operation holds a lock.
  const Picture *front() const {
    const unsigned r = _read.load(std::memory_order_relaxed);
    return r == _write.load(std::memory_order_acquire) ? nullptr : &_slots[r];
  }
  bool has_backlog() const { return next(_read.load(std::memory_order_relaxed)) != _write.load(std::memory_order_acquire); }
  void release() { _read.store(next(_read.load(std::memory_order_relaxed)), std::memory_order_release); }
  std::atomic<unsigned> dropped{0};
  std::atomic<bool> changed{false};

private:
  static constexpr unsigned kSlots = 4;  // one index kept empty to tell full from empty
  static unsigned next(unsigned i) { return (i + 1) % kSlots; }
  const int _width, _height;
  std::array<Picture, kSlots> _slots;
  std::atomic<unsigned> _read{0}, _write{0};
  bool _started = false;  // skip a field already in progress when the clip opened
  sem_t _wake;
};
}  // namespace kp
