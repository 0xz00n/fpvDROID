// kp_replay: run fpvDROID's scanner DSP and video decoder over a recording (.cs16 + .json from wsdr_probe,
// or .sigmf-data + .sigmf-meta) and print lock numbers. The bench for lock robustness.
//
//   kp_replay REC.cs16 [--offset HZ] [--start S] [--seconds S] [--cnr DB] [--fs HZ] [--mix HZ] [--flash MHZ]
//             [--as20] [--frames] [--woven] [--comb] [--smooth] [--hold-torn | --hold-frames N] [--auto-levels]
//             [--noise-filter] [--follow]
//             [--no-levels] [--no-flywheel] [--no-hold] [--no-coast] [--coast-s S] [--no-filter] [--grid FILE] [-v]
//             [--filter-in] [--no-filter-colour] [--demod-float]
//             [--loop N] [--fade T:DB,T:DB,...] [--fade-every S] [--drop T:N,T:N,...] [--seq REC.seq] [--joined]
//             [--fades N] [--fade-ms MS] [--fade-db DB]
//             [--undc | --no-undc] [--undc-us US] [--undc-fixed] [--holes N [--hole-zeros] | --lose-banks N]
//   --comb, --smooth, --hold-torn, --auto-levels, --noise-filter, --follow: the picture switches of video.h (comb
//   filter, smooth lines, hold torn lines, auto levels, noise filter, weak signal recovery). --hold-frames N: torn lines
//   held for N frames in a row at most, 0 to 2; --hold-torn is 2, as the app comes.
//   --as20: a 40 MS/s recording as the adapter delivers it at 20 MS/s: through the chip's 20 MHz receive filter, then
//   every other sample (Adapter20 below). So of the noise of --cnr and --fade, which is the 40 MS/s stream's, what that filter passes lands in it.
//   --mix HZ: the recording shifted by HZ first (scanner edge tests). --fs HZ: for a recording without a .json: 40e6, 20e6
//   or 5e6 (FrontEnd::takes).
//   One of the app's recordings (recording.h; an IQ capture from its Signal tab, NAME.zip unzipped): NAME.pk48 is
//   path A, NAME_b.pk48 path B (iq_file.h). Path B of one made by 1.1.0 or before (NAME_b.cs16) has no .json of
//   its own: path A's, NAME.json.
//   The carrier: where the scanner finds video, or for one of the app's recordings too weak for it, where the app
//   watched it (the .json's shift_hz); --offset HZ to say.
//   --flash MHZ: the transmitter's frequency down by MHZ for half of every 1/7 s, as when its sync levels jump with
//   a light flashing in the picture (an AC-coupled video input): the lock should hold through it.
//   --no-levels, --no-flywheel, --no-hold, --no-coast, --no-filter: without the decoder's following of such jumps
//   (and of levels that slide), without its vertical flywheel, without its holding of the grid through a weak
//   signal, without its coasting through a dropout, without the front end's channel filter for a noisy one
//   (DecoderOpts), to see what each does by itself. --coast-s S: coast for S seconds at most (5).
//   --filter-in: that filter in whatever the sync's noise, to see what it does to a clean picture.
//   --demod-float: the front end's mixer, halfband and channel filter in 32-bit floats on an arm64 core that could
//   take them in 16-bit (DecoderOpts::half_floats), for comparing the two.
//   --no-filter-colour: the colour as the filter leaves it, not evened out over the brightness (filter_colour.h).
//   --grid FILE: where the decoder has its line grid and its field, a row for every block of 65536 samples: samples
//   done, acquiring, the line's start (samples), line period (us), field, the field's start (samples), tip, blank,
//   lock, frames, held, sync snr, channel filter (MHz), --fade's ratio now (dB; 0 without), the sync depth of better
//   times, colour on. For holding against where the signal's lines really are.
//   --loop N: the first N samples (from --start) over and over, a long signal out of a short recording: with a whole
//   number of frames the lines and the fields go on across the seam. --fade T:DB,T:DB,...: noise added for a
//   carrier-to-noise ratio that follows these points (seconds of the stream, straight lines between them; 99 and
//   over: none), and --fade-every S: the same again every S seconds. --drop T:N,T:N,...: N samples of the recording
//   missing at T seconds of the stream, as when the phone drops a block.
//   --seq REC.seq: the recording's bank numbers (the app writes them beside it: recording.h; an IQ capture's NAME.seq).
//   Where they step over banks, the stream lost those while the recording was made, and their samples are not in
//   it. --start from a whole bank (8192 samples).
//   What goes missing (--drop, --seq) the decoder is told of, as the app's watch tells it of lost banks and its decode
//   thread of a block it drops (Demodulated::cut; a hole of up to StreamCut::kLostMostS, as the app): it runs its grid
//   on over them. --joined: not told, the stream joined over them, as the app was before (a hole moves the grid, the
//   decoder finds it again a few lines later).
//   --fades N: deep fades at random times, as when the quad flies through a multipath null or behind something: N a
//   second on average while none is under way (so a few less with long ones), each 0.2 to --fade-ms ms long (3; at
//   random between) and --fade-db dB deep (30), the signal stepping down and back up while the noise of --cnr and
//   --fade stays where it is. So give --cnr (or --fade): without either, the recording's own noise fades with its
//   signal and the fades do next to nothing. The same fades every run, and the noise the same with them or without.
//   From Play RX (its kp_replay --fades).
//   --undc, --no-undc: with or without the adapter's DC filter undone ahead of the decoder (dc_restore.h), as the
//   radio does it for the app. Without either: undone for one of the app's own recordings (its .json says "watch"),
//   which went through the chip, where the app would (the carrier within 5 MHz of the stream's centre); not for
//   anything else (a kp_gen signal never went through the chip). --undc-us US: the chip's time constant to start
//   from (5.6), --undc-fixed: and to stay with (not measured).
//   --holes N: every Nth of the adapter's banks (8192 samples of the stream) with a quarter or two of it lost on the
//   way (bank_holes.h BankHoles: the patterns of one and two holes in turn), and in them the noise the radio
//   puts there, as strong as the rest of the bank (noise_in_holes, the radio's own); --hole-zeros: the zeros the
//   stream hands on instead. The decoder is told of the output they reach, as the radio's watch tells it
//   (FrontEnd::reached; --joined: not, it takes what is in them for samples). --lose-banks N: the same banks lost
//   whole, as the stream dropped them before, told to the decoder as --drop's are (--joined: not). Not with --as20.
//   kp_replay REC.cs16 --frames | ffplay -f rawvideo -pixel_format rgb0 -video_size 720x484 -i -
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <optional>
#include <random>
#include <string>
#include <vector>

