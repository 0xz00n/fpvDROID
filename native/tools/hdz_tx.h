// fpvDROID tools: a synthetic HDZero transmitter as 40 MS/s IQ, for the HDZero tests (tests/hdz_tests.cpp), kp_gen
// --hdz and, through kp_gen's recordings, kp_sim.
//
// It is built from what kepyur's decoder (dsp/hdz) takes, not from the VTX's firmware: a signal this decoder locks to
// and decodes, to test the radio and the app around it without an HDZero VTX. What it shares with the real thing is
// what the decoder reads (dsp/hdz/README.md "How the front end works", dsp/hdz/tables.h):
// - OFDM at 27 MS/s (the narrow band's 540p60: 17): 1024 carriers 26.4 kHz apart (16.6), a cyclic prefix of 32,
//   carriers -444..444 in use, the centre ones (-8..3) empty.
// - 24 continual pilots (tables.h PILOTS, with their signs), and scattered pilots on every 8th carrier (4 mod 8),
//   a quarter of them in each symbol, stepping one quarter down the comb each symbol.
// - Frames of the mode's length (dsp/hdz/mode.h; 720p60: 426 symbols, every 7th 427): 3 symbols, 13 of four points on
//   the axes (the header the decoder finds the frame by), then more of the header's kind, as a real VTX sends them: 3
//   (720p60, to symbol 18), 19 (1080p30, to 34; in stretches of frames the header of every fourth, the long one,
//   comes a symbol late and its picture where it always does, so 18 after it: header_late), 39 (540p90 crop, to 54),
//   22 or 23 (540p90 and 540p60, to 37 or 38: 540p90's to 37 in the first four frames after a long one, 540p60's in
//   two frames of 60, each after a long one),
//   and for 960x720p60, not measured, as many as its cells leave room for, in front as 540p90 crop's (header_end: to
//   57; the decoder is told its picture may begin at 19, and must pass over the rest); then the picture: its cells on
//   each symbol's data carriers from the highest down (tables.h DATA_CELL), XORed with the pattern, as 16QAM on levels
//   1 and 2. Some symbols in the picture are of the header's kind and carry no cells, as the real VTX's were seen to
//   (mode.h): in 540p90 crop one in 62, in 720p60 one a frame (symbol 23 here; the VTX's falls anywhere) and a long
//   frame's last, in 1080p30 21 (one in 39 from symbol 40 here; the real VTX's are uneven), in 540p90 as many as leave
//   241 symbols of cells in the frame, 4 or 5 (55 apart from the picture's fourth symbol here; the real VTX's 37 to 66
//   apart, a long frame's last symbol carrying cells); 540p60 here as 540p90 crop, 960x720p60 as 720p60 (its odd
//   symbol at 200). So a frame's picture symbols come short of its picture, and the rest of its cells go in the next
//   frame's symbols before its header, as the VTX sends them: symbol 2 (720p60, 1080p30 and 540p90: their symbols 0
//   and 1 are of the header's kind), 540p90 crop symbols 0 to 2 (mode.h TAIL_END; 540p60 as it); their carriers past
//   those cells random 16QAM. (carries_cells.)
// - The picture's blocks (dsp/hdz/blocks.cpp): only each block's mean is sent (and the first three ripples at their
//   least, which a block cannot leave out: about one level), so the picture is made of flat 8 x 8 blocks of brightness
//   and 16 x 8 blocks of colour.
// - The data link (carriers -9..-11), when Options::status asks for it: the VTX's status packet over and over, whose
//   first byte names its mode and whose byte 15 its camera's shape (StatusLink, below). Without it those carriers
//   hold random points, which the decoder finds no packets in.
// Not sent: the OSD's packets on the data link, and the VTX's modes the decoder does not take (720p50 and the like).
// The modes the decoder tells by the status byte alone (dsp/hdz/mode.h: those ModeReader::tells is false for) need
// Options::status (vtx_byte).
#pragma once
#include <algorithm>
#include <bit>
#include <cmath>
#include <complex>
#include <cstdint>
#include <functional>
#include <optional>
#include <random>
#include <vector>

#include "fft.h"
#include "hdz.h"
#include "tables.h"

