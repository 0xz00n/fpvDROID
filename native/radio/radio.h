// fpvDROID radio: one RTL8812BU (wifi-sdr Receiver) + a DSP thread, for two systems: analog FPV and HDZero. Modes:
//   scan   - sweep the analog FPV bands at 40 MS/s, list pilots (humps that pass a sync check); then try HDZero's
//            channels where the sweep saw something wide (a lock of the decoder's front end), into the same list
//   watch  - tune to one pilot and decode its video as analog or as HDZero (frames to the FrameSink)
//   test   - an analog watch at a given rate that counts what of the stream comes (the USB link's test: the USB check)
//   sweep  - the spectrum page: step across a span over and over for its spectrum alone (no sync check, no picture)
// The Receiver's sink only copies banks into a queue (wifi-sdr rule); everything else runs on the DSP thread, but for
// what a watch does after that, on threads of its own: an analog one's demodulator and decoder (analog_watch.h), an
// HDZero one's (hdz_watch.h). Two-antenna combining and off-centre tuning come from Play RX (github.com/scerstt/PlayRX,
// GPL-2.0), a Windows receiver built on kepyur. HDZero is kepyur's own (its decoder is dsp/hdz, its half of the radio
// hdz_watch.h).
#pragma once
#include <atomic>
#include <cmath>
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>

#include "adapter_lines.h"
#include "analog_watch.h"
#include "bank_clock.h"
#include "bank_holes.h"
#include "bank_order.h"
#include "blind_spot_repair.h"
#include "combine.h"
#include "decoder_helps.h"
#include "diversity.h"
#include "fallback_policy.h"
#include "frame_gate.h"
#include "gain_control.h"
#include "hdz_scan.h"
#include "hdz_watch.h"
#include "live_snr.h"
#include "pilots.h"
#include "radio_clock.h"
#include "recording.h"
#include "scan.h"
#include "spectrum.h"
#include "steps.h"
#include "stream_test.h"
#include "sweep.h"
#include "thread_placement.h"
#include "thread_queue.h"
#include "usb_core.h"
#include "video.h"

namespace kp {

class Radio {
public:
  // frames: the watched channel's pictures, on the decode thread, past the FrameGate; in strips while
  // PictureOpts::strips is on (low latency: Frame::y0, y1). Their LineTimes say when the adapter took them.
  // keep: offered each picture shown, analog or HDZero, after frames has had it (PictureKeeper: the DVR).
  // rule: whose rules say that 40 MS/s does not hold, in a watch that may fall back and in what a stream test says of
  // one, and how long a fallback lasts (FallbackPolicy).
  explicit Radio(FrameSink frames, PictureKeeper keep = {}, FallbackRule rule = FallbackRule::Phone);
  ~Radio();
  Radio(const Radio &) = delete;
  Radio &operator=(const Radio &) = delete;

  // fd >= 0: the adapter behind this usbfs fd (Android); fd < 0: the first 8812BU on the bus (desktop), or, of several,
  // the one on that bus (>= 0) at that port ("1.2", as libusb has them).
  // Blocking (~2 s chip bring-up). Throws std::exception with a user-presentable message.
  void open(int fd, int bus = -1, const std::string &port = {});
  void close();
  bool is_open() const;
  bool superspeed() const;
  // The core that serves the USB's interrupts, as found while the adapter was open last (usb_core.h; -1: not known).
  int usb_core() const { return _usb_core.core(); }
  // The DSP thread has stopped because the receiver did (the adapter was lost, or its stream kept failing): the
  // Radio still reads as open, but nothing more will come until open() again (which clears this).
  bool dead() const;

