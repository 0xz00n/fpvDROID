// Constants of the HDZero picture format, generated from spike/thumb.py and spike/ofdm.py (spike/gen_tables.py).
#pragma once
#include <array>
#include <cstdint>

namespace hdz {

struct Lw { int8_t L, w; };  // bits of the brightness / mean number and of each level-1 value; {-1, -1} = not in the table
struct Ab { int8_t a, b; };  // field C: widths of group C's first two and last two magnitudes; {-1, -1} = unread
struct VU { uint8_t v, u; }; // zigzag index -> (row, column) frequency

extern const std::array<Lw, 64> LUMA_TAB;
extern const std::array<Ab, 16> CFIELD;
extern const std::array<int32_t, 32> STEPS;  // (8 to 31: kepyur's. This decoder has its own: blocks.cpp HIGH_STEP)
extern const std::array<VU, 64> ZIGZAG;

// OFDM (spike/ofdm.py): FFT bin j of a symbol after fftshift carries carrier K = j - 513 (j = K + 513).
constexpr int N = 1024, CP = 32, T = N + CP;  // (a frame's length is its mode's: mode.h)
extern const std::array<int16_t, 24> PILOTS;        // continual pilots, carrier numbers
extern const std::array<int8_t, 24> PILOT_SIGNS;    // their measured signs
extern const uint8_t XOR_PATTERN[4][N];             // 16QAM point 0..15 per pilot phase and bin (ofdm.K order)
extern const uint8_t DATA_CELL[4][N];               // 1 = picture cell (ofdm.DATA_CELLS), per pilot phase and bin

// The data link (spike/osd.py): the 8 idle blocks as sent (16 bytes each, msb first; place 0 has the odd sync word),
// and where each data bit of a block's 15 bytes sits in its 120 payload bits (both msb first).
extern const uint8_t DL_IDLE[8][16];
extern const uint8_t DL_PERM[120];

constexpr int32_t DC_STEP = 128, STEP1 = 1024, CDC_STEP = 32, CSTEP1 = 160, CSTEP2 = 320;

}  // namespace hdz
