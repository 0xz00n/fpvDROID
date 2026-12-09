// kp_gen: a synthetic analog FPV transmitter as raw IQ, for testing without an adapter. From Play RX
// (github.com/scerstt/PlayRX, tools/gen_testsignal.cpp, GPL-2.0).
//
//   kp_gen OUT [--mhz 5769] [--centre MHZ (default --mhz)] [--frames 30] [--dev 8] [--cnr 25] [--pal] [--label R4]
//              [--copy MHZ DB] [--mirror DB]
//              [--wifi CH | --wifi-quiet CH] [--wifi-db 20]
//   kp_gen OUT --digital KIND [--mhz 5769] [--centre MHZ] [--snr 20] [--width MHZ] [--seconds 0.25]
//   kp_gen OUT --hdz [--mhz 5769] [--centre MHZ (default the 5 MHz grid point nearest)] [--snr 30] [--seconds 1]
//              [--hdz-mode 720p60 | 540p90crop | 1080p30 | 960x720p60 | 540p90 | 540p60]
//
// Writes OUT.cs16 (int16 I,Q at 40 MS/s, 12-bit values << 4, like wsdr_probe) and OUT.json (sample_rate,
// centre_hz, and what is on the air), which kp_replay and the simulated receiver (kp_sim, KP_SIM_FILE) read.
//
// --copy adds the same picture at MHZ, DB under the transmitter: the copy a strong analog VTX shows beside itself
// (radio/pilots.h). --mirror adds its mirror image about the centre, DB under it, as a receiver's IQ imbalance makes
// one. The transmitter keeps the CNR asked for, and the sum stays inside the 12-bit range.
//
// --digital: a digital transmitter in place of analog video, for the Spectrum tab's telling them apart
// (tools/digital_tx.h: models, not captures). KIND: hdzero (continuous OFDM, 27 MHz), narrow (HDZero's 17 MHz mode),
// dji (18 MHz in DJI's TDD frame with video), dji_idle (the frame with no goggles linked), wifi (16.25 MHz in bursts,
// 30 % of the time) or ofdm (continuous, --width wide). --snr: its density over the noise's (dB).
//
// Picture: 75 % colour bars (top two thirds), a grey ramp, and a white box that moves across the bottom band
// once per loop, so a frozen picture is obvious; --label puts big text over the bars. Composite levels in IRE
// (sync -40, blank 0, black 7.5 for NTSC, white 100), FM-modulated so that sync tip -> -dev/2, white -> +dev/2.
//
// --hdz: an HDZero VTX the decoder takes (tools/hdz_tx.h: built from what the decoder reads, not the VTX's firmware),
// sending a test card (bars, a ramp, a box that moves a block a frame) at the level the radio's gain aims for, --snr
// its density over the noise's, in 720p60 or (--hdz-mode) another of the decoder's modes (dsp/hdz/mode.h), with
// the VTX's status packet on its data link (which tells the decoder 960x720p60 and 540p90 from 720p60 and 540p90
// crop; 540p60 is in the narrow band). kp_sim
// plays it as the adapter would: watch it with kp_sim --watch MHZ --hdz, or find
// it with --scan. Where kp_sim loops the recording the stream jumps, and the decoder locks again (a frame or two).
//
// --wifi CH adds a 5 GHz Wi-Fi network in use on channel CH (802.11a OFDM, --wifi-db over the noise: digital_tx.h),
// --wifi-quiet CH one that only sends its beacons, for the Spectrum tab's Wi-Fi (dsp/wifi.h). kp_sim takes the
// recording for one centred on 5770 MHz and moves it without filtering, and the subcarriers past 18 MHz of the centre
// are left out, so keep the channel near the middle: 153 (5765 MHz) with --centre 5770, and the VTX off it (--mhz 5785).
#include <algorithm>
#include <cmath>
#include <complex>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <random>
#include <string>
#include <vector>

#include "digital_tx.h"
#include "hdz_tx.h"