  // Then watch prefer_hz (as prefer_kind) if this scan finds it (or, with nothing found, anyway), else the strongest
  // this scan finds; pilots from earlier scans do not count. prefer_hz 0: the pilot being watched.
  void scan(double prefer_hz = 0, Kind prefer_kind = Kind::Analog);
  // Tune to hz and decode it as `kind`: analog (the settings below that say "watch" are analog's) or HDZero (always
  // at 40 MS/s, the hardware centre on the grid point nearest the channel). Needs no scan, and nothing has to be
  // there. On a USB 2 link analog comes in black and white (dsp/unfold.h), and HDZero, which that does not carry, leaves
  // the radio idle with the channel kept.
  void watch(double hz, Kind kind = Kind::Analog);
  // For so many seconds, count what of the stream comes at that rate (stream_test.h; the status has it as "test"), in
  // an analog watch of the channel watched last, which does not fall back from it.
  void stream_test(int rate_sel, double seconds);
  // Sweep lo..hi at 40 MS/s until the next mode call (sweep.h: a retune every 30 MHz), each step's spectrum into the
  // band picture (spectrum_json). One pass over 300 MHz is 11 or 12 retunes. Scans add their steps to it too. Each
  // sweep step's capture also says what it recognises on the air (sweep.h: StepAnalysers), such as which signals are
  // DJI, HDZero or another digital system (digital.h) and where Wi-Fi networks are (wifi.h); scans do not judge that.
  void sweep(double lo_hz, double hi_hz);
  void idle();
  // The three setters below only take effect at the next watch() (the next tune). Each returns true when it
  // changed something, so that a watch already running has to be started again (watch()) to have it.
  //
  // The rate watch uses (rate_sel: 1 = 40 MS/s, the default; 2 = 20 MS/s), and whether a 40 MS/s watch may fall
  // back to 20 MS/s when it does not hold (FallbackPolicy; the default, the app's Auto) or stays at 40 however it
  // holds (the app's 40). A change of either also clears a 20 MS/s fallback, even one that holds over reopens
  // (FallbackPolicy::watch_rate_set); the same pair again changes nothing.
  bool set_watch_rate(int rate_sel, bool may_fall_back = true);
  // Gain: fixed, in dB (CCA off, IGI pinned). < 0 = chosen here (gain_control.h: 30 dB, or 15 or 0 while the
  // watched stream would reach the receiver's ceiling; for HDZero the gain that keeps the samples at its level,
  // hdz_gain.h; the change is written to the chip while the stream runs, without a restart); the chip's own gain
  // control is never on (it steps on FM video and each step draws a black streak).
  bool set_gain(double db) { return _gain.set_by_hand(db); }
  // Off-centre tuning (watch only): the hardware centre on the 5 MHz grid ~6 MHz to one side of the pilot at
  // 40 MS/s, so the video never sits on the chip's DC point: its DC filter eats whatever brightness lands there
  // and rings when the picture moves off it (stripes at the left edge, ghost outlines). At 20 MS/s it changes
  // nothing: the stream is only +-10 MHz wide, the video has to stay in its middle, and the centre stays the
  // grid point nearest the pilot (at most 2.5 MHz from it). Off by default.
  bool set_offset_tuning(bool on);
  // The hardware centre off-centre tuning picks for a pilot at hz, streaming at fs; and whether a stream at fs has the
  // room for one beside the pilot.
  static double offset_centre(double hz, double fs);
  static constexpr bool room_beside(double fs) { return fs >= 40e6; }
  // Two-antenna video (diversity.h). Takes effect at once (no retune; HDZero starts its decoder again, which locks
  // within a frame or two). Off by default.
  void set_diversity(Diversity d) { _diversity = d; }
  // HDZero's OSD, drawn over its pictures (osd_draw.h): the font (0xAARRGGBB pixels, w x h; false: too small), and
  // whether it is drawn (on by default; without a font it is not). Any thread, at once.
  bool set_osd_font(const uint32_t *argb, int w, int h) { return _hdz_settings.osd.set_font(argb, w, h); }
  void set_osd_shown(bool on) { _hdz_settings.osd_shown = on; }
  // HDZero: blocks received badly are read again or keep the picture before instead of flashing (on by default:
  // HdzWatch::Settings::hide). Any thread, from the next picture rows.
  void set_hdz_hide(bool on) { _hdz_settings.hide = on; }
  // Debug, HDZero (KP_HDZ_PIN): its front-end thread on the fastest core: 1 always, 0 never, -1 (the default) when
  // one core is faster than all the others and may run at its full clock (thread_placement.h PinRule). Takes effect
  // within 0.1 s.
  void set_hdz_pin(int mode) { _hdz_settings.pin = mode; }
  // The decoder's picture switches (video.h), for the watch that is running and those after it. Takes effect
  // within a line of video (no retune). Any thread.
  void set_picture(const PictureOpts &p) {
    _picture.store(p, std::memory_order_relaxed);
    _hdz_settings.strips = p.strips;  // (HDZero's pictures in strips too)
  }
  struct ComboStatus {
    Diversity mode = Diversity::Off;
    Combiner::Stats s;  // the last second; the time offset between the paths as of its end (none while Off)
  };
  ComboStatus combine_status();
  // Debug switches (the app's "env" extra: KP_CONCEAL, KP_FAST_CPUS, KP_APP_GAIN and the decoder's helps,
  // kDecoderHelps in decoder_helps.h; kp_live reads the same variables once, before open()). All on by default; any
  // may be called from any thread, open or not.
  // Torn frames hidden (FrameGate); off: every frame is shown. Takes effect at once.
  void set_conceal(bool on);
  // The app's own gain control (gain_control.h); off: Gain left to the app is the chip's own gain control again,
  // as it was before (to see the two side by side: its steps, the streaks they draw). Takes effect at the next
  // watch().
  void set_app_gain(bool on) { _gain.set_enabled(on); }
  // The DSP, demod and decode threads kept off the slowest cores (thread_placement.h); off: left to the OS. Takes
  // effect when those threads next start: at the next open() (HDZero's own: with its next watch).
  void set_fast_cores(bool on);
  // One of the decoder's helps by its name in kDecoderHelps (decoder_helps.h), to see each by itself. Takes effect
  // with the next decoder: at the next carrier or rate watched. False: name is not one of them.
  bool set_decoder_help(std::string_view name, bool on) { return _helps.set(name, on); }
  // The Signal tab's Blind spot repair: the adapter's DC filter undone on the watched stream
  // (blind_spot_repair.h), on unless a phone short of processing does without. Takes effect with the next samples.
  void set_blind_spot_repair(bool on) { _repair.set_wanted(on); }
  // Debug (KP_DC): false leaves the filter as it is whatever set_blind_spot_repair() says, to see what undoing it
  // does.
  void set_blind_spot_repair_debug(bool on) { _repair.set_allowed(on); }
  // Debug, and the Signal tab's IQ capture: save the next `seconds` of watched IQ, both antennas, as PREFIX.pk48 +
  // PREFIX.json + PREFIX.seq (kp_replay reads them; recording.h). `into`: the .pk48 into that file (Recording::request).
  void record(double seconds, const std::string &prefix, std::optional<Recording::File> into = {}) {
    _rec.request(seconds, prefix, std::move(into));
  }
  // How record()'s recordings stand (Recording::Progress), for the app's IQ capture: any thread, the radio open or
  // not. {"waiting":PREFIX or "","busy":PREFIX or "","done_s":1.2,"total_s":5,"writing_out":true,"written":0.8,
  // "last":PREFIX or "","last_end":"none", "whole", "cut" or "failed"}.
  Recording::Progress recording() { return _rec.progress(); }
  std::string recording_json();

