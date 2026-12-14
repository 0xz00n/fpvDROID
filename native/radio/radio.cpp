#include "radio.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <sstream>
#include <stdexcept>

#include "log.h"
#include "receiver.h"
#include "spectrum.h"
#include "stream88xx.h"
#include "thread_placement.h"

namespace kp {

int64_t now_ms() {
  return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch())
      .count();
}

namespace {
constexpr double kCapture = 0.09;    // s of IQ per scan step (60 ms acquisition + ~300 lines)
constexpr double kPsdSpan = 0.012;   // s of it for the spectrum
constexpr int64_t kSnrEveryMs = 500;  // live SNR while watching (~2 % of a core at 20 MS/s)
constexpr double kSnrSpan = 8e6;      // +- span the BW20 RX filter passes flat (-3 dB at ~9.2 MHz)
// Off-centre tuning at 40 MS/s: how far beside the pilot the hardware centre goes (Radio::offset_centre). The
// video swings about +-2.5 MHz around its carrier; this keeps that clear of the DC point and inside the flat band.
constexpr double kOffsetAim40 = 6e6;
// The bulk-IN transfers a watch at 40 MS/s on USB 3 keeps posted, where wifi-sdr posts 256. On a phone the stream
// thread is kept from the processor many times a second, for milliseconds at a time, and meanwhile the adapter
// fills what is posted: 256 transfers hold 10.5 ms of a 40 MS/s stream, 768 hold 31.5. With nothing left to fill,
// the chip's packet engine wedges or the bank is late, and banks are lost (MEASURED 2026-12-08 on a Pixel 8 Pro, not
// throttled: 18 a minute with 768 against 183). What it costs: a bank that waited comes that much later, where
// before it did not come at all; and every start of the stream posts them all (29 ms against 10), which is why a
// scan's and a sweep's steps, each a new start, keep wifi-sdr's number. So does 20 MS/s, where 256 hold 21 ms and
// nothing was lost. What this was measured against on the phones is in patches/c2h-wedge.md ("The posted transfers
// of a 40 MS/s watch").
constexpr int kWatchDepth40 = 768;

// The bulk-IN transfers a stream keeps posted (wsdr::RxSettings::depth; 0: wifi-sdr's own number). deep: it is the
// stream of a watch at 40 MS/s on USB 3. The debug switch WSDR_URB_DEPTH (the "env" extra) says the number instead,
// for every stream (at most 1024).
int posted_transfers(bool deep) {
  if (const char *d = std::getenv("WSDR_URB_DEPTH")) return std::max(0, std::atoi(d));
  return deep ? kWatchDepth40 : 0;
}

// A step's samples as a spectrum (Psd::db(): fftshifted, kFs wide, dB).
std::vector<float> spectrum_db(const std::vector<cf> &x) {
  Psd psd(1024);
  psd.add(x.data(), x.size());
  return psd.db();
}

// n of a bank's 64-bit words at p as samples of one path: its I in the 12 bits from kShift up, its Q in the next 12
// (la_i / la_q). (The shift a constant: with it a variable the loop shifts every word once more.)
template <int kShift>
void unpack_words(const uint8_t *p, size_t n, cf *out) {
  for (size_t i = 0; i < n; i++) {
    uint64_t w;
    std::memcpy(&w, p + 8 * i, 8);
    w >>= kShift;
    out[i] = cf(static_cast<float>(wsdr::la_i(w)), static_cast<float>(wsdr::la_q(w)));
  }
}

// The same of path A (0: I [11:0], Q [23:12]) or path B (1: the same 24 bits up, kDmaBothPaths8822b).
void unpack_path(int path, const uint8_t *p, size_t n, cf *out) {
  if (path)
    unpack_words<24>(p, n, out);
  else
    unpack_words<0>(p, n, out);
}

// A watched bank's words as the combiner's two paths (Combiner::Paths): a stretch of a path is unpacked when the
// combiner asks for it. On the way the gain's watch has its samples of each path looked through
// (GainControl::look): every one of them once and in the bank's order, whatever the combiner asks for twice or not
// at all (in select mode it leaves most of the path it does not use alone).
class BankPaths final : public Combiner::Paths {
public:
  BankPaths(const uint8_t *words, size_t ns) : _words(words), _ns(ns) {}
  void fetch(int path, size_t from, size_t n, cf *out) override {
    unpack_path(path, _words + 8 * from, n, out);
    if (from + n <= _seen[path]) return;  // (looked through before)
    look_up_to(path, from);
    const size_t next = to_look_at(_seen[path]);
    if (next < from + n) GainControl::look(out + (next - from), from + n - next, _looked[path]);
    _seen[path] = from + n;
  }
  // What the gain's watch reads of a path, once the combiner has had the bank.
  const GainControl::Looked &looked(int path) {
    look_up_to(path, _ns);
    return _looked[path];
  }

private:
  static constexpr size_t kStride = GainControl::kStride;
  // The first sample from `at` on that the gain's watch looks at.
  static size_t to_look_at(size_t at) { return (at + kStride - 1) / kStride * kStride; }
  // The path looked through up to sample `to`, where the combiner did not ask for what lies before it: the
  // samples to look at picked out of the words (kSome: those of one of select mode's blocks at a time).
  void look_up_to(int path, size_t to) {
    constexpr size_t kSome = Combiner::kBlock / kStride;
    uint8_t words[8 * kSome];
    float picked[2 * kSome];  // (floats: nothing fills them first, as it would samples)
    cf *const some = reinterpret_cast<cf *>(picked);
    size_t i = to_look_at(_seen[path]);
    while (i < to) {
      size_t k = 0;
      for (; k < kSome && i < to; k++, i += kStride) std::memcpy(words + 8 * k, _words + 8 * i, 8);
      unpack_path(path, words, k, some);
      GainControl::look(some, k, _looked[path], 1);
    }
    _seen[path] = std::max(_seen[path], to);
  }

