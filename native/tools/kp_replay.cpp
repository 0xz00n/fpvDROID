// kp_replay: run fpvDROID's scanner DSP and video decoder over a recording (.cs16 + .json from wsdr_probe,
// or .sigmf-data + .sigmf-meta) and print lock numbers. The bench for lock robustness.
//
//   kp_replay REC.cs16 [--offset HZ] [--start S] [--seconds S] [--cnr DB] [--fs HZ] [--mix HZ] [--flash MHZ]
//             [--as20] [--frames] [--woven] [--comb] [--smooth]
//             [--no-levels] [--no-flywheel] [--no-hold] [--no-coast] [--coast-s S] [--no-filter] [--grid FILE] [-v]
//             [--filter-in] [--no-filter-colour]
//             [--loop N] [--fade T:DB,T:DB,...] [--fade-every S] [--drop T:N,T:N,...]
//             [--fades N] [--fade-ms MS] [--fade-db DB]
//             [--undc | --no-undc] [--undc-us US] [--undc-fixed]
//   --comb, --smooth: the picture switches of video.h (comb filter, smooth lines). --as20: a 40 MS/s recording as
//   the adapter delivers it at 20 MS/s: every other sample, what lies past +-10 MHz folded in (dec20 below). So the
//   noise of --cnr and --fade, which is the 40 MS/s stream's, all lands in it, as on the adapter.
//   --mix HZ: the recording shifted by HZ first (scanner edge tests). --fs HZ: for a recording without a .json.
//   Path B of one of the app's recordings (NAME_b.cs16, recording.h) without a .json of its own: path A's, NAME.json.
//   The carrier: where the scanner finds video, or for one of the app's recordings too weak for it, where the app
//   watched it (the .json's shift_hz); --offset HZ to say.
//   --flash MHZ: the transmitter's frequency down by MHZ for half of every 1/7 s, as when its sync levels jump with
//   a light flashing in the picture (an AC-coupled video input): the lock should hold through it.
//   --no-levels, --no-flywheel, --no-hold, --no-coast, --no-filter: without the decoder's following of such jumps
//   (and of levels that slide), without its vertical flywheel, without its holding of the grid through a weak
//   signal, without its coasting through a dropout, without the front end's channel filter for a noisy one
//   (DecoderOpts), to see what each does by itself. --coast-s S: coast for S seconds at most (5).
//   --filter-in: that filter in whatever the sync's noise, to see what it does to a clean picture.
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
//   kp_replay REC.cs16 --frames | ffplay -f rawvideo -pixel_format rgb0 -video_size 720x484 -i -
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <optional>
#include <random>
#include <string>
#include <vector>

#include "dc_restore.h"
#include "log.h"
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

static double json_number(const std::string &txt, const char *key) {
  const auto p = txt.find(std::string("\"") + key + "\"");
  if (p == std::string::npos) return NAN;
  const auto c = txt.find(':', p + std::strlen(key) + 2);  // after the key (sigmf keys contain ':')
  return std::atof(txt.c_str() + c + 1);
}

// What a recording's metadata says (NAN: not said).
struct Meta {
  double fs;              // samples a second
  double centre = NAN;    // the stream's centre (Hz)
  double shift = NAN;     // one of the app's own: where it watched the carrier, off the centre (shift_hz)
  bool from_app = false;  // the app made it ("source":"fpvDROID watch"): it went through the chip
};

