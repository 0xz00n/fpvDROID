// fpvDROID decoder: how often each brightness came, for the picture's black and white points (picture_levels.h).
#pragma once
#include <algorithm>
#include <array>
#include <cstdint>
#include <numeric>

namespace kp {

// In black-to-white units (0 at blanking, 1 at the standard's white): kBins bins from kLo to kHi, what is beyond them
// in the first and the last.
class LevelHistogram {
public:
  static constexpr int kBins = 256;
  static constexpr float kLo = -0.5f, kHi = 2.0f;

  static int bin(float level) {
    return std::clamp(static_cast<int>((level - kLo) * (kBins / (kHi - kLo))), 0, kBins - 1);
  }
  static float level(int bin) { return kLo + (bin + 0.5f) * ((kHi - kLo) / kBins); }  // (its middle)

  void add(int bin) { _n[bin]++; }
  void clear() { _n.fill(0); }
  // The bin in which this share of all that was counted is reached.
  int reached(float share) const {
    const uint32_t want = part(share);
    uint32_t seen = 0;
    for (int b = 0; b < kBins; b++)
      if ((seen += _n[b]) > want) return b;
    return kBins - 1;
  }
  // Where the first gap between two bins begins: width bins with no more than this share of all in them. `to` if there
  // is none.
  int gap(int from, int to, int width, float share) const {
    const uint32_t few = part(share);
    for (int b = from + 1; b < to && b + width <= kBins; b++)
      if (std::accumulate(_n.begin() + b, _n.begin() + b + width, 0u) <= few) return b;
    return to;
  }

private:
  uint32_t part(float share) const { return static_cast<uint32_t>(share * std::accumulate(_n.begin(), _n.end(), 0u)); }

  std::array<uint32_t, kBins> _n{};
};

}  // namespace kp