  enum class Mode { Idle, Scan, Watch, Test, Sweep };
  // Whether the DSP thread has exited because the receiver stopped, and what that came of (No again with open()).
  // Wedged: the chip's C2H path, which only open() again frees. Usb2TooSlow: on this USB 2 link no bank comes in time, nor
  // would after another open().
  enum class Stopped { No, Wedged, Usb2TooSlow, Other };

  // What the radio says of itself at one look: what the app polls, as figures (status()), or as text for one written in
  // another language (json()).
  struct Status {
    int64_t at_ms = 0;  // when it was looked at (steady clock: Pilot::seen_ms's)
    bool open = false, superspeed = false;
    std::string chip;
    // the receiver's, of the adapter's stream; what it counts is since open() (wsdr::RxStatus)
    std::string rx_state, rx_error, last_fault;
    double fs = 0, centre_hz = 0;
    uint64_t stream_dropped = 0, restarts = 0, unwedged = 0, holed = 0;
    unsigned gain_retries = 0;
    // of stream_dropped, those of the watch now running and of its last FallbackPolicy::kWindowMs that were lost while
    // a processing thread was busy: the host is not keeping up when they add up
    uint64_t late_busy = 0;
    // the radio's own since then: the banks that came, those lost before the DSP thread, and what both systems' queues
    // after that thread lost
    uint64_t banks = 0, queue_dropped = 0, decode_dropped = 0, cores_back = 0;
    double dsp_load = 0;  // the DSP thread's, 0..1
    Mode mode = Mode::Idle;
    Stopped stopped = Stopped::No;
    double usb2_mb_s = 0;  // what a USB 2 link carries (0: USB 3, or not measured)
    double req_hz = 0;     // what the stream was last tuned to
    bool offset_tuning = false, gain_auto = false;
    double gain_db = 0;
    // the watch that is on, or was last asked for
    double watch_hz = 0;
    double watch_msps = 0;  // (0: none is on)
    Kind kind = Kind::Analog;
    bool fallback = false;           // watches asked for at 40 MS/s run at 20 (FallbackPolicy)
    // An analog watch begun now on another channel would have the hardware centre beside that (set_offset_tuning(), at a
    // rate with the room for it): not on it, where the DC point is in the picture. Whatever the radio does meanwhile.
    bool tunes_beside = false;
    std::optional<double> snr_db;    // none: not measured, or no watch is on
    double carrier_hz = 0;           // where its VTX is, as measured: an HDZero one's by its carrier loop, an analog
                                     // one's by the middle of its power (carrier_centre). 0: it is not
    std::optional<HdzWatch::Status> hdz;  // an HDZero watch is on; else:
    AnalogWatch::Status analog;
    ComboStatus combined;
    // the scan under way: its steps done, of how many (0 of 0: none is); and what it, or the last one, found
    size_t scan_step = 0, scan_steps = 0;
    std::vector<Pilot> pilots;
    // the last stream test over, or the one under way as it is now: also while no bank comes, which is news itself
    std::optional<StreamTest::Result> test;

