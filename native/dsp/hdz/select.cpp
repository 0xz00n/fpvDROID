#include "select.h"

#include <algorithm>
#include <cmath>

namespace hdz {

void AntennaSelect::process(int16_t *a, int16_t *b, size_t pairs, bool locked, float reading_db) {
  prep_.process(b, pairs);
  while (pairs) {
    const int m = int(std::min<size_t>(pairs, size_t(BLOCK - fill_)));
    const int16_t *in[2] = {a, b};
    for (int t = 0; t < 2; t++) {
      const int16_t *x = in[t];
      int32_t si = 0, sq = 0;
      int64_t sp = 0;
      for (int i = 0, ms = std::clamp(STAT - fill_, 0, m); i < ms; i++) {
        si += x[2 * i], sq += x[2 * i + 1];
        sp += int64_t(x[2 * i]) * x[2 * i] + int64_t(x[2 * i + 1]) * x[2 * i + 1];  // (two full-scale squares overflow 32 bits)
      }
      si_[t] += si, sq_[t] += sq, sp_[t] += sp;
    }
    const int16_t *x = in[sel_];
    const int di = di_[sel_], dq = dq_[sel_];
    for (int i = 0; i < m; i++) {
      a[2 * i] = int16_t(std::clamp(x[2 * i] - di, -32768, 32767));
      a[2 * i + 1] = int16_t(std::clamp(x[2 * i + 1] - dq, -32768, 32767));
    }
    fill_ += m;
    if (fill_ == BLOCK) block_done(locked, reading_db);
    a += 2 * m, b += 2 * m, pairs -= size_t(m);
  }
}

void AntennaSelect::block_done(bool locked, float reading_db) {
  const bool first = blocks_ == 0;
  const int k = blocks_ = std::min(blocks_ + 1, 64);
  for (int t = 0; t < 2; t++) {
    const double mean_i = double(si_[t]) / STAT, mean_q = double(sq_[t]) / STAT;
    const double p = double(sp_[t]) / STAT - mean_i * mean_i - mean_q * mean_q;
    mi_[t] += (mean_i - mi_[t]) / k, mq_[t] += (mean_q - mq_[t]) / k;
    di_[t] = int(std::lround(mi_[t])), dq_[t] = int(std::lround(mq_[t]));
    pw_[t] = first ? p : pw_[t] + kSmooth * (p - pw_[t]);
    si_[t] = sq_[t] = sp_[t] = 0;
  }
  static const double step = std::pow(10.0, kStepDb / 10.0);
  if ((!locked || reading_db < kWeakDb) && pw_[!sel_] > step * pw_[sel_]) sel_ = !sel_, switches_++;
  fill_ = 0;
}

}  // namespace hdz