namespace kp::hdztx {

using cf = std::complex<float>;
constexpr double kFs = 40e6;

// The status byte a VTX sends in the mode (hd-zero/hdzero-vtx msp_displayport.c video_format_lut).
inline int vtx_byte(const hdz::Mode &m) {
  if (&m == &hdz::k720p60) return 0x99;
  if (&m == &hdz::k540p90crop) return 0x44;
  if (&m == &hdz::k1080p30) return 0x77;
  if (&m == &hdz::k960x720p60) return 0x55;
  if (&m == &hdz::k540p90) return 0xEE;
  return 0x33;  // 540p60
}

// ---- the picture ----

// Of any mode's size: its mode.rows x mode.w are used.
struct Picture {
  float y[hdz::MAX_ROWS][hdz::MAX_W / 8];    // brightness 0..255 of each 8 x 8 block
  // colour differences -128..127 of each 16 x 8 block (as decode_frame turns them into RGB: R = Y + 1.402 Cr,
  // G = Y - 0.344 Cb - 0.714 Cr, B = Y + 1.772 Cb)
  float cb[hdz::MAX_ROWS][hdz::MAX_W / 16];
  float cr[hdz::MAX_ROWS][hdz::MAX_W / 16];
};

struct Ycc {
  float y, cb, cr;
};
inline Ycc ycc(float r, float g, float b) {
  const float y = 0.299f * r + 0.587f * g + 0.114f * b;
  return {y, (b - y) / 1.772f, (r - y) / 1.402f};
}

// 75 % colour bars over the top two thirds, a grey ramp under them, and a white box that moves across the ramp a
// block a frame (so a frozen picture shows), like kp_gen's analog card. In 720p60 the bars are 60 rows of 8 and the
// box rows 70 to 77.
inline Picture test_card(int frame, const hdz::Mode &m = hdz::k720p60) {
  Picture p;
  static const float bars[8][3] = {{191, 191, 191}, {191, 191, 0}, {0, 191, 191}, {0, 191, 0},
                                   {191, 0, 191},   {191, 0, 0},   {0, 0, 191},   {0, 0, 0}};
  const int W = m.w, kBarRows = m.rows * 2 / 3, box_row = m.rows * 7 / 9;  // picture rows of 8 lines
  const int box = (frame * 16) % (W - 64);  // its left edge, px (on a colour block's edge)
  for (int r = 0; r < m.rows; r++)
    for (int x = 0; x < W; x += 8) {
      Ycc c;
      if (r < kBarRows) {
        const float *rgb = bars[std::min(7, (x + 4) / (W / 8))];
        c = ycc(rgb[0], rgb[1], rgb[2]);
      } else {
        const bool in_box = r >= box_row && r < box_row + 8 && x >= box && x < box + 64;
        c = {in_box ? 235.f : 16.f + 220.f * x / (W - 8), 0, 0};
      }
      p.y[r][x / 8] = c.y;
      if (x % 16 == 0) {
        // the colour of a 16 px block: its two halves' mean (a bar's edge falls inside some)
        const float *rgb2 = r < kBarRows ? bars[std::min(7, (x + 12) / (W / 8))] : nullptr;
        const Ycc c2 = rgb2 ? ycc(rgb2[0], rgb2[1], rgb2[2]) : c;
        p.cb[r][x / 16] = (c.cb + c2.cb) / 2;
        p.cr[r][x / 16] = (c.cr + c2.cr) / 2;
      }
    }
  return p;
}

namespace detail {
inline void put(uint8_t *bits, int at, int width, uint32_t v) {
  for (int i = 0; i < width; i++) bits[at + i] = (v >> (width - 1 - i)) & 1;
}
// A luma block's stream bits (92 of them, the most a mode's block has): code 40 (LUMA_TAB {8, 0}: an 8-bit mean,
// ripples 0 bits wide), nothing in the groups, the mean's sign and size. Its value in the picture: 128 +- size x 2/3
// (DC_STEP x 8 x 128 / 24576 x 1/8). (A mode's blocks take as many of them as its cells hold: the rest are 0.)
inline void luma_bits(float y, uint8_t bits[92]) {
  std::fill(bits, bits + 92, 0);
  put(bits, 0, 6, 40);
  bits[21] = y < 128;
  put(bits, 25, 8, static_cast<uint32_t>(std::clamp<long>(std::lround(std::fabs(y - 128) * 1.5), 0, 255)));
}
// A chroma block's 40: code 22 (LUMA_TAB {6, 0}), the mean's sign and size, each step 256 x 127 / 1920 / 8.
inline void chroma_bits(float c, uint8_t bits[40]) {
  std::fill(bits, bits + 40, 0);
  put(bits, 0, 5, 22);
  bits[10] = c < 0;
  put(bits, 14, 6, static_cast<uint32_t>(std::clamp<long>(std::lround(std::fabs(c) / (256.0 * 127 / 1920 / 8)), 0, 63)));
}
}  // namespace detail

// The picture as its frame's stream of cells (m.stream(), 4 bits each), as the decoder's block parse reads them:
// units of m.unit.cells() cells, two luma blocks of m.unit.luma then the colour's two halves of m.unit.chroma (720p60:
// 62, 22, 9), each block's cells its sign bits then its inner/outer bits, two a cell (blocks.h unit_bits).
inline void encode(const Picture &p, const hdz::Mode &m, std::vector<uint8_t> &cells) {
  cells.assign(m.stream(), 0);
  uint8_t lb[92], cb[40];
  // block of n cells from its bits: cell c = sign bits 2c, 2c + 1 and inner/outer bits 2n + 2c, 2n + 2c + 1
  const auto put_block = [](const uint8_t *bits, int n, uint8_t *to) {
    for (int c = 0; c < n; c++)
      to[c] = uint8_t(bits[2 * c] | bits[2 * c + 1] << 1 | bits[2 * n + 2 * c] << 2 | bits[2 * n + 2 * c + 1] << 3);
  };
  for (int r = 0; r < m.rows; r++)
    for (int u = 0; u < m.units; u++) {
      uint8_t *unit = &cells[(size_t(r) * m.units + u) * m.unit.cells()];
      for (int j = 0; j < 2; j++) {
        detail::luma_bits(p.y[r][2 * u + j], lb);
        put_block(lb, m.unit.luma, unit + m.unit.luma * j);
      }
      for (int h = 0; h < 2; h++) {
        detail::chroma_bits(h ? p.cr[r][u] : p.cb[r][u], cb);
        put_block(cb, m.unit.chroma, unit + 2 * m.unit.luma + m.unit.chroma * h);
      }
    }
}

// ---- the carriers ----

// Which carriers carry what, as the decoder's front end lays them out (frontend.cpp Layout). Bin j of a symbol
// (fftshifted) is carrier K = j - 513, which sits K carriers from the transmitter's centre.
struct Layout {
  static constexpr int N = hdz::N;
  bool band[N] = {}, pilot[N] = {}, data[N] = {}, hole[N] = {};
  int comb[112] = {};
  uint8_t gx[4][N] = {};       // per pilot phase: the XOR pattern as the decoder's four decision bits
  uint16_t cell[4][N] = {};    // per pilot phase: the bins with a picture cell, from the highest down
  int n_cell[4] = {};
  Layout() {
    int n = 0;
    for (int j = 0; j < N; j++) {
      const int k = j - 513;
      band[j] = std::abs(k) <= 444;
      pilot[j] = std::find(hdz::PILOTS.begin(), hdz::PILOTS.end(), k) != hdz::PILOTS.end();
      data[j] = band[j] && std::abs(k) >= 12 && !pilot[j];
      hole[j] = k >= -8 && k <= 3;
      if (band[j] && ((k % 8) + 8) % 8 == 4) comb[n++] = j;
    }
    for (int ph = 0; ph < 4; ph++)
      for (int j = N - 1; j >= 0; j--) {
        const int fi = hdz::XOR_PATTERN[ph][j] >> 2, fq = hdz::XOR_PATTERN[ph][j] & 3;
        gx[ph][j] = uint8_t((fi >= 2) | (fq >= 2) << 1 | (fi == 0 || fi == 3) << 2 | (fq == 0 || fq == 3) << 3);
        if (hdz::DATA_CELL[ph][j] && band[j]) cell[ph][n_cell[ph]++] = uint16_t(j);
      }
  }
};
inline const Layout &layout() {
  static const Layout l;
  return l;
}

// The 16QAM point whose decision bits (frontend.cpp: re > 0, im > 0, |re| outer, |im| outer) are `bits`: levels 1
// and 2 of sqrt(5), the decoder's 0.447 and 0.894, for a mean power of 1.
inline cf qam(unsigned bits) {
  const float re = (bits & 4 ? 0.894f : 0.447f) * (bits & 1 ? 1.f : -1.f);
  const float im = (bits & 8 ? 0.894f : 0.447f) * (bits & 2 ? 1.f : -1.f);
  return {re, im};
}
// A point of a symbol of the header's kind, two bits: one of four on the axes, 1.3 the 16QAM's mean power (as a real
// VTX's are: measured on the phone's recordings in 720p60, 540p90 crop and 1080p30, 1.26 to 1.35, their cells at 0
// and 90 degrees where the 16QAM's lie around 45: dsp/hdz/symbol_kind.h picture_cells)
inline cf axis_point(unsigned bits) {
  constexpr float A = 1.14f;  // sqrt(1.3)
  return bits & 1 ? cf(bits & 2 ? A : -A, 0) : cf(0, bits & 2 ? A : -A);
}

// ---- the frame ----

// The frames as a real VTX sends them (the top of this file; dsp/hdz/mode.h has what was measured). The decoder is
// told less (a mode's frame length and where its picture may begin): it takes cells from whatever symbols have
// picture points.

// The scattered pilots' quarter in symbol number sym (among all the transmitter has sent): one down the comb each
// symbol. Which carriers have a symbol's cells, and how many, goes by it (Layout::cell, n_cell).
inline int pilot_phase(uint64_t sym) { return int((4 - sym % 4) % 4); }

// Symbols in frame number `frame`: every long_every-th is one longer.
inline int frame_length(const hdz::Mode &m, int frame) { return m.frame + (frame % m.long_every == m.long_every - 1); }

// Where a transmitter is `t` seconds after its first sample (its clock_ppm 0): the frame's number, and how many
// symbols into that frame it is (a symbol's number and how much of it is sent). For a fade over given symbols of
// given frames.
struct Place {
  int frame;
  double symbol;
};
inline Place place_at(const hdz::Mode &m, double t) {
  const double sym = t / m.symbol_s(), in_cycle = std::fmod(sym, m.cycle());  // symbols sent, and of this cycle
  const int cycles = int((sym - in_cycle) / m.cycle());  // whole cycles of long_every frames: each one's last is long
  const int f = std::min(int(in_cycle / m.frame), m.long_every - 1);
  return {cycles * m.long_every + f, in_cycle - double(f) * m.frame};
}

// Frame number `frame`'s first symbol of its own picture: the header and the symbols of its kind after it end here.
// (960x720p60, not measured: as many as leave its last cells to the next frame's first symbols, as the measured
// modes' are.)
inline int header_end(const hdz::Mode &m, int frame) {
  if (&m == &hdz::k720p60) return 19;
  if (&m == &hdz::k960x720p60) return 58;
  if (&m == &hdz::k540p90) return frame % m.long_every < 4 ? 38 : 39;  // (frame long_every - 1 is the long one)
  if (&m == &hdz::k540p60) return frame % 30 == 12 ? 38 : 39;  // (frames 12 and 42 of 60 come after a long one)
  if (&m == &hdz::k1080p30) return 35;  // (34 from the header's start in a frame whose header is late: below)
  return m.picture_from;
}

// Whether frame number `frame`'s header comes a symbol late: the frame before's last cells in its symbol 3, the
// header's 13 from 4 on, the picture where it is in every frame. A real 1080p30 VTX's does through stretches of
// frames, in the long frame of each cycle of four (mode.h: 6 to 11 cycles with it, then 6 to 10 without, on one
// recording): here through every other three cycles, the first three without.
inline bool header_late(const hdz::Mode &m, int frame) {
  return &m == &hdz::k1080p30 && frame % m.long_every == m.long_every - 1 && frame / (3 * m.long_every) % 2 == 1;
}

// Whether frame number `frame`'s symbol fsym carries cells of the picture stream; the others are of the header's
// kind. sym: the symbol's number among all the transmitter has sent (540p90 crop's odd symbols go by it); late: the
// frame's header comes a symbol late (header_late, or as Options::late has it).
inline bool carries_cells(const hdz::Mode &m, int frame, int fsym, uint64_t sym, bool late) {
  const bool as_crop90 = &m == &hdz::k540p90crop || &m == &hdz::k540p60;
  const int tail = hdz::TAIL_END + late;
  if (fsym <= tail) return as_crop90 || fsym == tail;  // the frame before's last cells
  const int from = header_end(m, frame);
  if (fsym < from) return false;  // the header
  // the picture, less its odd symbols
  if (&m == &hdz::k540p90) {  // as many as leave the frame 241 symbols of cells, a long frame's last symbol among those
    const int odd = frame_length(m, frame) - from - 241, k = fsym - from - 3;
    return !(k >= 0 && k % 55 == 0 && k / 55 < odd);
  }
  if (fsym >= m.frame) return false;  // a long frame's last symbol
  if (as_crop90) return sym % 62 != 0;
  if (&m == &hdz::k1080p30) return fsym < 40 || (fsym - 40) % 39 != 0;
  return fsym != (&m == &hdz::k960x720p60 ? 200 : 23);
}

// ---- the data link ----

// The VTX's status packet sent over and over, as the data link's cells: what dsp/hdz/datalink.cpp reads, backwards.
// The packet (56 80, type ff, length 15, the 15 bytes, two checksums) and filler go 15 bytes to a block of 128 bits:
// the block's first byte marks it as in use and holds the sync word of its place in the cycle of 8 (the idle block's,
// tables.h DL_IDLE, with its two top bits set), and the 15 bytes' bits follow, permuted (DL_PERM) and XORed with the
// idle block's. Every bit goes through the convolutional code (K = 7, two outputs a bit), and its two outputs are the
// signs of a cell's two axes.
class StatusLink {
public:
  // status: the packet's first byte, the VTX's mode as the goggles read it (dsp/hdz/mode.h kStatusModes); ratio: its
  // byte 15, the camera's shape (0xAA 4:3, 0x55 16:9); its other bytes are zero (no flight controller's name)
  StatusLink(uint8_t status, uint8_t ratio) {
    uint8_t packet[2 * 15] = {0x56, 0x80, 0xFF, 15, status};  // two blocks' bytes: zeros after it, which a reader skips
    packet[15] = ratio;
    uint8_t &sum = packet[19], &crc = packet[20];
    for (int i = 0; i < 19; i++) {
      sum ^= packet[i], crc ^= packet[i];
      for (int k = 0; k < 8; k++) crc = uint8_t(crc & 0x80 ? crc << 1 ^ 0xD5 : crc << 1);  // (the firmware's crc8)
    }
    for (int place = 0; place < 8; place++) {  // the packet's first half in the even places, its second in the odd
      const uint8_t *bytes = &packet[15 * (place % 2)], *idle = hdz::DL_IDLE[place];
      uint8_t *b = &_bits[128 * place], payload[120];
      for (int i = 0; i < 120; i++) payload[hdz::DL_PERM[i]] = bytes[i / 8] >> (7 - i % 8) & 1;
      for (int i = 0; i < 8; i++) b[i] = (idle[0] | 0xC0) >> (7 - i) & 1;
      for (int i = 0; i < 120; i++) b[8 + i] = payload[i] ^ (idle[1 + i / 8] >> (7 - i % 8) & 1);
    }
  }
  // The next cell (three a symbol: carriers -9, -10, -11), of the 16QAM points' mean power.
  cf next() {
    _coder = (_coder << 1 | _bits[_at]) & 0x7f;  // bit i: the input i cells ago
    _at = (_at + 1) % sizeof _bits;
    const auto out = [&](unsigned taps) { return std::popcount(_coder & taps) & 1 ? 0.707f : -0.707f; };
    return {out(0b1001111), out(0b1101101)};
  }

private:
  uint8_t _bits[8 * 128];  // the cycle's 8 blocks
  size_t _at = 0;
  unsigned _coder = 0;
};

// ---- the transmitter ----

struct Options {
  const hdz::Mode *mode = &hdz::k720p60;  // its video mode (dsp/hdz/mode.h)
  // The mode it says it is in: the first byte of the status packet on its data link (dsp/hdz/mode.h kStatusModes),
  // which need not be `mode`'s: the decoder keeps back the frames of a VTX that says a mode it does not take. -1: no
  // data link.
  int status = -1;
  int ratio = 0xAA;  // the camera's shape its status packet gives (Osd::status[11]: 0xAA 4:3, 0x55 16:9)
  double offset_hz = 0;  // its centre (the channel), from the samples' centre
  double level = 150;    // the signal's rms in 12-bit ADC units (the radio's gain aims at 150: rules of HdzGain)
  double snr_db = 30;    // its power density over the noise's: what the decoder reads as an antenna's signal over noise
  double clock_ppm = 0;  // its sample clock against the adapter's, as the decoder reads it (Status::clock_ppm: + = slower)
  // The second antenna (path B), when next() is asked for it: the same signal b_gain as strong, turned by b_phase
  // (radians), b_lead samples ahead of A (the 8812BU's B leads A by 5.9 at 40 MS/s: hdz::AntennaPrep delays it 6),
  // with noise of its own.
  double b_gain = 1, b_phase = 0.7;
  int b_lead = 6;
  // Each antenna's amplitude against time (s, from the first sample), for fades; empty: 1.
  std::function<double(double)> fade_a, fade_b;
  // The adapter's own offset on each antenna's samples (its LO leak, at the samples' centre, past its DC canceller):
  // I and Q, in 12-bit ADC units. The 8812BU's path A has about (-9, +4), its path B (+4.5, +3) in the phone's
  // recordings (docs/development.md, HDZero, "The adapter's offset").
  std::complex<double> leak_a = 0, leak_b = 0;
  // The adapter's DC canceller on each antenna, as the 8812BU has it (a notch at the samples' 0 Hz, its signal 3 dB
  // down at about +-50 kHz: MEASURED on the owner's recordings of 2026-12-05), a high pass of one pole at this corner
  // (Hz); 0: none.
  double dc_notch_hz = 0;
  // Symbols sent of the header's kind in place of picture symbols, by the frame's number and the symbol's in it: a
  // header-like run inside a picture, as a fade's turned symbols read on the phone's recordings. They carry no cells:
  // the frame's stream goes on after them, and its last cells, for which the frame has no room then, are not sent.
  // Empty: none.
  std::function<bool(int frame, int symbol)> header_kind;
  std::function<Picture(int frame)> picture;  // empty: test_card (of the mode)
  std::function<bool(int frame)> late;        // the frames whose header comes a symbol late; empty: header_late
  uint64_t seed = 1;
};

class Transmitter {
public:
  static constexpr int N = hdz::N, CP = hdz::CP, T = hdz::T;
  static constexpr int kPhases = 512, kTaps = 32;  // the 27 (17) -> 40 MS/s interpolator: phases, taps per phase

