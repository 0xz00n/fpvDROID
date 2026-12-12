#include "hdz_watch.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstdio>
#include <cstring>
#include <ostream>

#include "blocks.h"
#include "hdz_gain.h"
#include "log.h"
#include "stream88xx.h"
#include "tables.h"
#include "thread_placement.h"

namespace kp {

namespace {
using Clock = std::chrono::steady_clock;

constexpr double kFs = 40e6;   // HDZero is only ever watched at 40 MS/s
constexpr int kAvgCycles = 8;  // scattered-pilot cycles the front end's channel estimate averages
// When a frame's lines were taken, from the bank whose symbols completed it: its last line in the symbol that
// completed its stream (the next frame's symbol 2: mode.h TAIL_END), which the equalizer takes half its channel
// window later (FrontEnd look_); its first, the picture's symbols before that (Mode::picture_symbols: 411 in
// 720p60). For the screen's latency (render/latency.h). In symbols of the mode (Mode::symbol_s).
constexpr int kLastLineAgo = 4 * kAvgCycles / 2 - 1;
constexpr int kPopMs = 200;  // how long a thread waits for work before it looks about (at _stop, at its load)

double since_s(Clock::time_point t) { return std::chrono::duration<double>(Clock::now() - t).count(); }
int64_t ms_now() {
  return std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now().time_since_epoch()).count();
}

// One bank of 64-bit words -> int16 I, Q of path A (and of path B, from (*b)[lead] on: its 12-bit values 24 bits
// up, kDmaBothPaths8822b), the 12-bit value x 16 as .cs16 recordings have it. "Is there a path B" is asked once,
// and each layout has its loop through plain pointers: asked at every sample, the loop stays scalar on arm64 (18
// instructions a sample where these are 4, 8 samples a pass).
void unpack16(const std::vector<uint8_t> &data, std::vector<int16_t> &a, std::vector<int16_t> *b, size_t lead) {
  const size_t ns = data.size() / 8;
  a.resize(2 * ns);
  if (b) b->resize(lead + 2 * ns);
  const uint8_t *p = data.data();
  int16_t *pa = a.data();
  if (!b) {
    for (size_t i = 0; i < ns; i++) {
      uint64_t w;
      std::memcpy(&w, p + 8 * i, 8);
      pa[2 * i] = static_cast<int16_t>(wsdr::la_i(w) * 16);
      pa[2 * i + 1] = static_cast<int16_t>(wsdr::la_q(w) * 16);
    }
    return;
  }
  int16_t *pb = b->data() + lead;
  for (size_t i = 0; i < ns; i++) {
    uint64_t w;
    std::memcpy(&w, p + 8 * i, 8);
    pa[2 * i] = static_cast<int16_t>(wsdr::la_i(w) * 16);
    pa[2 * i + 1] = static_cast<int16_t>(wsdr::la_q(w) * 16);
    pb[2 * i] = static_cast<int16_t>(wsdr::la_i(w >> 24) * 16);
    pb[2 * i + 1] = static_cast<int16_t>(wsdr::la_q(w >> 24) * 16);
  }
}

// The share of its time one thread spends working, renewed about once a second for the status.
class Load {
public:
  explicit Load(std::atomic<double> &shown) : _shown(shown) {}
  void add(double busy_s) { _busy += busy_s; }
  // Once a second: the load renewed, and the seconds it was taken over (for whatever else the thread counts at that
  // pace). 0 otherwise.
  double second() {
    const double dt = span_s();
    if (dt < 1) return 0;
    _shown = _busy / dt;
    _busy = 0;
    _t0 = Clock::now();
    return dt;
  }
  double busy_s() const { return _busy; }      // of the span_s() since the load was last renewed
  double span_s() const { return since_s(_t0); }

private:
  std::atomic<double> &_shown;
  double _busy = 0;
  Clock::time_point _t0 = Clock::now();
};

// A frame's picture rows decoded by two threads: the caller and a helper each take the next row not yet taken, so the
// split follows whichever core is faster at the moment and a helper that wakes late costs nothing. A strip of a few
// rows is done by the caller alone (waking the helper is not worth it).
class RowPair {
public:
  // put_back: counts the times the helper was given its cores back (CoreKeeper)
  RowPair(bool fast_cores, std::atomic<uint64_t> &put_back)
      : _helper([this, fast_cores, &put_back] { help(fast_cores, put_back); }) {}
  ~RowPair() {
    {
      std::lock_guard<std::mutex> l(_m);
      _quit = true;
    }
    _cv.notify_all();
    _helper.join();
  }
  // `count` picture rows of a frame, from their own cells (cells[0]: the first row's first) into the picture from the
  // first row's first line (rows do not depend on each other: blocks.h decode_rows). hide: null, or the blocks' ages
  // from the first row's. Back when every row is done.
  void decode(const std::vector<uint8_t> &cells, const hdz::Mode &mode, uint8_t *rgbx, int count, const hdz::Hide *hide) {
    _next = 0;
    _end = count;
    _rgbx = rgbx;
    _mode = &mode;
    _hide = hide;
    if (count <= kHdzStripRows) return rows(cells);
    {
      std::lock_guard<std::mutex> l(_m);
      _job = &cells;
    }
    _cv.notify_all();
    rows(cells);
    std::unique_lock<std::mutex> l(_m);
    _job = nullptr;  // if the helper never woke, this thread did every row
    _cv.wait(l, [&] { return !_helping; });
  }

private:
  void rows(const std::vector<uint8_t> &cells) {
    for (int r; (r = _next.fetch_add(1)) < _end;)
      hdz::decode_rows(*_mode, cells.data(), cells.size(), _rgbx, r, r + 1, nullptr, _hide);
  }
  void help(bool fast_cores, std::atomic<uint64_t> &put_back) {
    boost_thread("hdz decode helper");
    CoreKeeper cores("hdz decode helper", fast_cores);
    auto t_look = Clock::now();
    std::unique_lock<std::mutex> l(_m);
    for (;;) {
      _cv.wait(l, [&] { return _job || _quit; });
      if (!_job) return;
      const std::vector<uint8_t> *cells = _job;
      _job = nullptr, _helping = true;
      l.unlock();
      rows(*cells);
      l.lock();
      _helping = false;
      _cv.notify_all();
      if (since_s(t_look) < 1) continue;
      // once a second, the job's rows handed over: the thread's cores (outside the lock: the next job can come)
      t_look = Clock::now();
      l.unlock();
      if (cores.look()) put_back++;
      l.lock();
    }
  }

