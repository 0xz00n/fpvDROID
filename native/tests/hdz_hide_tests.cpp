// kp_hdz_hide_tests: HDZero's blocks received badly, hidden (dsp/hdz/blocks.h Hide), on the synthetic transmitter
// (tools/hdz_tx.h) (ctest: "hdz_hide"): which blocks the block decoder keeps and for how long, what a doubted bit
// counts, the cells' doubts as the front end gives them, and a clean signal's pictures left as they are.
//
//   kp_hdz_hide_tests          every case; exits 1 if any fails
//   kp_hdz_hide_tests -v       ... with each run's numbers
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <utility>
#include <vector>

#include "blocks.h"
#include "doubt.h"
#include "frontend.h"
#include "hdz.h"
#include "hdz_tests.h"
#include "hdz_tx.h"

// Whether 8 x 8 block b of picture row r is the same in two frames of mode m.
static bool same_block(const std::vector<uint8_t> &x, const std::vector<uint8_t> &y, const hdz::Mode &m, int r, int b) {
  for (int i = 0; i < 8; i++)
    if (std::memcmp(&x[(size_t(8 * r + i) * m.w + 8 * b) * 4], &y[(size_t(8 * r + i) * m.w + 8 * b) * 4], 32)) return false;
  return true;
}

// Hiding (blocks.h Hide), in every mode. A block whose wrong bits would do it damage is shown as it was last shown: a
// half's luma for kHideFrames frames in a row and then as it comes, and with it the unit's colour, which is kept
// kHideColourFrames; doubt in a unit's colour keeps both its halves; a colour block in less doubt than that is kept by
// itself, the luma under it shown, and on its carriers' doubts too, which keep no half; a colour block that would be
// kept is shown when it is as the one shown or as the one that came before it; doubts on bits a block does not read,
// or too few to come to its limit, change nothing, nor does a picture with nothing before it; without a Hide the
// doubts change nothing at all (the parse reads the stream bits alone); and cells past the end of the stream count as
// doubted. The test card's luma blocks read their bits 0 to 33 alone (the header, the signs, an 8-bit mean; hdz_tx.h
// luma_bits): neither their level bits nor their last cells' sign bits.
static void hiding_badly_received_blocks() {
  for (const hdz::Mode *mp : hdz::kModes) {
    const hdz::Mode &m = *mp;
    const int nb = m.w / 8, U = m.unit.cells(), LC = m.unit.luma, CC = m.unit.chroma;
    // Pictures that differ in every block's brightness and in every unit's Cb and Cr: a, and b as it is in the frames
    // after it, its colour 30 levels further from a's in every other one (`step`: further apart than kHideAgree)
    static hdztx::Picture pa, pb, pm;
    pa = hdztx::test_card(0, m);
    const auto later = [&](int step) {
      pb = pa;
      for (int r = 0; r < m.rows; r++) {
        for (int x = 0; x < nb; x++) pb.y[r][x] = pa.y[r][x] < 128 ? pa.y[r][x] + 60 : pa.y[r][x] - 60;
        for (int u = 0; u < m.units; u++)
          pb.cb[r][u] = pa.cb[r][u] < 0 ? pa.cb[r][u] + 40 + 30 * (step & 1) : pa.cb[r][u] - 40 - 30 * (step & 1),
          pb.cr[r][u] = pa.cr[r][u] < 0 ? pa.cr[r][u] + 30 + 30 * (step & 1) : pa.cr[r][u] - 30 - 30 * (step & 1);
      }
    };
    const size_t px = size_t(m.w) * m.h * 4;
    std::vector<uint8_t> a, b, c, out(px);
    const auto picture = [&](const hdztx::Picture &p) {  // as its cells decode
      std::vector<uint8_t> rgbx(px);
      hdztx::encode(p, m, c);
      hdz::decode_frame(m, c.data(), c.size(), rgbx.data());
      return rgbx;
    };
    // The doubts put on b's cells: unit u1's first luma block all doubted (its header and mean: that half kept, and the
    // unit's colour), unit u2's colour (both the unit's halves kept), unit u3's second luma block's level bits (unread:
    // shown), unit u4's first luma block's sign bits from cell 17 on (bits 34 on: unread), unit u5's first cell's (two
    // header bits: 0.2 x 132 levels, under the limit), unit u6's second luma block's first eight cells' (16 header bits:
    // 0.2 x 626, over it), unit u7's Cr's first two cells' (four header bits: 0.2 x 142, over the colour's limit and
    // under the half's: its Cr kept alone), unit u8's Cb's first cell's (two: 0.2 x 95, under the colour's); and by
    // their carriers alone (kSignDoubtCarrier, kLevelDoubtCarrier) unit u9's Cb's first two cells (kept alone, as u7's
    // Cr), all of unit u10's first luma block (shown: a carrier's doubts keep no half) and all of unit u11's colour
    // (each block of it kept by itself, its luma shown)
    const uint8_t both = hdz::kSignDoubt | hdz::kLevelDoubt, carrier = hdz::kSignDoubtCarrier | hdz::kLevelDoubtCarrier;
    const int r = m.rows / 2, u1 = 3, u2 = 7, u3 = 11, u4 = 15, u5 = 19, u6 = 23, u7 = 27, u8 = 31, u9 = 35, u10 = 39, u11 = 43;
    const auto doubt = [&](std::vector<uint8_t> &cells) {
      const auto cell = [&](int u, int k) -> uint8_t & { return cells[(size_t(r) * m.units + u) * U + k]; };
      for (int k = 0; k < LC; k++) cell(u1, k) |= both, cell(u3, LC + k) |= hdz::kLevelDoubt;
      for (int k = 0; k < 2 * CC; k++) cell(u2, 2 * LC + k) |= both;
      for (int k = 17; k < LC; k++) cell(u4, k) |= hdz::kSignDoubt;
      cell(u5, 0) |= hdz::kSignDoubt;
      for (int k = 0; k < 8; k++) cell(u6, LC + k) |= hdz::kSignDoubt;
      for (int k = 0; k < 2; k++) cell(u7, 2 * LC + CC + k) |= hdz::kSignDoubt;
      cell(u8, 2 * LC) |= hdz::kSignDoubt;
      for (int k = 0; k < 2; k++) cell(u9, 2 * LC + k) |= hdz::kSignDoubtCarrier;
      for (int k = 0; k < LC; k++) cell(u10, k) |= carrier;
      for (int k = 0; k < 2 * CC; k++) cell(u11, 2 * LC + k) |= carrier;
    };
    // what b shows after a: a's in what is kept (the luma, the colour)
    const auto expected = [&](bool luma, bool colour) {
      pm = pb;
      if (luma) pm.y[r][2 * u1] = pa.y[r][2 * u1], pm.y[r][2 * u2] = pa.y[r][2 * u2], pm.y[r][2 * u2 + 1] = pa.y[r][2 * u2 + 1], pm.y[r][2 * u6 + 1] = pa.y[r][2 * u6 + 1];
      if (colour) {
        for (int u : {u1, u2, u6, u11}) pm.cb[r][u] = pa.cb[r][u], pm.cr[r][u] = pa.cr[r][u];
        pm.cr[r][u7] = pa.cr[r][u7], pm.cb[r][u9] = pa.cb[r][u9];
      }
    };
    const std::vector<uint8_t> A = picture(pa);
    hdztx::encode(pa, m, a);
    later(0);
    const std::vector<uint8_t> B = picture(pb);
    hdztx::encode(pb, m, b);
    doubt(b);
    hdz::decode_frame(m, b.data(), b.size(), out.data());
    CHECK(out == B);  // no Hide: the doubts change nothing
    hdz::HideState state;
    const hdz::Hide hide = state.from(m, 0);
    hdz::decode_frame(m, b.data(), b.size(), out.data(), nullptr, &hide);
    CHECK(out == B);  // nothing before it: none kept ...
    CHECK(std::all_of(hide.age, hide.age + m.rows * m.units * 4, [](uint8_t h) { return h == 0; }));  // ... and every block shown since
    // b after a, its colour another every frame: what is kept is a's, the luma for 2 frames in a row, the colour for 4
    state.clear();
    hdz::decode_frame(m, a.data(), a.size(), out.data(), nullptr, &hide);
    CHECK(out == A);
    const uint8_t *age = hide.age + (size_t(r) * m.units + u1) * 4, *age7 = hide.age + (size_t(r) * m.units + u7) * 4;
    for (int round = 1; round <= hdz::kHideColourFrames + 1; round++) {
      later(round);
      hdztx::encode(pb, m, b);
      doubt(b);
      hdz::decode_frame(m, b.data(), b.size(), out.data(), nullptr, &hide);
      expected(round <= hdz::kHideFrames, round <= hdz::kHideColourFrames);
      CHECK(out == picture(pm));
      // (a luma block shown after kHideFrames is kept again from there, as it was shown then: b's)
      CHECK(age[0] == (round <= hdz::kHideFrames ? round : round - hdz::kHideFrames - 1) && age[1] == 0);
      CHECK(age[2] == round % (hdz::kHideColourFrames + 1) && age[3] == age[2]);
      CHECK(age7[0] == 0 && age7[1] == 0 && age7[2] == 0 && age7[3] == round % (hdz::kHideColourFrames + 1));
    }
    // b twice after a, its colour 6 levels on the second time (other cells, within kHideAgree of the colour that came
    // the first time): then it is as the one that came before, and shown (the luma is kept on); and a's own cells with
    // the doubts after a: their colour is as the one shown
    state.clear();
    hdz::decode_frame(m, a.data(), a.size(), out.data(), nullptr, &hide);
    later(0);
    hdztx::encode(pb, m, b);
    doubt(b);
    hdz::decode_frame(m, b.data(), b.size(), out.data(), nullptr, &hide);
    expected(true, true);
    CHECK(out == picture(pm));
    for (int rr = 0; rr < m.rows; rr++)
      for (int u = 0; u < m.units; u++) pb.cb[rr][u] += 6, pb.cr[rr][u] += 6;
    hdztx::encode(pb, m, b);
    doubt(b);
    hdz::decode_frame(m, b.data(), b.size(), out.data(), nullptr, &hide);
    expected(true, false);
    CHECK(out == picture(pm));
    CHECK(age[0] == 2 && age[2] == 0 && age[3] == 0 && age7[3] == 0);
    state.clear();
    hdz::decode_frame(m, a.data(), a.size(), out.data(), nullptr, &hide);
    c = a;
    doubt(c);
    hdz::decode_frame(m, c.data(), c.size(), out.data(), nullptr, &hide);
    CHECK(out == A);
    CHECK(age[0] == 1 && age[2] == 0 && age[3] == 0 && age7[3] == 0);
    // the stream cut short by 10 units: those are kept (they are b's last units, row m.rows - 1): their luma, and
    // their colour where it is not as cells that never came decode (no colour at all: a's, within kHideAgree of
    // that, gives way to it)
    state.clear();
    hdz::decode_frame(m, a.data(), a.size(), out.data(), nullptr, &hide);
    hdz::decode_frame(m, b.data(), b.size() - 10 * size_t(U), out.data(), nullptr, &hide);
    expected(true, true);
    for (int u = m.units - 10; u < m.units; u++)
      pm.y[m.rows - 1][2 * u] = pa.y[m.rows - 1][2 * u], pm.y[m.rows - 1][2 * u + 1] = pa.y[m.rows - 1][2 * u + 1], pm.cb[m.rows - 1][u] = pa.cb[m.rows - 1][u],
      pm.cr[m.rows - 1][u] = pa.cr[m.rows - 1][u];
    hdztx::encode(pm, m, c);
    for (int u = m.units - 10; u < m.units; u++)
      for (int k = 0; k < 2; k++)
        if (std::fabs(k ? pa.cr[m.rows - 1][u] : pa.cb[m.rows - 1][u]) < hdz::kHideAgree - 3)  // (the test card's ripple and step: under 3)
          std::fill_n(&c[(size_t(m.rows - 1) * m.units + u) * U + 2 * LC + CC * k], CC, uint8_t(0));
    std::vector<uint8_t> cut(px);
    hdz::decode_frame(m, c.data(), c.size(), cut.data());
    CHECK(out == cut);
    if (g_verbose) std::printf("hiding %s: kept as they should be\n", m.name);
  }
}

