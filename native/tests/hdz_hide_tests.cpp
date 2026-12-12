// kp_hdz_hide_tests: HDZero's blocks received badly, hidden (dsp/hdz/blocks.h Hide), on the synthetic transmitter
// (tools/hdz_tx.h) (ctest: "hdz_hide"): which blocks the block decoder keeps and for how long, what a doubted bit
// counts, the cells' doubts as the front end gives them, and a clean signal's pictures left as they are.
//
//   kp_hdz_hide_tests          every case; exits 1 if any fails
//   kp_hdz_hide_tests -v       ... with each run's numbers
#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <utility>
#include <vector>

#include "blocks.h"
#include "hdz.h"
#include "hdz_tests.h"
#include "hdz_tx.h"

// Whether 8 x 8 block b of picture row r is the same in two frames of mode m.
static bool same_block(const std::vector<uint8_t> &x, const std::vector<uint8_t> &y, const hdz::Mode &m, int r, int b) {
  for (int i = 0; i < 8; i++)
    if (std::memcmp(&x[(size_t(8 * r + i) * m.w + 8 * b) * 4], &y[(size_t(8 * r + i) * m.w + 8 * b) * 4], 32)) return false;
  return true;
}

// Hiding (blocks.h Hide), in every mode: a block whose wrong bits would do it damage keeps the pixels the picture had
// there, for kHideFrames frames in a row and then is shown; doubt in its unit's colour keeps both the unit's blocks;
// doubts on bits the block does not read, or too few to come to the limit, change nothing, nor does a picture with
// nothing before it; without a Hide the doubts change nothing at all (the parse reads the stream bits alone); and cells
// past the end of the stream count as doubted. The test card's luma blocks read their bits 0 to 33 alone (the header,
// the signs, an 8-bit mean; hdz_tx.h luma_bits): neither their level bits nor their last cells' sign bits.
static void hiding_badly_received_blocks() {
  for (const hdz::Mode *mp : hdz::kModes) {
    const hdz::Mode &m = *mp;
    const int nb = m.w / 8, U = m.unit.cells(), LC = m.unit.luma, CC = m.unit.chroma;
    hdztx::Picture pa = hdztx::test_card(0, m), pb = pa;
    for (int r = 0; r < m.rows; r++)
      for (int x = 0; x < m.w / 8; x++) pb.y[r][x] = pa.y[r][x] < 128 ? pa.y[r][x] + 60 : pa.y[r][x] - 60;  // every block
    std::vector<uint8_t> a, b;
    hdztx::encode(pa, m, a);
    hdztx::encode(pb, m, b);
    const size_t px = size_t(m.w) * m.h * 4;
    std::vector<uint8_t> A(px), B(px), out(px), plain(px);
    hdz::decode_frame(m, a.data(), a.size(), A.data());
    hdz::decode_frame(m, b.data(), b.size(), B.data());
    // b's cells with doubts: unit u1's first luma block all doubted (its header and mean: kept), unit u2's colour (both
    // the unit's blocks kept), unit u3's second luma block's level bits (unread: shown), unit u4's first luma block's
    // sign bits from cell 17 on (bits 34 on: unread), unit u5's first cell's (two header bits: 0.2 x 132 levels, under
    // the limit), unit u6's second luma block's first eight cells' (16 header bits: 0.2 x 626, over it)
    const uint8_t both = hdz::kSignDoubt | hdz::kLevelDoubt;
    const int r = m.rows / 2, u1 = 3, u2 = 7, u3 = 11, u4 = 15, u5 = 19, u6 = 23;
    const auto cell = [&](int u, int c) -> uint8_t & { return b[(size_t(r) * m.units + u) * U + c]; };
    for (int c = 0; c < LC; c++) cell(u1, c) |= both, cell(u3, LC + c) |= hdz::kLevelDoubt;
    for (int c = 0; c < 2 * CC; c++) cell(u2, 2 * LC + c) |= both;
    for (int c = 17; c < LC; c++) cell(u4, c) |= hdz::kSignDoubt;
    cell(u5, 0) |= hdz::kSignDoubt;
    for (int c = 0; c < 8; c++) cell(u6, LC + c) |= hdz::kSignDoubt;
    hdz::decode_frame(m, b.data(), b.size(), plain.data());
    CHECK(plain == B);  // no Hide: the doubts change nothing
    std::vector<uint8_t> held(size_t(m.rows) * nb, hdz::kHideFrames);
    const hdz::Hide hide{held.data()};
    out = A;
    hdz::decode_frame(m, b.data(), b.size(), out.data(), nullptr, &hide);
    CHECK(out == B);  // nothing before it: none kept ...
    CHECK(std::all_of(held.begin(), held.end(), [](uint8_t h) { return h == 0; }));  // ... and every block shown since
    const std::vector<int> kept = {2 * u1, 2 * u2, 2 * u2 + 1, 2 * u6 + 1};
    for (int round = 1; round <= hdz::kHideFrames + 1; round++) {
      out = A;
      hdz::decode_frame(m, b.data(), b.size(), out.data(), nullptr, &hide);
      int wrong = 0;
      for (int rr = 0; rr < m.rows; rr++)
        for (int x = 0; x < nb; x++) {
          const bool keep = rr == r && round <= hdz::kHideFrames && std::find(kept.begin(), kept.end(), x) != kept.end();
          wrong += !same_block(out, keep ? A : B, m, rr, x);
          wrong += held[size_t(rr) * nb + x] != (keep ? round : 0);
        }
      CHECK(wrong == 0);  // (after kHideFrames rounds kept, they are shown, and held starts again from 0)
    }
    // the stream cut short by 10 units: those keep the picture (they are b's last units, row m.rows - 1)
    std::fill(held.begin(), held.end(), 0);
    out = A;
    hdz::decode_frame(m, b.data(), b.size() - 10 * size_t(U), out.data(), nullptr, &hide);
    int last_kept = 0;
    for (int x = 0; x < nb; x++) last_kept += same_block(out, A, m, m.rows - 1, x) && !same_block(A, B, m, m.rows - 1, x);
    CHECK(last_kept == 20);
    if (g_verbose) std::printf("hiding %s: kept as they should be\n", m.name);
  }
}