  const uint8_t *_words;
  size_t _ns;  // samples in the bank
  GainControl::Looked _looked[2];
  size_t _seen[2] = {0, 0};  // how far into the bank each path is looked through
};

// The receiver's reason for stopping, as the fallback rules know it (they build without wifi-sdr).
FallbackPolicy::Stopped stopped_of(wsdr::RxGaveUp g) {
  switch (g) {
    case wsdr::RxGaveUp::Wedged: return FallbackPolicy::Stopped::Wedged;
    case wsdr::RxGaveUp::StreamFailing: return FallbackPolicy::Stopped::StreamFailing;
    case wsdr::RxGaveUp::No: break;
  }
  return FallbackPolicy::Stopped::Other;
}
}  // namespace

Radio::Radio(FrameSink frames, PictureKeeper keep) : _gate(std::move(frames), std::move(keep)) {}

Radio::~Radio() { close(); }

bool Radio::is_open() const {
  std::lock_guard<std::mutex> l(_m);
  return _open;
}

bool Radio::superspeed() const {
  std::lock_guard<std::mutex> l(_m);
  return _superspeed;
}

bool Radio::dead() const {
  std::lock_guard<std::mutex> l(_m);
  return _dead;
}

void Radio::open(int fd) {
  close();
  auto log = std::make_shared<Logger>();
  auto rx = std::make_unique<wsdr::Receiver>(log);
  wsdr::RxSettings s;
  s.freq = 5769e6;
  s.rate_sel = 1;  // 40 MS/s
  s.wide = true;
  s.agc = false;  // never the chip's own gain control (gain_control.h)
  s.gain_db = GainControl::kScan;
  s.depth = posted_transfers(false);  // (no watch's stream yet)
  KP_LOGI("radio: opening adapter (%s)", fd >= 0 ? "Android fd" : "bus scan");
  rx->open(wsdr::kPid8812bu, s, -1, {}, fd);
  const auto caps = rx->caps();
  KP_LOGI("radio: %s, USB %s, fastest continuous rate %.1f MS/s", caps.chip.c_str(), caps.superspeed ? "3" : "2",
          wsdr::Receiver::rate_of(caps.min_rate_sel) / 1e6);
  if (!caps.superspeed) {
    // 40 MS/s does not stream on USB 2; open at a rate it can, so the stream still comes up for diagnostics
    s.rate_sel = caps.min_rate_sel;
    rx->set(s);
  }
  {
    std::lock_guard<std::mutex> l(_m);
    _superspeed = caps.superspeed;
    _chip = caps.chip;
    _gain_max = caps.gain_max;
    _paths = caps.paths;
    _open = true;
    _mode = Mode::Idle;
    _mode_epoch++;
    _hdz_lost = 0;
    _req_hz = s.freq;
    _req_rate = s.rate_sel;
    _fb.adapter_opened();
    _dead = false;
    _wedged = false;
  }
  _banks = 0;
  _dropped = 0;
  _cores_back = 0;
  _stream_account.restart();  // this open's stream thread is a new one
  _stop = false;
  {
    std::lock_guard<std::mutex> l(_rxm);
    _rx = std::move(rx);
  }
  _decq.reset_dropped();
  _gate.reset();
  _faults_seen = 0;
  _started = false;
  _dsp = std::thread([this] { dsp_loop(); });
  _decoder = std::thread([this] { decode_loop(); });
  _rx->start([this](const uint8_t *b, size_t n, const wsdr::BankMeta &m) { on_bank(b, n, m); });
  _started = true;
}

void Radio::close() {
  _stop = true;
  _qcv.notify_all();
  if (_rx) _rx->stop();
  if (_dsp.joinable()) _dsp.join();
  end_hdz();
  _decq.wake();
  if (_decoder.joinable()) _decoder.join();
  _decq.clear();
  _fe.reset();
  _rec.close();  // a recording cut short: what was written stays, without its .json
  // out of status_json()'s sight first, then closed: closing can take a while, and a status poll (the app's
  // main thread) must not wait for it
  std::unique_ptr<wsdr::Receiver> rx;
  {
    std::lock_guard<std::mutex> l(_rxm);
    rx = std::move(_rx);
  }
  if (rx) {
    rx->close();
    rx.reset();
    KP_LOGI("radio: closed");
  }
  {
    std::lock_guard<std::mutex> l(_m);
    _open = false;
    _mode = Mode::Idle;
  }
  std::lock_guard<std::mutex> q(_qm);
  _q.clear();
}

// Receiver stream thread: copy only.
void Radio::on_bank(const uint8_t *b, size_t n, const wsdr::BankMeta &m) {
  const double now = std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
  // when its last sample was taken: now, less the adapter's own shipping time (the USB transfer is not counted)
  const double t_sampled = now - m.end_us * 1e-6;
  thread_local StreamThread self;  // at this thread's first bank (every open's receiver has a thread of its own)
  if (ThreadCost cost; self.tick(now, &cost)) _stream_account.note(cost, now, _banks.load());
  std::vector<uint8_t> v;
  {
    std::lock_guard<std::mutex> l(_qm);
    if (!_pool.empty()) {
      v = std::move(_pool.back());
      _pool.pop_back();
    }
  }
  v.assign(b, b + n);
  {
    std::lock_guard<std::mutex> l(_qm);
    if (_q.size() >= _qcap) {
      _pool.push_back(std::move(_q.front().data));
      _q.pop_front();
      _dropped++;
    }
    _q.push_back(Bank{std::move(v), m.seq, m.gen, m.fs, m.centre_hz, m.shift_hz, t_sampled, m.gain_db});
  }
  _banks++;
  _qcv.notify_one();
}