// What a doubted bit counts, by what it would do to its block (blocks.cpp Damage), in every mode: each block against a
// limit between the right count and a wrong one. A value's sign bit counts twice the value: a bright block's mean (size
// 180 of 1024 a unit: 48 levels) is kept at 30, as it would not be at once the value (24), and a dim one's (size 30:
// 8) is not. A bit of a size counts its place: the mean's top bit (17 levels) is kept at 10, its bottom bit (0.13) not.
// A colour block's counts for both of its unit's halves: its mean's sign bit (Cb or Cr 100: 40 levels) keeps both at
// 30 (the luma, and the colour that differs; the rest of the colour is as before). A level bit counts where it is read, as a sign bit does: a block whose 4 to 7 are 7 bits wide has their sizes in
// its level bits from bit 2 N on, and the two of them at bits 52 and 53 (the third value's places 32 and 16, of a step
// of 2048: 12.8 levels) keep it at 10, not at 30. (Its cell is 26 - N, whose sign bits come to less than 10 where they
// are the header's: without the level bits laid out as they are, 720p60's and 1080p30's would not be kept.) The doubts
// are on a cell's two sign bits but there: with the mean's sign bit 21 comes a header bit, 0.04 levels, with its top
// size bit a level-1 value's sign, 0.1, and with Cb's or Cr's sign bit 10 a level-1 value's, 0.2.
static void the_damage_a_bit_does() {
  for (const hdz::Mode *mp : hdz::kModes) {
    const hdz::Mode &m = *mp;
    const int nb = m.w / 8, U = m.unit.cells(), LC = m.unit.luma, CC = m.unit.chroma, r = m.rows / 3;
    const int ux = 2, uy = 6, us = 10, ut = 14, uz = 18, uw = 22, uv = 26;
    hdztx::Picture pa = hdztx::test_card(0, m), pb = pa;
    for (const int u : {ux, uy, us, ut, uz, uw, uv}) {
      pa.y[r][2 * u] = pa.y[r][2 * u + 1] = 128, pa.cb[r][u] = pa.cr[r][u] = 0;  // (the picture before differs there)
      pb.y[r][2 * u] = 248, pb.y[r][2 * u + 1] = 200, pb.cb[r][u] = pb.cr[r][u] = 0;  // (the colour as it was ...
    }
    pb.y[r][2 * uy] = 148, pb.cb[r][uz] = 100, pb.cr[r][uw] = 100;  // ... but where its own damage is counted)
    std::vector<uint8_t> a, b;
    hdztx::encode(pa, m, a);
    hdztx::encode(pb, m, b);
    const size_t px = size_t(m.w) * m.h * 4;
    std::vector<uint8_t> A(px), B(px), out(px);
    const auto cell = [&](int u, int c) -> uint8_t & { return b[(size_t(r) * m.units + u) * U + c]; };
    {  // uv's first luma block: code 40 (an 8-bit mean), 4 to 7 seven bits wide, every size 100
      uint8_t lb[92] = {};
      hdztx::detail::put(lb, 0, 6, 40), hdztx::detail::put(lb, 6, 3, 7), hdztx::detail::put(lb, 25, 8, 100);
      for (int k = 0; k < 4; k++) hdztx::detail::put(lb, 37 + 7 * k, 7, 100);
      for (int c = 0; c < LC; c++)
        cell(uv, c) = uint8_t(lb[2 * c] | lb[2 * c + 1] << 1 | lb[2 * LC + 2 * c] << 2 | lb[2 * LC + 2 * c + 1] << 3);
    }
    hdz::decode_frame(m, a.data(), a.size(), A.data());
    hdz::decode_frame(m, b.data(), b.size(), B.data());
    cell(ux, 10) |= hdz::kSignDoubt, cell(uy, 10) |= hdz::kSignDoubt;  // the mean's sign, bit 21 (with header bit 20)
    cell(us, 12) |= hdz::kSignDoubt, cell(ut, 16) |= hdz::kSignDoubt;  // its size's top bit 25, its bottom bit 32
    cell(uz, 2 * LC + 5) |= hdz::kSignDoubt, cell(uw, 2 * LC + CC + 5) |= hdz::kSignDoubt;  // Cb's, Cr's sign, bit 10
    cell(uv, 26 - LC) |= hdz::kLevelDoubt;  // its level bits 52 and 53
    for (const auto &[limit, kept] : {std::pair<float, std::vector<int>>{30, {2 * ux, 2 * uz, 2 * uz + 1, 2 * uw, 2 * uw + 1}},
                                      {10, {2 * ux, 2 * us, 2 * uz, 2 * uz + 1, 2 * uw, 2 * uw + 1, 2 * uv}}}) {
      hdz::HideState state;
      const hdz::Hide hide = state.from(m, 0, limit);
      hdz::decode_frame(m, a.data(), a.size(), out.data(), nullptr, &hide);  // the picture before: a
      hdz::decode_frame(m, b.data(), b.size(), out.data(), nullptr, &hide);
      int wrong = 0;
      for (int rr = 0; rr < m.rows; rr++)
        for (int x = 0; x < nb; x++) {
          const bool keep = rr == r && std::find(kept.begin(), kept.end(), x) != kept.end();
          wrong += !same_block(out, keep ? A : B, m, rr, x) || (keep && same_block(A, B, m, rr, x));
        }
      CHECK(wrong == 0);
    }
    if (g_verbose) std::printf("damage %s: counted as it should be\n", m.name);
  }
}