namespace {

struct Std {
  double H_us;        // line period
  int half_lines;     // per frame (525 / 625 lines * 2)
  int eq;             // equalizing half-lines before and after the broad pulses
  int broad;          // broad-pulse half-lines
  int first_active;   // first active half-line in a field (from the field start)
  int active;         // active lines per field
  double a0_us, aw_us;  // active video start after hsync leading edge, width
  double fsc;         // colour subcarrier (Hz)
  double setup;       // black level (IRE)
  bool pal;
};
// NTSC: field = 262.5 lines. Broad pulses start at half-line 6 (line 3); fpvDROID's window, from 18 lines after
// that (PictureWindow::first_line), has the first active line at line 21 (half-line 42). PAL: broad pulses at half-line 0, first active line 22+.
const Std kNtsc{1e6 / (4.5e6 / 286), 1050, 6, 6, 42, 240, 9.4, 52.6, 315e6 / 88, 7.5, false};
const Std kPal{64.0, 1250, 5, 5, 44, 288, 10.5, 52.0, 4433618.75, 0, true};

// RGB (0..1) -> luma and colour-difference
struct Yuv {
  double y, u, v;
};
Yuv yuv(double r, double g, double b) {
  const double y = 0.299 * r + 0.587 * g + 0.114 * b;
  return {y, 0.492 * (b - y), 0.877 * (r - y)};
}

// 5x7 glyphs for channel labels ("R4", "F2", "L8", ...); bit 4 is the left column.
const uint8_t *glyph(char c) {
  static const uint8_t digits[10][7] = {
      {14, 17, 19, 21, 25, 17, 14}, {4, 12, 4, 4, 4, 4, 14},     {14, 17, 1, 2, 4, 8, 31},
      {30, 1, 1, 14, 1, 1, 30},     {2, 6, 10, 18, 31, 2, 2},    {31, 16, 30, 1, 1, 17, 14},
      {6, 8, 16, 30, 17, 17, 14},   {31, 1, 2, 4, 8, 8, 8},      {14, 17, 17, 14, 17, 17, 14},
      {14, 17, 17, 15, 1, 2, 12}};
  static const uint8_t A[7] = {14, 17, 17, 31, 17, 17, 17}, B[7] = {30, 17, 17, 30, 17, 17, 30},
                       E[7] = {31, 16, 16, 30, 16, 16, 31}, F[7] = {31, 16, 16, 30, 16, 16, 16},
                       L[7] = {16, 16, 16, 16, 16, 16, 31}, R[7] = {30, 17, 17, 30, 20, 18, 17},
                       dash[7] = {0, 0, 0, 31, 0, 0, 0}, blank[7] = {};
  if (c >= '0' && c <= '9') return digits[c - '0'];
  switch (c) {
  case 'A': return A;
  case 'B': return B;
  case 'E': return E;
  case 'F': return F;
  case 'L': return L;
  case 'R': return R;
  case '-': return dash;
  }
  return blank;
}

// Is (x, y) (0..1 inside the label box) on a lit pixel of `text`?
bool label_lit(const std::string &text, double x, double y) {
  const int n = static_cast<int>(text.size());
  const double cw = 1.0 / n;  // each char cell: 5 columns + 1 gap
  const int ci = std::min(n - 1, static_cast<int>(x / cw));
  const double cx = (x - ci * cw) / cw * 6;  // 0..6
  const int col = static_cast<int>(cx) - 0, row = static_cast<int>(y * 9) - 1;  // 1 row margin top/bottom
  if (col < 0 || col > 4 || row < 0 || row > 6) return false;
  return (glyph(text[ci])[row] >> (4 - col)) & 1;
}

// int16 as wsdr_probe writes them: 12-bit values << 4
int16_t q12(double v) { return static_cast<int16_t>(std::lround(std::max(-2047.0, std::min(2047.0, v))) * 16); }

// A recording as kp_replay and kp_sim read it: OUT.cs16 from n samples at 40 MS/s, sample(i) giving each in turn from
// i = 0 (in 12-bit counts), and OUT.json with the sample rate, the centre, the transmitter's frequency and json_extra
// (more "key": value pairs). 0 once written.
template <class F>
int write_recording(const std::string &out, size_t n, double centre_mhz, double vtx_mhz, const std::string &json_extra,
                    F sample) {
  FILE *f = std::fopen((out + ".cs16").c_str(), "wb");
  if (!f) { std::fprintf(stderr, "cannot write %s.cs16\n", out.c_str()); return 1; }
  std::vector<int16_t> buf;
  buf.reserve(1 << 20);
  for (size_t i = 0; i < n; i++) {
    const std::complex<double> v = sample(i);
    buf.push_back(q12(v.real()));
    buf.push_back(q12(v.imag()));
    if (buf.size() >= (1 << 20)) {
      std::fwrite(buf.data(), 2, buf.size(), f);
      buf.clear();
    }
  }
  std::fwrite(buf.data(), 2, buf.size(), f);
  std::fclose(f);
  if (FILE *j = std::fopen((out + ".json").c_str(), "w")) {
    std::fprintf(j, "{\"sample_rate\": %.0f, \"centre_hz\": %.0f, \"vtx_hz\": %.0f, %s, \"synthetic\": true}\n",
                 kp::tx::kFs, centre_mhz * 1e6, vtx_mhz * 1e6, json_extra.c_str());
    std::fclose(j);
  }
  return 0;
}

// --digital: the recording of a digital transmitter (digital_tx.h) with noise of 20 counts per I and Q, as the
// digital tests have it. A whole number of DJI frames (2.5 ms) long, so that the frame goes on unbroken where kp_sim
// loops the recording.
int write_digital(const std::string &out, const std::string &kind, double vtx_mhz, double centre_mhz, double snr_db,
                  double width_mhz, double seconds) {
  constexpr double kNoise = 20;
  kp::tx::Ofdm o;
  o.offset_hz = (vtx_mhz - centre_mhz) * 1e6;
  o.snr_db = snr_db;
  if (kind == "hdzero") o.width_hz = 27e6;
  else if (kind == "narrow") o.width_hz = 17e6;
  else if (kind == "dji") { o.width_hz = 18e6; o.dji = 1; }
  else if (kind == "dji_idle") { o.width_hz = 18e6; o.dji = 2; }
  else if (kind == "wifi") { o.width_hz = 16.25e6; o.duty = 0.3; }
  else if (kind != "ofdm") { std::fprintf(stderr, "unknown --digital %s\n", kind.c_str()); return 2; }
  if (width_mhz > 0) o.width_hz = width_mhz * 1e6;
  const size_t frame = static_cast<size_t>(2.5e-3 * kp::tx::kFs);
  const size_t n = std::max<size_t>(1, static_cast<size_t>(std::llround(seconds / 2.5e-3))) * frame;
  std::mt19937 rng(1);
  std::normal_distribution<float> nd(0, static_cast<float>(kNoise));
  std::vector<kp::cf> x(n);
  for (auto &v : x) v = kp::cf(nd(rng), nd(rng));
  kp::tx::add_ofdm(x, o, kNoise, rng);
  char extra[96];
  std::snprintf(extra, sizeof extra, "\"digital\": \"%s\", \"width_hz\": %.0f", kind.c_str(), o.width_hz);
  if (const int e = write_recording(out, n, centre_mhz, vtx_mhz, extra, [&](size_t i) { return std::complex<double>(x[i]); }))
    return e;
  std::fprintf(stderr, "wrote %s.cs16: %zu samples (%.3f s), %s %.1f MHz wide at %.1f MHz, centre %.1f MHz, %.0f dB\n",
               out.c_str(), n, n / kp::tx::kFs, kind.c_str(), o.width_hz / 1e6, vtx_mhz, centre_mhz, snr_db);
  return 0;
}

// --hdz: the synthetic HDZero VTX (hdz_tx.h) as a recording.
int write_hdz(const std::string &out, double vtx_mhz, double centre_mhz, double snr_db, double seconds,
              const hdz::Mode &mode) {
  kp::hdztx::Options o;
  o.mode = &mode;
  o.offset_hz = (vtx_mhz - centre_mhz) * 1e6;
  o.snr_db = snr_db;
  o.status = kp::hdztx::vtx_byte(mode);  // as a VTX sends it ...
  // ... with a camera of the shape the mode is shown at (a RunCam's 1080p30 is 16:9), 4:3 where that is the camera's
  o.ratio = mode.shown == hdz::Aspect::Wide ? 0x55 : 0xAA;
  kp::hdztx::Transmitter tx(o);
  FILE *f = std::fopen((out + ".cs16").c_str(), "wb");
  if (!f) { std::fprintf(stderr, "cannot write %s.cs16\n", out.c_str()); return 1; }
  const size_t n = static_cast<size_t>(seconds * kp::hdztx::kFs);
  std::vector<int16_t> buf(2 * 65536);
  for (size_t done = 0; done < n;) {
    const size_t k = std::min<size_t>(65536, n - done);
    tx.next(buf.data(), nullptr, k);
    std::fwrite(buf.data(), 4, k, f);
    done += k;
  }
  std::fclose(f);
  if (FILE *j = std::fopen((out + ".json").c_str(), "w")) {
    std::fprintf(j, "{\"sample_rate\": %.0f, \"centre_hz\": %.0f, \"vtx_hz\": %.0f, \"hdzero\": true, \"snr_db\": %.1f, "
                 "\"hdzero_mode\": \"%s\", \"synthetic\": true}\n", kp::hdztx::kFs, centre_mhz * 1e6, vtx_mhz * 1e6,
                 snr_db, mode.name);
    std::fclose(j);
  }
  std::fprintf(stderr, "wrote %s.cs16: %zu samples (%.3f s), HDZero at %.1f MHz (%d frames), centre %.1f MHz, %.0f dB\n",
               out.c_str(), n, n / kp::hdztx::kFs, vtx_mhz, tx.frames_begun(), centre_mhz, snr_db);
  std::fprintf(stderr, "  mode %s: %d x %d at %.0f fps\n", mode.name, mode.w, mode.h, mode.fps());
  return 0;
}

}  // namespace