  std::mutex _m;
  std::condition_variable _cv;
  const std::vector<uint8_t> *_job = nullptr;  // under _m: a frame the helper has not joined yet
  bool _helping = false, _quit = false;        // under _m
  uint8_t *_rgbx = nullptr;                    // where the frame under way goes, its mode and Hide (set before _job)
  const hdz::Mode *_mode = &hdz::k720p60;
  const hdz::Hide *_hide = nullptr;
  std::atomic<int> _next{0};
  int _end = 0;         // the rows under way: _next up to _end (set before _job)
  std::thread _helper;  // last: it starts with the rest in place
};
}  // namespace

HdzWatch::HdzWatch(const Setup &setup, const Settings &settings, FrameSink frames)
    : _setup(setup), _set(settings), _frames(std::move(frames)), _rs(setup.shift_hz, setup.band), _band(setup.band) {
  if (best()) _active = 0;
  if (two()) _threads.emplace_back([this] { resample_b_loop(); });
  _threads.emplace_back([this] { frontend_loop(); });
  _threads.emplace_back([this] { equalize_loop(); });
  _threads.emplace_back([this] { decode_loop(); });
}

HdzWatch::~HdzWatch() {
  _stop = true;
  _bq.wake(), _fq.wake(), _eq.wake(), _dq.wake();
  for (auto &t : _threads) t.join();
}