// The hardware centre on the 5 MHz grid (where the chip's 40 MHz channels put it). At 40 MS/s: the one whose
// distance from the pilot is nearest the aim, either side.
// At 20 MS/s: the one nearest the pilot, which is where the watch is without off-centre tuning. The stream ends
// 10 MHz from its centre (the chip's 20 MHz filter), and a signal ~18 MHz wide loses one side as it sits off the
// middle: up to 3 MHz out the picture is the centred one, at 4 MHz bright colours begin to fade, at 5 MHz they
// wash out (kp_gen's colour bars through kp_replay --as20, its model of that filter; the figures are in
// patches/rate-20-filter.md). The grid offers the pilot one centre at most 2.5 MHz away and
// the next one at least 2.5 MHz away on the other side, so the near one it is; a pilot 2 MHz off the grid has the
// DC point at the edge of its video's swing that way, one on the grid has to live with it in the middle.
double Radio::offset_centre(double hz, double fs) {
  const double c0 = std::round(hz / 5e6) * 5e6;
  if (fs < 40e6) return c0;
  double best = c0, err = 1e18;
  for (int k = -3; k <= 3; k++) {
    const double c = c0 + k * 5e6, e = std::fabs(std::fabs(hz - c) - kOffsetAim40);
    if (e < err) err = e, best = c;
  }
  return best;
}

bool Radio::set_offset_tuning(bool on) {
  std::lock_guard<std::mutex> l(_m);
  if (_offset == on) return false;
  _offset = on;
  return true;
}

void Radio::tune(double hz, int rate_sel, bool watching, Kind kind) {
  wsdr::RxSettings s = _rx->settings();
  s.freq = hz;
  {
    std::lock_guard<std::mutex> l(_m);
    // recomputed on every watching tune, so a 20 MS/s fallback gets the centre for its own rate. Not for HDZero: its
    // 23 MHz would reach past the stream's flat band
    s.centre = watching && kind == Kind::Analog && _offset ? offset_centre(hz, wsdr::Receiver::rate_of(rate_sel)) : 0;
    s.depth = posted_transfers(watching && rate_sel == 1 && _superspeed);
  }
  if (s.centre > 0)
    KP_LOGI("radio: hardware centre %.0f MHz (pilot %+.1f MHz beside it)", s.centre / 1e6, (hz - s.centre) / 1e6);
  s.rate_sel = rate_sel;
  s.wide = true;
  const GainControl::Setting gain = _gain.for_tune(watching);  // by hand, or the app's pick (gain_control.h)
  s.agc = gain.chip;
  s.gain_db = gain.db;
  _rx->set(s);
  std::lock_guard<std::mutex> l(_m);
  _req_hz = hz;
  _req_rate = rate_sel;
}

// The four mode calls do nothing on a radio that is not open, and that is decided under the lock open() and
// close() set _open under: a call that races a close cannot leave the closed radio in its mode.
void Radio::scan(double prefer_hz, Kind prefer_kind) {
  std::lock_guard<std::mutex> l(_m);
  if (!_open) return;
  _resume_hz = prefer_hz > 0 ? prefer_hz : _mode == Mode::Watch ? _watch_hz : 0;
  _resume_kind = prefer_hz > 0 ? prefer_kind : _watch_kind;
  _mode = Mode::Scan;
  _mode_epoch++;
  // the status says "scan" from here on: its progress with it, not what the scan before left (the DSP thread
  // sets both again when it takes the scan up, and moves the step on only for the scan it is working on)
  _step = 0;
  _plan_n = ScanPlan::plan().size();
}

void Radio::watch(double hz, Kind kind) {
  std::lock_guard<std::mutex> l(_m);
  if (!_open) return;
  _watch_hz = hz;
  _watch_kind = kind;
  _mode = Mode::Watch;
  _mode_epoch++;
}

void Radio::stream_test(int rate_sel, double seconds) {
  std::lock_guard<std::mutex> l(_m);
  if (!_open) return;
  _mode = Mode::Test;
  _mode_epoch++;
  _req_rate = rate_sel;
  _test_end_ms = static_cast<int64_t>(seconds * 1000);
}

void Radio::sweep(double lo_hz, double hi_hz) {
  std::lock_guard<std::mutex> l(_m);
  if (!_open) return;
  _sweep.start(lo_hz, hi_hz);
  _mode = Mode::Sweep;
  _mode_epoch++;
}

void Radio::idle() {
  std::lock_guard<std::mutex> l(_m);
  if (!_open) return;
  _mode = Mode::Idle;
  _mode_epoch++;
}

bool Radio::set_watch_rate(int rate_sel) {
  std::lock_guard<std::mutex> l(_m);
  if (_watch_rate == rate_sel) return false;
  _watch_rate = rate_sel;
  _fb.watch_rate_set();
  return true;
}

void Radio::set_conceal(bool on) { _gate.set_enabled(on); }

void Radio::set_fast_cores(bool on) { _fast_cores = on; }

Radio::ComboStatus Radio::combine_status() {
  std::lock_guard<std::mutex> l(_m);
  return _comb_status;
}

// One path's samples out of a bank's 64-bit words, laid out whole (unpack_words). looked: with what the clipping
// watch reads of them (GainControl::look).
void Radio::unpack(const Bank &b, Path path, std::vector<cf> &out, GainControl::Looked *looked) {
  const size_t ns = b.data.size() / 8;
  out.resize(ns);
  unpack_path(path, b.data.data(), ns, out.data());
  if (looked) GainControl::look(out.data(), ns, *looked);
}

// Path B of the bank in hand, unpacked the first time something asks for it (combining, a recording).
std::vector<cf> &Radio::path_b(const Bank &b) {
  if (!_iqb_fresh) {
    unpack(b, kPathB, _iqb);
    _iqb_fresh = true;
  }
  return _iqb;
}