  explicit Transmitter(Options o) : _o(std::move(o)), _rng(_o.seed), _h(size_t(kPhases + 1) * kTaps) {
    if (!_o.picture) _o.picture = [m = _o.mode](int f) { return test_card(f, *m); };
    if (!_o.late) _o.late = [m = _o.mode](int f) { return header_late(*m, f); };
    if (!_o.header_kind) _o.header_kind = [](int, int) { return false; };
    if (_o.status >= 0) _link.emplace(uint8_t(_o.status), uint8_t(_o.ratio));
    // windowed sinc, cut off at the OFDM's Nyquist (27 MS/s: 13.5 MHz): flat to the outermost carrier (11.7 MHz), 60
    // dB down from 15.3 MHz, where the images of the 27 MS/s samples start (Kaiser, beta 5.65); the narrow band's in
    // proportion
    const auto bessel0 = [](double x) {
      double s = 1, t = 1;
      for (int k = 1; k < 30; k++) t *= (x / (2 * k)) * (x / (2 * k)), s += t;
      return s;
    };
    const double beta = 5.65, half = kTaps / 2.0;
    for (int ph = 0; ph <= kPhases; ph++) {
      double sum = 0;
      for (int t = 0; t < kTaps; t++) {
        const double u = (t - (kTaps / 2 - 1)) - double(ph) / kPhases;  // input sample minus the output's place
        const double sinc = std::fabs(u) < 1e-12 ? 1 : std::sin(M_PI * u) / (M_PI * u);
        const double r = u / half;
        const double w = std::fabs(r) >= 1 ? 0 : bessel0(beta * std::sqrt(1 - r * r)) / bessel0(beta);
        sum += _h[size_t(ph) * kTaps + t] = float(sinc * w);
      }
      for (int t = 0; t < kTaps; t++) _h[size_t(ph) * kTaps + t] /= float(sum);
    }
    const double fs_ofdm = hdz::msps(_o.mode->band) * 1e6, band = 889 * fs_ofdm / N;  // Hz the carriers take
    _sigma = _o.level * std::sqrt(kFs / band / std::pow(10, _o.snr_db / 10) / 2);  // per component
    _step = fs_ofdm / kFs * (1 - _o.clock_ppm * 1e-6);
  }

