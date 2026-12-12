#include "blocks.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstring>

#include "hdz.h"
#include "frontend.h"
#include "tables.h"
#include "vec.h"

#if defined(__aarch64__)
#include <arm_neon.h>
#endif

namespace hdz {

namespace {

// A block's stream bits packed into one word, the first bit at the top. Past the block's end every bit reads 0, at any
// position: so the goggles read a block whose fields run past its end (luma, below).
struct Bits {
  unsigned __int128 x;
  // the 64 bits from p, the first at the top
  uint64_t from(int p) const { return p < 128 ? uint64_t((x << p) >> 64) : 0; }
  int at(int i) const { return int(from(i) >> 63); }
  int num(int a, int w) const { return int(from(a) >> 1 >> (63 - w)); }  // w bits from a, first bit most significant
};

// Stream bits given one per byte (the tests' and the tool's entry points).
Bits pack(const uint8_t *bits, int n) {
  unsigned __int128 x = 0;
  for (int i = 0; i < n; i++) x = x << 1 | (bits[i] & 1);
  return {x << (128 - n)};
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

// The stream bits of a block of N cells (luma 22, chroma 9; 1080p30: 19 and 8), as unit_bits orders them: the sign
// bits cell by cell, then the inner/outer bits the same way. Eight cells at a time; the last eight overlap the ones
// before.
template <int N>
inline Bits block_bits(const uint8_t *cells) {
  static_assert(N >= 8 && N <= 32, "a block's sign bits fit one word, its bits the 128");
  uint64_t s = 0, m = 0;
  for (int c = 0; c + 8 <= N; c += 8) {
    const uint64_t g = gather8(cells + c);
    s = s << 16 | (g & 0xffff), m = m << 16 | g >> 16;
  }
  if constexpr (N % 8 != 0) {
    constexpr int r = 2 * (N % 8);  // the bits of the cells left
    constexpr uint64_t mask = (uint64_t(1) << r) - 1;
    const uint64_t g = gather8(cells + N - 8);
    s = s << r | (g & mask), m = m << r | (g >> 16 & mask);
  }
  return {(static_cast<unsigned __int128>(s) << 2 * N | m) << (128 - 4 * N)};
}

// A value from its sign bit and size: sign x size x step, and for a size of 0 the value `zero` stands for, by its sign
// (luma, below). ZERO_NONE: a 0 is 0.
struct Zero {
  int32_t plus, minus;
};
constexpr Zero ZERO_NONE{0, 0};
[[maybe_unused]] inline int32_t value(bool neg, int32_t mag, int32_t step, Zero zero) {  // (arm64: four)
  const int32_t v = mag ? mag * step : neg ? zero.minus : zero.plus;
  return neg ? -v : v;
}

#if defined(__aarch64__)
typedef int32_t i4 __attribute__((vector_size(16)));  // four lanes, as vec.h's f4

// arm64: four values of a block at once (NEON), into out[0..3], each as value() has it: value k's sign is bit sb + k
// of g (the first at the top; sb + 3 < 32), its size the w[k] bits from bit l[k] of g (l[k] + w[k] <= 64), its step
// step[k], and a size of 0 stands for zp[k] or, with the sign set, zm[k]. Each size is cut by shifting its lane of g
// left by l, keeping the top 32 bits and shifting them right by 32 - w (by 32, a width of 0, NEON's shift gives 0).
// (Elsewhere head and group take the values one by one: four done lane by lane was slower, by a quarter with g++.)
inline void four(uint64_t g, i4 l, i4 w, int sb, i4 step, i4 zp, i4 zm, int32_t *out) {
  const uint64x2_t gg = vdupq_n_u64(g);
  const int32x4_t ls = (int32x4_t)l;
  const uint64x2_t lo = vshlq_u64(gg, vmovl_s32(vget_low_s32(ls))), hi = vshlq_u64(gg, vmovl_high_s32(ls));
  const uint32x4_t top = vshrn_high_n_u64(vshrn_n_u64(lo, 32), hi, 32);
  const int32x4_t mag = vreinterpretq_s32_u32(vshlq_u32(top, vsubq_s32((int32x4_t)w, vdupq_n_s32(32))));
  const uint32x4_t bit = {1u << 31, 1u << 30, 1u << 29, 1u << 28};
  const int32x4_t neg = vreinterpretq_s32_u32(vtstq_u32(vdupq_n_u32(uint32_t(g >> 32) << sb), bit));
  const int32x4_t z = vbslq_s32(vreinterpretq_u32_s32(neg), (int32x4_t)zm, (int32x4_t)zp);
  const int32x4_t v = vbslq_s32(vceqzq_s32(mag), z, vmulq_s32(mag, (int32x4_t)step));
  vst1q_s32(out, vsubq_s32(veorq_s32(v, neg), neg));  // -v where the sign is set
}
#endif

// A block's mean and its three level-1 values, into out[0..3]: their four sign bits from bit s, then their sizes one
// after another, the mean's lw.L bits wide (step mean_step, a 0 is 0) and the others' lw.w (step, zero). Returns the
// bit after them.
inline int head(const Bits &x, int s, Lw lw, int32_t mean_step, int32_t step, Zero zero, int32_t *out) {
#if defined(__aarch64__)
  const i4 at = s + 4 + lw.L * i4{0, 1, 1, 1} + lw.w * i4{0, 0, 1, 2};
  const i4 w = lw.L * i4{1, 0, 0, 0} + lw.w * i4{0, 1, 1, 1};
  four(x.from(0), at, w, s, i4{mean_step, step, step, step}, i4{0, zero.plus, zero.plus, zero.plus},
       i4{0, zero.minus, zero.minus, zero.minus}, out);
#else
  out[0] = value(x.at(s), x.num(s + 4, lw.L), mean_step, ZERO_NONE);
  for (int k = 0; k < 3; k++) out[1 + k] = value(x.at(s + 1 + k), x.num(s + 4 + lw.L + k * lw.w, lw.w), step, zero);
#endif
  return s + 4 + lw.L + 3 * lw.w;
}

// A group of one block's values, into out[0..cnt - 1] (cnt 4 or 8): cnt sign bits, then cnt sizes one after another,
// those of the first half a bits wide and of the second half b (the luma's 8 to 11 have two widths, every other group
// one: a = b). A group with no width is not sent: it has no bits and its values are 0. Returns the next p. A group is
// at most 64 bits (8 values of 7), cut out of the stream once (zeros past the block's end); no branches, because
// which groups a block has and how wide is as good as random (mispredicted branches were a quarter of the block
// decoder's time).
inline int group(const Bits &x, int p, int32_t *out, int cnt, int a, int b, int32_t step, Zero zero) {
  const bool sent = a + b != 0;
  const uint64_t g = x.from(p);
#if defined(__aarch64__)
  // (not sent: every size reads 0, and with no zero values comes out 0)
  const i4 st = i4{} + step, zp = i4{} + (sent ? zero.plus : 0), zm = i4{} + (sent ? zero.minus : 0);
  if (cnt == 4) {
    four(g, 4 + a * i4{0, 1, 2, 2} + b * i4{0, 0, 0, 1}, a * i4{1, 1, 0, 0} + b * i4{0, 0, 1, 1}, 0, st, zp, zm, out);
  } else {
    four(g, 8 + a * i4{0, 1, 2, 3}, i4{} + a, 0, st, zp, zm, out);
    four(g, 8 + 4 * a + b * i4{0, 1, 2, 3}, i4{} + b, 4, st, zp, zm, out + 4);
  }
#else
  for (int k = 0, at = cnt; k < cnt; k++) {
    const int w = k < cnt / 2 ? a : b;
    out[k] = sent ? value(g >> (63 - k) & 1, int32_t((g << at) >> 1 >> (63 - w)), step, zero) : 0;
    at += w;
  }
#endif
  return sent ? p + cnt + cnt / 2 * (a + b) : p;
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
// sum plus and minus the odd ones'. Every place of the corner is done, zero or not: skipping the zeros costs more in
// mispredicted branches than doing them. Always inlined: with two kinds of unit (rows_of) clang left it a function,
// its stride no longer a constant, a tenth slower.
template <int WD, int SENT, int DIAG, int VMAX>
[[gnu::always_inline]] inline void idct(const int32_t *coef, float scale, float *o, ptrdiff_t stride) {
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

// How a block's values are coded, past what kepyur's notes had (found 2026-12-10 against a goggles' DVR of frames this
// decoder also had off the air: H.264, 540p90 crop, 250 000 blocks; docs/development.md "HDZero block format").
//
// The VTX holds each coefficient as a whole number of low bits (LOW: 256 for the three level-1 values, 512 for 4 to
// 15, 768 for 16 to 31) and sends its sign and its size with some low bits dropped: 2 for 1 to 7, and for the later
// groups by how many of the block's bits are used before the group starts, more dropped in a block that is filling
// up: 8 to 11 and 12 to 15 drop 2, or 3 when more than 64 bits come before; 16 to 23 none, 1 past 48, 2 past 64; 24
// to 31 none. So a group's step is LOW << dropped (step_8, step_16). The switch is sharp in the DVR (the values
// double from one start bit to the next) and the stream shows it by itself: of the sizes of 0, the share with the
// sign bit set is 3 in 7 where 2 bits are dropped, 7 in 15 for 3, 1 in 3 for 1, none for 0 (a 0 counts as positive),
// in 720p60 and 1080p30 as well, at the same bits 48 and 64 (1080p30's blocks are 76 bits).
//
// A size of 0 with low bits dropped is not a 0: the sign says which side. The goggles draw it as the middle of the
// values a size of 0 covers at the group's usual 2 dropped bits, +1.5 and -2 low bits (0 to 3, and -3 to -1), in
// either state of 8 to 15; a size of m >= 1 as m steps. 16 to 31 usually drop none, and there a 0 is a 0 (16 to 23
// too where they drop some).
//
// Bits past the block's end read 0, for a field that is cut and for one that lies wholly past it: a size cut by the
// end counts with what it has (the DVR has 2 and 4 steps there, not 0), and a coefficient of a group with a width
// whose bits are all past the end is a size of 0 with a plus sign (the DVR has about +1 low bit there, and 0 where
// the group's width is 0).
constexpr int32_t LOW_1 = 256, LOW = 512, LOW_HIGH = 768;
constexpr Zero ZERO_1{LOW_1 * 3 / 2, LOW_1 * 2}, ZERO{LOW * 3 / 2, LOW * 2};
inline int32_t step_8(int p) { return p > 64 ? LOW << 3 : LOW << 2; }  // 8 to 11, 12 to 15, starting at bit p
inline int32_t step_16(int p) { return p > 64 ? LOW_HIGH << 2 : p > 48 ? LOW_HIGH << 1 : LOW_HIGH; }  // 16 to 23

// A luma block's 32 coefficients, zigzag order, 0 where not sent. Its first 21 bits are the code of its mean's and
// level-1 values' widths (LUMA_TAB), then the widths of 4 to 7, 8 to 11 (two: CFIELD), 12 to 15, 16 to 23 and 24 to 31.
void luma(const Bits &x, int32_t out[32]) {
  const int w4 = x.num(6, 3), w12 = x.num(13, 3), w16 = x.num(16, 3), w24 = x.num(19, 2);
  const Ab w8 = CFIELD[x.num(9, 4)];
  int p = head(x, 21, LUMA_TAB[x.num(0, 6)], DC_STEP * 8, LOW_1 << 2, ZERO_1, out);
  p = group(x, p, out + 4, 4, w4, w4, LOW << 2, ZERO);
  p = group(x, p, out + 8, 4, w8.a, w8.b, step_8(p), ZERO);
  p = group(x, p, out + 12, 4, w12, w12, step_8(p), ZERO);
  p = group(x, p, out + 16, 8, w16, w16, step_16(p), ZERO_NONE);
  group(x, p, out + 24, 8, w24, w24, LOW_HIGH, ZERO_NONE);
}

// A colour block's 16: its mean, the three level-1 values, 4 to 7 and 8 to 15, coded as the luma's with low bits of
// 40 throughout and 2, 1 and 0 of them dropped (steps 160, 80 and 40; the stream's sizes of 0 have the sign bit set
// 0.40, 0.32 and 0.01 of the time). The DVR bears out 1 to 7, with the zeros at the middle of what they cover (+1.5
// and -2 low bits at 2 dropped, +0.5 and -1 at 1). 8 to 15 it cannot show (its colour is at half the lines): their
// step is the format's own logic, borne out by how often they are not 0 (half the time in calm blocks, as the luma's
// 24 to 31 on their low bits).
constexpr int32_t CLOW = 40;
constexpr Zero CZERO_1{CLOW * 3 / 2, CLOW * 2}, CZERO_4{CLOW / 2, CLOW};
void chroma(const Bits &x, int32_t out[16]) {
  const int code = x.num(0, 5), w4 = x.num(5, 3), w8 = x.num(8, 2);
  const bool colour = code != 0;  // code 0: no mean or level-1 values (all 0), nor sign bits for them
  int p = head(x, 10, colour ? LUMA_TAB[code] : Lw{0, 0}, CDC_STEP * 8, CLOW << 2, colour ? CZERO_1 : ZERO_NONE, out);
  p = group(x, colour ? p : 10, out + 4, 4, w4, w4, CLOW << 1, CZERO_4);
  group(x, p, out + 8, 8, w8, w8, CLOW, ZERO_NONE);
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

namespace {

// The widest picture of the modes with units of kind K.
template <Unit K>
constexpr int widest() {
  int w = 0;
  for (const Mode *m : kModes)
    if (m->unit == K) w = std::max(w, m->w);
  return w;
}

// decode_rows for one kind of unit (mode.h Unit). The blocks' lengths are constants, and so is how far apart a row's
// lines are kept (W): with the lines a mode's width apart, a variable, 720p60 took a tenth longer.
template <Unit K>
void rows_of(const Mode &mode, const uint8_t *cells, size_t n_cells, uint8_t *rgbx, int row0, int row1, Profile *prof) {
  constexpr int LC = K.luma, CC = K.chroma, U = K.cells(), W = widest<K>();
  n_cells = std::min(n_cells, mode.stream());
  const int units = mode.units, w = mode.w;
  uint8_t pad[U];
  int32_t coef[32];
  // one picture row of 8 lines (the first w columns of each); the colour at the luma's width (Dct d2)
  float Y[8][W], Cb[8][W], Cr[8][W];
  const auto now = [] { return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count(); };
  for (int r = row0; r < row1; r++) {
    const double t0 = prof ? now() : 0;
    for (int u = 0; u < units; u++) {
      const size_t at = (size_t(r) * units + u) * U;
      const uint8_t *unit = cells + at;
      if (at + U > n_cells) {  // the stream ends inside or before this unit
        std::memset(pad, 0, U);
        if (at < n_cells) std::memcpy(pad, cells + at, n_cells - at);
        unit = pad;
      }
      // a unit: two luma blocks, then its chroma halves (720p60: cells 0-21 and 22-43, Cb 44-52, Cr 53-61)
      for (int j = 0; j < 2; j++) {
        luma(block_bits<LC>(unit + LC * j), coef);
        idct<8, 32, 7, 6>(coef, 128.0f / 24576, &Y[0][u * 16 + 8 * j], W);
        chroma(block_bits<CC>(unit + 2 * LC + CC * j), coef);
        idct<16, 16, 5, 4>(coef, 127.0f / 1920, j ? &Cr[0][u * 16] : &Cb[0][u * 16], W);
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

static_assert(std::all_of(std::begin(kModes), std::end(kModes),
                          [](const Mode *m) {
                            return m->unit == kUnit62 || m->unit == kUnit54 || m->unit == kUnit56 || m->unit == kUnit66;
                          }),
              "decode_rows has every mode's kind of unit");

}  // namespace

void decode_rows(const Mode &mode, const uint8_t *cells, size_t n_cells, uint8_t *rgbx, int row0, int row1,
                 Profile *prof) {
  if (mode.unit == kUnit62) rows_of<kUnit62>(mode, cells, n_cells, rgbx, row0, row1, prof);
  else if (mode.unit == kUnit54) rows_of<kUnit54>(mode, cells, n_cells, rgbx, row0, row1, prof);
  else if (mode.unit == kUnit56) rows_of<kUnit56>(mode, cells, n_cells, rgbx, row0, row1, prof);
  else rows_of<kUnit66>(mode, cells, n_cells, rgbx, row0, row1, prof);
}

}  // namespace hdz