    // Its "pilots" each have their "kind" ("analog", "hdzero"). A watch has its "kind" too, and says of itself in the
    // same keys whichever it is: "decode_load", "snr_db", "video", "antennas". An HDZero watch fills those its own way
    // and adds its detail under "hdz" and "link" (HdzWatch::Status::json).
    std::string json() const;
  };
  Status status();
  std::string status_json() { return status().json(); }
  // The band picture over lo..hi, for the spectrum page (polled while it is shown); as text:
  //   {"first_mhz", "bin_mhz", "db": [dB over the noise floor, null where nothing has been seen],
  //    "carriers": [{"mhz", "width", "snr", "kind"}], "at_mhz": the step being taken now (0: not sweeping or scanning),
  //    "at_width_mhz", "sweeps": passes finished since sweep() (0 while the first is under way),
  //    "signals": [{"lo_mhz", "hi_mhz", "kind", "label", "active"}]}
  // "signals": what sweeps have recognised on the air reaching into lo..hi, each a span of the band, by its "kind":
  //   "dji", "hdzero", "hdzero_narrow" or "digital": digital video (digital.h), the edges of its block as measured.
  //   "label" is the system ("DJI", "HDZero", "HDZero narrow", "Digital"), "active" true (a video link sends all the
  //   time it is on). Kept until the sweeps over it have not found it for 8 s, and after the sweep stops.
  //   "wifi": a Wi-Fi network (wifi.h), the 20, 40, 80 or 160 MHz of its channels; "label" "Wi-Fi 149" or
  //   "Wi-Fi 100-112" (an en dash), "active" once seen in use (false: only its beacons seen). Kept 5 minutes from the
  //   last time a sweep saw it (a quiet one is caught about one pass in eight), and after the sweep stops.
  // Other kinds may join the list (a reader skips one it does not know): "active" says in use, false on the air but
  // idle. A carrier on a signal has that signal's "kind"; one with none is not recognised (analog, or not judged).
  BandPicture::Look spectrum(double lo_hz, double hi_hz);
  std::string spectrum_json(double lo_hz, double hi_hz) { return spectrum(lo_hz, hi_hz).json(); }

private:
  struct Bank {
    std::vector<uint8_t> data;
    uint64_t seq;
    uint32_t gen;
    double fs, centre_hz, shift_hz;
    double t_came;     // when the stream thread was given it (steady clock, s) ...
    double t_sampled;  // ... and when its last sample was taken (BankClock)
    double gain_db;    // the gain the chip took it at (wifi-sdr's stamp, BankMeta::gain_db; < 0: not known)
    BankHoles holes;   // its quarters lost on the way, zeros in their place (wifi-sdr BankMeta::holes)
    uint32_t passed_over = 0;  // banks just before it that came, and were dropped here with the queue full
    // It is of the stream tuned to hz at `rate`: not one from before the retune, or the change of rate.
    bool tuned_to(double hz, double rate) const { return std::fabs(centre_hz + shift_hz - hz) <= 1e3 && fs == rate; }
    // As the gain reads a bank of a watch (GainControl::watch, hdz_bank)
    GainControl::BankSeen seen() const { return {fs, shift_hz, gain_db, gen}; }
    // As the combiner knows the stream of its two antennas
    Combiner::Stream stream() const { return {fs, shift_hz, AdapterLines::clock_from(centre_hz)}; }
  };
  enum Path { kPathA = 0, kPathB = 1 };
  static constexpr double kFs = 40e6;  // what scans, sweeps and HDZero watches stream at
  // A USB 2 link: the rate_sel of what it carries in a row, 5 MS/s, folded (dsp/unfold.h). Anything faster comes in
  // bursts there, a bank each.
  static constexpr int kFoldedSel = 4;
  void dsp_loop();
  void on_bank(const uint8_t *b, size_t n, const wsdr::BankMeta &m);
  // watching: for the carrier being watched (its gain: gain_control.h); as analog, off-centre tuning applies (the
  // hardware centre recomputed for this rate); at 40 MS/s on USB 3 its stream keeps more transfers posted
  // (kWatchDepth40 in radio.cpp)
  void tune(double hz, int rate_sel, bool watching = false, Kind kind = Kind::Analog);
  void enter(Mode mode);
  void set_watch(double hz, Kind kind);  // under _m: a watch, from the next bank on
  void begin_watch();
  void begin_analog(double hz, int rate, bool may_fall_back);
  void begin_scan();
  void begin_sweep();
  void begin_test();
  // a watched bank of an analog watch, step by step (radio_watch.cpp); counted: for the stream test, whose watch it is
  void handle_watch(Bank &b, bool counted = false);
  BankOrder::Step watch_step(const Bank &b);
  void count_test(const Bank &b, const BankOrder::Step &step);
  void new_analog_watch(const Bank &b);
  void end_watch();  // the watch that is on, of either system: its decoder goes, and its threads with it
  bool stream_restarted(const BankOrder::Step &step, double fs, int64_t t_ms);
  bool blocks_lost(const Bank &b, int64_t t_ms);
  void fall_back(double hz);
  void take_diversity(const Bank &b);
  void watch_laid_out(const Bank &b, BlindSpotRepair::At repair, int64_t t_ms);
  void watch_from_words(const Bank &b, BlindSpotRepair::At repair, int64_t t_ms);
  void watch_gain(const Bank &b, int64_t t_ms);
  double write_watch_gain();
  void record_bank(const Bank &b);
  void measure_snr(const Bank &b, int64_t t_ms);
  void note_combiner(double fs, int64_t t_ms);
  uint64_t lost_samples(uint64_t missing, const Bank &b) const;