#include "adapter_lines.h"
#include "bank_holes.h"
#include "dc_restore.h"
#include "examples/binary_stdio.h"
#include "iq_file.h"
#include "log.h"
#include "recording_meta.h"
#include "spectrum.h"
#include "video.h"

using namespace kp;

// "a:b,a:b,...": pairs of numbers
static std::vector<std::pair<double, double>> pairs_of(const char *s) {
  std::vector<std::pair<double, double>> out;
  for (;;) {
    char *e;
    const double a = std::strtod(s, &e);
    if (e == s || *e != ':') break;
    const double b = std::strtod(e + 1, &e);
    out.emplace_back(a, b);
    if (*e != ',') break;
    s = e + 1;
  }
  return out;
}

// --fades: the signal faded at random times, each fade 0.2 ms to longest_ms long (all longest_ms, if that is less).
// A fade runs [begin, end) in samples of the stream; the gaps from one's end to the next one's begin are a Poisson
// process's, per_s a second. Its own random numbers, so the noise is the same with fades or without.
class RandomFades {
public:
  struct Opts {
    double per_s = 0, longest_ms = 3, depth_db = 30;  // --fades, --fade-ms, --fade-db
  };
  uint64_t begun = 0, faded = 0;  // fades begun, samples faded

  RandomFades(const Opts &o, double fs)
      : _gap(o.per_s / fs), _len(std::min(0.2, o.longest_ms) * 1e-3 * fs, o.longest_ms * 1e-3 * fs),
        _gain(static_cast<float>(std::pow(10, -o.depth_db / 20))) {
    next_after(0);
  }
  // x: n samples of the stream, from its sample at. The fades fall where they will across block boundaries.
  void apply(cf *x, size_t n, size_t at) {
    const size_t stop = at + n;
    while (_begin < stop) {
      if (_begin >= at) begun++;
      const size_t a = std::max(_begin, at), b = std::min(_end, stop);
      for (size_t t = a; t < b; t++) x[t - at] *= _gain;
      faded += b - a;
      if (_end > stop) return;  // it goes on into the next block
      next_after(_end);
    }
  }

private:
  void next_after(size_t t) {
    _begin = t + static_cast<size_t>(_gap(_rng));
    _end = _begin + std::max<size_t>(1, static_cast<size_t>(_len(_rng)));
  }
  std::mt19937 _rng{2};
  std::exponential_distribution<double> _gap;   // samples
  std::uniform_real_distribution<double> _len;  // samples
  float _gain;
  size_t _begin = 0, _end = 0;  // the fade under way, or the next
};

