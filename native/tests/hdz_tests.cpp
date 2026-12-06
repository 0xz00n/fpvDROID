// kp_hdz_tests: HDZero, kepyur's decoder (dsp/hdz), on the synthetic transmitter (tools/hdz_tx.h) (ctest: "hdz").
// kepyur checks its decoder on recordings of a real VTX that are not public; these check what fpvDROID adds around
// it: that the transmitter the other tests, kp_gen --hdz and kp_sim rely on is one the decoder takes (its carriers,
// its picture), and the decoder on it as the radio runs it: one antenna, two combined, the better of two.
//
//   kp_hdz_tests          every case; exits 1 if any fails
//   kp_hdz_tests -v       ... with each run's numbers
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <functional>
#include <random>
#include <string>
#include <vector>

#include "blocks.h"
#include "hdz.h"
#include "hdz_scan.h"
#include "hdz_tx.h"
#include "osd_draw.h"
#include "resample.h"
#include "select.h"
#include "tables.h"

using namespace kp;

static int g_checks = 0, g_failed = 0;
static bool g_verbose = false;
#define CHECK(c)                                                                  \
  do {                                                                            \
    g_checks++;                                                                   \
    if (!(c)) {                                                                   \
      g_failed++;                                                                 \
      std::fprintf(stderr, "%s:%d: CHECK failed: %s\n", __FILE__, __LINE__, #c);  \
    }                                                                             \
  } while (0)

// The transmitter's carriers are where the decoder looks for them: no picture cell on a pilot (continual, or the
// symbol's quarter of the scattered ones), and room in a frame's picture symbols for a whole picture.
static void the_carriers() {
  const hdztx::Layout &L = hdztx::layout();
  for (int ph = 0; ph < 4; ph++) {
    int on_pilot = 0, on_scattered = 0, off_band = 0;
    for (int i = 0; i < L.n_cell[ph]; i++) {
      const int j = L.cell[ph][i];
      on_pilot += L.pilot[j];
      off_band += !L.band[j] || L.hole[j];
      for (int n = ph; n < 112; n += 4) on_scattered += L.comb[n] == j;
    }
    if (g_verbose) std::printf("phase %d: %d cells a symbol\n", ph, L.n_cell[ph]);
    CHECK(on_pilot == 0);
    CHECK(on_scattered == 0);
    CHECK(off_band == 0);
    CHECK(size_t(L.n_cell[ph]) * (hdz::FRAME - 17) >= hdz::STREAM);
  }
}

// What the picture's blocks say a pixel is (the decoder's colour conversion, before its rounding).
static void expected_rgb(const hdztx::Picture &p, int x, int y, float rgb[3]) {
  const float L = p.y[y / 8][x / 8], cb = p.cb[y / 8][x / 16], cr = p.cr[y / 8][x / 16];
  rgb[0] = L + 1.402f * cr, rgb[1] = L - 0.344f * cb - 0.714f * cr, rgb[2] = L + 1.772f * cb;
}

// The test card's cells through the decoder's block decoder: every block's middle pixel as the card has it. Its
// blocks carry their mean alone and three ripples at their least, so within a few levels.
static void the_picture() {
  const hdztx::Picture card = hdztx::test_card(5);
  std::vector<uint8_t> cells;
  hdztx::encode(card, cells);
  CHECK(cells.size() == hdz::STREAM);
  std::vector<uint8_t> rgbx(size_t(hdz::W) * hdz::H * 4);
  hdz::decode_frame(cells.data(), cells.size(), rgbx.data());
  float worst = 0;
  int sent = 0;
  for (int y = 4; y < hdz::H - 8; y += 8)  // (the last row's last units are not sent)
    for (int x = 4; x < hdz::W; x += 8) {
      float want[3];
      expected_rgb(card, x, y, want);
      const uint8_t *px = &rgbx[(size_t(y) * hdz::W + x) * 4];
      for (int c = 0; c < 3; c++) worst = std::max(worst, std::fabs(std::clamp(want[c], 0.f, 255.f) - px[c]));
      sent++;
    }
  if (g_verbose) std::printf("picture: %d blocks, worst %.1f levels off\n", sent, worst);
  CHECK(worst <= 6);
  // and the box is where the card puts it: white on the ramp
  const uint8_t *box = &rgbx[(size_t(70 * 8 + 4) * hdz::W + 5 * 16 + 8) * 4];
  CHECK(box[0] > 220 && box[1] > 220 && box[2] > 220);
}

// ---------------------------------------------------------------------------------------- decoding the air

enum class Ants { A, Combine, Best };
struct Run {
  int frames = 0;          // frames the decoder delivered
  double worst = 1, mean = 0;  // of those, the share of cells equal to the frame sent that they are nearest
  hdz::Status st{};
  uint64_t switches = 0;   // Best: changes of antenna
};

// `seconds` of the transmitter through the decoder, as the radio runs it: whole banks (16 384 samples) at a time,
// each antenna's samples as the bank unpacks them, the decoder told where the channel is (decoder_offset_hz).
static Run decode(const hdztx::Options &o, double seconds, Ants ants = Ants::A, double decoder_offset_hz = NAN) {
  hdztx::Transmitter tx(o);
  const bool two = ants != Ants::A;
  hdz::FrontEnd fe(std::isnan(decoder_offset_hz) ? o.offset_hz : decoder_offset_hz, 8, ants == Ants::Combine ? 2 : 1);
  hdz::AntennaPrep prep;
  hdz::AntennaSelect sel;
  Run r;
  std::vector<std::vector<uint8_t>> sent;  // each frame's cells as sent, made as the decoder gets that far
  double sum = 0;
  const auto on_frame = [&](const uint8_t *cells, size_t n) {
    while (int(sent.size()) < tx.frames_begun()) sent.push_back(tx.cells_of(int(sent.size())));
    double best = 0;
    for (const auto &s : sent) {
      size_t eq = 0;
      for (size_t i = 0; i < n && i < s.size(); i++) eq += cells[i] == s[i];
      best = std::max(best, double(eq) / double(hdz::STREAM));
    }
    r.frames++;
    r.worst = std::min(r.worst, best);
    sum += best;
  };
  constexpr size_t kBank = 16384;
  std::vector<int16_t> a(2 * kBank), b(two ? 2 * kBank : 0);
  for (size_t done = 0; done < size_t(seconds * hdztx::kFs); done += kBank) {
    tx.next(a.data(), two ? b.data() : nullptr, kBank);
    if (ants == Ants::Combine) {
      prep.process(b.data(), kBank);
      fe.push(a.data(), kBank, on_frame, b.data());
    } else if (ants == Ants::Best) {
      const hdz::Status st = fe.status();
      sel.process(a.data(), b.data(), kBank, st.locked, st.ant_snr_db[0]);
      fe.push(a.data(), kBank, on_frame);
    } else {
      fe.push(a.data(), kBank, on_frame);
    }
  }
  r.st = fe.status();
  r.mean = r.frames ? sum / r.frames : 0;
  if (r.frames == 0) r.worst = 0;
  r.switches = sel.switches();
  return r;
}

static void show(const char *what, const Run &r) {
  if (!g_verbose) return;
  std::printf("%s: %d frames, cells equal worst %.4f mean %.4f, %s carrier %.0f Hz clock %.1f ppm evm %.1f dB, "
              "dropped %llu, snr %.1f/%.1f dB, switches %llu\n",
              what, r.frames, r.worst, r.mean, r.st.locked ? "locked" : "unlocked", r.st.carrier_hz, r.st.clock_ppm,
              r.st.evm_db, (unsigned long long)r.st.dropped, r.st.ant_snr_db[0], r.st.ant_snr_db[1],
              (unsigned long long)r.switches);
}

// A clean signal: the decoder locks within a frame or two and gives every frame after, cell for cell as sent, with the
// carrier where it is.
static void a_clean_signal() {
  hdztx::Options o;
  o.offset_hz = 1e6;  // R4 (5769 MHz) on the 5770 MHz grid point, as the radio tunes it
  o.snr_db = 35;
  const Run r = decode(o, 0.3, Ants::A);
  show("clean", r);
  CHECK(r.frames >= 15);  // 18 sent in 0.3 s
  CHECK(r.worst >= 0.999);
  CHECK(r.st.locked);
  CHECK(std::fabs(r.st.carrier_hz - 1e6) < 2e3);
  CHECK(r.st.evm_db < -25);
  CHECK(r.st.ant_snr_db[0] > 28);
}

// The VTX's clock and carrier a little off, more noise, the channel on the other side of the centre.
static void an_off_clock_and_noise() {
  hdztx::Options o;
  o.offset_hz = -2.3e6;
  o.snr_db = 25;
  o.clock_ppm = 25;
  const Run r = decode(o, 0.3, Ants::A, -2.3e6 - 40e3);  // its carrier 40 kHz from the channel's
  show("off clock, 25 dB", r);
  CHECK(r.frames >= 15);
  CHECK(r.mean >= 0.999);
  CHECK(std::fabs(r.st.carrier_hz + 2.3e6) < 2e3);
  CHECK(std::fabs(r.st.clock_ppm - 25) < 3);
  // and weak: the picture goes on, with errors in it
  o.snr_db = 14;
  const Run w = decode(o, 0.3, Ants::A, -2.3e6);
  show("14 dB", w);
  CHECK(w.frames >= 12);
  CHECK(w.mean >= 0.75);
}

// Nothing to lock to: a channel 3 MHz from where the decoder is told it is (another channel), and noise alone.
static void nothing_there() {
  hdztx::Options o;
  o.offset_hz = 1e6;
  const Run off = decode(o, 0.15, Ants::A, -2e6);
  show("3 MHz off", off);
  CHECK(off.frames == 0);
  std::mt19937 rng(3);
  std::normal_distribution<double> nd(0, 40);
  hdz::FrontEnd fe(1e6);
  int frames = 0;
  std::vector<int16_t> x(2 * 16384);
  for (int bank = 0; bank < 400; bank++) {
    for (auto &v : x) v = int16_t(std::lround(nd(rng)) * 16);
    fe.push(x.data(), 16384, [&](const uint8_t *, size_t) { frames++; });
  }
  CHECK(frames == 0);
  CHECK(!fe.status().locked);
}

// Two antennas through fades: each fades out (40 dB down for 40 ms, 5 ms in and out) while the other holds. Antenna A
// alone loses the frames of its fades and the re-lock after each; combined, carrier by carrier, nothing after the first
// lock is lost.
static void two_antennas_combined_through_fades() {
  const auto fade = [](double t, double first) {
    double db = 0;
    for (double s = first; s < 1; s += 0.2)
      db = std::min(db, -40 * std::clamp(std::min(t - s, s + 0.04 - t) / 0.005, 0.0, 1.0));
    return std::pow(10, db / 20);
  };
  hdztx::Options o;
  o.offset_hz = 1e6;
  o.snr_db = 30;
  o.b_gain = 0.8;
  o.fade_a = [&](double t) { return fade(t, 0.10); };
  o.fade_b = [&](double t) { return fade(t, 0.20); };
  const double secs = 0.5;  // 30 frames sent; A fades at 0.10 and 0.30, B at 0.20 and 0.40
  const Run a = decode(o, secs, Ants::A), c = decode(o, secs, Ants::Combine);
  show("fades, A alone", a);
  show("fades, combined", c);
  CHECK(c.frames >= 27);
  CHECK(c.worst >= 0.999);
  CHECK(c.st.ants == 2);
  CHECK(a.frames <= c.frames - 4);
  CHECK(a.worst < 0.9);  // (A alone holds through some of a fade, and gives the frames it spoils)
}

// The better of two antennas at a time (select.h): an antenna that goes dark is left for the other, which then gives
// every frame; a clean antenna is never left, however the other one does (a change spoils the frame it falls in).
static void the_better_antenna() {
  hdztx::Options o;
  o.offset_hz = 1e6;
  o.snr_db = 30;
  o.b_gain = 0.8;
  o.fade_a = [](double t) { return t < 0.1 ? 1.0 : 0.003; };  // A blocked from 0.1 s on (50 dB down)
  const Run a = decode(o, 0.5, Ants::A), best = decode(o, 0.5, Ants::Best);
  show("A dark, A alone", a);
  show("A dark, best", best);
  CHECK(a.frames <= 7);
  CHECK(best.frames >= a.frames + 18);
  CHECK(best.switches == 1);
  CHECK(best.st.locked);
  hdztx::Options f;
  f.offset_hz = 1e6;
  f.snr_db = 30;
  f.b_gain = 1.2;  // B the stronger, and fading in and out
  f.fade_b = [](double t) { return 0.5 + 0.5 * std::sin(2 * M_PI * 15 * t); };
  const Run keep = decode(f, 0.3, Ants::Best);
  show("A clean, best", keep);
  CHECK(keep.switches == 0);
  CHECK(keep.frames >= 15);
  CHECK(keep.worst >= 0.999);
}

// Which HDZero channels a scan tries: those whose middle the scan saw mostly kHdzMinDb over the floor, and those it saw
// nothing of; not one over noise alone, nor one that a signal only reaches into.
static void hdz_channels_worth_trying() {
  const float none = BandMap::kNone;
  CHECK(hdz_worth_trying(std::vector<float>(41, none)));
  CHECK(hdz_worth_trying({}));
  CHECK(!hdz_worth_trying(std::vector<float>(41, 2.f)));
  CHECK(hdz_worth_trying(std::vector<float>(41, 14.f)));
  std::vector<float> edge(41, 1.f);  // HDZero on the next channel reaches 10 MHz into this one's middle
  for (int i = 21; i < 41; i++) edge[i] = 15;
  CHECK(!hdz_worth_trying(edge));
  std::vector<float> holes(41, 15.f);  // seen with gaps (the scan's DC points): what was seen counts
  for (int i = 0; i < 41; i += 5) holes[i] = none;
  CHECK(hdz_worth_trying(holes));
  // every channel's middle fits in the steps the scan's plan takes, so the scan has seen it (kHdzChannels in band)
  for (const auto &ch : kHdzChannels) CHECK(ch.hz > 5640e6 && ch.hz < 5950e6);
}

// The channels a scan tries, from its band picture (hdz_tries). An HDZero VTX on R4, seen by the steps around it: R4
// is tried, with the level its middle stood at. Channels the scan saw with nothing wide on them are not; those it saw
// nothing of are, with no level.
static void hdz_tries_from_the_band_picture() {
  BandMap map(5600e6, 6000e6, 0.5e6);
  for (double centre = 5730e6; centre <= 5810e6; centre += 20e6) {
    std::vector<float> db(1024, 0.f);
    for (int i = 0; i < 1024; i++)
      if (std::fabs(centre + (i - 512) * 40e6 / 1024 - 5769e6) < 11.5e6) db[i] = 20;
    map.add(db, 40e6, centre, 16.5e6, 1000);  // +-16.5 MHz of each step: ScanPlan::kEdge
  }
  const std::vector<HdzTry> tries = hdz_tries(map);
  const auto tried = [&](const std::string &name) -> const HdzTry * {
    for (const HdzTry &t : tries)
      if (name == t.ch.name) return &t;
    return nullptr;
  };
  CHECK(tried("R4") && tried("R4")->ch.hz == 5769e6 && std::fabs(tried("R4")->level_db - 20) < 3);
  CHECK(!tried("R3") && !tried("F1") && !tried("F4") && !tried("R5"));  // seen, nothing wide in their middle
  CHECK(tried("R1") && tried("R1")->level_db == 0);                     // past what these steps saw
  CHECK(tried("R8") && tried("R8")->level_db == 0);
  for (size_t i = 1; i < tries.size(); i++) CHECK(tries[i - 1].ch.hz < tries[i].ch.hz);  // in kHdzChannels' order
  CHECK(hdz_tries(BandMap(5600e6, 6000e6, 0.5e6)).size() == kHdzChannels.size());  // nothing seen at all: every one
}

// The scan's try of a channel (hdz_scan.h try_hdz), on what a scan's step captures of it (kHdzCapture of 12-bit samples,
// the hardware centre on the 5 MHz grid): the VTX's channel gives its pilot; its neighbour 6 MHz away (F4 beside R5,
// the nearest two of HDZero's channels) and noise alone give none.
static void the_scans_try() {
  const auto capture = [](double offset_hz, double snr_db) {
    hdztx::Options o;
    o.offset_hz = offset_hz;
    o.snr_db = snr_db;
    hdztx::Transmitter tx(o);
    const size_t n = static_cast<size_t>(kHdzCapture * hdztx::kFs);
    std::vector<int16_t> iq(2 * n);
    tx.next(iq.data(), nullptr, n);
    std::vector<std::complex<float>> x(n);
    for (size_t i = 0; i < n; i++) x[i] = {iq[2 * i] / 16.f, iq[2 * i + 1] / 16.f};
    return x;
  };
  // a VTX on R5 (5806 MHz), in the step tuned for R5 (the grid point 5805 MHz)
  const std::optional<Pilot> p = try_hdz({{"R5", 5806e6}, 28.f}, capture(1e6, 30), 5805e6, 1234);
  CHECK(p && p->kind == Kind::Hdz && p->mhz == 5806 && p->name == "R5" && p->std_name == "HDZero");
  CHECK(p && p->snr_db == 28 && p->evm_db < -20 && p->seen_ms == 1234);
  if (g_verbose && p) std::printf("scan try: R5 evm %.1f dB\n", p->evm_db);
  // the same VTX in the step tuned for F4 (5800 MHz): 6 MHz off the channel tried
  CHECK(!try_hdz({{"F4", 5800e6}, 28.f}, capture(6e6, 30), 5800e6, 1234));
  CHECK(!try_hdz({{"R5", 5806e6}, 0.f}, capture(1e6, -40), 5805e6, 1234));  // noise
}

// The OSD drawn into the picture (osd_draw.h): each glyph at the goggles' place on their 1280 x 720 screen, squeezed to
// the picture's width, its own colours, its transparent grey left out; nothing without a font or a screen.
static void the_osd_in_the_picture() {
  // a font of 16 x 32 glyphs: glyph g's pixels all (g, 255 - g, 7) but its left column, transparent grey
  const int fw = 16 * 24, fh = 32 * 36;
  std::vector<uint32_t> font(size_t(fw) * fh);
  for (int y = 0; y < fh; y++)
    for (int x = 0; x < fw; x++) {
      const int g = (y / 36) * 16 + x / 24;
      font[size_t(y) * fw + x] = x % 24 == 0 ? 0xff7f7f7fu : 0xff000000u | uint32_t(g & 0xff) << 16 | uint32_t(255 - (g & 0xff)) << 8 | 7u;
    }
  kp::OsdPainter p;
  hdz::Osd osd;
  osd.cols = 50, osd.rows = 18;
  osd.cell[0][0] = 65;        // top left
  osd.cell[17][49] = 256 + 3;  // bottom right, the second page
  std::vector<uint8_t> pic(size_t(hdz::W) * hdz::H * 4, 9);
  p.draw(osd, pic.data(), hdz::W, hdz::H);
  CHECK(std::all_of(pic.begin(), pic.end(), [](uint8_t v) { return v == 9; }));  // no font: nothing
  CHECK(!p.set_font(font.data(), fw, fh - 1));
  CHECK(p.set_font(font.data(), fw, fh));
  p.draw(osd, pic.data(), hdz::W, hdz::H);
  const auto at = [&](int x, int y) { return &pic[(size_t(y) * hdz::W + x) * 4]; };
  // glyph 65's cell: x from 20 x 3/4 = 15 for 18 px, y from 40 for 36
  CHECK(at(20, 50)[0] == 65 && at(20, 50)[1] == 190 && at(20, 50)[2] == 7 && at(20, 50)[3] == 255);
  CHECK(at(15, 50)[0] == 9);  // its left column: transparent
  CHECK(at(14, 50)[0] == 9 && at(33, 50)[0] == 9 && at(20, 39)[0] == 9 && at(20, 76)[0] == 9);  // nothing outside it
  // glyph 259 (the second page's 3) at column 49, row 17: x (20 + 49 x 24) x 3/4 = 897, y 40 + 17 x 36 = 652
  CHECK(at(905, 670)[0] == 3 && at(905, 670)[1] == 252);
  CHECK(at(897 + 18, 670)[0] == 9);
  // 53 x 20: centred on the screen, its first cell at (4, 0) of it
  hdz::Osd big;
  big.cols = 53, big.rows = 20;
  big.cell[0][0] = 1;
  std::vector<uint8_t> pic2(size_t(hdz::W) * hdz::H * 4, 9);
  p.draw(big, pic2.data(), hdz::W, hdz::H);
  CHECK(pic2[(size_t(5) * hdz::W + 8) * 4] == 1);
  // an empty screen (no OSD row yet): nothing
  std::vector<uint8_t> pic3(size_t(hdz::W) * hdz::H * 4, 9);
  p.draw(hdz::Osd{}, pic3.data(), hdz::W, hdz::H);
  CHECK(std::all_of(pic3.begin(), pic3.end(), [](uint8_t v) { return v == 9; }));
}

int main(int argc, char **argv) {
  g_verbose = argc > 1 && std::strcmp(argv[1], "-v") == 0;
  the_carriers();
  the_picture();
  the_osd_in_the_picture();
  hdz_channels_worth_trying();
  hdz_tries_from_the_band_picture();
  the_scans_try();
  a_clean_signal();
  an_off_clock_and_noise();
  nothing_there();
  two_antennas_combined_through_fades();
  the_better_antenna();
  std::printf("%d checks, %d failed\n", g_checks, g_failed);
  return g_failed ? 1 : 0;
}