  // The next `pairs` samples of antenna A, and of B when b is not null: int16 I, Q, the 12-bit value x 16, as a
  // .cs16 recording has them and as the radio unpacks a bank for the decoder.
  void next(int16_t *a, int16_t *b, size_t pairs) {
    const auto quant = [](double v) {
      return int16_t(std::clamp<long>(std::lround(v), -2047, 2047) * 16);
    };
    const double w = 2 * M_PI * _o.offset_hz / kFs;
    const std::complex<double> step(std::cos(w), std::sin(w));
    std::normal_distribution<double> nd(0, _sigma);
    // B is the signal b_lead samples on: at the mixer's phase that far on too
    const cf turn_b = std::polar(float(_o.b_gain), float(_o.b_phase + w * _o.b_lead));
    float ga = 1, gb = 1;
    const double notch = 2 * M_PI * _o.dc_notch_hz / kFs;  // the DC canceller's step towards each sample
    // An antenna's sample s with its noise, through the DC canceller (dc_notch_hz: what it has followed of the samples,
    // dc, comes off them), with the adapter's leak on it, quantized into iq
    const auto put = [&](cf s, std::complex<double> &dc, std::complex<double> leak, int16_t *iq) {
      const double ni = nd(_rng), nq = nd(_rng);
      std::complex<double> x(s.real() + ni, s.imag() + nq);
      if (notch > 0) dc += notch * (x - dc), x -= dc;
      iq[0] = quant(x.real() + leak.real()), iq[1] = quant(x.imag() + leak.imag());
    };
    for (size_t i = 0; i < pairs; i++) {
      while (_clean.size() < size_t(_o.b_lead) + 1) _clean.push_back(clean_sample());
      if (_k % 4096 == 0) _osc = std::polar(1.0, w * double(_k));  // the oscillator re-seeded from its exact phase
      if (_k % 256 == 0) {  // fades are slow: their amplitude every 6.4 us
        const double t = double(_k) / kFs;
        ga = _o.fade_a ? float(_o.fade_a(t)) : 1.f;
        gb = _o.fade_b ? float(_o.fade_b(t + _o.b_lead / kFs)) : 1.f;
      }
      const cf osc(float(_osc.real()), float(_osc.imag()));
      put(_clean[0] * osc * ga, _dc_a, _o.leak_a, a + 2 * i);
      if (b) put(_clean[size_t(_o.b_lead)] * osc * turn_b * gb, _dc_b, _o.leak_b, b + 2 * i);
      _clean.erase(_clean.begin());
      _osc *= step;
      _k++;
    }
  }

