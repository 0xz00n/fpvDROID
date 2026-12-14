#include "blocks.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstring>
#include <functional>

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

// Eight cells, loaded as one word -> their 16 sign bits (per cell I then Q, the first cell at the top) and, 16 bits
// higher, their 16 inner/outer bits the same way: each byte's two bits moved together in three halvings.
inline uint64_t gather8(uint64_t w) {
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
// before. `of`: what of each eight cells (as loaded) is gathered: the cells themselves, for their stream bits, or their
// doubts (doubts8).
template <int N, class Of = std::identity>
inline Bits block_bits(const uint8_t *cells, Of of = {}) {
  static_assert(N >= 8 && N <= 32, "a block's sign bits fit one word, its bits the 128");
  const auto gather = [&](int c) {  // the eight cells from cell c
    uint64_t w;
    __builtin_memcpy(&w, cells + c, 8);
    return gather8(of(w));
  };
  uint64_t s = 0, m = 0;
  for (int c = 0; c + 8 <= N; c += 8) {
    const uint64_t g = gather(c);
    s = s << 16 | (g & 0xffff), m = m << 16 | g >> 16;
  }
  if constexpr (N % 8 != 0) {
    constexpr int r = 2 * (N % 8);  // the bits of the cells left
    constexpr uint64_t mask = (uint64_t(1) << r) - 1;
    const uint64_t g = gather(N - 8);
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
// arm64, four of a block's fields at once (NEON), from the word g they are cut out of: sizes4's lane k the w[k] bits
// from bit l[k] (l[k] + w[k] <= 64), signs4's all ones where bit sb + k is set (the first at the top; sb + 3 < 32).
// Each size is cut by shifting its lane of g left by l, keeping the top 32 bits and shifting them right by 32 - w (by
// 32, a width of 0, NEON's shift gives 0).
inline int32x4_t sizes4(uint64_t g, i4 l, i4 w) {
  const uint64x2_t gg = vdupq_n_u64(g);
  const int32x4_t ls = (int32x4_t)l;
  const uint64x2_t lo = vshlq_u64(gg, vmovl_s32(vget_low_s32(ls))), hi = vshlq_u64(gg, vmovl_high_s32(ls));
  const uint32x4_t top = vshrn_high_n_u64(vshrn_n_u64(lo, 32), hi, 32);
  return vreinterpretq_s32_u32(vshlq_u32(top, vsubq_s32((int32x4_t)w, vdupq_n_s32(32))));
}
inline int32x4_t signs4(uint64_t g, int sb) {
  const uint32x4_t bit = {1u << 31, 1u << 30, 1u << 29, 1u << 28};
  return vreinterpretq_s32_u32(vtstq_u32(vdupq_n_u32(uint32_t(g >> 32) << sb), bit));
}

// Four values of a block, into out[0..3], each as value() has it: value k's sign is bit sb + k of g, its size the
// w[k] bits from bit l[k] of g (sizes4, signs4), its step step[k], and a size of 0 stands for zp[k] or, with the sign
// set, zm[k]. (Elsewhere head and group take the values one by one: four done lane by lane was slower, by a quarter
// with g++.)
inline void four(uint64_t g, i4 l, i4 w, int sb, i4 step, i4 zp, i4 zm, int32_t *out) {
  const int32x4_t mag = sizes4(g, l, w), neg = signs4(g, sb);
  const int32x4_t z = vbslq_s32(vreinterpretq_u32_s32(neg), (int32x4_t)zm, (int32x4_t)zp);
  const int32x4_t v = vbslq_s32(vceqzq_s32(mag), z, vmulq_s32(mag, (int32x4_t)step));
  vst1q_s32(out, vsubq_s32(veorq_s32(v, neg), neg));  // -v where the sign is set
}
#endif

// What the parse tells its values to (D below: Damage, which counts what a block's doubted bits would do, or
// NoDamage, which counts nothing and is no code): each value with where its sign bit and its size lie in the word
// head or group cuts from the block (D::word: its doubts cut from the same bit), and its step. On arm64 four at a
// time (D::four, as four() has them), elsewhere one by one (D::value: the sign's bit sb, the size's w bits from at).

// A block's mean and its three level-1 values, into out[0..3]: their four sign bits from bit s, then their sizes one
// after another, the mean's lw.L bits wide (step mean_step, a 0 is 0) and the others' lw.w (step, zero). Returns the
// bit after them.
template <class D>
inline int head(const Bits &x, int s, Lw lw, int32_t mean_step, int32_t step, Zero zero, int32_t *out, D &dmg) {
#if defined(__aarch64__)
  const i4 at = s + 4 + lw.L * i4{0, 1, 1, 1} + lw.w * i4{0, 0, 1, 2};
  const i4 w = lw.L * i4{1, 0, 0, 0} + lw.w * i4{0, 1, 1, 1};
  const i4 st = i4{mean_step, step, step, step};
  four(x.from(0), at, w, s, st, i4{0, zero.plus, zero.plus, zero.plus}, i4{0, zero.minus, zero.minus, zero.minus}, out);
  dmg.four(dmg.word(0), at, w, s, st, out);
#else
  const uint64_t d = dmg.word(0);
  out[0] = value(x.at(s), x.num(s + 4, lw.L), mean_step, ZERO_NONE);
  dmg.value(d, s, s + 4, lw.L, mean_step, out[0]);
  for (int k = 0; k < 3; k++) {
    const int at = s + 4 + lw.L + k * lw.w;
    out[1 + k] = value(x.at(s + 1 + k), x.num(at, lw.w), step, zero);
    dmg.value(d, s + 1 + k, at, lw.w, step, out[1 + k]);
  }
#endif
  return s + 4 + lw.L + 3 * lw.w;
}

// A group of one block's values, into out[0..cnt - 1] (cnt 4 or 8): cnt sign bits, then cnt sizes one after another,
// those of the first half a bits wide and of the second half b (the luma's 8 to 11 have two widths, every other group
// one: a = b). A group with no width is not sent: it has no bits and its values are 0 (and so what dmg counts of
// them). Returns the next p. A group is at most 64 bits (8 values of 7), cut out of the stream once (zeros past the
// block's end); no branches, because which groups a block has and how wide is as good as random (mispredicted
// branches were a quarter of the block decoder's time).
template <class D>
inline int group(const Bits &x, int p, int32_t *out, int cnt, int a, int b, int32_t step, Zero zero, D &dmg) {
  const bool sent = a + b != 0;
  const uint64_t g = x.from(p), d = dmg.word(p);
#if defined(__aarch64__)
  // (not sent: every size reads 0, and with no zero values comes out 0)
  const i4 st = i4{} + step, zp = i4{} + (sent ? zero.plus : 0), zm = i4{} + (sent ? zero.minus : 0);
  if (cnt == 4) {
    const i4 l = 4 + a * i4{0, 1, 2, 2} + b * i4{0, 0, 0, 1}, w = a * i4{1, 1, 0, 0} + b * i4{0, 0, 1, 1};
    four(g, l, w, 0, st, zp, zm, out);
    dmg.four(d, l, w, 0, st, out);
  } else {
    const i4 l0 = 8 + a * i4{0, 1, 2, 3}, l1 = 8 + 4 * a + b * i4{0, 1, 2, 3}, w0 = i4{} + a, w1 = i4{} + b;
    four(g, l0, w0, 0, st, zp, zm, out);
    four(g, l1, w1, 4, st, zp, zm, out + 4);
    dmg.four(d, l0, w0, 0, st, out);
    dmg.four(d, l1, w1, 4, st, out + 4);
  }
#else
  for (int k = 0, at = cnt; k < cnt; k++) {
    const int w = k < cnt / 2 ? a : b;
    out[k] = sent ? value(g >> (63 - k) & 1, int32_t((g << at) >> 1 >> (63 - w)), step, zero) : 0;
    dmg.value(d, k, at, w, step, out[k]);
    at += w;
  }
#endif
  return sent ? p + cnt + cnt / 2 * (a + b) : p;
}

// The parse of a block with nothing in doubt (or with no Hide): nothing is counted, and none of it is in the code.
struct NoDamage {
  template <int N>
  static NoDamage of(const uint8_t *) { return {}; }
  uint64_t word(int) const { return 0; }
  void value(uint64_t, int, int, int, int32_t, int32_t) {}
  void four(uint64_t, i4, i4, int, i4, const int32_t *) {}
  template <int H>
  float levels(float, const float (&)[H]) const { return 0; }
};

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

// One line of a picture row to pixels: w (a multiple of 8) values of brightness - 128 and of the two colour
// differences -> R, G, B, 255 bytes, each level the value clipped to 0..255 and truncated, as thumb has it
// (astype(uint8)). Written out several pixels a pass: the plain loop over pixels the compilers do vectorise, but
// clang for arm64 with the three levels narrowed to bytes and widened again. A function of its own, not inlined:
// inside rows_of clang found no registers free for the five constants and made them anew at every pass.
#if defined(__aarch64__)
// One colour of eight pixels as bytes: the conversion to unsigned whole numbers truncates and puts what is below 0 at
// 0, and each of the two narrowings holds what is above its range at the top of it, so that above 255 comes out 255.
inline uint8x8_t levels8(f4 a, f4 b) {
  return vqmovn_u16(vcombine_u16(vqmovn_u32(vcvtq_u32_f32((float32x4_t)a)), vqmovn_u32(vcvtq_u32_f32((float32x4_t)b))));
}

// Eight pixels a pass, with arm64's own instructions for what the vector type cannot say: the conversion that clips
// (levels8) and the store that puts each pixel's four bytes together. The pointers step, so that no address is worked
// out in the loop (with an index, seven instructions a pass go on the four of them): 35 instructions for 8 pixels. On
// an LG G7 the colour takes 0.45 of the plain loop's time (0.064 s for 1.5 s of 540p90).
[[gnu::noinline]] void colour_line(const float *y, const float *cb, const float *cr, uint8_t *out, int w) {
  uint8x8x4_t px;
  px.val[3] = vdup_n_u8(255);
  for (const float *const end = y + w; y != end; y += 8, cb += 8, cr += 8, out += 32) {
    const f4 L0 = load4(y) + 128.0f, b0 = load4(cb), r0 = load4(cr);
    const f4 L1 = load4(y + 4) + 128.0f, b1 = load4(cb + 4), r1 = load4(cr + 4);
    px.val[0] = levels8(L0 + 1.402f * r0, L1 + 1.402f * r1);
    px.val[1] = levels8(L0 - 0.344f * b0 - 0.714f * r0, L1 - 0.344f * b1 - 0.714f * r1);
    px.val[2] = levels8(L0 + 1.772f * b0, L1 + 1.772f * b1);
    vst4_u8(out, px);  // R, G, B, 255, pixel by pixel
  }
}
#else
// Four values as levels: clipped, then truncated.
inline i4 level(f4 v) {
  v = v < 0.0f ? f4{} : v;
  v = v > 255.0f ? f4{255.0f, 255.0f, 255.0f, 255.0f} : v;
  return __builtin_convertvector(v, i4);
}

// Four pixels a pass (x86-64, WebAssembly). On a PC the colour takes 0.6 (g++) and 0.85 (clang) of the plain loop's
// time.
[[gnu::noinline]] void colour_line(const float *y, const float *cb, const float *cr, uint8_t *out, int w) {
  for (int x = 0; x < w; x += 4) {
    const f4 L = load4(y + x) + 128.0f, b = load4(cb + x), r = load4(cr + x);
    const i4 px = level(L + 1.402f * r) | level(L - 0.344f * b - 0.714f * r) << 8 | level(L + 1.772f * b) << 16 |
                  i4{-0x1000000, -0x1000000, -0x1000000, -0x1000000};
    // (the builtin, not std::memcpy: Android builds define _FORTIFY_SOURCE, whose checked memcpy is a call)
    __builtin_memcpy(out + 4 * x, &px, sizeof px);  // R, G, B, 255 in memory order (little-endian)
  }
}
#endif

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
// dmg: each value is told to it (D above).
template <class D>
void luma(const Bits &x, int32_t out[32], D &dmg) {
  const int w4 = x.num(6, 3), w12 = x.num(13, 3), w16 = x.num(16, 3), w24 = x.num(19, 2);
  const Ab w8 = CFIELD[x.num(9, 4)];
  int p = head(x, 21, LUMA_TAB[x.num(0, 6)], DC_STEP * 8, LOW_1 << 2, ZERO_1, out, dmg);
  p = group(x, p, out + 4, 4, w4, w4, LOW << 2, ZERO, dmg);
  p = group(x, p, out + 8, 4, w8.a, w8.b, step_8(p), ZERO, dmg);
  p = group(x, p, out + 12, 4, w12, w12, step_8(p), ZERO, dmg);
  p = group(x, p, out + 16, 8, w16, w16, step_16(p), ZERO_NONE, dmg);
  group(x, p, out + 24, 8, w24, w24, LOW_HIGH, ZERO_NONE, dmg);
}

// A colour block's 16: its mean, the three level-1 values, 4 to 7 and 8 to 15, coded as the luma's with low bits of
// 40 throughout and 2, 1 and 0 of them dropped (steps 160, 80 and 40; the stream's sizes of 0 have the sign bit set
// 0.40, 0.32 and 0.01 of the time). The DVR bears out 1 to 7, with the zeros at the middle of what they cover (+1.5
// and -2 low bits at 2 dropped, +0.5 and -1 at 1). 8 to 15 it cannot show (its colour is at half the lines): their
// step is the format's own logic, borne out by how often they are not 0 (half the time in calm blocks, as the luma's
// 24 to 31 on their low bits).
constexpr int32_t CLOW = 40;
constexpr Zero CZERO_1{CLOW * 3 / 2, CLOW * 2}, CZERO_4{CLOW / 2, CLOW};
template <class D>
void chroma(const Bits &x, int32_t out[16], D &dmg) {
  const int code = x.num(0, 5), w4 = x.num(5, 3), w8 = x.num(8, 2);
  const bool colour = code != 0;  // code 0: no mean or level-1 values (all 0), nor sign bits for them
  int p = head(x, 10, colour ? LUMA_TAB[code] : Lw{0, 0}, CDC_STEP * 8, CLOW << 2, colour ? CZERO_1 : ZERO_NONE, out,
               dmg);
  p = group(x, colour ? p : 10, out + 4, 4, w4, w4, CLOW << 1, CZERO_4, dmg);
  group(x, p, out + 8, 8, w8, w8, CLOW, ZERO_NONE, dmg);
}

}  // namespace

void luma_coefficients(const uint8_t bits[88], int32_t out[64]) {
  std::memset(out, 0, 64 * sizeof(int32_t));
  NoDamage none;
  luma(pack(bits, 88), out, none);
}

void chroma_coefficients(const uint8_t bits[36], int32_t out[64]) {
  std::memset(out, 0, 64 * sizeof(int32_t));
  NoDamage none;
  chroma(pack(bits, 36), out, none);
}

void decode_frame(const Mode &mode, const uint8_t *cells, size_t n_cells, uint8_t *rgbx, Profile *prof,
                  const Hide *hide) {
  decode_rows(mode, cells, n_cells, rgbx, 0, mode.rows, prof, hide);
}

namespace {

// Eight cells' doubts (doubt.h kSignDoubt, kLevelDoubt) as cells whose four stream bits are doubted or not: both
// bits of a pair, a cell's two sign bits or its two level bits, where the less sure of them is in doubt. block_bits of
// these is a block's doubted bits, laid out as its stream bits. doubts8c: the same with the carrier's doubts
// (kSignDoubtCarrier, kLevelDoubtCarrier), which are where the symbol's are, and more.
constexpr auto doubts8 = [](uint64_t w) {
  constexpr uint64_t ONE = 0x0101010101010101u;
  static_assert(kSignDoubt == 0x10 && kLevelDoubt == 0x20 && kSignDoubtCarrier == 0x40 && kLevelDoubtCarrier == 0x80,
                "a cell's doubts are bits 4 and 5, its carrier's 6 and 7");
  return (w >> 4 & ONE) * 3 | (w >> 5 & ONE) * 12;
};
constexpr auto doubts8c = [](uint64_t w) { return doubts8(w | w >> 2); };

// n cells' doubts (n >= 8): of any kind, and the carrier's where the symbol's are not (as kSignDoubt, kLevelDoubt).
// Eight cells a word, the last eight overlapping, then the word's bytes together (a cell's bits 6 and 7 shifted to 4
// and 5 stay in its own byte).
struct Doubts {
  uint8_t any, carrier;
};
template <int N>
inline Doubts doubts_of(const uint8_t *cells) {
  uint64_t all = 0, car = 0;
  const auto take = [&](int c) {
    uint64_t w;
    __builtin_memcpy(&w, cells + c, 8);
    all |= w, car |= w >> 2 & ~w;
  };
  for (int c = 0; c + 8 <= N; c += 8) take(c);
  if constexpr (N % 8 != 0) take(N - 8);
  const auto bytes = [](uint64_t w) {
    w |= w >> 32, w |= w >> 16;
    return uint8_t(w | w >> 8);
  };
  return {uint8_t(bytes(all) & ~kCellBits), uint8_t(bytes(car) & (kSignDoubt | kLevelDoubt))};
}

// The chance a doubted bit is wrong, as the damage counts it (the best fit to the recordings' flashes: the less sure
// bit of the pair has a chance of 1 in 21 or more, the other one less).
constexpr float P_DOUBTED = 0.2f;

// What a block's doubted bits would do to it if wrong (blocks.h Hide), added up as the parse tells it the block's
// values (D above), in the coefficients' units: a value's sign bit moves it by twice the value (a size of 0 standing
// for something from one side to the other), a bit of its size by its place's worth of steps, a bit the block does
// not read by nothing. CARRIER: of its cells' doubts with their carriers' (doubts8c).
struct Damage {
  Bits doubt;       // the block's doubted bits, laid out as its stream bits
  int32_t sum = 0;  // of its values' doubted bits
  template <int N, bool CARRIER = false>
  static Damage of(const uint8_t *cells) {
    if constexpr (CARRIER) return {block_bits<N>(cells, doubts8c)};
    else return {block_bits<N>(cells, doubts8)};
  }
  uint64_t word(int p) const { return doubt.from(p); }
  void value(uint64_t d, int sb, int at, int w, int32_t step, int32_t v) {
    sum += int32_t(d >> (63 - sb) & 1) * 2 * std::abs(v) + int32_t((d << at) >> 1 >> (63 - w)) * step;
  }
#if defined(__aarch64__)
  void four(uint64_t d, i4 l, i4 w, int sb, i4 step, const int32_t *v) {
    const int32x4_t sign = vandq_s32(signs4(d, sb), vshlq_n_s32(vabsq_s32(vld1q_s32(v)), 1));
    sum += vaddvq_s32(vmlaq_s32(sign, sizes4(d, l, w), (int32x4_t)step));
  }
#endif
  // The damage expected, as the RMS change of the block's pixels in levels. rms: that of one unit of a coefficient.
  // header: what a wrong bit of the block's header does on average, bit by bit (the block's first H bits: the code and
  // the groups' widths, which move every field after them). Each doubted bit at the chance P_DOUBTED.
  template <int H>
  float levels(float rms, const float (&header)[H]) const {
    float h = 0;
    for (uint32_t b = uint32_t(doubt.x >> (128 - H)); b;) {
      const int t = 31 - __builtin_clz(b);  // the header's bit H - 1 - t
      h += header[H - 1 - t];
      b ^= 1u << t;
    }
    return P_DOUBTED * (float(sum) * rms + h);
  }
};

// Damage::levels' header: RMS levels, measured on rec-134602 (its first 20 frames, every third unit), each bit flipped
// in its blocks in turn.
constexpr float LUMA_HEADER[21] = {70.5f, 61.9f, 53.5f, 42.3f, 43.9f, 34.7f, 94.9f, 41.1f, 25.9f, 20.9f, 14.2f,
                                   16.7f, 15.0f, 67.2f, 13.6f, 9.3f,  15.4f, 3.6f,  2.4f,  0.2f,  0.2f};
constexpr float CHROMA_HEADER[10] = {51.7f, 41.6f, 22.9f, 13.7f, 11.2f, 26.1f, 4.5f, 3.1f, 0.1f, 0.1f};
// A coefficient -> levels, as the inverse DCT scales it (thumb's). The RMS change of a block's pixels for one unit of
// a coefficient is an eighth of it (the inverse DCT is orthonormal).
constexpr float LUMA_SCALE = 128.0f / 24576, CHROMA_SCALE = 127.0f / 1920;

// How far apart two colour blocks are: the RMS difference of their pixels, in levels.
inline float apart(const int32_t a[16], const int32_t b[16]) {
  float s = 0;
  for (int k = 0; k < 16; k++) s += float(a[k] - b[k]) * float(a[k] - b[k]);
  return std::sqrt(s) * (CHROMA_SCALE / 8);
}
// Whether n cells carry the same stream bits (their doubts aside): then they are the same block.
inline bool same_bits(const uint8_t *a, const uint8_t *b, int n) {
  uint8_t d = 0;
  for (int c = 0; c < n; c++) d |= uint8_t(a[c] ^ b[c]);
  return !(d & kCellBits);
}

// The widest picture of the modes with units of kind K.
template <Unit K>
constexpr int widest() {
  int w = 0;
  for (const Mode *m : kModes)
    if (m->unit == K) w = std::max(w, m->w);
  return w;
}

// A unit's blocks as they came, to its picture row's lines (y, cb, cr: the unit's first column of the row's first
// line; the lines are W apart): two luma blocks, then its chroma halves (720p60: cells 0-21 and 22-43, Cb 44-52, Cr
// 53-61). With D (Damage), what each block's doubted bits are expected to do (UnitParse).
struct UnitParse {
  float luma[2], colour[2];  // each block's damage: luma block j's, Cb's and Cr's
  int32_t cv[2][16];         // Cb's and Cr's values
};
template <Unit K, class D>
[[gnu::always_inline]] inline void unit_of(const uint8_t *unit, float *y, float *cb, float *cr, UnitParse &p) {
  constexpr int LC = K.luma, CC = K.chroma, W = widest<K>();
  int32_t coef[32];
  for (int j = 0; j < 2; j++) {
    const uint8_t *lu = unit + LC * j, *ch = unit + 2 * LC + CC * j;
    D dl = D::template of<LC>(lu), dc = D::template of<CC>(ch);
    luma(block_bits<LC>(lu), coef, dl);
    idct<8, 32, 7, 6>(coef, LUMA_SCALE, y + 8 * j, W);
    chroma(block_bits<CC>(ch), p.cv[j], dc);
    idct<16, 16, 5, 4>(p.cv[j], CHROMA_SCALE, j ? cr : cb, W);
    p.luma[j] = dl.levels(LUMA_SCALE / 8, LUMA_HEADER), p.colour[j] = dc.levels(CHROMA_SCALE / 8, CHROMA_HEADER);
  }
}

// What is kept of a unit (blocks.h Hide), its blocks as they came already in y, cb, cr (p: as unit_of parsed them,
// with their doubts' damage; d: its cells' doubts). Hide's memory is unit n's: each of its four blocks is shown as it
// came and remembered (Hide::shown), or kept: shown again as it was last shown, from the cells it was shown from.
template <Unit K>
void keep(const uint8_t *unit, const Hide &hide, size_t n, const UnitParse &p, Doubts d, float *y, float *cb,
          float *cr) {
  constexpr int LC = K.luma, CC = K.chroma, U = K.cells(), W = widest<K>();
  uint8_t *const age = hide.age + 4 * n, *const was = hide.shown + size_t(U) * n;
  // a colour block's own damage, with its carriers' doubts where they give it more (parsed once more where they do)
  float own[2] = {p.colour[0], p.colour[1]};
  for (int j = 0; d.carrier && j < 2; j++) {  // (somewhere in the unit: mostly in its luma)
    const uint8_t *ch = unit + 2 * LC + CC * j;
    if (!doubts_of<CC>(ch).carrier) continue;
    int32_t cv[16];
    Damage dw = Damage::of<CC, true>(ch);
    chroma(block_bits<CC>(ch), cv, dw);
    own[j] = dw.levels(CHROMA_SCALE / 8, CHROMA_HEADER);
  }
  const float colour = p.colour[0] + p.colour[1];
  const bool whole[2] = {p.luma[0] + colour > hide.limit, p.luma[1] + colour > hide.limit}, any = whole[0] || whole[1];
  if (!(any || own[0] > hide.colour || own[1] > hide.colour)) {  // nothing: shown as it came, and remembered
    std::memcpy(was, unit, U);
    std::memset(age, 0, 4);
    return;
  }
  for (int j = 0; j < 2; j++) {
    const int lo = LC * j, co = 2 * LC + CC * j;  // luma block j, and Cb (j = 0) or Cr
    const bool keep_l = whole[j] && age[j] < kHideFrames;
    bool keep_c = (any || own[j] > hide.colour) && age[2 + j] < kHideColourFrames;
    int32_t shown_c[16];  // keep_c: the colour block shown, as was's cells give it
    if (keep_c) {
      // ... unless it is as the one shown, or as the one that came before it (kept then: Hide::came): then it is
      // right, and shown (cells with the same stream bits are the same block: no parse needed to tell)
      uint8_t *const came = hide.came + size_t(U) * n + co;
      NoDamage none;
      keep_c = !same_bits(unit + co, was + co, CC);
      if (keep_c) {
        chroma(block_bits<CC>(was + co), shown_c, none);
        keep_c = apart(p.cv[j], shown_c) > kHideAgree;
      }
      if (keep_c && age[2 + j] > 0) {
        keep_c = !same_bits(unit + co, came, CC);
        if (keep_c) {
          int32_t other[16];
          chroma(block_bits<CC>(came), other, none);
          keep_c = apart(p.cv[j], other) > kHideAgree;
        }
      }
      if (keep_c) std::memcpy(came, unit + co, CC);
    }
    age[j] = uint8_t(keep_l ? age[j] + 1 : 0), age[2 + j] = uint8_t(keep_c ? age[2 + j] + 1 : 0);
    if (!keep_l) {
      std::memcpy(was + lo, unit + lo, LC);
    } else if (!same_bits(unit + lo, was + lo, LC)) {  // (the same stream bits: the block as decoded already)
      int32_t coef[32];
      NoDamage none;
      luma(block_bits<LC>(was + lo), coef, none);
      idct<8, 32, 7, 6>(coef, LUMA_SCALE, y + 8 * j, W);
    }
    if (keep_c) idct<16, 16, 5, 4>(shown_c, CHROMA_SCALE, j ? cr : cb, W);
    else std::memcpy(was + co, unit + co, CC);
  }
}

// decode_rows for one kind of unit (mode.h Unit), with a Hide (HIDE) or without. The blocks' lengths are constants,
// and so is how far apart a row's lines are kept (W): with the lines a mode's width apart, a variable, 720p60 took a
// tenth longer. So is HIDE, so that without a Hide the code is what it was before there was one: as one function for
// both, clang's fast-math gave 1080p30's pictures a level's difference here and there.
template <Unit K, bool HIDE>
void rows(const Mode &mode, const uint8_t *cells, size_t n_cells, uint8_t *rgbx, int row0, int row1, Profile *prof,
          const Hide *hide) {
  constexpr int U = K.cells(), W = widest<K>();
  n_cells = std::min(n_cells, mode.stream());
  const int units = mode.units, w = mode.w;
  uint8_t pad[U];
  // one picture row of 8 lines (the first w columns of each); the colour at the luma's width (Dct d2)
  float Y[8][W], Cb[8][W], Cr[8][W];
  const auto now = [] { return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count(); };
  for (int r = row0; r < row1; r++) {
    const double t0 = prof ? now() : 0;
    for (int u = 0; u < units; u++) {
      const size_t at = (size_t(r) * units + u) * U;
      const uint8_t *unit = cells + at;
      if (at + U > n_cells) {  // the stream ends inside or before this unit (HIDE: cells that never came, doubted most)
        std::memset(pad, HIDE ? kSignDoubt | kLevelDoubt | kSignDoubtCarrier | kLevelDoubtCarrier : 0, U);
        if (at < n_cells) std::memcpy(pad, cells + at, n_cells - at);
        unit = pad;
      }
      float *const y = &Y[0][u * 16], *const cb = &Cb[0][u * 16], *const cr = &Cr[0][u * 16];
      UnitParse p;
      if constexpr (!HIDE) {
        unit_of<K, NoDamage>(unit, y, cb, cr, p);
      } else {  // (the damage is counted where a cell of the unit is doubted: on a clean signal, nowhere)
        const Doubts d = doubts_of<U>(unit);
        if (d.any) unit_of<K, Damage>(unit, y, cb, cr, p);
        else unit_of<K, NoDamage>(unit, y, cb, cr, p);
        keep<K>(unit, *hide, size_t(r) * units + u, p, d, y, cb, cr);
      }
    }
    const double t1 = prof ? now() : 0;
    for (int i = 0; i < 8; i++) colour_line(Y[i], Cb[i], Cr[i], rgbx + (size_t(r) * 8 + i) * w * 4, w);
    if (prof) prof->blocks += t1 - t0, prof->colour += now() - t1;
  }
}

// A function of its own, as without a Hide it came out of PR 71's build: with the hiding's rows a call of their own
// (keep), decode_rows took rows_of in and its rows<K, false> came out otherwise, a level here and there in clang's
// x86 and the NDK's arm64 pictures (fast-math; 1 byte of 322 million, 13 of the 47 arm64 cases).
template <Unit K>
[[gnu::noinline]] void rows_of(const Mode &mode, const uint8_t *cells, size_t n_cells, uint8_t *rgbx, int row0,
                               int row1, Profile *prof, const Hide *hide) {
  if (hide) rows<K, true>(mode, cells, n_cells, rgbx, row0, row1, prof, hide);
  else rows<K, false>(mode, cells, n_cells, rgbx, row0, row1, prof, nullptr);
}

static_assert(std::all_of(std::begin(kModes), std::end(kModes),
                          [](const Mode *m) {
                            return m->unit == kUnit62 || m->unit == kUnit54 || m->unit == kUnit56 || m->unit == kUnit66;
                          }),
              "decode_rows has every mode's kind of unit");
static_assert(std::all_of(std::begin(kModes), std::end(kModes), [](const Mode *m) { return m->w % 8 == 0; }),
              "colour_line takes eight pixels a pass");

}  // namespace

void decode_rows(const Mode &mode, const uint8_t *cells, size_t n_cells, uint8_t *rgbx, int row0, int row1,
                 Profile *prof, const Hide *hide) {
  if (mode.unit == kUnit62) rows_of<kUnit62>(mode, cells, n_cells, rgbx, row0, row1, prof, hide);
  else if (mode.unit == kUnit54) rows_of<kUnit54>(mode, cells, n_cells, rgbx, row0, row1, prof, hide);
  else if (mode.unit == kUnit56) rows_of<kUnit56>(mode, cells, n_cells, rgbx, row0, row1, prof, hide);
  else rows_of<kUnit66>(mode, cells, n_cells, rgbx, row0, row1, prof, hide);
}

}  // namespace hdz
