// Front end: 40 MS/s IQ samples -> the picture stream of each video frame. Streaming port of spike/ofdm.py and
// thumb.picture_symbols / stream_bits.
#pragma once
#include <atomic>
#include <complex>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <functional>
#include <vector>

#include "datalink.h"
#include "doubt.h"
#include "mode.h"
#include "resample.h"
#include "symbol_kind.h"

namespace hdz {

struct Status {
  bool locked;
  double carrier_hz;  // relative to the tuned centre
  double clock_ppm;   // the VTX's sample clock against ours
  double evm_db;      // constellation error, as ofdm.py prints it
  uint64_t frames, dropped;  // whole frames; frames begun and lost
  uint64_t held;  // of `frames`, those not given: the VTX said it was in a mode the decoder does not take (mode.h)
  float ant_snr_db[2];  // per antenna: channel power over the noise on the empty carriers (0: none yet, or unlocked)
  int ants;             // 1 or 2: how many of ant_snr_db are set
  const Mode *mode = &k720p60;  // the VTX's mode, as its frames settled it (VtxMode; never null)
};

// Seconds spent per stage (hdz_replay --bench). The front end's are of push and push_resampled; one fed by push_sync
// and equalize, as the radio's two threads feed it, counts none: reading the clock twice a symbol on either side was
// 3 to 5 % of each thread on an LG G7.
struct Profile {
  double resample = 0, sync_fft = 0, equalize = 0, blocks = 0, colour = 0;
};

// What the equalizer takes per symbol (FrontEnd::push_sync -> FrontEnd::equalize): the band of symbol `sym`, as the
// sync side wrote it, and for the symbol half a channel window before it, which is the one equalized now (its band
// is in the EqIn made for it then): the scattered pilots' sums over the window around it, its pilot phase. Or a
// lock / unlock, in order with the symbols; or the window moved onto the symbols again after missing samples (`sym`:
// the how-manyth time, FrontEnd::move_window).
// With two antennas the second one's band and sums as well (the fields after `band`; unset with one).
struct EqIn {
  enum Kind : uint8_t { Symbol, Lock, Unlock, Moved };
  static constexpr int NB = 889, NC = 112;  // carriers -444 .. 444, comb carriers
  Kind kind;
  uint8_t ph;
  uint64_t sym;  // which symbol since the lock `band` is of
  float h2r[NC], h2i[NC], cnt[NC];
  union { std::complex<float> band[NB]; };  // (a union: EqIn())
  uint8_t ants;    // 1 or 2 (Symbol only)
  float dc;        // the samples' 0 Hz (the adapter's DC) as a carrier of the band, by the tuning and the carrier loop
  float noise[2];  // per antenna: power on the empty centre carriers, a running mean
  float h2r_b[NC], h2i_b[NC];
  union { std::complex<float> band_b[NB]; };
  // Nothing set: 8.5 kB (17 kB with two antennas), 25 600 a second. The bands are each a union's member because an
  // array of std::complex is zeroed when it is made (its constructor's), and a union's member is not made at all: as
  // plain members they were 14 kB of zeros for every symbol the sync side made, 3 to 6 % of its thread on an LG G7.
  EqIn() {}
};

class FrontEnd {
 public:
  // A frame's picture rows row0 <= r < row1 (8 lines each, mode.rows in all), new and final: their cells, from row0's
  // first (mode.row_cells() a row; fewer than the rows have only where a fade cut the frame's stream short, at its
  // end). A whole frame at once (rows 0 to mode.rows: its picture stream), or in strips (set_strips).
  using FrameFn = std::function<void(const uint8_t *cells, size_t n_cells, const Mode &mode, int row0, int row1)>;
  // offset_hz: where the carrier sits in the input; avg_cycles: scattered-pilot cycles (4 symbols each) the
  // channel estimate averages, centred on the symbol it equalizes. antennas: 1, or 2 for the adapter's two paths
  // combined carrier by carrier (every push then takes the second antenna's samples too, as AntennaPrep leaves
  // them: same count, lined up with the first's).
  // band: the wide (every mode but one) or the narrow (540p60), as band.h tells it.
  explicit FrontEnd(double offset_hz = -1.98e6, int avg_cycles = 8, int antennas = 1, Band band = Band::Wide);
  // on_frame gets one byte per cell, its four stream bits (thumb.stream_bits, XOR pattern applied; doubt.h kCellBits)
  // and above them whether they are to be doubted (kSignDoubt, kLevelDoubt; set_doubt), only for frames whose preamble and
  // whole picture were received while locked, and the VTX's mode (mode.h), which says how the cells make a
  // picture. The symbols after each frame's header say its mode; the frames go by the settled mode (mode.h VtxMode),
  // and one whose symbols say another is not delivered (a header a fade has cut short reads as 720p60). A fresh front
  // end settles on its first few frames' mode; after that another takes a second or two, so a VTX set to another
  // mode while it is watched shows no picture for that long. And no frame is delivered while the VTX's status packet
  // names a mode the decoder does not take (mode.h undecoded_mode: the frames of such a mode read as one of the
  // decoder's, and decode to noise); those are counted (Status::held).
  void push(const int16_t *iq, size_t pairs, const FrameFn &on_frame, const int16_t *iq_b = nullptr);
  // The same after the resampler: the band's samples (27 MS/s, 17 narrow) with the carrier at 0 Hz, as a Resampler of
  // the band writes them (so the resampler can run on another thread). A front end fed only this way never uses its
  // own resampler.
  void push_resampled(const std::complex<float> *y, size_t n, const FrameFn &on_frame, const std::complex<float> *y_b = nullptr);
  // push_resampled's two halves, for two threads: push_sync does everything up to the channel window and appends
  // each symbol to `out` instead of equalizing it; equalize takes the batches in the same order (on one other
  // thread) and gives the frames. It reads a symbol's band again half a window later, so it keeps the batch until
  // then; the batches it is done with are appended to `done`, for reuse. equalize_gap: batches were lost on the way.
  // A front end fed by push_sync is only ever fed that way; status() belongs to push_sync's thread.
  void push_sync(const std::complex<float> *y, size_t n, std::vector<EqIn> &out, const std::complex<float> *y_b = nullptr);
  int antennas() const { return ants_; }
  // Low latency: a frame's rows go to on_frame every `rows` of them, with the symbol that completes them, and what is
  // left with its last; 0 (the default): the whole frame then. A frame started on schedule (its header not seen) comes
  // whole, and a frame given up or dropped after some of its strips leaves those on the screen. The equalizer's side.
  void set_strips(int rows) { strip_rows_ = rows; }
  // Each cell's doubts (kSignDoubt, kLevelDoubt and the carrier's two) worked out and given with it (on), or none
  // (the default: blocks.h Hide is what takes them, and they cost the equalizer about a fifth more). The equalizer's side,
  // from the next picture symbol.
  void set_doubt(bool on) { doubt_ = on; }
  void equalize(std::vector<EqIn> &&batch, const FrameFn &on_frame, std::vector<std::vector<EqIn>> &done);
  void equalize_gap() { eq_apply(EqIn::Unlock); }
  Status status() const;
  // The data link's state. Belongs to the equalizer's side (push, push_resampled or equalize's thread).
  const Osd &osd() const { return dl_.osd(); }
  const Profile &profile() const { return prof_; }

