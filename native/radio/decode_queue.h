// fpvDROID radio: demodulated blocks on their way from the DSP thread to the decode thread.
#pragma once
#include <atomic>
#include <cstdint>
#include <memory>
#include <utility>
#include <vector>

#include "thread_queue.h"
#include "video.h"

namespace kp {

struct DemodBlock {
  std::shared_ptr<FrontEnd> fe;  // the decoder it is for
  std::vector<float> d;          // discriminator output
  bool gap = false;              // the stream lost samples before this block (a restart, a dropped bank)
  double t_sampled = 0;          // when its last sample was taken (steady clock, s; 0: not known)
};

// The DSP thread fills blocks and push()es them, the decode thread pop()s and decodes them. A decoder that falls
// behind loses the oldest block (it re-phases); the buffer of a block goes round again (blank(), recycle()).
class DecodeQueue {
public:
  static constexpr size_t kCap = 128;   // blocks: ~26 ms behind at 40 MS/s
  static constexpr size_t kPool = 256;  // buffers kept for reuse

  // DSP thread: a block to fill, with the buffer of an earlier one where there is one.
  DemodBlock blank() {
    DemodBlock b;
    b.d = _pool.take();
    return b;
  }
  // DSP thread. A full queue loses its oldest block. That is not a hole for FrameGate to hide: a decoder that
  // falls behind loses blocks many times a second (a hot phone, a weak signal), and hiding a frame for each
  // would freeze the picture. A stream gap the lost block carried moves on to the block after it.
  void push(DemodBlock &&b) {
    _q.push(std::move(b), [this](DemodBlock &lost, DemodBlock &next) {
      next.gap |= lost.gap;
      _pool.give(std::move(lost.d));
    });
  }
  // Decode thread: the oldest block, waiting up to wait_ms for one (or for wake() with stop set). False: none.
  bool pop(DemodBlock &out, int wait_ms, const std::atomic<bool> &stop) { return _q.pop(out, wait_ms, stop); }
  // Decode thread: a decoded block's buffer, for blank().
  void recycle(DemodBlock &&b) { _pool.give(std::move(b.d)); }
  void wake() { _q.wake(); }    // a pop() that is waiting looks at `stop` again
  void clear() { _q.clear(); }  // the blocks queued go (their buffers too)
  uint64_t dropped() const { return _q.dropped(); }  // blocks lost to a full queue since reset_dropped()
  void reset_dropped() { _q.reset_dropped(); }

private:
  ThreadQueue<DemodBlock> _q{kCap};
  Pool<std::vector<float>> _pool{kPool};
};

}  // namespace kp