// The Hide's memory (blocks.h HideState): kept from one picture to the next of the same mode, from the row a strip
// begins at; none for a first picture, one of another mode than the last (as again on going back to the first), or
// after clear().
static void the_hides_memory() {
  hdz::HideState s;
  const hdz::Mode &m = hdz::k720p60, &other = hdz::k540p90crop;
  const size_t row = size_t(m.units) * 4, cells = size_t(m.units) * m.unit.cells();  // ages and cells a row
  hdz::Hide h = s.from(m, 0, 30, 10);
  CHECK(h.limit == 30 && h.colour == 10 &&
        std::all_of(h.age, h.age + m.rows * row, [](uint8_t a) { return a == hdz::kHideNothing; }));
  h.age[5] = 1, h.age[3 * row + 2] = 2;
  const hdz::Hide h3 = s.from(m, 3);
  CHECK(h3.age[2] == 2 && h3.shown == h.shown + 3 * cells && h3.came == h.came + 3 * cells && s.from(m, 0).age[5] == 1);
  CHECK(h3.limit == hdz::kHideLimit && h3.colour == hdz::kHideColour);
  CHECK(s.from(other, 0).age[5] == hdz::kHideNothing);
  s.from(other, 0).age[7] = 1;
  CHECK(s.from(m, 0).age[7] == hdz::kHideNothing && s.from(m, 0).age[5] == hdz::kHideNothing);
  s.from(m, 0).age[7] = 1;
  s.clear();
  CHECK(s.from(m, 0).age[7] == hdz::kHideNothing);
}