int main(int argc, char **argv) {
  if (argc < 2) {
    std::fprintf(stderr, "usage: kp_gen OUT [--mhz F] [--centre F] [--frames N] [--dev MHZ] [--cnr DB] [--pal] [--label TEXT]"
                         " [--copy MHZ DB] [--mirror DB]\n"
                         "              [--wifi CH | --wifi-quiet CH] [--wifi-db DB]\n"
                         "       kp_gen OUT --digital hdzero|narrow|dji|dji_idle|wifi|ofdm [--mhz F] [--centre F] [--snr DB]"
                         " [--width MHZ] [--seconds S]\n"
                         "       kp_gen OUT --hdz [--mhz F] [--centre F] [--snr DB] [--seconds S]"
                         " [--hdz-mode 720p60|540p90crop|1080p30|960x720p60|540p90|540p60]\n");
    return 2;
  }
  const std::string out = argv[1];
  double vtx_mhz = 5769, centre_mhz = NAN, dev_mhz = 8, cnr_db = 25;
  double copy_mhz = NAN, copy_db = NAN, mirror_db = NAN;  // NAN: none
  int frames = 30;
  bool pal = false;
  std::string label;  // big text over the bars (a channel name), so feeds are easy to tell apart
  int wifi_ch = 0;    // a Wi-Fi network on this channel (0: none)
  bool wifi_quiet = false;
  double wifi_db = 20;
  std::string digital;  // --digital: a digital transmitter instead
  bool hdz = false;     // --hdz: an HDZero VTX the decoder takes
  const hdz::Mode *hdz_mode = &hdz::k720p60;  // --hdz-mode
  double snr_db = 20, width_mhz = 0, seconds = 0.25;
  for (int i = 2; i < argc; i++) {
    const std::string k = argv[i];
    auto v = [&] { return i + 1 < argc ? std::atof(argv[++i]) : (std::fprintf(stderr, "missing value\n"), std::exit(2), 0.0); };
    if (k == "--mhz") vtx_mhz = v();
    else if (k == "--centre") centre_mhz = v();
    else if (k == "--frames") frames = static_cast<int>(v());
    else if (k == "--dev") dev_mhz = v();
    else if (k == "--cnr") cnr_db = v();
    else if (k == "--pal") pal = true;
    else if (k == "--label" && i + 1 < argc) label = argv[++i];
    else if (k == "--copy") { copy_mhz = v(); copy_db = v(); }
    else if (k == "--mirror") mirror_db = v();
    else if (k == "--wifi") wifi_ch = static_cast<int>(v());
    else if (k == "--wifi-quiet") { wifi_ch = static_cast<int>(v()); wifi_quiet = true; }
    else if (k == "--wifi-db") wifi_db = v();
    else if (k == "--digital" && i + 1 < argc) digital = argv[++i];
    else if (k == "--hdz") hdz = true;
    else if (k == "--hdz-mode" && i + 1 < argc) {
      const std::string m = argv[++i];
      hdz_mode = nullptr;
      for (const hdz::Mode *mode : hdz::kModes) {  // the mode's name, its space left out ("540p90crop")
        std::string name = mode->name;
        name.erase(std::remove(name.begin(), name.end(), ' '), name.end());
        if (m == name || m == mode->name) hdz_mode = mode;
      }
      if (!hdz_mode) { std::fprintf(stderr, "--hdz-mode: 720p60, 540p90crop, 1080p30, 960x720p60, 540p90 or 540p60, not %s\n", m.c_str()); return 2; }
    }
    else if (k == "--snr") snr_db = v();
    else if (k == "--width") width_mhz = v();
    else if (k == "--seconds") seconds = v();
    else { std::fprintf(stderr, "unknown option %s\n", k.c_str()); return 2; }
  }
  if (hdz) {  // centred as the radio tunes it: the grid point nearest the channel
    if (std::isnan(centre_mhz)) centre_mhz = std::round(vtx_mhz / 5) * 5;
    return write_hdz(out, vtx_mhz, centre_mhz, snr_db == 20 ? 30 : snr_db, seconds == 0.25 ? 1 : seconds, *hdz_mode);
  }
  if (std::isnan(centre_mhz)) centre_mhz = vtx_mhz;  // the recording centred on its transmitter
  if (!digital.empty()) return write_digital(out, digital, vtx_mhz, centre_mhz, snr_db, width_mhz, seconds);
  if (std::fabs(copy_mhz - centre_mhz) >= 20) {  // false for NAN: no copy
    std::fprintf(stderr, "--copy %.1f: outside the recording (%.1f MHz +-20)\n", copy_mhz, centre_mhz);
    return 2;
  }
  const Std &S = pal ? kPal : kNtsc;
  const double fs = 40e6;
  const double H = S.H_us * 1e-6, half = H / 2;
  const double frame_s = H * S.half_lines / 2;
  const size_t n = static_cast<size_t>(std::llround(frames * frame_s * fs));
  const double offset_hz = (vtx_mhz - centre_mhz) * 1e6;
  const double copy_shift_hz = (copy_mhz - vtx_mhz) * 1e6;  // the copy from the transmitter

  // 75 % bars: white, yellow, cyan, green, magenta, red, blue, black
  const double bars[8][3] = {{.75, .75, .75}, {.75, .75, 0}, {0, .75, .75}, {0, .75, 0},
                             {.75, 0, .75}, {.75, 0, 0}, {0, 0, .75}, {0, 0, 0}};

  // 12-bit full scale is 2047; with a copy or a mirror, the first transmitter gives up enough for the sum not to clip
  const double copy_gain = std::isnan(copy_db) ? 0 : std::pow(10, -copy_db / 20);
  const double mirror_gain = std::isnan(mirror_db) ? 0 : std::pow(10, -mirror_db / 20);
  const double amp = 1400 / (1 + copy_gain + mirror_gain);
  // CNR in an 18 MHz channel: noise power over the whole 40 MHz is scaled up by 40/18
  const double noise_pow = amp * amp / std::pow(10, cnr_db / 10) * (fs / 18e6);
  std::mt19937 rng(1);
  std::normal_distribution<double> nd(0, std::sqrt(noise_pow / 2));

  // The Wi-Fi network (digital_tx.h): 52 subcarriers 312.5 kHz apart around 5000 + 5 CH MHz, symbols of 4 us, on for
  // a beacon of 0.4 ms every 102.4 ms and, in use, in a quarter of its 0.5 ms frames at random; its density wifi_db
  // over the noise's. Made a piece at a time on the recording's own clock, so that the pieces join up.
  kp::tx::Ofdm wifi;
  wifi.offset_hz = (5000 + 5.0 * wifi_ch - centre_mhz) * 1e6;
  wifi.width_hz = 16.25e6;
  wifi.snr_db = wifi_db;
  wifi.wifi = true;
  wifi.on = wifi_quiet ? kp::tx::beacons(0) : kp::tx::traffic(0.25, 2);
  std::vector<kp::cf> piece(1 << 16);
  double phase = 0;
  const double w_sc = 2 * M_PI * S.fsc;
  std::string extra = std::string("\"std\": \"") + (pal ? "PAL" : "NTSC") + "\"";
  char more[160];
  if (copy_gain > 0) {
    std::snprintf(more, sizeof more, ", \"copy_hz\": %.0f, \"copy_db\": %g", copy_mhz * 1e6, copy_db);
    extra += more;
  }
  if (mirror_gain > 0) {
    std::snprintf(more, sizeof more, ", \"mirror_hz\": %.0f, \"mirror_db\": %g", (2 * centre_mhz - vtx_mhz) * 1e6,
                  mirror_db);
    extra += more;
  }
  const int e = write_recording(out, n, centre_mhz, vtx_mhz, extra, [&](size_t i) {
    const double t = i / fs;
    const double tf = std::fmod(t, frame_s);
    const int frame_no = static_cast<int>(t / frame_s);
    const int h = static_cast<int>(tf / half);            // half-line in frame
    const double th = (tf - h * half) * 1e6;               // us into this half-line
    const int field = h < S.half_lines / 2 ? 0 : 1;
    // half-line within the field, counted from the field's first equalizing pulse
    const int k = h - field * (S.half_lines / 2);
    // PAL fields have no leading equalizing in this simple model's numbering: shift so broad starts at 0
    const int kb = pal ? k + S.eq : k;  // NTSC: eq 0..5, broad 6..11, eq 12..17

    double ire = 0;
    const bool is_line_start = ((h % 2) == 0);
    if (kb < S.eq || (kb >= S.eq + S.broad && kb < 2 * S.eq + S.broad)) {
      ire = th < 2.3 ? -40 : 0;  // equalizing
    } else if (kb < S.eq + S.broad) {
      ire = th < S.H_us / 2 - 4.7 ? -40 : 0;  // broad (serrated)
    } else {
      // a normal line: hsync at each full-line boundary
      const double tl = is_line_start ? th : th + S.H_us / 2;  // us since the line's hsync
      const int line_h = is_line_start ? k : k - 1;           // half-line where this line started
      if (tl < 4.7) {
        ire = -40;
      } else if (tl >= 5.3 && tl < 5.3 + 2.25) {
        // colour burst, 20 IRE along -U (NTSC); PAL swings +-135 deg line by line
        const double ph = pal ? ((line_h / 2) % 2 ? 0.75 * M_PI : 1.25 * M_PI) : M_PI;
        ire = 20 * std::sin(w_sc * t + ph);
      } else if (tl >= S.a0_us && tl < S.a0_us + S.aw_us && line_h >= S.first_active &&
                 line_h < S.first_active + 2 * S.active) {
        const int row = ((line_h - S.first_active) / 2) * 2 + field;  // 0 .. 2*active-1
        const double x = (tl - S.a0_us) / S.aw_us;                    // 0..1 across
        const double rows = 2.0 * S.active;
        double r, g, b;
        // label box: x 0.3..0.7, rows 0.12..0.52 of the picture
        const double ly = (row / rows - 0.12) / 0.40, lx = (x - 0.3) / 0.4;
        if (!label.empty() && lx >= 0 && lx < 1 && ly >= 0 && ly < 1) {
          r = g = b = label_lit(label, lx, ly) ? 1.0 : 0.0;
        } else if (row < rows * 0.66) {
          const int bi = std::min(7, static_cast<int>(x * 7));
          r = bars[bi][0], g = bars[bi][1], b = bars[bi][2];
        } else if (row < rows * 0.80) {
          r = g = b = x;  // grey ramp
        } else {
          const double bx = std::fmod(frame_no, frames) / static_cast<double>(frames);
          const bool box = x >= bx * 0.85 && x < bx * 0.85 + 0.15;
          r = g = b = box ? 1.0 : 0.1;
        }
        const Yuv c = yuv(r, g, b);
        const double sat = 100 - S.setup;
        double chroma;
        if (pal) {
          // V switch: the lines whose burst is at 135 degrees (-U + V, above) carry V as it is, the others
          // (225 degrees) carry it inverted
          const double vs = ((line_h / 2) % 2) ? 1 : -1;
          chroma = c.u * std::sin(w_sc * t) + vs * c.v * std::cos(w_sc * t);
        } else {
          chroma = c.u * std::sin(w_sc * t) + c.v * std::cos(w_sc * t);
        }
        ire = S.setup + sat * c.y + sat * chroma;
      } else {
        ire = 0;
      }
    }
    // FM: -40 IRE (sync tip) -> -dev/2, 100 IRE (white) -> +dev/2
    const double fi = offset_hz + dev_mhz * 1e6 * ((ire + 40) / 140.0 - 0.5);
    phase += 2 * M_PI * fi / fs;
    if (phase > M_PI) phase -= 2 * M_PI * std::floor((phase + M_PI) / (2 * M_PI));
    const double cp = std::cos(phase), sp = std::sin(phase);
    double x = cp, y = sp;
    if (copy_gain > 0) {  // the same modulation, copy_shift_hz away
      const double c = phase + 2 * M_PI * copy_shift_hz * t;
      x += copy_gain * std::cos(c);
      y += copy_gain * std::sin(c);
    }
    if (mirror_gain > 0) {  // the conjugate: frequency and modulation turned over
      x += mirror_gain * cp;
      y -= mirror_gain * sp;
    }
    double re = amp * x + nd(rng), im = amp * y + nd(rng);
    if (wifi_ch) {
      if (i % piece.size() == 0) {
        std::fill(piece.begin(), piece.end(), kp::cf(0, 0));
        wifi.t0_s = i / fs;
        kp::tx::add_ofdm(piece, wifi, std::sqrt(noise_pow / 2), rng);
      }
      re += piece[i % piece.size()].real();
      im += piece[i % piece.size()].imag();
    }
    return std::complex<double>(re, im);
  });
  if (e) return e;
  std::fprintf(stderr, "wrote %s.cs16: %zu samples (%.3f s, %d %s frames), VTX %.1f MHz, centre %.1f MHz, CNR %.0f dB\n",
               out.c_str(), n, n / fs, frames, pal ? "PAL" : "NTSC", vtx_mhz, centre_mhz, cnr_db);
  if (copy_gain > 0) std::fprintf(stderr, "  a copy at %.1f MHz, %.1f dB under it\n", copy_mhz, copy_db);
  if (mirror_gain > 0)
    std::fprintf(stderr, "  its mirror at %.1f MHz, %.1f dB under it\n", 2 * centre_mhz - vtx_mhz, mirror_db);
  return 0;
}