// One bank of the watch: unpacked, its level read, the antenna taken (Best), resampled, on to the front end.
std::optional<double> HdzWatch::bank(const std::vector<uint8_t> &words, double t_sampled) {
  unpack16(words, _iq, uses_b() ? &_iq_b : nullptr, kBLead);
  const std::optional<double> level = read_level();
  const size_t pairs = _iq.size() / 2;
  int16_t *const iq_b = uses_b() ? _iq_b.data() + kBLead : nullptr;
  if (best()) {  // one antenna from here on: the one in use, as the front end reads it now (select.h)
    _sel.process(_iq.data(), iq_b, pairs, _fe_locked, _fe_reading);
    _active = _sel.active();
    _switches = _sel.switches();
  }
  // A front end locks only to its own band's symbols, so a watch of the other band never locks: while it has no lock,
  // the band the samples show (dsp/hdz/band.h), and band() tells the radio to make the watch again for it
  if (_fe_locked) _probe.locked();
  else _band = _probe.push(_band, _iq.data(), iq_b, pairs);
  Block blk;
  blk.t_sampled = t_sampled;
  blk.y = _ypool.take();
  blk.y.resize(_rs.capacity(pairs));
  blk.y.resize(_rs.process(_iq.data(), pairs, blk.y.data()));
  if (two()) {  // on to antenna B's resampler (resample_b_loop), which queues it for the front end
    blk.iq_b = std::move(_iq_b);
    _iq_b = _bpool.take();
    _bq.push_waiting(std::move(blk));
  } else {
    to_front_end(std::move(blk));
  }
  return level;
}

// The level of the samples, a stretch at a time. Two antennas share the gain: it follows the stronger, or that one
// would overload.
std::optional<double> HdzWatch::read_level() {
  // every 16th sample (the chip's DC, about 10 of 2048 on path A, is far under HdzGain::kLow)
  const auto add = [](const int16_t *iq, size_t values, double &power) {
    for (size_t i = 0; i + 1 < values; i += 32) {
      const double a = iq[i] / 16.0, q = iq[i + 1] / 16.0;
      power += a * a + q * q;
    }
  };
  add(_iq.data(), _iq.size(), _lv_power);
  if (uses_b()) add(_iq_b.data() + kBLead, _iq.size(), _lv_power_b);
  _lv_samples += _iq.size() / 2;
  if (_lv_samples < HdzGain::kStretchS * kFs) return std::nullopt;
  const double n = static_cast<double>(_lv_samples) / 16;
  const double rms_a = std::sqrt(_lv_power / n), rms_b = std::sqrt(_lv_power_b / n), rms = std::max(rms_a, rms_b);
  _lv_power = _lv_power_b = 0;
  _lv_samples = 0;
  std::lock_guard<std::mutex> l(_sm);
  _level = rms, _level_a = rms_a, _level_b = rms_b;
  return rms;
}

void HdzWatch::to_front_end(Block &&blk) {
  // the front end is behind: its oldest block goes (it locks again), the writer never waits
  _fq.push(std::move(blk), [this](Block &lost, Block &) { recycle(lost); });
}

void HdzWatch::recycle(Block &blk) {
  _ypool.give(std::move(blk.y));
  if (blk.y_b.capacity()) _ypool.give(std::move(blk.y_b));
}

// Antenna B's half of bank(): each block's bank of B through the delay and B's resampler, then the block to the front
// end's queue. A's resampler and this one are made for the same watch and see the same banks, so the two halves of a
// block come out the same length.
void HdzWatch::resample_b_loop() {
  boost_thread("hdz antenna b");
  CoreKeeper cores("hdz antenna b", _setup.fast_cores);
  hdz::Resampler rs(_setup.shift_hz, _setup.band);
  hdz::AntennaPrep prep;
  Load load(_load_b);
  Block blk;
  while (!_stop) {
    if (_bq.pop(blk, kPopMs, _stop)) {
      const auto t0 = Clock::now();
      const size_t pairs = (blk.iq_b.size() - kBLead) / 2;  // (the bank after its room: kBLead)
      const int16_t *const delayed = prep.process_ahead(blk.iq_b.data() + kBLead, pairs);
      blk.y_b = _ypool.take();
      blk.y_b.resize(rs.capacity(pairs));
      rs.process(delayed, pairs, blk.y_b.data());
      blk.y_b.resize(blk.y.size());  // (the same count by construction; the front end reads this many of both)
      _bpool.give(std::move(blk.iq_b));
      to_front_end(std::move(blk));
      load.add(since_s(t0));
    }
    if (load.second() > 0 && cores.look()) _repins++;
  }
}

