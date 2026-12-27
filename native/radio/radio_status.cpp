// fpvDROID radio: what the Radio says of itself: its status and the band picture for the app (polled), and the watch
// that is on in a line of the log.
#include <cmath>
#include <cstdio>
#include <sstream>

#include "log.h"
#include "radio.h"
#include "receiver.h"

namespace kp {

static std::string jstr(const std::string &s) {
  std::string o = "\"";
  for (char c : s) {
    if (c == '"' || c == '\\') o += '\\';
    if (static_cast<unsigned char>(c) < 0x20) continue;
    o += c;
  }
  return o + "\"";
}

// The RX-DMA stalls the adapter's stream got over since the adapter was opened: freed inside the bank by the onboard
// program's pulse (wsdr::RxStatus::rxdma_pulses), and by a new start after a pulse from the host (rxdma_stalls: each
// such run ends on the stall; patches/c2h-wedge.md).
static uint64_t unwedged(const wsdr::RxStatus &rs) { return rs.rxdma_pulses + rs.rxdma_stalls; }

const char *Radio::name(Stopped s) {
  switch (s) {
    case Stopped::No: return "";
    case Stopped::Wedged: return "wedged";
    case Stopped::Usb2TooSlow: return "usb2_too_slow";
    case Stopped::Other: break;
  }
  return "other";
}

Radio::Status Radio::status() {
  Status st;
  wsdr::RxStatus rs;
  {
    std::lock_guard<std::mutex> l(_rxm);
    if (_rx) rs = _rx->status();
  }
  st.rx_state = wsdr::rx_state_name(rs.state), st.rx_error = rs.error, st.last_fault = rs.last_fault;
  st.fs = rs.fs, st.centre_hz = rs.centre_hz;
  st.stream_dropped = rs.drops, st.restarts = rs.restarts, st.unwedged = unwedged(rs), st.holed = rs.holed;
  st.gain_retries = rs.gain_retries;

  std::lock_guard<std::mutex> l(_m);
  const int64_t t = now_ms();
  const bool watching = _mode == Mode::Watch;
  st.at_ms = t;
  st.open = _open, st.superspeed = _superspeed, st.chip = _chip;
  st.late_busy = watching ? _fb.late_busy(t) : 0;
  st.banks = _banks, st.queue_dropped = _q.dropped(), st.decode_dropped = decode_dropped(), st.cores_back = _cores_back;
  st.dsp_load = _load;
  st.mode = _mode, st.stopped = _stopped, st.usb2_mb_s = _usb2_mb_s;
  st.req_hz = _req_hz, st.offset_tuning = _offset;
  st.gain_db = _gain.asked_db(), st.gain_auto = _gain.automatic();
  st.watch_hz = _watch_hz, st.watch_msps = watching ? wsdr::Receiver::rate_of(_req_rate) / 1e6 : 0;
  st.kind = _watch_kind, st.fallback = _fb.active();
  // (the rate as begin_watch() has it)
  const int rate = !_superspeed ? kFoldedSel : _watch_may_fall_back ? _fb.rate_for_new(_watch_rate) : _watch_rate;
  st.tunes_beside = _offset && room_beside(wsdr::Receiver::rate_of(rate));
  if (_mode == Mode::Scan) st.scan_step = _step, st.scan_steps = _plan_n;
  if (watching && _watch_kind == Kind::Hdz) {
    st.hdz = _hdz ? _hdz->status() : HdzWatch::Status();
    st.snr_db = st.hdz->snr();
    if (st.hdz->fe.locked && rs.centre_hz > 0) st.carrier_hz = rs.centre_hz + st.hdz->fe.carrier_hz;
  } else {
    if (_analog) st.analog = _analog->status();
    if (watching && _snr_db >= 0) st.snr_db = _snr_db;
    if (watching) st.carrier_hz = _carrier_hz;
    st.combined = _comb_status;
  }
  if (_test_result) st.test = _test_result;
  else if (_mode == Mode::Test) st.test = _test.result(test_counts(rs), t, _usb_core.core(), false);
  st.pilots = _pilots.list();
  return st;
}

std::string Radio::Status::json() const {
  // A JSON number or nothing: a nan or inf printed as it comes is not JSON, and a reader may choke on it or,
  // worse, take it for a string (Android's does).
  const auto num = [](double v) { return std::isfinite(v) ? v : 0.0; };
  static const char *modes[] = {"idle", "scan", "watch", "test", "sweep"};
  std::ostringstream o;
  o << "{\"open\":" << (open ? "true" : "false") << ",\"usb3\":" << (superspeed ? "true" : "false")
    << ",\"chip\":" << jstr(chip) << ",\"rx_state\":" << jstr(rx_state)
    << ",\"rx_error\":" << jstr(rx_error) << ",\"last_fault\":" << jstr(last_fault)
    << ",\"mode\":\"" << modes[static_cast<int>(mode)] << "\",\"freq_hz\":" << num(req_hz)
    << ",\"watch_hz\":" << num(watch_hz) << ",\"fs\":" << num(fs) << ",\"banks\":" << banks
    << ",\"dropped\":" << queue_dropped << ",\"decode_dropped\":" << decode_dropped
    << ",\"stream_dropped\":" << stream_dropped << ",\"late_busy\":" << late_busy
    << ",\"restarts\":" << restarts << ",\"unwedged\":" << unwedged << ",\"holed\":" << holed
    << ",\"gain_retries\":" << gain_retries << ",\"cores_back\":" << cores_back
    << ",\"dsp_load\":" << num(dsp_load)
    << ",\"kind\":\"" << kind_name(kind) << "\""
    << ",\"watch_msps\":" << watch_msps
    << ",\"fallback\":" << (fallback ? "true" : "false") << ",\"stopped\":\"" << name(stopped)
    << "\",\"usb2_mb_s\":" << num(usb2_mb_s)
    << ",\"offset_tuning\":" << (offset_tuning ? "true" : "false")
    << ",\"tunes_beside\":" << (tunes_beside ? "true" : "false") << ",\"centre_hz\":" << num(centre_hz)
    << ",\"gain_db\":" << num(gain_db) << ",\"gain_auto\":" << (gain_auto ? "true" : "false");
  if (mode == Mode::Scan) o << ",\"scan_step\":" << scan_step << ",\"scan_steps\":" << scan_steps;
  // what the watch says of itself, in the same keys whichever system it decodes ("carrier_mhz": none while it is not
  // measured)
  if (hdz) {
    hdz->json(o);
    if (carrier_hz > 0) o << ",\"carrier_mhz\":" << num(carrier_hz / 1e6);
  } else {
    analog.json(o);
    if (snr_db) o << ",\"snr_db\":" << num(*snr_db);
    if (carrier_hz > 0) o << ",\"carrier_mhz\":" << num(carrier_hz / 1e6);
    const auto &d = combined.s;
    // "diversity": "off", "combine" or "best"; "active", "switches": in Best, the path in use (0 = A, 1 = B) and the
    // changes of path in the last second
    o << ",\"antennas\":{\"diversity\":" << jstr(diversity_name(combined.mode)) << ",\"active\":" << d.active
      << ",\"switches\":" << d.switches << ",\"snr_a\":" << num(d.snr_a_db)
      << ",\"snr_b\":" << num(d.snr_b_db) << ",\"snr_c\":" << num(d.snr_c_db) << ",\"b_share\":" << num(d.b_share)
      << ",\"a_fade\":" << num(d.a_fade) << ",\"rescued\":" << num(d.rescued) << ",\"coherence\":" << num(d.coherence)
      << ",\"lag\":" << d.lag << ",\"lag_measured\":" << (d.lag_measured ? "true" : "false") << "}";
  }
  o << ",\"test\":" << (test ? test->json() : "null") << ",\"pilots\":[";
  for (size_t i = 0; i < pilots.size(); i++) {
    const auto &p = pilots[i];
    o << (i ? "," : "") << "{\"mhz\":" << num(p.mhz) << ",\"kind\":\"" << kind_name(p.kind)
      << "\",\"name\":" << jstr(p.name) << ",\"std\":" << jstr(p.std_name) << ",\"snr\":" << num(p.snr_db);
    if (p.kind == Kind::Hdz) o << ",\"evm\":" << num(p.evm_db);
    o << ",\"age_s\":" << (at_ms - p.seen_ms) / 1000 << "}";
  }
  o << "]}";
  return o.str();
}

std::string Radio::recording_json() {
  const Recording::Progress p = _rec.progress();
  const auto num = [](double v) { return std::isfinite(v) ? v : 0.0; };
  std::ostringstream o;
  o << "{\"waiting\":" << jstr(p.waiting) << ",\"busy\":" << jstr(p.busy) << ",\"done_s\":" << num(p.done_s)
    << ",\"total_s\":" << num(p.total_s) << ",\"writing_out\":" << (p.writing_out ? "true" : "false")
    << ",\"written\":" << num(p.written) << ",\"last\":" << jstr(p.last) << ",\"last_end\":\""
    << Recording::name(p.last_end) << "\"}";
  return o.str();
}

BandPicture::Look Radio::spectrum(double lo_hz, double hi_hz) {
  std::lock_guard<std::mutex> l(_m);
  const double at = _mode == Mode::Sweep || _mode == Mode::Scan ? _req_hz : 0;
  return _band.look(lo_hz, hi_hz, at, 2 * ScanPlan::kEdge, _mode == Mode::Sweep ? _sweep.passes() : 0);
}

// Under _m: the adapter's stream, as the status line of either kind of watch and of a stream test has it. What it has
// counted since the adapter was opened; and since the last such line what its thread has cost, and how late blocks came.
// stale: blocks that came with samples the ADC never wrote (wsdr::RxStatus::stale): a steady share of all blocks
// (~4900 a second at 40 MS/s) is a host that sends too slowly for the rate. holed: blocks that came with a quarter or
// two lost on the way, zeros in their place (wsdr::BankMeta::holes), each of which the stream would once have dropped.
std::string Radio::stream_log(const wsdr::RxStatus &rs) {
  char counted[192], late[96];
  std::snprintf(counted, sizeof counted, "stale %llu, restarts %llu, unwedged %llu, holed %llu, gain retries %u",
                (unsigned long long)rs.stale, (unsigned long long)rs.restarts, (unsigned long long)unwedged(rs),
                (unsigned long long)rs.holed, rs.gain_retries);
  const BankClock::Waits waits = _bank_clock.waits();
  std::snprintf(late, sizeof late, ", blocks up to %.1f ms late (%u waits over %.0f ms), cores put back %llu",
                waits.worst_ms, waits.long_ones, BankClock::kLong * 1e3, (unsigned long long)_cores_back.load());
  return counted + _stream_account.line({rs.banks, rs.polls, rs.submit_ns, rs.pass_ns}) + late;
}

// Lost since open() in the queues after the DSP thread, as the processing falls behind: an analog watch's blocks before
// its demodulator and before its decoder, and an HDZero watch's blocks, symbol batches and frames.
uint64_t Radio::decode_dropped() const {
  return _watch_lost + (_analog ? _analog->lost() : 0) + (_hdz ? _hdz->lost() : 0);
}

StreamTest::Counts Radio::test_counts(const wsdr::RxStatus &rs) const {
  return {rs.stale, rs.holed, unwedged(rs), rs.restarts, rs.port_resets, decode_dropped()};
}

void Radio::log_test(const wsdr::RxStatus &rs) {
  KP_LOGI("status: stream test %.0f MS/s, dropped usb %llu stream %llu, %s, cpu dsp %.0f%% %s",
          wsdr::Receiver::rate_of(_test_rate) / 1e6, (unsigned long long)_q.dropped(), (unsigned long long)rs.drops,
          stream_log(rs).c_str(), _load * 100, (_analog ? _analog->status() : AnalogWatch::Status()).log().c_str());
}

// Under _m, every few seconds of a watch.
void Radio::log_watch(const wsdr::RxStatus &rs) {
  const std::string stream = stream_log(rs);
  if (_watch_kind == Kind::Hdz) {
    KP_LOGI("status: HDZero %.1f MHz, gain %.0f dB, load resample %.0f%%, dropped usb %llu stream %llu, %s, %s",
            _watch_hz / 1e6, _gain.asked_db(), _load * 100, (unsigned long long)_q.dropped(),
            (unsigned long long)rs.drops, stream.c_str(),
            (_hdz ? _hdz->status() : HdzWatch::Status()).log().c_str());
    return;
  }
  KP_LOGI("status: watch %.1f MHz, gain %.0f dB, stream %.0f counts, dropped stream %llu usb %llu, %s, torn frames "
          "hidden %llu, cpu dsp %.0f%% %s",
          _watch_hz / 1e6, _gain.asked_db(), _gain.size(), (unsigned long long)rs.drops,
          (unsigned long long)_q.dropped(), stream.c_str(), (unsigned long long)_gate.hidden(), _load * 100,
          (_analog ? _analog->status() : AnalogWatch::Status()).log().c_str());
}

}  // namespace kp