  // the steps of a scan or a sweep (_steps), each a retune
  void start_steps(std::vector<double> plan);  // for their spectrum
  void start_steps(std::vector<double> plan, int rate_sel, double seconds);
  bool next_step();
  bool capture_step(const Bank &b);
  void handle_scan(Bank &b);
  void add_extra_steps(const std::vector<ScanPlan::Extra> &extra);
  void handle_sweep(Bank &b);
  void scan_step_done();
  void finish_scan();
  bool scan_progress(const std::vector<Pilot> &found);
  static Pilot pilot_of(double hz, const Hump &h, const VideoCheck &vc);
  // The scan's last part, once its plan is done: places tuned to one by one, each a step, and each looked at by itself.
  // HDZero's channels (hdz_scan.h), or on a USB 2 link, which has no HDZero, the signals the plan saw (ScanCandidates).
  struct ScanTry {
    double hz;
    // the pilot there, if there is one: x the step's capture, the hardware centre on centre_hz
    std::function<std::optional<Pilot>(const std::vector<cf> &x, double centre_hz)> look;
  };
  std::vector<ScanTry> hdz_scan_tries();
  std::vector<ScanTry> folded_scan_tries();
  bool start_tries(std::vector<ScanTry> tries, int rate_sel, double seconds);
  void handle_scan_try(Bank &b);
  void add_spectrum(const std::vector<float> &db, double centre_hz);
  static void unpack(const Bank &b, Path path, std::vector<cf> &out);
  void note_faults(const wsdr::RxStatus &st);  // log each stream restart the receiver has made since the last call
  void log_watch(const wsdr::RxStatus &rs);    // under _m: the watch that is on, in a line of the log
  void log_test(const wsdr::RxStatus &rs);     // under _m: the stream test, the same
  std::string stream_log(const wsdr::RxStatus &rs);  // under _m: the adapter's stream, for either
  uint64_t decode_dropped() const;             // under _m: the status's
  StreamTest::Counts test_counts(const wsdr::RxStatus &rs) const;  // under _m: the receiver's and the app's by now