// The debug recording's share of a watched bank (path A of it is in _iq): both paths as they came in, path B
// unpacked only while a recording writes it.
void Radio::record_bank(const Bank &b) {
  _rec.bank({b.fs, b.centre_hz, b.shift_hz, _gain.asked_db()}, _iq,
            [&]() -> const std::vector<cf> & { return path_b(b); });
}

void Radio::dsp_loop() {
  boost_thread("dsp");
  CoreKeeper cores("dsp", _fast_cores);
  Bank b;
  _load_t0_ms = now_ms();
  while (!_stop) {
    bool none;
    {
      std::unique_lock<std::mutex> l(_qm);
      _qcv.wait_for(l, std::chrono::milliseconds(200), [&] { return !_q.empty() || _stop; });
      if (_stop) break;  // close(): stops the receiver too, which is not a death
      none = _q.empty();
      if (!none) {
        b = std::move(_q.front());
        _q.pop_front();
      }
    }
    if (none) {
      // Outside the queue's lock: _m is never taken while holding it. And only once open() has the receiver
      // started: this thread runs before that call, and a receiver not yet running is not one that stopped.
      if (_started && _rx) {
        const wsdr::RxStatus st = _rx->status();
        if (_stop) break;  // close() got in between: it stopped the receiver itself
        note_faults(st);
        if (!st.running) {
          const bool wedged = st.gave_up == wsdr::RxGaveUp::Wedged;
          KP_LOGE("radio: receiver stopped%s: %s", wedged ? " (C2H wedged)" : "", st.error.c_str());
          // nothing restarts it from here: say so, so the app can reopen the adapter (at once, if it wedged)
          std::lock_guard<std::mutex> m(_m);
          _dead = true;
          _wedged = wedged;
          _fb.receiver_stopped(stopped_of(st.gave_up), _mode == Mode::Watch, wsdr::Receiver::rate_of(_req_rate));
          break;
        }
      }
      continue;
    }
    const auto t0 = std::chrono::steady_clock::now();
    Mode mode;
    Kind kind;
    uint64_t epoch;
    {
      std::lock_guard<std::mutex> l(_m);
      mode = _mode;
      kind = _watch_kind;
      epoch = _mode_epoch;
    }
    const bool fresh = epoch != _epoch_seen;
    _epoch_seen = epoch;
    if (fresh) {
      // a mode change: set the radio up for it (a new watch builds a new decoder)
      _fe.reset();
      _watch_gen = ~0u;
      end_hdz();
      if (mode != Mode::Watch) _fb.watch_ended();
      switch (mode) {
      case Mode::Watch: begin_watch(); break;
      case Mode::Scan: begin_scan(); break;
      case Mode::Sweep: begin_sweep(); break;
      case Mode::Test: begin_test(); break;
      case Mode::Idle: break;
      }
    }
    switch (mode) {
    case Mode::Watch: kind == Kind::Hdz ? handle_watch_hdz(b) : handle_watch(b); break;
    case Mode::Scan: handle_scan(b); break;
    case Mode::Sweep: handle_sweep(b); break;
    case Mode::Test: handle_test(b); break;
    case Mode::Idle: break;
    }
    {
      std::lock_guard<std::mutex> l(_qm);
      if (_pool.size() < _qcap) _pool.push_back(std::move(b.data));
    }
    _busy_s += std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
    const int64_t t = now_ms();
    if (t - _load_t0_ms >= 1000) {
      // between two banks: has Android taken the thread's cores off it (a trip out of the app does)?
      if (cores.look()) _cores_back++;
      // the receiver's status once a second, and once for all of this: each read takes its lock
      const wsdr::RxStatus rs = _rx ? _rx->status() : wsdr::RxStatus{};
      if (_rx) note_faults(rs);
      std::lock_guard<std::mutex> l(_m);
      _load = _busy_s / ((t - _load_t0_ms) / 1000.0);
      _busy_s = 0;
      _load_t0_ms = t;
      if (++_status_ticks % 5 == 0 && _mode == Mode::Watch) log_watch(rs);
    }
  }
}

// The four ways into a mode, on the DSP thread, with the first bank after the mode call.

void Radio::begin_watch() {
  double hz;
  int rate;
  Kind kind;
  {
    std::lock_guard<std::mutex> l(_m);
    hz = _watch_hz;
    kind = _watch_kind;
    // 40 MS/s, or 20 MS/s after a fallback. Both on a 40 MHz channel (wifi-sdr RxSettings::wide).
    rate = _fb.rate_for(_watch_rate);
    _snr_db = -1;
  }
  if (kind == Kind::Hdz) return begin_watch_hdz(hz);
  KP_LOGI("radio: watch %.3f MHz at %.0f MS/s", hz / 1e6, wsdr::Receiver::rate_of(rate) / 1e6);
  _fb.watch_started(now_ms());
  _gain.watch_started(hz);
  _snr_psd.reset();
  _snr_t_ms = 0;
  tune(hz, rate, true);
}

void Radio::begin_scan() {
  auto plan = _scan.start();
  _plan_n = plan.size();
  _step = 0;
  {
    std::lock_guard<std::mutex> l(_m);
    _pilots.begin_scan();  // the status lists this scan's pilots from here on
  }
  _hdz_try.clear();
  KP_LOGI("radio: scan, %zu steps", plan.size());
  start_steps(std::move(plan));
}

void Radio::begin_sweep() {
  double lo, hi;
  std::vector<double> plan;
  {
    std::lock_guard<std::mutex> l(_m);
    lo = _sweep.lo();
    hi = _sweep.hi();
    plan = _sweep.pass();
    _band.sweep_started(lo, hi, now_ms());
  }
  KP_LOGI("radio: sweep %.0f..%.0f MHz, %zu steps a pass", lo / 1e6, hi / 1e6, plan.size());
  start_steps(std::move(plan));
  _analysers.sweep_started();
}

