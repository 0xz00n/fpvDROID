#include "doubt.h"

#include <algorithm>
#include <cmath>

namespace hdz {

void add_doubts(const float *z, int n, float k, float u, uint8_t *c) {
  const float ks = 4 * u, kl = 2 * u;
  for (int i = 0; i < n; i++) {
    const float ar = std::abs(z[2 * i] * k), ai = std::abs(z[2 * i + 1] * k);
    const bool s = std::min(ar, ai) * ks < kDoubtT;  // the less sure sign bit's t ...
    const bool l = std::min(std::abs(ar - 0.67f), std::abs(ai - 0.67f)) * kl < kDoubtT;  // ... and level bit's
    c[n - 1 - i] |= uint8_t(s * kSignDoubt | l * kLevelDoubt);
  }
}

}  // namespace hdz
