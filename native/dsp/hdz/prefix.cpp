// The cyclic prefix in the front end's ring of samples (FrontEnd): ofdm.cp_start, the place in the symbol period
// where the prefix starts and the carrier's offset within a carrier spacing, over a lock's 200 symbols (acquire) or
// the 8 before the window (track: prefix_move); and a try for a lock with no signal, which looks before it asks
// cp_start (acq_prefix; docs/development.md, "No signal").
#include "frontend.h"

#include <algorithm>
#include <cmath>
#include <complex>

namespace hdz {

namespace {

// cp_start's line: the prefix is the CP places that agree to half the samples' power (ofdm.py); and the line of a try
// for a lock that looks first (FrontEnd::acq_prefix), a fiftieth under it. The look's sums are cp_start's added in
// another order, which rounding alone tells apart: each place's sum is of up to 400 float products (two antennas), so
// each of the two is within 402 x 2^-24 of the products' magnitudes summed, and those, over the prefix's 32 places,
// come to at most the 200 symbols' power (Cauchy-Schwarz; the samples N on as strong), 33 times the line's scale: the
// two differ by 0.65 % of the line at the very most, the power's own rounding included (0.02 % with the power spread
// over the period, as noise's and a signal's is; MEASURED: 3e-7). So where cp_start finds the prefix, the look does.
constexpr double PREFIX_LINE = 0.5, LOOK_LINE = 0.49;

// (fr, fi)[i] += x[i] * conj(y[i]) over re, im pairs; returns the sum of |x[i]|^2
float corr_add(const float *__restrict x, const float *__restrict y, float *__restrict fr, float *__restrict fi, int n) {
  float pw = 0;
  for (int i = 0; i < n; i++) {
    const float xr = x[2 * i], xi = x[2 * i + 1], yr = y[2 * i], yi = y[2 * i + 1];
    fr[i] += xr * yr + xi * yi, fi[i] += xi * yr - xr * yi, pw += xr * xr + xi * xi;
  }
  return pw;
}

}  // namespace

// ofdm.cp_start's sums of `syms` symbols of samples from `at` on.
// (two antennas: one sum. Each antenna's products turn by the carrier offset alone, whatever its channel.)
// (sample by sample in double this was one block's work 20 times over for a re-lock (a fade asks for many in a row and
// the Quest's front end then fell behind): float sums over the ring's straight runs, symbol by symbol)
FrontEnd::PrefixSums FrontEnd::prefix_sums(uint64_t at, int syms) const {
  PrefixSums s{.syms = syms, .at = at};
  for (int x = 0; x < ants_; x++)
    for (int k = 0; k < syms; k++)
      for (int n = 0; n < T;) {
        const uint64_t i = (at + uint64_t(k) * T + n) & (RING - 1), j = (i + N) & (RING - 1);
        const int len = int(std::min<uint64_t>(T - n, RING - std::max(i, j)));
        s.power += corr_add(reinterpret_cast<const float *>(&ring_[x][i]), reinterpret_cast<const float *>(&ring_[x][j]), s.re + n, s.im + n, len);
        n += len;
      }
  return s;
}

void FrontEnd::PrefixSums::add(const PrefixSums &next) {
  for (int n = 0; n < T; n++) re[n] += next.re[n], im[n] += next.im[n];
  power += next.power, syms += next.syms;
}

// The place in the period from which the CP places agree best (best_i, and their sum best_w). False when that is under
// `line` of the samples' power.
bool FrontEnd::PrefixSums::search(double line, int &best_i, std::complex<double> &best_w) const {
  const double p = power / (double(syms) * T);
  std::complex<double> f[T];
  for (int n = 0; n < T; n++) f[n] = {re[n], im[n]};
  std::complex<double> w = 0;
  best_w = 0, best_i = 0;
  for (int m = 0; m < CP; m++) w += f[m];
  for (int i = 0; i < T; i++) {
    if (std::abs(w) > std::abs(best_w)) best_w = w, best_i = i;
    w += f[(i + CP) % T] - f[i];
  }
  return std::abs(best_w) >= line * (CP * syms * p + 1e-30);
}

// ofdm.cp_start: where in a symbol period the cyclic prefix starts, from `syms` symbols of samples at `a` on (the
// prefix is the 32 places that agree). False when there is no such place. best_w's angle is the carrier's offset
// within a carrier spacing.
bool FrontEnd::cp_start(uint64_t a, int syms, int &best_i, std::complex<double> &best_w) const {
  return prefix_sums(a, syms).search(PREFIX_LINE, best_i, best_w);
}

// cp_start over acquire's 200 symbols at `a`. With no signal the tries come 100 symbols apart, so cp_start summed every
// sample twice, and that was nearly all the thread did (docs/development.md, "No signal"). So a try that finds no
// prefix keeps its second half's sums (kept_), and the next try, whose first half that is, sums its own second half
// alone and looks first: the two halves' sums added, and the search with LOOK_LINE. Only where that may find the prefix
// is cp_start asked, and it takes it as it always did: every lock is the one it was. After a prefix was found (a lock,
// or a signal too weak for the band's mask) the next try asks cp_start straight away.
bool FrontEnd::acq_prefix(uint64_t a, int &best_i, std::complex<double> &best_w) {
  const uint64_t second = a + uint64_t(ACQ_SYMS / 2) * T;
  if (kept_.at == a) {
    PrefixSums both = kept_;
    kept_ = prefix_sums(second, ACQ_SYMS / 2);
    both.add(kept_);
    int at;
    std::complex<double> w;
    if (!both.search(LOOK_LINE, at, w)) return false;
  }
  if (cp_start(a, ACQ_SYMS, best_i, best_w)) {
    kept_.at = PrefixSums::NONE;
    return true;
  }
  if (kept_.at != second) kept_ = prefix_sums(second, ACQ_SYMS / 2);
  return false;
}

}  // namespace hdz
