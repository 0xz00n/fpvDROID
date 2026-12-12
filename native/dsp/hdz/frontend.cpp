#include "frontend.h"

#include <algorithm>
#include <cassert>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <cstring>

#include "band.h"
#include "channel.h"
#include "fft.h"
#include "hdz.h"
#include "tables.h"

namespace hdz {

namespace {

using cf = std::complex<float>;
constexpr int ACQ_SYMS = 200;             // symbols cp_start averages (ofdm.symbols)
constexpr int SEARCH_SYMS = 64;           // symbols whose power lines the band up with the mask
constexpr int HOLD = 512;                 // symbols (20 ms) without pilot coherence before the lock is given up
// FrontEnd::cycle_ with nothing known: any place in the mode's cycle of long frames (mode.h)
constexpr unsigned any_cycle(const Mode &m) { return (1u << m.long_every) - 1; }
// `gap` symbols as frames of mode m: how many they are (to the nearest), and the symbols over, one for each long
// frame among them
struct Frames {
  int64_t n, longs;
};
constexpr Frames frames_in(const Mode &m, uint64_t gap) {
  const uint64_t cyc = uint64_t(m.cycle());
  const int64_t n = int64_t((gap * uint64_t(m.long_every) + cyc / 2) / cyc);
  return {n, int64_t(gap) - n * m.frame};
}
// Whether `gap` symbols are whole frames of mode m apart: m.frame each and a symbol more for about every
// m.long_every-th (now and then fewer: the VTX's frames keep its camera's time, which no fixed cycle matches, so this
// does not go by FrontEnd::cycle_) ...
constexpr bool whole_frames(const Mode &m, uint64_t gap) {
  const auto [n, longs] = frames_in(m, gap);
  return n >= 1 && longs >= 0 && longs <= n / m.long_every + 1;
}
// ... of any mode a front end of the band takes
bool whole_frames(uint64_t gap, Band band) {
  return std::any_of(std::begin(kModes), std::end(kModes),
                     [gap, band](const Mode *m) { return m->band == band && whole_frames(*m, gap); });
}
constexpr int FLY_MAX = 30;               // frames (0.5 s) started on schedule without their header being seen
constexpr int UNREAD = 8;                 // symbols in a row the equalizer cannot read before the cyclic prefix is asked ...
constexpr int UNREAD_EVERY = 64;          // ... and again every so many while that goes on
constexpr int MOVES_UNREAD = 3;           // window moves in a row the equalizer did not read after: then lock again
constexpr int GAIN_EVERY = 4;             // symbols equalized by one working-out of the channel's gains (a pilot cycle)
constexpr float BAD_SYM = 0.016f;         // constellation error (-18 dB) of a symbol that is noise: -16 dB, a good one -23
constexpr double KP = 0.1, KI = 0.0025, KF = 0.02;  // timing (proportional, integral) and carrier loop gains

constexpr int carrier(int j) { return j - 513; }  // ofdm.K
constexpr int bin(int k) { return k + 513; }
constexpr int B0 = bin(-444);  // the band's first bin ...
static_assert(bin(444) + 1 - B0 == EqIn::NB);
constexpr int MID = bin(0), END = B0 + EqIn::NB;  // ... and its halves: [B0, MID) and [MID, END) (the centre carries nothing)

// Carrier sets of ofdm.py, as bin lists / masks in ofdm.K order.
struct Layout {
  int pil[24];
  int comb[112];   // ofdm.COMB: K = 4 mod 8, |K| <= 444, ascending
  uint8_t data[N], scale[N], all_data[N], band[N];
  float scale_f[N], all_data_f[N];  // the same as 0 / 1 multipliers (the per-symbol loops vectorise)
  int occupied[N], n_occupied = 0, hole[16], n_hole = 0, n_scale = 0, n_all_data = 0;
  uint8_t gx[4][N];    // per pilot phase: the XOR pattern as stream bits (thumb.stream_bits)
  uint16_t cell[4][N]; // per pilot phase: the carriers with a data cell, from the highest down
  int n_cell[4] = {};
  Layout() {
    for (int i = 0; i < 24; i++) pil[i] = bin(PILOTS[i]);
    int n = 0;
    for (int j = 0; j < N; j++) {
      const int k = carrier(j);
      const bool is_pil = std::find(PILOTS.begin(), PILOTS.end(), k) != PILOTS.end();
      band[j] = std::abs(k) <= 444;
      if (band[j] && ((k % 8) + 8) % 8 == 4) comb[n++] = j;
      data[j] = band[j] && std::abs(k) >= 12 && !is_pil;          // ofdm.DATA
      scale[j] = data[j] && ((k % 8) + 8) % 8 != 4;                // equalize's scale set
      all_data[j] = DATA_CELL[0][j] & DATA_CELL[1][j] & DATA_CELL[2][j] & DATA_CELL[3][j];
      if (band[j] && !(k >= -8 && k <= 3)) occupied[n_occupied++] = k;
      n_scale += scale[j], n_all_data += all_data[j];
      scale_f[j] = scale[j], all_data_f[j] = all_data[j];
      if (k >= -8 && k <= 3 && k != 0) hole[n_hole++] = k;
    }
    for (int ph = 0; ph < 4; ph++)
      for (int j = N - 1; j >= 0; j--) {
        const int fi = XOR_PATTERN[ph][j] >> 2, fq = XOR_PATTERN[ph][j] & 3;  // 16QAM point: level index of I and of Q
        gx[ph][j] = uint8_t((fi >= 2) | (fq >= 2) << 1 | (fi == 0 || fi == 3) << 2 | (fq == 0 || fq == 3) << 3);
        if (DATA_CELL[ph][j] && band[j]) cell[ph][n_cell[ph]++] = uint16_t(j);
      }
  }
};
const Layout LAY;

double now() { return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count(); }

// A symbol's power as it came: over the band, of both antennas (SymbolKinds::came)
float band_power(const EqIn &in) {
  float p = 0;
  for (int j = 0; j < EqIn::NB; j++) p += std::norm(in.band[j]);
  if (in.ants == 2)
    for (int j = 0; j < EqIn::NB; j++) p += std::norm(in.band_b[j]);
  return p;
}

double wrap(double a) { return a - 2 * M_PI * std::floor((a + M_PI) / (2 * M_PI)); }

// atan2 within 1e-6 rad, an angle wrapped to +-pi, and sin / cos (for angles within +-pi) within 1e-7: polynomials
// without branches, so loops over them vectorise
inline float atan2_fast(float y, float x) {
  const float ax = std::abs(x), ay = std::abs(y), t = std::min(ax, ay) / (std::max(ax, ay) + 1e-30f), u = t * t;
  float r = t * (0.999999328f + u * (-0.333263745f + u * (0.198798722f + u * (-0.134804056f + u * (0.0837415565f + u * (-0.0368986292f + u * 0.00782548295f))))));
  r = ay > ax ? float(M_PI / 2) - r : r;
  r = x < 0 ? float(M_PI) - r : r;
  return std::copysign(r, y);
}
inline float wrap_fast(float a) { return a - float(2 * M_PI) * float(int(a * float(1 / (2 * M_PI)) + (a < 0 ? -0.5f : 0.5f))); }
inline void sincos_fast(float a, float &sn, float &cs) {  // through the half angle, where short polynomials do
  const float h = a / 2, u = h * h;
  const float sh = h * (0.999999996f + u * (-0.16666658f + u * (0.00833305062f + u * (-0.000198090464f + u * 2.60516628e-06f))));
  const float ch = 0.999999953f + u * (-0.499999051f + u * (0.0416635789f + u * (-0.00138536669f + u * 2.31531742e-05f)));
  sn = 2 * sh * ch, cs = 1 - 2 * sh * sh;
}

// (yr, yi)[i] = x[i] (re, im pairs) * (cr, ci)[i]
void turn(const float *__restrict x, const float *__restrict cr, const float *__restrict ci, float *__restrict yr, float *__restrict yi, int n) {
  for (int i = 0; i < n; i++) yr[i] = x[2 * i] * cr[i] - x[2 * i + 1] * ci[i], yi[i] = x[2 * i] * ci[i] + x[2 * i + 1] * cr[i];
}

// y[i] (re, im pairs) = (xr, xi)[i] * (cr, ci)[i]
void turn_to(const float *__restrict xr, const float *__restrict xi, const float *__restrict cr, const float *__restrict ci, float *__restrict y, int n) {
  for (int i = 0; i < n; i++) y[2 * i] = xr[i] * cr[i] - xi[i] * ci[i], y[2 * i + 1] = xr[i] * ci[i] + xi[i] * cr[i];
}

// (fr, fi)[i] += x[i] * conj(y[i]) over re, im pairs; returns the sum of |x[i]|^2
float corr_add(const float *__restrict x, const float *__restrict y, float *__restrict fr, float *__restrict fi, int n) {
  float pw = 0;
  for (int i = 0; i < n; i++) {
    const float xr = x[2 * i], xi = x[2 * i + 1], yr = y[2 * i], yi = y[2 * i + 1];
    fr[i] += xr * yr + xi * yi, fi[i] += xi * yr - xr * yi, pw += xr * xr + xi * xi;
  }
  return pw;
}

}  // namespace

FrontEnd::FrontEnd(double offset_hz, int avg_cycles, int antennas, Band band)
    : band_(band),
      fs_(msps(band_) * 1e6),
      sp_(fs_ / N),
      offset_hz_(offset_hz),
      avg_(4 * std::max(1, avg_cycles)),
      ants_(antennas == 2 ? 2 : 1),
      look_(avg_ / 2 - 1),
      rs_(offset_hz, band_),
      rs_b_(offset_hz, band_),
      rs_out_(rs_.capacity(4096)),
      rs_out_b_(ants_ == 2 ? rs_out_.size() : 0),
      // (the second antenna's buffers are empty with one antenna, and the first's are allocated in the order they
      // always were: the 4 kB buffers' places against each other show in the speed of the loops over them)
      ring_{std::vector<cf>(RING), std::vector<cf>(ants_ == 2 ? RING : 0)},
      pref_{std::vector<cf>(24), std::vector<cf>(ants_ == 2 ? 24 : 0)},
      own_(look_ + 1),
      sq_{std::vector<cf>(size_t(avg_) * 28), std::vector<cf>(ants_ == 2 ? size_t(avg_) * 28 : 0)},
      win_ph_(avg_),
      h2_sum_{std::vector<std::complex<double>>(112), std::vector<std::complex<double>>(ants_ == 2 ? 112 : 0)},
      h2_cnt_(112),
      fft_buf_(N),
      eq_(N),
      fr_(N),
      fi_(N),
      tr_{std::vector<float>(N), std::vector<float>(ants_ == 2 ? N : 0)},
      ti_{std::vector<float>(N), std::vector<float>(ants_ == 2 ? N : 0)},
      cr_(N),
      ci_(N),
      pow_bins_(N),
      kinds_(look_),
      seen_(look_ + 1, Seen{nullptr, 0}),
      vtx_mode_(band_),
      picture_(vtx_mode_.mode()),
      cells_(MAX_STREAM),
      shown_mode_(&vtx_mode_.mode()) {}

void FrontEnd::push(const int16_t *iq, size_t pairs, const FrameFn &on_frame, const int16_t *iq_b) {
  assert((iq_b != nullptr) == (ants_ == 2));
  while (pairs) {
    const size_t n = std::min<size_t>(pairs, 4096);
    const double t0 = now();
    const size_t got = rs_.process(iq, n, rs_out_.data());
    if (iq_b) rs_b_.process(iq_b, n, rs_out_b_.data()), iq_b += 2 * n;  // the same count: the same state and input length
    prof_.resample += now() - t0;
    iq += 2 * n, pairs -= n;
    push_resampled(rs_out_.data(), got, on_frame, iq_b ? rs_out_b_.data() : nullptr);
  }
}

void FrontEnd::push_resampled(const cf *y, size_t n, const FrameFn &on_frame, const cf *y_b) {
  assert((y_b != nullptr) == (ants_ == 2));
  while (n) {  // in pieces push's size, so the ring never laps what run() still needs
    const size_t m = std::min<size_t>(n, rs_out_.size());
    // (two straight copies: sample by sample with the index masked this was a fifth of the two-antenna front end)
    const size_t at = ny_ & (RING - 1), first = std::min<size_t>(m, RING - at);
    std::memcpy(static_cast<void *>(&ring_[0][at]), y, first * sizeof(cf));
    std::memcpy(static_cast<void *>(ring_[0].data()), y + first, (m - first) * sizeof(cf));
    if (y_b) {
      std::memcpy(static_cast<void *>(&ring_[1][at]), y_b, first * sizeof(cf));
      std::memcpy(static_cast<void *>(ring_[1].data()), y_b + first, (m - first) * sizeof(cf));
      y_b += m;
    }
    ny_ += m, y += m, n -= m;
    run(on_frame);
  }
}

void FrontEnd::push_sync(const cf *y, size_t n, std::vector<EqIn> &out, const cf *y_b) {
  static const FrameFn none = [](const uint8_t *, size_t, const Mode &, int, int) {};
  eq_out_ = &out;
  push_resampled(y, n, none, y_b);
  eq_out_ = nullptr;
}

void FrontEnd::run(const FrameFn &on_frame) {
  for (;;) {
    if (!locked_ && !acquire()) return;
    if (locked_) {
      track(on_frame);
      if (locked_) return;  // waiting for samples
    }
  }
}

// ofdm.cp_start: where in a symbol period the cyclic prefix starts, from `syms` symbols of samples at `a` on
// (every sample against the one N later, summed per place in the period; the prefix is the 32 places that agree).
// False when there is no such place. best_w's angle is the carrier's offset within a carrier spacing.
bool FrontEnd::cp_start(uint64_t a, int syms, int &best_i, std::complex<double> &best_w) const {
  // sample by sample in double this was one block's work 20 times over for a re-lock (a fade asks for many in a
  // row and the Quest's front end then fell behind): float sums over the ring's straight runs, symbol by symbol
  float fr[T] = {}, fi[T] = {};
  double power = 0;  // of the same symbols
  // (two antennas: one sum. Each antenna's products turn by the carrier offset alone, whatever its channel.)
  for (int x = 0; x < ants_; x++)
    for (int s = 0; s < syms; s++)
      for (int n = 0; n < T;) {
        const uint64_t i = (a + uint64_t(s) * T + n) & (RING - 1), j = (i + N) & (RING - 1);
        const int len = int(std::min<uint64_t>(T - n, RING - std::max(i, j)));
        power += corr_add(reinterpret_cast<const float *>(&ring_[x][i]), reinterpret_cast<const float *>(&ring_[x][j]), fr + n, fi + n, len);
        n += len;
      }
  power /= double(syms) * T;
  std::complex<double> f[T];
  for (int n = 0; n < T; n++) f[n] = {fr[n], fi[n]};
  std::complex<double> w = 0;
  best_w = 0, best_i = 0;
  for (int m = 0; m < CP; m++) w += f[m];
  for (int i = 0; i < T; i++) {
    if (std::abs(w) > std::abs(best_w)) best_w = w, best_i = i;
    w += f[(i + CP) % T] - f[i];
  }
  return std::abs(best_w) >= 0.5 * (CP * syms * power + 1e-30);
}

// cp_start over 200 symbols, then ofdm.symbols' whole-carrier search. True when locked.
bool FrontEnd::acquire() {
  const uint64_t need = uint64_t(ACQ_SYMS) * T + N + CP;
  if (ny_ > RING / 2 && acq_from_ < ny_ - RING / 2) acq_from_ = ny_ - RING / 2;  // stale: start from recent samples
  if (ny_ < acq_from_ + need) return false;
  const uint64_t a = acq_from_;
  std::complex<double> best_w;
  int best_i;
  if (!cp_start(a, ACQ_SYMS, best_i, best_w)) {  // no cyclic prefix: not an HDZero signal (at this offset)
    acq_from_ += uint64_t(ACQ_SYMS / 2) * T;
    return false;
  }
  const double fine = -std::arg(best_w) / (2 * M_PI) * fs_ / N;
  // power per FFT bin over SEARCH_SYMS symbols, then the whole-carrier shift that lines the occupied band and the
  // empty centre carriers up with the mask
  std::vector<double> &p = pow_bins_;
  std::fill(p.begin(), p.end(), 0.0);
  const double cfo_before = cfo_;
  cfo_ = fine, nco_at_ = double(a), nco_phase_ = 0;  // fft_symbol takes `fine` out as it does the carrier when tracking
  for (int s = 0; s < SEARCH_SYMS; s++) {
    fft_symbol(double(a + best_i + uint64_t(s) * T));
    for (int x = 0; x < ants_; x++)
      for (int n = 0; n < N; n++) p[n] += tr_[x][n] * tr_[x][n] + ti_[x][n] * ti_[x][n];
  }
  cfo_ = cfo_before;  // (a failed search leaves the status as it was)
  int best_d = 0;
  double best_score = -1e300, occ = 0, hole = 0;
  for (int d = -6; d <= 6; d++) {
    double o = 0, h = 0;
    for (int i = 0; i < LAY.n_occupied; i++) o += p[(LAY.occupied[i] + 1 + d) & (N - 1)];
    for (int i = 0; i < LAY.n_hole; i++) h += p[(LAY.hole[i] + 1 + d) & (N - 1)];
    o /= LAY.n_occupied, h /= LAY.n_hole;
    if (o - h > best_score) best_score = o - h, best_d = d, occ = o, hole = h;
  }
  if (!(hole < 0.25 * occ)) {  // no empty centre where the mask puts it: wrong offset, or not HDZero
    acq_from_ += uint64_t(ACQ_SYMS / 2) * T;
    return false;
  }
  locked_ = true;
  cfo_ = fine + best_d * sp_;
  sym_t_ = double(a + best_i);
  drift_ = 0;
  nco_at_ = double(a), nco_phase_ = 0;
  fresh_symbols();
  noise_[0] = noise_[1] = -1;  // none yet
  lock_moves_ = moves_;
  eq_event(EqIn::Lock);
  return true;
}

// What the sync side learns of the symbols from the window's place on, started afresh (a lock, a move): the continual
// pilots' reference, the pilot cycle's votes, the channel window, the count of symbols.
void FrontEnd::fresh_symbols() {
  have_ref_ = false;
  std::fill(ph_votes_, ph_votes_ + 4, 0.0f);
  bad_ = 0;
  sym_in_ = last_frame_sym_ = 0;
  seen_frames_ = frames_;
  for (int x = 0; x < ants_; x++) std::fill(h2_sum_[x].begin(), h2_sum_[x].end(), 0.0);
  std::fill(h2_cnt_.begin(), h2_cnt_.end(), 0);
}

// Missing samples moved the symbols: the cyclic prefix puts their start `move` samples from the window's (more than the
// prefix's length). Nothing else changed: the VTX's carrier and clock (cfo_, drift_), the channel and its noise are as
// they were, so the window is put onto the symbols there and what goes with its place (fresh_symbols, and on the
// equalizer's side the frames: a Moved event, as a lock's) starts again, without the 200 symbols a lock reads, which
// is where the next missing samples fell when they came every few milliseconds, and the lock then sat on the side of
// them that held more of its symbols (MEASURED: docs/development.md, "Missing samples"). Not when the equalizer could
// not read the symbols after the last MOVES_UNREAD moves (since the lock): false, and the caller locks again, so a
// prefix that noise misleads is not followed for long. (Not after the last one alone: the banks the phone loses often
// come two or three within 10 to 25 symbols, before the equalizer can say that it reads the symbols after a move.)
bool FrontEnd::move_window(int move) {
  if (moves_ - std::max(lock_moves_, moves_read_.load()) >= uint32_t(MOVES_UNREAD)) return false;
  sym_t_ = std::floor(sym_t_) + move;
  fresh_symbols();
  eq_event(EqIn::Moved, ++moves_);
  return true;
}

void FrontEnd::eq_event(EqIn::Kind k, uint32_t n) {
  if (eq_out_) {
    EqIn &e = eq_out_->emplace_back();
    e.kind = k, e.sym = n;
  } else {
    eq_apply(k, n);
  }
}

void FrontEnd::eq_apply(EqIn::Kind k, uint32_t n) {
  if (k != EqIn::Lock && in_frame_) dropped_++;  // (a move: the frame the missing samples cut)
  in_frame_ = false, special_run_ = 0, unread_ = 0;
  have_start_ = have_odd_ = rhythm_ = false, cycle_ = any_cycle(vtx_mode_.mode()), fly_ = 0;
  kinds_.reset();
  vtx_mode_.stream_broken();  // (the mode stays, and the frames against it: while a new mode is not yet settled no
                              // frame comes, so the sync side unlocks every NO_FRAME symbols)
  for (Seen &s : seen_) s.in = nullptr;
  gain_ok_ = false;
  dl_.reset();
  if (k == EqIn::Lock) signal_[0] = signal_[1] = 0;
  // the equalizer's word that it cannot read the symbols: from a lock's 100th symbol on, from a move's first; and
  // after a move, that it reads them (count_unread)
  unread_from_ = k == EqIn::Moved ? 0 : ACQ_SYMS / 2;
  eq_move_ = n, read_run_ = 0;
}

void FrontEnd::unlock() {
  eq_event(EqIn::Unlock);
  locked_ = false;
  acq_from_ = uint64_t(std::max(0.0, sym_t_));
}

// The symbol whose cyclic prefix starts at `start`, carrier removed, to (tr_, ti_) of each antenna: natural FFT
// order, before the window's phase ramp, whose slope per carrier is returned.
double FrontEnd::fft_symbol(double start) {
  const double w = start + CP - BACK;
  const uint64_t i = uint64_t(std::floor(w));
  const double frac = w - double(i);
  nco_phase_ = wrap(nco_phase_ + 2 * M_PI * cfo_ * (double(i) - nco_at_) / fs_);
  nco_at_ = double(i);
  const uint64_t at0 = i & (RING - 1);
  ramp(cr_.data(), ci_.data(), N, -nco_phase_, -2 * M_PI * cfo_ / fs_);
  for (int a = 0; a < ants_; a++) {
    const std::vector<cf> &ring = ring_[a];
    const cf *x = &ring[at0];
    if (at0 + N > RING) {  // the ring wraps inside the symbol
      std::copy(&ring[at0], ring.data() + RING, fft_buf_.data());
      std::copy(ring.data(), ring.data() + (at0 + N - RING), fft_buf_.data() + (RING - at0));
      x = fft_buf_.data();
    }
    turn(reinterpret_cast<const float *>(x), cr_.data(), ci_.data(), fr_.data(), fi_.data(), N);
    fft1024(fr_.data(), fi_.data(), tr_[a].data(), ti_[a].data());
  }
  return 2 * M_PI * (frac - BACK) / N;  // the window is `frac - BACK` samples off the prefix's end
}

// Where the cyclic prefix puts the symbols' start, by the 8 symbols before the one at sym_t_: `move` samples from the
// window's place (-T / 2 < move <= T / 2). False: they show no prefix (no signal).
bool FrontEnd::prefix_move(int &move) const {
  std::complex<double> cw;
  int at;
  if (!cp_start(uint64_t(sym_t_) - 8 * T, 8, at, cw)) return false;
  move = at <= T / 2 ? at : at - T;
  return true;
}

void FrontEnd::track(const FrameFn &on_frame) {
  while (locked_) {
    const double w = sym_t_ + CP - BACK;
    if (double(ny_) < w + N + 1) return;
    const double t0 = now();
    cf *const sq[2] = {&sq_[0][size_t(sym_in_ % avg_) * 28], ants_ == 2 ? &sq_[1][size_t(sym_in_ % avg_) * 28] : nullptr};
    if (sym_in_ >= uint64_t(avg_)) {  // the symbol leaving the window takes its pilots with it
      const int ph = win_ph_[sym_in_ % avg_];
      for (int x = 0; x < ants_; x++)
        for (int n = ph; n < 112; n += 4) h2_sum_[x][n] -= std::complex<double>(sq[x][n / 4]);
      for (int n = ph; n < 112; n += 4) h2_cnt_[n]--;
    }
    // bin j (carrier j - 513) is the FFT's (j + 512) mod N times exp(i wph (j - 512)), the window's ramp
    const double wph = fft_symbol(sym_t_);

    // common phase and timing slope from the continual pilots, against their running reference: the angle of
    // each pilot over its reference with the window's ramp added, a first slope from the steps between
    // neighbours, then a line through what is left (float and no libm: the loops vectorise)
    // (two antennas: each pilot over its own antenna's reference, the two added. Phase and timing are the same for
    // both, so the fit holds while one of them is in a fade.)
    float mg[24], phi[24];
    if (!have_ref_) {
      for (int x = 0; x < ants_; x++)
        for (int i = 0; i < 24; i++) {
          const int j = LAY.pil[i], f = (j + N / 2) & (N - 1);
          pref_[x][i] = cf(tr_[x][f], ti_[x][f]) * std::polar(1.0f, float(wph * (j - N / 2)));
        }
      have_ref_ = true;
    }
    for (int i = 0; i < 24; i++) {
      const int j = LAY.pil[i], f = (j + N / 2) & (N - 1);
      const float pr = pref_[0][i].real(), pi = pref_[0][i].imag();
      float zr = tr_[0][f] * pr + ti_[0][f] * pi, zi = ti_[0][f] * pr - tr_[0][f] * pi, pp = pr * pr + pi * pi;
      if (ants_ == 2) {
        const float qr = pref_[1][i].real(), qi = pref_[1][i].imag();
        zr += tr_[1][f] * qr + ti_[1][f] * qi, zi += ti_[1][f] * qr - tr_[1][f] * qi, pp += qr * qr + qi * qi;
      }
      mg[i] = std::sqrt(zr * zr + zi * zi) / (pp + 1e-30f);
      phi[i] = atan2_fast(zi, zr) + float(wph) * float(j - N / 2);
    }
    float num = 0;
    for (int i = 0; i < 23; i++) num += wrap_fast(phi[i + 1] - phi[i]);
    const float g0 = num / float(PILOTS[23] - PILOTS[0]);
    float sre = 0, sim = 0, mag = 0;
    for (int i = 0; i < 24; i++) {
      float sn, cs;
      phi[i] = wrap_fast(phi[i] - g0 * float(PILOTS[i]));
      sincos_fast(phi[i], sn, cs);
      sre += mg[i] * cs, sim += mg[i] * sn, mag += mg[i];
    }
    const float c0 = atan2_fast(sim, sre), coherence = std::sqrt(sre * sre + sim * sim) / (mag + 1e-30f);
    float sk = 0, sa = 0, skk = 0, ska = 0;
    for (int i = 0; i < 24; i++) {
      const float k = PILOTS[i], an = wrap_fast(phi[i] - c0);
      sk += k, sa += an, skk += k * k, ska += k * an;
    }
    const float g1 = (24 * ska - sk * sa) / (24 * skk - sk * sk), c1 = (sa - g1 * sk) / 24;
    const double c = double(c0) + c1, g = double(g0) + g1;
    // The pilots lose coherence with their running reference in two ways. In flight the channel changes faster than
    // the reference follows, or fades (3 to 4 times a second on a Quest; unlocking there cost the frame, 200 symbols
    // of re-lock and the next frame): the symbols still sit where the window is, so the loops hold and the symbols
    // go on to the equalizer. Or samples went missing and the window is off the symbols: the window onto them again
    // at once. The cyclic prefix tells which, whatever the channel: after 8 such symbols, and every 64 while it cannot
    // (no signal), where it puts the symbols' start. HOLD symbols without an answer is a lost signal.
    // The pilots do not show every window that is off the symbols. They are the same every symbol, on carriers that
    // are multiples of 4 (all but four of them of 8): a window 256 or 512 samples from a symbol's, the one before or
    // the one after, finds each turned by whole turns, and against the reference from before the samples went missing
    // they look coherent enough (MEASURED on the synthetic transmitter: 0.78 at 256, 0.55 at 512; a window 128 off at
    // times), so 8 in a row under the line come by chance, if at all. And a reference taken with the window off (a
    // lock found across missing samples) holds wherever the window is. What the equalizer gets then lies as neither
    // kind of symbol (count_unread), and when it says so the cyclic prefix is asked as well: as the window is now,
    // since the equalizer's word comes half a channel window late, and under push_sync a queue's length. Not in a
    // lock's or a move's first 8 symbols: the 8 the prefix is read from would reach back before it, and a word then is
    // about the window before.
    // The symbols elsewhere (by more than 8 samples; when only the equalizer asked, by more than the prefix's own
    // length: nearer, the timing loop and the equalizer take it): the window onto them there (move_window, else a new
    // lock). In place, when the pilots asked: the next symbol's pilots are the reference (bad_ stays: no carrier step
    // from it). No prefix: nothing changes. A picture the equalizer can read is never asked about.
    const bool good = coherence >= 0.5f, was_good = bad_ == 0;
    bad_ = good ? 0 : bad_ + 1;
    const uint32_t asks = prefix_asks_;
    const bool pilots_ask = bad_ >= 8 && bad_ % 64 == 8, eq_asks = asks != asks_seen_ && sym_in_ >= 8;
    asks_seen_ = asks;
    int move;
    if ((pilots_ask || eq_asks) && prefix_move(move)) {
      if (std::abs(move) > (pilots_ask ? 8 : CP)) {  // the symbols start somewhere else
        if (move_window(move)) continue;
        unlock();
        return;
      }
      if (pilots_ask) have_ref_ = false;  // in place
    }
    if (bad_ >= HOLD) {
      unlock();
      return;
    }
    // the band, with the ramp and exp(-i (c + g K)) in one turn: exp(i (A + B j)). Straight into the equalizer's
    // EqIn; e, ex[antenna]: the same, bin j at [j - B0] (a pointer B0 before the band would be outside the array)
    EqIn &in = eq_out_ ? eq_out_->emplace_back() : own_[sym_in_ % own_.size()];
    in.kind = EqIn::Symbol, in.sym = sym_in_, in.ants = uint8_t(ants_);
    cf *const e = in.band;
    cf *const ex[2] = {e, ants_ == 2 ? in.band_b : nullptr};
    {
      const int b0 = bin(-444), nb = bin(444) + 1 - b0, lo = N / 2 - b0;  // lo bins below the FFT's middle
      const double B = wph - g, A = -wph * (N / 2) - c - g * carrier(0);
      ramp(cr_.data(), ci_.data(), nb, A + B * b0, B);
      for (int x = 0; x < ants_; x++) {
        float *o = reinterpret_cast<float *>(ex[x]);  // (b0 is B0)
        turn_to(&tr_[x][N - lo], &ti_[x][N - lo], cr_.data(), ci_.data(), o, lo);
        turn_to(tr_[x].data(), ti_[x].data(), &cr_[lo], &ci_[lo], o + 2 * lo, nb - lo);
      }
    }
    if (good)
      for (int x = 0; x < ants_; x++)
        for (int i = 0; i < 24; i++) pref_[x][i] += (ex[x][LAY.pil[i] - B0] - pref_[x][i]) * (1.0f / 64);
    // what each antenna's noise is, from the carriers that carry nothing: for the status, and with two antennas the
    // equalizer's weights
    for (int x = 0; x < ants_; x++) {
      float pw = 0;
      for (int i = 0; i < LAY.n_hole; i++) pw += std::norm(ex[x][bin(LAY.hole[i]) - B0]);
      pw /= float(LAY.n_hole);
      noise_[x] = noise_[x] < 0 ? pw : noise_[x] + (pw - noise_[x]) * (1.0f / 64);
    }

    // the transmitter's centre sits one carrier above ours (ofdm.K), so the pilots turn by 2 pi x (window advance)
    // / N per symbol even with the carrier exact: only what is left over is a carrier error
    if (sym_in_ > 0 && good && was_good) cfo_ += KF * wrap(c - last_c_ - 2 * M_PI * (w - last_w_) / N) / (2 * M_PI) * fs_ / T;
    if (good) last_c_ = c, last_w_ = w;

    // window timing loop: slope g = 2 pi delta / N, the window is delta samples late
    const double delta = good ? g * N / (2 * M_PI) : 0;
    drift_ -= KI * delta;  // late = the symbols come sooner than we predict
    sym_t_ += T + drift_ - KP * delta;
    // ofdm.pilot_phase (the quarter of the comb whose median power is largest), as a vote only: the scattered
    // pilots step one quarter down the comb every symbol, so the phase follows that cycle and the votes pick its
    // offset (a single symbol's median can be wrong where ofdm.py's is taken as it comes)
    // (asked of every symbol for the first 64 after a lock, then of one in 8: the offset only moves when the
    // symbols' place does, and that unlocks)
    const bool ask = sym_in_ < 64 || sym_in_ % 8 == 0;
    int meas = 0;
    float best = -1;
    for (int b = 0; ask && b < 4; b++) {
      float pw[28], med = 0;  // the two middle values' sum, found by rank (counting vectorises, a sort does not)
      for (int n = 0; n < 28; n++) pw[n] = std::norm(e[LAY.comb[b + 4 * n] - B0]);
      if (ants_ == 2)
        for (int n = 0; n < 28; n++) pw[n] += std::norm(ex[1][LAY.comb[b + 4 * n] - B0]);
      for (int i = 0; i < 28; i++) {
        int rank = 0;
        for (int j = 0; j < 28; j++) rank += pw[j] < pw[i];  // (equal powers: the median may be off; it is only a vote)
        med += (rank == 13 || rank == 14) ? pw[i] : 0.0f;
      }
      if (med > best) best = med, meas = b;
    }
    const int off = int((meas + sym_in_) % 4);  // phase = (offset - symbol) mod 4
    if (good && ask)
      for (int o = 0; o < 4; o++) ph_votes_[o] = ph_votes_[o] * 0.98f + (o == off);
    const int best_off = int(std::max_element(ph_votes_, ph_votes_ + 4) - ph_votes_);
    const int ph = int(((best_off - int(sym_in_ % 4)) % 4 + 4) % 4);
    win_ph_[sym_in_ % avg_] = uint8_t(ph);
    for (int x = 0; x < ants_; x++)
      for (int n = ph; n < 112; n += 4) h2_sum_[x][n] += std::complex<double>(sq[x][n / 4] = ex[x][LAY.comb[n] - B0] * ex[x][LAY.comb[n] - B0]);
    for (int n = ph; n < 112; n += 4) h2_cnt_[n]++;
    sym_in_++;
    // the window holds symbols sym_in_ - avg_ .. sym_in_ - 1: the equalizer takes the one at its centre, with these
    uint64_t out = 0;  // symbols given to the equalizer since lock
    if (sym_in_ > uint64_t(look_)) {
      out = sym_in_ - look_;
      in.ph = win_ph_[(out - 1) % avg_];
      in.dc = float(-carrier_hz() / sp_);
      for (int n = 0; n < 112; n++) in.h2r[n] = float(h2_sum_[0][n].real()), in.h2i[n] = float(h2_sum_[0][n].imag()), in.cnt[n] = float(h2_cnt_[n]);
      if (ants_ == 2) {
        for (int n = 0; n < 112; n++) in.h2r_b[n] = float(h2_sum_[1][n].real()), in.h2i_b[n] = float(h2_sum_[1][n].imag());
        in.noise[0] = noise_[0], in.noise[1] = noise_[1];
      }
    }
    prof_.sync_fft += now() - t0;
    if (!eq_out_) equalize_in(in, on_frame);
    // locked but no picture for 0.5 s: a lock taken across gaps in the samples can settle with the window off the
    // symbols while the continual pilots (the same every symbol) still look coherent; start over (since the equalizer
    // asks for the cyclic prefix, above, such a lock goes within some symbols: this is for what that does not find)
    // (by the frame count, which the equalizer may bump from another thread, a queue's length late)
    if (const uint64_t f = frames_; f != seen_frames_) seen_frames_ = f, last_frame_sym_ = out ? out - 1 : 0;
    if (out > last_frame_sym_ + NO_FRAME) {
      unlock();
      return;
    }
  }
}

void FrontEnd::equalize(std::vector<EqIn> &&batch, const FrameFn &on_frame, std::vector<std::vector<EqIn>> &done) {
  held_.push_back(std::move(batch));
  for (const EqIn &in : held_.back()) equalize_in(in, on_frame);
  // the next symbol's partner is among the last look_ entries: the batches before those are done with
  size_t n = 0, keep = held_.size();
  while (keep > 0 && n < size_t(look_)) n += held_[--keep].size();
  for (; keep > 0; keep--) done.push_back(std::move(held_.front())), held_.pop_front();
}

// One EqIn: its band is noted for later, and the symbol look_ before it equalized with the sums it brings, counted
// if it cannot be read (count_unread), then put to the frames.
void FrontEnd::equalize_in(const EqIn &in, const FrameFn &on_frame) {
  if (in.kind != EqIn::Symbol) return eq_apply(in.kind, uint32_t(in.sym));
  seen_[in.sym % seen_.size()] = {&in, in.sym};
  kinds_.came(in.sym, band_power(in));
  if (in.sym < uint64_t(look_)) return;
  const uint64_t s = in.sym - look_;
  const Seen &then = seen_[s % seen_.size()];
  if (!then.in || then.sym != s) return;  // its band was lost on the way (equalize_gap)
  const SecondIn sec{then.in->band_b, in.h2r_b, in.h2i_b, in.noise};
  const double t0 = now();
  const Equalized e = equalize_symbol(s, then.in->band, in.h2r, in.h2i, in.cnt, in.ants == 2 ? &sec : nullptr, in.dc);
  count_unread(s, e.shares);
  const Rows rows = frame_symbol(s, in.ph, e);
  prof_.equalize += now() - t0;
  if (told_by_status() || rows.from == rows.to) return;
  // a strip, or the frame whole (its last rows): given on, unless the VTX itself says it is in a mode the decoder does
  // not take
  const Mode &m = vtx_mode_.mode();
  const size_t from = rows.from * m.row_cells(), to = std::min(n_cells_, rows.to * m.row_cells());
  if (!undecoded_mode(dl_.osd())) on_frame(cells_.data() + from, to - from, m, rows.from, rows.to);
  else if (rows.to == m.rows) frames_held_++;
}

// Begins the frame that starts 15 symbols before s, if one does: s ends its header (ofdm.frame_starts: a run of 13
// QPSK-like symbols, the frame starts 3 before it), or no header shows and a frame is due there on schedule.
// A fade, or an input too strong, can take a header and leave the picture symbols after it. The frames come m.frame
// symbols apart and every m.long_every-th one more (m: the mode). cycle_ holds the places in that cycle the current
// frame can still have (a bit each; the long gap follows the last place): every header seen strikes those that do
// not fit the symbols since the last start. With one place left the next frame is started on schedule when its
// header does not show: for FLY_MAX frames in a row at most, and only while the last frame read said the mode
// (VtxMode::agreed).
void FrontEnd::start_frame(uint64_t s, bool picture) {
  special_run_ = picture ? 0 : special_run_ + 1;
  const Mode &m = vtx_mode_.mode();
  const int le = m.long_every, cyc = m.cycle();
  // where the frame would start, and how long after the last one's start (0: there was none since the lock)
  const uint64_t start = s - 15, gap = have_start_ ? start - frame_start_ : 0;
  bool seen = special_run_ == 13 && s >= 15 && !(have_start_ && gap < uint64_t(HEADER_SPAN));
  // A header where no frame can begin is noise's (a fade's end, samples that were zeros: kepyur MEASURED 125 such in 4 s
  // of a phone's recording, each a frame cut short and a frame of noise begun). Once the frames' rhythm is known
  // (rhythm_), such a header begins nothing, unless the header before it was such a one too and this one is whole
  // frames after that one: the frames have moved. Whole frames of any mode: a VTX set to another mode has its headers
  // off the old mode's rhythm. (A frame started on schedule a symbol before its header shows was started a symbol
  // early: the header has it.)
  const bool fits = whole_frames(gap, band_);
  bool moved = false;
  if (seen && rhythm_ && !fits && gap < 64 * uint64_t(cyc) && !(frame_sched_ && gap == 1)) {
    seen = moved = have_odd_ && whole_frames(start - odd_start_, band_);
    have_odd_ = true, odd_start_ = start;
  }
  const bool known = (cycle_ & (cycle_ - 1)) == 0;
  const bool due = !seen && known && vtx_mode_.agreed() && fly_ < FLY_MAX &&
                   s == frame_start_ + m.frame + (cycle_ == 1u << (le - 1)) + 15;
  if (!seen && !due) return;
  if (vtx_mode_.frame_begins(seen, gap)) {  // the VTX's mode is another now, and this frame the first laid out by it
    mode_changed();
  } else {
    const auto [n, longs] = frames_in(m, gap);  // frames, long gaps passed
    unsigned next = 0;
    for (int c = 0; c < le; c++)
      if ((cycle_ >> c & 1) && (c + n) / le == longs) next |= 1u << (c + n) % le;
    cycle_ = have_start_ && gap < 64 * uint64_t(cyc) && next ? next : any_cycle(m);
  }
  have_odd_ = false;
  if (!due) rhythm_ = fits || moved;
  fly_ = due ? fly_ + 1 : 0;
  frame_sched_ = due, frame_syms_ = frame_bad_ = frame_noise_ = 0;
  picture_.frame_begins();
  if (in_frame_) dropped_++;
  in_frame_ = true, have_start_ = true;
  frame_start_ = start;
  n_cells_ = 0;
  row_out_ = strip_syms_ = strip_noise_ = 0;
}

// The VTX's status packets name its mode (told_mode): the frames go by it from the first two in a row on, and a frame
// under way laid out by another mode goes. True when they changed the mode. (Looked at once a packet.)
bool FrontEnd::told_by_status() {
  const Osd &o = dl_.osd();
  if (o.packets == told_packets_) return false;
  told_packets_ = o.packets;
  const Mode *t = told_mode(o, band_);
  if (!t || !vtx_mode_.told(*t)) return false;
  if (in_frame_) in_frame_ = false, dropped_++;
  mode_changed();
  return true;
}

// The frames go by vtx_mode_'s mode from now on (its frames voted it in, or the VTX's status said it): where in its
// cycle of long frames the next one is, is not known, and where its pictures begin is its own.
void FrontEnd::mode_changed() {
  const Mode &m = vtx_mode_.mode();
  cycle_ = any_cycle(m), shown_mode_ = &m;
  picture_.mode(m);
}

FrontEnd::Equalized FrontEnd::equalize_symbol(uint64_t s, const cf *band, const float *h2r, const float *h2i, const float *cnt, const SecondIn *sec, float dc) {
  // the channel's gains once per pilot cycle (GAIN_EVERY): the window's sums gain and lose one pilot in 8 per comb
  // carrier over a cycle, and working the gains out was over half the equalizer's time
  const bool fresh = !gain_ok_ || s % GAIN_EVERY == 0;
  gain_ok_ = true;
  float *const amp = gain_[0].amp, *const ur = gain_[0].ur, *const ui = gain_[0].ui, *const g_re = gain_[0].g_re, *const g_im = gain_[0].g_im;
  const int b0 = B0, nb = EqIn::NB;  // the band: 889 carriers, 8 per gap and the last alone
  const int mid = MID, end = END;    // its halves
  const int dl_n = (-12 + 444) / 8;  // the comb carrier next to the data link's cells (below)
  cf dl[3];                          // those cells, equalized but for the scale
  const float *z = reinterpret_cast<const float *>(eq_.data());
  float pw = 0;
  if (!sec) {
    if (fresh) channel_gain(h2r, h2i, cnt, dc, band_, amp, ur, ui, g_re, g_im, nullptr);
    const float *x = reinterpret_cast<const float *>(band), *sf = &LAY.scale_f[b0];
    float *o = reinterpret_cast<float *>(&eq_[b0]);
    for (int j = 0; j < nb; j++) {
      const float a = x[2 * j], b = x[2 * j + 1], re = a * g_re[j] - b * g_im[j], im = a * g_im[j] + b * g_re[j];
      o[2 * j] = re, o[2 * j + 1] = im;
      pw += sf[j] * (re * re + im * im);
    }
    const cf h = cf(ur[dl_n], -ui[dl_n]) / (amp[dl_n] + 1e-30f);
    for (int i = 0; i < 3; i++) dl[i] = band[bin(-9 - i) - b0] * h;
  } else {
    // Two antennas: each equalized by its own channel, then the two averaged carrier by carrier, each weighted by
    // its signal over its noise there (|h|^2 / noise: maximal-ratio combining). Either channel comes from squared
    // pilots, so its sign is its own: the second antenna's sign against the first, per band half, is the one that
    // makes the two equalized halves agree (the data is the same in both).
    float *const amp2 = gain_[1].amp, *const ur2 = gain_[1].ur, *const ui2 = gain_[1].ui, *const g2_re = gain_[1].g_re, *const g2_im = gain_[1].g_im;
    float *const a2[2] = {gain_[0].a2, gain_[1].a2};
    if (fresh) {
      channel_gain(h2r, h2i, cnt, dc, band_, amp, ur, ui, g_re, g_im, a2[0]);
      channel_gain(sec->h2r, sec->h2i, cnt, dc, band_, amp2, ur2, ui2, g2_re, g2_im, a2[1]);
    }
    // an antenna without noise (a dead input: all zeros) has no signal either and its weight is 0 x a large number
    const float n0 = sec->noise[0], n1 = sec->noise[1], big = 1e9f / (std::max(n0, n1) + 1e-30f);
    const float w0 = n0 > 0 ? std::min(1 / n0, big) : big, w1 = n1 > 0 ? std::min(1 / n1, big) : big;
    float z0r[896], z0i[896], z1r[896], z1i[896], q0[896], q1[896];
    const float *x0 = reinterpret_cast<const float *>(band), *x1 = reinterpret_cast<const float *>(sec->band), *sf = &LAY.scale_f[b0];
    float agree[2] = {0, 0};
    for (int half = 0; half < 2; half++) {
      float c = 0;
      for (int j = half ? mid - b0 : 0; j < (half ? nb : mid - b0); j++) {
        const float ar = x0[2 * j], ai = x0[2 * j + 1], br = x1[2 * j], bi = x1[2 * j + 1];
        z0r[j] = ar * g_re[j] - ai * g_im[j], z0i[j] = ar * g_im[j] + ai * g_re[j];
        z1r[j] = br * g2_re[j] - bi * g2_im[j], z1i[j] = br * g2_im[j] + bi * g2_re[j];
        q0[j] = a2[0][j] * w0, q1[j] = a2[1][j] * w1;
        c += (z0r[j] * z1r[j] + z0i[j] * z1i[j]) * q0[j] * q1[j];
      }
      agree[half] = c < 0 ? -1.0f : 1.0f;
    }
    float *o = reinterpret_cast<float *>(&eq_[b0]);
    for (int half = 0; half < 2; half++) {
      const float sg = agree[half];
      for (int j = half ? mid - b0 : 0; j < (half ? nb : mid - b0); j++) {
        const float k0 = q0[j], k1 = q1[j] * sg, inv = 1 / (q0[j] + q1[j] + 1e-30f);
        const float re = (k0 * z0r[j] + k1 * z1r[j]) * inv, im = (k0 * z0i[j] + k1 * z1i[j]) * inv;
        o[2 * j] = re, o[2 * j + 1] = im;
        pw += sf[j] * (re * re + im * im);
      }
    }
    const float k0 = amp[dl_n] * amp[dl_n] * w0, k1 = amp2[dl_n] * amp2[dl_n] * w1 * agree[0], inv = 1 / (std::abs(k0) + std::abs(k1) + 1e-30f);
    const cf h0 = cf(ur[dl_n], -ui[dl_n]) * (k0 * inv / (amp[dl_n] + 1e-30f)), h1 = cf(ur2[dl_n], -ui2[dl_n]) * (k1 * inv / (amp2[dl_n] + 1e-30f));
    for (int i = 0; i < 3; i++) dl[i] = band[bin(-9 - i) - b0] * h0 + sec->band[bin(-9 - i) - b0] * h1;
  }
  if (fresh)  // each antenna's signal for the status: its channel's mean power over the comb carriers
    for (int x = 0; x < (sec ? 2 : 1); x++) {
      float p = 0;
      for (int n = 0; n < 112; n++) p += gain_[x].amp[n] * gain_[x].amp[n];
      p /= 112;
      const float m = signal_[x];
      signal_[x] = m <= 0 ? p : m + (p - m) * (1.0f / 64);
    }
  pw /= LAY.n_scale;
  pow_avg_ = s == 0 ? pw : pow_avg_ + (pw - pow_avg_) / 64;
  // the scale, and the 180 degrees by the continual pilots' signs, below and above the centre: its sign per half
  float sc[2];
  for (int half = 0; half < 2; half++) {
    int vote = 0;
    for (int i = half * 12; i < half * 12 + 12; i++) vote += PILOT_SIGNS[i] * (eq_[LAY.pil[i]].real() > 0 ? 1 : -1);
    sc[half] = float((vote < 0 ? -1 : 1) / std::sqrt(pow_avg_));
  }
  {
    // the data link's cells, carriers -9, -10, -11: by the channel of the comb carrier next to them, -12 (the one
    // after it, -4, is in the empty centre, so the gains interpolated towards it above are no use here)
    const cf c[3] = {dl[0] * sc[0], dl[1] * sc[0], dl[2] * sc[0]};
    dl_.push(c);
  }
  // per symbol: inner-point share over the cells every phase carries (picture_symbols; ofdm.frame_starts' own
  // measure, the low-amplitude share, says the same less clearly in noise), error to the nearest point (the status's
  // evm)
  // (no branches, so it vectorises: the counts add the mask's 0 or 1 where a test holds, which a compiler makes a
  // select, where a test's bool times the mask was a chain of narrowing, widening and converting each time; the counts
  // are exact in any order. The error to the nearest level +-0.447 or +-0.894 is |x| minus the level of |x|, the same
  // square as the signed form)
  // and how the cells lie (SymbolKinds::Shares::axes: within 22.5 degrees of an axis, where z^4 is over the real axis,
  // the smaller of |re| and |im| is under tan 22.5 x the larger), and the share on the inner points by the symbol's
  // own power (both from |re| and |im| as the error has them)
  float innerf = 0, err = 0, axesf = 0, ownf = 0;
  const float t_own = 0.67f * std::sqrt(float(pw / pow_avg_));
  for (int half = 0; half < 2; half++) {
    const float k = sc[half];
    for (int j = half ? mid : b0; j < (half ? end : mid); j++) {
      const float re = z[2 * j] * k, im = z[2 * j + 1] * k;
      const float m = LAY.all_data_f[j];
      innerf += ((re > -0.67f) & (re <= 0.67f) & (im > -0.67f) & (im <= 0.67f)) ? m : 0.0f;  // level 1 or 2
      const float ar = std::abs(re), ai = std::abs(im), hi = std::max(ar, ai), lo = std::min(ar, ai);
      axesf += lo < 0.41421356f * hi ? m : 0.0f;
      ownf += hi <= t_own ? m : 0.0f;
      const float er = ar - (ar > 0.67f ? 0.894f : 0.447f), ei = ai - (ai > 0.67f ? 0.894f : 0.447f);
      err += m * (er * er + ei * ei);
    }
  }
  const float n = float(LAY.n_all_data);
  return {{sc[0], sc[1]}, err, {innerf / n, ownf / n, 2 * axesf / n - 1}};
}

// Symbols the equalizer cannot read, one after the other (their cells lie as neither kind's): the signal is gone, or
// the sync side's window is off the symbols where the pilots do not show it. After UNREAD of them, and every
// UNREAD_EVERY while that goes on, it asks the sync side to ask the cyclic prefix which (track). Not of a lock's first
// symbols: a lock is found where most of acquire()'s symbols are, so when samples went missing early among them those
// before the break are off and those after it in place, and locking again there finds the same place again (MEASURED
// on the phone's recordings of 2026-12-06, a bank lost every 12 ms: counted from the lock's first symbol, 22 % more
// locks for 0.3 % more whole frames). After a move (move_window) from its first: its window was put by 8 symbols after
// the break, and when it is off, the sooner the sync side locks again the better. And after a move, 8 symbols it can
// read in a row are its word that the move was right.
void FrontEnd::count_unread(uint64_t s, const SymbolKinds::Shares &c) {
  const bool unread = SymbolKinds::neither(c);
  unread_ = s >= unread_from_ && unread ? unread_ + 1 : 0;
  if (unread_ % UNREAD_EVERY == UNREAD) prefix_asks_++;
  if (eq_move_ && (read_run_ = unread ? 0 : read_run_ + 1) == UNREAD) moves_read_ = eq_move_, eq_move_ = 0;
}

FrontEnd::Rows FrontEnd::frame_symbol(uint64_t s, int ph, const Equalized &e) {
  const int na = LAY.n_all_data;
  const bool picture = kinds_.picture(s, e.shares);
  if (picture) {  // the picture symbols' constellation error (ofdm.py's, of the symbols with inner-ring points)
    const double err = double(e.err) / na, a = evm_acc_;
    evm_acc_ = a >= 0 ? a + (err - a) / 256 : err;
  }

  // frames: each from its header (start_frame), then the picture symbols' cells, thumb.picture_symbols /
  // stream_bits, on into the next frame's picture symbols before its header (mode.h TAIL_END)
  start_frame(s, picture);
  // A frame whose header was seen says its mode by its symbol 26 or 50 (mode.h): one that says another mode than the
  // VTX's is given up there
  if (in_frame_ && !frame_sched_ && !vtx_mode_.symbol(int(s - frame_start_), picture)) in_frame_ = false, dropped_++;
  const Mode &m = vtx_mode_.mode();
  if (!in_frame_ || s < frame_start_ + m.picture_from) return {};
  const bool noise = SymbolKinds::noise_alone(e.shares.inner);
  frame_syms_++, frame_bad_ += e.err > BAD_SYM * na, frame_noise_ += noise;
  strip_syms_++, strip_noise_ += noise;
  picture_.symbol(int(s - frame_start_), picture, !frame_sched_);  // whether its picture has begun, and where
  // Cells from a picture symbol (SymbolKinds::picture_cells: by how its cells lie, else by the line), and from one a
  // fade has pushed under the line (SymbolKinds::faded_picture): that only inside the frame's own picture once it has
  // begun, where the symbols around it are picture symbols (720p60's symbols 17 and 18 are of the header's kind, and
  // the next frame's 0 and 1). Neither before the symbol the mode's pictures are taken from (PictureStart: noise can
  // take the header's last symbols for picture; those from that one on stay open to it in a frame whose picture
  // begins later).
  const bool inside = picture_.begun() && s + 2 < frame_start_ + m.frame;
  if (s >= frame_start_ + picture_.from() && kinds_.picture_cells(s, e.shares, inside))
    take_cells(ph, e.scale);
  // The frame is whole when its stream is, normally in the next frame's symbol TAIL_END (in a long frame's next
  // frame one later). One whose cells a fade cut short goes when that later one is past (after a frame that is not
  // long it is the next header's, which carries no cells), the rest of its stream zero.
  if (n_cells_ < m.stream() && s != frame_start_ + m.frame + TAIL_END + 1) {
    // Strips (set_strips): the rows whose cells are all here, once there are enough of them and the frame has said its
    // mode (one that says another is given up there; one started without a header says none: whether that one is a
    // picture is known at its end only). A strip whose symbols were mostly noise alone is passed over: the picture
    // before stays in its rows (kepyur's, 66ecb98).
    const int rows = int(n_cells_ / m.row_cells());
    if (strip_rows_ <= 0 || !vtx_mode_.frame_said() || rows - row_out_ < strip_rows_) return {};
    const bool passed_over = 2 * strip_noise_ > strip_syms_;
    strip_syms_ = strip_noise_ = 0;
    const int from = std::exchange(row_out_, rows);
    return passed_over ? Rows{} : Rows{from, rows};
  }
  in_frame_ = false;
  // started without a header and mostly noise (an input too strong gives whole frames of it), or noise alone with a
  // header (the signal went after it): the last picture stays instead
  if ((frame_sched_ && 2 * frame_bad_ > frame_syms_) || 2 * frame_noise_ > frame_syms_) {
    dropped_++;
    return {};
  }
  frames_++;
  return {row_out_, m.rows};
}

// The symbol in eq_ is a picture symbol: its cells onto the frame's. Decisions (ofdm.decide) as the four stream bits
// of thumb.stream_bits, XORed with the pattern, for every carrier (no branches: vectorises); then this pilot phase's
// data cells of them, from the highest carrier down.
void FrontEnd::take_cells(int ph, const float *scale) {
  const float *z = reinterpret_cast<const float *>(eq_.data());
  uint8_t c[N];
  const uint8_t *gx = LAY.gx[ph];
  for (int half = 0; half < 2; half++) {
    const float k = scale[half];
    for (int j = half ? MID : B0; j < (half ? END : MID); j++) {
      const float re = z[2 * j] * k, im = z[2 * j + 1] * k;
      c[j] = uint8_t((re > 0) | (im > 0) << 1 | ((re <= -0.67f) | (re > 0.67f)) << 2 | ((im <= -0.67f) | (im > 0.67f)) << 3) ^ gx[j];
    }
  }
  const uint16_t *at = LAY.cell[ph];
  const size_t n = std::min<size_t>(LAY.n_cell[ph], vtx_mode_.mode().stream() - n_cells_);
  for (size_t i = 0; i < n; i++) cells_[n_cells_ + i] = c[at[i]];
  n_cells_ += n;
}

Status FrontEnd::status() const {
  const double evm = evm_acc_;
  Status st{locked_, carrier_hz(), drift_ / T * 1e6, evm >= 0 ? 10 * std::log10(evm) : 0.0,
            frames_, dropped_, frames_held_, {}, ants_, shown_mode_};
  for (int x = 0; x < ants_; x++) {
    const float sg = signal_[x], n = noise_[x];
    st.ant_snr_db[x] = locked_ && sg > 0 && n > 0 ? 10 * std::log10(sg / n) : 0.0f;
  }
  return st;
}

}  // namespace hdz