 private:
  using cf = std::complex<float>;
  void run(const FrameFn &on_frame);
  bool acquire();
  // (prefix.cpp from here to acq_prefix)
  // ofdm.cp_start's sums of `syms` symbols of samples from `at` on (prefix_sums): per place in the symbol period, every
  // sample against the one N later (re, im), and the samples' power, summed
  // (the sums first and 16-byte aligned, as cp_start's arrays on the stack were)
  struct alignas(16) PrefixSums {
    float re[T] = {}, im[T] = {};
    double power = 0;
    int syms = 0;
    static constexpr uint64_t NONE = ~uint64_t(0);  // at: no samples
    uint64_t at = NONE;
    void add(const PrefixSums &next);  // with the sums of the symbols after these: the sums of both
    bool search(double line, int &best_i, std::complex<double> &best_w) const;  // ofdm.cp_start's search
  };
  PrefixSums prefix_sums(uint64_t at, int syms) const;
  bool cp_start(uint64_t a, int syms, int &best_i, std::complex<double> &best_w) const;
  bool acq_prefix(uint64_t a, int &best_i, std::complex<double> &best_w);  // acquire's cp_start, looked at first
  bool prefix_move(int &move) const;  // where the cyclic prefix puts the symbols' start from the window's (track)
  bool move_window(int move);
  void fresh_symbols();
  void track(const FrameFn &on_frame);
  double fft_symbol(double start);
  // where the VTX's centre sits in the samples (Status::carrier_hz): what the resampler and the carrier loop take out,
  // and a carrier (the transmitter's centre is one carrier above ours: ofdm.K)
  double carrier_hz() const { return offset_hz_ + cfo_ + sp_; }
  void equalize_in(const EqIn &in, const FrameFn &on_frame, bool timed);  // timed: its time goes to prof_
  // Symbol s equalized, into eq_ but for its scale. sec: the second antenna's band and sums and both antennas'
  // noise, or null; dc: EqIn::dc
  struct SecondIn {
    const cf *band;
    const float *h2r, *h2i, *noise;
  };
  struct Equalized {
    float scale[2];  // what eq_'s carriers below and above the centre are still to be multiplied by (its sign: the
                     // half's 180 degrees)
    float err;       // of the cells every pilot phase carries: their squared error to the nearest point, summed ...
    SymbolKinds::Shares shares;  // ... and where they lie, which tells the symbol's kind
    float t_own;     // the inner points' bound after the scale by the symbol's own power (own_share)
  };
  Equalized equalize_symbol(uint64_t s, const cf *band, const float *h2r, const float *h2i, const float *cnt, const SecondIn *sec, float dc);
  // The share on the inner points by its own power of the symbol equalize_symbol left in eq_, for picture_cells, which
  // asks for it of few symbols
  float own_share(const Equalized &e) const;
  void count_unread(uint64_t s, const SymbolKinds::Shares &c);  // the equalizer's word to track(): s could not be read
  // What that symbol is to the frames: it may begin one (start_frame), say its mode, bring cells of its picture
  // (take_cells) and complete rows of it. Those of the frame's picture rows that are final with it and to be given:
  // from <= r < to (to == mode.rows: it completed the frame), or none (from == to).
  struct Rows {
    int from = 0, to = 0;
  };
  Rows frame_symbol(uint64_t s, int ph, const Equalized &e);
  void start_frame(uint64_t s, bool picture);  // a frame begins, at its header or on schedule
  uint64_t own_span() const;                   // symbols after the frame's start within which a header is its own
  bool told_by_status();                       // the VTX's status packets name its mode
  void mode_changed();                         // the frames go by another mode (vtx_mode_'s) from now on
  template <bool DOUBT>
  void take_cells(int ph, const float *scale, float err);  // DOUBT: with each cell's doubts (set_doubt)
  // sync side: a lock, an unlock or a move (n: its number), to the equalizer in order with the symbols
  void eq_event(EqIn::Kind k, uint32_t n = 0);
  void eq_apply(EqIn::Kind k, uint32_t n = 0);
  void unlock();

