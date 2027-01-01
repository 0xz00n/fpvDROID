// Debug Quest only. Timestamps share CLOCK_MONOTONIC. Formatting and file
// writes happen on the diagnostic worker, never on a video or XR thread.
#pragma once
#ifdef FPVDROID_QUEST_TRACE
#include <array>
#include <atomic>
#include <charconv>
#include <chrono>
#include <cstdint>
#include <string>

namespace kp::trace {
inline int64_t ns(double seconds) { return int64_t(seconds * 1.e9); }
inline int64_t ns(std::chrono::steady_clock::time_point t) {
  return std::chrono::duration_cast<std::chrono::nanoseconds>(t.time_since_epoch()).count();
}
inline int64_t duration(double ms) { return ms < 0 ? -1 : int64_t(ms * 1.e6); }

// One producer per queue. Screen::post serializes picture callbacks.
// The background reader never blocks the decoder or renderer.
template<size_t Columns, size_t Capacity> class Queue {
  using Row = std::array<int64_t, Columns>;
  std::array<Row, Capacity> rows{};
  alignas(64) std::atomic<uint64_t> head{0}, lost{0};
  alignas(64) std::atomic<uint64_t> tail{0};
  bool full(uint64_t i) {
    if (i - tail.load(std::memory_order_acquire) >= Capacity) {
      lost.fetch_add(1, std::memory_order_relaxed);
      return true;
    }
    return false;
  }

public:
  template<class... T> void push(T... values) {
    static_assert(sizeof...(values) == Columns);
    const auto i = head.load(std::memory_order_relaxed);
    if (full(i)) return;
    rows[i % Capacity] = {int64_t(values)...};
    head.store(i + 1, std::memory_order_release);
  }
  void drain(char kind, std::string &out) {
    auto i = tail.load(std::memory_order_relaxed);
    const auto end = head.load(std::memory_order_acquire);
    for (; i < end; ++i) {
      // One append per row. A signed 64-bit decimal needs at most 20 bytes.
      char line[2 + Columns * 21];
      auto p = line;
      *p++ = kind;
      for (const auto v : rows[i % Capacity]) {
        *p++ = ',';
        p = std::to_chars(p, line + sizeof line, v).ptr;
      }
      *p++ = '\n';
      out.append(line, p);
    }
    tail.store(i, std::memory_order_release);
    if (auto n = lost.exchange(0)) out += std::string("D,") + kind + "," + std::to_string(n) + "\n";
  }
};
// B and Q join by the first callback's monotonic time. Q and G join by
// swap completion. Only B reports received ranges, never inferred pixels.
// Q's optional last column is the B key of a strip picked up during upload.
inline Queue<9, 4096> posts;
inline Queue<13, 1024> swaps;
inline Queue<9, 1024> gpu;
inline Queue<13, 1024> xr;
inline std::atomic<int64_t> lastVideo{0};
inline void drain(std::string &out) {
  out.clear();
  posts.drain('B', out);
  swaps.drain('Q', out);
  gpu.drain('G', out);
  xr.drain('X', out);
}
inline std::string drain() {
  std::string out;
  drain(out);
  return out;
}
}  // namespace kp::trace
#endif