  int frames_begun() const { return _frame + (_fsym > 0 ? 1 : 0); }
  // The cells of frame f as sent (encode of the picture), for the tests to compare the decoder's frames with.
  std::vector<uint8_t> cells_of(int f) const {
    std::vector<uint8_t> c;
    encode(_o.picture(f), *_o.mode, c);
    return c;
  }
  const hdz::Mode &mode() const { return *_o.mode; }

private:
  // One 40 MS/s sample of the signal at the transmitter's centre, before the channel.
  cf clean_sample() {
    const double p = double(_k_clean++) * _step;  // its place in the 27 (17) MS/s stream
    int64_t base = int64_t(std::floor(p));
    int ph = int(std::lround((p - double(base)) * kPhases));
    const int64_t first = base - (kTaps / 2 - 1);
    while (_in0 + int64_t(_in.size()) < first + kTaps) add_symbol();
    if (first - _in0 > 1 << 16) {  // what is behind every tap from here on
      _in.erase(_in.begin(), _in.begin() + (first - _in0));
      _in0 = first;
    }
    const cf *x = &_in[size_t(first - _in0)];
    const float *h = &_h[size_t(ph) * kTaps];
    float re = 0, im = 0;
    for (int t = 0; t < kTaps; t++) re += x[t].real() * h[t], im += x[t].imag() * h[t];
    return {re, im};
  }