  static constexpr uint64_t RING = 1 << 19;  // samples kept: 19 ms (31 narrow), more than the 200 symbols acquire reads
  static constexpr int BACK = 8;             // the FFT window starts this many samples inside the prefix
  static constexpr int ACQ_SYMS = 200;       // symbols a lock's cp_start averages (ofdm.symbols)
  static constexpr uint64_t NO_FRAME = 12800;  // symbols (0.5 s, 30 frames) locked without a picture: unlock

  const Band band_;
  const double fs_, sp_;         // its sample rate and carrier spacing, Hz
  const double offset_hz_;
  const int avg_;                // symbols in the channel window (4 x avg_cycles)
  const int ants_;               // antennas: per-antenna state below is [antenna]
  const int look_;               // symbols between one's band and its equalizing: those after it in the window
  Resampler rs_, rs_b_;
  std::vector<cf> rs_out_, rs_out_b_, ring_[2];
  uint64_t ny_ = 0;              // samples received (after the resampler)
  uint64_t acq_from_ = 0;        // where the next acquisition attempt reads from

  // tracking
  bool locked_ = false;
  double sym_t_ = 0;             // cyclic-prefix start of the next symbol, in samples
  double drift_ = 0;             // symbol period - T, samples per symbol
  double cfo_ = 0;               // Hz, removed after the resampler
  double nco_phase_ = 0;         // radians at sample nco_at_
  double nco_at_ = 0;
  double last_c_ = 0, last_w_ = 0;
  bool have_ref_ = false;
  std::vector<cf> pref_[2];      // continual pilots' reference (24)
  int bad_ = 0;                  // symbols in a row with incoherent pilots
  uint64_t sym_in_ = 0;          // symbols taken in since lock

