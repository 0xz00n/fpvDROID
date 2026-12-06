#pragma once
#include <complex>

namespace hdz {

// 1024-point forward FFT, X[k] = sum x[n] exp(-2 pi i k n / 1024), natural order in and out, on split real /
// imaginary arrays (the loops vectorise): the result is left in (tr, ti); (re, im) is overwritten.
void fft1024(float *re, float *im, float *tr, float *ti);
// The same on one array, in place (acquisition, checks).
void fft1024(std::complex<float> *x);

}  // namespace hdz