// Each cell's doubts (doubt.h kSignDoubt, kLevelDoubt), as the front end gives them: on a clean signal no sign bit
// is doubted (and few level bits); on a weak one a cell's sign bits are wrong far more often where they are doubted
// than where not (its level bits too, less sharply: at 13 dB many level bits are wrong where they are not doubted), at
// rates around the chance the damage counts them with (blocks.cpp P_DOUBTED, 0.2). Without set_doubt no cell is
// doubted, however weak the signal.
static void the_cells_doubt() {
  for (const double snr : {30.0, 13.0, 12.9}) {
    const bool doubt = snr != 12.9;
    hdztx::Options o;
    o.offset_hz = 1e6;
    o.snr_db = snr;
    o.status = hdztx::vtx_byte(*o.mode);
    hdztx::Transmitter tx(o);
    hdz::FrontEnd fe(o.offset_hz);
    fe.set_doubt(doubt);
    Sent sent{tx};
    double n[2][2] = {}, wrong[2][2] = {}, all = 0, not_carrier = 0;  // [sign, level][not doubted, doubted]
    const auto on_frame = [&](const uint8_t *cells, size_t cnt, const hdz::Mode &mode, int, int) {
      const Sent::Match best = sent.nearest(cells, cnt, mode);
      if (best.equal < 0.5) return;
      const auto &s = sent.frames[size_t(best.frame)];
      for (size_t i = 0; i < cnt && i < s.size(); i++) {
        const int ds = (cells[i] & hdz::kSignDoubt) != 0, dl = (cells[i] & hdz::kLevelDoubt) != 0;
        const int x = (cells[i] ^ s[i]) & hdz::kCellBits;
        n[0][ds]++, wrong[0][ds] += (x & 3) != 0;
        n[1][dl]++, wrong[1][dl] += (x & 12) != 0;
        all++;
        // (a cell's doubts with its carrier counted: wherever the others are)
        not_carrier += (ds && !(cells[i] & hdz::kSignDoubtCarrier)) || (dl && !(cells[i] & hdz::kLevelDoubtCarrier));
      }
    };
    std::vector<int16_t> a(2 * 16384);
    for (size_t done = 0; done < size_t(0.3 * hdztx::kFs); done += 16384) {
      tx.next(a.data(), nullptr, 16384);
      fe.push(a.data(), 16384, on_frame);
    }
    CHECK(all > 1e6 && not_carrier == 0);
    if (g_verbose)
      for (int k = 0; k < 2; k++)
        std::printf("%.1f dB%s: %s bits doubted in %5.2f %% of the cells, wrong there %.4f, elsewhere %.5f\n", snr,
                    doubt ? "" : " (not asked)", k ? "level" : "sign ", 100 * n[k][1] / all,
                    n[k][1] ? wrong[k][1] / n[k][1] : 0, wrong[k][0] / n[k][0]);
    if (!doubt) {
      CHECK(n[0][1] == 0 && n[1][1] == 0);
    } else if (snr > 20) {
      CHECK(n[0][1] == 0 && n[1][1] < 0.01 * all);  // (at 30 dB some 0.4 % of the cells have a level bit in doubt)
    } else {
      for (int k = 0; k < 2; k++) {
        const double in = wrong[k][1] / n[k][1], out = wrong[k][0] / n[k][0];
        CHECK(n[k][1] > 1000 && in > 0.1 && in < 0.5);
        CHECK(in > (k ? 4 : 50) * out);
      }
    }
  }
}

