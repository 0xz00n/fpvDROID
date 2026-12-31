// A stand-in for wsdr::Receiver that plays a recording back as a live, tunable 8812BU (kp_sim only).
// The recording's VTX stays at its real frequency: tuning elsewhere moves it in the band, and a step far
// from it shows only noise. Bank pacing is real time. Env: KP_SIM_FILE (.cs16 or .pk48, iq_file.h, 40 MS/s; centred where its .json
// says, recording_meta.h, else on 5770 MHz).
// RxSettings::centre is honoured like the chip does (the hardware centre moves beside the pilot, shift_hz = freq -
// centre, and the recording moves with the centre). Path B is a second antenna for the combiner as the 8812BU
// delivers one: the same signal turned by 90 degrees at half amplitude, with noise of its own, and as many ns ahead
// of path A as KP_SIM_LEAD_NS says (whole samples, 0 to 16; default 0, as on the 0bda:b812 adapters measured on
// video: combine.h). KP_SIM_LEAD_NS=146 is wifi-sdr's figure (6 samples at 40 MS/s, 3 at 20 MS/s: FINDINGS.md,
// "8822B dual-path tap"), an offset for the combiner to find; a combiner that adds the two as they come loses the
// colour on it.
// KP_SIM_DROP_EVERY=N loses every Nth bank the way the adapter's stream drops one it collected too late: not
// delivered, counted in RxStatus::drops, and BankMeta::seq steps over it (BankMeta::gap says by how much).
// KP_SIM_HOLES_EVERY=N hands every Nth bank on with a quarter or two of it lost on the way, zeros there, as the
// stream does (wifi-sdr BankMeta::holes; counted in RxStatus::holed), the patterns of one and two holes in turn.
// KP_SIM_RESTART_EVERY_MS=N ends each run of the stream after N ms the way a fault does: counted in
// RxStatus::restarts, and the next run starts with a new BankMeta::gen and seq 0. With KP_SIM_PORT_RESETS set, each is
// one for a reset of the adapter's USB port (RxStatus::port_resets). With KP_SIM_SILENT_40 set no bank ever comes at
// 40 MS/s, as on a phone whose USB does not carry it.
// As with the adapter, a new gain alone takes effect while the stream runs, each bank stamped with it, and a setting that
// changes nothing does nothing. The recording is played at its own level whatever the gain; with KP_SIM_GAIN_DB=G it was
// taken at G dB, and its samples follow the gain from there, up to the 12 bits' ends: for the app's own gain
// (gain_control.h) to be seen at work.
#include <algorithm>
#include <chrono>
#include <cmath>
#include <complex>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <random>
#include <string>
#include <thread>
#include <tuple>
#include <vector>

#include "bank_holes.h"
#include "iq_file.h"
#include "receiver.h"
#include "mt_card.h"  // for the Receiver's destructor; behind receiver.h, whose libusb.h has ssize_t on Windows
#include "recording_meta.h"
#include "stream88xx.h"