// NAME.cs16's NAME.json (wsdr_probe, kp_gen, the app) or NAME.sigmf-data's NAME.sigmf-meta; fs where it gives no
// rate. Path B of one of the app's recordings, NAME_b.cs16, has no .json of its own (recording.h): NAME.json, path
// A's, is the stream's, rate and centre the same for both paths. Its path_b is not held against the file's name:
// that is the name the phone gave it, which a recording renamed since no longer has.
static Meta read_meta(const std::string &file, double fs) {
  const auto dot = file.rfind('.');
  const std::string base = file.substr(0, dot), ext = file.substr(dot);
  const bool sigmf = ext == ".sigmf-data";
  const std::string own = base + (sigmf ? ".sigmf-meta" : ".json");
  std::ifstream m(own);
  if (!m && !sigmf && base.ends_with("_b")) {
    const std::string a = base.substr(0, base.size() - 2) + ".json";
    m.open(a);
    if (m) std::fprintf(stderr, "path B: rate and centre from %s (path A's)\n", a.c_str());
  }
  Meta meta{fs};
  if (!m) {
    std::fprintf(stderr, "no %s: taken as %.0f MS/s (--fs) and not one of the app's own (--undc)\n", own.c_str(),
                 fs / 1e6);
    return meta;
  }
  const std::string txt((std::istreambuf_iterator<char>(m)), {});
  meta.from_app = txt.find(" watch\"") != std::string::npos;
  if (const double r = json_number(txt, sigmf ? "core:sample_rate" : "sample_rate"); !std::isnan(r)) meta.fs = r;
  if (sigmf) {
    meta.centre = json_number(txt, "core:frequency");
  } else if (const double c = json_number(txt, "centre_hz"); !std::isnan(c)) {  // kp_gen's and the app's
    meta.centre = c;
    meta.shift = json_number(txt, "shift_hz");  // the app's alone
  } else {  // wsdr_probe's: the primary channel, the centre 10 MHz above it at BW40
    const double ch = json_number(txt, "channel") + (meta.fs >= 40e6 ? 2 : 0);
    meta.centre = (5000 + 5 * ch) * 1e6;
  }
  return meta;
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

int main(int argc, char **argv) {
  std::string file;
  double offset = NAN, start = 0, seconds = 0, cnr = 0, fs_asked = 40e6, mix = 0, flash = 0, fade_every = 0;
  size_t loop = 0;
  std::vector<std::pair<double, double>> fade, drops;  // (seconds, dB), (seconds, samples)
  bool frames = false, as20 = false, undc_fixed = false;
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
    else if (k == "--grid") grid_file = v();
    else if (k == "--loop") loop = static_cast<size_t>(std::atof(v()));
    else if (k == "--fade") fade = pairs_of(v());
    else if (k == "--fade-every") fade_every = std::atof(v());
    else if (k == "--drop") drops = pairs_of(v());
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
    else if (k == "-v") set_log_debug(true);
    else if (k[0] != '-') file = k;
    else {
      std::fprintf(stderr, "usage: kp_replay REC.cs16 [--offset HZ] [--start S] [--seconds S] [--cnr DB] [--fs HZ] [--mix HZ] [--flash MHZ]\n"
                           "       [--as20] [--frames] [--woven] [--comb] [--smooth]\n"
                           "       [--no-levels] [--no-flywheel] [--no-hold] [--no-coast] [--coast-s S] [--no-filter]\n"
                           "       [--filter-in] [--no-filter-colour] [--grid FILE] [-v]\n"
                           "       [--loop N] [--fade T:DB,T:DB,...] [--fade-every S] [--drop T:N,T:N,...]\n"
                           "       [--fades N] [--fade-ms MS] [--fade-db DB]\n"
                           "       [--undc | --no-undc] [--undc-us US] [--undc-fixed]\n");
      return 2;
    }
  }
  if (file.empty()) return 2;
  const Meta meta = read_meta(file, fs_asked);
  const double fs = meta.fs;
  FILE *f = std::fopen(file.c_str(), "rb");
  if (!f) {
    std::perror(file.c_str());
    return 1;
  }
  std::fseek(f, static_cast<long>(start * fs) * 4, SEEK_SET);
  const size_t total = seconds > 0 ? static_cast<size_t>(seconds * fs) : SIZE_MAX;

  std::vector<int16_t> raw(2 * 65536);
  std::vector<cf> x(65536);
  double mix_ph = 0;
  auto read_block = [&](size_t want, size_t at = 0) -> size_t {  // into x from x[at]
    const size_t n = std::fread(raw.data(), 4, std::min<size_t>(want, 65536 - at), f);
    for (size_t i = 0; i < n; i++) x[at + i] = cf(raw[2 * i] / 16.f, raw[2 * i + 1] / 16.f);
    if (mix != 0)
      for (size_t i = at; i < at + n; i++) {
        x[i] *= cf(static_cast<float>(std::cos(mix_ph)), static_cast<float>(std::sin(mix_ph)));
        mix_ph = std::fmod(mix_ph + 2 * M_PI * mix / fs, 2 * M_PI);
      }
    return n;
  };

  // ---- scanner view of the first 25 ms: humps + sync check ----
  {
    const long pos = std::ftell(f);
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
      const auto vc = check_video(buf.data(), buf.size(), fs, h.offset_hz);
      const double mhz = (meta.centre + h.offset_hz - mix) / 1e6;  // --mix moves the signal, not the centre
      const auto *ch = nearest_channel(mhz);
      std::fprintf(stderr, "  %+.2f MHz (%.1f MHz %s) width %.1f MHz snr %.1f dB -> %s %s lock %.2f dev %.1f MHz\n",
                   h.offset_hz / 1e6, mhz, ch ? ch->name : "--", h.width_hz / 1e6, h.snr_db,
                   vc.video ? "VIDEO" : "no video", vc.std_name, vc.lock, vc.dev_mhz);
      if (std::isnan(offset) && vc.video) offset = h.offset_hz;
    }
    std::fseek(f, pos, SEEK_SET);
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
  // --as20: every other sample, in place, nothing cut: the adapter's own 20 MS/s streams have the noise of the whole
  // 40 MHz folded in. Halved so, a 40 MS/s recording has the noise floor of 20 MS/s ones made at the same gain
  // minutes later, as high and as flat right to the band edge (within 0.6 dB on path B); a filter ahead of the
  // halving reads 1-2 dB low and falls away towards the edge.
  size_t ph20 = 0;  // the next block's first sample: kept (0) or not (1)
  auto dec20 = [&](cf *xs, size_t n) -> size_t {
    size_t o = 0, i = ph20;
    for (; i < n; i += 2) xs[o++] = xs[i];
    ph20 = i - n;
    return o;
  };
  const double fs_dec = as20 ? fs / 2 : fs;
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
    std::fseek(f, static_cast<long>(start * fs) * 4, SEEK_SET);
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
  std::optional<RandomFades> random_fades;
  if (fades.per_s > 0) random_fades.emplace(fades, fs);
  FILE *grid = grid_file.empty() ? nullptr : std::fopen(grid_file.c_str(), "w");
  std::vector<float> dbuf;
  double t_demod = 0, t_decode = 0, flash_ph = 0;
  size_t done = 0, next_report = static_cast<size_t>(fs);
  uint64_t last_frames = 0;
  const auto t0 = std::chrono::steady_clock::now();
  // The stream's next block: the recording, round its loop (--loop), without what goes missing (--drop).
  size_t src = 0, drop_i = 0;  // the next sample from the replay's start; the next of the drops
  auto seek_src = [&] { std::fseek(f, (static_cast<long>(start * fs) + static_cast<long>(src)) * 4, SEEK_SET); };
  auto next_block = [&](size_t want) -> size_t {
    size_t n = 0;
    while (n < want) {
      size_t part = want - n;
      if (drop_i < drops.size()) {
        const size_t at = static_cast<size_t>(drops[drop_i].first * fs);
        if (done + n >= at) {
          src += static_cast<size_t>(drops[drop_i++].second);
          if (loop) src %= loop;
          seek_src();
          continue;
        }
        part = std::min(part, at - (done + n));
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
  const bool undo_dc = undc_asked.value_or(meta.from_app && mix == 0 && std::fabs(offset) < DcRestore::kNearHz);
  DcRestore dc(fs);
  if (undc_us > 0) dc.set_tau(undc_us * 1e-6);
  dc.measure(!undc_fixed);
  double t_dc = 0;
  while (done < total) {
    const size_t n = next_block(std::min<size_t>(65536, total - done));
    if (!n) break;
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
    const auto tu = std::chrono::steady_clock::now();
    if (undo_dc) dc.run(x.data(), n);
    const auto ta = std::chrono::steady_clock::now();
    t_dc += std::chrono::duration<double>(ta - tu).count();
    size_t nn = n;
    if (as20) nn = dec20(x.data(), n);
    fe.demod(x.data(), nn, dbuf);
    const auto tb = std::chrono::steady_clock::now();
    fe.decode(dbuf);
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
      std::fprintf(stderr, "t=%5.1fs %s %s lock(recent) %.2f lines %llu/%llu fields %llu frames +%llu acq %llu lost %llu tip %.2f blank %.2f sync snr %.1f filter %.0f MHz colour %s (burst err %.2f)\n",
                   done / fs, s.acquiring ? "ACQ " : "LOCK", s.std_name, s.lock_recent, (unsigned long long)s.lines_locked,
                   (unsigned long long)s.lines, (unsigned long long)s.fields, (unsigned long long)(s.frames - last_frames),
                   (unsigned long long)s.acquisitions, (unsigned long long)s.losses, s.tip, s.blank, s.sync_snr,
                   s.filter_mhz, s.colour ? "on" : "off", s.burst_err);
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
  if (random_fades) {
    const auto &r = *random_fades;
    std::fprintf(stderr, "fades: %llu, %.1f a second, %.0f ms in all (%.1f %% of the time), %.0f dB deep\n",
                 (unsigned long long)r.begun, r.begun / (done / fs), r.faded / fs * 1e3,
                 100.0 * r.faded / std::max<size_t>(done, 1), fades.depth_db);
  }
  std::fprintf(stderr, "cpu per second of IQ: demod %.0f ms, decode %.0f ms\n", t_demod / (done / fs) * 1e3,
               t_decode / (done / fs) * 1e3);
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