void Radio::begin_test() {
  int rate;
  {
    std::lock_guard<std::mutex> l(_m);
    rate = _req_rate;
    _test_result.clear();
  }
  _test_banks = _test_gaps = 0;
  _test_last_seq = 0;
  _test_t0_ms = 0;
  _test_fs = wsdr::Receiver::rate_of(rate);
  KP_LOGI("radio: stream test at %.1f MS/s", _test_fs / 1e6);
  tune(5769e6, rate);
}

void Radio::note_faults(const wsdr::RxStatus &st) {
  if (st.restarts == _faults_seen) return;
  _faults_seen = st.restarts;
  KP_LOGW("radio: stream fault %llu (%llu banks so far, %u repeated starts): %s",
          static_cast<unsigned long long>(st.restarts), static_cast<unsigned long long>(st.banks), st.start_retries,
          st.last_fault.c_str());
}

// A new carrier or rate: a new decoder. No weights or noise estimates from the last one either, and the paths'
// time offset is measured again (it is a number of samples, so it depends on the rate).
void Radio::new_front_end(const Bank &b) {
  DecoderOpts o;
  _helps.fill(o);
  _fe = std::make_shared<FrontEnd>(b.fs, b.shift_hz, _gate.sink(), o, _picture.load(), _gate.keeper());
  _fe_fs = b.fs;
  _fe_shift = b.shift_hz;
  _combiner.reset(b.fs);
  _repair.new_stream();
}

// The stream restarted with the same settings: the decoder is kept, and re-phases onto the new stream within a
// few lines (HDZero's locks again within a frame). True: one restart too many for 40 MS/s (FallbackPolicy; never in
// an HDZero watch).
bool Radio::stream_restarted(const Bank &b, int64_t t_ms) {
  std::string why;
  if (_rx) why = _rx->status().last_fault;
  KP_LOGW("radio: stream restarted (gen %u, %s), decoder keeps going", b.gen, why.c_str());
  return _fb.stream_restarted(t_ms, b.fs);
}

// The receiver's count of the blocks its stream gave up on, read every FallbackPolicy::kPollMs with the busier
// processing thread's load. True: too many lately for 40 MS/s (never in an HDZero watch: it does not fall back).
bool Radio::blocks_lost(const Bank &b, int64_t t_ms) {
  if (!_rx || !_fb.poll_due(t_ms)) return false;
  double load;
  {
    std::lock_guard<std::mutex> l(_m);
    // the DSP thread, or the decoding after it: the analog decode thread, or an HDZero watch's busiest thread
    load = std::max(_load, _hdz ? _hdz->load() : _dload);
  }
  return _fb.blocks_lost(t_ms, b.fs, _rx->status().mid_drops, load);
}

// The watch does not hold up at 40 MS/s (FallbackPolicy has it at 20 MS/s from here on): the bank in hand is
// from the old stream, the next ones come at 20 MS/s to a new decoder.
void Radio::fall_back(double hz) {
  _fe.reset();
  _watch_gen = ~0u;
  tune(hz, 2, true);  // as a watch: off-centre tuning picks the centre for 20 MS/s
}

// The gain Blind spot repair is told for a bank: the one it was taken at, or with no stamp to go by (the chip's own
// gain control) the one asked.
double Radio::repair_gain(double at_db) const { return at_db >= 0 ? at_db : _gain.asked_db(); }

// The watched stream read for its level (GainControl): what was looked through of the bank's path A, and of its
// path B when both antennas are in use (they share the gain; null: A alone), at the gain the bank was taken at (< 0:
// not known).
void Radio::watch_gain(const Bank &b, const GainControl::Looked &a, const GainControl::Looked *lb, double at_db,
                       int64_t t_ms) {
  _gain.stream_is(b.fs, b.shift_hz);
  if (!_gain.watch(a, lb, at_db, t_ms)) return;
  const double before = _gain.asked_db();
  const double db = write_watch_gain();
  if (_gain.held())
    KP_LOGI("radio: gain to %.0f dB, held there: %.0f MS/s with the carrier %.1f MHz off the stream's centre", db,
            b.fs / 1e6, b.shift_hz / 1e6);
  else
    KP_LOGI("radio: gain to %.0f dB: the stream %s (size %.0f counts)", db,
            db < before ? "is at the receiver's ceiling" : "has room for more", _gain.size());
}

// The app's pick for the watch has changed (GainControl): it goes to the receiver as the gain alone, which it writes
// to the chip while the stream runs (patches/README.md): nothing restarts and no samples are lost, at most the line
// the change falls in shows it. Returns the gain, dB.
double Radio::write_watch_gain() {
  wsdr::RxSettings s = _rx->settings();
  s.gain_db = _gain.for_tune(true).db;
  _rx->set(s);
  return s.gain_db;
}

// The live SNR's spectrum is being taken, or is due: the bank in hand goes into it (measure_snr).
bool Radio::snr_due(int64_t t_ms) const { return _snr_psd || t_ms - _snr_t_ms >= kSnrEveryMs; }

void Radio::measure_snr(const std::vector<cf> &iq, double fs, double shift_hz, int64_t t_ms) {
  if (!snr_due(t_ms)) return;
  if (!_snr_psd) {
    _snr_psd = std::make_unique<Psd>(1024);
    _snr_have = 0;
    _snr_need = static_cast<size_t>(kPsdSpan * fs);
  }
  _snr_psd->add(iq.data(), iq.size());
  _snr_have += iq.size();
  if (_snr_have < _snr_need) return;
  // Around the carrier (at shift_hz: beside the centre with off-centre tuning), within the band the RX filter
  // passes: the BW40 DFIR's +-ScanPlan::kEdge at 40 MS/s, the BW20 set's +-kSnrSpan at 20 MS/s.
  const double pass = fs >= 40e6 ? ScanPlan::kEdge : std::min(kSnrSpan, 0.4 * fs);
  const float snr = carrier_snr(_snr_psd->db(), fs, std::min(kSnrSpan, 0.4 * fs), shift_hz, pass);
  _snr_psd.reset();
  _snr_t_ms = now_ms();
  std::lock_guard<std::mutex> l(_m);
  _snr_db = snr;
}

