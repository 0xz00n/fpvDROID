// What kind a symbol is: the front end finds the frames' headers by it, reads their mode (mode.h) and takes the
// picture's cells from the picture symbols alone.
//
// A symbol is a picture symbol (16QAM: a quarter of its cells on the inner points) or of the header's kind (the
// header's own, and those of its kind inside the picture: QPSK-like, none there). Noise moves cells of both kinds
// over the line between inner and outer: MEASURED by kepyur on a 720p60 recording with noise added, 16 down to 8 dB
// (the share of cells on the inner points, median): the picture symbols' 0.258 clean, 0.288 at 12 dB, 0.327 at 8 dB,
// the others' 0.003, 0.054, 0.141, so they rise twice as fast. Held against a line fixed at 0.1 a header passed for
// picture from 14 dB down, so no frame began though the lock held to 6 dB, and from 10 dB so did a symbol of the
// header's kind inside the picture, which moves the rest of the frame's cells by a symbol. (kepyur's fix, 66ecb98.)
#pragma once
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <iterator>
#include <vector>

namespace hdz {

// The kind of each symbol of a run of them (since a lock, an unlock or a gap: reset()), from two measures of it: its
// power over the band as it came (came()) and, once the front end has equalized it half its channel window later,
// the share of its cells on the inner points.
class SymbolKinds {
 public:
  // look: how many symbols have come after one when it is asked about (FrontEnd look_)
  explicit SymbolKinds(int look) : came_(size_t(look) + 3) { reset(); }
  void reset() {
    std::fill(std::begin(share_), std::end(share_), CLEAN), mid_ = CLEAN;
    for (Came &c : came_) c.sym = NONE;
  }
  // Symbol `sym` as it came: its power over the band, both antennas'.
  void came(uint64_t sym, float power) { came_[sym % came_.size()] = {sym, power}; }

  // Whether symbol s is a picture symbol: its share over the line, which follows the noise. The line is put halfway
  // between the two kinds, by the picture symbols' share a: (a + 2 (a - CLEAN)) / 2, a being the median of the last
  // WIN symbols' shares, whatever they were taken for, worked out every EVERY symbols. Every symbol, in order.
  bool picture(uint64_t s, float share) {
    share_[s % WIN] = share;
    if (s % EVERY == 0) {
      float w[WIN];
      std::copy(std::begin(share_), std::end(share_), w);
      std::nth_element(w, w + WIN / 2, w + WIN);
      mid_ = w[WIN / 2];
    }
    return share >= std::clamp(1.5f * mid_ - CLEAN, MIN, MAX);
  }
  // Whether symbol s, not one by picture(), is a picture symbol all the same: one whose cells a fade has pushed
  // outwards. Between the fixed line (MIN) and the one that follows the noise is either such a symbol (the scale lags
  // the signal: the equalizer's power is a running mean of 64 symbols; on the phone's recordings of a VTX in flight
  // these cut the frames' streams short and slipped the cells after them) or one of the header's kind that noise has
  // moved inwards (1080p30 has ~21 inside a frame's picture). The header's kind are louder (QPSK on the 16QAM's
  // corners: 1.6 the picture's mean power, 2 dB), so: a picture symbol unless it is LOUD x the symbols around it, two
  // each side as they came (MEASURED on the phone's recordings: the header's kind inside the picture 1.1 to 1.3,
  // picture symbols 0.9 to 1.0; a fade changes too slowly to matter over two symbols). Only for a symbol with picture
  // symbols around it: next to a header's run the symbols around are of the header's kind too.
  bool faded_picture(uint64_t s, float share) const {
    if (share < MIN || s < 2) return false;
    float around[4];
    int n = 0;
    for (const uint64_t k : {s - 2, s - 1, s + 1, s + 2}) around[n++] = power(k);
    std::sort(around, around + 4);
    const float me = power(s);
    if (me < 0 || around[0] < 0) return false;  // (one of the five did not come)
    return me < LOUD * 0.5f * (around[1] + around[2]);
  }
  // Whether a symbol is noise alone: 0.43 of its cells on the inner points (samples that were zeros: all of them),
  // where a picture symbol at 5 dB, where the lock goes, has 0.37 (MEASURED: one in a hundred over 0.416).
  static constexpr bool noise_alone(float share) { return share > NOISE; }

  // The window the median is of. Longer than kepyur's 64: 540p90 crop's header has 52 symbols of its kind in a row,
  // and the median must be a picture symbol's.
  static constexpr int WIN = 128;

 private:
  static constexpr float CLEAN = 0.258f, MIN = 0.1f, MAX = 0.3f, NOISE = 0.42f, LOUD = 1.08f;
  static constexpr int EVERY = 8;
  static constexpr uint64_t NONE = ~uint64_t(0);
  struct Came {
    uint64_t sym;  // NONE: no symbol of this run
    float power;
  };
  // Symbol sym's power as it came; < 0: it did not come in this run (or too long ago)
  float power(uint64_t sym) const {
    const Came &c = came_[sym % came_.size()];
    return c.sym == sym ? c.power : -1;
  }

  float share_[WIN], mid_;
  std::vector<Came> came_;  // by sym: the symbol asked about, the two before it and the `look` after it
};

}  // namespace hdz