void HdzWatch::frontend_loop() {
  boost_thread("hdz front end");
  CorePin pin(_setup.fast_cores);
  pin.keep(_set.pin);
  std::shared_ptr<hdz::FrontEnd> fe;  // shared with the batches the equalizer thread still holds
  // fe's status, after every block: for the radio's status, of the moment as the rest of that is (the EVM and the
  // antennas' signal are of the last few ms: a copy renewed every 0.1 s read another stretch of a fading signal, 3 to 8
  // dB of EVM off on a phone's recording, and up to 9 frames short at 90 fps; 2026-12-10, LG G7 bench, where a lock and
  // a copy a block cost nothing its profile could tell); and for Best's selector on the DSP thread (is the antenna in
  // use weak?)
  const auto publish = [this](const hdz::Status &st) {
    {
      std::lock_guard<std::mutex> l(_fm);
      _stat = st;
    }
    _fe_locked = st.locked, _fe_reading = st.ant_snr_db[0];
  };
  Load load(_load_fe);
  auto t_prev = Clock::now(), t_look = t_prev;  // t_look: the thread's core, every 0.1 s
  bool deep = false;  // the queue is half full and that was logged
  bool moved = false;  // Android moved the pinned thread off its core and that was logged
  Block blk;
  while (!_stop) {
    if (_fq.pop(blk, kPopMs, _stop)) {
      const auto ta = Clock::now();
      // A stall, for reading after a flight: a block 20 ms after the one before (they come every 0.2 ms), or the
      // queue half full.
      const double gap = std::chrono::duration<double>(ta - t_prev).count();
      const size_t depth = _fq.size();
      const bool was_deep = deep;
      deep = depth >= (deep ? kFrontEndQueue / 8 : kFrontEndQueue / 2);
      if (fe && (gap >= 0.020 || (deep && !was_deep)))
        KP_LOGW("stall: HDZero front end: %.1f ms since the block before, queue %zu of %zu, busy %.0f of the last %.0f "
                "ms, dropped %llu", gap * 1e3, depth, kFrontEndQueue, load.busy_s() * 1e3, load.span_s() * 1e3,
                (unsigned long long)_fq.dropped());
      t_prev = ta;
      if (!fe) fe = std::make_shared<hdz::FrontEnd>(_setup.shift_hz, kAvgCycles, blk.y_b.empty() ? 1 : 2, _setup.band);
      std::vector<hdz::EqIn> syms = _epool.take();
      syms.clear();
      fe->push_sync(blk.y.data(), blk.y.size(), syms, blk.y_b.empty() ? nullptr : blk.y_b.data());
      publish(fe->status());
      load.add(since_s(ta));
      if (syms.empty()) {
        _epool.give(std::move(syms));
      } else {
        // the equalizer is behind: its oldest batch goes, and the one after it knows that symbols are missing
        _eq.push(Batch{fe, std::move(syms), false, blk.t_sampled}, [this](Batch &lost, Batch &next) {
          _epool.give(std::move(lost.syms));
          next.gap = true;
        });
      }
      recycle(blk);
    } else if (fe) {  // no samples for a while (the stream stalled): the old front end and its status go
      fe.reset();
      publish(hdz::Status{});
    }
    if (since_s(t_look) >= 0.1) {
      t_look = Clock::now();
      if (pin.keep(_set.pin)) {
        _repins++;
        // said once a watch, whatever the other threads' keepers have counted by then, and of the pinned thread
        // only (not pinned: the keeper's own line says each)
        if (pin.core() >= 0 && !moved) {
          moved = true;
          KP_LOGW("radio: HDZero front end thread moved off cpu%d by Android: put back (counted in the status)",
                  pin.core());
        }
      }
    }
    load.second();
  }
}