// One bank of a watch: both antennas' samples in, a block of discriminator output on to the decode thread.
void Radio::handle_watch(Bank &b) {
  double req;
  int req_rate;
  {
    std::lock_guard<std::mutex> l(_m);
    req = _req_hz;
    req_rate = _req_rate;
  }
  if (!b.tuned_to(req, wsdr::Receiver::rate_of(req_rate))) return;  // (the rate: a fallback's change of it)
  const int64_t t = now_ms();
  // the decoder for this stream, and whether 40 MS/s is holding up (a restart now, blocks lost lately)
  bool give_up = false;
  if (!_fe || b.fs != _fe_fs || b.shift_hz != _fe_shift) new_front_end(b);
  else if (b.gen != _watch_gen) give_up = stream_restarted(b, t);
  if (give_up || blocks_lost(b, t)) {
    fall_back(req);
    return;
  }
  // After a restart, or banks lost on the way here, this bank does not follow on from the last one.
  const bool gap = b.gen != _watch_gen || b.seq != _watch_seq + 1;
  _watch_gen = b.gen;
  _watch_seq = b.seq;
  _iqb_fresh = false;
  take_diversity(b.fs);
  if (gap) _combiner.cut();  // (it must not delay a path with samples from before the hole)
  // The stream for the discriminator, into _iq. What reads a path as it came in, or changes it ahead of the
  // combiner, has the paths laid out whole first: the live SNR's spectrum while one is being taken, a recording,
  // the repair. The rest of the time the combiner takes both paths from the bank's words itself.
  const double at_db = _stamps.of(b.gain_db, b.gen, _gain.asked_db());  // (< 0: not known)
  const bool repair = _repair.wanted(b.shift_hz);
  if (both_paths() && !repair && !snr_due(t) && !_rec.wanted())
    watch_from_words(b, at_db, t);
  else
    watch_laid_out(b, at_db, repair, t);
  note_combiner(b.fs, t);
  demod_for_decoder(gap, b.t_sampled);
}

// A watched bank with its paths laid out whole: path A in _iq, path B in _iqb where both antennas are in use, read
// and changed there by what wants them so, and then combined: path B lined up and turned into step with A, and both
// weighted by their SNR (Combine) or the cleaner of the two taken (Best), in place of A in _iq. at_db: the gain the
// bank was taken at (StampedGain; < 0: not known). repair: Blind spot repair is at work on this bank.
void Radio::watch_laid_out(const Bank &b, double at_db, bool repair, int64_t t_ms) {
  GainControl::Looked looked[2];
  unpack(b, kPathA, _iq, &looked[kPathA]);
  const bool both = both_paths();
  if (both) {
    unpack(b, kPathB, _iqb, &looked[kPathB]);
    _iqb_fresh = true;
  }
  watch_gain(b, looked[kPathA], both ? &looked[kPathB] : nullptr, at_db, t_ms);
  measure_snr(_iq, b.fs, b.shift_hz, t_ms);  // path A, as without combining
  record_bank(b);
  // the chip's DC filter undone on each path in use, ahead of the combiner, at the gain the bank was taken at
  _repair.bank({b.fs, b.shift_hz, repair_gain(at_db)}, repair, t_ms, _iq, both ? &_iqb : nullptr);
  if (both) _combiner.process(_iq.data(), _iqb.data(), std::min(_iq.size(), _iqb.size()));
}

// A watched bank of both antennas where nothing wants its paths laid out: the combiner has each block of them from
// the bank's words as it gets to it (BankPaths), and makes the same stream of them in _iq, to the bit. Laid out
// first, a 40 MS/s bank's two paths are 128 KiB of floats that go out to the next cache and come back for the
// combiner, and Best has seven eighths of the path it does not use unpacked for nothing. MEASURED on an LG G7 at
// 40 MS/s, the DSP thread's share of its time at work: Combine 0.745 -> 0.731, Best 0.604 -> 0.587.
void Radio::watch_from_words(const Bank &b, double at_db, int64_t t_ms) {
  const size_t ns = b.data.size() / 8;
  _iq.resize(ns);
  BankPaths paths(b.data.data(), ns);
  _combiner.process(paths, _iq.data(), ns);
  const GainControl::Looked &a = paths.looked(kPathA);
  watch_gain(b, a, &paths.looked(kPathB), at_db, t_ms);
  // (the repair is not at work: its stages are only told the gain)
  _repair.bank({b.fs, b.shift_hz, repair_gain(at_db)}, false, t_ms, _iq, nullptr);
}

// The Diversity setting, taken once for the whole bank: path B's gain watch, its repair and the combiner all go
// by the same. A change starts the combiner afresh.
void Radio::take_diversity(double fs) {
  const Diversity d = _diversity.load();
  if (d == _bank_diversity) return;
  _bank_diversity = d;
  _combiner.reset(fs, d == Diversity::Best);
  KP_LOGI("radio: video antennas %s", d == Diversity::Combine ? "A + B combined"
                                      : d == Diversity::Best  ? "the cleaner of A and B"
                                                              : "A only");
}