// A cell's doubts with its carrier counted (doubt.h kSignDoubtCarrier) know a carrier that runs worse than its
// symbols. A steady tone half way between two carriers, a twenty-fifth of the signal's amplitude: each of the two
// takes 0.4 of its power, as much as it has of its own, and the ones around them less. Their cells' sign bits come out
// wrong often, well clear of the lines a symbol as clean as this one draws around its doubts: by the symbol's noise
// alone (kSignDoubt) few of the wrong ones are doubted, with the carrier's nearly all, and few cells else.
static void the_doubt_knows_a_bad_carrier() {
  hdztx::Options o;
  o.offset_hz = 1e6;
  o.snr_db = 30;
  o.status = hdztx::vtx_byte(*o.mode);
  hdztx::Transmitter tx(o);
  hdz::FrontEnd fe(o.offset_hz);
  fe.set_doubt(true);
  Sent sent{tx};
  double wrong = 0, wrong_doubted = 0, wrong_by_symbol = 0, doubted = 0, all = 0;
  int frames = 0;
  const auto on_frame = [&](const uint8_t *cells, size_t cnt, const hdz::Mode &mode, int, int) {
    const Sent::Match best = sent.nearest(cells, cnt, mode);
    if (best.equal < 0.5 || frames++ < 6) return;  // (the first frames: the carriers' means settling)
    const auto &s = sent.frames[size_t(best.frame)];
    for (size_t i = 0; i < cnt && i < s.size(); i++) {
      const bool w = ((cells[i] ^ s[i]) & 3) != 0, d = (cells[i] & hdz::kSignDoubtCarrier) != 0;
      wrong += w, wrong_doubted += w && d, wrong_by_symbol += w && (cells[i] & hdz::kSignDoubt), doubted += d, all++;
    }
  };
  std::vector<int16_t> a(2 * 16384);
  const double f_tone = (o.offset_hz + 100.5 * 27e6 / 1024) / hdztx::kFs;  // cycles a sample
  double amp = 0;
  for (size_t done = 0; done < size_t(0.4 * hdztx::kFs); done += 16384) {
    tx.next(a.data(), nullptr, 16384);
    if (amp == 0) {
      double p = 0;
      for (int16_t v : a) p += double(v) * v;
      amp = 0.04 * std::sqrt(p / 16384);  // of the signal's rms (I and Q together)
    }
    for (size_t i = 0; i < 16384; i++) {
      const double ph = 2 * M_PI * std::fmod(f_tone * double(done + i), 1.0);
      a[2 * i] = int16_t(std::lround(a[2 * i] + amp * std::cos(ph))), a[2 * i + 1] = int16_t(std::lround(a[2 * i + 1] + amp * std::sin(ph)));
    }
    fe.push(a.data(), 16384, on_frame);
  }
  if (g_verbose)
    std::printf("a tone on two carriers: %.0f cells with a wrong sign bit of %.0f, %.1f %% of them doubted with their carrier counted "
                "(%.1f %% by the symbol alone); %.2f %% of all cells doubted\n",
                wrong, all, 100 * wrong_doubted / std::max(wrong, 1.0), 100 * wrong_by_symbol / std::max(wrong, 1.0), 100 * doubted / std::max(all, 1.0));
  CHECK(all > 1e6 && wrong > 1000);
  CHECK(wrong_doubted > 0.9 * wrong && wrong_by_symbol < 0.3 * wrong);
  CHECK(doubted < 0.02 * all);
}

