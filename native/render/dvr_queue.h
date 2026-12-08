// One analog clip's decoded pictures, between the decode thread and Android's encoder input thread.
#pragma once
#include <array>
#include <atomic>
#include <chrono>
#include <cstring>
#include <vector>

#include "video.h"

namespace kp {

class DvrQueue {
public:
  struct Picture {
    std::vector<uint8_t> rgbx;
    int64_t captured_ns = 0;  // steady clock, last row of the field; independent of when the encoder runs
  };

  DvrQueue(int width, int height) : _width(width), _height(height) {
    for (auto &p : _slots) p.rgbx.resize(size_t(width) * height * 4);
  }

  // Single producer, called AFTER the live display has taken its rows. Frame::data expires on return.
  // Reserve only at the top of a picture. If the reader is still using all our slots, skip this whole
  // field: waiting even after posting to the screen would delay decoding the next live strip.
  void offer(const Frame &f) {
    if (f.hdzero || changed.load(std::memory_order_relaxed)) return;
    if (f.width != _width || f.height != _height) {
      changed.store(true, std::memory_order_release);  // finish this fixed-format MP4 on a standard change
      return;
    }
    const unsigned w = _write.load(std::memory_order_relaxed);
    if (f.y0 == 0) {
      if (_next_row > 0) ++dropped;  // a gap concealed the end of the previous field
      _next_row = 0;
      if (next(w) == _read.load(std::memory_order_acquire)) {
        ++dropped;
        _next_row = -1;
      }
    }
    if (_next_row < 0) return;  // started mid-field, or skipped its first strip
    if (f.y0 != _next_row || f.y1 <= f.y0 || f.y1 > _height || !f.data) {
      ++dropped;
      _next_row = -1;
      return;
    }
    const size_t stride = size_t(_width) * 4;
    auto &p = _slots[w];
    std::memcpy(p.rgbx.data() + stride * f.y0, f.data + stride * f.y0, stride * (f.y1 - f.y0));
    _next_row = f.y1;
    if (!f.finished()) return;
    p.captured_ns = f.times.t_last > 0 ? int64_t(f.times.t_last * 1e9) :
        std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
    _next_row = -1;
    _write.store(next(w), std::memory_order_release);
  }

  // Single reader. Publishing the write index makes every row visible together. A slot stays the reader's
  // until release(), including while the GPU driver is copying its pixels. No codec operation holds a lock.
  const Picture *front() const {
    const unsigned r = _read.load(std::memory_order_relaxed);
    return r == _write.load(std::memory_order_acquire) ? nullptr : &_slots[r];
  }
  void release() { _read.store(next(_read.load(std::memory_order_relaxed)), std::memory_order_release); }
  std::atomic<unsigned> dropped{0};
  std::atomic<bool> changed{false};

private:
  static constexpr unsigned kSlots = 4;  // one index kept empty to tell full from empty
  static unsigned next(unsigned i) { return (i + 1) % kSlots; }
  const int _width, _height;
  std::array<Picture, kSlots> _slots;
  std::atomic<unsigned> _read{0}, _write{0};
  int _next_row = -1;  // producer only
};
}  // namespace kp