  // channel window: the sums of E^2 over the scattered pilots of the last avg_ symbols (E: a symbol after phase and
  // slope correction). Kept of each symbol: its 28 squares, to take them out of the sums again (sq_). E itself is
  // written once, into the EqIn the equalizer gets (a window of E here and a copy out of it when the symbol was
  // the window's centre was a seventh of the two-antenna front end)
  std::vector<EqIn> own_;        // without push_sync: the last look_ + 1 symbols' EqIn
  std::vector<cf> sq_[2];        // avg_ x 28
  std::vector<uint8_t> win_ph_;  // pilot phase per symbol
  float ph_votes_[4] = {};       // votes for the pilot cycle's offset
  std::vector<std::complex<double>> h2_sum_[2];
  std::vector<int> h2_cnt_;
  float noise_[2] = {};          // power on the empty centre carriers, a running mean
  std::vector<cf> fft_buf_, eq_;
  std::vector<float> fr_, fi_, tr_[2], ti_[2];  // one symbol, real and imaginary parts apart: before and after the FFT
  std::vector<float> cr_, ci_;            // a ramp of rotations
  std::vector<double> pow_bins_;
  double pow_avg_ = 0;           // mean data power after the channel, running

  uint64_t last_frame_sym_ = 0;  // symbol that completed the last frame the sync side saw counted (or 0 at lock)
  uint64_t seen_frames_ = 0;     // frames_ then
  std::vector<EqIn> *eq_out_ = nullptr;  // push_sync: where the symbols go