// --as20: the adapter's 20 MS/s stream out of a 40 MS/s one. The 8812BU gives every other sample of what its 20 MHz
// receive filter passes (the wifi-sdr patch writes that filter: patches/rate-20-filter.md), so what lies past the
// stream's edge is cut, not folded in. The filter here is a model of the chip's: a 35-tap low-pass, -6 dB at
// 10.85 MHz. The chip's, as the recordings of 2026-12-08 show it: -1.4 dB at 9.75 MHz from the centre, -3.2 at
// 10.25, -5.6 at 10.75, -7.9 at 11.25, -12.5 at 11.75, -23 at 12.36, -27 at 12.75; the model is within 0.3 dB of
// that as far as 10.75 MHz and within 1.5 dB beyond.
class Adapter20 {
public:
  Adapter20() {
    double sum = 0;
    for (int i = 0; i < kTaps; i++) {  // a Blackman-windowed sinc
      const double k = i - (kTaps - 1) / 2.0, a = 2 * M_PI * i / (kTaps - 1);
      _h[i] = static_cast<float>((k == 0 ? 2 * kEdge : std::sin(2 * M_PI * kEdge * k) / (M_PI * k)) *
                                 (0.42 - 0.5 * std::cos(a) + 0.08 * std::cos(2 * a)));
      sum += _h[i];
    }
    for (float &h : _h) h = static_cast<float>(h / sum);
  }
  // x: the next n samples of the 40 MS/s stream. In their place the 20 MS/s stream's; returns how many.
  size_t run(cf *x, size_t n) {
    _w.insert(_w.end(), x, x + n);  // behind the stream's last kTaps - 1 samples
    constexpr int kMid = kTaps / 2;
    size_t o = 0, i = _skip;
    for (; i < n; i += 2) {  // (the taps are the same from either end)
      const cf *w = &_w[i];
      cf acc = w[kMid] * _h[kMid];
      for (int t = 0; t < kMid; t++) acc += (w[t] + w[kTaps - 1 - t]) * _h[t];
      x[o++] = acc;
    }
    _skip = i - n;
    _w.erase(_w.begin(), _w.end() - (kTaps - 1));
    return o;
  }

private:
  static constexpr int kTaps = 35;
  static constexpr double kEdge = 10.85e6 / 40e6;  // the -6 dB point, of the sample rate
  float _h[kTaps];
  std::vector<cf> _w = std::vector<cf>(kTaps - 1);
  size_t _skip = 0;  // the next block's first sample: kept (0) or not (1)
};

