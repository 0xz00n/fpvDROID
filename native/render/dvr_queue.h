// One analog clip's decoded pictures, between the decode thread and the DVR's input worker.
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

// A ring of pictures, one writer (the decoder's PictureKeeper: keep()) and one reader (front(), release()). The
// pictures move, they are not copied: keep() swaps the decoder's finished picture for a slot's spare storage.
// Neither thread waits for the other; a full ring drops the picture (dropped).
class DvrQueue {
public:
  struct Picture {
    PictureBuffer rgbx;
    int64_t captured_ns = 0;  // steady clock, the picture's last line; whenever the encoder takes it
  };

  DvrQueue(int width, int height) : _width(width), _height(height) {
    sem_init(&_wake, 0, 0);
    for (auto &p : _slots) p.rgbx = std::make_shared<std::vector<uint8_t>>(size_t(width) * height * 4);
  }
  ~DvrQueue() { sem_destroy(&_wake); }
  DvrQueue(const DvrQueue &) = delete;
  DvrQueue &operator=(const DvrQueue &) = delete;

  // The reader asleep until keep() publishes a picture or a change of standard, someone calls wake(), or `left`
  // has passed. What woke it is for the reader to look at (front(), changed): a wake that comes between its look and
  // its sleep cuts the sleep short instead of being lost. wake() is a semaphore's post, an atomic add with a futex
  // wake only while the reader sleeps: the decode thread never waits in it.
  void wait_for(std::chrono::nanoseconds left) {
    if (left > std::chrono::nanoseconds::zero()) {
      // (sem_timedwait counts on the wall clock: a jump in it makes this one sleep shorter or longer)
      timespec t;
      clock_gettime(CLOCK_REALTIME, &t);
      const long long ns = left.count() + t.tv_nsec;
      t.tv_sec += static_cast<time_t>(ns / 1000000000);
      t.tv_nsec = static_cast<long>(ns % 1000000000);
      while (sem_timedwait(&_wake, &t) != 0 && errno == EINTR) {
      }
    }
    while (sem_trywait(&_wake) == 0) {  // the wakes so far are all answered by the reader's next look
    }
  }
  void wake() { sem_post(&_wake); }

  // The decoder's finished picture (PictureKeeper), its storage swapped for the next slot's when that slot is free;
  // a picture of another size (another standard) ends the clip instead (changed).
  void keep(const Frame &f, PictureBuffer &picture) {
    if (changed.load(std::memory_order_relaxed)) return;
    if (f.width != _width || f.height != _height) {
      changed.store(true, std::memory_order_release);
      wake();
      return;
    }
    const unsigned w = _write.load(std::memory_order_relaxed);
    auto &p = _slots[w];
    // (a slot's storage may still be the decoder's picture before, for its strips' lower lines: Frame::rest)
    if (next(w) == _read.load(std::memory_order_acquire) || p.rgbx.use_count() != 1) {
      ++dropped;
      return;
    }
    p.rgbx.swap(picture);
    p.captured_ns = f.times.t_last > 0 ? int64_t(f.times.t_last * 1e9) :
        std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
    _write.store(next(w), std::memory_order_release);
    wake();
  }

  // Single reader. Publishing the write index makes every line visible together. A slot stays the reader's until
  // release(), including while the GPU driver is copying its pixels.
  const Picture *front() const {
    const unsigned r = _read.load(std::memory_order_relaxed);
    return r == _write.load(std::memory_order_acquire) ? nullptr : &_slots[r];
  }
  void release() { _read.store(next(_read.load(std::memory_order_relaxed)), std::memory_order_release); }
  std::atomic<unsigned> dropped{0};
  std::atomic<bool> changed{false};  // a picture of another standard came: the clip ends once the queue is empty

private:
  static constexpr unsigned kSlots = 4;  // one index kept empty to tell full from empty
  static unsigned next(unsigned i) { return (i + 1) % kSlots; }
  const int _width, _height;
  std::array<Picture, kSlots> _slots;
  std::atomic<unsigned> _read{0}, _write{0};
  sem_t _wake;
};
}  // namespace kp