void HdzWatch::equalize_loop() {
  boost_thread("hdz equalizer");
  CoreKeeper cores("hdz equalizer", _setup.fast_cores);
  Load load(_load_eq);
  uint64_t link_packets = 0;  // of the front end whose data link _osd holds
  const void *link_fe = nullptr;
  std::vector<std::vector<hdz::EqIn>> done;  // batches the front end's equalizer side gave back
  double t_sampled = 0;                      // the batch in hand's
  // The decoder is behind: a strip joins the one before it while that is still queued (its rows follow that one's),
  // and when the queue is full its oldest entry goes.
  const auto join = [this](Cells &ahead, Cells &next) {
    if (ahead.mode != next.mode || ahead.row1 != next.row0) return false;
    ahead.cells.insert(ahead.cells.end(), next.cells.begin(), next.cells.end());
    ahead.row1 = next.row1, ahead.times.t_last = next.times.t_last;
    _cpool.give(std::move(next.cells));
    return true;
  };
  const auto lost = [this](Cells &oldest, Cells &) { _cpool.give(std::move(oldest.cells)); };
  // a frame's picture rows row0 <= r < row1, to the decode thread: their cells, and when their lines were taken (their
  // share of the frame's picture symbols up to the symbol that completed them)
  const hdz::FrontEnd::FrameFn on_cells = [&](const uint8_t *cells, size_t n, const hdz::Mode &mode, int row0, int row1) {
    Cells f{_cpool.take(), &mode, row0, row1, {}};
    f.cells.assign(cells, cells + n);
    if (t_sampled > 0) {
      const double last = t_sampled - kLastLineAgo * mode.symbol_s();
      f.times = {last - mode.picture_symbols() * mode.symbol_s() * (row1 - row0) / mode.rows, last};
    }
    _dq.push_merging(std::move(f), join, lost);
  };
  Batch b;
  while (!_stop) {
    if (_eq.pop(b, kPopMs, _stop)) {
      const auto ta = Clock::now();
      if (b.gap) b.fe->equalize_gap();  // symbols are missing: the frame in progress goes, the next start is awaited
      done.clear();
      t_sampled = b.t_sampled;
      b.fe->set_strips(_set.strips ? kHdzStripRows : 0);
      b.fe->set_doubt(_set.hide);  // (the cells' doubts are for hiding alone)
      b.fe->equalize(std::move(b.syms), on_cells, done);  // (it keeps the batch a few rounds: hdz::EqIn)
      if (const hdz::Osd &o = b.fe->osd(); o.packets != link_packets || b.fe.get() != link_fe) {
        std::lock_guard<std::mutex> l(_sm);
        _osd = o, link_packets = o.packets, link_fe = b.fe.get();
      }
      load.add(since_s(ta));
      b.fe.reset();
      for (auto &v : done) _epool.give(std::move(v));
    }
    if (load.second() > 0 && cores.look()) _repins++;
  }
}

void HdzWatch::decode_loop() {
  boost_thread("hdz decode");
  CoreKeeper cores("hdz decode", _setup.fast_cores);
  // the picture as its rows come (a strip's rows into it, the rest as the frames before left them)
  std::vector<uint8_t> rgbx(size_t(hdz::MAX_W) * hdz::MAX_H * 4);
  const hdz::Mode *shape = nullptr;  // the mode rgbx is laid out in
  // Settings::hide: what each block of rgbx was last shown from and how long it has been kept (blocks.h Hide), while
  // hiding is on
  hdz::HideState hidden;
  bool hiding = false;
  RowPair rows(_setup.fast_cores, _repins);
  hdz::Osd osd;
  Load load(_load_decode);
  uint64_t decoded = 0, decoded_at_last = 0;
  Cells f;
  while (!_stop) {
    if (_dq.pop(f, kPopMs, _stop)) {
      const auto ta = Clock::now();
      const hdz::Mode &m = *f.mode;
      if (&m != shape) std::fill(rgbx.begin(), rgbx.end(), 0), shape = &m;  // another shape: black until its rows come
      const int y0 = 8 * f.row0, y1 = 8 * f.row1;
      const bool hide = _set.hide;
      if (hide && !hiding) hidden.clear();  // hiding just turned on: what it kept is of pictures long gone
      hiding = hide;
      const hdz::Hide h = hide ? hidden.from(m, f.row0) : hdz::Hide{};
      rows.decode(f.cells, m, rgbx.data() + size_t(y0) * m.w * 4, f.row1 - f.row0, hide ? &h : nullptr);
      // the OSD into those lines, as the data link has it now (opaque; every pixel under it is the picture's again each
      // time, a block that is kept too: blocks.h Hide)
      if (_set.osd_shown && _set.osd.has_font()) {
        {
          std::lock_guard<std::mutex> l(_sm);
          osd = _osd;
        }
        _set.osd.draw(osd, rgbx.data(), m.w, m.h, y0, y1);
      }
      _frames(Frame{rgbx.data(), m.w, m.h, y0, y1, f.times});
      if (f.row1 == m.rows) {  // (a frame is counted at its last rows)
        decoded++;
        _last_frame_ms = ms_now();
      }
      load.add(since_s(ta));
      _cpool.give(std::move(f.cells));
    }
    if (const double dt = load.second(); dt > 0) {
      _fps = static_cast<float>((decoded - decoded_at_last) / dt);
      decoded_at_last = decoded;
      if (cores.look()) _repins++;
    }
  }
}

