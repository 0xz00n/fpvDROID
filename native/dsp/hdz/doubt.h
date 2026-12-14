// How sure the front end is of each picture cell it gives (FrontEnd::set_doubt), for blocks.h Hide.
#pragma once
#include <cstdint>
#include <vector>

namespace hdz {

// A picture cell as the front end gives it (FrontEnd::FrameFn): its four stream bits in the low half of its byte
// (kCellBits: the signs of I and Q, then whether each is on the outer level), and above them its doubts:
// kSignDoubt when its less sure sign bit's log-likelihood ratio t is under kDoubtT (a chance of being wrong over 1 in
// 21), kLevelDoubt the same of its less sure level bit. For a sign bit t = 2 a |x| / s2, for a level bit
// a |(|x| - 1.5 a)| / s2, with x that bit's coordinate of the cell's equalized point, a the inner level (0.447) and s2 the
// noise power per coordinate, which the symbol's own error to the nearest points gives (the mean square: the noise has
// heavy tails, which a fit to its core would miss). blocks.h Hide puts the doubts to use, with what each bit does to its
// block. (Measured: finer doubts, two bits each, or one for each of the four bits, found no more.)
// kSignDoubtCarrier and kLevelDoubtCarrier are the same two with the cell's own carrier counted: s2 times how much
// worse that carrier runs than its symbols, where it clearly does (over kCarrierWorse times their mean error, as a
// running mean over every kCarrierEvery-th picture symbol, kCarrierRate of each where it carries a cell: about two
// and a half frames). They are set wherever the first two are, and on such a carrier more often. Some carriers are
// worse all the time: those at the adapter's own centre, 1 or 2 MHz from the signal's on most channels, stay 6 to 9 dB
// noisier with its offset taken out, and in a mode whose frames are a whole number of pilot cycles their cells are the
// same blocks' in every frame. Hide takes these for a colour block kept by itself only: a block kept on them is kept
// again and again.
constexpr uint8_t kCellBits = 0x0f, kSignDoubt = 0x10, kLevelDoubt = 0x20, kSignDoubtCarrier = 0x40,
                  kLevelDoubtCarrier = 0x80;
constexpr float kDoubtT = 3;
constexpr int kCarrierEvery = 9;  // (odd: every one of the 4 pilot phases' cells is counted)
constexpr float kCarrierRate = 1.0f / 64, kCarrierWorse = 1.5f;

// The doubts of n cells of a picture symbol, added over their stream bits (and the same as the carrier's: those of
// the carriers that run worse are CarrierNoise's to add). z: their equalized points (re, im pairs), from the lowest
// carrier up, but for the scale k (FrontEnd::Equalized::scale); c: their stream bits from the highest carrier down, as
// FrontEnd::take_cells lays them out (z's first cell's at c[n - 1]). u: a / 2 s2, from the symbol's error (a sign
// bit's t is 4 u |x|, a level bit's 2 u times its margin). No branches: vectorises.
void add_doubts(const float *z, int n, float k, float u, uint8_t *c);

// Each carrier's own noise against its symbols', and the carrier's doubts of the cells of those that run worse.
class CarrierNoise {
 public:
  // After add_doubts, of a picture symbol's band (EqIn::NB carriers, -444 to 444): z as add_doubts takes them, the
  // whole band, its centre carrier and those above it on scale[1]; cell: 1 for each carrier with a cell in the
  // symbol's pilot phase (tables.h DATA_CELL); inv_mean: 1 over the symbol's squared error a cell (u = 0.447 of it);
  // c: as add_doubts has it. Every kCarrierEvery-th symbol it measures, the rest only add.
  void add_doubts(const float *z, const float *scale, const uint8_t *cell, float inv_mean, float u, uint8_t *c);

 private:
  std::vector<float> err_;        // per carrier of the band: its error against its symbols' (none yet: empty)
  std::vector<uint16_t> worse_;   // the carriers that run worse than kCarrierWorse of it ...
  std::vector<float> worse_w_;    // ... and 1 over how much
  unsigned tick_ = 0;             // picture symbols since the first
};

}  // namespace hdz
