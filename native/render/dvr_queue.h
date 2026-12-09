// One analog clip's decoded pictures, between the decode thread and Android's encoder input thread.
#pragma once
#include <array>
#include <atomic>
#include <chrono>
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
    for (auto &p : _slots) p.rgbx = std::make_shared<std::vector<uint8_t>>(size_t(width) * height * 4);
  }

  // Screen has already taken the current rows. The decoder writes every row of a completed
  // field into its own vector, so that entire allocation can move to the worker in O(1).
  // A full queue leaves the decoder's vector in place. Neither thread waits for the other.
  void offer(const Frame &f, uint64_t preview_id = 0) {
    if (f.hdzero || changed.load(std::memory_order_relaxed)) return;
    if (f.width != _width || f.height != _height) {
      changed.store(true, std::memory_order_release);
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
};
}  // namespace kp