HdzWatch::Status HdzWatch::status() const {
  Status s;
  s.antennas = _setup.antennas;
  s.band = _setup.band;
  s.active = _active;
  s.switches = _switches;
  s.fps = _fps;
  const int64_t last = _last_frame_ms;
  s.frame_age_ms = last < 0 ? -1 : ms_now() - last;
  s.load_b = _load_b, s.load_fe = _load_fe, s.load_eq = _load_eq, s.load_decode = _load_decode;
  s.dropped_fe = _fq.dropped(), s.dropped_eq = _eq.dropped(), s.dropped_decode = _dq.dropped();
  s.repins = _repins;
  {
    std::lock_guard<std::mutex> l(_fm);
    s.fe = _stat;
  }
  std::lock_guard<std::mutex> l(_sm);
  s.level = _level, s.level_a = _level_a, s.level_b = _level_b;
  s.snr_db[0] = s.fe.ant_snr_db[0], s.snr_db[1] = s.fe.ant_snr_db[1];
  if (s.active >= 0 && s.fe.ants > 0) {
    // Best: the front end reads the antenna in use alone. The idle one's figure is an estimate: that reading moved by
    // the two levels' ratio (what the selector compares). None without a reading or a level.
    const double r = s.fe.ant_snr_db[0], lv[2] = {_level_a, _level_b};
    const double idle = r > 0 && lv[0] > 0 && lv[1] > 0 ? r + 20 * std::log10(lv[!s.active] / lv[s.active]) : 0;
    s.snr_db[s.active] = static_cast<float>(r), s.snr_db[!s.active] = static_cast<float>(idle);
  }
  s.undecoded = hdz::undecoded_mode(_osd);
  s.aspect = hdz::picture_aspect(*s.fe.mode, _osd);
  s.link_packets = _osd.packets, s.link_bad = _osd.bad;
  s.osd_cols = _osd.cols, s.osd_rows = _osd.rows;
  // ("BTFL"; ff ff ff ff without one. Bytes off the air: only what a JSON string takes as it is)
  for (int i = 1; i < 5 && _osd.have_status; i++)
    if (const uint8_t c = _osd.status[i]; c > 0x20 && c < 0x7f && c != '"' && c != '\\') s.fc += static_cast<char>(c);
  return s;
}