// Each carrier's noise (doubt.h CarrierNoise) is measured on its picture cells alone. Of two carriers, one has a cell
// in every other symbol only, and in the others (a pilot's or no cell) lies far from every point (40 times the
// symbol's noise); the other's cells run 2.25 times worse than their symbols. After 4000 symbols (kCarrierEvery is
// odd: the symbols measured alternate too), a cell of each 0.03 from its sign's line, clear of doubt by the symbol's
// noise (t = 5.4): the second carrier's is doubted with its carrier counted, the first's not, and nothing else is.
static void the_carrier_noise_is_its_cells() {
  constexpr int NB = hdz::EqIn::NB;
  const int pilot = 100, bad = 600;  // (bad: in the band's upper half, on scale[1])
  const float scale[2] = {1, 1}, inv_mean = 100, u = 0.447f * inv_mean;  // (s2: 0.01 a cell)
  std::vector<float> z(2 * NB, 0.447f);
  std::vector<uint8_t> cell(NB, 1), c(NB);
  hdz::CarrierNoise noise;
  for (int s = 0; s < 4000; s++) {
    cell[pilot] = s % 2;
    z[2 * pilot] = z[2 * pilot + 1] = cell[pilot] ? 0.447f : 0.0f;
    z[2 * bad] = 0.447f + 0.15f;
    noise.add_doubts(z.data(), scale, cell.data(), inv_mean, u, c.data());
  }
  std::fill(c.begin(), c.end(), uint8_t(0));
  cell[pilot] = 1;
  z[2 * pilot] = z[2 * bad] = 0.03f;
  noise.add_doubts(z.data(), scale, cell.data(), inv_mean, u, c.data());
  CHECK((c[NB - 1 - bad] & hdz::kSignDoubtCarrier) && !(c[NB - 1 - pilot] & hdz::kSignDoubtCarrier));
  CHECK(std::count(c.begin(), c.end(), uint8_t(0)) == NB - 1);
}