  // HDZero (radio_hdz.cpp). A watch: its start, its banks to its decoder (hdz_watch.h), which ends with the watch,
  // and its gain.
  void begin_watch_hdz(double hz);
  void handle_watch_hdz(Bank &b);
  void hdz_gain(const Bank &b, const HdzLevel::Looked &l);

  std::unique_ptr<wsdr::Receiver> _rx;
  std::mutex _rxm;  // _rx itself (open and close replace it; status() reads it from another thread)
  mutable std::mutex _m;  // mode, pilots, status fields below
  Mode _mode = Mode::Idle;
  // bumped, under _m, on every mode change: the DSP thread, which looks at it with each bank, restarts its state
  std::atomic<uint64_t> _mode_epoch{0};
  double _watch_hz = 0;
  double _req_hz = 0;  // what the stream was last tuned to, and its rate: the DSP thread's to change (tune; open() before
  int _req_rate = 1;   // it starts), under _m, and so to read without it
  int _watch_rate = 1;
  bool _watch_may_fall_back = true;  // set_watch_rate's: a watch at _watch_rate may fall back (FallbackPolicy)
  Kind _watch_kind = Kind::Analog;   // what the watch decodes
  Kind _resume_kind = Kind::Analog;  // what the scan's _resume_hz is
  double _gain_max = 0;              // the receiver's top gain (HDZero's Auto goes no higher, nor past HdzGain::kTop)
  int _paths = 1;                    // the adapter's paths (2: antenna B is there)
  // 40 MS/s giving way to 20 MS/s in a watch. One for the process, like this Radio: open() clears a fallback (and by a
  // computer's rules a new watch may), but not its "no more falling back", nor a fallback because 40 MS/s never
  // streamed (by a computer's rules it does, in another port). Locks for itself (taken inside _m where both are needed,
  // never the reverse).
  FallbackPolicy _fb;
  // The adapter's gain: whose it is (set_gain(), set_app_gain()), and the app's pick for the carrier being watched.
  // Its setters and what the status reads of it are for any thread, the rest is the DSP thread's (gain_control.h).
  GainControl _gain;
  std::atomic<PictureOpts> _picture{PictureOpts{}};  // set_picture(); the DSP thread hands it to the decoder
  bool _offset = false;      // off-centre tuning
  static const char *name(Stopped s);  // as the status has it ("": No)
  // ship_us: how long the link takes to ship a bank (wsdr::RxCaps)
  static Stopped why_stopped(const wsdr::RxStatus &st, double ship_us);
  Stopped _stopped = Stopped::No;
  double _usb2_mb_s = 0;     // what a USB 2 link carries, as open() measured it (0: USB 3, or not measured)
  Recording _rec;  // record(): the DSP thread hands it the banks, the request is for any thread
  Pilots _pilots;  // what the scan under way, or the last one, found (begin_scan empties it)
  BandPicture _band;  // what scans and sweeps have seen, and what sweeps have recognised in it (sweep.h)
  Sweep _sweep;       // the span and the passes of the sweep asked for last
  bool _superspeed = false, _open = false;
  std::string _chip;

  // the banks on their way to the DSP thread (on_bank), and their buffers round again
  static constexpr size_t kBankQueue = Backlog::kMostPassing / Backlog::samples(BankHoles::kBank, 40e6);  // 105 ms there
  ThreadQueue<Bank> _q{kBankQueue};
  Pool<std::vector<uint8_t>> _pool{kBankQueue};
  Backlog _backlog;   // the stream thread's ...
  // ... and the run of the stream its last bank was of (BankMeta::gen, which no two runs of a process share, whatever
  // adapter they are of; 0: none yet)
  uint32_t _run = 0;
  std::atomic<uint64_t> _banks{0};
  StreamAccount _stream_account;  // the stream thread's cost, for the status line of the log (open() restarts it)
  BankClock _bank_clock;          // when the banks were sampled, and how late they came
  UsbCore _usb_core;              // looks for the core that serves the USB's interrupts, while the adapter is open

  std::thread _dsp;
  std::atomic<bool> _stop{false};
  std::atomic<bool> _started{false};  // open() has the receiver started: only then can it be found stopped