// What a doubted bit counts, by what it would do to its block (blocks.cpp Damage), in every mode: each block against a
// limit between the right count and a wrong one. A value's sign bit counts twice the value: a bright block's mean (size
// 180 of 1024 a unit: 48 levels) is kept at 30, as it would not be at once the value (24), and a dim one's (size 30:
// 8) is not. A bit of a size counts its place: the mean's top bit (17 levels) is kept at 10, its bottom bit (0.13) not.
// A colour block's counts for both of its unit's halves: its mean's sign bit (Cb or Cr 100: 40 levels) keeps both at
// 30. A level bit counts where it is read, as a sign bit does: a block whose 4 to 7 are 7 bits wide has their sizes in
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
      pb.y[r][2 * u] = 248, pb.y[r][2 * u + 1] = 200, pb.cb[r][u] = pb.cr[r][u] = 20;
    }
    pb.y[r][2 * uy] = 148, pb.cb[r][uz] = 100, pb.cr[r][uw] = 100;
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
      std::vector<uint8_t> held(size_t(m.rows) * nb, 0);
      const hdz::Hide hide{held.data(), limit};
      out = A;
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
// begins at; none for a first picture, or one of another mode than the last (as again on going back to the first).
static void the_hides_memory() {
  hdz::HideState s;
  const hdz::Mode &m = hdz::k720p60, &other = hdz::k540p90crop;
  hdz::Hide h = s.from(m, 0, 30);
  CHECK(h.limit == 30 && std::all_of(h.held, h.held + m.rows * (m.w / 8), [](uint8_t a) { return a == hdz::kHideFrames; }));
  h.held[5] = 0, h.held[3 * (m.w / 8) + 2] = 1;  // (not kHideFrames: what a from() of row 0 would read there)
  CHECK(s.from(m, 3).held[2] == 1 && s.from(m, 0).held[5] == 0 && s.from(m, 0).limit == hdz::kHideLimit);
  CHECK(s.from(other, 0).held[5] == hdz::kHideFrames);
  s.from(other, 0).held[7] = 1;
  CHECK(s.from(m, 0).held[7] == hdz::kHideFrames && s.from(m, 0).held[5] == hdz::kHideFrames);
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
    double n[2][2] = {}, wrong[2][2] = {}, all = 0;  // [sign, level][not doubted, doubted]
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
      }
    };
    std::vector<int16_t> a(2 * 16384);
    for (size_t done = 0; done < size_t(0.3 * hdztx::kFs); done += 16384) {
      tx.next(a.data(), nullptr, 16384);
      fe.push(a.data(), 16384, on_frame);
    }
    CHECK(all > 1e6);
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
  hiding_leaves_a_clean_picture();
  std::printf("%d checks, %d failed\n", g_checks, g_failed);
  return g_failed ? 1 : 0;
}