// The decoder with hiding on (Decoder::Options::hide) gives a clean signal's frames as without: nothing is hidden. On
// a weak one (12 dB) it gives frames that it does not without (blocks kept from the frame before), the front end
// giving it the cells' doubts. (The test card's flat blocks have few bits that matter, so it keeps few of them.)
static void hiding_leaves_a_clean_picture() {
  for (const double snr : {30.0, 12.0}) {
    hdztx::Options o;
    o.offset_hz = 1e6;
    o.snr_db = snr;
    o.status = hdztx::vtx_byte(*o.mode);
    hdztx::Transmitter tx(o);
    hdz::Decoder plain({o.offset_hz}), hiding({o.offset_hz, 8, 1, hdz::Band::Wide, hdz::kHideLimit});
    std::vector<std::vector<uint8_t>> frames[2];
    const auto keep = [](std::vector<std::vector<uint8_t>> &to) {
      return [&to](const uint8_t *rgbx, const hdz::Mode &m) { to.emplace_back(rgbx, rgbx + size_t(m.w) * m.h * 4); };
    };
    const hdz::Decoder::FrameFn on_plain = keep(frames[0]), on_hiding = keep(frames[1]);
    std::vector<int16_t> a(2 * 16384);
    for (size_t done = 0; done < size_t(0.3 * hdztx::kFs); done += 16384) {
      tx.next(a.data(), nullptr, 16384);
      plain.push(a.data(), 16384, on_plain);
      hiding.push(a.data(), 16384, on_hiding);
    }
    int other = 0;
    for (size_t f = 0; f < frames[0].size() && f < frames[1].size(); f++) other += frames[1][f] != frames[0][f];
    if (g_verbose) std::printf("the decoder at %.0f dB: %zu frames, %d of them other with hiding\n", snr, frames[0].size(), other);
    CHECK(frames[0].size() >= 15 && frames[1].size() == frames[0].size());
    CHECK(snr > 20 ? other == 0 : other >= int(frames[0].size()) / 2);
  }
}

int main(int argc, char **argv) {
  g_verbose = argc > 1 && std::strcmp(argv[1], "-v") == 0;
  hiding_badly_received_blocks();
  the_damage_a_bit_does();
  the_hides_memory();
  the_cells_doubt();
  the_doubt_knows_a_bad_carrier();
  the_carrier_noise_is_its_cells();
  hiding_leaves_a_clean_picture();
  std::printf("%d checks, %d failed\n", g_checks, g_failed);
  return g_failed ? 1 : 0;
}
