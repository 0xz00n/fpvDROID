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
#include "radio_clock.h"
#include "thread_load.h"
#include "thread_placement.h"

namespace kp {

namespace {
using Clock = std::chrono::steady_clock;

constexpr double kFs = 40e6;  // HDZero is only ever watched at 40 MS/s
// When a frame's lines were taken, from the bank whose symbols completed it: its last line in the symbol that
// completed its stream (the next frame's symbol 2: mode.h TAIL_END), which the equalizer takes so many symbols
// later; its first, the picture's symbols before that (Mode::picture_symbols: 411 in
// 720p60). For the screen's latency (render/latency.h). In symbols of the mode (Mode::symbol_s).
constexpr int kLastLineAgo = hdz::kLook;
constexpr int kPopMs = 200;  // how long a thread waits for work before it looks about (at _stop, at its load)


// One bank of 64-bit words -> int16 I, Q of path A (and of path B: its 12-bit values 24 bits up, kDmaBothPaths),
// the 12-bit value x 16 as .cs16 recordings have it. "Is there a path B" is asked once, and each layout has its loop
// through plain pointers: asked at every sample, the loop stays scalar on arm64 (18 instructions a sample where these
// are 4, 8 samples a pass).
void unpack16(const uint8_t *p, size_t ns, std::vector<int16_t> &a, std::vector<int16_t> *b) {
  a.resize(2 * ns);
  if (b) b->resize(2 * ns);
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
  int16_t *pb = b->data();
  for (size_t i = 0; i < ns; i++) {
    uint64_t w;
    std::memcpy(&w, p + 8 * i, 8);
    pa[2 * i] = static_cast<int16_t>(wsdr::la_i(w) * 16);
    pa[2 * i + 1] = static_cast<int16_t>(wsdr::la_q(w) * 16);
    pb[2 * i] = static_cast<int16_t>(wsdr::la_i(w >> 24) * 16);
    pb[2 * i + 1] = static_cast<int16_t>(wsdr::la_q(w >> 24) * 16);
  }
}

// A frame's picture rows decoded by two threads: the caller and a helper each take the next rows not yet taken,
// blocks.h kHideRows at a time, so the split follows whichever core is faster at the moment and a helper that wakes late
// costs nothing. A strip of a few rows is done by the caller alone (waking the helper is not worth it).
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
  // first row's first line. hide: null, or what is kept of the blocks from the first row's. Back when every row is done.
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
    for (int r; (r = _next.fetch_add(hdz::kHideRows)) < _end;)
      hdz::decode_rows(*_mode, cells.data(), cells.size(), _rgbx, r, std::min(r + hdz::kHideRows, _end), nullptr, _hide);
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

static_assert(kHdzStripRows % hdz::kHideRows == 0, "a picture in strips is the one its whole frame gives (blocks.h)");

// The decode thread's picture as its rows come: a strip's rows into it, the rest as the frames before left them.
// The keeper (the DVR) may take a finished picture and give other storage for the next (PictureInHand), which holds
// a picture long gone: the frames then say that the lines below theirs are in the picture kept (Frame::rest), and
// rows the stream skips are taken from it.
class Picture {
public:
  // Rows of mode m, lines [y0, y1) of its picture, are about to be decoded: where they go. Another mode than the
  // last: black until its rows come.
  uint8_t *rows(const hdz::Mode &m, int y0, int y1) {
    const size_t line = size_t(m.w) * 4;
    if (&m != _shape) {
      _p.now->assign(line * m.h, 0);
      _p.before.reset();
      _shape = &m, _drawn = 0, _topped = false;
    }
    if (y0 > _drawn) _p.keep(_drawn, y0, line);  // rows the stream skipped, or the top a swap left
    if (y0 < _drawn && _p.before) {  // the frame before was given up after rows of its own: they are here, not in the
      _p.keep(_drawn, m.h, line);    // picture kept, so the lines below them come here as well
      _p.finished();
      _drawn = m.h;
    }
    _topped |= y0 == 0;
    _drawn = std::max(_drawn, y1);
    return _p.now->data() + y0 * line;
  }
  // The frame of those rows, once decoded. finished: they are the picture's last.
  Frame frame(const hdz::Mode &m, int y0, int y1, const LineTimes &times, bool finished) {
    if (finished) _p.finished();
    return Frame{_p.now->data(), m.w, m.h, y0, y1, times, _p.rest()};
  }
  // The finished picture to the keeper, if there is one, after the sink has had its frame f. Not one that still has
  // some of a new mode's black in it.
  void offer(const PictureKeeper &keep, const Frame &f) {
    if (keep && _topped && _p.offer(keep, f)) _drawn = 0;
  }

private:
  PictureInHand _p{std::make_shared<std::vector<uint8_t>>(size_t(hdz::MAX_W) * hdz::MAX_H * 4), {}};
  const hdz::Mode *_shape = nullptr;  // the mode the picture is laid out in
  int _drawn = 0;        // lines [0, _drawn) are the stream's since the keeper last took a picture, or the mode was set
  bool _topped = false;  // the picture has had its top rows since the mode was set: whole once its last rows come
};
}  // namespace

HdzWatch::HdzWatch(const Setup &setup, const Settings &settings, FrameSink frames, PictureKeeper keep)
    : _setup(setup), _set(settings), _frames(std::move(frames)), _keep(std::move(keep)),
      _rs(setup.shift_hz, setup.band, hdz::kDcCornerHz), _band(setup.band) {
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

// One bank of the watch: what came of it on to the front end, and placeholders for what did not, the banks lost before
// it and its own holes (BankHoles::runs: a bank without holes is one run, all of it). A hole is lost samples like any
// others: the front end is told of them the same way, and neither the level nor Best's selector nor the band's probe
// is shown them.
HdzLevel::Looked HdzWatch::bank(const std::vector<uint8_t> &words, double t_sampled, uint64_t missing, BankHoles holes) {
  const size_t pairs = words.size() / 8;
  fill_lost(missing, pairs, t_sampled);
  HdzLevel::Looked level;
  uint32_t seed = static_cast<uint32_t>(_holed);
  holes.runs(pairs, [&](size_t from, size_t to, bool hole) {
    const double t = t_sampled - static_cast<double>(pairs - to) / kFs;  // when the run's last sample was taken
    if (!hole) level += came(words.data() + 8 * from, to - from, t);
    else if (_setup.fill_lost) stand_in(to - from, t, seed);
  });
  if (holes && _setup.fill_lost && ++_holed % 256 == 1)
    KP_LOGI("radio: hdz %llu banks with holes stood in for", static_cast<unsigned long long>(_holed));
  return level;
}

// `pairs` samples that came, in their 64-bit words: unpacked, their level read, the antenna taken (Best), resampled, on
// to the front end.
HdzLevel::Looked HdzWatch::came(const uint8_t *words, size_t pairs, double t_sampled) {
  unpack16(words, pairs, _iq, uses_b() ? &_iq_b : nullptr);
  const HdzLevel::Looked level = read_level();
  int16_t *const iq_b = uses_b() ? _iq_b.data() : nullptr;
  if (best()) {  // one antenna from here on: the one in use, as the front end reads it now (select.h)
    _sel.process(_iq.data(), iq_b, pairs, _fe_locked, _fe_reading);
    _active = _sel.active();
    for (int t = 0; t < 2; t++) _signal[t] = static_cast<float>(_sel.signal(t));
    _switches = _sel.switches();
  }
  // A front end locks only to its own band's symbols, so a watch of the other band never locks: while it has no lock,
  // the band the samples show (dsp/hdz/band.h), and band() tells the radio to make the watch again for it
  if (_fe_locked) _probe.locked();
  else _band = _probe.push(_band, _iq.data(), iq_b, pairs);
  send_bank(pairs, t_sampled, false);
  return level;
}

void HdzWatch::fill_lost(uint64_t missing, size_t pairs, double t_sampled) {
  if (!_setup.fill_lost || missing == 0 || pairs == 0 || missing > hdz::kLostMost / pairs) return;
  uint32_t seed = static_cast<uint32_t>(_filled);
  for (uint64_t k = 0; k < missing; k++) stand_in(pairs, t_sampled, seed);
  _filled += missing;
  if (_filled % 256 < missing) KP_LOGI("radio: hdz %llu lost banks stood in for", static_cast<unsigned long long>(_filled));
}

// `pairs` samples that never came: placeholders in their place, on to the front end as such.
void HdzWatch::stand_in(size_t pairs, double t_sampled, uint32_t &seed) {
  _iq.resize(2 * pairs);
  hdz::placeholders(_iq.data(), _iq.size(), seed);
  if (uses_b()) {
    _iq_b.resize(2 * pairs);
    hdz::placeholders(_iq_b.data(), _iq_b.size(), seed);
  }
  send_bank(pairs, t_sampled, true);
}

void HdzWatch::send_bank(size_t pairs, double t_sampled, bool lost) {
  Block blk;
  blk.t_sampled = t_sampled;
  blk.y = _ypool.take();
  blk.lost = _rs.process(_iq.data(), pairs, blk.y, lost);
  if (two()) {  // on to antenna B's resampler (resample_b_loop), which queues it for the front end
    blk.iq_b = std::move(_iq_b);
    _iq_b = _bpool.take();
    _bq.push_waiting(std::move(blk));
  } else {
    to_front_end(std::move(blk));
  }
}

// The bank's level sums (HdzLevel), into the status's stretch.
HdzLevel::Looked HdzWatch::read_level() {
  const HdzLevel::Looked l = HdzLevel::look(_iq.data(), uses_b() ? _iq_b.data() : nullptr, _iq.size() / 2);
  _lv.add(l);
  if (const std::optional<HdzLevel::Read> r = _lv.stretch(kFs)) {
    std::lock_guard<std::mutex> lk(_sm);
    _level = r->rms(), _level_a = r->a, _level_b = r->b;
  }
  return l;
}

void HdzWatch::to_front_end(Block &&blk) {
  // the front end is behind: its oldest block goes (it locks again), the writer never waits
  _fq.push(std::move(blk), [this](Block &lost, Block &) { recycle(lost); });
}

void HdzWatch::recycle(Block &blk) {
  _ypool.give(std::move(blk.y));
  if (two()) _ypool.give(std::move(blk.y_b));
}

// Antenna B's half of bank(): each block's bank of B through B's resampler, then the block to the front end's queue. A's
// resampler and this one are made for the same watch and see the same banks, so the two halves of a block come out the
// same length.
void HdzWatch::resample_b_loop() {
  boost_thread("hdz antenna b");
  CoreKeeper cores("hdz antenna b", _setup.fast_cores);
  hdz::Resampler rs(_setup.shift_hz, _setup.band, hdz::kDcCornerHz);
  Load load(_load_b);
  Block blk;
  while (!_stop) {
    if (_bq.pop(blk, kPopMs, _stop)) {
      const auto t0 = Clock::now();
      const size_t pairs = blk.iq_b.size() / 2;
      blk.y_b = _ypool.take();
      rs.process(blk.iq_b.data(), pairs, blk.y_b, blk.lost.n > 0);  // (as many as blk.y by construction)
      _bpool.give(std::move(blk.iq_b));
      to_front_end(std::move(blk));
      load.add(since_s(t0));
    }
    if (cores.look(load.second() > 0, _bq.size() > kBQueue / 2)) _repins++;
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
      if (!fe) {
        fe = std::make_shared<hdz::FrontEnd>(_setup.shift_hz, two() ? 2 : 1, _setup.band);
        std::lock_guard<std::mutex> l(_sm);
        fe->set_osd(_osd);  // (after a stall: the OSD stays on the picture)
      }
      std::vector<hdz::EqIn> syms = _epool.take();
      syms.clear();
      fe->push_sync(blk.y, syms, two() ? &blk.y_b : nullptr, blk.lost);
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
  uint64_t link_packets = 0;  // _osd's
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
      if (const hdz::Osd &o = b.fe->osd(); o.packets != link_packets) {
        std::lock_guard<std::mutex> l(_sm);
        _osd = o, link_packets = o.packets;
      }
      load.add(since_s(ta));
      b.fe.reset();
      for (auto &v : done) _epool.give(std::move(v));
    }
    if (cores.look(load.second() > 0, _eq.size() > kBehind)) _repins++;
  }
}

void HdzWatch::decode_loop() {
  boost_thread("hdz decode");
  CoreKeeper cores("hdz decode", _setup.fast_cores);
  Picture picture;
  // Settings::hide: what each block of the picture was last shown from and how long it has been kept (blocks.h Hide),
  // while hiding is on
  hdz::HideState hidden;
  bool hiding = false;
  RowPair rows(_setup.fast_cores, _repins);
  hdz::Osd osd;
  OsdLayer osd_layer;  // ... as the layer over the pictures
  Load load(_load_decode);
  uint64_t decoded = 0, decoded_at_last = 0;
  Cells f;
  while (!_stop) {
    if (_dq.pop(f, kPopMs, _stop)) {
      const auto ta = Clock::now();
      const hdz::Mode &m = *f.mode;
      const int y0 = 8 * f.row0, y1 = 8 * f.row1;
      uint8_t *const into = picture.rows(m, y0, y1);
      const bool hide = _set.hide;
      if (hide && !hiding) hidden.clear();  // hiding just turned on: what it kept is of pictures long gone
      hiding = hide;
      hdz::Hide h = hide ? hidden.from(m, f.row0, f.row1) : hdz::Hide{};
      if (hide) h.count = &_judged;
      rows.decode(f.cells, m, into, f.row1 - f.row0, hide ? &h : nullptr);
      const bool finished = f.row1 == m.rows;
      Frame out = picture.frame(m, y0, y1, f.times, finished);
      if (_set.osd_shown) {  // the OSD over it, as the data link has it now (none without a font)
        {
          std::lock_guard<std::mutex> l(_sm);
          osd = _osd;
        }
        out.layer = osd_layer.update(_set.osd, osd);
      }
      _frames(out);
      if (finished) {  // (a frame is counted at its last rows)
        decoded++;
        _last_frame_ms = now_ms();
        picture.offer(_keep, out);
      }
      load.add(since_s(ta));
      _cpool.give(std::move(f.cells));
    }
    const double dt = load.second();
    if (cores.look(dt > 0, _dq.size() > 1)) _repins++;  // (a strip or a frame waits as a rule, two when it is behind)
    if (dt > 0) {
      _fps = static_cast<float>((decoded - decoded_at_last) / dt);
      decoded_at_last = decoded;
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
  s.frame_age_ms = last < 0 ? -1 : now_ms() - last;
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
    // how much further the other's signal is over its own noise (what the selector goes by). None without a reading or a
    // signal.
    const float r = s.fe.ant_snr_db[0], used = _signal[s.active], idle = _signal[!s.active];
    s.snr_db[s.active] = r;
    s.snr_db[!s.active] = r > 0 && used > 0 && idle > 0 ? std::max(0.f, r + 10 * std::log10(idle / used)) : 0;
  }
  s.undecoded = hdz::undecoded_mode(_osd);
  s.aspect = hdz::picture_aspect(*s.fe.mode, _osd);
  s.link_packets = _osd.packets, s.link_bad = _osd.bad;
  s.blocks = _judged.blocks.load(std::memory_order_relaxed), s.bad_blocks = _judged.bad.load(std::memory_order_relaxed);
  s.osd_cols = _osd.cols, s.osd_rows = _osd.rows;
  // ("BTFL"; ff ff ff ff without one. Bytes off the air: only what a JSON string takes as it is)
  for (int i = 1; i < 5 && _osd.have_status; i++)
    if (const uint8_t c = _osd.status[i]; c > 0x20 && c < 0x7f && c != '"' && c != '\\') s.fc += static_cast<char>(c);
  return s;
}

void HdzWatch::Status::json(std::ostream &o) const {
  const auto num = [](double v) { return std::isfinite(v) ? v : 0.0; };
  const auto yes = [](bool b) { return b ? "true" : "false"; };
  o << ",\"decode_load\":" << num(load());
  if (const auto db = snr()) o << ",\"snr_db\":" << num(*db);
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
    << ",\"decode_dropped\":" << dropped_decode << ",\"repins\":" << repins << ",\"blocks\":" << blocks
    << ",\"bad_blocks\":" << bad_blocks << "}";
  o << ",\"link\":{\"packets\":" << link_packets << ",\"bad\":" << link_bad << ",\"fc\":\"" << fc
    << "\",\"cols\":" << osd_cols << ",\"rows\":" << osd_rows << "}";
}

std::string HdzWatch::Status::log() const {
  char s[512];
  const std::string shape = picture() && aspect ? std::string(" ") + aspect : "";  // "locked 1080p30 16:9"
  std::snprintf(s, sizeof s,
                "antennas %d%s, level %.0f (a %.0f b %.0f), load b %.0f%% front end %.0f%% equalize %.0f%% decode "
                "%.0f%%, dropped front end %llu equalize %llu decode %llu, re-pins %llu, %s %s%s carrier %.0f Hz clock %.1f "
                "ppm evm %.1f dB, frames %llu dropped %llu, fps %.0f, blocks %llu received badly %llu, link packets %llu "
                "bad %llu",
                antennas == Diversity::Off ? 1 : 2, active < 0 ? "" : active ? " (best: B)" : " (best: A)", level,
                level_a, level_b, load_b * 100, load_fe * 100, load_eq * 100, load_decode * 100,
                (unsigned long long)dropped_fe, (unsigned long long)dropped_eq, (unsigned long long)dropped_decode,
                (unsigned long long)repins, fe.locked ? "locked" : "searching", mode_name(),
                undecoded ? " (not decoded)" : shape.c_str(),
                fe.carrier_hz, fe.clock_ppm, fe.evm_db,
                (unsigned long long)fe.frames, (unsigned long long)fe.dropped, fps, (unsigned long long)blocks,
                (unsigned long long)bad_blocks, (unsigned long long)link_packets, (unsigned long long)link_bad);
  return s;
}

}  // namespace kp
