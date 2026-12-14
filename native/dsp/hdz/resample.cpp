#include "resample.h"

#include <algorithm>
#include <cmath>
#include <complex>

#include "vec.h"

#if defined(__aarch64__)
#include <arm_neon.h>
#endif

namespace hdz {

static_assert(Resampler::TAPS % 8 == 0);

namespace {

double bessel_i0(double x) {
  double s = 1, t = 1;
  for (int k = 1; k < 40; k++) t *= (x / (2 * k)) * (x / (2 * k)), s += t;
  return s;
}

// (xr, xi)[i] = (iq[i] (I, Q pairs) - (di, dq)) * (cr, ci)[i], and the input's I and Q added to si, sq: a plain loop,
// it vectorises (the sums in it cost the arm64 build one instruction a vector of 8 pairs; a loop of their own cost
// five a pair)
void mix(const int16_t *__restrict iq, const float *__restrict cr, const float *__restrict ci, float *__restrict xr, float *__restrict xi, int n, float di, float dq,
         int32_t &si, int32_t &sq) {
  int32_t sa = 0, sb = 0;
  for (int i = 0; i < n; i++) {
    const int32_t ia = iq[2 * i], ib = iq[2 * i + 1];
    sa += ia, sb += ib;
    const float a = float(ia) - di, b = float(ib) - dq;
    xr[i] = a * cr[i] - b * ci[i], xi[i] = a * ci[i] + b * cr[i];
  }
  si += sa, sq += sb;
}

// (a0 + a1, a2 + a3, b0 + b1, b2 + b3): each vector's neighbours added. arm64 has an instruction for it, which Clang
// does not make of the shuffles (three instructions there, and on a Cortex-A75 each one on four floats takes both
// of its vector pipes for a cycle).
inline f4 pair_sums(f4 a, f4 b) {
#if defined(__aarch64__)
  return vpaddq_f32(a, b);
#else
  return __builtin_shufflevector(a, b, 0, 2, 4, 6) + __builtin_shufflevector(a, b, 1, 3, 5, 7);
#endif
}

}  // namespace

void ramp(float *__restrict cr, float *__restrict ci, int n, double a, double b) {
  const std::complex<double> w = std::polar(1.0, b), w2 = w * w, w4 = w2 * w2, w8 = w4 * w4, w16 = w8 * w8;
  std::complex<double> r = std::polar(1.0, a);
  for (int l = 0; l < 8; l++, r *= w) cr[l] = float(r.real()), ci[l] = float(r.imag());
  const auto extend = [&](int from, int to, int d, std::complex<double> s) {  // each value: the one d before, times s
    const float sr = float(s.real()), si = float(s.imag());
    for (int i = from; i < to; i++) cr[i] = cr[i - d] * sr - ci[i - d] * si, ci[i] = cr[i - d] * si + ci[i - d] * sr;
  };
  extend(8, 16, 8, w8), extend(16, 32, 16, w16), extend(32, n, 32, w16 * w16);
}

// Kaiser-windowed sinc at UP x 40 MS/s, cutoff 12.9 MHz: at least 46 dB down from 15.25 MHz, which is where
// what would alias onto the occupied band starts (27 - 11.75 MHz, the outermost carrier and the carrier's own
// offset). The passband is flat to 10 MHz and droops to -0.8 dB at 11.5 MHz and -1.3 dB at the outermost carrier:
// the equalizer takes that out with the channel (signal and noise droop alike), and it buys 24 taps for 40.
// (32 taps at 13.15 MHz, beta 5.1 gave 55 dB and -0.5 dB: a third more work in the two fullest threads of a Quest
// with two antennas, for 9 dB on what is noise unless another transmitter sits 15 to 20 MHz away.) The narrow band's
// in proportion: UP 17, cutoff 8.12 MHz (kepyur's, bd401c4).
Resampler::Resampler(double offset_hz, Band band)
    : up_(msps(band)),
      h_(size_t(up_) * TAPS), work_(3 * STRIDE + BLOCK), cycles_per_sample_(-offset_hz / 40e6) {
  const int len = up_ * TAPS;
  const double fs = 40e6 * up_, fc = (band == Band::Narrow ? 8.12e6 : 12.9e6) / fs, beta = 4.0, mid = (len - 1) / 2.0;
  std::vector<double> p(len);
  double sum = 0;
  for (int j = 0; j < len; j++) {
    const double t = j - mid, r = t / mid;
    p[j] = (t == 0 ? 2 * fc : std::sin(2 * M_PI * fc * t) / (M_PI * t)) * bessel_i0(beta * std::sqrt(std::max(0.0, 1 - r * r))) / bessel_i0(beta);
    sum += p[j];
  }
  // branch ph, tap k = prototype[ph + up_ * k]; stored so tap k multiplies the input k samples before the newest,
  // reversed to line up with the delay line's oldest-first order; gain up_ / 32768 (zero stuffing, int16 scale)
  for (int ph = 0; ph < up_; ph++)
    for (int k = 0; k < TAPS; k++) h_[size_t(ph) * TAPS + (TAPS - 1 - k)] = float(p[ph + up_ * k] * up_ / sum / 32768);
}

size_t Resampler::process(const int16_t *iq, size_t pairs, std::complex<float> *out) {
  // (the per-output loop's divisor a constant)
  constexpr int narrow = msps(Band::Narrow), wide = msps(Band::Wide);
  return up_ == narrow ? process_at<narrow>(iq, pairs, out) : process_at<wide>(iq, pairs, out);
}

template <int UP>
size_t Resampler::process_at(const int16_t *iq, size_t pairs, std::complex<float> *out) {
  size_t n_out = 0;
  float *const osc_r = &work_[OSC_R], *const osc_i = &work_[OSC_I], *const mix_r = &work_[RE], *const mix_i = &work_[IM];
  while (pairs) {
    // mix up to the next multiple of BLOCK (absolute), so any chunking of the input gives the same numbers
    const size_t at = n_ % BLOCK, m = std::min({pairs, size_t(BLOCK - at), size_t(TAPS - 1 + BLOCK - fill_)});
    if (at == 0) {  // a BLOCK begins: the oscillator for its inputs, from the exact phase (it does not drift)
      ramp(osc_r, osc_i, BLOCK, 2 * M_PI * std::fmod(cycles_per_sample_ * double(n_), 1.0), 2 * M_PI * cycles_per_sample_);
      if (n_) {  // and the mean of the one before into the offset
        const int k = std::min(++dc_blocks_, 64);
        mean_i_ += (double(sum_i_) / BLOCK - mean_i_) / k, mean_q_ += (double(sum_q_) / BLOCK - mean_q_) / k;
        sum_i_ = sum_q_ = 0, dc_blocks_ = k;
      }
    }
    mix(iq, osc_r + at, osc_i + at, mix_r + fill_, mix_i + fill_, int(m), float(mean_i_), float(mean_q_), sum_i_, sum_q_);
    fill_ += int(m), n_ += m, iq += 2 * m, pairs -= m;
    // every output whose newest input has arrived: TAPS inputs ending there, through its polyphase branch. b: its
    // newest input, ph: its branch (t_ = UP b + ph); the output after it is DOWN / UP inputs and DOWN % UP branches
    // on, one input more where the branch wraps (so no division for each)
    const float *const hs = h_.data();
    const long fill = fill_;
    long b = long(t_ / UP), ph = long(t_ % UP);
    while (b < fill) {
      const float *h = hs + ph * TAPS, *xr = mix_r + (b - (TAPS - 1)), *xi = mix_i + (b - (TAPS - 1));
      // four taps at a time (vec.h: as a plain loop of 32, Clang leaves it scalar), into two sums each so the
      // additions do not wait on one another
      f4 re = {}, im = {}, re2 = {}, im2 = {};
      for (int k = 0; k < TAPS; k += 8) {
        const f4 hk = load4(h + k), hk2 = load4(h + k + 4);
        re += hk * load4(xr + k), im += hk * load4(xi + k);
        re2 += hk2 * load4(xr + k + 4), im2 += hk2 * load4(xi + k + 4);
      }
      // sum4 of each, (v0 + v1) + (v2 + v3), the two side by side: y[0] the real part's, y[1] the imaginary's
      const f4 s = pair_sums(re + re2, im + im2), y = pair_sums(s, s);
      __builtin_memcpy(static_cast<void *>(&out[n_out++]), &y, sizeof out[0]);
      b += DOWN / UP, ph += DOWN % UP;
      if (ph >= UP) ph -= UP, b++;
    }
    t_ = int64_t(b) * UP + ph;
    if (fill_ == TAPS - 1 + BLOCK) {  // keep the last TAPS - 1 as history
      std::copy(mix_r + BLOCK, mix_r + BLOCK + (TAPS - 1), mix_r);
      std::copy(mix_i + BLOCK, mix_i + BLOCK + (TAPS - 1), mix_i);
      t_ -= int64_t(UP) * (fill_ - (TAPS - 1));
      fill_ = TAPS - 1;
    }
  }
  return n_out;
}

const int16_t *AntennaPrep::process_ahead(int16_t *b, size_t pairs) {
  if (pairs < SKEW) return process(b, pairs), b;
  std::copy(held_, held_ + 2 * SKEW, b - 2 * SKEW);
  std::copy(b + 2 * (pairs - SKEW), b + 2 * pairs, held_);
  return b - 2 * SKEW;
}

void AntennaPrep::process(int16_t *b, size_t pairs) {
  // a delay line of SKEW pairs: what was held comes out first, the chunk's last pairs are held
  int16_t tail[2 * SKEW];
  if (pairs >= SKEW) {
    std::copy(b + 2 * (pairs - SKEW), b + 2 * pairs, tail);
    std::copy_backward(b, b + 2 * (pairs - SKEW), b + 2 * pairs);
    std::copy(held_, held_ + 2 * SKEW, b);
    std::copy(tail, tail + 2 * SKEW, held_);
  } else {
    std::copy(b, b + 2 * pairs, tail);
    std::copy(held_, held_ + 2 * pairs, b);
    std::copy(held_ + 2 * pairs, held_ + 2 * SKEW, held_);
    std::copy(tail, tail + 2 * pairs, held_ + 2 * (SKEW - pairs));
  }
}

}  // namespace hdz