void HdzWatch::Status::json(std::ostream &o) const {
  const auto num = [](double v) { return std::isfinite(v) ? v : 0.0; };
  const auto yes = [](bool b) { return b ? "true" : "false"; };
  o << ",\"decode_load\":" << num(std::max({load_b, load_fe, load_eq, load_decode}));  // (HdzWatch::load)
  // the decoder's reading of the antenna in use, or of the better of two combined
  if (fe.locked) o << ",\"snr_db\":" << num(std::max(fe.ant_snr_db[0], fe.ant_snr_db[1]));
  // the keys an analog watch's "video" has; locked: a picture is coming
  const bool pic = picture();
  o << ",\"video\":{\"locked\":" << yes(pic) << ",\"holding\":false,\"lock\":" << (pic ? 1 : 0)
    << ",\"std\":\"" << std_name() << "\",\"rate\":" << rate() << ",\"fps\":" << num(fps)
    << ",\"acquisitions\":0,\"losses\":0,\"rephases\":0"
    << ",\"colour\":true,\"evm_db\":" << num(fe.evm_db);
  // the shape to show it at (an analog watch has none: the app's setting gives that)
  if (pic && aspect) o << ",\"aspect\":\"" << aspect << "\"";
  o << "}";
  // of the keys an analog watch's "antennas" has, those the decoder has a figure for
  o << ",\"antennas\":{\"diversity\":\"" << diversity_name(antennas) << "\",\"active\":" << std::max(0, active)
    << ",\"snr_a\":" << num(snr_db[0])
    << ",\"snr_b\":" << num(snr_db[1]) << "}";
  o << ",\"hdz\":{\"locked\":" << yes(fe.locked) << ",\"mode\":\"" << mode_name() << "\",\"decoded\":"
    << yes(!undecoded) << ",\"held\":" << fe.held << ",\"band\":" << hdz::msps(band)
    << ",\"carrier_hz\":" << num(fe.carrier_hz) << ",\"clock_ppm\":" << num(fe.clock_ppm)
    << ",\"evm_db\":" << num(fe.evm_db) << ",\"frames\":" << fe.frames << ",\"dropped\":" << fe.dropped << ",\"fps\":" << num(fps) << ",\"frame_age_ms\":" << frame_age_ms
    << ",\"ant_snr_db\":[" << num(snr_db[0]) << "," << num(snr_db[1]) << "],\"antennas\":"
    << (antennas == Diversity::Off ? 1 : 2) << ",\"active\":" << active << ",\"switches\":" << switches
    << ",\"level\":" << num(level) << ",\"level_a\":" << num(level_a) << ",\"level_b\":" << num(level_b)
    << ",\"fe_load\":" << num(load_fe) << ",\"eq_load\":" << num(load_eq) << ",\"decode_load\":" << num(load_decode)
    << ",\"resample_b\":" << num(load_b) << ",\"fe_dropped\":" << dropped_fe << ",\"eq_dropped\":" << dropped_eq
    << ",\"decode_dropped\":" << dropped_decode << ",\"repins\":" << repins << "}";
  o << ",\"link\":{\"packets\":" << link_packets << ",\"bad\":" << link_bad << ",\"fc\":\"" << fc
    << "\",\"cols\":" << osd_cols << ",\"rows\":" << osd_rows << "}";
}

std::string HdzWatch::Status::log() const {
  char s[512];
  const std::string shape = picture() && aspect ? std::string(" ") + aspect : "";  // "locked 1080p30 16:9"
  std::snprintf(s, sizeof s,
                "antennas %d%s, level %.0f (a %.0f b %.0f), load b %.0f%% front end %.0f%% equalize %.0f%% decode "
                "%.0f%%, dropped front end %llu equalize %llu decode %llu, re-pins %llu, %s %s%s carrier %.0f Hz clock %.1f "
                "ppm evm %.1f dB, frames %llu dropped %llu, fps %.0f, link packets %llu bad %llu",
                antennas == Diversity::Off ? 1 : 2, active < 0 ? "" : active ? " (best: B)" : " (best: A)", level,
                level_a, level_b, load_b * 100, load_fe * 100, load_eq * 100, load_decode * 100,
                (unsigned long long)dropped_fe, (unsigned long long)dropped_eq, (unsigned long long)dropped_decode,
                (unsigned long long)repins, fe.locked ? "locked" : "searching", mode_name(),
                undecoded ? " (not decoded)" : shape.c_str(),
                fe.carrier_hz, fe.clock_ppm, fe.evm_db,
                (unsigned long long)fe.frames, (unsigned long long)fe.dropped, fps, (unsigned long long)link_packets,
                (unsigned long long)link_bad);
  return s;
}

}  // namespace kp
