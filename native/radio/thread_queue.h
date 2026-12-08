// fpvDROID radio: work on its way from one of the radio's threads to the next, and the buffers that go round with it.
#pragma once
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <mutex>
#include <utility>
#include <vector>

namespace kp {

// A queue of at most `cap` entries from one thread to another. push() never waits: a reader that falls behind loses
// the oldest entry. push_waiting() is for a writer that must lose none. pop() waits a while for an entry, or for
// wake() with the caller's stop flag set.
template <class T>
class ThreadQueue {
public:
  explicit ThreadQueue(size_t cap) : _cap(cap) {}

  // Full, the oldest entry goes to make room. lost(oldest, next) is told first, under the queue's lock, with the entry
  // that now follows it (v itself when nothing else is queued): to keep the lost one's buffer, and to mark the hole.
  template <class Lost>
  void push(T &&v, Lost &&lost) {
    {
      std::lock_guard<std::mutex> l(_m);
      if (_q.size() >= _cap) {
        T oldest = std::move(_q.front());
        _q.pop_front();
        _dropped++;
        lost(oldest, _q.empty() ? v : _q.front());
      }
      _q.push_back(std::move(v));
    }
    _cv.notify_one();
  }
  // push(), but v is first offered to the newest entry still queued: merge(newest, v) true means that one took v in,
  // and v is not queued (its buffer is then merge's to keep, as the lost entry's is lost's: both are called under the
  // queue's lock). For work that can join what is ahead of it (a frame's strips, when the reader is behind).
  template <class Merge, class Lost>
  void push_merging(T &&v, Merge &&merge, Lost &&lost) {
    {
      std::lock_guard<std::mutex> l(_m);
      if (!_q.empty() && merge(_q.back(), v)) return;
    }
    push(std::move(v), std::forward<Lost>(lost));
  }
  // Full, the writer waits for the reader to make room.
  void push_waiting(T &&v) {
    {
      std::unique_lock<std::mutex> l(_m);
      _room.wait(l, [&] { return _q.size() < _cap; });
      _q.push_back(std::move(v));
    }
    _cv.notify_one();
  }
  // The oldest entry, waiting up to wait_ms for one (or for wake() with stop set). False: none.
  bool pop(T &out, int wait_ms, const std::atomic<bool> &stop) {
    {
      std::unique_lock<std::mutex> l(_m);
      _cv.wait_for(l, std::chrono::milliseconds(wait_ms), [&] { return !_q.empty() || stop; });
      if (_q.empty()) return false;
      out = std::move(_q.front());
      _q.pop_front();
    }
    _room.notify_one();
    return true;
  }
  // A pop() that is waiting looks at its stop flag again. (Through the lock: a pop() between its look at the flag and
  // its wait is not missed.)
  void wake() {
    { std::lock_guard<std::mutex> l(_m); }
    _cv.notify_all();
  }
  void clear() {
    std::lock_guard<std::mutex> l(_m);
    _q.clear();
  }
  size_t size() const {
    std::lock_guard<std::mutex> l(_m);
    return _q.size();
  }
  uint64_t dropped() const { return _dropped; }  // entries lost to a full queue since reset_dropped()
  void reset_dropped() { _dropped = 0; }

private:
  const size_t _cap;
  mutable std::mutex _m;
  std::condition_variable _cv, _room;  // an entry to pop; room to push
  std::deque<T> _q;
  std::atomic<uint64_t> _dropped{0};
};

// Buffers that go round: what a queue's reader is done with (give) is what its writer fills next (take), so that
// nothing is allocated once the threads are in step. At most `cap` are kept. Any thread.
template <class Buffer>
class Pool {
public:
  explicit Pool(size_t cap) : _cap(cap) {}
  // A buffer given back earlier, as it was left (its size too); a new, empty one when there is none.
  Buffer take() {
    std::lock_guard<std::mutex> l(_m);
    if (_free.empty()) return Buffer();
    Buffer b = std::move(_free.back());
    _free.pop_back();
    return b;
  }
  void give(Buffer &&b) {
    std::lock_guard<std::mutex> l(_m);
    if (_free.size() < _cap) _free.push_back(std::move(b));
  }

private:
  const size_t _cap;
  std::mutex _m;
  std::vector<Buffer> _free;
};

}  // namespace kp
