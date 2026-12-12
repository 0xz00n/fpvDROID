// How sure the front end is of each picture cell it gives (FrontEnd::set_doubt), for blocks.h Hide.
#pragma once
#include <cstdint>

namespace hdz {

// A picture cell as the front end gives it (FrontEnd::FrameFn): its four stream bits in the low half of its byte
// (kCellBits: the signs of I and Q, then whether each is on the outer level), and above them its doubts:
// kSignDoubt when its less sure sign bit's log-likelihood ratio t is under kDoubtT (a chance of being wrong over 1 in
// 21), kLevelDoubt the same of its less sure level bit. For a sign bit t = 2 a |x| / s2, for a level bit
// a |(|x| - 1.5 a)| / s2, with x that bit's coordinate of the cell's equalized point, a the inner level (0.447) and s2
// the noise power per coordinate, which the symbol's own error to the nearest points gives (the mean square: the noise
// has heavy tails, which a fit to its core would miss). blocks.h Hide puts the doubts to use, with what each bit does
// to its block. (Measured: finer doubts, two bits each, or one for each of the four bits, found no more.)
constexpr uint8_t kCellBits = 0x0f, kSignDoubt = 0x10, kLevelDoubt = 0x20;
constexpr float kDoubtT = 3;

// The doubts of n cells of a picture symbol, added over their stream bits. z: their equalized points (re, im pairs),
// from the lowest carrier up, but for the scale k (FrontEnd::Equalized::scale); c: their stream bits from the highest
// carrier down, as FrontEnd::take_cells lays them out (z's first cell's at c[n - 1]). u: a / 2 s2, from the symbol's
// error (a sign bit's t is 4 u |x|, a level bit's 2 u times its margin). No branches: vectorises.
void add_doubts(const float *z, int n, float k, float u, uint8_t *c);

}  // namespace hdz