namespace wsdr {

const char *rx_state_name(RxState s) {
  switch (s) {
  case RxState::Closed: return "closed";
  case RxState::Opening: return "opening";
  case RxState::Starting: return "starting";
  case RxState::Streaming: return "streaming";
  case RxState::Lost: return "lost";
  case RxState::Error: return "error";
  }
  return "?";
}

const char *rx_gave_up_name(RxGaveUp g) {
  switch (g) {
  case RxGaveUp::None: return "none";
  case RxGaveUp::AdapterLost: return "adapter_lost";
  case RxGaveUp::StreamFailing: return "stream_failing";
  case RxGaveUp::RetuneFailing: return "retune_failing";
  case RxGaveUp::ReopenFailed: return "reopen_failed";
  case RxGaveUp::Wedged: return "wedged";
  }
  return "?";
}

namespace {
struct Sim {
  std::vector<int16_t> rec;  // I,Q (value << 4)
  size_t pos = 0;
  double rec_centre = 5770e6;
  unsigned drop_every = 0;        // KP_SIM_DROP_EVERY
  unsigned holes_every = 0;       // KP_SIM_HOLES_EVERY
  unsigned restart_every_ms = 0;  // KP_SIM_RESTART_EVERY_MS
  bool port_resets = false;       // KP_SIM_PORT_RESETS
  bool silent_40 = false;         // KP_SIM_SILENT_40
  double lead_b = 0;              // KP_SIM_LEAD_NS: path B ahead of path A, seconds
  double taken_db = -1;           // KP_SIM_GAIN_DB: the gain the recording was taken at (< 0: played as it is)
};
Sim *g_sim = nullptr;
}  // namespace

Receiver::Receiver(Logger_t log) : _log(std::move(log)) {}
Receiver::~Receiver() { close(); }

void Receiver::set_state(RxState s, const std::string &err, RxGaveUp g) {
  std::lock_guard<std::mutex> l(_m);
  _st.state = s;
  _st.error = err;
  if (g != RxGaveUp::None) _st.gave_up = g;
}

void Receiver::open(uint16_t pid, const RxSettings &initial, int, const std::string &, int) {
  const char *f = std::getenv("KP_SIM_FILE");
  if (!f) throw std::runtime_error("KP_SIM_FILE not set");
  kp::IqFile fp;
  if (!fp.open(f)) throw std::runtime_error(std::string("cannot open ") + f);
  g_sim = new Sim;
  const size_t pairs = static_cast<size_t>(std::min<uint64_t>(fp.pairs(), 40000000ull * 3));  // up to 3 s
  g_sim->rec.resize(2 * pairs);
  if (fp.read(g_sim->rec.data(), pairs) != pairs) throw std::runtime_error("short read");
  const double centre = kp::read_recording_meta(f, 40e6).centre;  // kp_gen's, the app's, wsdr_probe's
  if (!std::isnan(centre)) g_sim->rec_centre = centre;
  if (const char *d = std::getenv("KP_SIM_DROP_EVERY")) g_sim->drop_every = static_cast<unsigned>(std::atoi(d));
  if (const char *d = std::getenv("KP_SIM_HOLES_EVERY")) g_sim->holes_every = static_cast<unsigned>(std::atoi(d));
  if (const char *d = std::getenv("KP_SIM_RESTART_EVERY_MS"))
    g_sim->restart_every_ms = static_cast<unsigned>(std::atoi(d));
  g_sim->port_resets = std::getenv("KP_SIM_PORT_RESETS") != nullptr;
  g_sim->silent_40 = std::getenv("KP_SIM_SILENT_40") != nullptr;
  if (const char *d = std::getenv("KP_SIM_LEAD_NS")) g_sim->lead_b = std::max(0.0, std::atof(d)) * 1e-9;
  if (const char *d = std::getenv("KP_SIM_GAIN_DB")) g_sim->taken_db = std::atof(d);
  _set = initial;
  _caps = {};
  _caps.pid = pid;
  _caps.superspeed = std::getenv("KP_SIM_USB2") == nullptr;
  _caps.chip = "SIM (recording)";
  _caps.paths = 2;  // path B below, as the 8812BU has it
  _caps.gain_max = 49;
  _caps.min_rate_sel = _caps.superspeed ? 1 : 4;
  _open = true;
  set_state(RxState::Starting);
}

void Receiver::close() {
  stop();
  _open = false;
  delete g_sim;
  g_sim = nullptr;
}

void Receiver::start(BankSink sink) {
  _sink = std::move(sink);
  _active = true;
  _worker = std::thread([this] { worker(); });
}

void Receiver::stop() {
  _active = false;
  if (_worker.joinable()) _worker.join();
}

void Receiver::set(const RxSettings &s) {
  std::lock_guard<std::mutex> l(_m);
  const auto stream = [](const RxSettings &x) { return std::tuple(x.freq, x.centre, x.rate_sel, x.agc, x.depth); };
  if (stream(s) != stream(_set)) _restart = true;  // (else: at most the gain, which the running stream takes up)
  _set = s;
}

RxSettings Receiver::settings() const {
  std::lock_guard<std::mutex> l(_m);
  return _set;
}

RxStatus Receiver::status() const {
  std::lock_guard<std::mutex> l(_m);
  RxStatus s = _st;
  s.running = _active;
  return s;
}

void Receiver::worker() {
  std::mt19937 rng(7);
  std::normal_distribution<float> nd(0, 1);
  const size_t N = Stream8822b::kBankSamples;
  std::vector<uint8_t> bank(N * 8);
  // path B's own noise, from a table: the thread has no time for a second pair of Gaussian draws per sample, and
  // path A's draws must stay as they are (a watch without the combiner decodes the same frames as ever)
  std::vector<float> nb(4096);
  {
    std::mt19937 rb(11);
    for (auto &v : nb) v = nd(rb);
  }
  uint32_t xs = 2463534242u;
  std::vector<std::complex<float>> clean(N + 16);  // the bank before noise, and the next samples path B is ahead by
  uint64_t seq = 0, run_banks = 0;
  uint32_t gap = 0;  // banks lost just before the next one delivered (BankMeta::gap)
  double ph = 0;
  auto t_next = std::chrono::steady_clock::now(), t_run = t_next;  // the next bank's time; when this run began
  RxSettings s;
  BankMeta m;
  bool first = true;
  // (KP_SIM_USB2) a USB 2 link: faster than 5 MS/s it comes in bursts, a bank and then what shipping it takes, where those
  // are asked for, and is not to be had where they are not
  double burst_us = 0;  // from one to the next (wifi-sdr's 579 a second at 40 MS/s, 516 at 20); 0: in a row
  while (_active) {
    bool restart;
    {
      std::lock_guard<std::mutex> l(_m);
      restart = _restart || first;
      _restart = false;
      s = _set;
      if (!restart && g_sim->restart_every_ms &&
          std::chrono::steady_clock::now() - t_run >= std::chrono::milliseconds(g_sim->restart_every_ms)) {
        restart = true;
        _st.restarts++;
        _st.port_resets += g_sim->port_resets;
        _st.last_fault = "simulated fault (KP_SIM_RESTART_EVERY_MS)";
      }
    }
    if (restart) {
      if (!first) std::this_thread::sleep_for(std::chrono::milliseconds(150));  // retune + stream restart
      first = false;
      if (!_caps.superspeed && !s.allow_gapped) s.rate_sel = std::max(s.rate_sel, _caps.min_rate_sel);
      burst_us = _caps.superspeed || s.rate_sel >= _caps.min_rate_sel ? 0 : s.rate_sel == 1 ? 1727 : 1938;
      m = {};
      m.gapped = burst_us > 0;
      m.gen = ++_gen;
      m.fs = rate_of(s.rate_sel);
      // the chip's 40 MHz channels put the centre on the 5 MHz grid, nearest RxSettings::centre if one is set
      m.centre_hz = std::lround((s.centre > 0 ? s.centre : s.freq) / 5e6) * 5e6;
      m.shift_hz = s.freq - m.centre_hz;
      seq = 0;
      run_banks = 0;
      gap = 0;
      t_next = t_run = std::chrono::steady_clock::now();
      std::lock_guard<std::mutex> l(_m);
      _st.state = RxState::Streaming;
      _st.fs = m.fs;
      _st.centre_hz = m.centre_hz;
      _st.gen = m.gen;
    }
    if (g_sim->silent_40 && m.fs == 40e6) {
      std::this_thread::sleep_for(std::chrono::milliseconds(5));
      continue;
    }
    // each bank stamped with the gain it was taken at, as wifi-sdr does on its 0.95 dB steps (none with the chip's own
    // gain control)
    m.gain_db = s.agc ? -1 : std::lround(s.gain_db / 0.95) * 0.95;
    const float scale =
        g_sim->taken_db < 0 || s.agc ? 1.f : static_cast<float>(std::pow(10, (m.gain_db - g_sim->taken_db) / 20));
    // the recording at 40 MS/s, moved by (rec centre - hw centre); decimated naively for lower rates
    const int dec = static_cast<int>(std::lround(40e6 / m.fs));
    const double move = g_sim->rec_centre - m.centre_hz;
    const bool visible = std::fabs(move) < 30e6;
    const std::complex<float> rot(static_cast<float>(std::cos(2 * M_PI * move / 40e6)),
                                  static_cast<float>(std::sin(2 * M_PI * move / 40e6)));
    std::complex<float> lo(static_cast<float>(std::cos(ph)), static_cast<float>(std::sin(ph)));
    // below 20 MS/s without the narrow channel the chip hands on every so many samples of its 20 MHz band: folded
    const bool fold = !s.narrow && m.fs < 20e6;
    // one output sample, before noise
    const auto next = [&](size_t &pos, std::complex<float> &osc) {
      float re = 0, im = 0;
      for (int k = 0; k < dec; k++) {
        const size_t p = pos;
        pos = (pos + 2) % g_sim->rec.size();
        if (visible && (!fold || k == 0)) {
          const std::complex<float> x(g_sim->rec[p] / 16.f, g_sim->rec[p + 1] / 16.f);
          const auto y = x * osc;
          re += y.real();
          im += y.imag();
        }
        osc *= rot;
      }
      const float n = fold ? 1 : static_cast<float>(dec);
      const auto bits = [&](float v) { return std::clamp(v / n * scale, -2030.f, 2030.f); };
      return std::complex<float>(bits(re), bits(im));
    };
    for (size_t i = 0; i < N; i++) clean[i] = next(g_sim->pos, lo);
    ph = std::arg(lo);
    // path B runs ahead: its last samples of this bank are the first of the next one (looked at, not consumed)
    const size_t lead = std::min<size_t>(static_cast<size_t>(std::lround(g_sim->lead_b * m.fs)), 16);  // clean's spare
    {
      size_t pos = g_sim->pos;
      std::complex<float> osc = lo;
      for (size_t i = 0; i < lead; i++) clean[N + i] = next(pos, osc);
    }
    for (size_t i = 0; i < N; i++) {
      const float re = clean[i].real() + 3 * nd(rng);  // a little noise so empty steps have a floor
      const float im = clean[i].imag() + 3 * nd(rng);
      const int ai = static_cast<int>(std::lround(re)), aq = static_cast<int>(std::lround(im));
      const uint64_t li = static_cast<uint64_t>(ai & 0xFFF);
      const uint64_t lq = static_cast<uint64_t>(aq & 0xFFF);
      // path B (kDmaBothPaths: I [35:24], Q [47:36]) = j * A / 2, `lead` samples on, plus its own noise
      // (rounded by hand: two more calls of lround per sample are time this thread does not have)
      xs ^= xs << 13, xs ^= xs >> 17, xs ^= xs << 5;
      const std::complex<float> b = clean[i + lead];
      const float fi = -0.5f * b.imag() + 3 * nb[xs & 4095], fq = 0.5f * b.real() + 3 * nb[(xs >> 12) & 4095];
      const int pi = static_cast<int>(fi + (fi < 0 ? -0.5f : 0.5f));
      const int pq = static_cast<int>(fq + (fq < 0 ? -0.5f : 0.5f));
      const uint64_t bi = static_cast<uint64_t>(pi & 0xFFF);
      const uint64_t bq = static_cast<uint64_t>(pq & 0xFFF);
      const uint64_t w = li | (lq << 12) | (bi << 24) | (bq << 36);
      std::memcpy(bank.data() + 8 * i, &w, 8);
    }
    run_banks++;
    if (g_sim->drop_every && run_banks > 4 && run_banks % g_sim->drop_every == 0) {
      seq++;  // lost: the next bank's seq shows the hole
      gap++;
      std::lock_guard<std::mutex> l(_m);
      _st.drops++;
    } else {
      m.seq = seq++;
      m.gap = gap;
      gap = 0;
      m.holes = 0;
      if (g_sim->holes_every && run_banks > 4 && run_banks % g_sim->holes_every == g_sim->holes_every / 2) {
        const kp::BankHoles holes = kp::BankHoles::pattern(run_banks / g_sim->holes_every);
        holes.zero(bank.data());
        m.holes = holes.bits;
      }
      _sink(bank.data(), bank.size(), m);
      std::lock_guard<std::mutex> l(_m);
      _st.banks++;
      _st.holed += m.holes != 0;
    }
    if (burst_us > 0) {  // what goes by between two of them
      const size_t gone = static_cast<size_t>((burst_us * 1e-6 - N / m.fs) * 40e6);
      g_sim->pos = (g_sim->pos + 2 * gone) % g_sim->rec.size();
    }
    t_next += std::chrono::nanoseconds(static_cast<int64_t>(burst_us > 0 ? burst_us * 1e3 : N / m.fs * 1e9));
    std::this_thread::sleep_until(t_next);
  }
}

}  // namespace wsdr