// Once a second: the combiner's numbers for the status.
void Radio::note_combiner(double fs, int64_t t_ms) {
  if (t_ms - _comb_t0_ms < 1000) return;
  _comb_t0_ms = t_ms;
  const bool comb = both_paths();
  ComboStatus cs;
  cs.mode = _bank_diversity;
  if (comb) cs.s = _combiner.take_stats();
  bool news;
  {
    std::lock_guard<std::mutex> l(_m);
    news = comb && (_comb_status.mode == Diversity::Off || cs.s.lag != _comb_status.s.lag ||
                    cs.s.lag_measured != _comb_status.s.lag_measured);
    _comb_status = cs;
  }
  if (news)
    KP_LOGI("radio: antenna B taken as %d samples (%.0f ns) ahead of A, %s", cs.s.lag, cs.s.lag / fs * 1e9,
            cs.s.lag_measured ? "measured" : "none until measured");
}

// _iq through the discriminator (this thread's half of the work), then on to the decode thread. gap: the frames
// around this block are torn (FrameGate). t_sampled: when its last sample was taken.
void Radio::demod_for_decoder(bool gap, double t_sampled) {
  DemodBlock blk = _decq.blank();
  blk.fe = _fe;
  blk.gap = gap;
  blk.t_sampled = t_sampled;
  _fe->set_picture(_picture.load(std::memory_order_relaxed));  // whatever set_picture() last said, block by block
  _fe->demod(_iq.data(), _iq.size(), blk.d);
  _decq.push(std::move(blk));
}

void Radio::decode_loop() {
  boost_thread("decode");
  CoreKeeper cores("decode", _fast_cores);
  std::shared_ptr<FrontEnd> cur;
  double busy = 0;
  int64_t t0 = now_ms();
  while (!_stop) {
    DemodBlock blk;
    if (!_decq.pop(blk, 200, _stop)) continue;
    const auto ta = std::chrono::steady_clock::now();
    if (blk.fe != cur) {
      cur = blk.fe;
      _frames_at_last = 0;
      _fps_t0_ms = now_ms();
    }
    if (blk.gap) _gate.gap(now_ms());  // the frame this block is in is torn, and the next while the decoder re-phases
    cur->decode(blk.d, blk.t_sampled);
    busy += std::chrono::duration<double>(std::chrono::steady_clock::now() - ta).count();
    _decq.recycle(std::move(blk));
    const int64_t t = now_ms();
    if (t - _fps_t0_ms >= 1000) {
      const auto s = cur->stats();
      std::lock_guard<std::mutex> l(_m);
      _vstats = s;
      _fps = static_cast<float>((s.frames - _frames_at_last) * 1000.0 / (t - _fps_t0_ms));
      _frames_at_last = s.frames;
      _fps_t0_ms = t;
    }
    if (t - t0 >= 1000) {
      if (cores.look()) _cores_back++;  // (as the DSP thread's; here with the first block after a pause)
      std::lock_guard<std::mutex> l(_m);
      _dload = busy / ((t - t0) / 1000.0);
      busy = 0;
      t0 = t;
    }
  }
}

// The steps of a scan or of a sweep's pass, from the first, each capture first just enough for the spectrum.
void Radio::start_steps(std::vector<double> plan) {
  _steps.start(std::move(plan), static_cast<size_t>(kPsdSpan * kFs));
  tune(_steps.hz(), 1);
}

// The step after this one, retuned to now (the chip settles while this one is analysed). False: the plan is done.
bool Radio::next_step() {
  if (!_steps.next()) return false;
  tune(_steps.hz(), 1);
  return true;
}

// A bank for the step under way: only those of its own retune, at 40 MS/s. True once its capture is whole.
bool Radio::capture_step(const Bank &b) {
  if (!b.tuned_to(_steps.hz(), kFs)) return false;
  unpack(b, kPathA, _iq);
  return _steps.take(_iq, b.seq, b.gen, b.centre_hz);
}

void Radio::handle_scan(Bank &b) {
  if (!_hdz_try.empty()) return handle_scan_hdz(b);  // its last part
  if (_steps.done() || !capture_step(b)) return;
  if (_steps.need() < static_cast<size_t>(kCapture * kFs)) {
    // spectrum first: a step with no candidate is done now; otherwise keep capturing for the sync check
    const std::vector<float> db = spectrum_db(_steps.iq());
    add_spectrum(db, _steps.centre_hz());
    StepSignals s = find_step_signals(db, kFs, ScanPlan::kEdge);
    add_extra_steps(_scan.step(_steps.centre_hz(), s.whole, s.cut));  // now, while the next retune is still to come
    _humps = std::move(s.whole);
    if (!_humps.empty()) {
      _steps.want(static_cast<size_t>(kCapture * kFs));
      return;
    }
  }
  scan_step_done();
}

// A signal that the scan's steps have only seen cut by an edge of one gets a step of its own (scan.h), taken right
// after this one. The sweep needs none: it finds signals in the band picture, which joins its steps.
void Radio::add_extra_steps(const std::vector<ScanPlan::Extra> &extra) {
  for (const auto &e : extra)
    KP_LOGI("scan: %.1f MHz step: extra step at %.1f MHz, for a signal at %.1f..%.1f MHz (0: an end no step saw), "
            "%.1f dB", _steps.centre_hz() / 1e6, e.hz / 1e6, e.lo_hz / 1e6, e.hi_hz / 1e6, e.snr_db);
  _steps.insert(ScanPlan::hz_of(extra));
}

void Radio::handle_sweep(Bank &b) {
  if (!capture_step(b)) return;
  if (!next_step()) {
    // a pass done: the next one, on the other grid. Unless a mode call came meanwhile: the next bank takes it up,
    // and a new sweep starts from its own first pass.
    std::vector<double> plan;
    {
      std::lock_guard<std::mutex> l(_m);
      if (_mode_epoch == _epoch_seen) _sweep.pass_done();
      plan = _sweep.pass();
    }
    start_steps(std::move(plan));
  }
  // the step just taken, while the chip retunes: measured with no lock held (its 12 ms of IQ in a row, which a TDD
  // frame or a burst shows in), then into the band picture
  const StepFindings f = _analysers.step(_steps.iq(), kFs, _steps.centre_hz(), ScanPlan::kEdge);
  std::lock_guard<std::mutex> l(_m);
  _band.add(f, now_ms());
}

