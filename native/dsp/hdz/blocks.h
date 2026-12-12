// Block decoder: picture stream (one byte per cell) -> DCT coefficients -> frame. Port of spike/thumb.py.
#pragma once
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <vector>

#include "mode.h"

namespace hdz {

// One unit of 62 cells -> the stream bits of its two luma blocks (22 cells) and its chroma halves (Cb = cells
// 44-52, Cr = 53-61): per block the sign bits cell by cell (I then Q), then the inner/outer bits the same way.
void unit_bits(const uint8_t *cells, uint8_t luma[2][88], uint8_t chroma[2][36]);

// 88 / 36 stream bits (0 or 1) -> 64 DCT coefficients in zigzag order: exact integers, the luma's first 32 and the
// colour's first 16, 0 where not sent. (thumb.luma_coefficients / chroma_coefficients for the means only: the other
// values are as the goggles draw them, blocks.cpp luma.)
void luma_coefficients(const uint8_t bits[88], int32_t out[64]);
void chroma_coefficients(const uint8_t bits[36], int32_t out[64]);

// Hiding what was received badly. Every block is coded alone and the picture has no error correction, so a wrong bit
// spoils one block of one frame and nothing else: a block decoded from cells the radio was unsure of flashes for a
// frame. With a Hide, decode_rows shows such a block as it was last shown instead: from the cells it was shown from
// then, which the Hide keeps. How much a block is to be doubted is the damage its wrong bits are expected to do: each
// doubted bit (its cell's doubts, doubt.h kSignDoubt, kLevelDoubt), at a chance of 0.2, times what it would do to
// the block as the parse reads it (a bit of a value's size moves the value by its place's worth of steps, a sign bit
// by twice the value, a bit the block does not read by nothing, a bit of its header, which moves every field after it,
// by what such a bit does on average), as the RMS change of the block's pixels, in levels.
// A unit is four blocks coded apart, two of luma side by side and its Cb and Cr over both. Of those are kept:
// - all of an 8 x 8 half (its luma block and the unit's colour) when the damage of its luma block and of the unit's two
//   colour blocks comes to more than `limit`: noise comes in bursts, and where a unit's colour is in doubt its luma is
//   wrong more often than its own doubts say. A luma block at most kHideFrames frames in a row: then it is shown
//   whatever its cells, so that no part of the picture stands still for long.
// - a colour block alone when its own damage is over `colour`, the luma shown as it came: a colour a few frames old
//   shows far less than a block that stands still, so it is kept on less doubt and longer, kHideColourFrames in a row;
//   and on the doubts of its cells' own carriers (kSignDoubtCarrier, kLevelDoubtCarrier), which the first rule leaves
//   out: a carrier that is always bad has the same blocks' cells in every frame, and they would be kept again and
//   again.
// A colour block that would be kept is shown all the same when it is as the one shown, or as the one that came the
// frame before (within kHideAgree levels, RMS): two receptions do not go wrong alike, so it is right, and the scene's
// colour has stayed or has moved on. Without that a block doubted in every frame, as those on a bad carrier are, was
// kept blindly, and what was shown when its turn came, as often wrong as any, stood for frames. (20: a colour block
// that is right moves by more than 10 from frame to frame in a flight; at 45 wrong ones pass for it.)
// Cells past the end of the stream count as doubted. Measured on the app's recordings (docs/development.md, HDZero,
// "Hiding blocks received badly").
constexpr int kHideFrames = 2, kHideColourFrames = 4;
constexpr float kHideLimit = 64, kHideColour = 20;  // levels of damage expected
constexpr float kHideAgree = 20;                    // levels apart, RMS
constexpr uint8_t kHideNothing = 255;               // an age that keeps nothing: no picture before it
constexpr int kMaxUnits = MAX_W / 16;               // units a row, and cells a unit, of any mode
constexpr int kMaxUnitCells = largest([](const Mode &m) { return m.unit.cells(); });
struct Hide {
  // Per unit of the picture (mode.units a row), from the first row decode_rows is given:
  uint8_t *age;    // 4 each: frames in a row its two luma blocks, its Cb and its Cr have been kept (kHideNothing: none)
  uint8_t *shown;  // mode.unit.cells() each: its cells as each of those blocks was last shown
  uint8_t *came;   // the same: a colour block's cells as they last came, where it was kept instead
  float limit = kHideLimit, colour = kHideColour;
};
// A Hide's memory: that of the last picture decoded with it, of whichever mode.
class HideState {
 public:
  // The Hide for decode_rows given `mode`'s rows from row0 on (the cells and the pixels from that row's). A picture of
  // another mode than the last has nothing before it: none of it is kept.
  Hide from(const Mode &mode, int row0, float limit = kHideLimit, float colour = kHideColour) {
    if (&mode != mode_) clear(), mode_ = &mode;
    const size_t u = size_t(row0) * mode.units, c = size_t(mode.unit.cells()) * u;
    return {age_.data() + 4 * u, shown_.data() + c, came_.data() + c, limit, colour};
  }
  // Nothing before the next picture: what is kept is decoded again from the cells it was last shown from, which are
  // of a picture long gone after one decoded without the Hide (hdz_watch.cpp: hiding off).
  void clear() { std::fill(age_.begin(), age_.end(), kHideNothing); }

 private:
  std::vector<uint8_t> age_ = std::vector<uint8_t>(size_t(MAX_ROWS) * kMaxUnits * 4);
  std::vector<uint8_t> shown_ = std::vector<uint8_t>(size_t(MAX_ROWS) * kMaxUnits * kMaxUnitCells), came_ = shown_;
  const Mode *mode_ = nullptr;
};

// One frame's picture stream (n_cells bytes, sending order), in units of mode.unit.cells() cells (1080p30's blocks are
// smaller: mode.h) -> mode.w x mode.h x 4 bytes R, G, B, 255: thumb.rgb, but for the values of the coefficients
// (blocks.cpp luma) and the colour at each pixel's place (Dct d2). Cells past n_cells decode as zero bits.
// prof (optional): seconds spent in the blocks (parse + inverse DCT) and in the colour conversion are added to it.
// hide (optional): blocks received badly are shown as they were last shown (Hide).
struct Profile;
void decode_frame(const Mode &mode, const uint8_t *cells, size_t n_cells, uint8_t *rgbx, Profile *prof = nullptr,
                  const Hide *hide = nullptr);
// The same for picture rows row0 <= r < row1 only (8 lines each, mode.rows in a frame). Rows do not depend on each
// other: threads may decode different rows of one frame at the same time.
void decode_rows(const Mode &mode, const uint8_t *cells, size_t n_cells, uint8_t *rgbx, int row0, int row1,
                 Profile *prof = nullptr, const Hide *hide = nullptr);

}  // namespace hdz