  std::atomic<bool> _fast_cores{true};  // set_fast_cores()
  // times since open() the DSP, the demod or the decode thread had lost its cores to Android and was given them back
  // (thread_placement.h CoreKeeper): as a rule three for a trip out of the app and back, one a thread
  std::atomic<uint64_t> _cores_back{0};
  DecoderHelps _helps;  // set_decoder_help()

  FrameGate _gate;  // between the decoders and the frame sink: the frames torn by a hole in the stream stop here

  // DSP-thread state
  uint64_t _epoch_seen = ~0ull;
  uint64_t _faults_seen = 0;  // the receiver's restart count as last logged
  // the watch's banks, either system's or a stream test's (watch_step): does each follow on from the one before? The run
  // of the last one (0: none yet), and the receiver's count of USB port resets at that run's first
  BankOrder _watch_order;
  uint32_t _run_seen = 0;
  uint64_t _port_resets_seen = 0;
  LiveSnr _live_snr;   // of the watched analog carrier
  float _snr_db = -1;  // its last reading (under _m; < 0: none yet) ...
  // ... and where that has the carrier, Hz: the status's "carrier_mhz" (under _m; 0: none yet, or it did not place it)
  double _carrier_hz = 0;
  // The bank in hand: path A, or the stream the combiner made of both paths; and path B where it was laid out
  // (watch_laid_out()).
  IqBlock _iq;
  std::vector<cf> _iqb;
  uint32_t _hole_seed = 1;    // the noise put in a watched bank's holes (watch_laid_out)
  // Blind spot repair: the adapter's DC filter undone, on each path's samples or the two's sum. Its setters
  // are for any thread, the rest is this thread's (blind_spot_repair.h).
  BlindSpotRepair _repair;
  // two-antenna video
  std::atomic<Diversity> _diversity{Diversity::Off};
  Diversity _bank_diversity = Diversity::Off;  // _diversity as the bank in hand took it (take_diversity)
  bool both_paths() const { return _bank_diversity != Diversity::Off; }  // path B is in use
  Combiner _combiner;
  int64_t _comb_t0_ms = 0;
  ComboStatus _comb_status;  // under _m
  // scan, and sweep
  Steps _steps;  // the retunes of the scan or of the sweep's pass, and the capture of the one under way
  ScanPlan _scan;  // the scan's plan, and its extra steps for signals its steps see cut by an edge
  // The scan's progress as status() shows it (steps done, of how many: the plan's and the extra steps given so
  // far, so the count can grow while the scan runs). Atomic: read there while the DSP thread moves it on, and set
  // back to the start by scan() for the status to show until that thread takes the new scan up.
  std::atomic<size_t> _step{0}, _plan_n{0};
  int _step_sel = 1;  // the steps' rate_sel
  std::vector<Hump> _humps;  // this step's candidates (from the first kPsdSpan of the capture)
  StepAnalysers _analysers;  // what each sweep step's capture is measured for (sweep.h)
  double _resume_hz = 0;
  ScanCandidates _candidates;  // on a USB 2 link: what the plan's steps saw, for the scan's last part
  // The scan's last part: what it tries, one a step (empty until the plan is done, and when nothing is worth a try), and
  // the steps the plan took (the progress counts on from there; 0 until then).
  std::vector<ScanTry> _tries;
  size_t _steps_before = 0;
  // test
  int _test_rate = 1;          // as stream_test() was asked (under _m)
  StreamTest _test;            // its count so far (under _m) ...
  std::optional<StreamTest::Result> _test_result;  // ... and what came of it once it is over (under _m)
  // load
  double _busy_s = 0, _load = 0;
  int64_t _load_t0_ms = 0;
  uint64_t _status_ticks = 0;
  // The decoder of the analog watch that is on (analog_watch.h): made by the DSP thread with the watch's first bank,
  // replaced under _m (the status reads it there).
  std::unique_ptr<AnalogWatch> _analog;
  // HDZero: what the app has set for every watch of it, and the decoder of the one that is on (hdz_watch.h),
  // made and replaced like _analog.
  HdzWatch::Settings _hdz_settings;
  std::unique_ptr<HdzWatch> _hdz;
  hdz::Band _hdz_band = hdz::Band::Wide;  // DSP thread: the band the HDZero watch is made in (radio_hdz.cpp)
  uint64_t _watch_lost = 0;  // under _m: what the watches since open() lost in their queues, but the one on
};

}  // namespace kp
