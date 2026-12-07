#include "blocks.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstring>

#include "hdz.h"
#include "frontend.h"
#include "tables.h"
#include "vec.h"

namespace hdz {

namespace {

// A block's stream bits packed into one word, the first bit at the top; reads past the end are 0 (thumb pads with
// zeros where it indexes past the end). Positions stay under 128.
struct Bits {
  unsigned __int128 x;
  int n;
  uint64_t from(int p) const { return uint64_t((x << (p & 127)) >> 64); }  // the 64 bits from p, the first at the top
  int at(int i) const { return int(x >> (127 - i)) & 1; }
  int num(int a, int w) const { return int(from(a) >> 1 >> (63 - w)); }  // w bits from a, first bit most significant
};

// Stream bits given one per byte (the tests' and the tool's entry points).
Bits pack(const uint8_t *bits, int n) {
  unsigned __int128 x = 0;
  for (int i = 0; i < n; i++) x = x << 1 | (bits[i] & 1);
  return {x << (128 - n), n};
}

// Eight cells -> their 16 sign bits (per cell I then Q, the first cell at the top) and, 16 bits higher, their 16
// inner/outer bits the same way: the cells as one word, each byte's two bits moved together in three halvings.
inline uint64_t gather8(const uint8_t *cells) {
  uint64_t w;
  __builtin_memcpy(&w, cells, 8);
  w = __builtin_bswap64(w);  // (little-endian) the first cell at the top
  w = (w & 0x0505050505050505u) << 1 | (w >> 1 & 0x0505050505050505u);  // I before Q, inner before outer
  const auto halve = [](uint64_t t) {
    t = (t | t >> 6) & 0x000f000f000f000fu;
    t = (t | t >> 12) & 0x000000ff000000ffu;
    return (t | t >> 24) & 0xffff;
  };
  return halve(w & 0x0303030303030303u) | halve(w >> 2 & 0x0303030303030303u) << 16;
}

// The stream bits of a luma block's 22 cells and of a chroma block's 9, as unit_bits orders them: the sign bits
// cell by cell, then the inner/outer bits the same way. (The last eight cells overlap the ones before.)
inline Bits luma_bits(const uint8_t *cells) {
  const uint64_t a = gather8(cells), b = gather8(cells + 8), c = gather8(cells + 14);
  const uint64_t s = (a & 0xffff) << 28 | (b & 0xffff) << 12 | (c & 0xfff), m = (a >> 16) << 28 | (b >> 16) << 12 | (c >> 16 & 0xfff);
  return {(static_cast<unsigned __int128>(s) << 44 | m) << 40, 88};
}
inline Bits chroma_bits(const uint8_t *cells) {
  const uint64_t a = gather8(cells), b = gather8(cells + 1);
  const uint64_t s = (a & 0xffff) << 2 | (b & 3), m = (a >> 16) << 2 | (b >> 16 & 3);
  return {static_cast<unsigned __int128>(s << 18 | m) << 92, 36};
}

// thumb._groups for one block: cnt sign bits then cnt magnitudes of width v, value sign * magnitude * step, a
// magnitude cut by the end of the stream is 0, the group is skipped if its signs do not fit, and a width of 0 means
// no group. Returns the next p. A group is at most 64 bits (8 values of 7), cut out of the stream once; no
// branches, because which groups a block has and how wide is as good as random (mispredicted branches were a
// quarter of the block decoder's time).
inline int group(const Bits &x, int p, int32_t *out, int first, int cnt, int v, int32_t step) {
  const uint64_t g = x.from(p);
  const bool fits = p + cnt <= x.n;
  for (int k = 0; k < cnt; k++) {
    const int a = cnt + k * v;  // of this magnitude, within the group
    const int32_t mag = int32_t((g << a) >> 1 >> (63 - v));
    out[first + k] = fits && p + a + v <= x.n ? ((g >> (63 - k) & 1) ? -mag : mag) * step : 0;
  }
  return v ? p + cnt + cnt * v : p;
}

// thumb's orthonormal 8-point DCT basis: d[k][n]; d2, the same patterns at the luma's width for the colour (its 8
// samples a row span 16 pixels): each pixel's value at its place, sample n's centre lying between pixels 2n and 2n + 1,
// so the colour runs smoothly across a unit (kepyur's, and thumb's, had every value twice). How the goggles widen the
// colour their DVR cannot show (its own colour coding wipes out detail that fine), so this is the way that looks
// best; it costs nothing (the same table, other values). at[v][u]: the zigzag place of vertical frequency v,
// horizontal u.
struct Dct {
  float d[8][8], d2[8][16];
  uint8_t at[8][8];
  Dct() {
    const auto basis = [](int k, double n) {  // pattern k at sample place n
      return float(std::sqrt(2.0 / 8) * std::cos(M_PI * (n + 0.5) * k / 8) / (k ? 1 : std::sqrt(2.0)));
    };
    for (int k = 0; k < 8; k++) {
      for (int n = 0; n < 8; n++) d[k][n] = basis(k, n);
      for (int m = 0; m < 16; m++) d2[k][m] = basis(k, (m - 0.5) / 2);
    }
    for (int k = 0; k < 64; k++) at[ZIGZAG[k].v][ZIGZAG[k].u] = uint8_t(k);
  }
};

const Dct DCT;

// thumb._idct of a block's first SENT zigzag coefficients (all it can carry) x scale, to 8 lines of WD values,
// `stride` apart: WD = 8, or 16 for the colour at the luma's width (Dct d2). The coefficients sit in a corner of the
// block: horizontal + vertical frequency <= DIAG, vertical <= VMAX. Along the lines first (per vertical frequency the
// sum of its coefficients' patterns, WD values), then down: line i and line 7 - i are the even vertical frequencies'
// sum plus and minus the odd ones'. Every place of the corner is done, zero or not: about 12 (luma) and 5 (chroma)
// coefficients are nonzero, but skipping the rest costs more in mispredicted branches than doing it.
template <int WD, int SENT, int DIAG, int VMAX>
inline void idct(const int32_t *coef, float scale, float *o, ptrdiff_t stride) {
  constexpr int NV = WD / 4;
  const float *h = WD == 8 ? &DCT.d[0][0] : &DCT.d2[0][0];
  float c[64];
  for (int k = 0; k < SENT; k++) c[k] = float(coef[k]) * scale;
  for (int k = SENT; k < 64; k++) c[k] = 0;  // places of the corner past the last coefficient sent
  f4 sum[VMAX + 1][NV];
  for (int v = 0; v <= VMAX; v++)
    for (int n = 0; n < NV; n++) {
      f4 acc = load4(h + 4 * n) * c[DCT.at[v][0]];
      for (int u = 1; u + v <= DIAG; u++) acc += load4(h + u * WD + 4 * n) * c[DCT.at[v][u]];
      sum[v][n] = acc;
    }
  for (int i = 0; i < 4; i++)
    for (int n = 0; n < NV; n++) {
      f4 even = sum[0][n] * DCT.d[0][i], odd = sum[1][n] * DCT.d[1][i];
      for (int v = 2; v <= VMAX; v += 2) even += sum[v][n] * DCT.d[v][i];
      for (int v = 3; v <= VMAX; v += 2) odd += sum[v][n] * DCT.d[v][i];
      const f4 top = even + odd, bottom = even - odd;  // d[v][7 - i] = d[v][i], negated for odd v
      __builtin_memcpy(o + i * stride + 4 * n, &top, sizeof top);
      __builtin_memcpy(o + (7 - i) * stride + 4 * n, &bottom, sizeof bottom);
    }
}

uint8_t clip(float v) { return uint8_t(std::clamp(v, 0.0f, 255.0f)); }  // then truncated, like astype(uint8)

}  // namespace

void unit_bits(const uint8_t *cells, uint8_t luma[2][88], uint8_t chroma[2][36]) {
  for (int j = 0; j < 2; j++)
    for (int c = 0; c < 22; c++) {
      uint8_t v = cells[22 * j + c];
      luma[j][2 * c] = v & 1, luma[j][2 * c + 1] = v >> 1 & 1;
      luma[j][44 + 2 * c] = v >> 2 & 1, luma[j][45 + 2 * c] = v >> 3 & 1;
    }
  for (int h = 0; h < 2; h++)
    for (int c = 0; c < 9; c++) {
      uint8_t v = cells[44 + 9 * h + c];
      chroma[h][2 * c] = v & 1, chroma[h][2 * c + 1] = v >> 1 & 1;
      chroma[h][18 + 2 * c] = v >> 2 & 1, chroma[h][19 + 2 * c] = v >> 3 & 1;
    }
}

namespace {

// The step of the luma's zigzag coefficients 8 to 31: 2867, 0.7 of kepyur's (tables STEPS, 4096). What the VTX's
// step is there the goggles' DVR cannot tell: its HEVC (QP 34-39) keeps no lattice that fine, as pictures put on
// kepyur's steps and through an HEVC at that QP show. So the decoder takes the step that looks best (the app's
// recordings of a real VTX, 2026-12-06, compared at 1, 0.7 and 0.5 of kepyur's): on kepyur's the blocks carry a woven
// ripple, across ground and leaves and in the sky between branches; 0.7 calms it and keeps the texture, 0.5 is too
// smooth. Edges and branches stay either way (they are in the lower coefficients).
constexpr int32_t HIGH_STEP = 2867;

// The coefficients a block can carry, zigzag order: 32 (luma) and 16 (chroma), 0 where not sent or not read.
void luma(const Bits &x, int32_t out[32]) {
  std::memset(out, 0, 32 * sizeof(int32_t));
  const Lw lw = LUMA_TAB[x.num(0, 6)];
  int p = 99;  // thumb: a code not in the table reads nothing
  if (lw.L >= 0) {
    out[0] = (x.at(21) ? -1 : 1) * x.num(25, lw.L) * DC_STEP * 8;
    for (int k = 0; k < 3; k++) out[1 + k] = (x.at(22 + k) ? -1 : 1) * (2 * x.num(25 + lw.L + k * lw.w, lw.w) + 1) * (STEP1 / 2);
    p = 25 + lw.L + 3 * lw.w;
  }
  p = group(x, p, out, 4, 4, x.num(6, 3), STEPS[4]);
  int nxt = 99;
  const Ab ab = CFIELD[x.num(9, 4)];
  if (ab.a >= 0 && p < 88) {
    const int a = ab.a, b = ab.b;
    nxt = p + (a + b ? 4 + 2 * a + 2 * b : 0);
    const int off[4] = {0, a, 2 * a, 2 * a + b}, wd[4] = {a, a, b, b};
    for (int k = 0; a + b && k < 4; k++) {
      int s = p + 4 + off[k];
      out[8 + k] = s + wd[k] <= 88 ? (x.at(p + k) ? -1 : 1) * x.num(s, wd[k]) * HIGH_STEP : 0;
    }
  }
  nxt = group(x, nxt, out, 12, 4, x.num(13, 3), HIGH_STEP);
  nxt = group(x, nxt, out, 16, 8, x.num(16, 3), HIGH_STEP);
  group(x, nxt, out, 24, 8, x.num(19, 2), HIGH_STEP);
}

void chroma(const Bits &x, int32_t out[16]) {
  std::memset(out, 0, 16 * sizeof(int32_t));
  const int code = x.num(0, 5);
  const Lw lw = LUMA_TAB[code];  // codes 0..31 are all in the table
  int p = 10;                    // code 0 (no colour) has no sign bits
  if (code != 0) {
    out[0] = (x.at(10) ? -1 : 1) * x.num(14, lw.L) * CDC_STEP * 8;
    for (int k = 0; k < 3; k++)
      if (14 + lw.L + (k + 1) * lw.w <= 36)
        out[1 + k] = (x.at(11 + k) ? -1 : 1) * (2 * x.num(14 + lw.L + k * lw.w, lw.w) + 1) * (CSTEP1 / 2);
    p = 14 + lw.L + 3 * lw.w;
  }
  p = group(x, p, out, 4, 4, x.num(5, 3), CSTEP2);
  group(x, p, out, 8, 8, x.num(8, 2), CSTEP2);
}

}  // namespace

void luma_coefficients(const uint8_t bits[88], int32_t out[64]) {
  std::memset(out, 0, 64 * sizeof(int32_t));
  luma(pack(bits, 88), out);
}

void chroma_coefficients(const uint8_t bits[36], int32_t out[64]) {
  std::memset(out, 0, 64 * sizeof(int32_t));
  chroma(pack(bits, 36), out);
}

void decode_frame(const Mode &mode, const uint8_t *cells, size_t n_cells, uint8_t *rgbx, Profile *prof) {
  decode_rows(mode, cells, n_cells, rgbx, 0, mode.rows, prof);
}

void decode_rows(const Mode &mode, const uint8_t *cells, size_t n_cells, uint8_t *rgbx, int row0, int row1,
                 Profile *prof) {
  n_cells = std::min(n_cells, mode.stream());
  const int units = mode.units, w = mode.w;
  uint8_t pad[UNIT];
  int32_t coef[32];
  // one picture row of 8 lines (the first w columns of each); the colour at the luma's width (Dct d2)
  float Y[8][MAX_W], Cb[8][MAX_W], Cr[8][MAX_W];
  const auto now = [] { return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count(); };
  for (int r = row0; r < row1; r++) {
    const double t0 = prof ? now() : 0;
    for (int u = 0; u < units; u++) {
      const size_t at = (size_t(r) * units + u) * UNIT;
      const uint8_t *unit = cells + at;
      if (at + UNIT > n_cells) {  // the stream ends inside or before this unit
        std::memset(pad, 0, UNIT);
        if (at < n_cells) std::memcpy(pad, cells + at, n_cells - at);
        unit = pad;
      }
      // a unit of 62 cells: two luma blocks (22 cells each), then its chroma halves (Cb = cells 44-52, Cr = 53-61)
      for (int j = 0; j < 2; j++) {
        luma(luma_bits(unit + 22 * j), coef);
        idct<8, 32, 7, 6>(coef, 128.0f / 24576, &Y[0][u * 16 + 8 * j], MAX_W);
        chroma(chroma_bits(unit + 44 + 9 * j), coef);
        idct<16, 16, 5, 4>(coef, 127.0f / 1920, j ? &Cr[0][u * 16] : &Cb[0][u * 16], MAX_W);
      }
    }
    const double t1 = prof ? now() : 0;
    for (int i = 0; i < 8; i++) {
      uint8_t *p = rgbx + (size_t(r) * 8 + i) * w * 4;
      for (int x = 0; x < w; x++) {
        const float L = 128 + Y[i][x], cb = Cb[i][x], cr = Cr[i][x];  // three straight arrays: the loop vectorises
        const uint32_t px = uint32_t(clip(L + 1.402f * cr)) | uint32_t(clip(L - 0.344f * cb - 0.714f * cr)) << 8 |
                            uint32_t(clip(L + 1.772f * cb)) << 16 | 0xffu << 24;
        // R, G, B, 255 in memory order (little-endian). The builtin, not std::memcpy: Android builds define
        // _FORTIFY_SOURCE, whose checked memcpy keeps this loop scalar (3 x slower)
        __builtin_memcpy(p + 4 * x, &px, 4);
      }
    }
    if (prof) prof->blocks += t1 - t0, prof->colour += now() - t1;
  }
}

}  // namespace hdz