  // The next symbol of the frame under way, with its prefix, onto the 27 MS/s stream.
  void add_symbol() {
    const Layout &L = layout();
    const hdz::Mode &m = *_o.mode;
    // One stream of cells, a picture after the other. A picture's begins with its frame's own picture symbols, so
    // until then the stream is still the frame before's: what its picture symbols had no room for goes in this
    // frame's first symbols.
    if (_fsym == header_end(m, _frame)) encode(_o.picture(_frame), m, _cells), _ncell = 0;
    const bool cells = carries_cells(m, _frame, _fsym, _sym, _o.late(_frame)) && !_o.header_kind(_frame, _fsym);
    std::uniform_int_distribution<unsigned> bits16(0, 15);
    std::uniform_int_distribution<int> coin(0, 1);
    cf v[N] = {};
    const int ph = pilot_phase(_sym);
    bool scattered[N] = {};
    for (int n = ph; n < 112; n += 4) {
      if (L.hole[L.comb[n]]) continue;  // carrier -4: in the empty centre, which the decoder reads its noise from
      v[L.comb[n]] = coin(_rng) ? 4.f / 3 : -4.f / 3;  // stronger than the data: the decoder finds the quarter by power
      scattered[L.comb[n]] = true;
    }
    for (int i = 0; i < 24; i++) v[hdz::PILOTS[i] + 513] = float(hdz::PILOT_SIGNS[i]);
    for (int j = 0; j < N; j++) {
      if (!L.band[j] || L.pilot[j] || scattered[j] || L.hole[j]) continue;
      // a symbol of the header's kind: its points on the axes, which the decoder tells from the picture's 16QAM by
      // how they lie and by their size
      if (!cells && L.data[j]) v[j] = axis_point(bits16(_rng));
      else v[j] = qam(bits16(_rng));
    }
    if (cells)
      for (int i = 0; i < L.n_cell[ph]; i++) {
        const int j = L.cell[ph][i];
        const unsigned c = _ncell < _cells.size() ? _cells[_ncell++] : bits16(_rng);  // past the stream's end: any
        v[j] = qam(c ^ L.gx[ph][j]);
      }
    if (_link)
      for (int k = -9; k >= -11; k--) v[k + 513] = _link->next();
    // the symbol in time: carrier K at FFT index K (an inverse FFT by the forward one, conjugated)
    cf x[N];
    int used = 0;
    for (int j = 0; j < N; j++) x[(j - 513 + N) % N] = std::conj(v[j]), used += std::norm(v[j]) > 0;
    hdz::fft1024(x);
    // one scale for every symbol, as a transmitter has: the mean power of a symbol's points (1, the scattered pilots
    // 16/9) on the carriers in use
    const float g = float(_o.level / std::sqrt(used + 28 * (16.0 / 9 - 1)));
    const size_t at = _in.size();
    _in.resize(at + T);
    for (int i = 0; i < T; i++) _in[at + i] = std::conj(x[(i + N - CP) % N]) * g;
    _sym++;
    if (++_fsym == frame_length(m, _frame)) _fsym = 0, _frame++;
  }

  Options _o;
  std::mt19937_64 _rng;
  std::optional<StatusLink> _link;  // the data link, if it sends one
  std::vector<float> _h;  // interpolator taps, (kPhases + 1) x kTaps
  double _sigma = 0, _step = 0;
  // the 27 MS/s stream from sample _in0 on: silence before its first sample, as far back as the interpolator's taps
  // reach for the first outputs
  std::vector<cf> _in = std::vector<cf>(kTaps / 2 - 1);
  int64_t _in0 = -(kTaps / 2 - 1);
  std::vector<cf> _clean;  // 40 MS/s samples of the signal made ahead (path B's lead)
  uint64_t _k = 0, _k_clean = 0;  // output samples given; clean samples made
  std::complex<double> _osc{1, 0};  // the mixer at sample _k
  std::complex<double> _dc_a = 0, _dc_b = 0;  // what each antenna's DC canceller has followed (dc_notch_hz)
  uint64_t _sym = 0;     // symbols made
  int _frame = 0, _fsym = 0;  // the frame under way, and its symbols made
  // The picture stream being sent and how much of it is: a frame's, from its first picture symbol to the next
  // frame's first symbols
  std::vector<uint8_t> _cells;
  size_t _ncell = 0;
};

}  // namespace kp::hdztx
