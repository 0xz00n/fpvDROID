#include "fft.h"

#include <cmath>

#include "vec.h"

namespace hdz {

namespace {

constexpr int N = 1024;

// Twiddles of the radix-4 passes of length n = 1024, 256, 64, 16 (the last, n = 4, has none): w^p, w^2p, w^3p for
// p < n / 4, w = exp(-2 pi i / n), one pass after the other; real and imaginary parts apart, as the data.
struct Twiddles {
  float r[3][256 + 64 + 16 + 4], i[3][256 + 64 + 16 + 4];
  Twiddles() {
    int at = 0;
    for (int n = N; n >= 16; n /= 4)
      for (int p = 0; p < n / 4; p++, at++)
        for (int k = 0; k < 3; k++) r[k][at] = float(std::cos(-2 * M_PI * (k + 1) * p / n)), i[k][at] = float(std::sin(-2 * M_PI * (k + 1) * p / n));
  }
};
const Twiddles TW;

// One radix-4 Stockham pass (decimation in frequency, self-sorting): n points at stride s >= 4, x -> y; tw: where
// the pass's twiddles start. On split arrays, four q at a time by the vector type: as plain float loops the NDK's
// Clang left the stride-4 pass scalar for arm64 (it unrolls the loop of 4 first).
template <int n, int s>
inline void pass(const float *__restrict xr, const float *__restrict xi, float *__restrict yr, float *__restrict yi, int tw) {
  constexpr int m = n / 4;
  for (int p = 0; p < m; p++) {
    const float w1r = TW.r[0][tw + p], w1i = TW.i[0][tw + p], w2r = TW.r[1][tw + p], w2i = TW.i[1][tw + p];
    const float w3r = TW.r[2][tw + p], w3i = TW.i[2][tw + p];
    for (int q = 0; q < s; q += 4) {
      const int i = q + s * p, o = q + 4 * s * p;
      const f4 ar = load4(xr + i), ai = load4(xi + i), br = load4(xr + i + s * m), bi = load4(xi + i + s * m);
      const f4 cr = load4(xr + i + 2 * s * m), ci = load4(xi + i + 2 * s * m), dr = load4(xr + i + 3 * s * m), di = load4(xi + i + 3 * s * m);
      const f4 apcr = ar + cr, apci = ai + ci, amcr = ar - cr, amci = ai - ci;
      const f4 bpdr = br + dr, bpdi = bi + di, bmdr = br - dr, bmdi = bi - di;
      // a + c + b + d;  w1 (a - c - i (b - d));  w2 (a + c - b - d);  w3 (a - c + i (b - d))
      const f4 t1r = amcr + bmdi, t1i = amci - bmdr, t2r = apcr - bpdr, t2i = apci - bpdi, t3r = amcr - bmdi, t3i = amci + bmdr;
      store4(yr + o, apcr + bpdr), store4(yi + o, apci + bpdi);
      if (n == 4) {  // the last pass: every twiddle is 1
        store4(yr + o + s, t1r), store4(yi + o + s, t1i), store4(yr + o + 2 * s, t2r), store4(yi + o + 2 * s, t2i);
        store4(yr + o + 3 * s, t3r), store4(yi + o + 3 * s, t3i);
      } else {
        store4(yr + o + s, w1r * t1r - w1i * t1i), store4(yi + o + s, w1r * t1i + w1i * t1r);
        store4(yr + o + 2 * s, w2r * t2r - w2i * t2i), store4(yi + o + 2 * s, w2r * t2i + w2i * t2r);
        store4(yr + o + 3 * s, w3r * t3r - w3i * t3i), store4(yi + o + 3 * s, w3r * t3i + w3i * t3r);
      }
    }
  }
}

// The first pass (n = 1024, stride 1), four p at a time by hand: its four outputs per p interleave (y[4 p .. 4 p + 3]),
// which no compiler vectorises reliably.
// Four vectors of outputs, element j of each for p + j, transposed into four straight stores.
inline void pass_first(const float *__restrict xr, const float *__restrict xi, float *__restrict yr, float *__restrict yi) {
  constexpr int m = N / 4;
  const auto put = [](float *y, f4 o0, f4 o1, f4 o2, f4 o3) {
    const f4 t0 = __builtin_shufflevector(o0, o1, 0, 4, 1, 5), t1 = __builtin_shufflevector(o2, o3, 0, 4, 1, 5);
    const f4 t2 = __builtin_shufflevector(o0, o1, 2, 6, 3, 7), t3 = __builtin_shufflevector(o2, o3, 2, 6, 3, 7);
    store4(y, __builtin_shufflevector(t0, t1, 0, 1, 4, 5)), store4(y + 4, __builtin_shufflevector(t0, t1, 2, 3, 6, 7));
    store4(y + 8, __builtin_shufflevector(t2, t3, 0, 1, 4, 5)), store4(y + 12, __builtin_shufflevector(t2, t3, 2, 3, 6, 7));
  };
  for (int p = 0; p < m; p += 4) {
    const f4 ar = load4(xr + p), ai = load4(xi + p), br = load4(xr + p + m), bi = load4(xi + p + m);
    const f4 cr = load4(xr + p + 2 * m), ci = load4(xi + p + 2 * m), dr = load4(xr + p + 3 * m), di = load4(xi + p + 3 * m);
    const f4 w1r = load4(&TW.r[0][p]), w1i = load4(&TW.i[0][p]), w2r = load4(&TW.r[1][p]), w2i = load4(&TW.i[1][p]);
    const f4 w3r = load4(&TW.r[2][p]), w3i = load4(&TW.i[2][p]);
    const f4 apcr = ar + cr, apci = ai + ci, amcr = ar - cr, amci = ai - ci;
    const f4 bpdr = br + dr, bpdi = bi + di, bmdr = br - dr, bmdi = bi - di;
    const f4 t1r = amcr + bmdi, t1i = amci - bmdr, t2r = apcr - bpdr, t2i = apci - bpdi, t3r = amcr - bmdi, t3i = amci + bmdr;
    put(yr + 4 * p, apcr + bpdr, w1r * t1r - w1i * t1i, w2r * t2r - w2i * t2i, w3r * t3r - w3i * t3i);
    put(yi + 4 * p, apci + bpdi, w1r * t1i + w1i * t1r, w2r * t2i + w2i * t2r, w3r * t3i + w3i * t3r);
  }
}

}  // namespace

// 1024 = 4^5: five radix-4 passes, alternating between the two pairs of arrays; the fifth lands in (tr, ti).
void fft1024(float *re, float *im, float *tr, float *ti) {
  pass_first(re, im, tr, ti);
  pass<256, 4>(tr, ti, re, im, 256);
  pass<64, 16>(re, im, tr, ti, 256 + 64);
  pass<16, 64>(tr, ti, re, im, 256 + 64 + 16);
  pass<4, 256>(re, im, tr, ti, 0);
}

void fft1024(std::complex<float> *x) {
  float re[N], im[N], tr[N], ti[N];
  for (int i = 0; i < N; i++) re[i] = x[i].real(), im[i] = x[i].imag();
  fft1024(re, im, tr, ti);
  for (int i = 0; i < N; i++) x[i] = {tr[i], ti[i]};
}

}  // namespace hdz