int main(int argc, char **argv) {
  std::string file;
  double offset = NAN, start = 0, seconds = 0, cnr = 0, fs_asked = 40e6, mix = 0, flash = 0, fade_every = 0;
  size_t loop = 0;
  std::vector<std::pair<double, double>> fade, drops;  // (seconds, dB), (seconds, samples)
  size_t holes_every = 0, lose_every = 0;
  bool hole_zeros = false;
  bool frames = false, as20 = false, undc_fixed = false, joined = false;
  std::string seq_file;
  std::optional<bool> undc_asked;  // --undc, --no-undc (neither: for one of the app's own recordings)
  double undc_us = 0;
  std::string grid_file;
  RandomFades::Opts fades;
  PictureOpts pic;
  DecoderOpts dec;
  for (int i = 1; i < argc; i++) {
    const std::string k = argv[i];
    auto v = [&] { return i + 1 < argc ? argv[++i] : (std::fprintf(stderr, "missing value\n"), std::exit(2), ""); };
    if (k == "--offset") offset = std::atof(v());
    else if (k == "--start") start = std::atof(v());
    else if (k == "--seconds") seconds = std::atof(v());
    else if (k == "--cnr") cnr = std::atof(v());
    else if (k == "--fs") fs_asked = std::atof(v());
    else if (k == "--mix") mix = std::atof(v());
    else if (k == "--flash") flash = std::atof(v());
    else if (k == "--no-levels") dec.follow_levels = false;
    else if (k == "--no-flywheel") dec.flywheel = false;
    else if (k == "--no-hold") dec.hold = false;
    else if (k == "--no-coast") dec.coast = false;
    else if (k == "--coast-s") dec.coast_s = std::atof(v());
    else if (k == "--no-filter") dec.channel_filter = false;
    else if (k == "--filter-in") dec.channel_filter_in = true;
    else if (k == "--no-filter-colour") dec.filter_colour = false;
    else if (k == "--demod-float") dec.half_floats = false;
    else if (k == "--auto-levels") pic.auto_levels = true;
    else if (k == "--grid") grid_file = v();
    else if (k == "--loop") loop = static_cast<size_t>(std::atof(v()));
    else if (k == "--fade") fade = pairs_of(v());
    else if (k == "--fade-every") fade_every = std::atof(v());
    else if (k == "--drop") drops = pairs_of(v());
    else if (k == "--seq") seq_file = v();
    else if (k == "--joined") joined = true;
    else if (k == "--holes") holes_every = static_cast<size_t>(std::atof(v()));
    else if (k == "--hole-zeros") hole_zeros = true;
    else if (k == "--lose-banks") lose_every = static_cast<size_t>(std::atof(v()));
    else if (k == "--fades") fades.per_s = std::atof(v());
    else if (k == "--fade-ms") fades.longest_ms = std::atof(v());
    else if (k == "--fade-db") fades.depth_db = std::atof(v());
    else if (k == "--undc") undc_asked = true;
    else if (k == "--no-undc") undc_asked = false;
    else if (k == "--undc-us") undc_us = std::atof(v());
    else if (k == "--undc-fixed") undc_fixed = true;
    else if (k == "--as20") as20 = true;
    else if (k == "--frames") frames = true;
    else if (k == "--woven") dec.fields = false;
    else if (k == "--comb") pic.comb = true;
    else if (k == "--smooth") pic.smooth_lines = true;
    else if (k == "--hold-torn") pic.hold_frames = 2;  // (as the app comes)
    else if (k == "--hold-frames") pic.hold_frames = static_cast<uint8_t>(std::clamp(std::atoi(v()), 0, 2));
    else if (k == "--noise-filter") pic.noise_filter = true;
    else if (k == "--follow") pic.follow_carrier = true;
    else if (k == "-v") set_log_debug(true);
    else if (k[0] != '-') file = k;
    else {
      std::fprintf(stderr, "usage: kp_replay REC.cs16 [--offset HZ] [--start S] [--seconds S] [--cnr DB] [--fs HZ] [--mix HZ] [--flash MHZ]\n"
                           "       [--as20] [--frames] [--woven] [--comb] [--smooth] [--hold-torn | --hold-frames N] [--auto-levels]\n"
                           "       [--noise-filter] [--follow]\n"
                           "       [--no-levels] [--no-flywheel] [--no-hold] [--no-coast] [--coast-s S] [--no-filter]\n"
                           "       [--filter-in] [--no-filter-colour] [--grid FILE] [-v]\n"
                           "       [--loop N] [--fade T:DB,T:DB,...] [--fade-every S] [--drop T:N,T:N,...] [--seq REC.seq] [--joined]\n"
                           "       [--fades N] [--fade-ms MS] [--fade-db DB]\n"
                           "       [--undc | --no-undc] [--undc-us US] [--undc-fixed] [--holes N [--hole-zeros] | --lose-banks N]\n");
      return 2;
    }
  }
  if (file.empty()) return 2;
  if ((holes_every || lose_every) && as20) {
    std::fprintf(stderr, "--holes and --lose-banks are of the stream as it comes: not with --as20\n");
    return 2;
  }
  const RecordingMeta meta = read_recording_meta(file, fs_asked);
  if (!meta.found)
    std::fprintf(stderr, "no %s: taken as %.0f MS/s (--fs) and not one of the app's own (--undc)\n", meta.file.c_str(),
                 fs_asked / 1e6);
  const double fs = meta.fs, fs_dec = as20 ? fs / 2 : fs;
  if (!FrontEnd::takes(fs) || !FrontEnd::takes(fs_dec)) {
    std::fprintf(stderr, "%s has %g MS/s%s: the front end takes 40, 20 or 5\n", file.c_str(), fs / 1e6,
                 as20 ? " (--as20: half of that)" : "");
    return 2;
  }
  IqFile f;
  if (!f.open(file)) {
    std::perror(file.c_str());
    return 1;
  }
  // --seq: where the recording's banks step over others, the holes (the recording's sample, from --start, before
  // which so many samples are missing), each told to the decoder; one longer than the decoder is told of
  // (StreamCut::kLostMostS) is joined, as the app does
  constexpr size_t kBank = kRadioBank;
  const size_t start_at = seq_file.empty() ? static_cast<size_t>(start * fs)
                                           : static_cast<size_t>(start * fs) / kBank * kBank;
  std::vector<std::pair<size_t, size_t>> holes;
  if (!seq_file.empty()) {
    if (loop) {
      std::fprintf(stderr, "--seq does not go with --loop\n");
      return 2;
    }
    BankNumbers banks;
    if (!banks.read(seq_file)) {
      std::perror(seq_file.c_str());
      return 1;
    }
    size_t too_long = 0;
    for (size_t i = start_at / kBank; i < banks.seq.size(); i++) {
      const uint32_t missing = banks.missing_before(i);
      if (missing == 0) continue;
      if (missing * static_cast<double>(kBank) > StreamCut::kLostMostS * fs) too_long++;
      else holes.emplace_back(i * kBank - start_at, missing * kBank);
    }
    std::fprintf(stderr, "--seq: %zu banks, %zu holes of up to %.0f ms%s\n", banks.seq.size(), holes.size(),
                 StreamCut::kLostMostS * 1e3,
                 too_long ? (", and " + std::to_string(too_long) + " longer (joined)").c_str() : "");
  }
  f.seek(start_at);
  const size_t total = seconds > 0 ? static_cast<size_t>(seconds * fs) : SIZE_MAX;

  std::vector<int16_t> raw(2 * 65536);
  std::vector<cf> x(65536);
  double mix_ph = 0;
  auto read_block = [&](size_t want, size_t at = 0) -> size_t {  // into x from x[at]
    const size_t n = f.read(raw.data(), std::min<size_t>(want, 65536 - at));
    for (size_t i = 0; i < n; i++) x[at + i] = cf(raw[2 * i] / 16.f, raw[2 * i + 1] / 16.f);
    if (mix != 0)
      for (size_t i = at; i < at + n; i++) {
        x[i] *= cf(static_cast<float>(std::cos(mix_ph)), static_cast<float>(std::sin(mix_ph)));
        mix_ph = std::fmod(mix_ph + 2 * M_PI * mix / fs, 2 * M_PI);
      }
    return n;
  };

  // (what went through the chip has its clock's line in it, where it was; --mix moves that with the rest)
  if (meta.from_app && mix == 0) dec.clock_hz = AdapterLines::clock_from(meta.centre);

  // ---- scanner view of the first 25 ms: humps + sync check ----
  {
    const uint64_t pos = f.tell();
    const size_t want = static_cast<size_t>(0.1 * fs);
    std::vector<cf> buf;
    while (buf.size() < want) {
      const size_t n = read_block(want - buf.size());
      if (!n) break;
      buf.insert(buf.end(), x.begin(), x.begin() + n);
    }
    Psd psd(1024);
    psd.add(buf.data(), std::min(buf.size(), static_cast<size_t>(0.025 * fs)));
    const auto humps = find_humps(psd.db(), fs, 0.42 * fs);
    std::fprintf(stderr, "scan: %zu hump(s) in +-%.0f MHz around %.1f MHz\n", humps.size(), 0.42 * fs / 1e6,
                 meta.centre / 1e6);
    for (const auto &h : humps) {
      const auto vc = check_video(buf.data(), buf.size(), fs, h.offset_hz,
                                  {.clock_hz = dec.clock_hz, .half_floats = dec.half_floats});
      const double mhz = (meta.centre + h.offset_hz - mix) / 1e6;  // --mix moves the signal, not the centre
      const auto *ch = nearest_channel(mhz);
      std::fprintf(stderr, "  %+.2f MHz (%.1f MHz %s) width %.1f MHz snr %.1f dB -> %s %s lock %.2f sync %.2f MHz\n",
                   h.offset_hz / 1e6, mhz, ch ? ch->name : "--", h.width_hz / 1e6, h.snr_db,
                   vc.video ? "VIDEO" : "no video", vc.std_name, vc.lock, vc.depth_mhz);
      if (std::isnan(offset) && vc.video) offset = h.offset_hz;
    }
    f.seek(pos);
  }
  if (std::isnan(offset)) {  // no video found: where the app watched the carrier (one of its own), else -1 MHz
    if (!std::isnan(meta.shift)) {
      offset = meta.shift + mix;
      std::fprintf(stderr, "no video found; at %+.3f MHz, where the app watched it (shift_hz)\n", offset / 1e6);
    } else {
      std::fprintf(stderr, "no video found; pass --offset\n");
      offset = -1e6;
    }
  }

  // ---- decode ----
  if (frames) binary_stdio();
  Adapter20 adapter20;
  int fw = 0, fh = 0;
  FrontEnd fe(fs_dec, offset, [&](const Frame &fr) {
    fw = fr.width;
    fh = fr.height;
    if (frames) std::fwrite(fr.data, 1, static_cast<size_t>(fr.width) * fr.height * 4, stdout);
  }, dec, pic);
  std::mt19937 rng(1);
  std::normal_distribution<float> nd(0.f, 1.f);
  float noise_sd = 0;
  double noise_0db = 0;  // (--fade) the noise's sd at a ratio of 0 dB
  if (cnr > 0 || !fade.empty()) {  // add white noise for this carrier-to-noise ratio in an 18 MHz video channel
    double p = 0;
    const size_t n = read_block(1 << 16);
    for (size_t i = 0; i < n; i++) p += std::norm(x[i]);
    p /= std::max<size_t>(1, n);
    // p is ~all signal (the recordings are ~30 dB above the floor); noise spreads over the whole fs
    const double noise_total = p / std::pow(10, cnr / 10) * (fs / 18e6);
    if (cnr > 0) noise_sd = static_cast<float>(std::sqrt(noise_total / 2));
    noise_0db = std::sqrt(p * (fs / 18e6) / 2);
    f.seek(start_at);
    std::fprintf(stderr, "adding noise: sd %.1f per component (input power %.1f)\n", noise_sd, p);
  } else if (fades.per_s > 0) {
    std::fprintf(stderr, "--fades without --cnr or --fade: the recording's own noise fades with its signal\n");
  }
  auto fade_db = [&](double t) -> double {  // --fade's ratio at t seconds
    if (fade_every > 0) t = std::fmod(t, fade_every);
    for (size_t i = 0; i < fade.size(); i++)
      if (t < fade[i].first) {
        if (i == 0) break;
        const double u = (t - fade[i - 1].first) / (fade[i].first - fade[i - 1].first);
        return fade[i - 1].second + u * (fade[i].second - fade[i - 1].second);
      }
    return t < fade.front().first ? fade.front().second : fade.back().second;
  };
  // --holes, --lose-banks: the adapter's banks hit (from the replay's start)
  static_assert(BankHoles::kBank == kBank);
  const size_t every = holes_every ? holes_every : lose_every;
  const auto hit = [&](size_t bank) { return every && bank >= every && bank % every == every / 2; };
  // (as --drop: the stream's sample counts, each bank lost moving the ones after it on; of the replay's first million
  // banks, 205 s at 40 MS/s, where no --seconds says how long it is)
  if (lose_every)
    for (size_t b = 0, lost = 0; b < 1000000 && (b + 1) * kBank <= total; b++)
      if (hit(b)) drops.emplace_back(static_cast<double>((b - lost++) * kBank) / fs, static_cast<double>(kBank));
  size_t holed = 0;
  uint32_t hole_seed = 1;
  std::vector<Demodulated::Stretch> told;  // the block's output its holes reach, for the decoder
  std::optional<RandomFades> random_fades;
  if (fades.per_s > 0) random_fades.emplace(fades, fs);
  FILE *grid = grid_file.empty() ? nullptr : std::fopen(grid_file.c_str(), "w");
  Demodulated block;
  double t_demod = 0, t_decode = 0, flash_ph = 0;
  size_t done = 0, next_report = static_cast<size_t>(fs);
  uint64_t last_frames = 0;
  const auto t0 = std::chrono::steady_clock::now();
  // The stream's next block: the recording, round its loop (--loop), without what goes missing (--drop, --seq). The
  // block ends where something goes missing, which is in `lost` for the decoder ahead of the next (--joined: joined
  // over within the block).
  size_t src = 0, drop_i = 0, hole_i = 0;  // the next sample from the replay's start; the next of the drops, holes
  uint64_t lost = 0, lost_all = 0, lost_holes = 0;  // samples missing before the next block; in all; holes
  auto seek_src = [&] { f.seek(static_cast<uint64_t>(start_at) + src); };
  auto next_block = [&](size_t want) -> size_t {
    size_t n = 0;
    while (n < want) {
      size_t part = want - n;
      if (drop_i < drops.size()) {
        const size_t at = static_cast<size_t>(drops[drop_i].first * fs);
        if (done + n >= at) {
          if (n > 0 && !joined) break;
          const size_t cnt = static_cast<size_t>(drops[drop_i++].second);
          src += cnt;
          lost += cnt;
          lost_all += cnt;
          lost_holes++;
          if (loop) src %= loop;
          seek_src();
          continue;
        }
        part = std::min(part, at - (done + n));
      }
      if (hole_i < holes.size()) {
        const size_t at = holes[hole_i].first;
        if (src >= at) {
          if (n > 0 && !joined) break;
          lost += holes[hole_i].second;
          lost_all += holes[hole_i++].second;
          lost_holes++;
          continue;
        }
        part = std::min(part, at - src);
      }
      if (loop) {
        if (src >= loop) {
          src = 0;
          seek_src();
        }
        part = std::min(part, loop - src);
      }
      const size_t got = read_block(part, n);
      if (!got) break;
      n += got;
      src += got;
    }
    return n;
  };
  // The adapter's DC filter undone, as the radio does it: on the stream as the chip gives it, which here is the
  // recording with whatever --cnr, --fade, --fades and --flash make of it (a weaker signal is a noisier stream, and
  // one too noisy is left as it came). Not on a recording moved by --mix: its DC point is no longer in the stream's
  // middle.
  const bool undo_dc = undc_asked.value_or(meta.from_app && fs >= 20e6 && mix == 0 && std::fabs(offset) < DcRestore::kNearHz);
  DcRestore dc(fs);
  if (undc_us > 0) dc.set_tau(undc_us * 1e-6);
  dc.measure(!undc_fixed);
  double t_dc = 0;
  while (done < total) {
    const size_t n = next_block(std::min<size_t>(65536, total - done));
    if (!n) break;
    // the samples missing before this block, to the decoder as discriminator output (--joined: none)
    const StreamCut cut = {
        .lost = joined ? 0 : static_cast<uint64_t>(std::llround(static_cast<double>(lost) * kDecoderFs / fs))};
    lost = 0;
    if (flash != 0)
      for (size_t i = 0; i < n; i++) {
        const double t7 = static_cast<double>(done + i) / fs * 7;
        if (t7 - std::floor(t7) >= 0.5) flash_ph = std::remainder(flash_ph - 2 * M_PI * flash * 1e6 / fs, 2 * M_PI);
        x[i] *= cf(static_cast<float>(std::cos(flash_ph)), static_cast<float>(std::sin(flash_ph)));
      }
    if (random_fades) random_fades->apply(x.data(), n, done);  // on the signal, before the noise goes in
    if (noise_sd > 0)
      for (size_t i = 0; i < n; i++) x[i] += cf(noise_sd * nd(rng), noise_sd * nd(rng));
    for (size_t i = 0; i < n && !fade.empty(); i += 256) {
      const double db = fade_db(static_cast<double>(done + i) / fs);
      if (db >= 99) continue;
      const float sd = static_cast<float>(noise_0db / std::pow(10, db / 20));
      for (size_t j = i; j < std::min(n, i + 256); j++) x[j] += cf(sd * nd(rng), sd * nd(rng));
    }
    // --holes: the banks hit as the radio's analog watch has them (Radio::watch_laid_out), or with the stream's zeros,
    // and the output they reach told to the decoder (--joined: not). (A block is whole banks of the stream as
    // delivered, but for the recording's last.)
    told.clear();
    for (size_t i = 0; holes_every && done % kBank == 0 && i + kBank <= n; i += kBank) {
      const size_t bank = (done + i) / kBank;
      if (!hit(bank)) continue;
      const BankHoles quarters = BankHoles::pattern(bank / every);
      if (!hole_zeros) noise_in_holes(x.data() + i, quarters, hole_seed);
      quarters.runs(kBank, [&](size_t from, size_t to, bool hole) {
        if (!hole) return;
        if (hole_zeros) std::fill(x.begin() + (i + from), x.begin() + (i + to), cf(0));
        if (!joined) told.push_back(fe.reached(i + from, i + to));
      });
      holed++;
    }
    const auto tu = std::chrono::steady_clock::now();
    if (undo_dc) dc.run(x.data(), n);
    const auto ta = std::chrono::steady_clock::now();
    t_dc += std::chrono::duration<double>(ta - tu).count();
    size_t nn = n;
    if (as20) nn = adapter20.run(x.data(), n);
    fe.demod(x.data(), nn, block, cut);
    block.holes.insert(block.holes.end(), told.begin(), told.end());  // (beside those of what was lost, on a USB 2 link's stream)
    const auto tb = std::chrono::steady_clock::now();
    fe.decode(block);
    t_demod += std::chrono::duration<double>(tb - ta).count();
    t_decode += std::chrono::duration<double>(std::chrono::steady_clock::now() - tb).count();
    done += n;
    if (grid) {
      const auto s = fe.stats();
      std::fprintf(grid, "%zu %d %.2f %.5f %d %.2f %.3f %.3f %.3f %llu %d %.2f %.0f %.3f %.3f %d\n", done, s.acquiring ? 1 : 0,
                   s.grid, s.line_us, s.field, s.field0, s.tip, s.blank, s.lock_recent, (unsigned long long)s.frames,
                   s.holding ? 1 : 0, s.sync_snr, s.filter_mhz, fade.empty() ? 0.0 : fade_db(static_cast<double>(done) / fs),
                   s.depth_ref, s.colour ? 1 : 0);
    }
    if (done >= next_report) {
      next_report += static_cast<size_t>(fs);
      const auto s = fe.stats();
      std::fprintf(stderr, "t=%5.1fs %s %s lock(recent) %.2f lines %llu/%llu fields %llu frames +%llu acq %llu lost %llu tip %.2f blank %.2f sync snr %.1f filter %.0f MHz colour %s (burst err %.2f) levels %.2f..%.2f (camera %.2f..%.2f)\n",
                   done / fs, s.acquiring ? "ACQ " : "LOCK", s.std_name, s.lock_recent, (unsigned long long)s.lines_locked,
                   (unsigned long long)s.lines, (unsigned long long)s.fields, (unsigned long long)(s.frames - last_frames),
                   (unsigned long long)s.acquisitions, (unsigned long long)s.losses, s.tip, s.blank, s.sync_snr,
                   s.filter_mhz, s.colour ? "on" : "off", s.burst_err, s.levels_drawn.black,
                   s.levels_drawn.white, s.camera_range.black, s.camera_range.white);
      last_frames = s.frames;
    }
  }
  const double dt = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
  const auto s = fe.stats();
  std::fprintf(stderr, "done: %.2f s of IQ in %.2f s (%.1fx realtime), offset %+.3f MHz, frames %llu (%dx%d), "
               "acquisitions %llu, losses %llu, re-phases %llu, level jumps %llu, fields coasted %llu put right %llu, "
               "holds %llu, filter changes %llu, lines locked %.1f%%\n",
               done / fs, dt, done / fs / dt, offset / 1e6, (unsigned long long)s.frames, fw, fh,
               (unsigned long long)s.acquisitions, (unsigned long long)s.losses, (unsigned long long)s.rephases,
               (unsigned long long)s.level_jumps, (unsigned long long)s.fields_coasted,
               (unsigned long long)s.starts_put_right, (unsigned long long)s.holds,
               (unsigned long long)s.filter_changes, s.lines ? 100.0 * s.lines_locked / s.lines : 0.0);
  if (holes_every) std::fprintf(stderr, "banks with holes: %zu (one in %zu)\n", holed, holes_every);
  if (lose_every) std::fprintf(stderr, "banks lost whole: %zu (one in %zu)\n", drops.size(), lose_every);
  if (random_fades) {
    const auto &r = *random_fades;
    std::fprintf(stderr, "fades: %llu, %.1f a second, %.0f ms in all (%.1f %% of the time), %.0f dB deep\n",
                 (unsigned long long)r.begun, r.begun / (done / fs), r.faded / fs * 1e3,
                 100.0 * r.faded / std::max<size_t>(done, 1), fades.depth_db);
  }
  std::fprintf(stderr, "cpu per second of IQ: demod %.0f ms, decode %.0f ms (demod in %s floats)\n",
               t_demod / (done / fs) * 1e3, t_decode / (done / fs) * 1e3, fe.takes_halves() ? "16-bit" : "32-bit");
  if (pic.hold_frames)
    std::fprintf(stderr, "hold torn lines: rows torn %llu, rows held %llu\n", (unsigned long long)s.rows_torn,
                 (unsigned long long)s.rows_held);
  if (lost_holes)
    std::fprintf(stderr, "lost on the way: %llu holes, %.1f ms in all, %s (lines lost %llu)\n",
                 (unsigned long long)lost_holes, lost_all / fs * 1e3,
                 joined ? "joined over (--joined)" : "the decoder told", (unsigned long long)s.lines_lost);
  if (undo_dc) {
    const auto d = dc.stats();
    std::fprintf(stderr, "dc filter: undone on %.1f %% of the samples (clipped then: %.1f %%), %llu steps of the gain, "
                         "time constant %.2f us (measured %u times), %.0f ms a second of IQ\n",
                 100.0 * d.put_back / std::max<uint64_t>(d.seen, 1), 100.0 * d.clipped / std::max<uint64_t>(d.seen, 1),
                 (unsigned long long)d.gain_steps, d.tau_us, d.measured,
                 t_dc / (done / fs) * 1e3);
  }
  return 0;
}