void Radio::add_spectrum(const std::vector<float> &db, double centre_hz) {
  const std::vector<float> sm = smooth_db(db, kFs / db.size());
  std::lock_guard<std::mutex> l(_m);
  _band.add_levels(sm, kFs, centre_hz, ScanPlan::kEdge, now_ms());
}

void Radio::scan_step_done() {
  const double centre = _steps.centre_hz();  // the samples are centred on the hardware centre, not the request
  next_step();
  const std::vector<cf> x = _humps.empty() ? std::vector<cf>() : _steps.iq();
  const auto humps = _humps;
  std::vector<Pilot> found;
  for (const auto &h : humps) {
    const auto vc = check_video(x.data(), x.size(), kFs, h.offset_hz);
    const double mhz = (centre + h.offset_hz) / 1e6;
    KP_LOGI("scan: %.1f MHz hump %+.2f MHz (%.1f MHz wide, %.1f dB) -> %s %s lock %.2f", centre / 1e6,
            h.offset_hz / 1e6, h.width_hz / 1e6, h.snr_db, vc.video ? "VIDEO" : "no video", vc.std_name, vc.lock);
    if (!vc.video) continue;
    Pilot pl;
    pl.mhz = mhz;
    const auto *ch = nearest_channel(mhz);
    pl.name = ch ? ch->name : "";
    pl.std_name = vc.std_name;
    pl.snr_db = h.snr_db;
    pl.lock = vc.lock;
    pl.seen_ms = now_ms();
    found.push_back(pl);
  }
  const bool done = _steps.done();
  bool current;
  {
    std::lock_guard<std::mutex> l(_m);
    // A mode call made since this bank's mode was read (from another thread, while this step was analysed)
    // has the last word: the status shows its progress (a scan called again starts at 0), and the end of
    // this scan does not put a watch of its own choosing over it. The next bank takes that call up.
    current = _mode_epoch == _epoch_seen;
    if (current) {
      _step = _steps.at();
      _plan_n = _steps.size();  // with the extra steps given so far
    }
    // this step's pilots into the list, less any that is only a strong VTX's copy (pilots.h)
    for (const auto &c : _pilots.add(found, _resume_hz / 1e6))
      KP_LOGI("scan: %.1f MHz taken as a copy of %.1f MHz", c.mhz, c.of_mhz);
  }
  // the analog plan done: HDZero's channels where it saw something wide, then the end
  if (done && current && !start_hdz_steps()) finish_scan();
}

// After a scan: the pilot watched before, if this scan saw it, else the strongest it saw; nothing seen, the one asked
// for all the same; nothing asked for, idle. Not over a mode call made meanwhile.
void Radio::finish_scan() {
  std::lock_guard<std::mutex> l(_m);
  if (_mode_epoch != _epoch_seen) return;
  const WatchPick w = _pilots.watch_after_scan(_resume_hz / 1e6, _resume_kind);
  KP_LOGI("scan: done, %zu pilot(s), %zu extra step(s), %zu HDZero channel(s) tried%s", _pilots.list().size(),
          _scan.given(), _hdz_try.size(), w.mhz > 0 ? (w.kind == Kind::Hdz ? ", watching HDZero" : ", watching") : "");
  if (w.mhz > 0) {
    _watch_hz = w.mhz * 1e6;
    _watch_kind = w.kind;
    _mode = Mode::Watch;
  } else {
    _mode = Mode::Idle;
  }
  _mode_epoch++;
}

void Radio::handle_test(Bank &b) {
  if (std::fabs(b.fs - _test_fs) > 1) return;
  const int64_t t = now_ms();
  if (_test_t0_ms == 0) {
    _test_t0_ms = t;
    _test_last_seq = b.seq;
    _test_gen = b.gen;
    _test_runs = 1;
    KP_LOGI("test: first bank at %.1f MS/s (gen %u)", b.fs / 1e6, b.gen);
  } else if (b.gen != _test_gen) {
    _test_gen = b.gen;  // a stream restart (seq starts over): counted as a run, not as a gap
    _test_runs++;
    KP_LOGW("test: stream restarted (gen %u): %s", b.gen, _rx->status().last_fault.c_str());
  } else if (b.seq != _test_last_seq + 1) {
    _test_gaps++;
  }
  _test_last_seq = b.seq;
  _test_banks++;
  const double el = (t - _test_t0_ms) / 1000.0;
  const double expect = el * b.fs / wsdr::Stream8822b::kBankSamples;
  std::ostringstream o;
  o << "{\"rate_msps\":" << b.fs / 1e6 << ",\"seconds\":" << el << ",\"banks\":" << _test_banks
    << ",\"expected\":" << static_cast<uint64_t>(expect) << ",\"seq_gaps\":" << _test_gaps
    << ",\"stream_runs\":" << _test_runs
    << ",\"restarts\":" << _rx->status().restarts << ",\"queue_dropped\":" << _dropped.load()
    << ",\"done\":" << (el * 1000 >= _test_end_ms ? "true" : "false") << "}";
  std::lock_guard<std::mutex> l(_m);
  _test_result = o.str();
  // (not over a mode call made since this bank's mode was read: as at the end of a scan)
  if (el * 1000 >= _test_end_ms && _mode_epoch == _epoch_seen) {
    KP_LOGI("test: result %s", _test_result.c_str());
    _mode = Mode::Idle;
    _mode_epoch++;
  }
}

}  // namespace kp