  // the equalizer's side from here on (under push_sync, equalize's thread), with eq_ and pow_avg_ above
  // frames
  SymbolKinds kinds_;    // which symbols are picture symbols, which of the header's kind
  int special_run_ = 0;  // symbols of the header's kind in a row
  struct Seen {
    const EqIn *in;  // null: none (since a lock, an unlock or a gap)
    uint64_t sym;
  };
  std::vector<Seen> seen_;                  // the last look_ + 1 symbols' EqIn, by sym
  std::deque<std::vector<EqIn>> held_;      // equalize: the batches those are in
  bool gain_ok_ = false;                    // gain_ is of this run of symbols
  bool in_frame_ = false;
  bool doubt_ = false;                      // set_doubt (in what was padding: the members after it stay where they were)
  uint64_t frame_start_ = 0;
  bool have_start_ = false;  // frame_start_ is of this lock
  VtxMode vtx_mode_;         // the VTX's mode, as its frames settle it: every frame is laid out by it
  PictureStart picture_;     // where its frames' pictures begin
  unsigned cycle_ = 0x7f;   // the places in the cycle of the mode's long_every frames this frame can have, a bit each
  int fly_ = 0;              // frames in a row started on schedule, their header not seen
  // frame_start_ is on the frames' rhythm: whole frames after the start before it (or after a header off the rhythm
  // that the next one agreed with). Only then is a header off it passed over (start_frame): a lock's first header is
  // often seen a symbol or more late (a real VTX's header runs on past the 13 that find it), and the frames after it
  // must not be judged by it.
  bool rhythm_ = false;
  bool have_odd_ = false;    // a header was seen off the frames' rhythm, and passed over ...
  uint64_t odd_start_ = 0;   // ... where its frame would have started (start_frame)
  bool frame_sched_ = false;             // this frame was started on schedule, and its header has not shown since
  int frame_syms_ = 0, frame_bad_ = 0;  // its picture symbols so far, and those that are noise ...
  int frame_noise_ = 0;                  // ... and those that are noise alone (SymbolKinds::noise_alone)
  uint64_t told_packets_ = 0;           // the data link's packets when the VTX's status was last looked at
  uint64_t last_start_ = 0;
  bool seen_start_ = false;
  struct Gain {  // one antenna's channel as channel_gain leaves it, kept between the symbols that share it
    float amp[113], ur[112], ui[112], g_re[896], g_im[896], a2[896];
  } gain_[2];
  std::vector<uint8_t> cells_;
  size_t n_cells_ = 0;
  int strip_rows_ = 0;                    // set_strips
  int row_out_ = 0;                       // rows of the frame under way given out already, or passed over
  int strip_syms_ = 0, strip_noise_ = 0;  // its picture symbols since, and those of them that are noise alone
  DataLink dl_;

  // status
  Profile prof_;
  std::atomic<uint64_t> frames_{0}, dropped_{0}, frames_held_{0};  // atomic: the equalizer writes, the sync side reads
  std::atomic<double> evm_acc_{-1};               // < 0: none yet
  std::atomic<float> signal_[2] = {};             // per antenna: the channel's mean power, running (<= 0: none yet)
  std::atomic<const Mode *> shown_mode_;  // vtx_mode_'s, for status()

  // The equalizer's word to the sync side that it cannot read the symbols, so that the cyclic prefix is asked whether
  // the window is off them (track). (Here at the end, not with their sides' members above: FrontEnd's arrays keep
  // their places.)
  int unread_ = 0;                        // equalizer's side: symbols in a row whose cells lie as neither kind's
  std::atomic<uint32_t> prefix_asks_{0};  // the equalizer writes: the times it has asked; the sync side reads
  uint32_t asks_seen_ = 0;                // sync side: prefix_asks_ when it last looked
  // Moving the window instead of a new lock (move_window), and the equalizer's word that it reads the symbols after a
  // move (count_unread). Moves count from 1.
  uint32_t moves_ = 0, lock_moves_ = 0;  // sync side: the moves made, and how many there were at the last lock
  uint32_t eq_move_ = 0;                 // equalizer's side: the move it is to read 8 symbols in a row after (0: none)
  int read_run_ = 0;                     // ... and the symbols it has read in a row since
  uint64_t unread_from_ = 0;             // equalizer's side: the first symbol it says it cannot read
  std::atomic<uint32_t> moves_read_{0};  // the equalizer writes: the last move it read the symbols after; sync side reads
  // acq_prefix: the sums of the last try's second half, the next try's first, when that try found no prefix
  PrefixSums kept_;
  // set_doubt: the carriers' noise, for their doubts (equalizer's side; after everything else, and empty until the
  // doubts are first asked for: without them nothing is where it was not)
  CarrierNoise carriers_;
};

}  // namespace hdz
